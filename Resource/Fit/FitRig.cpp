#include "FitRig.h"
#include "../../BaseUtils/BUCRC.h"
#include "FitMath.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>
#include <utility>

namespace pkzlib::fit
{
namespace
{
constexpr uint32_t kNone = UINT32_MAX;
constexpr size_t kFingers = 5, kFingerBones = 3, kMaxBranches = 8;
constexpr float kSnapCosine = .97f, kMinSegment = .02f, kMinLimb = .15f;
constexpr float kLevelCosine = .9962f, kSameGround = .01f;

enum class Role
{
    None,
    Hips,
    Spine,
    Neck,
    Head,
    Clavicle,
    UpperArm,
    ForeArm,
    Hand,
    Thigh,
    Leg,
    Calf,
    Foot,
    Toe,
    Thumb,
    Index,
    Middle,
    Ring,
    Pinky,
};

struct Meaning
{
    Role role = Role::None;
    int side = -1;
    bool isExact = false;
};

BUVector3 Without(const BUVector3& v, const BUVector3& axis) { return v - axis * v.Dot(axis); }

BUVector3 Mix(const BUVector3& a, const BUVector3& b, float t) { return a + (b - a) * t; }

float Along(const BUVector3& p, const BUVector3& a, const BUVector3& b)
{
    const BUVector3 d = b - a;
    return std::clamp((p - a).Dot(d) / std::max(d.LengthSquared(), 1e-12f), 0.f, 1.f);
}

BUQuaternion Turn(const BUVector3& axis, float angle)
{
    BUQuaternion out;
    const float s = std::sin(angle / 2);
    out.Set(axis.x * s, axis.y * s, axis.z * s, std::cos(angle / 2));
    return out;
}

BUQuaternion Align(const BUVector3& from, const BUVector3& to)
{
    const BUVector3 a = Unit(from), b = Unit(to);
    BUVector3 axis = a ^ b;
    if (axis.Length() < 1e-6f)
    {
        if (a.Dot(b) > 0)
            return Turn({0, 1, 0}, 0);
        axis = a ^ (std::abs(a.x) < .7f ? BUVector3(1, 0, 0) : BUVector3(0, 1, 0));
    }
    return Turn(Unit(axis), std::atan2((a ^ b).Length(), a.Dot(b)));
}

BUVector3 Rotate(const BUQuaternion& q, const BUVector3& v)
{
    BUVector3 out;
    q.Rotate(out, v);
    return out;
}

float AngleAround(const BUVector3& axis, const BUVector3& from, const BUVector3& to)
{
    const BUVector3 a = Without(from, axis), b = Without(to, axis);
    if (a.Length() < 1e-6f || b.Length() < 1e-6f)
        return 0;
    return std::atan2((a ^ b).Dot(axis), a.Dot(b));
}

class Names
{
public:
    static Meaning Read(std::string name)
    {
        const size_t space = name.find_last_of(":|");
        if (space != std::string::npos)
            name.erase(0, space + 1);
        for (const unsigned char c : name)
            if (c >= 0x80)
                return ReadJapanese(name);
        std::vector<std::string> words = Split(name);
        Meaning out;
        std::vector<std::string> rest;
        for (const std::string& word : words)
        {
            static const std::set<std::string> kNoBones = {
                "ik",   "twist", "twst", "roll",   "pole",   "end",    "nub",    "ctrl",  "control", "target",
                "goal", "aim",   "tip",  "helper", "socket", "effector", "fk",   "mch",   "org",     "adjust"};
            static const std::set<std::string> kNoise = {
                "bip",  "bone", "cc",  "base",  "j",   "c",    "def",    "mixamorig", "valve", "biped", "valvebiped",
                "jnt",  "jt",   "b",   "joint", "rig", "skel", "skeleton", "armature", "m",    "bn",    "bind",
                "main", "sk",   "bend", "center", "x", "deform"};
            if (kNoBones.count(word))
                return {};
            const int side = word == "l" || word == "left" || word == "lt" || word == "lf"    ? 0
                             : word == "r" || word == "right" || word == "rt" || word == "rg" ? 1
                                                                                              : -1;
            if (side >= 0 && out.side < 0)
                out.side = side;
            else if (side < 0 && !kNoise.count(word))
                rest.push_back(word);
        }
        size_t best = 0, used = 0;
        for (size_t first = 0; first < rest.size(); ++first)
        {
            std::string text;
            for (size_t last = first; last < rest.size() && last < first + 3; ++last)
            {
                text += rest[last];
                const Role role = Alias(text, out.side);
                const size_t rank = role >= Role::Thumb ? 100 + text.size() : text.size();
                if (role != Role::None && rank > best)
                {
                    best = rank;
                    used = last - first + 1;
                    out.role = role;
                }
            }
        }
        if (out.role == Role::None && rest.size() == 1 && out.side < 0)
            return ReadJoined(rest[0]);
        out.isExact = used == rest.size();
        if (out.role >= Role::Thumb)
            out.isExact = true;
        return out;
    }

private:
    static std::vector<std::string> Split(const std::string& name)
    {
        std::vector<std::string> words;
        std::string word;
        const auto finish = [&]
        {
            if (!word.empty())
                words.push_back(word);
            word.clear();
        };
        const auto isUpper = [](char c) { return c >= 'A' && c <= 'Z'; };
        const auto isLower = [](char c) { return c >= 'a' && c <= 'z'; };
        for (size_t i = 0; i < name.size(); ++i)
        {
            const char c = name[i];
            if (!isUpper(c) && !isLower(c))
            {
                finish();
                continue;
            }
            const bool begins = isUpper(c) && i && (isLower(name[i - 1]) ||
                                                    (isUpper(name[i - 1]) && i + 1 < name.size() && isLower(name[i + 1])));
            if (begins)
                finish();
            word += isUpper(c) ? char(c - 'A' + 'a') : c;
        }
        finish();
        return words;
    }

    static Meaning ReadJoined(const std::string& word)
    {
        for (const auto& [text, side] : std::initializer_list<std::pair<std::string, int>>{
                 {"left", 0}, {"right", 1}, {"l", 0}, {"r", 1}})
        {
            if (word.size() <= text.size())
                continue;
            Role role = Role::None;
            if (word.compare(0, text.size(), text) == 0)
                role = Alias(word.substr(text.size()), side);
            if (role == Role::None && word.compare(word.size() - text.size(), text.size(), text) == 0)
                role = Alias(word.substr(0, word.size() - text.size()), side);
            if (role != Role::None)
                return {role, side, true};
        }
        return {};
    }

    static Role Alias(const std::string& text, int side)
    {
        static const std::map<std::string, Role> kAliases = {
            {"hips", Role::Hips}, {"hip", Role::Hips}, {"pelvis", Role::Hips}, {"lowertorso", Role::Hips},
            {"spine", Role::Spine}, {"chest", Role::Spine}, {"upperchest", Role::Spine}, {"torso", Role::Spine},
            {"abdomen", Role::Spine}, {"waist", Role::Spine}, {"uppertorso", Role::Spine}, {"stomach", Role::Spine},
            {"ribcage", Role::Spine}, {"belly", Role::Spine}, {"upperbody", Role::Spine}, {"lowerbody", Role::Hips},
            {"neck", Role::Neck}, {"head", Role::Head}, {"skull", Role::Head},
            {"clavicle", Role::Clavicle}, {"clav", Role::Clavicle}, {"shoulder", Role::Clavicle},
            {"collar", Role::Clavicle}, {"collarbone", Role::Clavicle}, {"scapula", Role::Clavicle},
            {"arm", Role::UpperArm}, {"upperarm", Role::UpperArm}, {"uparm", Role::UpperArm},
            {"armupper", Role::UpperArm}, {"shldr", Role::UpperArm}, {"bicep", Role::UpperArm},
            {"humerus", Role::UpperArm}, {"forearm", Role::ForeArm}, {"lowerarm", Role::ForeArm},
            {"lowarm", Role::ForeArm}, {"armlower", Role::ForeArm}, {"elbow", Role::ForeArm}, {"hand", Role::Hand},
            {"wrist", Role::Hand}, {"thigh", Role::Thigh}, {"upleg", Role::Thigh}, {"upperleg", Role::Thigh},
            {"legupper", Role::Thigh}, {"femur", Role::Thigh}, {"leg", Role::Leg}, {"calf", Role::Calf},
            {"shin", Role::Calf}, {"lowerleg", Role::Calf}, {"lowleg", Role::Calf}, {"leglower", Role::Calf},
            {"knee", Role::Calf}, {"tibia", Role::Calf}, {"foot", Role::Foot}, {"ankle", Role::Foot},
            {"toe", Role::Toe}, {"toes", Role::Toe}, {"toebase", Role::Toe}, {"ball", Role::Toe},
            {"thumb", Role::Thumb}, {"index", Role::Index}, {"middle", Role::Middle}, {"mid", Role::Middle},
            {"ring", Role::Ring}, {"pinky", Role::Pinky}, {"pinkie", Role::Pinky}, {"little", Role::Pinky}};
        const auto found = kAliases.find(text);
        if (found == kAliases.end())
            return Role::None;
        if (found->second == Role::Hips && side >= 0 && text == "hip")
            return Role::Thigh;
        const bool isFinger = found->second >= Role::Thumb;
        return isFinger && side < 0 ? Role::None : found->second;
    }

    static Meaning ReadJapanese(const std::string& name)
    {
        const auto has = [&](const char* text) { return name.find(text) != std::string::npos; };
        for (const char* text : {"IK", "ＩＫ", "捩", "キャンセル", "ダミー", "指先"})
            if (has(text))
                return {};
        static const std::vector<std::pair<const char*, Role>> kParts = {
            {"親指", Role::Thumb},    {"人指", Role::Index},    {"人差", Role::Index},   {"中指", Role::Middle},
            {"薬指", Role::Ring},     {"小指", Role::Pinky},    {"つま先", Role::Toe},   {"足先", Role::Toe},
            {"爪先", Role::Toe},      {"足首", Role::Foot},     {"手首", Role::Hand},    {"ひざ", Role::Calf},
            {"膝", Role::Calf},       {"足", Role::Thigh},      {"ひじ", Role::ForeArm}, {"肘", Role::ForeArm},
            {"腕", Role::UpperArm},   {"肩", Role::Clavicle},   {"下半身", Role::Hips},  {"上半身", Role::Spine},
            {"首", Role::Neck},       {"頭", Role::Head}};
        Meaning out;
        out.side = has("左") ? 0 : has("右") ? 1 : -1;
        for (const auto& [text, role] : kParts)
        {
            const size_t at = name.find(text);
            if (at == std::string::npos)
                continue;
            out.role = role;
            std::string rest = name;
            rest.erase(at, std::string(text).size());
            for (const char* part : {"左", "右", "EX", "D"})
                if (const size_t place = rest.find(part); place != std::string::npos)
                    rest.erase(place, std::string(part).size());
            out.isExact = std::none_of(rest.begin(), rest.end(), [](char c) { return c >= 'A'; }) &&
                          (rest.empty() || static_cast<unsigned char>(rest[0]) < 0x80 || rest.compare(0, 2, "\xEF\xBC") == 0);
            break;
        }
        const bool isMiddle = out.role <= Role::Head;
        return isMiddle == (out.side < 0) ? out : Meaning{};
    }
};

struct Side
{
    uint32_t upperArm = kNone, foreArm = kNone, hand = kNone, thigh = kNone, calf = kNone, foot = kNone, toe = kNone;
    std::array<std::vector<uint32_t>, kFingers> fingers;
};

struct Rig
{
    uint32_t hips = kNone, chest = kNone, head = kNone;
    std::vector<uint32_t> spine, neck;
    std::array<Side, 2> sides;
    bool isNamed = false;
};

class Tree
{
public:
    explicit Tree(const Model& model) : joints(model.joints)
    {
        const size_t count = joints.size();
        children.resize(count);
        own.resize(count);
        centers.resize(count);
        depth.resize(count);
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t parent = joints[i].parent;
            if (parent == kNone)
                order.push_back(i);
            else if (parent < count)
                children[parent].push_back(i);
            else
                throw std::runtime_error("A joint of the model has no parent.");
        }
        for (size_t at = 0; at < order.size(); ++at)
            for (const uint32_t child : children[order[at]])
            {
                depth[child] = depth[order[at]] + 1;
                order.push_back(child);
            }
        if (order.size() != count)
            throw std::runtime_error("The joints of the model form a circle.");
        for (const Mesh& mesh : model.meshes)
            for (const Vertex& vertex : mesh.vertices)
                for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
                    if (vertex.weights[k] > 0)
                    {
                        if (vertex.joints[k] >= count)
                            throw std::runtime_error("A vertex of the model has a wrong joint.");
                        own[vertex.joints[k]] += vertex.weights[k];
                        centers[vertex.joints[k]] += vertex.position * vertex.weights[k];
                    }
        total = own;
        reach.resize(count);
        next.assign(count, kNone);
        std::vector<BUVector3> sums = centers;
        for (size_t at = count; at-- > 0;)
        {
            const uint32_t i = order[at], parent = joints[i].parent;
            if (parent == kNone)
                continue;
            total[parent] += total[i];
            sums[parent] += sums[i];
            const float length = total[i] > 0 ? reach[i] + Distance(i, parent) : 0;
            if (length > reach[parent])
            {
                reach[parent] = length;
                next[parent] = i;
            }
        }
        for (uint32_t i = 0; i < count; ++i)
        {
            centers[i] = own[i] > 0 ? centers[i] / float(own[i]) : joints[i].position;
            below.push_back(total[i] > 0 ? sums[i] / float(total[i]) : joints[i].position);
        }
    }

    const BUVector3& At(uint32_t i) const { return joints[i].position; }
    float Distance(uint32_t a, uint32_t b) const { return (At(a) - At(b)).Length(); }
    bool IsBelow(uint32_t joint, uint32_t above) const
    {
        while (joint != kNone && joint != above)
            joint = joints[joint].parent;
        return joint == above;
    }
    uint32_t Common(uint32_t a, uint32_t b) const
    {
        while (a != b && a != kNone && b != kNone)
            (depth[a] >= depth[b] ? a : b) = joints[depth[a] >= depth[b] ? a : b].parent;
        return a == b ? a : kNone;
    }
    std::vector<uint32_t> Between(uint32_t above, uint32_t joint) const
    {
        std::vector<uint32_t> path;
        if (joint == kNone || !IsBelow(joint, above) || joint == above)
            return path;
        for (uint32_t i = joints[joint].parent; i != above && i != kNone; i = joints[i].parent)
            path.insert(path.begin(), i);
        return path;
    }
    std::vector<uint32_t> LongestPath(uint32_t joint) const
    {
        std::vector<uint32_t> path;
        for (; joint != kNone; joint = next[joint])
            path.push_back(joint);
        return path;
    }
    std::vector<uint32_t> Subtree(uint32_t joint) const
    {
        std::vector<uint32_t> list = {joint};
        for (size_t at = 0; at < list.size(); ++at)
            list.insert(list.end(), children[list[at]].begin(), children[list[at]].end());
        return list;
    }

    const std::vector<Joint>& joints;
    std::vector<std::vector<uint32_t>> children;
    std::vector<uint32_t> order, next;
    std::vector<size_t> depth;
    std::vector<double> own, total;
    std::vector<float> reach;
    std::vector<BUVector3> centers, below;
};

class Finder
{
public:
    explicit Finder(const Tree& tree) : tree(tree)
    {
        for (const Joint& joint : tree.joints)
            names.push_back(Names::Read(joint.name));
    }

    std::optional<Rig> Find()
    {
        for (const bool isNamed : {true, false})
        {
            Rig rig;
            rig.isNamed = isNamed;
            if ((isNamed ? FindByName(rig) : FindByShape(rig)) && Complete(rig) && IsHuman(rig))
                return rig;
        }
        return std::nullopt;
    }

    const std::vector<Meaning>& Meanings() const { return names; }

private:
    uint32_t Pick(std::initializer_list<Role> roles, int side, uint32_t above = kNone) const
    {
        for (const Role role : roles)
        {
            uint32_t best = kNone;
            for (const uint32_t i : tree.order)
            {
                if (names[i].role != role || names[i].side != side || !(tree.total[i] > 0) ||
                    (above != kNone && (i == above || !tree.IsBelow(i, above))))
                    continue;
                const bool isBetter = best == kNone || (names[i].isExact != names[best].isExact
                                                            ? names[i].isExact
                                                            : !tree.IsBelow(i, best) && tree.total[i] > tree.total[best]);
                if (isBetter)
                    best = i;
            }
            if (best != kNone)
                return best;
        }
        return kNone;
    }

    bool FindByName(Rig& rig) const
    {
        for (int side = 0; side < 2; ++side)
        {
            Side& to = rig.sides[size_t(side)];
            const auto below = [&](std::initializer_list<Role> roles, uint32_t above)
            {
                const uint32_t found = Pick(roles, side, above);
                return found != kNone ? found : Pick(roles, side);
            };
            to.upperArm = Pick({Role::UpperArm, Role::Clavicle}, side);
            to.foreArm = below({Role::ForeArm}, to.upperArm);
            to.hand = below({Role::Hand}, to.foreArm);
            to.thigh = Pick({Role::Thigh}, side);
            if (to.thigh == kNone)
                to.thigh = Pick({Role::Leg}, side);
            to.calf = below({Role::Calf, Role::Leg}, to.thigh);
            to.foot = below({Role::Foot}, to.calf);
            for (const uint32_t joint : {to.upperArm, to.foreArm, to.hand, to.thigh, to.calf, to.foot})
                if (joint == kNone)
                    return false;
            to.toe = below({Role::Toe}, to.foot);
        }
        rig.head = Pick({Role::Head}, -1);
        return true;
    }

    std::vector<uint32_t> Branches(uint32_t joint, float size) const
    {
        std::vector<uint32_t> list;
        for (const uint32_t child : tree.children[joint])
            if (tree.total[child] > 0 && Length(child) > size * kMinLimb)
                list.push_back(child);
        std::stable_sort(list.begin(), list.end(), [&](uint32_t a, uint32_t b) { return Length(a) > Length(b); });
        if (list.size() > kMaxBranches)
            list.resize(kMaxBranches);
        return list;
    }

    float Length(uint32_t child) const { return tree.reach[child]; }

    struct Pair
    {
        uint32_t at, a, b;
        float score;
    };

    std::vector<Pair> Pairs(float size) const
    {
        std::vector<Pair> pairs;
        for (const uint32_t joint : tree.order)
        {
            const std::vector<uint32_t> list = Branches(joint, size);
            for (size_t i = 0; i < list.size(); ++i)
                for (size_t k = i + 1; k < list.size(); ++k)
                {
                    const float a = Length(list[i]), b = Length(list[k]);
                    const BUVector3 from = tree.At(tree.LongestPath(list[i]).back());
                    const BUVector3 to = tree.At(tree.LongestPath(list[k]).back());
                    const float weight = float(std::min(tree.total[list[i]], tree.total[list[k]]) /
                                               std::max(tree.total[list[i]], tree.total[list[k]]));
                    if (b < a * .8f || weight < .4f || (from - to).Length() < size * .05f)
                        continue;
                    pairs.push_back({joint, list[i], list[k], (a + b) / size * (b / a) * (.5f + weight / 2)});
                }
        }
        std::stable_sort(pairs.begin(), pairs.end(), [](const Pair& a, const Pair& b) { return a.score > b.score; });
        if (pairs.size() > 64)
            pairs.resize(64);
        return pairs;
    }

    bool FindByShape(Rig& rig) const
    {
        BUVector3 low, high;
        bool isFirst = true;
        for (const uint32_t i : tree.order)
        {
            if (!(tree.total[i] > 0))
                continue;
            if (isFirst)
                low = high = tree.At(i);
            isFirst = false;
            low.Min(tree.At(i));
            high.Max(tree.At(i));
        }
        const float size = (high - low).Length();
        if (!(size > 0))
            return false;
        const std::vector<Pair> pairs = Pairs(size);
        float best = 0;
        for (const Pair& legs : pairs)
            for (const Pair& arms : pairs)
            {
                if (legs.at == arms.at || tree.IsBelow(arms.at, legs.a) || tree.IsBelow(arms.at, legs.b) ||
                    tree.IsBelow(legs.at, arms.a) || tree.IsBelow(legs.at, arms.b))
                    continue;
                Rig found;
                const uint32_t armRoots[] = {arms.a, arms.b}, legRoots[] = {legs.a, legs.b};
                bool isFine = true;
                for (size_t side = 0; side < 2 && isFine; ++side)
                {
                    Side& to = found.sides[side];
                    isFine = Limb(armRoots[side], true, to.upperArm, to.foreArm, to.hand) &&
                             Limb(legRoots[side], false, to.thigh, to.calf, to.foot);
                }
                while (isFine && SkipClavicles(found))
                    continue;
                if (!isFine || !Complete(found) || !IsHuman(found))
                    continue;
                const float score = (legs.score + arms.score) * Likeness(found);
                if (score <= best)
                    continue;
                best = score;
                rig.sides = found.sides;
            }
        return best > 0;
    }

    float Likeness(const Rig& rig) const
    {
        const Side &a = rig.sides[0], &b = rig.sides[1];
        const float arm = tree.Distance(a.upperArm, a.foreArm) + tree.Distance(a.foreArm, a.hand);
        const float leg = tree.Distance(a.thigh, a.calf) + tree.Distance(a.calf, a.foot);
        const float spread = tree.Distance(a.hand, b.hand) / tree.Distance(a.upperArm, b.upperArm) - 1;
        const float off = std::log(arm / leg / .6f);
        const bool hasFingers = !a.fingers[1].empty() && !b.fingers[1].empty();
        return std::exp(-off * off) * (.5f + .5f * std::clamp(spread, 0.f, 1.f)) * (hasFingers ? 1.5f : 1.f);
    }

    bool SkipClavicles(Rig& rig) const
    {
        Side &a = rig.sides[0], &b = rig.sides[1];
        uint32_t next[2];
        for (size_t s = 0; s < 2; ++s)
        {
            const Side& side = rig.sides[s];
            const std::vector<uint32_t> between = tree.Between(side.upperArm, side.foreArm);
            if (between.empty() ||
                tree.Distance(between[0], side.foreArm) < .4f * tree.Distance(side.foreArm, side.hand))
                return false;
            next[s] = between[0];
        }
        if (tree.Distance(a.upperArm, b.upperArm) > .5f * tree.Distance(next[0], next[1]))
            return false;
        a.upperArm = next[0];
        b.upperArm = next[1];
        return true;
    }

    bool Limb(uint32_t root, bool isArm, uint32_t& first, uint32_t& second, uint32_t& third) const
    {
        std::vector<uint32_t> path = tree.LongestPath(root);
        size_t fixed = 0;
        if (isArm)
            for (size_t i = 2; i < path.size() && !fixed; ++i)
            {
                size_t fingers = 0;
                for (const uint32_t child : tree.children[path[i]])
                    fingers += tree.total[child] > 0 && tree.reach[child] > 0 ? 1 : 0;
                if (fingers >= 3)
                    fixed = i;
            }
        if (path.size() > 24)
            path.resize(24);
        float best = 0;
        for (size_t c = 2; c < path.size(); ++c)
        {
            if (fixed && c != fixed)
                continue;
            for (size_t b = 1; b < c; ++b)
                for (size_t a = 0; a < b; ++a)
                {
                    const float upper = tree.Distance(path[a], path[b]), lower = tree.Distance(path[b], path[c]);
                    if (!(upper > 0 && lower > 0))
                        continue;
                    const float whole = tree.reach[root];
                    const float upperPath = tree.reach[path[a]] - tree.reach[path[b]];
                    const float lowerPath = tree.reach[path[b]] - tree.reach[path[c]];
                    const float straight = upper / upperPath * lower / lowerPath;
                    const float score = std::min(upper, lower) / std::max(upper, lower) * straight * straight *
                                        std::sqrt((upperPath + lowerPath) / whole);
                    if (score > best * 1.0001f)
                    {
                        best = score;
                        first = path[a];
                        second = path[b];
                        third = path[c];
                    }
                }
        }
        return best > .2f;
    }

    bool Complete(Rig& rig) const
    {
        const Side &a = rig.sides[0], &b = rig.sides[1];
        rig.chest = tree.Common(a.upperArm, b.upperArm);
        const uint32_t legs = tree.Common(a.thigh, b.thigh);
        for (const Side& side : rig.sides)
            if (side.upperArm == side.foreArm || side.foreArm == side.hand || side.thigh == side.calf ||
                side.calf == side.foot || rig.chest == side.upperArm || legs == side.thigh)
                return false;
        rig.hips = rig.chest != kNone && legs != kNone ? tree.Common(rig.chest, legs) : kNone;
        if (rig.hips != kNone && rig.hips == rig.chest && !(tree.own[rig.hips] > 0))
            rig.hips = rig.chest = kNone;
        const BUVector3 up = Middle(a.thigh, b.thigh) - Middle(a.foot, b.foot);
        if (rig.head == kNone && rig.chest != kNone)
            rig.head = FindHead(rig, up);
        if (rig.head == kNone)
            return false;

        rig.spine.clear();
        rig.neck.clear();
        if (rig.hips != kNone && rig.chest != rig.hips)
        {
            rig.spine = tree.Between(rig.hips, rig.chest);
            rig.spine.push_back(rig.chest);
        }
        if (rig.hips != kNone && names[rig.hips].role == Role::Spine && rig.isNamed)
        {
            rig.spine.insert(rig.spine.begin(), rig.hips);
        }
        if (rig.chest != kNone)
            rig.neck = tree.Between(rig.chest, rig.head);
        const auto isNeck = [&](uint32_t i) { return names[i].role == Role::Neck; };
        if (rig.spine.size() > 1)
        {
            const float above = (tree.At(rig.chest) - Middle(a.upperArm, b.upperArm)).Dot(Unit(up));
            const bool isHigh = rig.neck.empty() && above > .01f * Height(rig);
            if (rig.isNamed ? isNeck(rig.chest) : isHigh)
            {
                rig.spine.pop_back();
                rig.neck.insert(rig.neck.begin(), rig.chest);
            }
        }
        if (rig.isNamed)
            while (rig.neck.size() > 1 && names[rig.neck[0]].role == Role::Spine)
            {
                rig.spine.push_back(rig.neck[0]);
                rig.neck.erase(rig.neck.begin());
            }
        for (Side& side : rig.sides)
        {
            FindToe(side, up);
            FindFingers(side, rig.isNamed && rig.chest == kNone);
        }
        return true;
    }

    uint32_t FindHead(const Rig& rig, const BUVector3& up) const
    {
        uint32_t best = kNone;
        double most = 0;
        for (const uint32_t child : tree.children[rig.chest])
        {
            bool isLimb = !(tree.total[child] > 0);
            for (const Side& side : rig.sides)
                isLimb = isLimb || tree.IsBelow(side.upperArm, child) || tree.IsBelow(side.thigh, child);
            const float rise = (tree.below[child] - tree.At(rig.chest)).Dot(up);
            if (!isLimb && rise > 0 && tree.total[child] > most)
            {
                most = tree.total[child];
                best = child;
            }
        }
        if (best == kNone)
            return kNone;
        uint32_t head = best;
        for (uint32_t i = best, step = 0; i != kNone && step < 6; ++step)
        {
            if (tree.own[i] > tree.own[head] * (step == 1 ? .8 : 1.2))
                head = i;
            uint32_t heaviest = kNone;
            for (const uint32_t child : tree.children[i])
                if (heaviest == kNone || tree.total[child] > tree.total[heaviest])
                    heaviest = child;
            i = heaviest;
        }
        while (head != best && tree.Distance(head, tree.joints[head].parent) < up.Length() * .01f)
            head = tree.joints[head].parent;
        return head;
    }

    void FindToe(Side& side, const BUVector3& up) const
    {
        if (side.toe != kNone)
            return;
        float best = tree.Distance(side.calf, side.foot) * .1f;
        for (const uint32_t child : tree.children[side.foot])
        {
            const float length = Without(tree.At(child) - tree.At(side.foot), Unit(up)).Length();
            if (length > best)
            {
                best = length;
                side.toe = child;
            }
        }
    }

    static bool IsFinger(Role role) { return role >= Role::Thumb; }

    void FindFingers(Side& side, bool isFlat) const
    {
        if (isFlat)
            for (const uint32_t joint : tree.order)
                if (IsFinger(names[joint].role) && names[joint].side == names[side.hand].side)
                {
                    std::vector<uint32_t>& chain = side.fingers[size_t(names[joint].role) - size_t(Role::Thumb)];
                    const auto after = std::find_if(chain.begin(), chain.end(), [&](uint32_t other)
                                                    { return tree.Distance(other, side.hand) >
                                                             tree.Distance(joint, side.hand); });
                    if (tree.own[joint] > 0)
                        chain.insert(after, joint);
                }
        const std::vector<uint32_t> hand = tree.Subtree(side.hand);
        std::vector<std::vector<uint32_t>> loose;
        for (const uint32_t first : hand)
        {
            if (first == side.hand)
                continue;
            const Role role = names[first].role, parentRole = names[tree.joints[first].parent].role;
            if (IsFinger(role) && parentRole != role)
            {
                std::vector<uint32_t>& chain = side.fingers[size_t(role) - size_t(Role::Thumb)];
                if (chain.empty())
                    chain = Chain(first, role);
            }
            else if (tree.joints[first].parent == side.hand && !IsFinger(role))
                loose.push_back(Chain(first, Role::None));
        }
        const auto trim = [&](std::vector<uint32_t>& chain)
        {
            while (!chain.empty() && !(tree.own[chain.back()] > 0))
                chain.pop_back();
        };
        for (std::vector<uint32_t>& chain : side.fingers)
            trim(chain);
        for (std::vector<uint32_t>& chain : loose)
            trim(chain);
        const bool hasNames = std::any_of(side.fingers.begin(), side.fingers.end(),
                                          [](const std::vector<uint32_t>& chain) { return !chain.empty(); });
        if (!hasNames)
            SortFingers(side, loose);
        const float palm = tree.Distance(side.foreArm, side.hand);
        for (size_t f = 0; f < kFingers; ++f)
        {
            std::vector<uint32_t>& chain = side.fingers[f];
            if (f && chain.size() >= 4 && tree.Distance(side.hand, chain[0]) < .45f * tree.Distance(side.hand, chain[1]))
                chain.erase(chain.begin());
            if (chain.size() > kFingerBones + 1)
                chain.resize(kFingerBones + 1);
            for (size_t i = 1; i < chain.size(); ++i)
                if (tree.Distance(chain[i - 1], chain[i]) < palm * .005f)
                    chain.resize(i);
        }
    }

    std::vector<uint32_t> Chain(uint32_t first, Role role) const
    {
        std::vector<uint32_t> chain = {first};
        while (chain.size() < 8)
        {
            uint32_t best = kNone;
            for (const uint32_t child : tree.children[chain.back()])
            {
                const bool fits = role == Role::None || names[child].role == role || names[child].role == Role::None;
                if (fits && tree.Distance(child, chain.back()) > 0 &&
                    (best == kNone || Rank(child, role) > Rank(best, role)))
                    best = child;
            }
            if (best == kNone)
                return chain;
            chain.push_back(best);
        }
        return chain;
    }

    std::tuple<bool, float, double> Rank(uint32_t joint, Role role) const
    {
        return {role != Role::None && names[joint].role == role, tree.reach[joint], tree.total[joint]};
    }

    void SortFingers(Side& side, std::vector<std::vector<uint32_t>>& chains) const
    {
        chains.erase(std::remove_if(chains.begin(), chains.end(), [&](const std::vector<uint32_t>& chain)
                                    { return chain.size() < 2 || !(tree.total[chain[0]] > 0); }),
                     chains.end());
        if (chains.size() < 3)
            return;
        std::stable_sort(chains.begin(), chains.end(), [&](const auto& a, const auto& b)
                         { return tree.reach[a[0]] > tree.reach[b[0]]; });
        if (chains.size() > kFingers)
            chains.resize(kFingers);
        const BUVector3 wrist = tree.At(side.hand);
        const auto knuckle = [&](size_t i) { return tree.At(chains[i].size() >= 4 ? chains[i][1] : chains[i][0]); };
        const auto tip = [&](size_t i) { return tree.At(chains[i].back()); };
        const BUVector3 away = Unit(wrist - tree.At(side.foreArm));
        size_t thumb = 0;
        float least = 0;
        for (size_t i = 0; i < chains.size(); ++i)
        {
            float gap = 1e30f;
            for (size_t k = 0; k < chains.size(); ++k)
                if (k != i)
                    gap = std::min(gap, (tip(i) - tip(k)).Length());
            const float score = gap / std::max((tip(i) - wrist).Dot(away), gap * .1f);
            if (score > least)
            {
                least = score;
                thumb = i;
            }
        }
        std::vector<std::pair<float, size_t>> places;
        for (size_t i = 0; i < chains.size(); ++i)
            if (i != thumb)
                places.emplace_back((knuckle(i) - knuckle(thumb)).Length(), i);
        BUVector3 across;
        float widest = -1;
        for (const auto& [ignored, a] : places)
            for (const auto& [other, b] : places)
                if ((knuckle(a) - knuckle(b)).Length() > widest)
                {
                    widest = (knuckle(a) - knuckle(b)).Length();
                    across = knuckle(b) - knuckle(a);
                }
        BUVector3 middle;
        for (const auto& [ignored, i] : places)
            middle += knuckle(i) / float(places.size());
        if ((tip(thumb) - middle).Dot(across) > 0)
            across = -across;
        for (auto& [place, i] : places)
            place = (knuckle(i) - middle).Dot(across);
        std::sort(places.begin(), places.end());
        side.fingers[0] = chains[thumb];
        for (size_t i = 0; i < places.size(); ++i)
            side.fingers[i + 1] = chains[places[i].second];
    }

    BUVector3 Middle(uint32_t a, uint32_t b) const { return Mix(tree.At(a), tree.At(b), .5f); }

    float Height(const Rig& rig) const
    {
        const Side &a = rig.sides[0], &b = rig.sides[1];
        return (tree.At(rig.head) - Middle(a.thigh, b.thigh)).Length() +
               (Middle(a.thigh, b.thigh) - Middle(a.foot, b.foot)).Length();
    }

    bool IsHuman(const Rig& rig) const
    {
        const Side &a = rig.sides[0], &b = rig.sides[1];
        const float height = Height(rig);
        if (!(height > 0) || !std::isfinite(height))
            return false;
        const auto fits = [&](uint32_t Side::*from, uint32_t Side::*to)
        {
            const float left = tree.Distance(a.*from, a.*to), right = tree.Distance(b.*from, b.*to);
            return std::min(left, right) > height * kMinSegment && std::max(left, right) < 1.6f * std::min(left, right) &&
                   std::max(left, right) < height;
        };
        const BUVector3 legs = Middle(a.thigh, b.thigh);
        const BUVector3 up = legs - Middle(a.foot, b.foot);
        const BUVector3 arms = Middle(a.upperArm, b.upperArm);
        const BUVector3 across = tree.At(a.upperArm) - tree.At(b.upperArm);
        const BUVector3 legsAcross = tree.At(a.thigh) - tree.At(b.thigh);
        const BUVector3 torso = arms - legs;
        return fits(&Side::upperArm, &Side::foreArm) && fits(&Side::foreArm, &Side::hand) &&
               fits(&Side::thigh, &Side::calf) && fits(&Side::calf, &Side::foot) &&
               across.Length() > height * kMinSegment && legsAcross.Length() > height * .01f &&
               Unit(up).Dot(torso) > .1f * height && Unit(up).Dot(tree.At(rig.head) - legs) > .15f * height &&
               std::abs(Unit(up).Dot(Unit(across))) < .5f &&
               std::abs(Unit(across).Dot(Unit(legsAcross))) > .7f;
    }

    const Tree& tree;
    std::vector<Meaning> names;
};

BUVector3 Thinnest(const std::vector<BUVector3>& points, float& flatness)
{
    BUVector3 middle;
    for (const BUVector3& p : points)
        middle += p / float(points.size());
    double m[3][3] = {}, axes[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
    for (const BUVector3& p : points)
    {
        const double d[] = {p.x - middle.x, p.y - middle.y, p.z - middle.z};
        for (int i = 0; i < 9; ++i)
            m[i / 3][i % 3] += d[i / 3] * d[i % 3];
    }
    for (int step = 0; step < 30; ++step)
    {
        const int p = step % 3 == 2 ? 1 : 0, q = step % 3 == 0 ? 1 : 2;
        if (std::abs(m[p][q]) < 1e-15)
            continue;
        const double angle = .5 * std::atan2(2 * m[p][q], m[q][q] - m[p][p]), c = std::cos(angle), s = std::sin(angle);
        for (int k = 0; k < 3; ++k)
            std::tie(m[k][p], m[k][q]) = std::pair(c * m[k][p] - s * m[k][q], s * m[k][p] + c * m[k][q]);
        for (int k = 0; k < 3; ++k)
        {
            std::tie(m[p][k], m[q][k]) = std::pair(c * m[p][k] - s * m[q][k], s * m[p][k] + c * m[q][k]);
            std::tie(axes[k][p], axes[k][q]) =
                std::pair(c * axes[k][p] - s * axes[k][q], s * axes[k][p] + c * axes[k][q]);
        }
    }
    int order[] = {0, 1, 2};
    std::sort(order, order + 3, [&](int a, int b) { return m[a][a] < m[b][b]; });
    const int thin = order[0];
    flatness = float(std::sqrt(m[order[1]][order[1]] / std::max(m[thin][thin], 1e-15)));
    return Unit({float(axes[0][thin]), float(axes[1][thin]), float(axes[2][thin])});
}

class Sole
{
public:
    static std::optional<BUQuaternion> Level(const std::vector<BUVector3>& points, const BUVector3& ankle)
    {
        if (points.empty())
            return std::nullopt;
        BUQuaternion turn = Turn({0, 1, 0}, 0);
        for (int step = 0; step < 10; ++step)
        {
            std::vector<BUVector3> turned;
            for (const BUVector3& p : points)
                turned.push_back(Rotate(turn, p - ankle));
            const std::optional<BUVector3> normal = Normal(turned);
            if (!normal)
                return std::nullopt;
            if (normal->y > .99999f)
                return IsFlat(turned) ? std::optional(turn) : std::nullopt;
            turn = Align(*normal, {0, 1, 0}) * turn;
        }
        return std::nullopt;
    }

private:
    static float Cross(const BUVector3& a, const BUVector3& b, const BUVector3& p)
    {
        return (b.z - a.z) * (p.x - a.x) - (b.x - a.x) * (p.z - a.z);
    }

    static std::optional<BUVector3> Normal(const std::vector<BUVector3>& points)
    {
        BUVector3 low = points[0], high = points[0];
        for (const BUVector3& p : points)
        {
            low = {std::min(low.x, p.x), std::min(low.y, p.y), std::min(low.z, p.z)};
            high = {std::max(high.x, p.x), std::max(high.y, p.y), std::max(high.z, p.z)};
        }
        const float size = (high - low).Length();
        const BUVector3 middle = Mix(low, high, .5f) + BUVector3(size * .013f, 0, size * .017f);
        const BUVector3 top(middle.x, high.y + size * 10, middle.z);
        std::array<BUVector3, 3> face = {top + BUVector3(0, 0, size * 4), top + BUVector3(size * 4, 0, -size * 2),
                                         top + BUVector3(-size * 4, 0, -size * 2)};
        for (int step = 0; step < 100; ++step)
        {
            const BUVector3 normal = Unit((face[1] - face[0]) ^ (face[2] - face[0]));
            BUVector3 next;
            float least = -size * 1e-4f;
            for (const BUVector3& p : points)
                if (const float height = (p - face[0]).Dot(normal); height < least)
                {
                    least = height;
                    next = p;
                }
            if (least == -size * 1e-4f)
            {
                const bool isReal = std::all_of(face.begin(), face.end(),
                                                [&](const BUVector3& p) { return p.y < high.y + size; });
                return isReal ? std::optional(normal) : std::nullopt;
            }
            for (size_t i = 0; i < 3; ++i)
            {
                const BUVector3 &a = face[i], &b = face[(i + 1) % 3];
                if (Cross(a, b, next) > 0 && Cross(b, next, middle) >= 0 && Cross(next, a, middle) >= 0)
                {
                    face = {a, b, next};
                    break;
                }
            }
        }
        return std::nullopt;
    }

    static bool IsFlat(const std::vector<BUVector3>& points)
    {
        float ground = 0;
        for (const BUVector3& p : points)
            ground = std::min(ground, p.y);
        std::array<std::array<float, 2>, 16> reach;
        reach.fill({-1e30f, -1e30f});
        const auto measure = [&](size_t kind, float limit)
        {
            for (const BUVector3& p : points)
                for (size_t i = 0; i < reach.size() && p.y - ground <= limit; ++i)
                {
                    const float angle = 2 * kPi * float(i) / float(reach.size());
                    reach[i][kind] = std::max(reach[i][kind], p.x * std::cos(angle) + p.z * std::sin(angle));
                }
        };
        measure(0, -ground / 2);
        float length = 0, width = 1e30f, sole = 0;
        for (size_t i = 0; i < reach.size() / 2; ++i)
        {
            const float size = reach[i][0] + reach[i + reach.size() / 2][0];
            length = std::max(length, size);
            width = std::min(width, size);
        }
        measure(1, length * .05f);
        for (size_t i = 0; i + 2 < points.size(); i += 3)
        {
            const BUVector3 &a = points[i], &b = points[i + 1], &c = points[i + 2];
            const BUVector3 area = ((b - a) ^ (c - a)) / 2;
            if (std::max({a.y, b.y, c.y}) - ground < length * .1f && std::abs(area.y) > .94f * area.Length())
                sole += std::abs(area.y);
        }
        return -ground < length && sole > length * std::max(width, length * .1f) * .3f &&
               std::all_of(reach.begin(), reach.end(),
                           [&](const std::array<float, 2>& r) { return r[0] - r[1] < length * .12f; });
    }
};

struct Move
{
    BUVector3 place;
    BUQuaternion turn;
    BUMatrix stretch;
};

struct Segment
{
    uint32_t parent = kNone;
    BUVector3 from, to, twistEnd, twistAxis;
    BUQuaternion turn = Turn({0, 1, 0}, 0);
    BUMatrix stretch;
    float twist = 0;

    Move At(const BUVector3& p) const
    {
        const BUQuaternion whole = twist != 0 ? Turn(twistAxis, twist * Along(p, from, twistEnd)) * turn : turn;
        return {to + Rotate(whole, stretch.MultiplyMat3Vec3(p - from)), whole, stretch};
    }
};

class Refit
{
public:
    Refit(Model& model, const RZHierarchy& skeleton, const Tree& tree, Rig rig, const std::vector<Meaning>& names)
        : model(model), skeleton(skeleton), tree(tree), rig(std::move(rig)), names(names)
    {
        for (const BUMatrix& matrix : skeleton.WorldPose(skeleton.BindPose()))
            bonePlaces.emplace_back(-matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
        for (uint32_t i = 0; i < skeleton.bones.size(); ++i)
        {
            bones.emplace(skeleton.bones[i].crc, i);
            bones[BUCRC().Generate(skeleton.bones[i].name)] = i;
        }
    }

    void Run()
    {
        FindBones();
        FindFrame();
        MapJoints();
        MeasureEnds();
        BuildCore();
        for (uint32_t side = 0; side < 2; ++side)
        {
            BuildArm(side);
            BuildLeg(side);
        }
        std::vector<Mesh> meshes = model.meshes;
        for (Mesh& mesh : meshes)
            for (Vertex& vertex : mesh.vertices)
                Fit(vertex);
        AddNotes();
        model.meshes = std::move(meshes);
        model.joints.clear();
        for (size_t i = 0; i < skeleton.bones.size(); ++i)
            model.joints.push_back({skeleton.bones[i].name, skeleton.bones[i].parent, bonePlaces[i]});
    }

private:
    enum Part : uint32_t
    {
        kHips,
        kSpine,
        kNeck,
        kHead,
        kClavicle = 4,
        kUpperArm,
        kForeArm,
        kHand,
        kThigh,
        kCalf,
        kFoot,
        kToe,
        kFinger,
        kSideSize = kFinger - kClavicle + kFingers * kFingerBones,
        kPartCount = kClavicle + 2 * kSideSize,
    };

    static uint32_t Of(uint32_t part, uint32_t side) { return part + side * kSideSize; }
    static uint32_t FingerPart(size_t finger, size_t bone, uint32_t side)
    {
        return Of(kFinger + uint32_t(finger * kFingerBones + bone), side);
    }

    uint32_t Bone(const std::string& name) const
    {
        const auto found = bones.find(BUCRC().Generate(name));
        return found == bones.end() ? kNone : found->second;
    }

    uint32_t NeedBone(const std::string& name) const
    {
        const uint32_t bone = Bone(name);
        if (bone == kNone)
            throw std::runtime_error("The skeleton of this suit has no bone " + name + ".");
        return bone;
    }

    void FindBones()
    {
        gameBones.assign(kPartCount, kNone);
        twists.resize(kPartCount);
        gameBones[kHips] = NeedBone("Bone_Hips");
        gameBones[kHead] = NeedBone("Bone_Head");
        gameBones[kNeck] = Bone("Bone_Neck");
        for (const char* letter : {"A", "B", "C", "D", "E"})
            if (const uint32_t bone = Bone(std::string("Bone_Spine_") + letter); bone != kNone)
                spineBones.push_back(bone);
        const uint32_t top = spineBones.empty() ? gameBones[kHips] : spineBones.back();
        gameBones[kSpine] = top;
        if (gameBones[kNeck] == kNone)
            gameBones[kNeck] = gameBones[kHead];
        for (uint32_t side = 0; side < 2; ++side)
        {
            const std::string end = side ? "_R" : "_L";
            const auto get = [&](Part part, const char* name) { gameBones[Of(part, side)] = NeedBone(name + end); };
            get(kUpperArm, "Bone_UpperArm");
            get(kForeArm, "Bone_ForeArm");
            get(kHand, "Bone_Hand");
            get(kThigh, "Bone_Thigh");
            get(kCalf, "Bone_Calf");
            get(kFoot, "Bone_Foot");
            const uint32_t shoulder = Bone("Bone_Shoulder" + end), toes = Bone("Bone_Toes" + end);
            gameBones[Of(kClavicle, side)] = shoulder == kNone ? top : shoulder;
            gameBones[Of(kToe, side)] = toes == kNone ? gameBones[Of(kFoot, side)] : toes;
            for (size_t f = 0; f < kFingers; ++f)
                for (size_t k = 0; k < kFingerBones; ++k)
                    gameBones[FingerPart(f, k, side)] =
                        Bone("Bone_Finger_" + std::to_string(f + 1) + std::to_string(k + 1) + end);
            FindTwists(Of(kUpperArm, side), Of(kForeArm, side), "UpperArm" + end);
            FindTwists(Of(kForeArm, side), Of(kHand, side), "ForeArm" + end);
            FindTwists(Of(kThigh, side), Of(kCalf, side), "Thigh" + end);
            FindTwists(Of(kCalf, side), Of(kFoot, side), "Calf" + end);
        }
    }

    void FindTwists(uint32_t part, uint32_t next, const std::string& name)
    {
        const std::string start = "Bone_Twist_" + name + "_";
        std::vector<std::pair<float, uint32_t>> found;
        for (uint32_t i = 0; i < skeleton.bones.size(); ++i)
            if (skeleton.bones[i].name.compare(0, start.size(), start) == 0)
                found.emplace_back(Along(bonePlaces[i], Target(part), Target(next)), i);
        std::sort(found.begin(), found.end());
        for (const auto& [ignored, bone] : found)
            twists[part].push_back(bone);
        if (twists[part].empty())
            twists[part].push_back(gameBones[part]);
    }

    const BUVector3& Target(uint32_t part) const { return bonePlaces[gameBones[part]]; }
    const BUVector3& Source(uint32_t joint) const { return places[joint]; }

    static BUVector3 Snap(const BUVector3& v)
    {
        for (const BUVector3& axis : {BUVector3(1, 0, 0), BUVector3(0, 1, 0), BUVector3(0, 0, 1)})
            if (std::abs(v.Dot(axis)) > kSnapCosine)
                return v.Dot(axis) > 0 ? axis : -axis;
        return v;
    }

    void FindFrame()
    {
        Side &a = rig.sides[0], &b = rig.sides[1];
        const auto middle = [&](uint32_t Side::*part) { return Mix(tree.At(a.*part), tree.At(b.*part), .5f); };
        const auto across = [&](uint32_t Side::*part) { return Unit(tree.At(a.*part) - tree.At(b.*part)); };
        if (across(&Side::upperArm).Dot(across(&Side::thigh)) < 0)
        {
            std::swap(a.thigh, b.thigh);
            std::swap(a.calf, b.calf);
            std::swap(a.foot, b.foot);
            std::swap(a.toe, b.toe);
        }
        BUVector3 left = Unit(across(&Side::upperArm) + across(&Side::thigh));
        BUVector3 up = Snap(Unit(Without(tree.At(rig.head) - middle(&Side::foot), left)));
        left = Snap(Unit(Without(left, up)));
        left = Unit(Without(left, up));
        BUVector3 front = left ^ up;

        const float calf = (tree.Distance(a.calf, a.foot) + tree.Distance(b.calf, b.foot)) / 2;
        float toes = 0, feet = 0;
        for (const Side& side : rig.sides)
        {
            toes += side.toe == kNone ? 0 : (tree.At(side.toe) - tree.At(side.foot)).Dot(front) / calf;
            feet += (tree.below[side.foot] - tree.At(side.foot)).Dot(front) / calf;
        }
        const float facing = std::abs(toes) > .15f ? toes : rig.isNamed ? 1.f : feet;
        if (facing < 0)
        {
            std::swap(a, b);
            left = -left;
            front = -front;
            isSwapped = true;
        }

        const auto length = [&](uint32_t Side::*from, uint32_t Side::*to)
        { return (tree.Distance(a.*from, a.*to) + tree.Distance(b.*from, b.*to)) / 2; };
        const float source = length(&Side::thigh, &Side::calf) + length(&Side::calf, &Side::foot) +
                             (middle(&Side::thigh) - middle(&Side::upperArm)).Length() +
                             (middle(&Side::upperArm) - tree.At(rig.head)).Length();
        const BUVector3 hips = TargetMiddle(kThigh), arms = TargetMiddle(kUpperArm);
        const float target = (Target(kThigh) - Target(kCalf)).Length() + (Target(kCalf) - Target(kFoot)).Length() +
                             (hips - arms).Length() + (arms - Target(kHead)).Length();
        const float scale = target / source;
        const BUVector3 rows[] = {left * scale, up * scale, front * scale};
        for (int r = 0; r < 3; ++r)
        {
            frame.m[0][r] = rows[r].x;
            frame.m[1][r] = rows[r].y;
            frame.m[2][r] = rows[r].z;
        }
        shift = hips - frame.MultiplyMat3Vec3(middle(&Side::thigh));
        for (const Joint& joint : tree.joints)
            places.push_back(ToFrame(joint.position));
    }

    BUVector3 ToFrame(const BUVector3& p) const { return frame.MultiplyMat3Vec3(p) + shift; }
    BUVector3 TargetMiddle(Part part) const { return Mix(Target(part), Target(Of(part, 1)), .5f); }
    BUVector3 SourceMiddle(uint32_t Side::*part) const
    {
        return Mix(Source(rig.sides[0].*part), Source(rig.sides[1].*part), .5f);
    }

    void Assign(uint32_t joint, uint32_t part)
    {
        if (joint != kNone && jointParts[joint] == kNone)
            jointParts[joint] = part;
    }

    void MapJoints()
    {
        jointParts.assign(tree.joints.size(), kNone);
        spineIndex.assign(tree.joints.size(), kNone);
        for (uint32_t s = 0; s < 2; ++s)
        {
            const Side& side = rig.sides[s];
            Assign(side.upperArm, Of(kUpperArm, s));
            Assign(side.foreArm, Of(kForeArm, s));
            Assign(side.hand, Of(kHand, s));
            Assign(side.thigh, Of(kThigh, s));
            Assign(side.calf, Of(kCalf, s));
            Assign(side.foot, Of(kFoot, s));
            Assign(side.toe, Of(kToe, s));
            for (size_t f = 0; f < kFingers; ++f)
            {
                if (gameBones[FingerPart(f, 0, s)] == kNone || gameBones[FingerPart(f, 1, s)] == kNone ||
                    gameBones[FingerPart(f, 2, s)] == kNone)
                    continue;
                for (size_t k = 0; k < side.fingers[f].size(); ++k)
                    Assign(side.fingers[f][k], FingerPart(f, std::min(k, kFingerBones - 1), s));
            }
        }
        Assign(rig.head, kHead);
        for (const uint32_t joint : rig.neck)
            Assign(joint, kNeck);
        for (size_t i = 0; i < rig.spine.size(); ++i)
        {
            Assign(rig.spine[i], kSpine);
            spineIndex[rig.spine[i]] = uint32_t(i);
        }
        for (uint32_t s = 0; s < 2; ++s)
            if (rig.chest != kNone)
                for (const uint32_t joint : tree.Between(rig.chest, rig.sides[s].upperArm))
                    Assign(joint, Of(kClavicle, s));
        for (uint32_t joint = rig.hips; joint != kNone; joint = tree.joints[joint].parent)
            Assign(joint, kHips);

        for (const uint32_t joint : tree.order)
        {
            if (jointParts[joint] != kNone)
                continue;
            const uint32_t parent = tree.joints[joint].parent;
            const bool hangsOnBody = parent != kNone && jointParts[parent] != kNone &&
                                     (jointParts[parent] != kHips || parent == rig.hips ||
                                      (rig.hips != kNone && tree.IsBelow(parent, rig.hips)));
            uint32_t named = rig.isNamed ? NamedPart(joint) : kNone;
            for (uint32_t other = 0; other < tree.joints.size() && !hangsOnBody && named == kNone; ++other)
                if (jointParts[other] != kNone && tree.own[other] > 0 && jointParts[other] != kHips &&
                    (Source(joint) - Source(other)).Length() < .002f)
                    named = jointParts[other];
            if (hangsOnBody)
                jointParts[joint] = jointParts[parent];
            else if (named != kNone)
                jointParts[joint] = named;
            else if (tree.own[joint] > 0)
                jointParts[joint] = NearestPart(ToFrame(tree.centers[joint]));
            if (hangsOnBody && spineIndex[parent] != kNone)
                spineIndex[joint] = spineIndex[parent];
            const bool isTrunk = jointParts[joint] <= kHead;
            if (isTrunk && named == kNone && parent != kNone && (Source(joint) - Source(parent)).Length() > .02f)
                loose += tree.own[joint];
        }
        for (const uint32_t joint : rig.spine)
            isSpine.insert(joint);
        for (uint32_t& part : jointParts)
            if (part == kNone)
                part = kHips;
    }

    uint32_t NamedPart(uint32_t joint) const
    {
        const Meaning& name = names[joint];
        if (!name.isExact)
            return kNone;
        const uint32_t side = uint32_t(std::max(name.side, 0)) ^ uint32_t(isSwapped);
        switch (name.role)
        {
        case Role::Hips: return kHips;
        case Role::Spine: return kSpine;
        case Role::Neck: return kNeck;
        case Role::Head: return kHead;
        case Role::Clavicle: return name.side < 0 ? uint32_t(kNone) : Of(kClavicle, side);
        case Role::UpperArm: return name.side < 0 ? uint32_t(kNone) : Of(kUpperArm, side);
        case Role::ForeArm: return name.side < 0 ? uint32_t(kNone) : Of(kForeArm, side);
        case Role::Hand: return name.side < 0 ? uint32_t(kNone) : Of(kHand, side);
        case Role::Thigh: return name.side < 0 ? uint32_t(kNone) : Of(kThigh, side);
        case Role::Leg:
        case Role::Calf: return name.side < 0 ? uint32_t(kNone) : Of(kCalf, side);
        case Role::Foot: return name.side < 0 ? uint32_t(kNone) : Of(kFoot, side);
        case Role::Toe: return name.side < 0 ? uint32_t(kNone) : Of(kToe, side);
        default: return kNone;
        }
    }

    uint32_t NearestPart(const BUVector3& p) const
    {
        uint32_t best = kSpine;
        float least = 1e30f;
        const auto test = [&](uint32_t part, const BUVector3& a, const BUVector3& b)
        {
            const float distance = (p - Mix(a, b, Along(p, a, b))).Length();
            if (distance < least)
            {
                least = distance;
                best = part;
            }
        };
        const BUVector3 arms = SourceMiddle(&Side::upperArm), head = Source(rig.head);
        test(kSpine, SourceMiddle(&Side::thigh), arms);
        test(kHead, head, head + (head - arms));
        for (uint32_t s = 0; s < 2; ++s)
        {
            const Side& side = rig.sides[s];
            const BUVector3 &elbow = Source(side.foreArm), &hand = Source(side.hand);
            test(Of(kUpperArm, s), Source(side.upperArm), elbow);
            test(Of(kForeArm, s), elbow, hand);
            test(Of(kHand, s), hand, hand + (hand - elbow) * .5f);
            test(Of(kThigh, s), Source(side.thigh), Source(side.calf));
            test(Of(kCalf, s), Source(side.calf), Source(side.foot));
            if (side.toe != kNone)
                test(Of(kFoot, s), Source(side.foot), Source(side.toe));
        }
        return best;
    }

    void MeasureEnds()
    {
        ground = std::min(Source(rig.sides[0].foot).y, Source(rig.sides[1].foot).y);
        for (const Mesh& mesh : model.meshes)
        {
            std::vector<uint32_t> footOf;
            for (const Vertex& vertex : mesh.vertices)
            {
                float weight = 0;
                std::array<float, 2> hands{}, feet{};
                for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
                    if (vertex.weights[k] > 0)
                        for (uint32_t s = 0; s < 2; ++s)
                        {
                            const uint32_t part = jointParts[vertex.joints[k]];
                            const float share = part == Of(kFoot, s) || part == Of(kToe, s) ? vertex.weights[k] : 0;
                            weight += share;
                            feet[s] += share;
                            hands[s] += part == Of(kHand, s) ? vertex.weights[k] : 0;
                        }
                for (uint32_t s = 0; s < 2; ++s)
                    if (hands[s] > .5f)
                        handPoints[s].push_back(ToFrame(vertex.position));
                footOf.push_back(feet[0] > .5f ? 0 : feet[1] > .5f ? 1 : kNone);
                if (weight > .5f)
                    ground = std::min(ground, ToFrame(vertex.position).y);
            }
            for (size_t i = 0; i + 2 < mesh.triangles.size(); i += 3)
            {
                const uint32_t* corner = &mesh.triangles[i];
                const uint32_t s = footOf[corner[0]];
                if (s != kNone && footOf[corner[1]] == s && footOf[corner[2]] == s)
                    for (size_t k = 0; k < 3; ++k)
                        footPoints[s].push_back(ToFrame(mesh.vertices[corner[k]].position));
            }
        }
        std::array<float, 2> heights{};
        for (uint32_t s = 0; s < 2; ++s)
        {
            const BUVector3& ankle = Source(rig.sides[s].foot);
            const std::optional<BUQuaternion> level = Sole::Level(footPoints[s], ankle);
            if (level && Rotate(*level, {0, 1, 0}).y < kLevelCosine)
                levels[s] = *level;
            for (const BUVector3& p : footPoints[s])
                heights[s] = std::max(heights[s], -Rotate(levels[s], p - ankle).y);
            footHeights[s] = ankle.y - ground;
        }
        const auto differs = [&](uint32_t s)
        { return levels[s].w < 1 || std::abs(heights[s] - footHeights[s]) > kSameGround; };
        if (differs(0) || differs(1))
            for (uint32_t s = 0; s < 2; ++s)
                footHeights[s] = footPoints[s].empty() ? footHeights[s] : heights[s];
    }

    static float Beyond(float ratio)
    {
        constexpr float kFree = 1.15f;
        return ratio > kFree ? ratio / kFree : ratio < 1 / kFree ? ratio * kFree : 1.f;
    }

    void BuildCore()
    {
        hipsFrom = SourceMiddle(&Side::thigh);
        armsFrom = SourceMiddle(&Side::upperArm);
        hipsMove = TargetMiddle(kThigh) - hipsFrom;
        armsMove = TargetMiddle(kUpperArm) - armsFrom;
        const auto width = [&](uint32_t Side::*part, Part target)
        {
            const float from = Source(rig.sides[0].*part).x - Source(rig.sides[1].*part).x;
            return std::clamp(Beyond((Target(target).x - Target(Of(target, 1)).x) / std::max(from, 1e-4f)), .7f, 1.4f);
        };
        hipsWidth = width(&Side::thigh, kThigh);
        armsWidth = width(&Side::upperArm, kUpperArm);
        neckFrom = rig.neck.empty() ? armsFrom : Source(rig.neck[0]);
        neckMove = rig.neck.empty() ? armsMove : Target(kNeck) - neckFrom;
        Segment& head = parts[kHead];
        head.from = Source(rig.head);
        head.to = Target(kHead);
        head.parent = kNeck;
        parts[kNeck].from = neckFrom;
        parts[kNeck].parent = kSpine;
        parts[kSpine].from = hipsFrom;
        parts[kHips].from = hipsFrom;
        parts[kSpine].parent = kHips;
    }

    Move CoreAt(uint32_t part, const BUVector3& p) const
    {
        Move out;
        out.turn = Turn({0, 1, 0}, 0);
        if (part == kNeck)
        {
            const BUVector3 headMove = Target(kHead) - parts[kHead].from;
            const float t = Along(p, neckFrom, parts[kHead].from);
            out.place = p + Mix(neckMove, headMove, t);
            return out;
        }
        const float height = std::max(armsFrom.y - hipsFrom.y, 1e-4f);
        const float t = std::clamp((p.y - hipsFrom.y) / height, 0.f, 1.f);
        const float width = hipsWidth + (armsWidth - hipsWidth) * t;
        out.place = p + Mix(hipsMove, armsMove, t);
        out.place.x += (p.x - Mix(hipsFrom, armsFrom, t).x) * (width - 1);
        out.stretch.m[0][0] = width;
        if (t > 0 && t < 1)
            out.stretch.m[1][1] = std::max(1 + (armsMove.y - hipsMove.y) / height, .2f);
        return out;
    }

    void SetBone(uint32_t part, uint32_t parent, const BUVector3& a, const BUVector3& b, const BUVector3& targetA,
                 const BUVector3& targetB, float across)
    {
        Segment& out = parts[part];
        const float ratio = (targetB - targetA).Length() / std::max((b - a).Length(), 1e-5f);
        out.parent = parent;
        out.from = a;
        out.to = targetA;
        out.turn = Align(b - a, targetB - targetA);
        out.stretch = Stretch(Unit(b - a), ratio, across);
        out.twistEnd = b;
        out.twistAxis = Unit(targetB - targetA);
        if (part < Of(kFinger, 0) || (part >= Of(kClavicle, 1) && part < Of(kFinger, 1)))
        {
            least = std::min(least, ratio);
            most = std::max(most, ratio);
        }
    }

    void TurnByShape(uint32_t s, Segment& palm) const
    {
        const std::vector<BUVector3>& points = handPoints[s];
        const auto has = [&](size_t f, size_t k) { return gameBones[FingerPart(f, k, s)] != kNone; };
        if (points.size() < 20 || !has(1, 0) || !has(1, 1) || !has(4, 0) || !has(4, 1))
            return;
        float flatness = 0;
        const BUVector3 normal = Thinnest(points, flatness);
        if (flatness < 1.4f)
            return;
        BUVector3 middle;
        for (const BUVector3& p : points)
            middle += p / float(points.size());
        const BUVector3 row = Target(FingerPart(1, 0, s)) - Target(FingerPart(4, 0, s));
        const BUVector3 to = Mix(Target(FingerPart(1, 1, s)), Target(FingerPart(4, 1, s)), .5f) - palm.to;
        const BUQuaternion turn = Align(middle - palm.from, to);
        const BUVector3 have = Rotate(turn, normal), want = to ^ row;
        const float angle = AngleAround(Unit(to), have, want), other = AngleAround(Unit(to), -have, want);
        palm.turn = Turn(Unit(to), std::abs(angle) < std::abs(other) ? angle : other) * turn;
    }

    void BuildArm(uint32_t s)
    {
        const Side& side = rig.sides[s];
        const BUVector3 &shoulder = Source(side.upperArm), &elbow = Source(side.foreArm), &wrist = Source(side.hand);
        const uint32_t upper = Of(kUpperArm, s), lower = Of(kForeArm, s), hand = Of(kHand, s);
        Segment& clavicle = parts[Of(kClavicle, s)];
        clavicle.parent = kSpine;
        clavicle.from = shoulder;
        clavicle.to = Target(upper);
        SetBone(upper, Of(kClavicle, s), shoulder, elbow, Target(upper), Target(lower), 1);
        SetBone(lower, upper, elbow, wrist, Target(lower), Target(hand), 1);

        Segment& palm = parts[hand];
        palm.parent = lower;
        palm.from = wrist;
        palm.to = Target(hand);
        palm.turn = parts[lower].turn;
        std::vector<size_t> known;
        for (size_t f = 1; f < kFingers; ++f)
            if (!side.fingers[f].empty() && jointParts[side.fingers[f][0]] == FingerPart(f, 0, s))
                known.push_back(f);
        float across = 1;
        if (known.size() >= 2)
        {
            BUVector3 from, to;
            for (const size_t f : known)
            {
                from += (Source(side.fingers[f][0]) - wrist) / float(known.size());
                to += (Target(FingerPart(f, 0, s)) - Target(hand)) / float(known.size());
            }
            const BUVector3 row = Source(side.fingers[known[0]][0]) - Source(side.fingers[known.back()][0]);
            const BUVector3 targetRow = Target(FingerPart(known[0], 0, s)) - Target(FingerPart(known.back(), 0, s));
            const float ratio = to.Length() / std::max(from.Length(), 1e-5f);
            across = std::sqrt(std::clamp(ratio, .6f, 1.6f));
            const BUQuaternion turn = Align(from, to);
            palm.turn = Turn(Unit(to), AngleAround(Unit(to), Rotate(turn, row), targetRow)) * turn;
            palm.stretch = Stretch(Unit(from), ratio, across);
            hasFingers = true;
        }
        else
            TurnByShape(s, palm);
        BUQuaternion back = parts[lower].turn;
        back.Conjugate();
        const BUQuaternion bend = palm.turn * back;
        const float angle = 2 * std::atan2(parts[lower].twistAxis.Dot({bend.x, bend.y, bend.z}), bend.w);
        parts[lower].twist = angle > kPi ? angle - 2 * kPi : angle < -kPi ? angle + 2 * kPi : angle;
        for (size_t f = 0; f < kFingers; ++f)
        {
            const std::vector<uint32_t>& chain = side.fingers[f];
            for (size_t k = 0; k < std::min(chain.size(), kFingerBones); ++k)
            {
                const uint32_t part = FingerPart(f, k, s), before = k ? part - 1 : hand;
                if (jointParts[chain[k]] != part)
                    break;
                const BUVector3& from = Source(chain[k]);
                if (k + 1 < kFingerBones && k + 1 < chain.size())
                {
                    SetBone(part, before, from, Source(chain[k + 1]), Target(part), Target(part + 1), across);
                    const BUVector3 bent = Rotate(parts[before].turn, Source(chain[k + 1]) - from);
                    parts[part].turn = Align(bent, Target(part + 1) - Target(part)) * parts[before].turn;
                    continue;
                }
                Segment& out = parts[part];
                out.parent = before;
                out.from = from;
                out.to = Target(part);
                out.turn = parts[before].turn;
                out.stretch = Stretch({0, 1, 0}, across, across);
            }
        }
    }

    void BuildLeg(uint32_t s)
    {
        const Side& side = rig.sides[s];
        const uint32_t thigh = Of(kThigh, s), calf = Of(kCalf, s), foot = Of(kFoot, s), toe = Of(kToe, s);
        const BUVector3& ankle = Source(side.foot);
        SetBone(thigh, kHips, Source(side.thigh), Source(side.calf), Target(thigh), Target(calf), 1);
        SetBone(calf, thigh, Source(side.calf), ankle, Target(calf), Target(foot), 1);
        const BUVector3 up(0, 1, 0);
        BUQuaternion back = levels[s];
        back.Conjugate();
        float heading = 0;
        if (side.toe != kNone && gameBones[toe] != gameBones[foot])
            heading = std::clamp(AngleAround(up, Rotate(levels[s], Source(side.toe) - ankle),
                                             Target(toe) - Target(foot)), -kPi / 4, kPi / 4);
        const float height = footHeights[s];
        Segment out;
        out.parent = calf;
        out.from = ankle;
        out.to = Target(foot);
        out.turn = Turn(up, heading) * levels[s];
        out.stretch = Stretch(Rotate(back, up), height > 1e-3f ? std::clamp(Target(foot).y / height, .5f, 2.f) : 1.f,
                              1);
        parts[foot] = parts[toe] = out;
        parts[toe].parent = foot;
        parts[calf].twist = parts[calf].twistAxis.y < 0 ? -heading : heading;
    }

    BUVector3 Pivot(uint32_t a, uint32_t b, const BUVector3& p) const
    {
        const auto isAbove = [&](uint32_t above, uint32_t part)
        {
            while (part != kNone && part != above)
                part = parts[part].parent;
            return part == above;
        };
        return isAbove(a, b) ? parts[b].from : isAbove(b, a) ? parts[a].from : p;
    }

    void Fit(Vertex& vertex) const
    {
        const BUVector3 p = ToFrame(vertex.position);
        std::array<std::pair<uint32_t, float>, Vertex::kMaxInfluences> used{};
        std::array<Move, Vertex::kMaxInfluences> moves;
        size_t count = 0;
        float sum = 0;
        for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
        {
            if (!(vertex.weights[k] > 0))
                continue;
            const uint32_t part = jointParts[vertex.joints[k]];
            size_t at = 0;
            while (at < count && used[at].first != part)
                ++at;
            used[at] = {part, (at < count ? used[at].second : 0) + vertex.weights[k]};
            count = std::max(count, at + 1);
            sum += vertex.weights[k];
        }
        if (!count)
            throw std::runtime_error("A vertex of the model belongs to no joint.");
        size_t heaviest = 0;
        for (size_t i = 0; i < count; ++i)
        {
            used[i].second /= sum;
            moves[i] = used[i].first < kHead ? CoreAt(used[i].first, p) : parts[used[i].first].At(p);
            if (used[i].second > used[heaviest].second)
                heaviest = i;
        }
        BUVector3 place, pivot;
        BUQuaternion turn;
        turn.Set(0, 0, 0, 0);
        BUMatrix stretch;
        std::fill_n(&stretch.m[0][0], 16, 0.f);
        float pairs = 0;
        for (size_t i = 0; i < count; ++i)
        {
            const float weight = used[i].second;
            const BUQuaternion &q = moves[i].turn, &main = moves[heaviest].turn;
            const float sign = q.x * main.x + q.y * main.y + q.z * main.z + q.w * main.w < 0 ? -1.f : 1.f;
            place += moves[i].place * weight;
            turn += q * (weight * sign);
            for (int c = 0; c < 3; ++c)
                for (int r = 0; r < 3; ++r)
                    stretch.m[c][r] += moves[i].stretch.m[c][r] * weight;
            for (size_t k = i + 1; k < count; ++k)
            {
                const float both = weight * used[k].second;
                pivot += (Pivot(used[i].first, used[k].first, p) - p) * both;
                pairs += both;
            }
        }
        turn *= 1 / std::sqrt(turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w);
        if (pairs > 0)
        {
            const BUVector3 arm = -pivot / pairs;
            place += Rotate(turn, stretch.MultiplyMat3Vec3(arm));
            for (size_t i = 0; i < count; ++i)
                place -= Rotate(moves[i].turn, moves[i].stretch.MultiplyMat3Vec3(arm)) * used[i].second;
        }

        const BUVector3 x(stretch.m[0][0], stretch.m[0][1], stretch.m[0][2]);
        const BUVector3 y(stretch.m[1][0], stretch.m[1][1], stretch.m[1][2]);
        const BUVector3 z(stretch.m[2][0], stretch.m[2][1], stretch.m[2][2]);
        const BUVector3 n = frame.MultiplyMat3Vec3(vertex.normal);
        vertex.normal = Unit(Rotate(turn, (y ^ z) * n.x + (z ^ x) * n.y + (x ^ y) * n.z));
        vertex.position = place;
        SetBones(vertex);
    }

    template <class Add>
    static void Spread(const std::vector<uint32_t>& bones, float t, float weight, const Add& add)
    {
        const float place = t * float(bones.size() - 1);
        const size_t first = std::min(size_t(place), bones.size() - 1);
        const float rest = place - float(first);
        add(bones[first], weight * (1 - rest));
        if (first + 1 < bones.size())
            add(bones[first + 1], weight * rest);
    }

    void SpreadSpine(const std::vector<uint32_t>& list, float height, float weight,
                     const std::function<void(uint32_t, float)>& add) const
    {
        std::vector<float> centers;
        for (size_t i = 0; i < list.size(); ++i)
            centers.push_back((bonePlaces[list[i]].y +
                               (i + 1 < list.size() ? bonePlaces[list[i + 1]].y : Target(kNeck).y)) / 2);
        size_t i = 0;
        while (i + 1 < list.size() && height > centers[i + 1])
            ++i;
        const float span = i + 1 < list.size() ? centers[i + 1] - centers[i] : 0;
        const float t = span > 1e-5f ? std::clamp((height - centers[i]) / span, 0.f, 1.f) : 0.f;
        add(list[i], weight * (1 - t));
        if (t > 0)
            add(list[i + 1], weight * t);
    }

    void SetBones(Vertex& vertex) const
    {
        std::vector<std::pair<uint32_t, float>> shares;
        const auto add = [&](uint32_t bone, float weight)
        {
            for (auto& [known, share] : shares)
                if (known == bone)
                {
                    share += weight;
                    return;
                }
            shares.emplace_back(bone, weight);
        };
        for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
        {
            const float weight = vertex.weights[k];
            if (!(weight > 0))
                continue;
            const uint32_t joint = vertex.joints[k], part = jointParts[joint];
            if (!twists[part].empty())
                Spread(twists[part], Along(vertex.position, Target(part), Target(part + 1)), weight, add);
            else if (part == kHips && rig.spine.empty() && !spineBones.empty())
            {
                std::vector<uint32_t> all = {gameBones[kHips]};
                all.insert(all.end(), spineBones.begin(), spineBones.end());
                SpreadSpine(all, vertex.position.y, weight, add);
            }
            else if (part == kSpine && !spineBones.empty())
            {
                const size_t count = rig.spine.size(), index = spineIndex[joint];
                if (index < count && count == spineBones.size())
                    add(spineBones[index], weight);
                else if (index < count && !isSpine.count(joint))
                    add(spineBones[count > 1 ? (index * (spineBones.size() - 1) + (count - 1) / 2) / (count - 1)
                                             : spineBones.size() - 1],
                        weight);
                else
                    SpreadSpine(spineBones, vertex.position.y, weight, add);
            }
            else
                add(gameBones[part], weight);
        }
        std::sort(shares.begin(), shares.end(), [](const auto& a, const auto& b)
                  { return a.second != b.second ? a.second > b.second : a.first < b.first; });
        if (shares.size() > 4)
            shares.resize(4);
        float sum = 0;
        for (const auto& [ignored, share] : shares)
            sum += share;
        vertex.joints = {};
        vertex.weights = {};
        for (size_t i = 0; i < shares.size(); ++i)
            if (shares[i].second > 0)
            {
                vertex.joints[i] = shares[i].first;
                vertex.weights[i] = shares[i].second / sum;
            }
    }

    void AddNotes()
    {
        const auto percent = [](double value) { return std::to_string(int(std::lround(value * 100))) + "%"; };
        if (!rig.isNamed)
            model.notes.push_back("The names of the bones are unknown, so they were found by their places. "
                                  "Check the arms and legs.");
        else if (isSwapped)
            model.notes.push_back("Left and right are swapped in the names of the bones. This was corrected.");
        if (!hasFingers)
            model.notes.push_back("The model has no usable finger bones, so its fingers stay stiff.");
        if (least < .65f || most > 1.55f)
            model.notes.push_back("The body has other proportions than the one of the game. Its arms and legs were "
                                  "changed to between " + percent(least) + " and " + percent(most) + " of their length.");
        double all = 0;
        for (const double weight : tree.own)
            all += weight;
        if (loose > all * .03)
            model.notes.push_back(percent(loose / all) + " of the model hangs on extra bones, such as hair or a cape. "
                                                         "Those parts move stiffly with the body.");
    }

    Model& model;
    const RZHierarchy& skeleton;
    const Tree& tree;
    Rig rig;
    const std::vector<Meaning>& names;
    std::map<uint32_t, uint32_t> bones;
    std::vector<BUVector3> bonePlaces, places;
    std::vector<uint32_t> gameBones, spineBones, jointParts, spineIndex;
    std::vector<std::vector<uint32_t>> twists;
    std::set<uint32_t> isSpine;
    std::array<std::vector<BUVector3>, 2> handPoints, footPoints;
    std::array<BUQuaternion, 2> levels = {Turn({0, 1, 0}, 0), Turn({0, 1, 0}, 0)};
    std::array<float, 2> footHeights{};
    std::array<Segment, kPartCount> parts;
    BUMatrix frame;
    BUVector3 shift, hipsFrom, armsFrom, hipsMove, armsMove, neckFrom, neckMove;
    float hipsWidth = 1, armsWidth = 1, ground = 0, least = 1, most = 1;
    double loose = 0;
    bool isSwapped = false, hasFingers = false;
};
} // namespace

bool FitRig(Model& model, const RZHierarchy& skeleton)
{
    const Tree tree(model);
    Finder finder(tree);
    const std::optional<Rig> rig = finder.Find();
    if (!rig)
        return false;
    Refit(model, skeleton, tree, *rig, finder.Meanings()).Run();
    return true;
}
} // namespace pkzlib::fit
