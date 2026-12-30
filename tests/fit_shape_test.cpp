#include "../Resource/Fit/FitShape.h"
#include "test_helpers.h"
#include <cmath>
#include <cstdio>

using namespace TestHelpers;
using namespace pkzlib::fit;

namespace
{
constexpr float kPi = 3.14159265f;

struct Joint
{
    const char* name;
    int parent;
    BUVector3 position;
};
const std::vector<Joint> kJoints = {
    {"Root", -1, {0, 0, 0}},
    {"Bone_Hips", 0, {0, 1.1f, 0}},
    {"Bone_Neck", 1, {0, 1.55f, 0}},
    {"Bone_Head", 2, {0, 1.65f, .01f}},
    {"Bone_Shoulder_L", 1, {.02f, 1.48f, 0}},
    {"Bone_UpperArm_L", 4, {.2f, 1.45f, 0}},
    {"Bone_ForeArm_L", 5, {.4f, 1.29f, 0}},
    {"Bone_Hand_L", 6, {.6f, 1.14f, .03f}},
    {"Bone_Thigh_L", 1, {.09f, 1.03f, 0}},
    {"Bone_Calf_L", 8, {.12f, .55f, .01f}},
    {"Bone_Foot_L", 9, {.15f, .1f, -.02f}},
};
constexpr uint32_t kFirstSide = 4, kSideJoints = 7, kUpperArm = 5, kForeArm = 6, kHand = 7, kThigh = 8;

BUVector3 Mirrored(const BUVector3& v) { return {-v.x, v.y, v.z}; }

std::vector<Joint> Joints()
{
    static const std::vector<std::string> names = []
    {
        std::vector<std::string> result;
        for (size_t i = kFirstSide; i < kJoints.size(); ++i)
        {
            result.push_back(kJoints[i].name);
            result.back().back() = 'R';
        }
        return result;
    }();
    std::vector<Joint> joints = kJoints;
    for (size_t i = kFirstSide; i < kJoints.size(); ++i)
    {
        const int parent = kJoints[i].parent;
        joints.push_back({names[i - kFirstSide].c_str(), parent < int(kFirstSide) ? parent : parent + int(kSideJoints),
                          Mirrored(kJoints[i].position)});
    }
    return joints;
}

RZHierarchy Skeleton()
{
    RZHierarchy skeleton;
    skeleton.name = "Tester";
    const std::vector<Joint> joints = Joints();
    for (const Joint& joint : joints)
    {
        RZHierarchy::Bone bone;
        bone.name = joint.name;
        bone.parent = joint.parent < 0 ? UINT32_MAX : uint32_t(joint.parent);
        const BUVector3 local = joint.parent < 0 ? joint.position : joint.position - joints[joint.parent].position;
        bone.bind.translation[0] = -local.x;
        bone.bind.translation[1] = local.y;
        bone.bind.translation[2] = local.z;
        skeleton.bones.push_back(bone);
    }
    return skeleton;
}

struct Body
{
    std::vector<BUVector3> positions, normals;
    std::vector<uint32_t> bones, triangles;

    void Add(uint32_t bone, const BUVector3& from, const BUVector3& to, float wide, float deep, bool isRound = false)
    {
        constexpr uint32_t kRings = 12, kAround = 14;
        BUVector3 along = to - from;
        along.Normalize();
        BUVector3 side = along ^ (std::abs(along.z) < .8f ? BUVector3(0, 0, 1) : BUVector3(0, 1, 0));
        side.Normalize();
        const BUVector3 front = side ^ along;
        const uint32_t first = uint32_t(positions.size());
        for (uint32_t ring = 0; ring <= kRings; ++ring)
            for (uint32_t i = 0; i < kAround; ++i)
            {
                const float t = float(ring) / kRings, angle = 2 * kPi * float(i) / kAround;
                const float size = isRound ? std::max(std::sin(kPi * t), .02f) : t == 0 || t == 1 ? .02f : 1;
                const float at = isRound ? .5f - .5f * std::cos(kPi * t) : t;
                positions.push_back(from + (to - from) * at + side * (std::cos(angle) * wide * size) +
                                    front * (std::sin(angle) * deep * size));
                normals.push_back(side * (std::cos(angle) * deep) + front * (std::sin(angle) * wide));
                normals.back().Normalize();
                bones.push_back(bone);
            }
        for (uint32_t ring = 0; ring < kRings; ++ring)
            for (uint32_t i = 0; i < kAround; ++i)
            {
                const uint32_t a = first + ring * kAround + i, b = first + ring * kAround + (i + 1) % kAround;
                for (const uint32_t vertex : {a, a + kAround, b, b, a + kAround, b + kAround})
                    triangles.push_back(vertex);
            }
    }
};

Body Person()
{
    const std::vector<Joint> joints = Joints();
    Body body;
    body.Add(1, {0, 1, 0}, {0, 1.52f, 0}, .16f, .1f);
    body.Add(2, {0, 1.5f, 0}, {0, 1.66f, 0}, .05f, .05f);
    body.Add(3, {0, 1.6f, .02f}, {0, 1.87f, .02f}, .08f, .1f, true);
    for (uint32_t first = kFirstSide; first < joints.size(); first += kSideJoints)
    {
        const auto at = [&](uint32_t joint) { return joints[first + joint - kFirstSide].position; };
        const auto bone = [&](uint32_t joint) { return first + joint - kFirstSide; };
        body.Add(bone(5), at(5), at(6), .05f, .05f);
        body.Add(bone(6), at(6), at(7), .04f, .04f);
        body.Add(bone(7), at(7), at(7) + (at(7) - at(6)) * .8f, .02f, .05f, true);
        body.Add(bone(8), at(8), at(9), .075f, .075f);
        body.Add(bone(9), at(9), at(10), .05f, .05f);
        body.Add(bone(10), at(10) + BUVector3(0, -.05f, -.07f), at(10) + BUVector3(0, -.05f, .2f), .045f, .05f, true);
    }
    return body;
}

RZModelScene Original(const Body& body)
{
    RZModelScene scene;
    RZModelScene::Part& part = scene.parts.emplace_back();
    for (size_t i = 0; i < body.positions.size(); ++i)
    {
        RZModelScene::Vertex vertex;
        vertex.position = {-body.positions[i].x, body.positions[i].y, body.positions[i].z};
        vertex.normal = {-body.normals[i].x, body.normals[i].y, body.normals[i].z};
        vertex.bones[0] = uint16_t(body.bones[i]);
        vertex.weights[0] = 1;
        part.vertices.push_back(vertex);
    }
    for (size_t i = 0; i < body.triangles.size(); i += 3)
        for (const size_t k : {0, 2, 1})
            part.triangles.push_back(body.triangles[i + k]);
    return scene;
}

Model Statue(const Body& body)
{
    Model model;
    Mesh& mesh = model.meshes.emplace_back();
    mesh.name = "Statue";
    mesh.triangles = body.triangles;
    for (size_t i = 0; i < body.positions.size(); ++i)
    {
        Vertex vertex;
        vertex.position = body.positions[i];
        vertex.normal = body.normals[i];
        vertex.joints[0] = 77;
        vertex.weights[0] = 1;
        mesh.vertices.push_back(vertex);
    }
    return model;
}

Body WithRaisedArms(Body body, float angle)
{
    const std::vector<Joint> joints = Joints();
    for (size_t i = 0; i < body.positions.size(); ++i)
        for (const uint32_t first : {kFirstSide, kFirstSide + kSideJoints})
        {
            const uint32_t part = body.bones[i] - first + kFirstSide;
            if (part != kUpperArm && part != kForeArm && part != kHand)
                continue;
            const BUVector3 shoulder = joints[first + kUpperArm - kFirstSide].position;
            const float turn = first == kFirstSide ? angle : -angle, c = std::cos(turn), s = std::sin(turn);
            const BUVector3 p = body.positions[i] - shoulder, n = body.normals[i];
            body.positions[i] = shoulder + BUVector3(p.x * c - p.y * s, p.x * s + p.y * c, p.z);
            body.normals[i] = BUVector3(n.x * c - n.y * s, n.x * s + n.y * c, n.z);
        }
    return body;
}

Body WithStride(Body body, float left, float right)
{
    const std::vector<Joint> joints = Joints();
    for (size_t i = 0; i < body.positions.size(); ++i)
        for (const uint32_t first : {kFirstSide, kFirstSide + kSideJoints})
        {
            const uint32_t part = body.bones[i] - first + kFirstSide;
            if (part < kThigh || part >= kFirstSide + kSideJoints)
                continue;
            const BUVector3 hip = joints[first + kThigh - kFirstSide].position;
            const float turn = first == kFirstSide ? left : right, c = std::cos(turn), s = std::sin(turn);
            const BUVector3 p = body.positions[i] - hip, n = body.normals[i];
            body.positions[i] = hip + BUVector3(p.x, p.y * c - p.z * s, p.y * s + p.z * c);
            body.normals[i] = BUVector3(n.x, n.y * c - n.z * s, n.y * s + n.z * c);
        }
    return body;
}

Model WithProp(Model model, float away, float size)
{
    Mesh& mesh = model.meshes.emplace_back();
    mesh.name = "Prop";
    mesh.triangles = {0, 1, 2};
    mesh.vertices.resize(3);
    for (size_t i = 0; i < 3; ++i)
        mesh.vertices[i].position = {away + (i == 1 ? size : 0), 1 + (i == 2 ? size : 0), 0};
    return model;
}

void CheckFit(const Body& body, Model model, const std::string& what)
{
    const RZHierarchy skeleton = Skeleton();
    const RZModelScene original = Original(body);
    FitShape(model, skeleton, original);
    const std::vector<Joint> joints = Joints();
    Check(model.joints.size() == joints.size(), what + ": the bones are not those of the game");
    for (size_t i = 0; i < joints.size(); ++i)
        Check(model.joints[i].name == joints[i].name && model.joints[i].parent == skeleton.bones[i].parent &&
                  (model.joints[i].position - joints[i].position).Length() < 1e-4f,
              what + ": a bone is wrong");
    double away = 0, right = 0, facing = 0;
    const std::vector<Vertex>& vertices = model.meshes[0].vertices;
    for (size_t i = 0; i < vertices.size(); ++i)
    {
        const Vertex& vertex = vertices[i];
        float sum = 0;
        for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
        {
            Check(vertex.joints[k] < joints.size() && vertex.weights[k] >= 0 && (k < 4 || vertex.weights[k] == 0),
                  what + ": a weight is wrong");
            sum += vertex.weights[k];
            if (vertex.joints[k] == body.bones[i])
                right += vertex.weights[k];
        }
        Check(std::abs(sum - 1) < 1e-4f, what + ": the weights do not add up");
        away += (vertex.position - body.positions[i]).Length();
        facing += vertex.normal.Dot(body.normals[i]);
    }
    const double count = double(vertices.size());
    std::printf("%-12s %.1f mm away, weights %.3f, normals %.3f\n", what.c_str(), away / count * 1000, right / count,
                facing / count);
    Check(away / count < .015, what + ": the vertices are not at the bind pose");
    Check(right / count > .85, what + ": the weights are on the wrong bones");
    Check(facing / count > .95, what + ": the normals are wrong");
}

std::string ErrorOf(Model model, const RZHierarchy& skeleton, const RZModelScene& original)
{
    try
    {
        FitShape(model, skeleton, original);
    }
    catch (const std::runtime_error& error)
    {
        return error.what();
    }
    return "";
}

void TestPoses()
{
    const Body body = Person();
    CheckFit(body, Statue(body), "bind pose");
    const Model raised = Statue(WithRaisedArms(body, .65f));
    CheckFit(body, raised, "T pose");
    CheckFit(body, Statue(WithRaisedArms(body, -.6f)), "arms down");

    Model turned = raised;
    for (Vertex& vertex : turned.meshes[0].vertices)
    {
        const BUVector3 p = vertex.position * 100, n = vertex.normal;
        vertex.position = {p.x + 40, -p.z, p.y - 900};
        vertex.normal = {n.x, -n.z, n.y};
    }
    CheckFit(body, turned, "Z up");

    Model first = raised, second = raised;
    FitShape(first, Skeleton(), Original(body));
    FitShape(second, Skeleton(), Original(body));
    for (size_t i = 0; i < first.meshes[0].vertices.size(); ++i)
    {
        const Vertex &a = first.meshes[0].vertices[i], &b = second.meshes[0].vertices[i];
        Check(a.position == b.position && a.joints == b.joints && a.weights == b.weights, "two runs differ");
    }
}

void TestStrides()
{
    const Body body = Person();
    const Body raised = WithRaisedArms(body, .65f), lowered = WithRaisedArms(body, -.6f);
    for (const float degrees : {-20.f, -8.f, 8.f, 20.f})
    {
        const float turn = degrees * kPi / 180;
        const std::string name = std::to_string(int(degrees));
        CheckFit(body, Statue(WithStride(raised, turn, -turn)), "stride " + name);
    }
    CheckFit(body, Statue(WithStride(raised, -.35f, 0)), "one leg");
    for (const float turn : {-.44f, .44f})
        CheckFit(body, Statue(WithStride(lowered, turn, -turn)), turn < 0 ? "walk left" : "walk right");
}

void TestStrayParts()
{
    const Body body = Person();
    const Model statue = Statue(WithRaisedArms(body, .65f));
    CheckFit(body, WithProp(statue, 300, .01f), "prop at 300 m");
    CheckFit(body, WithProp(statue, 1e6f, .1f), "prop at 1e6 m");

    Model stray = statue;
    stray.meshes.emplace_back().vertices.resize(1);
    stray.meshes.back().vertices[0].position = {1e30f, 0, 0};
    CheckFit(body, stray, "unused");
}

void TestErrors()
{
    const Body body = Person();
    const RZHierarchy skeleton = Skeleton();
    const RZModelScene original = Original(body);
    Body ball, pole;
    ball.Add(0, {0, 0, 0}, {0, 2, 0}, 1, 1, true);
    pole.Add(0, {0, 0, 0}, {0, 2, 0}, .05f, .05f);
    for (const Body& shape : {ball, pole})
        Check(ErrorOf(Statue(shape), skeleton, original).find("standing person") != std::string::npos,
              "a shape that is no person was accepted");
    Model speck = WithProp({}, 0, .01f);
    speck.meshes[0].vertices.push_back(speck.meshes[0].vertices[0]);
    speck.meshes[0].vertices[3].position.x = 300;
    for (const Model& model : {speck, WithProp(WithProp({}, 0, 1), 300, 1)})
        Check(ErrorOf(model, skeleton, original).find("standing person") != std::string::npos,
              "loose triangles were accepted");
    Check(!ErrorOf({}, skeleton, original).empty(), "an empty model was accepted");

    Model broken = Statue(body);
    broken.meshes[0].triangles[5] = 1000000;
    Check(ErrorOf(broken, skeleton, original).find("not there") != std::string::npos, "a wrong triangle was accepted");
    broken = Statue(body);
    broken.meshes[0].vertices[3].position.y = NAN;
    Check(!ErrorOf(broken, skeleton, original).empty(), "a vertex without a place was accepted");
    broken = Statue(body);
    for (Vertex& vertex : broken.meshes[0].vertices)
        vertex.position = {1, 2, 3};
    Check(!ErrorOf(broken, skeleton, original).empty(), "a model without a size was accepted");

    RZHierarchy other = skeleton;
    other.bones[kHand].name = "Paw";
    Check(ErrorOf(Statue(body), other, original).find("Bone_Hand_L") != std::string::npos,
          "a missing bone was not named");
}
} // namespace

int main()
{
    try
    {
        TestPoses();
        TestStrides();
        TestStrayParts();
        TestErrors();
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "FAIL: %s\n", error.what());
        return 1;
    }
    std::puts("Fit shape tests passed.");
    return 0;
}
