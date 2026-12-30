#include "FitShape.h"
#include "FitMath.h"
#include "../detail/GltfSkeleton.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace pkzlib::fit
{
namespace
{
using Influences = std::array<std::pair<uint32_t, float>, Vertex::kMaxInfluences>;

constexpr size_t kFingers = 5, kFingerJoints = 3;

enum BodyValue : uint32_t
{
    kScale, kMoveX, kMoveY, kMoveZ, kTurnX, kTurnY, kTurnZ,
    kHipWidth, kShoulderWidth, kTorsoLength, kTorsoDepth, kChestForward, kNeckLength, kHeadForward, kHeadScale,
    kBodyValues,
};
enum SideValue : uint32_t
{
    kShoulderRise, kShoulderForward, kArmRaise, kArmForward, kElbowBend, kElbowSide,
    kUpperArmLength, kForeArmLength, kArmGirth,
    kLegSpread, kLegForward, kKneeBend, kKneeSide, kThighLength, kCalfLength, kLegGirth,
    kFootPitch, kFootYaw, kFootRoll, kFootScale,
    kHandRoll, kHandBend, kHandSide, kHandScale,
    kFirstFinger,
    kSideValues = kFirstFinger + 4 * kFingers,
};
enum FingerValue : uint32_t
{
    kFingerSide, kFingerBend, kFingerCurl, kFingerLength,
};
constexpr uint32_t kValues = kBodyValues + 2 * kSideValues;

using Pose = std::array<float, kValues>;
using Group = std::vector<uint32_t>;

constexpr uint32_t Of(size_t side, uint32_t value) { return kBodyValues + uint32_t(side) * kSideValues + value; }

Pose Looseness()
{
    Pose result;
    const float body[] = {.5f, .3f, .3f, .3f, .3f, .5f, .3f, .3f, .2f, .2f, .3f, .05f, .3f, .05f, .3f};
    const float side[] = {.04f, .04f, .8f, .6f, .5f, .3f, .15f, .15f, .3f, .4f, .4f, .3f, .15f,
                          .15f, .15f, .3f, .3f, .4f, .2f, .2f, .8f, .4f, .4f, .2f};
    const float finger[] = {.25f, .5f, .4f, .15f};
    std::copy(std::begin(body), std::end(body), result.begin());
    for (size_t s = 0; s < 2; ++s)
    {
        std::copy(std::begin(side), std::end(side), result.begin() + Of(s, 0));
        for (size_t f = 0; f < kFingers; ++f)
            std::copy(std::begin(finger), std::end(finger), result.begin() + Of(s, kFirstFinger + 4 * uint32_t(f)));
    }
    return result;
}

BUVector3 Mirrored(const BUVector3& v) { return {-v.x, v.y, v.z}; }

BUMatrix Turn(const BUVector3& axis, float angle)
{
    const BUVector3 v = Unit(axis) * std::sin(angle / 2);
    BUQuaternion q;
    q.Set(v.x, v.y, v.z, std::cos(angle / 2));
    return BUMatrix::FromQuat(q);
}

BUMatrix Scaling(float x, float y, float z)
{
    BUMatrix m;
    m.m[0][0] = x;
    m.m[1][1] = y;
    m.m[2][2] = z;
    return m;
}

BUVector3 Move(const BUMatrix& m, const BUVector3& p)
{
    return m.MultiplyMat3Vec3(p) + BUVector3(m.m[3][0], m.m[3][1], m.m[3][2]);
}

BUMatrix Anchored(BUMatrix m, const BUVector3& from, const BUVector3& to)
{
    const BUVector3 move = to - m.MultiplyMat3Vec3(from);
    m.m[3][0] = move.x;
    m.m[3][1] = move.y;
    m.m[3][2] = move.z;
    return m;
}

BUMatrix Cofactors(const BUMatrix& m)
{
    const BUVector3 a(m.m[0][0], m.m[0][1], m.m[0][2]), b(m.m[1][0], m.m[1][1], m.m[1][2]),
        c(m.m[2][0], m.m[2][1], m.m[2][2]);
    return {b ^ c, c ^ a, a ^ b};
}

BUMatrix Blend(const std::vector<BUMatrix>& places, const Influences& influences)
{
    BUMatrix result = Scaling(0, 0, 0);
    for (const auto& [bone, weight] : influences)
        for (int c = 0; c < 4 && weight > 0; ++c)
            for (int r = 0; r < 3; ++r)
                result.m[c][r] += places[bone].m[c][r] * weight;
    return result;
}

class InfluenceSum
{
public:
    explicit InfluenceSum(size_t bones) : sums(bones) {}

    void Add(const Influences& influences, float scale)
    {
        for (const auto& [bone, weight] : influences)
        {
            if (!(weight * scale > 0))
                continue;
            if (sums[bone] == 0)
                used.push_back(bone);
            sums[bone] += weight * scale;
        }
    }

    Influences Take(size_t most = Vertex::kMaxInfluences)
    {
        std::sort(used.begin(), used.end(),
                  [&](uint32_t a, uint32_t b) { return std::tie(sums[b], a) < std::tie(sums[a], b); });
        Influences result{};
        float total = 0;
        for (size_t i = 0; i < std::min(most, used.size()); ++i)
            total += sums[used[i]];
        for (size_t i = 0; i < std::min(most, used.size()); ++i)
            result[i] = {used[i], sums[used[i]] / total};
        for (const uint32_t bone : used)
            sums[bone] = 0;
        used.clear();
        return result;
    }

private:
    std::vector<float> sums;
    std::vector<uint32_t> used;
};

struct Sample
{
    BUVector3 position, normal;
    Influences influences{};
};

struct Surface
{
    std::vector<Sample> points;
    std::vector<uint32_t> triangles;
};

double Area(const Surface& surface)
{
    double result = 0;
    for (size_t i = 0; i < surface.triangles.size(); i += 3)
    {
        const BUVector3 a = surface.points[surface.triangles[i]].position;
        result += ((surface.points[surface.triangles[i + 1]].position - a) ^
                   (surface.points[surface.triangles[i + 2]].position - a)).Length() / 2;
    }
    return result;
}

std::vector<Sample> Scatter(const Surface& surface, size_t count, size_t bones)
{
    std::vector<double> areas;
    double total = 0;
    const auto corner = [&](size_t i) -> const Sample& { return surface.points[surface.triangles[i]]; };
    for (size_t i = 0; i < surface.triangles.size(); i += 3)
    {
        const BUVector3 a = corner(i).position;
        total += ((corner(i + 1).position - a) ^ (corner(i + 2).position - a)).Length();
        areas.push_back(total);
    }
    if (!(total > 0) || !std::isfinite(total))
        throw std::runtime_error("The model has no surface.");
    InfluenceSum sum(bones);
    std::vector<Sample> result;
    for (size_t i = 0; i < count; ++i)
    {
        const double at = (double(i) + .5) / double(count) * total;
        const size_t triangle = std::min<size_t>(std::upper_bound(areas.begin(), areas.end(), at) - areas.begin(),
                                                 areas.size() - 1);
        float u = float(std::fmod(double(i + 1) * .7548776662466927, 1.0));
        float v = float(std::fmod(double(i + 1) * .5698402909980532, 1.0));
        if (u + v > 1)
            std::tie(u, v) = std::make_pair(1 - u, 1 - v);
        const float shares[] = {1 - u - v, u, v};
        Sample sample;
        for (size_t k = 0; k < 3; ++k)
        {
            const Sample& from = corner(triangle * 3 + k);
            sample.position += from.position * shares[k];
            sample.normal += from.normal * shares[k];
            if (bones)
                sum.Add(from.influences, shares[k]);
        }
        const BUVector3 a = corner(triangle * 3).position;
        sample.normal = Unit(sample.normal, Unit((corner(triangle * 3 + 1).position - a) ^
                                                 (corner(triangle * 3 + 2).position - a)));
        if (bones)
            sample.influences = sum.Take();
        result.push_back(sample);
    }
    return result;
}

class Nearest
{
public:
    Nearest(const std::vector<Sample>& samples, float normalSize) : normalSize(normalSize), order(samples.size())
    {
        for (const Sample& sample : samples)
            points.push_back(Point(sample.position, sample.normal));
        std::iota(order.begin(), order.end(), 0);
        if (!order.empty())
            Split(0, order.size());
    }

    std::pair<uint32_t, float> Find(const BUVector3& position, const BUVector3& normal) const
    {
        const Key key = Point(position, normal);
        std::pair<uint32_t, float> best{0, INFINITY};
        Search(0, key, best);
        return {best.first, std::sqrt(best.second)};
    }

private:
    using Key = std::array<float, 6>;
    static constexpr size_t kLeaf = 8;

    struct Node
    {
        uint32_t begin, end, right = 0, axis = 0;
        float middle = 0;
    };

    Key Point(const BUVector3& p, const BUVector3& n) const
    {
        return {p.x, p.y, p.z, n.x * normalSize, n.y * normalSize, n.z * normalSize};
    }

    void Split(size_t begin, size_t end)
    {
        const size_t index = nodes.size();
        nodes.push_back({uint32_t(begin), uint32_t(end)});
        if (end - begin <= kLeaf)
            return;
        Key low, high;
        low.fill(INFINITY);
        high.fill(-INFINITY);
        for (size_t i = begin; i < end; ++i)
            for (size_t k = 0; k < 6; ++k)
            {
                low[k] = std::min(low[k], points[order[i]][k]);
                high[k] = std::max(high[k], points[order[i]][k]);
            }
        uint32_t axis = 0;
        for (uint32_t k = 1; k < 6; ++k)
            if (high[k] - low[k] > high[axis] - low[axis])
                axis = k;
        const size_t middle = (begin + end) / 2;
        std::nth_element(order.begin() + begin, order.begin() + middle, order.begin() + end, [&](uint32_t a, uint32_t b)
                         { return std::tie(points[a][axis], a) < std::tie(points[b][axis], b); });
        nodes[index].axis = axis;
        nodes[index].middle = points[order[middle]][axis];
        Split(begin, middle);
        nodes[index].right = uint32_t(nodes.size());
        Split(middle, end);
    }

    void Search(size_t index, const Key& key, std::pair<uint32_t, float>& best) const
    {
        const Node& node = nodes[index];
        if (!node.right)
        {
            for (size_t i = node.begin; i < node.end; ++i)
            {
                float distance = 0;
                for (size_t k = 0; k < 6; ++k)
                    distance += (points[order[i]][k] - key[k]) * (points[order[i]][k] - key[k]);
                if (distance < best.second)
                    best = {order[i], distance};
            }
            return;
        }
        const float side = key[node.axis] - node.middle;
        Search(side < 0 ? index + 1 : node.right, key, best);
        if (side * side < best.second)
            Search(side < 0 ? node.right : index + 1, key, best);
    }

    float normalSize;
    std::vector<uint32_t> order;
    std::vector<Key> points;
    std::vector<Node> nodes;
};

class Puppet
{
public:
    explicit Puppet(const RZHierarchy& skeleton) : parts(skeleton.bones.size())
    {
        std::map<std::string, uint32_t> names;
        for (const BUMatrix& place : skeleton.WorldPose(skeleton.BindPose()))
            joints.push_back({-place.m[3][0], place.m[3][1], place.m[3][2]});
        for (uint32_t i = 0; i < skeleton.bones.size(); ++i)
            names.emplace(skeleton.bones[i].name, i);
        const auto place = [&](const std::string& name, Part part, uint32_t side) -> BUVector3
        {
            const std::string bone = "Bone_" + name + (side == 0 ? "_L" : side == 1 ? "_R" : "");
            const auto found = names.find(bone);
            if (found == names.end())
                throw std::runtime_error("The skeleton " + skeleton.name + " has no bone " + bone +
                                         ", so the model can not be fitted by its shape.");
            parts[found->second] = {part, side, 0, true};
            const BUVector3 joint = joints[found->second];
            return side == 1 ? Mirrored(joint) : joint;
        };
        place("Neck", kNeck, 2);
        head = place("Head", kHead, 2);
        for (uint32_t s = 0; s < 2; ++s)
        {
            Side& side = sides[s];
            place("Shoulder", kShoulder, s);
            side.arm = {place("UpperArm", kUpperArm, s), place("ForeArm", kForeArm, s), place("Hand", kHand, s)};
            side.leg = {place("Thigh", kThigh, s), place("Calf", kCalf, s), place("Foot", kFoot, s)};
            side.hand = names.at(s ? "Bone_Hand_R" : "Bone_Hand_L");
            side.thigh = names.at(s ? "Bone_Thigh_R" : "Bone_Thigh_L");
            side.foot = names.at(s ? "Bone_Foot_R" : "Bone_Foot_L");
            for (size_t f = 0; f < kFingers; ++f)
                for (size_t k = 0; k < kFingerJoints; ++k)
                {
                    const std::string name = "Finger_" + std::to_string(f + 1) + std::to_string(k + 1);
                    if (names.count("Bone_" + name + (s ? "_R" : "_L")))
                        side.fingers[f].push_back(place(name, Part(kFinger + f * kFingerJoints + k), s));
                    else
                        break;
                }
        }
        hips = (sides[0].leg[0] + Mirrored(sides[1].leg[0])) * .5f;
        chest = (sides[0].arm[0] + Mirrored(sides[1].arm[0])) * .5f;
        if (!(chest.y > hips.y) || !(head.y > chest.y) || !(hips.y > sides[0].leg[2].y))
            throw std::runtime_error("The skeleton " + skeleton.name + " does not stand upright.");
        for (uint32_t i = 0; i < parts.size(); ++i)
        {
            uint32_t above = i;
            while (above != UINT32_MAX && !parts[above].isKnown)
                above = skeleton.bones[above].parent;
            if (above != UINT32_MAX && above != i)
            {
                parts[i] = parts[above];
                parts[i].isKnown = false;
            }
            const Part part = parts[i].part;
            if (part != kForeArm || parts[i].isKnown)
                continue;
            const auto& arm = sides[parts[i].side].arm;
            const BUVector3 along = arm[2] - arm[1], own = parts[i].side ? Mirrored(joints[i]) : joints[i];
            parts[i].twist = std::clamp((own - arm[1]).Dot(along) / along.LengthSquared() * 1.4f, 0.f, 1.f);
        }
    }

    std::vector<BUMatrix> Places(const Pose& pose) const
    {
        const float torso = std::exp(pose[kTorsoLength]), depth = std::exp(pose[kTorsoDepth]);
        const auto spine = [&](const BUVector3& p)
        {
            const float t = std::clamp((p.y - hips.y) / (chest.y - hips.y), 0.f, 1.f);
            const float width = std::exp(pose[kHipWidth] * (1 - t) + pose[kShoulderWidth] * t);
            return Anchored(Scaling(width, torso, depth), {0, p.y, p.z},
                            {0, hips.y + (p.y - hips.y) * torso, p.z + t * pose[kChestForward]});
        };
        const float neck = std::exp(pose[kNeckLength]);
        const BUMatrix chestPlace = spine(chest);
        const BUVector3 headFrom = Move(chestPlace, head),
                        headTo = Move(chestPlace, {head.x, chest.y + (head.y - chest.y) * neck, head.z}) +
                                 BUVector3(0, 0, pose[kHeadForward]);
        const float headScale = std::exp(pose[kHeadScale]);

        std::array<std::vector<BUMatrix>, 2> places;
        for (uint32_t s = 0; s < 2; ++s)
            places[s] = SidePlaces(&pose[Of(s, 0)], spine);
        const BUMatrix all = Anchored(Turn({0, 1, 0}, pose[kTurnY]) * Turn({1, 0, 0}, pose[kTurnX]) *
                                          Turn({0, 0, 1}, pose[kTurnZ]) * Stretch({}, 0, std::exp(pose[kScale])),
                                      hips, hips + BUVector3(pose[kMoveX], pose[kMoveY], pose[kMoveZ]));
        std::vector<BUMatrix> result;
        for (size_t i = 0; i < parts.size(); ++i)
        {
            const auto& [part, side, twist, isKnown] = parts[i];
            BUMatrix place;
            if (part == kTorso)
                place = spine(joints[i]);
            else if (part == kNeck)
                place = Anchored(chestPlace, joints[i], Move(chestPlace, joints[i]) + (headTo - headFrom) * .5f);
            else if (part == kHead)
                place = Anchored(Scaling(headScale, headScale, headScale), head, headTo);
            else
            {
                place = places[side][part];
                if (twist > 0)
                {
                    const auto& arm = sides[side].arm;
                    const BUVector3 anchor = arm[1];
                    place = Anchored(place * Turn(arm[2] - arm[1], pose[Of(side, kHandRoll)] * twist), anchor,
                                     Move(place, anchor));
                }
                if (side == 1)
                    place = gltf::Mirror(place);
            }
            result.push_back(all * place);
        }
        return result;
    }

    bool IsHand(uint32_t bone, uint32_t side) const { return parts[bone].part >= kHand && parts[bone].side == side; }

    void Stiffen(std::vector<Sample>& samples, uint32_t side) const
    {
        for (Sample& sample : samples)
            for (auto& [bone, weight] : sample.influences)
                if (weight > 0 && IsHand(bone, side))
                    bone = sides[side].hand;
    }

    bool HasCrossedLegs(const Pose& pose) const
    {
        const std::vector<BUMatrix> places = Places(pose);
        const auto across = [&](uint32_t Side::*bone)
        {
            const uint32_t left = sides[0].*bone, right = sides[1].*bone;
            return Move(places[left], joints[left]) - Move(places[right], joints[right]);
        };
        return across(&Side::thigh).Dot(across(&Side::foot)) < 0;
    }

    uint32_t Limb(uint32_t bone) const
    {
        const Part part = parts[bone].part;
        const uint32_t limb = part >= kFinger ? 3 + (part - kFinger) / kFingerJoints
                              : part == kUpperArm || part == kForeArm || part == kHand ? 1
                              : part == kThigh || part == kCalf || part == kFoot       ? 2
                                                                                       : 0;
        return limb ? limb * 2 + parts[bone].side : 0;
    }

    std::vector<BUVector3> joints;

private:
    enum Part : uint32_t
    {
        kTorso, kNeck, kHead, kShoulder, kUpperArm, kForeArm, kThigh, kCalf, kFoot, kHand, kFinger,
        kParts = kFinger + kFingers * kFingerJoints,
    };
    struct BonePart
    {
        Part part = kTorso;
        uint32_t side = 0;
        float twist = 0;
        bool isKnown = false;
    };
    struct Side
    {
        std::array<BUVector3, 3> arm, leg;
        uint32_t hand = 0, thigh = 0, foot = 0;
        std::array<std::vector<BUVector3>, kFingers> fingers;
    };

    template <class Spine>
    std::vector<BUMatrix> SidePlaces(const float* pose, const Spine& spine) const
    {
        const Side& side = sides[0];
        std::vector<BUMatrix> places(kParts);
        const auto limb = [&](Part first, const std::array<BUVector3, 3>& bind, const BUVector3& start,
                              const BUMatrix& turn, const uint32_t bend, const uint32_t length, float girth)
        {
            const BUVector3 upper = Unit(bind[1] - bind[0]), lower = Unit(bind[2] - bind[1]);
            const BUVector3 bendAxis = Unit(lower ^ BUVector3(0, 0, 1), {1, 0, 0}), sideAxis = bendAxis ^ lower;
            const BUMatrix lowerTurn = turn * Turn(bendAxis, pose[bend]) * Turn(sideAxis, pose[bend + 1]);
            places[first] = Anchored(turn * Stretch(upper, std::exp(pose[length]), girth), bind[0], start);
            places[first + 1] = Anchored(lowerTurn * Stretch(lower, std::exp(pose[length + 1]), girth), bind[1],
                                         Move(places[first], bind[1]));
            return lowerTurn;
        };

        const BUVector3 shift(0, pose[kShoulderRise], pose[kShoulderForward]);
        const BUVector3 shoulder = Move(spine(side.arm[0]), side.arm[0]);
        places[kShoulder] = Anchored(spine(side.arm[0]), side.arm[0], shoulder + shift * .5f);
        const BUMatrix armTurn = limb(kUpperArm, side.arm, shoulder + shift,
                                      Turn({0, 0, 1}, pose[kArmRaise]) * Turn({0, 1, 0}, -pose[kArmForward]),
                                      kElbowBend, kUpperArmLength, std::exp(pose[kArmGirth]));
        limb(kThigh, side.leg, Move(spine(side.leg[0]), side.leg[0]),
             Turn({0, 0, 1}, pose[kLegSpread]) * Turn({1, 0, 0}, -pose[kLegForward]), kKneeBend, kThighLength,
             std::exp(pose[kLegGirth]));
        const BUMatrix footTurn = Turn({0, 1, 0}, pose[kFootYaw]) * Turn({1, 0, 0}, pose[kFootPitch]) *
                                  Turn({0, 0, 1}, pose[kFootRoll]);
        places[kFoot] = Anchored(footTurn * Stretch({}, 0, std::exp(pose[kFootScale])), side.leg[2],
                                 Move(places[kCalf], side.leg[2]));

        const BUVector3 arm = Unit(side.arm[2] - side.arm[1]);
        const BUVector3 bendAxis = Unit(arm ^ BUVector3(0, 0, 1), {1, 0, 0});
        const BUMatrix handTurn = armTurn * Turn(arm, pose[kHandRoll]) * Turn(bendAxis, pose[kHandBend]) *
                                  Turn(bendAxis ^ arm, pose[kHandSide]);
        const float handScale = std::exp(pose[kHandScale]);
        places[kHand] =
            Anchored(handTurn * Stretch({}, 0, handScale), side.arm[2], Move(places[kForeArm], side.arm[2]));
        const BUVector3 across = side.fingers[1].empty() || side.fingers[4].empty()
                                     ? BUVector3(0, 0, 1)
                                     : side.fingers[4][0] - side.fingers[1][0];
        for (size_t f = 0; f < kFingers; ++f)
        {
            const float* finger = pose + kFirstFinger + 4 * f;
            const std::vector<BUVector3>& joints = side.fingers[f];
            BUMatrix turn = handTurn, above = places[kHand];
            for (size_t k = 0; k < joints.size(); ++k)
            {
                const BUVector3 along = Unit(k + 1 < joints.size() ? joints[k + 1] - joints[k]
                                                                   : joints[k] - (k ? joints[k - 1] : side.arm[2]));
                const BUVector3 up = Unit(along ^ across), hinge = up ^ along;
                turn = k ? turn * Turn(hinge, finger[kFingerCurl])
                         : turn * Turn(up, finger[kFingerSide]) * Turn(hinge, finger[kFingerBend]);
                const BUMatrix place = turn * Stretch(along, handScale * std::exp(finger[kFingerLength]), handScale);
                above = Anchored(place, joints[k], Move(above, joints[k]));
                places[kFinger + f * kFingerJoints + k] = above;
            }
        }
        return places;
    }

    std::vector<BonePart> parts;
    std::array<Side, 2> sides;
    BUVector3 hips, chest, head;
};

std::vector<Sample> Posed(const std::vector<Sample>& samples, const std::vector<BUMatrix>& places)
{
    std::vector<Sample> result = samples;
    for (Sample& sample : result)
    {
        const BUMatrix place = Blend(places, sample.influences);
        sample.position = Move(place, sample.position);
        sample.normal = Unit(Cofactors(place).MultiplyMat3Vec3(sample.normal), sample.normal);
    }
    return result;
}

struct Fitter
{
    const Puppet& puppet;
    const std::vector<Sample>& suit;
    const std::vector<Sample>& mesh;
    float size;

    static constexpr float kNormalSize = .06f, kFar = .1f, kTies = .15f, kTrust = 400;

    double Error(const Pose& pose) const
    {
        const std::vector<Sample> posed = Posed(suit, puppet.Places(pose));
        return (Distance(posed, mesh) + Distance(mesh, posed)) / 2;
    }

    void Improve(Pose& pose, const Pose& start, const std::vector<Group>& free, size_t steps, float wide,
                 float narrow) const
    {
        static const Pose looseness = Looseness();
        const Nearest nearMesh(mesh, kNormalSize * size);
        const size_t n = free.size();
        std::vector<BUVector3> slopes(n * suit.size());
        for (size_t step = 0; step < steps; ++step)
        {
            const float t = steps > 1 ? float(step) / float(steps - 1) : 1;
            const float reach = size * wide * std::pow(narrow / wide, t);
            const std::vector<Sample> posed = Posed(suit, puppet.Places(pose));
            for (size_t i = 0; i < n; ++i)
            {
                constexpr float kStep = .004f;
                Pose moved = pose;
                for (const uint32_t value : free[i])
                    moved[value] += kStep;
                const std::vector<BUMatrix> places = puppet.Places(moved);
                for (size_t k = 0; k < suit.size(); ++k)
                    slopes[k * n + i] =
                        (Move(Blend(places, suit[k].influences), suit[k].position) - posed[k].position) / kStep;
            }

            std::vector<double> left(n * n), right(n), row(n);
            const auto add = [&](size_t k, const BUVector3& direction, float miss, double weight)
            {
                for (size_t i = 0; i < n; ++i)
                    row[i] = slopes[k * n + i].Dot(direction);
                for (size_t i = 0; i < n; ++i)
                {
                    right[i] += row[i] * miss * weight;
                    for (size_t j = 0; j <= i; ++j)
                        left[i * n + j] += row[i] * row[j] * weight;
                }
            };
            const auto pull = [&](size_t k, const Sample& to, const BUVector3& normal, size_t count)
            {
                const BUVector3 miss = to.position - posed[k].position;
                const float facing = posed[k].normal.Dot(to.normal);
                if (facing < .1f)
                    return;
                const float far = 1 + miss.LengthSquared() / (reach * reach);
                const double weight = kTrust * facing / (double(far) * far * reach * reach * double(count));
                add(k, normal, miss.Dot(normal), weight);
                add(k, {1, 0, 0}, miss.x, weight * kTies);
                add(k, {0, 1, 0}, miss.y, weight * kTies);
                add(k, {0, 0, 1}, miss.z, weight * kTies);
            };
            for (size_t k = 0; k < suit.size(); ++k)
            {
                const Sample& to = mesh[nearMesh.Find(posed[k].position, posed[k].normal).first];
                pull(k, to, to.normal, suit.size());
            }
            const Nearest nearSuit(posed, kNormalSize * size);
            for (const Sample& to : mesh)
            {
                const size_t k = nearSuit.Find(to.position, to.normal).first;
                pull(k, to, posed[k].normal, mesh.size());
            }
            for (size_t i = 0; i < n; ++i)
            {
                const uint32_t value = free[i][0];
                const double stiffness = 1 / (double(looseness[value]) * looseness[value]);
                left[i * n + i] += stiffness;
                right[i] += stiffness * (start[value] - pose[value]);
            }
            Solve(left, right);
            for (size_t i = 0; i < n; ++i)
                for (const uint32_t value : free[i])
                    pose[value] = std::clamp(pose[value] + std::clamp(float(right[i]), -.3f, .3f), -4.f, 4.f);
        }
    }

private:
    double Distance(const std::vector<Sample>& from, const std::vector<Sample>& to) const
    {
        const Nearest near(to, kNormalSize * size);
        double sum = 0;
        for (const Sample& sample : from)
            sum += std::min(near.Find(sample.position, sample.normal).second / size, kFar);
        return sum / double(from.size());
    }

    static void Solve(std::vector<double>& a, std::vector<double>& b)
    {
        const size_t n = b.size();
        for (size_t i = 0; i < n; ++i)
            for (size_t j = 0; j <= i; ++j)
            {
                double sum = a[i * n + j];
                for (size_t k = 0; k < j; ++k)
                    sum -= a[i * n + k] * a[j * n + k];
                if (i == j && !(sum > 0))
                    throw std::runtime_error("The skeleton could not be fitted into the model.");
                a[i * n + j] = i == j ? std::sqrt(sum) : sum / a[j * n + j];
            }
        for (size_t i = 0; i < n; ++i)
        {
            for (size_t k = 0; k < i; ++k)
                b[i] -= a[i * n + k] * b[k];
            b[i] /= a[i * n + i];
        }
        for (size_t i = n; i-- > 0;)
        {
            for (size_t k = i + 1; k < n; ++k)
                b[i] -= a[k * n + i] * b[k];
            b[i] /= a[i * n + i];
        }
    }
};

struct Welded
{
    Surface surface, body;
    std::vector<uint32_t> pointOf;
};

std::pair<BUVector3, BUVector3> MainBox(const Model& model)
{
    constexpr float kGap = 3, kMostStray = .05f;
    struct Triangle
    {
        BUVector3 low, high, middle;
        float area, away = 0;
    };
    std::vector<Triangle> triangles;
    double total = 0;
    for (const Mesh& mesh : model.meshes)
        for (size_t i = 0; i < mesh.triangles.size(); i += 3)
        {
            const BUVector3 a = mesh.vertices[mesh.triangles[i]].position,
                            b = mesh.vertices[mesh.triangles[i + 1]].position,
                            c = mesh.vertices[mesh.triangles[i + 2]].position;
            Triangle one{a, a, a / 3 + b / 3 + c / 3, ((b - a) ^ (c - a)).Length()};
            for (const BUVector3& p : {b, c})
            {
                one.low.Min(p);
                one.high.Max(p);
            }
            if (!std::isfinite(one.area))
                throw std::runtime_error("The model has no surface.");
            triangles.push_back(one);
            total += one.area;
        }
    const auto median = [&](const auto& value)
    {
        std::vector<std::pair<float, float>> values;
        for (const Triangle& one : triangles)
            values.emplace_back(value(one), one.area);
        std::sort(values.begin(), values.end());
        double sum = 0;
        for (const auto& [place, area] : values)
            if ((sum += area) * 2 >= total)
                return place;
        return 0.f;
    };
    const BUVector3 center(median([](const Triangle& one) { return one.middle.x; }),
                           median([](const Triangle& one) { return one.middle.y; }),
                           median([](const Triangle& one) { return one.middle.z; }));
    for (Triangle& one : triangles)
        one.away = (one.middle - center).Length();
    std::sort(triangles.begin(), triangles.end(),
              [](const Triangle& a, const Triangle& b) { return a.away < b.away; });
    double left = total;
    float reach = median([](const Triangle& one) { return one.away; });
    BUVector3 low(INFINITY, INFINITY, INFINITY), high = -low;
    for (const Triangle& one : triangles)
    {
        if (one.away > reach * kGap && left < total * kMostStray)
            break;
        reach = std::max(reach, one.away);
        left -= one.area;
        low.Min(one.low);
        high.Max(one.high);
    }
    return {low, high};
}

Welded Weld(const Model& model)
{
    Welded result;
    for (const Mesh& mesh : model.meshes)
    {
        if (mesh.triangles.size() % 3)
            throw std::runtime_error("The mesh " + mesh.name + " has a triangle that is cut off.");
        for (const uint32_t vertex : mesh.triangles)
            if (vertex >= mesh.vertices.size())
                throw std::runtime_error("The mesh " + mesh.name + " has a triangle with a vertex that is not there.");
        for (const Vertex& vertex : mesh.vertices)
        {
            const BUVector3& p = vertex.position;
            if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                throw std::runtime_error("The mesh " + mesh.name + " has a vertex without a place.");
        }
    }
    constexpr float kFarthest = 1e4f, kEdge = 1e-4f;
    const auto [low, high] = MainBox(model);
    const float size = (high - low).Length();
    if (!(size > 0) || !std::isfinite(size))
        throw std::runtime_error("The model has no surface.");
    std::map<std::array<int32_t, 3>, uint32_t> known;
    std::vector<BUVector3> faceNormals;
    for (const Mesh& mesh : model.meshes)
    {
        const size_t first = result.pointOf.size();
        for (const Vertex& vertex : mesh.vertices)
        {
            BUVector3 p = (vertex.position - low) / size;
            p.Max({-kFarthest, -kFarthest, -kFarthest});
            p.Min({kFarthest, kFarthest, kFarthest});
            const auto [found, isNew] = known.try_emplace(
                {int32_t(std::lround(p.x * 1e5f)), int32_t(std::lround(p.y * 1e5f)), int32_t(std::lround(p.z * 1e5f))},
                uint32_t(result.surface.points.size()));
            if (isNew)
                result.surface.points.push_back({p, {}});
            const float length = vertex.normal.Length();
            if (length > 0 && std::isfinite(length))
                result.surface.points[found->second].normal += vertex.normal / length;
            result.pointOf.push_back(found->second);
        }
        for (size_t i = 0; i < mesh.triangles.size(); i += 3)
        {
            const uint32_t* pointOf = &result.pointOf[first];
            const uint32_t a = pointOf[mesh.triangles[i]], b = pointOf[mesh.triangles[i + 1]],
                           c = pointOf[mesh.triangles[i + 2]];
            if (a != b && b != c && c != a)
                result.surface.triangles.insert(result.surface.triangles.end(), {a, b, c});
        }
    }
    std::vector<Sample>& points = result.surface.points;
    faceNormals.resize(points.size());
    for (size_t i = 0; i < result.surface.triangles.size(); i += 3)
    {
        const uint32_t* corner = &result.surface.triangles[i];
        const BUVector3 a = points[corner[0]].position;
        const BUVector3 normal = (points[corner[1]].position - a) ^ (points[corner[2]].position - a);
        for (size_t k = 0; k < 3; ++k)
            faceNormals[corner[k]] += normal;
    }
    for (size_t i = 0; i < points.size(); ++i)
        points[i].normal = points[i].normal.Length() > .1f ? Unit(points[i].normal) : Unit(faceNormals[i]);

    const BUVector3 most = (high - low) / size;
    const auto isInside = [&](uint32_t point)
    {
        const BUVector3& p = points[point].position;
        return p.x > -kEdge && p.y > -kEdge && p.z > -kEdge && p.x < most.x + kEdge && p.y < most.y + kEdge &&
               p.z < most.z + kEdge;
    };
    result.body.points = points;
    for (size_t i = 0; i < result.surface.triangles.size(); i += 3)
    {
        const uint32_t* corner = &result.surface.triangles[i];
        if (std::all_of(corner, corner + 3, isInside))
            result.body.triangles.insert(result.body.triangles.end(), corner, corner + 3);
    }
    return result;
}

Surface SuitSurface(const RZModelScene& original, size_t bones)
{
    Surface surface;
    InfluenceSum sum(bones);
    for (const RZModelScene::Part& part : original.parts)
    {
        const uint32_t first = uint32_t(surface.points.size());
        for (const RZModelScene::Vertex& vertex : part.vertices)
        {
            Sample sample;
            sample.position = {-vertex.position[0], vertex.position[1], vertex.position[2]};
            sample.normal = {-vertex.normal[0], vertex.normal[1], vertex.normal[2]};
            for (size_t i = 0; i < vertex.bones.size(); ++i)
            {
                if (!(vertex.weights[i] > 0))
                    continue;
                if (vertex.bones[i] >= bones)
                    throw std::runtime_error("The original model has a bone that the skeleton does not have.");
                sample.influences[i] = {vertex.bones[i], vertex.weights[i]};
            }
            sum.Add(sample.influences, 1);
            sample.influences = sum.Take();
            if (!(sample.influences[0].second > 0))
                throw std::runtime_error("The original model has a vertex without a bone.");
            surface.points.push_back(sample);
        }
        for (size_t i = 0; i + 2 < part.triangles.size(); i += 3)
            for (const size_t k : {0, 2, 1})
            {
                if (part.triangles[i + k] >= part.vertices.size())
                    throw std::runtime_error("The original model has a triangle with a vertex that is not there.");
                surface.triangles.push_back(first + part.triangles[i + k]);
            }
    }
    return surface;
}

std::pair<BUVector3, BUVector3> Box(const std::vector<Sample>& samples)
{
    BUVector3 low = samples.at(0).position, high = low;
    for (const Sample& sample : samples)
    {
        low.Min(sample.position);
        high.Max(sample.position);
    }
    return {low, high};
}

std::vector<Sample> Turned(std::vector<Sample> samples, const BUMatrix& turn)
{
    for (Sample& sample : samples)
    {
        sample.position = Move(turn, sample.position);
        sample.normal = Unit(turn.MultiplyMat3Vec3(sample.normal), sample.normal);
    }
    return samples;
}

template <class T>
std::vector<T> Every(const std::vector<T>& all, size_t count)
{
    std::vector<T> result;
    for (size_t i = 0; i < std::min(count, all.size()); ++i)
        result.push_back(all[i * all.size() / std::min(count, all.size())]);
    return result;
}

std::vector<Group> BodyValues(bool isMirrored)
{
    std::vector<Group> groups;
    for (uint32_t i = 0; i < kBodyValues; ++i)
        groups.push_back({i});
    for (uint32_t i = 0; i < kFirstFinger; ++i)
    {
        groups.push_back({Of(0, i)});
        if (isMirrored)
            groups.back().push_back(Of(1, i));
        else
            groups.push_back({Of(1, i)});
    }
    return groups;
}

struct Fit
{
    BUMatrix turn;
    Pose start{}, pose{};
    double error = 1;
    std::array<bool, 2> hasFingers{};
    bool isCrossed = false;
};

class ShapeFitter
{
public:
    ShapeFitter(const RZHierarchy& skeleton, const RZModelScene& original)
        : puppet(skeleton), suitSurface(SuitSurface(original, skeleton.bones.size())),
          suit(Scatter(suitSurface, 60000, skeleton.bones.size()))
    {
        const auto [low, high] = Box(suit);
        size = high.y - low.y;
    }

    Fit Find(const Surface& surface) const
    {
        const std::vector<Sample> mesh = Scatter(surface, 40000, 0);
        std::vector<Fit> fits = Starts(mesh);
        if (fits.empty())
            throw std::runtime_error(kNoPerson);
        const auto keep = [&](size_t suitCount, size_t meshCount, size_t steps, float wide, float narrow, size_t kept,
                              bool isMirrored)
        {
            const std::vector<Sample> some = Every(suit, suitCount);
            for (Fit& fit : fits)
            {
                const std::vector<Sample> others = Turned(Every(mesh, meshCount), fit.turn);
                const Fitter fitter{puppet, some, others, size};
                fitter.Improve(fit.pose, fit.start, BodyValues(isMirrored), steps, wide, narrow);
                fit.error = fitter.Error(fit.pose);
                fit.isCrossed = puppet.HasCrossedLegs(fit.pose);
            }
            std::stable_sort(fits.begin(), fits.end(), [](const Fit& a, const Fit& b) { return a.error < b.error; });
            const auto plain = std::find_if(fits.begin(), fits.end(), [](const Fit& fit) { return !fit.isCrossed; });
            if (plain != fits.end() && size_t(plain - fits.begin()) >= kept)
                std::swap(fits[kept - 1], *plain);
            fits.resize(std::min(fits.size(), kept));
        };
        keep(150, 200, 3, .15f, .08f, 24, true);
        keep(200, 300, 6, .1f, .05f, 6, false);
        keep(500, 800, 12, .06f, .025f, 2, false);
        keep(900, 1500, 12, .03f, .015f, 2, false);
        if (fits.size() > 1 && fits[0].isCrossed == fits[1].isCrossed)
            fits.pop_back();
        for (Fit& fit : fits)
            Finish(fit, mesh);
        Fit& best = *std::min_element(fits.begin(), fits.end(),
                                      [](const Fit& a, const Fit& b) { return a.error < b.error; });
        const double scale = BUVector3(best.turn.m[0][0], best.turn.m[0][1], best.turn.m[0][2]).Length() /
                             std::exp(best.pose[kScale]);
        if (best.error > kMostError || Area(surface) * scale * scale < Area(suitSurface) * kLeastArea)
            throw std::runtime_error(kNoPerson);
        const std::vector<Sample> placed = Turned(mesh, best.turn);
        for (uint32_t side = 0; side < 2; ++side)
            best.hasFingers[side] = FitHand(best.pose, placed, side);
        return best;
    }

    const Puppet puppet;
    const Surface suitSurface;
    const std::vector<Sample> suit;
    float size;

private:
    static constexpr double kMostError = .035, kStrain = .0005, kMostHandError = .046, kLeastArea = .45;
    static constexpr const char* kNoPerson =
        "The model has no skeleton, and its shape is not that of a standing person.";
    static constexpr float kRaises[] = {-.6f, 0, .65f, 1.6f}, kStrides[] = {-.35f, 0, .35f}, kMostHandTurn = 1.5f;

    std::vector<Fit> Starts(const std::vector<Sample>& all) const
    {
        const std::vector<Sample> mesh = Every(all, 4000);
        const std::vector<Sample> some = Every(suit, 2000);
        std::vector<std::pair<Pose, std::pair<BUVector3, BUVector3>>> poses;
        for (const float raise : kRaises)
        {
            Pose pose{};
            for (size_t s = 0; s < 2; ++s)
                pose[Of(s, kArmRaise)] = raise;
            poses.emplace_back(pose, Box(Posed(some, puppet.Places(pose))));
        }
        std::vector<Fit> fits;
        const BUVector3 x(1, 0, 0), z(0, 0, 1);
        for (const BUMatrix& up : {BUMatrix(), Turn(x, -kPi / 2), Turn(x, kPi / 2), Turn(x, kPi), Turn(z, kPi / 2),
                                   Turn(z, -kPi / 2)})
            for (size_t yaw = 0; yaw < 8; ++yaw)
            {
                Fit fit;
                fit.turn = Turn({0, 1, 0}, kPi / 4 * float(yaw)) * up;
                const auto [low, high] = Box(Turned(mesh, fit.turn));
                const float height = high.y - low.y;
                if (!(height > .05f))
                    continue;
                for (const auto& [pose, box] : poses)
                {
                    const float scale = (box.second.y - box.first.y) / height;
                    const BUVector3 from = (low + high) * .5f, to = (box.first + box.second) * .5f;
                    Fit one = fit;
                    one.turn = Anchored(Stretch({}, 0, scale) * fit.turn, {}, to - from * scale);
                    one.start = one.pose = pose;
                    fits.push_back(one);
                }
            }
        return fits;
    }

    void Finish(Fit& fit, const std::vector<Sample>& mesh) const
    {
        const std::vector<Sample> some = Every(suit, 1500), others = Turned(Every(mesh, 2500), fit.turn);
        const Fitter fitter{puppet, some, others, size};
        for (uint32_t side = 0; side < 2; ++side)
        {
            FitLimb(fit.pose, fitter, side, kShoulderRise, kForeArmLength, kArmRaise, kRaises);
            FitLimb(fit.pose, fitter, side, kLegSpread, kCalfLength, kLegForward, kStrides);
        }
        fitter.Improve(fit.pose, fit.start, BodyValues(false), 12, .03f, .012f);
        fit.error = fitter.Error(fit.pose) + kStrain * Strain(fit);
        fit.isCrossed = puppet.HasCrossedLegs(fit.pose);
    }

    static double Strain(const Fit& fit)
    {
        const Pose looseness = Looseness();
        double sum = 0;
        for (uint32_t i = kHipWidth; i < kValues; ++i)
            sum += std::pow((fit.pose[i] - fit.start[i]) / looseness[i], 2) * (i < kBodyValues ? 1 : .5);
        return sum;
    }

    template <class Starts>
    static void FitLimb(Pose& result, const Fitter& all, uint32_t side, uint32_t first, uint32_t last, uint32_t changed,
                        const Starts& starts)
    {
        const std::vector<Sample> suit = Every(all.suit, 500), mesh = Every(all.mesh, 800);
        const Fitter fitter{all.puppet, suit, mesh, all.size};
        std::vector<Group> free;
        for (uint32_t i = first; i <= last; ++i)
            free.push_back({Of(side, i)});
        const Pose start = result;
        double least = fitter.Error(result);
        for (const float value : starts)
        {
            Pose pose = start;
            std::fill(&pose[Of(side, first)], &pose[Of(side, last)] + 1, 0.f);
            pose[Of(side, changed)] = value;
            fitter.Improve(pose, pose, free, 10, .08f, .025f);
            const double error = fitter.Error(pose);
            if (error < least * .97)
            {
                least = error;
                result = pose;
            }
        }
    }

    bool FitHand(Pose& result, const std::vector<Sample>& mesh, uint32_t side) const
    {
        const std::vector<Sample> posed = Posed(suit, puppet.Places(result));
        const Nearest near(posed, Fitter::kNormalSize * size * .3f);
        const auto isHand = [&](const Sample& sample)
        {
            float weight = 0;
            for (const auto& [bone, share] : sample.influences)
                weight += puppet.IsHand(bone, side) ? share : 0;
            return weight > .5f;
        };
        std::vector<Sample> hand, others;
        std::copy_if(suit.begin(), suit.end(), std::back_inserter(hand), isHand);
        for (const Sample& sample : mesh)
            if (isHand(suit[near.Find(sample.position, sample.normal).first]))
                others.push_back(sample);
        hand = Every(hand, 700);
        others = Every(others, 900);
        if (hand.size() < 50 || others.size() < 50)
            return false;
        std::vector<Group> free;
        for (uint32_t i = kHandRoll; i < kSideValues; ++i)
            free.push_back({Of(side, i)});
        const Fitter fitter{puppet, hand, others, size * .15f};
        Pose best = result;
        double least = fitter.Error(best);
        const std::vector<Group> palm(free.begin(), free.begin() + 4);
        for (const float roll : {0.f, -.6f, .6f, -1.2f, 1.2f})
            for (const float curl : {0.f, .9f})
            {
                Pose pose = result;
                pose[Of(side, kHandRoll)] = roll;
                for (uint32_t f = 1; f < kFingers; ++f)
                    pose[Of(side, kFirstFinger + 4 * f + kFingerBend)] =
                        pose[Of(side, kFirstFinger + 4 * f + kFingerCurl)] = curl;
                fitter.Improve(pose, pose, palm, 6, .3f, .15f);
                fitter.Improve(pose, pose, free, 20, .2f, .05f);
                const double error = fitter.Error(pose);
                const float turned = std::abs(pose[Of(side, kHandRoll)] - result[Of(side, kHandRoll)]);
                if (error < least && turned < kMostHandTurn)
                {
                    least = error;
                    best = pose;
                }
            }
        const bool hasFingers = least < kMostHandError;
        if (!hasFingers)
            std::fill(&best[Of(side, kFirstFinger)], &best[Of(side, kFirstFinger)] + 4 * kFingers, 0.f);
        result = best;
        return hasFingers;
    }
};

std::vector<std::vector<uint32_t>> Neighbours(const Surface& surface)
{
    std::vector<std::vector<uint32_t>> result(surface.points.size());
    for (size_t i = 0; i < surface.triangles.size(); ++i)
    {
        const uint32_t a = surface.triangles[i], b = surface.triangles[i % 3 == 2 ? i - 2 : i + 1];
        result[a].push_back(b);
        result[b].push_back(a);
    }
    for (std::vector<uint32_t>& list : result)
    {
        std::sort(list.begin(), list.end());
        list.erase(std::unique(list.begin(), list.end()), list.end());
    }
    return result;
}

void Smooth(std::vector<Influences>& influences, const std::vector<std::vector<uint32_t>>& neighbours,
            const std::vector<uint32_t>& moving, size_t steps, float own, size_t bones)
{
    InfluenceSum sum(bones);
    std::vector<Influences> next(moving.size());
    for (size_t step = 0; step < steps; ++step)
    {
        for (size_t i = 0; i < moving.size(); ++i)
        {
            const std::vector<uint32_t>& around = neighbours[moving[i]];
            sum.Add(influences[moving[i]], around.empty() ? 1 : own);
            for (const uint32_t other : around)
                sum.Add(influences[other], (1 - own) / float(around.size()));
            next[i] = sum.Take();
        }
        for (size_t i = 0; i < moving.size(); ++i)
            influences[moving[i]] = next[i];
    }
}

std::vector<bool> FindIslands(const std::vector<Influences>& influences, const Puppet& puppet,
                              const std::vector<std::vector<uint32_t>>& neighbours)
{
    constexpr size_t kSmall = 4;
    const size_t count = influences.size();
    std::vector<uint32_t> limbs;
    for (const Influences& one : influences)
        limbs.push_back(puppet.Limb(one[0].first));
    const auto spread = [&](bool isLimbOnly)
    {
        std::vector<uint32_t> piece(count, UINT32_MAX), reached;
        for (uint32_t i = 0; i < count; ++i)
        {
            if (piece[i] != UINT32_MAX)
                continue;
            piece[i] = i;
            reached = {i};
            while (!reached.empty())
            {
                const uint32_t from = reached.back();
                reached.pop_back();
                for (const uint32_t other : neighbours[from])
                    if (piece[other] == UINT32_MAX && (!isLimbOnly || limbs[other] == limbs[from]))
                    {
                        piece[other] = i;
                        reached.push_back(other);
                    }
            }
        }
        return piece;
    };
    const std::vector<uint32_t> shells = spread(false), patches = spread(true);
    std::vector<size_t> sizes(count);
    for (const uint32_t patch : patches)
        ++sizes[patch];
    std::map<std::pair<uint32_t, uint32_t>, size_t> largest;
    for (size_t i = 0; i < count; ++i)
    {
        size_t& most = largest[{shells[i], limbs[i]}];
        most = std::max(most, sizes[patches[i]]);
    }
    std::vector<bool> result;
    for (size_t i = 0; i < count; ++i)
        result.push_back(sizes[patches[i]] * kSmall < largest[{shells[i], limbs[i]}]);
    return result;
}

std::vector<Influences> TakeWeights(const Surface& mesh, const std::vector<Sample>& suit, const Puppet& puppet,
                                    float size)
{
    const size_t bones = puppet.joints.size();
    constexpr float kNormalSize = .03f, kClose = .04f, kFacing = .4f, kSmoothing = .006f;
    constexpr size_t kFillSteps = 60, kMostSmoothSteps = 40;
    const Nearest near(suit, kNormalSize * size);
    const std::vector<std::vector<uint32_t>> neighbours = Neighbours(mesh);
    std::vector<Influences> result;
    std::vector<uint32_t> reached, unsure;
    std::vector<bool> isDone;
    for (uint32_t i = 0; i < mesh.points.size(); ++i)
    {
        const Sample& point = mesh.points[i];
        const Sample& from = suit[near.Find(point.position, point.normal).first];
        result.push_back(from.influences);
        isDone.push_back((from.position - point.position).Length() < kClose * size &&
                         from.normal.Dot(point.normal) > kFacing);
    }
    const std::vector<bool> isIsland = FindIslands(result, puppet, neighbours);
    for (uint32_t i = 0; i < result.size(); ++i)
    {
        isDone[i] = isDone[i] && !isIsland[i];
        (isDone[i] ? reached : unsure).push_back(i);
    }
    for (size_t i = 0; i < reached.size(); ++i)
        for (const uint32_t other : neighbours[reached[i]])
            if (!isDone[other])
            {
                isDone[other] = true;
                result[other] = result[reached[i]];
                reached.push_back(other);
            }
    unsure.erase(std::remove_if(unsure.begin(), unsure.end(), [&](uint32_t i) { return !isDone[i]; }), unsure.end());
    Smooth(result, neighbours, unsure, kFillSteps, 0, bones);

    double length = 0;
    for (size_t i = 0; i < mesh.triangles.size(); i += 3)
        length += (mesh.points[mesh.triangles[i]].position - mesh.points[mesh.triangles[i + 1]].position).Length();
    const double edges = kSmoothing * size * double(mesh.triangles.size() / 3) / length;
    std::vector<uint32_t> all(mesh.points.size());
    std::iota(all.begin(), all.end(), 0);
    Smooth(result, neighbours, all, size_t(std::clamp(edges * edges * 2, 1., double(kMostSmoothSteps))), .5f, bones);
    return result;
}
} // namespace

void FitShape(Model& model, const RZHierarchy& skeleton, const RZModelScene& original)
{
    const size_t bones = skeleton.bones.size();
    model.notes.push_back("The model has no usable skeleton. Its pose and weights come from its shape.");
    Welded welded = Weld(model);
    const ShapeFitter fitter(skeleton, original);
    Fit fit = fitter.Find(welded.body);
    welded.surface.points = Turned(std::move(welded.surface.points), fit.turn);
    std::vector<Sample> suit = Posed(fitter.suit, fitter.puppet.Places(fit.pose));
    for (uint32_t side = 0; side < 2; ++side)
        if (!fit.hasFingers[side])
        {
            fitter.puppet.Stiffen(suit, side);
            model.notes.push_back(std::string("No fingers were found on the ") + (side ? "right" : "left") +
                                  " hand. It stays stiff.");
        }
    if (fit.isCrossed)
        model.notes.push_back("The legs seem to be crossed. Check them, as left and right may be swapped.");
    const std::vector<Influences> influences = TakeWeights(welded.surface, suit, fitter.puppet, fitter.size);

    for (const uint32_t value : {uint32_t(kTorsoDepth), uint32_t(kHeadScale), Of(0, kArmGirth), Of(1, kArmGirth),
                                 Of(0, kLegGirth), Of(1, kLegGirth)})
        fit.pose[value] = 0;
    std::vector<BUMatrix> places = fitter.puppet.Places(fit.pose);
    for (BUMatrix& place : places)
    {
        const std::optional<BUMatrix> inverse = gltf::TryInvert(place);
        if (!inverse)
            throw std::runtime_error("The skeleton could not be fitted into the model.");
        place = *inverse;
    }
    InfluenceSum sum(bones);
    size_t index = 0;
    for (Mesh& mesh : model.meshes)
        for (Vertex& vertex : mesh.vertices)
        {
            const uint32_t point = welded.pointOf[index++];
            sum.Add(influences[point], 1);
            const Influences four = sum.Take(4);
            const BUMatrix place = Blend(places, influences[point]);
            const Sample& from = welded.surface.points[point];
            const BUVector3 normal = Unit(fit.turn.MultiplyMat3Vec3(vertex.normal), from.normal);
            vertex.position = Move(place, from.position);
            vertex.normal = Unit(Cofactors(place).MultiplyMat3Vec3(normal), normal);
            for (size_t i = 0; i < Vertex::kMaxInfluences; ++i)
                std::tie(vertex.joints[i], vertex.weights[i]) = four[i];
        }
    model.joints.clear();
    for (size_t i = 0; i < bones; ++i)
        model.joints.push_back({skeleton.bones[i].name, skeleton.bones[i].parent, fitter.puppet.joints[i]});
}
} // namespace pkzlib::fit
