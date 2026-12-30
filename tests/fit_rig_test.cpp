#include "../BaseUtils/BUCRC.h"
#include "../Resource/Fit/FitRig.h"
#include "../Resource/Fit/FitSource.h"
#include "../Resource/detail/GltfFile.h"
#include "test_helpers.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>

using namespace TestHelpers;
using namespace pkzlib;
using namespace pkzlib::gltf;

namespace
{
constexpr float kClose = .002f;

struct Point
{
    std::string name;
    int parent;
    BUVector3 place;
};
using Points = std::vector<Point>;

Points Mirrored(Points points, const Points& side, const std::string& left, const std::string& right)
{
    for (const bool isRight : {false, true})
    {
        const int first = int(points.size());
        for (const Point& point : side)
        {
            const bool isOnBody = point.parent < 0;
            points.push_back({point.name + (isRight ? right : left), isOnBody ? -point.parent - 1 : first + point.parent,
                              {isRight ? -point.place.x : point.place.x, point.place.y, point.place.z}});
        }
    }
    return points;
}

void AddFingers(Points& side, const std::string& format, int hand, BUVector3 wrist, BUVector3 along)
{
    for (int f = 1; f <= 5; ++f)
        for (int k = 1; k <= 3; ++k)
        {
            BUVector3 place = wrist + along * (f == 1 ? .02f + .03f * float(k) : .07f + .03f * float(k));
            place.z += f == 1 ? .03f + .01f * float(k) : .05f - .02f * float(f);
            side.push_back({format + std::to_string(f) + std::to_string(k),
                            k == 1 ? hand : int(side.size()) - 1, place});
        }
}

RZHierarchy GameSkeleton()
{
    Points side = {{"Bone_Shoulder", -5, {.02f, 1.5f, 0}},       {"Bone_UpperArm", 0, {.18f, 1.48f, 0}},
                   {"Bone_ForeArm", 1, {.36f, 1.3f, 0}},         {"Bone_Hand", 2, {.54f, 1.12f, 0}},
                   {"Bone_Thigh", -2, {.08f, 1.05f, 0}},         {"Bone_Calf", 4, {.11f, .55f, .01f}},
                   {"Bone_Foot", 5, {.13f, .1f, -.02f}},         {"Bone_Toes", 6, {.13f, .02f, .1f}},
                   {"Bone_Twist_UpperArm", 1, {.3f, 1.36f, 0}},  {"Bone_Twist_UpperArm", 1, {.18f, 1.48f, 0}}};
    AddFingers(side, "Bone_Finger_", 3, side[3].place, {.7f, -.7f, 0});
    Points points = Mirrored({{"Root", -1, {}},
                              {"Bone_Hips", 0, {0, 1.1f, 0}},
                              {"Bone_Spine_A", 1, {0, 1.12f, 0}},
                              {"Bone_Spine_B", 2, {0, 1.25f, 0}},
                              {"Bone_Spine_C", 3, {0, 1.38f, 0}},
                              {"Bone_Neck", 4, {0, 1.57f, 0}},
                              {"Bone_Head", 5, {0, 1.67f, 0}}},
                             side, "_L", "_R");
    int twist = 0;
    for (Point& point : points)
        if (point.name.find("Twist") != std::string::npos)
            point.name += twist++ % 2 ? "_100" : "_0";
    RZHierarchy skeleton;
    for (const Point& point : points)
    {
        RZHierarchy::Bone bone;
        bone.name = point.name;
        bone.crc = BUCRC().Generate(bone.name);
        const BUVector3 place = point.parent < 0 ? point.place : point.place - points[size_t(point.parent)].place;
        bone.parent = point.parent < 0 ? UINT32_MAX : uint32_t(point.parent);
        bone.bind.translation = {-place.x, place.y, place.z, 0};
        skeleton.bones.push_back(bone);
    }
    return skeleton;
}

Points Person()
{
    Points side = {{"Shoulder", -4, {.03f, 1.45f, 0}}, {"Arm", 0, {.17f, 1.45f, 0}},    {"ForeArm", 1, {.45f, 1.45f, 0}},
                   {"Hand", 2, {.71f, 1.45f, 0}},      {"UpLeg", -1, {.09f, .95f, 0}},  {"Leg", 4, {.09f, .52f, 0}},
                   {"Foot", 5, {.09f, .09f, 0}},       {"ToeBase", 6, {.09f, .02f, .12f}}};
    AddFingers(side, "Finger", 3, side[3].place, {1, 0, 0});
    return Mirrored({{"Hips", -1, {0, 1, 0}},
                     {"Spine", 0, {0, 1.1f, 0}},
                     {"Spine1", 1, {0, 1.2f, 0}},
                     {"Spine2", 2, {0, 1.3f, 0}},
                     {"Neck", 3, {0, 1.5f, 0}},
                     {"Head", 4, {0, 1.6f, 0}}},
                    side, ".L", ".R");
}

std::vector<uint8_t> Glb(const Points& points, const BUMatrix& root = {}, uint32_t mode = 4)
{
    Writer out;
    BUJson nodes = BUJson::Array(), joints = BUJson::Array();
    std::vector<BUJson> children(points.size(), BUJson::Array());
    std::vector<float> inverse, positions, uvs, weights;
    std::vector<uint16_t> bones;
    std::vector<uint32_t> triangles;
    for (size_t i = 0; i < points.size(); ++i)
        if (points[i].parent >= 0)
            children[size_t(points[i].parent)].Add(uint64_t(i));
    for (size_t i = 0; i < points.size(); ++i)
    {
        const Point& point = points[i];
        const BUVector3 local = point.parent < 0 ? point.place : point.place - points[size_t(point.parent)].place;
        BUJson node = BUJson::Object({{"name", point.name}, {"translation", BUJson::Array({local.x, local.y, local.z})}});
        if (!children[i].Items().empty())
            node.Set("children", children[i]);
        nodes.Add(std::move(node));
        joints.Add(uint64_t(i));
        const BUVector3& p = point.place;
        for (const float value : {1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 0.f, 1.f, 0.f, -p.x, -p.y, -p.z, 1.f})
            inverse.push_back(value);
        const uint32_t first = uint32_t(positions.size() / 3);
        for (const BUVector3& move : {BUVector3(), BUVector3(.02f, 0, 0), BUVector3(0, .02f, 0), BUVector3(0, 0, .02f)})
        {
            for (const float value : {p.x + move.x, p.y + move.y, p.z + move.z})
                positions.push_back(value);
            uvs.insert(uvs.end(), {.25f, .5f});
            bones.insert(bones.end(), {uint16_t(i), 0, 0, 0});
            weights.insert(weights.end(), {2, 0, 0, 0});
        }
        for (const uint32_t corner : {0, 2, 1, 0, 1, 3, 0, 3, 2, 1, 2, 3})
            triangles.push_back(first + corner);
    }
    BUJson matrix = BUJson::Array(), roots = BUJson::Array();
    for (size_t i = 0; i < 16; ++i)
        matrix.Add(root.m[i / 4][i % 4]);
    for (size_t i = 0; i < points.size(); ++i)
        if (points[i].parent < 0)
            roots.Add(uint64_t(i));
    nodes.Add(BUJson::Object({{"matrix", std::move(matrix)}, {"children", std::move(roots)}}));
    nodes.Add(BUJson::Object({{"mesh", 0}, {"skin", 0}}));
    BUJson attributes = BUJson::Object({{"POSITION", out.Accessor(positions, "VEC3", 3, kFloat)},
                                        {"TEXCOORD_0", out.Accessor(uvs, "VEC2", 2, kFloat)},
                                        {"JOINTS_0", out.Accessor(bones, "VEC4", 4, kUint16)},
                                        {"WEIGHTS_0", out.Accessor(weights, "VEC4", 4, kFloat)}});
    BUJson part = BUJson::Object({{"attributes", std::move(attributes)},
                                  {"indices", out.Accessor(triangles, "SCALAR", 1, kUint32)},
                                  {"material", 0}});
    part.Set("mode", uint64_t(mode));
    const BUJson transform = BUJson::Object({{"KHR_texture_transform", BUJson::Object({
        {"offset", BUJson::Array({.5, 0})}, {"scale", BUJson::Array({2, 1})}})}});
    const BUJson texture = BUJson::Object({{"index", 0}, {"extensions", transform}});
    return out.Finish(BUJson::Object(
        {{"asset", BUJson::Object({{"version", "2.0"}})},
         {"nodes", std::move(nodes)},
         {"meshes", BUJson::Array({BUJson::Object({{"primitives", BUJson::Array({std::move(part)})}})})},
         {"skins", BUJson::Array({BUJson::Object(
                       {{"joints", std::move(joints)}, {"inverseBindMatrices", out.Accessor(inverse, "MAT4", 16, kFloat)}})})},
         {"images", BUJson::Array({BUJson::Object({{"uri", "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAf"
                                                           "FcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg=="}})})},
         {"textures", BUJson::Array({BUJson::Object({{"source", 0}})})},
         {"materials", BUJson::Array({BUJson::Object(
                           {{"pbrMetallicRoughness", BUJson::Object({{"baseColorTexture", texture}})}})})}}));
}

fit::Model Fitted(const std::vector<uint8_t>& glb, const RZHierarchy& skeleton)
{
    fit::Model model = fit::LoadModel(glb, "person.glb");
    Check(fit::FitRig(model, skeleton), "a person is not recognised");
    Check(model.joints.size() == skeleton.bones.size(), "the joints are not those of the game");
    for (const fit::Vertex& vertex : model.meshes.at(0).vertices)
    {
        float sum = 0;
        for (size_t k = 0; k < fit::Vertex::kMaxInfluences; ++k)
        {
            sum += vertex.weights[k];
            Check(k < 4 || vertex.weights[k] == 0, "a vertex has more than four bones");
            Check(vertex.joints[k] < model.joints.size(), "a vertex has a wrong bone");
        }
        Check(std::abs(sum - 1) < 1e-4f && std::abs(vertex.normal.Length() - 1) < 1e-3f, "a vertex is not normalised");
    }
    return model;
}

void SameShape(const fit::Model& a, const fit::Model& b, const std::string& what, float close = kClose)
{
    const auto &from = a.meshes.at(0).vertices, &to = b.meshes.at(0).vertices;
    Check(from.size() == to.size(), what + " changes the number of vertices");
    for (size_t i = 0; i < from.size(); ++i)
    {
        const float distance = (from[i].position - to[i].position).Length();
        Check(distance < close, what + " moves vertex " + std::to_string(i) + " by " + std::to_string(distance));
        Check(from[i].joints[0] == to[i].joints[0], what + " changes the bone of vertex " + std::to_string(i));
    }
}

Points Renamed(const std::function<std::string(const std::string&, size_t)>& rename)
{
    Points points = Person();
    for (size_t i = 0; i < points.size(); ++i)
        points[i].name = rename(points[i].name, i);
    return points;
}

std::function<std::string(const std::string&, size_t)> Table(const std::map<std::string, std::string>& names,
                                                             const std::string& left, const std::string& right, bool before)
{
    return [=](const std::string& name, size_t)
    {
        const size_t dot = name.find('.');
        const std::string base = name.substr(0, dot);
        const auto found = names.find(base);
        const std::string word = found == names.end() ? base : found->second;
        if (dot == std::string::npos)
            return word;
        const std::string side = name[dot + 1] == 'L' ? left : right;
        return before ? side + word : word + side;
    };
}

void Places(const RZHierarchy& skeleton)
{
    const Points points = Person();
    const fit::Model model = Fitted(Glb(points), skeleton);
    const std::map<std::string, std::string> pairs = {
        {"Arm.L", "Bone_UpperArm_L"}, {"ForeArm.R", "Bone_ForeArm_R"},      {"Hand.L", "Bone_Hand_L"},
        {"UpLeg.R", "Bone_Thigh_R"},  {"Leg.L", "Bone_Calf_L"},             {"Foot.R", "Bone_Foot_R"},
        {"Head", "Bone_Head"},        {"Finger32.L", "Bone_Finger_32_L"},   {"Finger11.R", "Bone_Finger_11_R"}};
    size_t found = 0;
    for (size_t i = 0; i < points.size(); ++i)
    {
        const auto pair = pairs.find(points[i].name);
        if (pair == pairs.end())
            continue;
        const auto joint = std::find_if(model.joints.begin(), model.joints.end(),
                                        [&](const fit::Joint& other) { return other.name == pair->second; });
        Check(joint != model.joints.end(), pair->second + " is missing");
        const float distance = (joint->position - model.meshes[0].vertices[i * 4].position).Length();
        Check(distance < kClose, points[i].name + " misses its place by " + std::to_string(distance));
        ++found;
        if (points[i].name == "Arm.L")
            Check(model.joints[model.meshes[0].vertices[i * 4].joints[0]].name == "Bone_Twist_UpperArm_L_100",
                  "the twist bones are in the wrong order");
    }
    Check(found == pairs.size(), "a joint of the person was not checked");
    float ground = 1;
    for (const fit::Vertex& vertex : model.meshes[0].vertices)
        ground = std::min(ground, vertex.position.y);
    Check(std::abs(ground) < .01f, "the feet are at " + std::to_string(ground) + " instead of on the ground");
}

void Variants(const RZHierarchy& skeleton)
{
    const fit::Model plain = Fitted(Glb(Person()), skeleton);
    const auto check = [&](const std::string& what, const Points& points, const BUMatrix& root = {})
    { SameShape(plain, Fitted(Glb(points, root), skeleton), what); };

    check("Mixamo", Renamed(Table({}, "mixamorig:Left", "mixamorig:Right", true)));
    check("Unreal", Renamed(Table({{"Hips", "pelvis"}, {"Spine", "spine_01"}, {"Spine1", "spine_02"},
                                   {"Spine2", "spine_03"}, {"Neck", "neck_01"}, {"Shoulder", "clavicle"},
                                   {"Arm", "upperarm"}, {"ForeArm", "lowerarm"}, {"UpLeg", "thigh"}, {"Leg", "calf"},
                                   {"ToeBase", "ball"}}, "_l", "_r", false)));
    check("Biped", Renamed([&](const std::string& name, size_t i)
                           { return "Bip01 " + Table({{"Hips", "Pelvis"}, {"Shoulder", "Clavicle"}, {"Arm", "UpperArm"},
                                                      {"UpLeg", "Thigh"}, {"Leg", "Calf"}, {"ToeBase", "Toe0"}},
                                                     "L ", "R ", true)(name, i); }));
    check("MMD", Renamed(Table({{"Hips", "下半身"}, {"Spine", "上半身"}, {"Spine1", "上半身2"}, {"Spine2", "上半身3"},
                                {"Neck", "首"}, {"Head", "頭"}, {"Shoulder", "肩"}, {"Arm", "腕"}, {"ForeArm", "ひじ"},
                                {"Hand", "手首"}, {"UpLeg", "足"}, {"Leg", "ひざ"}, {"Foot", "足首"},
                                {"ToeBase", "つま先"}}, "左", "右", true)));
    check("no names", Renamed([](const std::string&, size_t i) { return "node" + std::to_string(i); }));

    const Points swapped = Renamed(Table({}, ".R", ".L", false));
    const fit::Model model = Fitted(Glb(swapped), skeleton);
    SameShape(plain, model, "swapped names");
    Check(!model.notes.empty() && model.notes[0].find("swapped") != std::string::npos, "swapped names need a note");

    BUMatrix standing(BUVector3(100, 0, 0), BUVector3(0, 0, 100), BUVector3(0, -100, 0));
    standing.m[3][0] = 40;
    check("Z up in centimetres", Person(), standing);
    const float c = std::cos(2.f), s = std::sin(2.f);
    check("a turn", Person(), BUMatrix(BUVector3(c, 0, -s), BUVector3(0, 1, 0), BUVector3(s, 0, c)));
}

struct Pose
{
    float pitch = 0, roll = 0, toes = 0, lift = 0;
};

// Where the heel, the toes and both edges of each sole end up.
std::array<float, 8> Soles(const RZHierarchy& skeleton, const std::array<Pose, 2>& poses)
{
    fit::Model model = fit::LoadModel(Glb(Person()), "person.glb");
    std::vector<fit::Vertex>& vertices = model.meshes.at(0).vertices;
    std::vector<uint32_t>& triangles = model.meshes.at(0).triangles;
    const size_t first = vertices.size();
    for (size_t side = 0; side < 2; ++side)
    {
        const Pose& pose = poses[side];
        const std::string end = side ? ".R" : ".L";
        const auto find = [&](const std::string& name)
        {
            return uint32_t(std::find_if(model.joints.begin(), model.joints.end(),
                                         [&](const fit::Joint& joint) { return joint.name == name + end; }) -
                            model.joints.begin());
        };
        const uint32_t foot = find("Foot"), toe = find("ToeBase");
        const BUVector3 ankle = model.joints.at(foot).position, ball = model.joints.at(toe).position;
        const auto turn = [](BUVector3 p, const BUVector3& pivot, float pitch, float roll)
        {
            p = p - pivot;
            p = {p.x, p.y * std::cos(pitch) - p.z * std::sin(pitch), p.y * std::sin(pitch) + p.z * std::cos(pitch)};
            p = {p.x * std::cos(roll) - p.y * std::sin(roll), p.x * std::sin(roll) + p.y * std::cos(roll), p.z};
            return p + pivot;
        };
        const auto place = [&](const BUVector3& p, bool isToe)
        {
            return turn(isToe ? turn(p, ball, pose.toes, 0) : p, ankle, pose.pitch, pose.roll) +
                   BUVector3(0, pose.lift, 0);
        };
        for (fit::Vertex& vertex : vertices)
            if (vertex.joints[0] == foot || vertex.joints[0] == toe)
                vertex.position = place(vertex.position, vertex.joints[0] == toe);
        for (int row = 0; row < 7; ++row)
            for (int column = 0; column < 5; ++column)
            {
                const BUVector3 p(ankle.x - .04f + .02f * float(column), 0, -.06f + .04f * float(row));
                fit::Vertex vertex;
                vertex.joints[0] = p.z > ball.z ? toe : foot;
                vertex.weights[0] = 1;
                vertex.normal = {0, 1, 0};
                vertex.position = place(p, vertex.joints[0] == toe);
                if (row && column)
                {
                    const uint32_t a = uint32_t(vertices.size());
                    triangles.insert(triangles.end(), {a, a - 1, a - 6, a, a - 6, a - 5});
                }
                vertices.push_back(vertex);
            }
        model.joints[toe].position = place(ball, false);
        model.joints[foot].position = place(ankle, false);
    }
    Check(fit::FitRig(model, skeleton), "a person with other feet is not recognised");
    std::array<float, 8> out;
    for (size_t side = 0; side < 2; ++side)
    {
        const fit::Vertex* sole = &model.meshes.at(0).vertices.at(first + side * 35);
        const std::array<size_t, 4> ends = {2, 32, 15, 19};
        for (size_t i = 0; i < ends.size(); ++i)
            out[side * 4 + i] = sole[ends[i]].position.y;
    }
    return out;
}

void Feet(const RZHierarchy& skeleton)
{
    const std::vector<std::array<Pose, 2>> poses = {
        {Pose{}, Pose{}},
        {Pose{.35f}, Pose{.35f}},
        {Pose{-.35f}, Pose{-.35f}},
        {Pose{.4f, .2f}, Pose{-.4f, .2f}},
        {Pose{0, .25f}, Pose{0, -.25f}},
        {Pose{.35f}, Pose{}},
        {Pose{0, 0, 0, .1f}, Pose{}},
        {Pose{.35f, 0, 0, .1f}, Pose{}}};
    for (size_t i = 0; i < poses.size(); ++i)
        for (const float height : Soles(skeleton, poses[i]))
            Check(std::abs(height) < .003f,
                  "a sole of pose " + std::to_string(i) + " is at " + std::to_string(height));

    const std::array<float, 8> slight = Soles(skeleton, {Pose{.05f}, Pose{.05f}});
    Check(slight[0] - slight[1] > .008f, "feet with a slight tilt were turned");
    const std::array<float, 8> tiptoe = Soles(skeleton, {Pose{.6f, 0, -.6f}, Pose{.6f, 0, -.6f}});
    Check(tiptoe[0] - tiptoe[1] > .05f, "feet that stand on their toes were turned");
}

void NoPerson(const RZHierarchy& skeleton)
{
    Points animal = {{"Spine", -1, {0, 1, 0}}, {"Chest", 0, {0, 1, .9f}}, {"Head", 1, {0, 1.3f, 1.3f}}};
    const Points side = {{"Arm", -2, {.2f, .9f, .9f}},   {"ForeArm", 0, {.2f, .5f, .9f}}, {"Hand", 1, {.2f, .1f, .9f}},
                         {"UpLeg", -1, {.2f, .9f, 0}},   {"Leg", 3, {.2f, .5f, 0}},       {"Foot", 4, {.2f, .1f, 0}}};
    animal = Mirrored(animal, side, ".L", ".R");
    Points body = Person();
    body.resize(6);
    for (const Points& points : {animal, Points{{"Box", -1, {}}}, body})
    {
        fit::Model model = fit::LoadModel(Glb(points), "thing.glb");
        const fit::Model before = model;
        Check(!fit::FitRig(model, skeleton), "something else is taken for a person");
        Check(model.joints.size() == before.joints.size() &&
                  model.meshes[0].vertices[0].position == before.meshes[0].vertices[0].position,
              "a model that is no person was changed");
    }
    RZHierarchy small = skeleton;
    small.bones.resize(6);
    fit::Model model = fit::LoadModel(Glb(Person()), "person.glb");
    Check(Rejects([&] { fit::FitRig(model, small); }), "a skeleton without arms is accepted");
}

using Corners = std::vector<std::array<uint32_t, 3>>;

Corners Triangles(const fit::Mesh& mesh)
{
    Corners out;
    for (size_t i = 0; i < mesh.triangles.size(); i += 3)
    {
        std::array<uint32_t, 3> corners;
        for (size_t k = 0; k < 3; ++k)
        {
            const BUVector3& p = mesh.vertices[mesh.triangles[i + k]].position;
            corners[k] = p.x > .01f ? 1 : p.y > .01f ? 2 : p.z > .01f ? 3 : 0;
        }
        std::rotate(corners.begin(), std::min_element(corners.begin(), corners.end()), corners.end());
        out.push_back(corners);
    }
    std::sort(out.begin(), out.end());
    return out;
}

void Files()
{
    const fit::Model model = fit::LoadModel(Glb(Person()), "person.glb");
    const fit::Vertex& vertex = model.meshes.at(0).vertices.at(0);
    Check(model.images.size() == 1 && model.materials[0].colorMap.image == 0, "the picture is lost");
    Check(std::abs(vertex.uv[0] - 1) < 1e-5f && std::abs(vertex.uv[1] - .5f) < 1e-5f, "the UVs were not moved");
    Check((model.joints[5].position - BUVector3(0, 1.6f, 0)).Length() < 1e-4f, "the head is in a wrong place");
    Check(vertex.weights[0] == 1 && std::abs(vertex.normal.Length() - 1) < 1e-4f, "a vertex is not normalised");
    const auto triangles = [](uint32_t mode)
    { return Triangles(fit::LoadModel(Glb({{"Box", -1, {}}}, {}, mode), "box.glb").meshes.at(0)); };
    Check(triangles(4) == Corners{{0, 1, 3}, {0, 2, 1}, {0, 3, 2}, {1, 2, 3}}, "the triangles are wrong");
    Check(triangles(5) == Corners{{0, 1, 2}, {0, 1, 3}, {0, 2, 1}, {0, 3, 1}, {0, 3, 2}, {1, 2, 3},
                                  {1, 3, 2}},
          "the triangles of a strip are wrong");
    Check(triangles(6) == Corners{{0, 1, 2}, {0, 1, 3}, {0, 2, 1}, {0, 2, 1}, {0, 2, 3}, {0, 3, 2}},
          "the triangles of a fan are wrong");

    const BUMatrix mirror(BUVector3(-1, 0, 0), BUVector3(0, 1, 0), BUVector3(0, 0, 1));
    const fit::Mesh turned = fit::LoadModel(Glb({{"Box", -1, {}}}, mirror), "mirror.glb").meshes.at(0);
    const auto place = [&](size_t i) { return turned.vertices[turned.triangles[i]].position; };
    const BUVector3 middle(-.005f, .005f, .005f);
    for (size_t i = 0; i < turned.triangles.size(); i += 3)
        Check(((place(i + 1) - place(i)) ^ (place(i + 2) - place(i))).Dot(place(i) + place(i + 1) + place(i + 2) -
                                                                      middle * 3) > 0,
              "a mirrored mesh is inside out");
}

void Sound(const fit::Model& model)
{
    for (const fit::Mesh& mesh : model.meshes)
    {
        for (const uint32_t corner : mesh.triangles)
            Check(corner < mesh.vertices.size(), "a broken model has a wrong index");
        for (const fit::Vertex& vertex : mesh.vertices)
        {
            for (const BUVector3& v : {vertex.position, vertex.normal})
                Check(std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z),
                      "a broken model has a vertex that is not finite");
            for (size_t k = 0; k < fit::Vertex::kMaxInfluences; ++k)
                Check(vertex.weights[k] == 0 || vertex.joints[k] < model.joints.size(),
                      "a broken model has a wrong bone");
        }
    }
}

void Broken(const RZHierarchy& skeleton)
{
    const std::vector<uint8_t> good = Glb(Person());
    uint32_t random = 1;
    const auto next = [&](size_t size)
    {
        random = random * 1664525 + 1013904223;
        return size_t(random >> 8) % size;
    };
    size_t loaded = 0;
    for (size_t round = 0; round < 1500; ++round)
    {
        std::vector<uint8_t> bad = good;
        if (round % 10 == 0)
            bad.resize(next(bad.size()));
        for (size_t i = 0; i < 1 + round % 8 && !bad.empty(); ++i)
            bad[next(bad.size())] = round % 2 ? uint8_t(next(256)) : uint8_t('0' + next(10));
        fit::Model model;
        if (Rejects([&] { model = fit::LoadModel(bad, "bad.glb"); }))
            continue;
        ++loaded;
        Sound(model);
        if (!Rejects([&] { fit::FitRig(model, skeleton); }))
            Sound(model);
    }
    Check(loaded > 100, "only " + std::to_string(loaded) + " broken models were loaded");
}
} // namespace

int main()
{
    try
    {
        const RZHierarchy skeleton = GameSkeleton();
        Files();
        Places(skeleton);
        Variants(skeleton);
        Feet(skeleton);
        NoPerson(skeleton);
        Broken(skeleton);
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "fit_rig_test: %s\n", error.what());
        return 1;
    }
    std::puts("fit_rig_test: ok");
    return 0;
}
