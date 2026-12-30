#include "../BaseUtils/BUCRC.h"
#include "../BaseUtils/BUJson.h"
#include "../Resource/RZAnimScene.h"
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <stdexcept>

namespace
{
constexpr uint32_t kRig = 123, kSound = 0x0C;
constexpr float kFrame = 1.f / 30, kHalfTurn = 3.14159265f;
const char* const kNames[] = {"Root", "Arm_L", "Hand_L"};
enum Bones
{
    kRoot,
    kArm,
    kHand
};
// The parameters of an event: a type, a value and another two words.
const std::vector<uint8_t> kShot = {0, 0, 0, 16, 1, 2, 3, 4, 0, 0, 0, 16, 5, 6, 7, 8};

void Check(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error(message);
}
bool Near(float a, float b, float most = .002f) { return std::abs(a - b) <= most; }
// Quaternions with the opposite signs are the same turn.
bool IsSameTurn(const ANValue& a, const ANValue& b, float most = .002f)
{
    const float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    return Near(std::abs(dot), 1, most);
}
ANValue Turn(int axis, float angle)
{
    ANValue turn{0, 0, 0, std::cos(angle / 2)};
    turn[axis] = std::sin(angle / 2);
    return turn;
}
ANValue Multiply(const ANValue& a, const ANValue& b)
{
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}
uint32_t CRC(const char* name) { return BUCRC().Generate(name); }
template <class Function> bool Rejects(Function function)
{
    try
    {
        function();
    }
    catch (const std::exception&)
    {
        return true;
    }
    return false;
}

// A skeleton that was built is the same when it is read again.
void TestSkeleton(const RZHierarchy& skeleton)
{
    const RZHierarchy again = RZHierarchy::Load(skeleton.Build(), false);
    Check(again.name == skeleton.name && again.crc == skeleton.crc && again.centerBone == skeleton.centerBone &&
              again.bones.size() == skeleton.bones.size(),
          "The skeleton is another one.");
    std::vector<CMTransforms> bind;
    for (const RZHierarchy::Bone& bone : again.bones)
        bind.push_back(bone.bind);
    const std::vector<BUMatrix> world = again.WorldPose(bind);
    for (size_t i = 0; i < world.size(); ++i)
    {
        const RZHierarchy::Bone &a = skeleton.bones[i], &b = again.bones[i];
        Check(a.name == b.name && a.crc == b.crc && a.parent == b.parent && IsSameTurn(a.bind.rotation, b.bind.rotation),
              "A bone is another one.");
        const BUMatrix one = world[i] * b.inverseBind;
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 4; ++row)
                Check(Near(one.m[column][row], column == row), "The rest pose does not fit.");
    }
    RZHierarchy unnamed = skeleton;
    unnamed.name.clear();
    Check(Rejects([&] { unnamed.Build(); }), "A skeleton without a name was accepted.");
}

// A folder for this run, which goes away again.
struct Folder
{
    std::filesystem::path path = std::filesystem::temp_directory_path() / "pkzlib_animation_scene_test";
    Folder() { std::filesystem::create_directories(path); }
    ~Folder()
    {
        std::error_code error;
        for (const char* name : {"clip.glb", "clip.gltf", "clip.bin", "clip.anim.json"})
            std::filesystem::remove(path / name, error);
        std::filesystem::remove(path, error);
    }
    std::string File(const char* name) const { return (path / name).string(); }
};
std::string Read(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}
void Write(const std::string& path, const std::string& bytes) { std::ofstream(path, std::ios::binary) << bytes; }
std::string Replace(std::string text, const std::string& from, const std::string& to)
{
    const size_t at = text.find(from);
    Check(at != std::string::npos, "The file does not have " + from);
    return text.replace(at, from.size(), to);
}

// A root, an arm a meter above it and a hand another half to the left, which is -x in the game.
RZHierarchy Rig()
{
    RZHierarchy rig;
    rig.crc = kRig;
    rig.bones.resize(3);
    const ANValue places[] = {{0, 0, 0, 0}, {0, 1, 0, 0}, {-.5f, 0, 0, 0}};
    for (uint32_t i = 0; i < 3; ++i)
    {
        RZHierarchy::Bone& bone = rig.bones[i];
        bone.name = kNames[i];
        bone.crc = CRC(kNames[i]);
        bone.parent = i ? i - 1 : UINT32_MAX;
        bone.bind.translation = places[i];
        bone.localBind = bone.bind.Matrix();
    }
    return rig;
}
// For a second, the root goes a meter to +x and the arm turns by 90 degrees around x. The hand has no track.
CMTransforms PoseAt(Bones bone, float time)
{
    CMTransforms pose;
    pose.translation = {bone == kRoot ? time : 0, bone == kArm ? 1.f : 0, 0, 0};
    if (bone == kArm)
        pose.rotation = Turn(0, time * kHalfTurn / 2);
    return pose;
}
RZAnimScene Scene(bool little)
{
    RZAnimScene scene;
    scene.skeleton = Rig();
    RZAnimEdit& clip = scene.clip;
    clip.Rename("Test Clip");
    clip.littleEndian = little;
    clip.moveBone = CRC("Root");
    clip.clip.info.hierarchyCRC = kRig;
    clip.clip.info.duration = 1;
    clip.clip.info.interval = kFrame;
    clip.clip.info.flags = 2;
    for (const Bones bone : {kRoot, kArm})
    {
        std::vector<CMTransforms> frames;
        for (int i = 0; i <= 30; ++i)
            frames.push_back(PoseAt(bone, i * kFrame));
        clip.SetSamples(CRC(kNames[bone]), frames, true, true, false);
    }
    clip.events.push_back({.1f, 0xBE01F76D, 1, 0x1234, kShot});
    clip.events.push_back({.5f, 0x11111111, 0, 0x5678, kShot});
    clip.references.push_back({kSound, 0xABCDEF01});
    RZHAnim::MorphTrack morph;
    morph.crc = 0x6F7427CD;
    morph.weights.push_back({0, .5f, {0, 0, 0, 0}, {.5f, 0, 0, 0}, true});
    morph.weights.push_back({.5f, 1, {.5f, 0, 0, 0}, {.25f, 0, 0, 0}, true});
    clip.clip.morphTracks.push_back(morph);
    clip.bounds.push_back({0, 1, {0, .5f, 0, 3}, {0, .5f, 0, 3}});
    return scene;
}
// As the game gets it.
RZAnimEdit ThroughPackage(const RZAnimEdit& clip)
{
    const auto bytes = RZAnimEdit::BuildPackage({clip}, 900).Serialize();
    PKPackage package;
    package.isLittleEndian = clip.littleEndian;
    package.ReadFromMemory(bytes);
    const std::vector<RZAnimEdit> all = RZAnimEdit::LoadAll(package);
    Check(all.size() == 1 && all[0].crc == clip.crc, "The package does not have the clip");
    return all[0];
}
void CheckMotion(const RZAnimEdit& clip, float most = .002f)
{
    for (const float time : {0.f, .1f, .5f, .77f, 1.f})
    {
        const auto pose = clip.clip.Sample(Rig(), time);
        for (const Bones bone : {kRoot, kArm, kHand})
        {
            const CMTransforms wanted = bone == kHand ? Rig().bones[kHand].bind : PoseAt(bone, time);
            for (int i = 0; i < 3; ++i)
                Check(Near(pose[bone].translation[i], wanted.translation[i], most),
                      std::string(kNames[bone]) + " is in another place at " + std::to_string(time));
            Check(IsSameTurn(pose[bone].rotation, wanted.rotation, most),
                  std::string(kNames[bone]) + " is turned at " + std::to_string(time));
        }
    }
}

void RoundTrip(const Folder& folder, bool little)
{
    const std::string path = folder.File("clip.glb");
    const RZAnimScene scene = Scene(little);
    scene.Save(path);
    const RZAnimScene again = RZAnimScene::Load(path);
    Check(again.warnings.empty(), "An unchanged file gives warnings");
    const RZAnimEdit clip = ThroughPackage(again.clip);
    CheckMotion(clip);
    Check(clip.clip.name == "Test Clip" && clip.crc == scene.clip.crc && clip.littleEndian == little &&
              clip.moveBone == CRC("Root") && clip.clip.info.flags == 2 && Near(clip.clip.info.duration, 1),
          "The file lost what the clip is");
    Check(clip.clip.tracks.size() == 2, "A bone without a track got one");
    Check(clip.events.size() == 2 && Near(clip.events[0].time, .1f) && clip.events[0].type == 0xBE01F76D &&
              clip.events[0].flags == 1 && clip.events[0].key == 0x1234 && clip.events[0].parameters == kShot &&
              clip.events[1].key == 0x5678,
          "The events have changed");
    Check(clip.references.size() == 1 && clip.references[0].type == kSound && clip.references[0].crc == 0xABCDEF01,
          "The references have changed");
    const RZMorphWeights morphs = clip.clip.SampleMorphs(.75f);
    Check(morphs.size() == 1 && morphs[0].first == 0x6F7427CD && Near(morphs[0].second, .375f, .01f),
          "The morphs have changed");
    Check(clip.bounds.size() == 1 && Near(clip.bounds[0].from[1], .5f) && Near(clip.bounds[0].from[3], 3),
          "The bounds have changed");
}

// A bone beside the body does not make the sphere around it larger.
void FarHelper(const Folder& folder)
{
    const std::string path = folder.File("clip.glb");
    RZAnimScene scene = Scene(false);
    scene.skeleton.centerBone = kArm;
    RZHierarchy::Bone helper = scene.skeleton.bones[kArm];
    helper.name = "Helper";
    helper.crc = CRC("Helper");
    helper.bind.translation = {0, 9, 0, 0};
    helper.localBind = helper.bind.Matrix();
    scene.skeleton.bones.push_back(helper);
    scene.clip.SetSamples(helper.crc, std::vector<CMTransforms>(31, helper.bind), true, false, false);
    scene.clip.bounds[0].from[3] = scene.clip.bounds[0].to[3] = .1f;
    scene.Save(path);
    const float radius = RZAnimScene::Load(path).clip.bounds[0].from[3];
    Check(Near(radius, .5f), "The sphere is of another size than the body: " + std::to_string(radius));
}

void EditedDescription(const Folder& folder)
{
    const std::string path = folder.File("clip.glb"), text = folder.File("clip.anim.json");
    Scene(false).Save(path);
    const std::string original = Read(text);

    // The game shares the parameters of a key, so other parameters may not keep it.
    Write(text, Replace(original, "01020304", "01020305"));
    const RZAnimScene other = RZAnimScene::Load(path);
    Check(other.clip.events[0].key == RZAnimEdit::Event::kOwnParameters, "Changed parameters kept the old key");
    Check(other.clip.events[0].parameters[7] == 5 && other.clip.events[1].key == 0x5678, "The wrong event changed");

    Write(text, Replace(original, "Test Clip", "Other Clip"));
    Check(RZAnimScene::Load(path).clip.crc == CRC("Other Clip"), "A new name did not get its own CRC");

    // Less letters: the bone keeps what is played below the clip.
    Write(text, Replace(original, "\"Arm_L\": \"tr\"", "\"Arm_L\": \"r\""));
    for (const auto& track : RZAnimScene::Load(path).clip.clip.tracks)
        Check(track.boneCRC != CRC("Arm_L") || (track.translation.empty() && !track.rotation.empty()),
              "A channel is there that the file does not want");

    for (const char* wrong : {"", "{", "{}", "[1, 2]"})
    {
        Write(text, wrong);
        Check(Rejects([&] { RZAnimScene::Load(path); }), std::string("Accepted the description ") + wrong);
    }
    Write(text, Replace(original, "\"frame\": ", "\"frame\": 0.0000001, \"was\": "));
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Accepted a clip of millions of frames");
    Write(text, Replace(original, "\"Arm_L\": \"tr\"", "\"Tail\": \"tr\""));
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Accepted a bone that is not in the skeleton");
}

std::string Base64(const std::string& bytes)
{
    static const char letters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    for (size_t i = 0; i < bytes.size(); i += 3)
    {
        uint32_t three = 0;
        for (size_t k = 0; k < 3; ++k)
            three = three << 8 | (i + k < bytes.size() ? uint8_t(bytes[i + k]) : 0);
        for (size_t k = 0; k < 4; ++k)
            out += i + k <= bytes.size() ? letters[three >> (18 - 6 * k) & 63] : '=';
    }
    return out;
}
// What another program makes of the clip: 24 frames per second that do not start at 0, an armature above, a
// number after a name, an arm whose rest pose is turned, no hand, and no channels for what stands still.
void OtherProgram(const Folder& folder, bool hasOwnFile, bool isTurned)
{
    Scene(false).Save(folder.File("clip.glb"));
    constexpr int kKeys = 25;
    const ANValue rest = isTurned ? Turn(2, kHalfTurn / 2) : ANValue{0, 0, 0, 1};
    std::vector<float> times, moves, turns;
    for (int i = 0; i < kKeys; ++i)
    {
        const float time = i / 24.f;
        times.push_back((i + 1) / 24.f);
        const CMTransforms root = PoseAt(kRoot, time), arm = PoseAt(kArm, time);
        // x has the other sign in glTF, so turns have it in y and z.
        moves.insert(moves.end(), {-root.translation[0], root.translation[1], root.translation[2]});
        const ANValue& r = arm.rotation;
        const ANValue turn = Multiply({r[0], -r[1], -r[2], r[3]}, rest);
        turns.insert(turns.end(), turn.begin(), turn.end());
    }
    std::string data;
    for (const auto* values : {&times, &moves, &turns})
        data.append(reinterpret_cast<const char*>(values->data()), values->size() * 4);
    const auto number = [](size_t value) { return std::to_string(value); };
    const std::string uri = hasOwnFile ? "clip.bin" : "data:application/octet-stream;base64," + Base64(data);
    if (hasOwnFile)
        Write(folder.File("clip.bin"), data);
    std::string turn;
    for (const float value : rest)
        turn += (turn.empty() ? "" : ",") + std::to_string(value);
    const std::string text = R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[2]}],"nodes":[
        {"name":"Arm_L.001","translation":[0,1,0],"rotation":[)" +
                             turn + R"(]},
        {"name":"Root","children":[0]},
        {"name":"Armature","children":[1]}],
        "animations":[{"name":"Action","channels":[
            {"sampler":0,"target":{"node":1,"path":"translation"}},
            {"sampler":1,"target":{"node":0,"path":"rotation"}}],
        "samplers":[{"input":0,"output":1},{"input":0,"output":2,"interpolation":"LINEAR"}]}],
        "accessors":[
            {"bufferView":0,"componentType":5126,"count":25,"type":"SCALAR"},
            {"bufferView":1,"componentType":5126,"count":25,"type":"VEC3"},
            {"bufferView":2,"componentType":5126,"count":25,"type":"VEC4"}],
        "bufferViews":[
            {"buffer":0,"byteLength":)" +
                             number(kKeys * 4) + R"(},
            {"buffer":0,"byteOffset":)" +
                             number(kKeys * 4) + R"(,"byteLength":)" + number(kKeys * 12) + R"(},
            {"buffer":0,"byteOffset":)" +
                             number(kKeys * 16) + R"(,"byteLength":)" + number(kKeys * 16) + R"(}],
        "buffers":[{"byteLength":)" +
                             number(data.size()) + R"(,"uri":")" + uri + R"("}]})";
    const std::string path = folder.File("clip.gltf");
    Write(path, text);
    const RZAnimScene scene = RZAnimScene::Load(path);
    Check(scene.warnings.empty(), "A file of another program gives the warning: " +
                                      (scene.warnings.empty() ? std::string() : scene.warnings.front()));
    const RZAnimEdit clip = ThroughPackage(scene.clip);
    Check(Near(clip.clip.info.duration, 1), "24 frames per second changed the length");
    CheckMotion(clip, .003f);

    // The same file with more in it: nodes, accessors and data, which the last view has.
    const auto with =
        [&](std::string more, const std::string& nodes, const std::string& accessors, const std::vector<float>& values)
    {
        const std::string bytes(reinterpret_cast<const char*>(values.data()), values.size() * 4);
        more = Replace(more, "\"children\":[1]}]", "\"children\":[1]}" + nodes + "]");
        more = Replace(more, "\"type\":\"VEC4\"}]", "\"type\":\"VEC4\"}" + accessors + "]");
        const size_t views = more.rfind("}],", more.find("\"buffers\":["));
        more.insert(views + 1, ",{\"buffer\":1,\"byteLength\":" + number(bytes.size()) + "}");
        return more.substr(0, more.size() - 2) + ",{\"byteLength\":" + number(bytes.size()) +
               ",\"uri\":\"data:application/octet-stream;base64," + Base64(bytes) + "\"}]}";
    };
    const auto check = [&](const std::string& file, size_t warnings, const std::string& what)
    {
        Write(path, file);
        const RZAnimScene other = RZAnimScene::Load(path);
        Check(other.warnings.size() == warnings, what + " gives " + number(other.warnings.size()) + " warnings");
        const RZAnimEdit moved = ThroughPackage(other.clip);
        Check(Near(moved.clip.info.duration, 1), what + " changes the length");
        CheckMotion(moved, .003f);
    };
    // Ten seconds of a camera, and of the armature itself, which the game does not know.
    for (const bool isCamera : {true, false})
    {
        std::string more = with(text, ",{\"name\":\"Camera\"}",
                                ",{\"bufferView\":3,\"componentType\":5126,\"count\":2,\"type\":\"SCALAR\"},"
                                "{\"bufferView\":1,\"componentType\":5126,\"count\":2,\"type\":\"VEC3\"}",
                                {0, 10});
        more = Replace(more, "\"channels\":[",
                       "\"channels\":[{\"sampler\":2,\"target\":{\"node\":" + number(isCamera ? 3 : 2) +
                           ",\"path\":\"translation\"}},");
        more = Replace(more, "\"LINEAR\"}]", "\"LINEAR\"},{\"input\":3,\"output\":4}]");
        check(more, isCamera ? 0 : 1, isCamera ? "A camera" : "A moving armature");
    }
    // An armature that is a meter away, in the matrices of the skin or not.
    for (const float away : {0.f, 1.f})
    {
        std::vector<float> matrices = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -away, 0, 0, 1};
        const std::vector<float> arm = isTurned
                                           ? std::vector<float>{0, -1, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, -1, away, 0, 1}
                                           : std::vector<float>{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, -away, -1, 0, 1};
        matrices.insert(matrices.end(), arm.begin(), arm.end());
        std::string more =
            with(text, "", ",{\"bufferView\":3,\"componentType\":5126,\"count\":2,\"type\":\"MAT4\"}", matrices);
        more = Replace(more, "\"name\":\"Armature\"", "\"name\":\"Armature\",\"translation\":[1,0,0]");
        more = Replace(more,
                       "\"animations\":", "\"skins\":[{\"joints\":[1,0],\"inverseBindMatrices\":3}],\"animations\":");
        check(more, 1, "An armature in another place");
    }
    // Twice the same skeleton, and a body that can't be read.
    std::string twice = with(text,
                             ",{\"name\":\"Arm_L\"},{\"name\":\"Root\",\"children\":[3]},"
                             "{\"name\":\"Body\",\"mesh\":0,\"skin\":1}",
                             ",{\"componentType\":5126,\"count\":3,\"type\":\"VEC3\"}", {0});
    twice = Replace(twice, "\"animations\":",
                    "\"skins\":[{\"joints\":[4,3]},{\"joints\":[1,0]}],\"meshes\":[{\"primitives\":[{\"attributes\":{"
                    "\"POSITION\":3,\"NORMAL\":3,\"JOINTS_0\":3,\"WEIGHTS_0\":3},\"indices\":3}]}],\"animations\":");
    check(twice, 1, "A second skeleton");

    if (!hasOwnFile)
        return;
    Write(path, Replace(text, "clip.bin", "../clip.bin"));
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Read a file from another folder");
    Write(path, Replace(text, "\"count\":25", "\"count\":4000000000"));
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Read behind the end of the data");
    Write(path, Replace(text, "\"children\":[0]", "\"children\":[2]"));
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Accepted a node that is above itself");
}

void HalfTurn()
{
    // Exactly half a turn could go either way round, so the way of the frames has to stay.
    for (const float way : {-1.f, 1.f})
    {
        RZAnimEdit clip = Scene(false).clip;
        std::vector<CMTransforms> frames(31);
        for (int i = 0; i <= 30; ++i)
            frames[i].rotation = Turn(1, way * i * kFrame * kHalfTurn);
        clip.SetSamples(CRC("Root"), frames, true, true, false);
        const auto pose = ThroughPackage(clip).clip.Sample(Rig(), .5f);
        Check(IsSameTurn(pose[kRoot].rotation, Turn(1, way * kHalfTurn / 2)), "Half a turn went the other way");
    }
}

// Whatever is in a file, reading it ends with a scene or an exception.
void Damaged(const Folder& folder)
{
    const std::string path = folder.File("clip.glb");
    Scene(false).Save(path);
    const std::string good = Read(path);
    for (size_t size = 0; size < good.size(); size += good.size() / 40 + 1)
    {
        Write(path, good.substr(0, size));
        Check(Rejects([&] { RZAnimScene::Load(path); }), "Accepted a file that is cut off");
    }
    uint32_t random = 1;
    const auto next = [&](size_t end)
    {
        random = random * 1664525 + 1013904223;
        return size_t(random >> 8) % end;
    };
    for (int round = 0; round < 600; ++round)
    {
        std::string bad = good;
        for (size_t i = 0; i <= next(4); ++i)
            bad[next(bad.size())] = char(next(256));
        Write(path, bad);
        Rejects([&] { ThroughPackage(RZAnimScene::Load(path).clip); });
    }
    // The time of the last key, so that the clip would never end.
    const float most = 1e30f, one = 1;
    std::string bad = good;
    const std::string last(reinterpret_cast<const char*>(&one), 4);
    const size_t at = bad.rfind(last, bad.size());
    Check(at != std::string::npos, "The file has no time 1");
    for (size_t i = bad.find("BIN") + 4; i + 4 <= bad.size(); i += 4)
        if (std::memcmp(&bad[i], &one, 4) == 0)
            std::memcpy(&bad[i], &most, 4);
    Write(path, bad);
    Check(Rejects([&] { RZAnimScene::Load(path); }), "Accepted a clip without an end");
}
} // namespace

int main()
{
    try
    {
        Check(BUJson(200000).Write() == "200000" && BUJson(uint64_t(1) << 32).Write() == "4294967296" &&
                  BUJson(-3).Write() == "-3" && BUJson(.1f).Write() == "0.1",
              "Numbers are written in a way that other programs do not read");
        const Folder folder;
        RoundTrip(folder, false);
        RoundTrip(folder, true);
        FarHelper(folder);
        EditedDescription(folder);
        for (const bool hasOwnFile : {false, true})
            for (const bool isTurned : {false, true})
                OtherProgram(folder, hasOwnFile, isTurned);
        HalfTurn();
        RZHierarchy rig = Rig();
        rig.name = "Rig[Hi]";
        TestSkeleton(rig);
        Damaged(folder);
        std::puts("Animation scene tests passed");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
