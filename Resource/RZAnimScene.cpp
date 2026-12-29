#include "RZAnimScene.h"
#include "../BaseUtils/BUCRC.h"
#include "../BaseUtils/BUJson.h"
#include "detail/AnimationReader.h"
#include "detail/GltfSkeleton.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>

using namespace pkzlib::animation_detail;
using namespace pkzlib::gltf;

namespace
{
constexpr float kLongest = 3600, kMostFrames = 100000;
constexpr int kFormat = 1; // of the text file
constexpr uint32_t kNoBone = UINT32_MAX;
constexpr float kSameRest = 1e-3f; // in metres and in parts of a direction
constexpr float kSameLength = .5f; // of a frame of the slowest usual program
constexpr float kSlowestFrame = 1 / 24.f;
constexpr float kBoundsRoom = .25f; // around the bones, for the flesh
constexpr float kLeastBoneRadius = .008f;

// ---- Both files ----

std::string NameOf(const RZHierarchy& skeleton, uint32_t crc)
{
    for (const RZHierarchy::Bone& bone : skeleton.bones)
        if (bone.crc == crc)
            return BoneName(bone);
    return Hex(crc);
}

// Groups of four bytes, as the parameters of the engine are mostly words.
std::string ToText(const std::vector<uint8_t>& bytes)
{
    std::string text;
    char digits[4];
    for (size_t i = 0; i < bytes.size(); ++i)
    {
        std::snprintf(digits, sizeof(digits), "%02X", bytes[i]);
        text.append(i && i % 4 == 0 ? " " : "").append(digits);
    }
    return text;
}
std::vector<uint8_t> ToBytes(const std::string& text)
{
    std::vector<uint8_t> bytes;
    int digits = 0, value = 0;
    for (const char c : text)
    {
        if (c == ' ')
            continue;
        const int digit = c >= '0' && c <= '9'   ? c - '0'
                          : c >= 'A' && c <= 'F' ? c - 'A' + 10
                          : c >= 'a' && c <= 'f' ? c - 'a' + 10
                                                 : -1;
        if (digit < 0)
            throw std::runtime_error("\"" + text + "\" are no bytes.");
        value = value * 16 + digit;
        if (++digits % 2 == 0)
        {
            bytes.push_back(static_cast<uint8_t>(value));
            value = 0;
        }
    }
    if (digits % 2)
        throw std::runtime_error("\"" + text + "\" has half a byte.");
    return bytes;
}
uint32_t Sum(const std::vector<uint8_t>& bytes) { return BUCRC().GenerateRaw(bytes.data(), bytes.size()); }

// What events of Edge of Time do, found in the code of the game. Only for people who read the file.
const char* WhatIs(uint32_t type)
{
    switch (type)
    {
    case 0x8F205D8C: return "plays a sound";
    case 0x58E4CE67: return "plays a sound of the character";
    case 0xE05CBE92: return "plays a random sound of the enemy";
    case 0xBE01F76D: return "shoots a web from a hand";
    case 0xADD880ED: return "starts an effect";
    case 0x176B1708: return "starts an effect at a bone";
    case 0x956D7134: return "switches the volumes of an attack on";
    case 0xE777D085: return "switches the volumes of an attack off, probably";
    case 0x53AB8571: return "shows an effect on parts of the body";
    case 0x41DADC62: return "draws a web to the target";
    case 0x9ED1334D: return "a foot on the ground, probably";
    default: return nullptr;
    }
}

// ---- The skeleton ----

// Additive clips hold what they add to a pose. They go over the bind pose to be seen.
CMTransforms Add(const CMTransforms& base, const CMTransforms& delta)
{
    CMTransforms sum;
    const ANValue &a = base.rotation, &b = delta.rotation;
    sum.rotation = {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
    for (int i = 0; i < 3; ++i)
    {
        sum.translation[i] = base.translation[i] + delta.translation[i];
        sum.scale[i] = base.scale[i] * delta.scale[i];
    }
    return sum;
}
CMTransforms Subtract(const CMTransforms& sum, const CMTransforms& base)
{
    CMTransforms inverse, delta;
    inverse.rotation = {-base.rotation[0], -base.rotation[1], -base.rotation[2], base.rotation[3]};
    delta = Add(inverse, sum);
    for (int i = 0; i < 3; ++i)
    {
        delta.translation[i] = sum.translation[i] - base.translation[i];
        delta.scale[i] = base.scale[i] != 0 ? sum.scale[i] / base.scale[i] : 1;
    }
    return delta;
}

CMTransforms Decompose(const BUMatrix& matrix)
{
    BUVector3 scale, move;
    BUQuaternion turn;
    matrix.Decompose(scale, turn, move);
    CMTransforms t;
    t.translation = {move.x, move.y, move.z, 0};
    t.rotation = Normalize({turn.x, turn.y, turn.z, turn.w});
    t.scale = {scale.x, scale.y, scale.z, 0};
    return t;
}
float Distance(const BUMatrix& a, const BUMatrix& b)
{
    float most = 0;
    for (int c = 0; c < 4; ++c)
        for (int r = 0; r < 3; ++r)
            most = std::max(most, std::abs(a.m[c][r] - b.m[c][r]));
    return most;
}

// Thin pyramids from each bone to the next ones.
RZAnimScene::Mesh DrawBones(const RZHierarchy& skeleton)
{
    RZAnimScene::Mesh mesh;
    mesh.name = "Bones";
    const std::vector<BUMatrix> world = skeleton.WorldPose(BindPose(skeleton));
    const auto place = [&](size_t bone)
    { return BUVector3(world[bone].m[3][0], world[bone].m[3][1], world[bone].m[3][2]); };
    const auto triangle = [&](uint16_t bone, const BUVector3& a, const BUVector3& b, const BUVector3& c)
    {
        BUVector3 normal = (b - a) ^ (c - a);
        const float length = normal.Length();
        normal = length > 1e-9f ? normal * (1 / length) : BUVector3(0, 1, 0);
        for (const BUVector3& corner : {a, b, c})
        {
            mesh.indices.push_back(static_cast<uint32_t>(mesh.joints.size()));
            mesh.positions.insert(mesh.positions.end(), {corner.x, corner.y, corner.z});
            mesh.normals.insert(mesh.normals.end(), {normal.x, normal.y, normal.z});
            mesh.joints.push_back({bone, 0, 0, 0});
            mesh.weights.push_back({1, 0, 0, 0});
        }
    };
    for (size_t i = 0; i < skeleton.bones.size(); ++i)
    {
        const bool hasParent = skeleton.bones[i].parent < skeleton.bones.size();
        const uint16_t mover = uint16_t(hasParent ? skeleton.bones[i].parent : i);
        const BUVector3 end = place(i), begin = hasParent ? place(mover) : end + BUVector3(0, -.05f, 0);
        BUVector3 along = end - begin;
        const float length = along.Length();
        if (length < 1e-3f)
            continue;
        along = along * (1 / length);
        const BUVector3 other = std::abs(along.y) < .9f ? BUVector3(0, 1, 0) : BUVector3(1, 0, 0);
        BUVector3 side = along ^ other;
        side = side * (std::max(length * .06f, kLeastBoneRadius) / side.Length());
        const BUVector3 up = along ^ side;
        const std::array<BUVector3, 4> ring = {begin + side, begin + up, begin - side, begin - up};
        for (size_t k = 0; k < 4; ++k)
        {
            triangle(mover, ring[k], ring[(k + 1) % 4], end);
            triangle(mover, ring[(k + 1) % 4], ring[k], begin);
        }
    }
    return mesh;
}

// ---- glTF, writing ----

BUJson WriteMesh(Writer& out, const RZAnimScene::Mesh& mesh)
{
    std::vector<float> positions = mesh.positions, normals = mesh.normals;
    for (size_t i = 0; i < positions.size(); i += 3)
        positions[i] = -positions[i];
    for (size_t i = 0; i + 2 < normals.size(); i += 3)
    {
        const float length =
            std::sqrt(normals[i] * normals[i] + normals[i + 1] * normals[i + 1] + normals[i + 2] * normals[i + 2]);
        const float scale = length > 1e-6f ? 1 / length : 0;
        normals[i] *= -scale;
        normals[i + 1] = scale > 0 ? normals[i + 1] * scale : 1;
        normals[i + 2] *= scale;
    }
    std::vector<uint16_t> joints;
    std::vector<float> weights;
    for (size_t v = 0; v < mesh.joints.size(); ++v)
    {
        float sum = 0;
        for (const float weight : mesh.weights[v])
            sum += weight;
        for (size_t i = 0; i < 4; ++i)
        {
            const float weight = sum > 0 ? mesh.weights[v][i] / sum : float(i == 0);
            weights.push_back(weight);
            joints.push_back(weight > 0 ? mesh.joints[v][i] : 0);
        }
    }
    std::vector<uint32_t> indices = mesh.indices;
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
        std::swap(indices[i + 1], indices[i + 2]);
    BUJson attributes = BUJson::Object();
    attributes.Set("POSITION", out.Accessor(positions, "VEC3", 3, kFloat, Writer::kVertices, true));
    attributes.Set("NORMAL", out.Accessor(normals, "VEC3", 3, kFloat, Writer::kVertices));
    if (!mesh.texcoords.empty())
        attributes.Set("TEXCOORD_0", out.Accessor(mesh.texcoords, "VEC2", 2, kFloat, Writer::kVertices));
    attributes.Set("JOINTS_0", out.Accessor(joints, "VEC4", 4, kUint16, Writer::kVertices));
    attributes.Set("WEIGHTS_0", out.Accessor(weights, "VEC4", 4, kFloat, Writer::kVertices));
    const uint32_t triangles = out.Accessor(indices, "SCALAR", 1, kUint32, Writer::kTriangles);
    return BUJson::Object({{"attributes", std::move(attributes)}, {"indices", triangles}, {"material", 0}});
}

// ---- glTF, reading ----

struct Channel
{
    enum class Kind
    {
        Hold,
        Linear,
        Cubic
    };
    Kind kind = Kind::Linear;
    std::vector<float> times;
    std::vector<ANValue> values; // three for each time with Cubic: tangent in, value, tangent out

    const ANValue& Value(size_t key) const { return kind == Kind::Cubic ? values[key * 3 + 1] : values[key]; }
    bool HasMotion() const
    {
        for (size_t key = 1; key < times.size(); ++key)
            for (size_t i = 0; i < 4; ++i)
                if (std::abs(Value(key)[i] - Value(0)[i]) > 1e-4f)
                    return true;
        return false;
    }

    ANValue Sample(float time, bool isTurn) const
    {
        const size_t next = std::upper_bound(times.begin(), times.end(), time) - times.begin();
        if (next == 0)
            return Value(0);
        const size_t key = next - 1;
        if (next == times.size() || kind == Kind::Hold)
            return Value(key);
        const float length = times[next] - times[key], t = (time - times[key]) / length;
        const ANValue& a = Value(key);
        ANValue b = Value(next), out{};
        if (kind == Kind::Cubic)
        {
            const float t2 = t * t, t3 = t2 * t;
            for (int i = 0; i < 4; ++i)
                out[i] = (2 * t3 - 3 * t2 + 1) * a[i] + length * (t3 - 2 * t2 + t) * values[key * 3 + 2][i] +
                         (3 * t2 - 2 * t3) * b[i] + length * (t3 - t2) * values[next * 3][i];
            return isTurn ? Normalize(out) : out;
        }
        float left = 1 - t, right = t;
        if (isTurn)
        {
            float dot = 0;
            for (int i = 0; i < 4; ++i)
                dot += a[i] * b[i];
            if (dot < 0)
            {
                dot = -dot;
                for (float& x : b)
                    x = -x;
            }
            if (dot < .9995f)
            {
                const float angle = std::acos(std::min(dot, 1.f));
                left = std::sin(left * angle) / std::sin(angle);
                right = std::sin(right * angle) / std::sin(angle);
            }
        }
        for (int i = 0; i < 4; ++i)
            out[i] = left * a[i] + right * b[i];
        return isTurn ? Normalize(out) : out;
    }
};

struct Node
{
    std::string name;
    uint32_t parent = kNoBone, bone = kNoBone;
    CMTransforms rest;
    std::optional<Channel> translation, rotation, scale;

    CMTransforms Sample(float time) const
    {
        CMTransforms t = rest;
        if (translation)
            t.translation = translation->Sample(time, false);
        if (rotation)
            t.rotation = rotation->Sample(time, true);
        if (scale)
            t.scale = scale->Sample(time, false);
        return t;
    }
};

class SceneFile : public GltfFile
{
public:
    explicit SceneFile(const std::string& path) : GltfFile(ReadAll(path), path) {}

    std::vector<ANValue> Values(uint32_t index, uint32_t parts, bool isTurn) const
    {
        const std::vector<float> floats = Floats(index, parts);
        std::vector<ANValue> values(floats.size() / parts);
        for (size_t i = 0; i < values.size(); ++i)
            std::copy_n(floats.begin() + i * parts, parts, values[i].begin());
        if (isTurn)
            for (ANValue& value : values)
                value = Normalize(value);
        return values;
    }

    std::vector<Node> Nodes() const
    {
        const std::vector<BUJson>& list = List("nodes");
        std::vector<Node> nodes(list.size());
        for (size_t i = 0; i < list.size(); ++i)
        {
            if (const BUJson* name = list[i].Find("name"))
                nodes[i].name = name->AsString();
            const auto read = [&](const char* name, ANValue& value, size_t count)
            {
                const BUJson* found = list[i].Find(name);
                if (!found)
                    return;
                if (found->Items().size() != count)
                    throw std::runtime_error(path + " has a wrong " + name + ".");
                for (size_t k = 0; k < count; ++k)
                    value[k] = found->Items()[k].AsFloat();
            };
            read("translation", nodes[i].rest.translation, 3);
            read("rotation", nodes[i].rest.rotation, 4);
            read("scale", nodes[i].rest.scale, 3);
            nodes[i].rest.rotation = Normalize(nodes[i].rest.rotation);
            if (const BUJson* matrix = list[i].Find("matrix"))
            {
                if (matrix->Items().size() != 16)
                    throw std::runtime_error(path + " has a wrong matrix.");
                BUMatrix m;
                for (size_t k = 0; k < 16; ++k)
                    m.m[k / 4][k % 4] = matrix->Items()[k].AsFloat();
                nodes[i].rest = Decompose(m);
            }
            if (const BUJson* children = list[i].Find("children"))
            {
                for (const BUJson& child : children->Items())
                {
                    const uint32_t index = child.AsIndex();
                    if (index >= nodes.size() || nodes[index].parent != kNoBone)
                        throw std::runtime_error(path + " has nodes that are no tree.");
                    nodes[index].parent = uint32_t(i);
                }
            }
        }
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            size_t steps = 0;
            for (uint32_t at = uint32_t(i); at != kNoBone; at = nodes[at].parent)
                if (++steps > nodes.size())
                    throw std::runtime_error(path + " has nodes that are no tree.");
        }
        return nodes;
    }
};

std::vector<BUMatrix> WorldOf(const std::vector<Node>& nodes, float time, bool atRest)
{
    std::vector<BUMatrix> world(nodes.size());
    std::vector<bool> isDone(nodes.size());
    std::vector<uint32_t> open; // up to one that is done. A file can have any number of levels.
    for (size_t i = 0; i < nodes.size(); ++i)
    {
        for (uint32_t at = uint32_t(i); at != kNoBone && !isDone[at]; at = nodes[at].parent)
            open.push_back(at);
        for (; !open.empty(); open.pop_back())
        {
            const Node& node = nodes[open.back()];
            const BUMatrix local = (atRest ? node.rest : node.Sample(time)).Matrix();
            world[open.back()] = node.parent == kNoBone ? local : world[node.parent] * local;
            isDone[open.back()] = true;
        }
    }
    return world;
}

// ---- The text file ----

// Morphs have no finer steps in a package.
float Hundredths(float value) { return std::round(value * 100) / 100; }

BUJson WriteSphere(const ANValue& sphere) { return BUJson::Array({-sphere[0], sphere[1], sphere[2], sphere[3]}); }

BUJson Describe(const RZAnimScene& scene)
{
    const RZAnimEdit& clip = scene.clip;
    const RZAnimInfo& info = clip.clip.info;
    BUJson json = BUJson::Object();
    json.Set("format", kFormat);
    json.Set("name", clip.clip.name);
    if (BUCRC().Generate(clip.clip.name) != clip.crc)
        json.Set("crc", Hex(clip.crc)); // names of the game are cut, so theirs often does not fit
    json.Set("duration", info.duration).Set("frame", info.interval);
    json.Set("flags", info.flags).Set("languages", clip.languageMask);
    if (clip.littleEndian)
        json.Set("littleEndian", true);
    json.Set("skeleton", Hex(info.hierarchyCRC));
    if (clip.moveBone)
        json.Set("moveBone", NameOf(scene.skeleton, clip.moveBone));

    BUJson bones = BUJson::Object();
    for (const RZHierarchy::Bone& bone : scene.skeleton.bones)
    {
        for (const RZHAnim::Track& track : clip.clip.tracks)
        {
            if (track.boneCRC != bone.crc)
                continue;
            std::string channels;
            channels += track.translation.empty() ? "" : "t";
            channels += track.rotation.empty() ? "" : "r";
            channels += track.scale.empty() ? "" : "s";
            bones.Set(BoneName(bone), channels);
        }
    }
    json.Set("bones", std::move(bones));

    BUJson events = BUJson::Array();
    for (const RZAnimEdit::Event& event : clip.events)
    {
        BUJson item = BUJson::Object({{"time", event.time}, {"type", Hex(event.type)}});
        if (const char* what = WhatIs(event.type))
            item.Set("what", what);
        if (event.flags)
            item.Set("flags", event.flags);
        if (event.key != RZAnimEdit::Event::kOwnParameters)
            item.Set("key", Hex(event.key)).Set("keyIsFor", Hex(Sum(event.parameters)));
        item.Set("parameters", ToText(event.parameters));
        events.Add(std::move(item));
    }
    json.Set("events", std::move(events));
    BUJson references = BUJson::Array();
    for (const RZAnimEdit::Reference& reference : clip.references)
        references.Add(BUJson::Array({reference.type, Hex(reference.crc)}));
    json.Set("needs", std::move(references));

    BUJson morphs = BUJson::Object();
    for (const RZHAnim::MorphTrack& track : clip.clip.morphTracks)
    {
        BUJson points = BUJson::Array();
        for (const RZHAnim::Segment& key : track.weights)
            points.Add(BUJson::Array({key.start, key.end, Hundredths(key.from[0]), Hundredths(key.to[0])}));
        morphs.Set(Hex(track.crc), std::move(points));
    }
    json.Set("morphs", std::move(morphs));

    json.Set("center", BoneName(scene.skeleton.bones.at(scene.skeleton.centerBone)));
    if (!clip.bounds.empty())
    {
        // One sphere around all of them. It only has to be large enough.
        ANValue all = clip.bounds.front().from;
        for (const RZAnimEdit::Bounds& bounds : clip.bounds)
        {
            for (const ANValue& sphere : {bounds.from, bounds.to})
            {
                const float x = sphere[0] - all[0], y = sphere[1] - all[1], z = sphere[2] - all[2];
                const float distance = std::sqrt(x * x + y * y + z * z);
                if (distance + sphere[3] <= all[3])
                    continue;
                if (distance + all[3] <= sphere[3])
                {
                    all = sphere;
                    continue;
                }
                const float radius = (distance + all[3] + sphere[3]) / 2, move = (radius - all[3]) / distance;
                all = {all[0] + x * move, all[1] + y * move, all[2] + z * move, radius};
            }
        }
        json.Set("bounds", WriteSphere(all));
    }
    if (!clip.blendInfo.empty())
        json.Set("blendInfo", ToText(clip.blendInfo));

    // Name, parent, place, rotation and scale. The import needs it when a program has changed the rest pose.
    BUJson skeleton = BUJson::Array();
    for (const RZHierarchy::Bone& bone : scene.skeleton.bones)
    {
        CMTransforms bind = bone.bind;
        Mirror(bind);
        BUJson row = BUJson::Array({BoneName(bone), bone.parent < scene.skeleton.bones.size()
                                                        ? BUJson(BoneName(scene.skeleton.bones[bone.parent]))
                                                        : BUJson()});
        for (int i = 0; i < 3; ++i)
            row.Add(bind.translation[i]);
        for (int i = 0; i < 4; ++i)
            row.Add(bind.rotation[i]);
        for (int i = 0; i < 3; ++i)
            row.Add(bind.scale[i]);
        skeleton.Add(std::move(row));
    }
    json.Set("restPose", std::move(skeleton));
    return json;
}

// Reads all of the text file but the bones that the clip moves.
void ReadDescription(const BUJson& json, RZAnimScene& scene)
{
    if (json["format"].AsIndex() != kFormat)
        throw std::runtime_error("it was made by a newer version of this tool");
    RZAnimEdit& clip = scene.clip;
    RZAnimInfo& info = clip.clip.info;
    clip.clip.name = json["name"].AsString();
    if (clip.clip.name.empty() || clip.clip.name.size() >= CMChunkResourceHeader::kNameSize)
        throw std::runtime_error("\"name\" needs 1 to 63 letters");
    const auto text = [&](const char* name)
    {
        const BUJson* value = json.Find(name);
        return value ? value->AsString() : std::string();
    };
    const auto index = [&](const char* name, uint32_t other)
    {
        const BUJson* value = json.Find(name);
        return value ? value->AsIndex() : other;
    };
    clip.crc = ReadCRC(json.Find("crc") ? text("crc") : clip.clip.name);
    info.duration = json["duration"].AsFloat();
    info.interval = json["frame"].AsFloat();
    if (!(info.interval > 0) || info.interval > 1 || !(info.duration > 0) || info.duration > kLongest ||
        info.duration / info.interval > kMostFrames)
        throw std::runtime_error("\"duration\" or \"frame\" is wrong");
    info.flags = index("flags", 0);
    clip.languageMask = index("languages", 0x1F);
    clip.littleEndian = json.Find("littleEndian") && json["littleEndian"].AsBool();
    info.hierarchyCRC = ReadCRC(json["skeleton"].AsString());
    if (json.Find("moveBone"))
        clip.moveBone = ReadCRC(text("moveBone"));

    const auto items = [&](const char* name)
    {
        const BUJson* list = json.Find(name);
        return list ? list->Items() : std::vector<BUJson>();
    };
    for (const BUJson& item : items("events"))
    {
        RZAnimEdit::Event event;
        event.time = item["time"].AsFloat();
        event.type = ReadCRC(item["type"].AsString());
        event.flags = item.Find("flags") ? item["flags"].AsIndex() : 0;
        event.parameters = ToBytes(item["parameters"].AsString());
        if (event.parameters.size() < 12 || event.parameters.size() % 4)
            throw std::runtime_error("the parameters of an event need whole words, and at least 3");
        if (event.time < 0)
            throw std::runtime_error("an event has a time before the start");
        // Changed parameters may not go under the key of the old ones, the game would take whichever came first.
        if (item.Find("key") && ReadCRC(item["keyIsFor"].AsString()) == Sum(event.parameters))
            event.key = ReadCRC(item["key"].AsString());
        clip.events.push_back(std::move(event));
    }
    std::stable_sort(clip.events.begin(), clip.events.end(),
                     [](const RZAnimEdit::Event& a, const RZAnimEdit::Event& b) { return a.time < b.time; });
    for (const BUJson& item : items("needs"))
    {
        if (item.Items().size() != 2)
            throw std::runtime_error("\"needs\" is wrong");
        clip.references.push_back({item.Items()[0].AsIndex(), ReadCRC(item.Items()[1].AsString())});
    }
    if (const BUJson* morphs = json.Find("morphs"))
    {
        for (const auto& [name, points] : morphs->Members())
        {
            RZHAnim::MorphTrack track{ReadCRC(name), {}};
            for (const BUJson& point : points.Items())
            {
                if (point.Items().size() != 4)
                    throw std::runtime_error("a morph needs begin, end, from and to for each key");
                RZHAnim::Segment key;
                key.start = point.Items()[0].AsFloat();
                key.end = point.Items()[1].AsFloat();
                key.from[0] = point.Items()[2].AsFloat();
                key.to[0] = point.Items()[3].AsFloat();
                key.interpolate = true;
                track.weights.push_back(key);
            }
            clip.clip.morphTracks.push_back(std::move(track));
        }
        std::sort(clip.clip.morphTracks.begin(), clip.clip.morphTracks.end(),
                  [](const RZHAnim::MorphTrack& a, const RZHAnim::MorphTrack& b) { return a.crc < b.crc; });
    }
    if (json.Find("bounds"))
    {
        const std::vector<BUJson> sphere = items("bounds");
        if (sphere.size() != 4)
            throw std::runtime_error("\"bounds\" needs x, y, z and the radius");
        RZAnimEdit::Bounds bounds;
        bounds.from = {-sphere[0].AsFloat(), sphere[1].AsFloat(), sphere[2].AsFloat(), sphere[3].AsFloat()};
        clip.bounds.push_back(bounds);
    }
    clip.blendInfo = ToBytes(text("blendInfo"));

    RZHierarchy& skeleton = scene.skeleton;
    skeleton.crc = info.hierarchyCRC;
    std::unordered_map<std::string, uint32_t> places;
    for (const BUJson& row : items("restPose"))
    {
        const std::vector<BUJson>& cells = row.Items();
        if (cells.size() != 12)
            throw std::runtime_error("a row of \"restPose\" is wrong");
        RZHierarchy::Bone bone;
        bone.name = cells[0].AsString();
        bone.crc = ReadCRC(bone.name);
        if (!cells[1].IsNull())
        {
            const auto parent = places.find(cells[1].AsString());
            if (parent == places.end())
                throw std::runtime_error("the parent of " + bone.name + " has to come before it");
            bone.parent = parent->second;
        }
        for (int i = 0; i < 3; ++i)
            bone.bind.translation[i] = cells[2 + i].AsFloat();
        for (int i = 0; i < 4; ++i)
            bone.bind.rotation[i] = cells[5 + i].AsFloat();
        for (int i = 0; i < 3; ++i)
            bone.bind.scale[i] = cells[9 + i].AsFloat();
        bone.bind.rotation = Normalize(bone.bind.rotation);
        Mirror(bone.bind);
        if (!places.emplace(bone.name, uint32_t(skeleton.bones.size())).second)
            throw std::runtime_error("the bone " + bone.name + " is there twice");
        skeleton.bones.push_back(std::move(bone));
    }
    if (skeleton.bones.empty())
        throw std::runtime_error("\"restPose\" has no bones");
    if (json.Find("center"))
    {
        const auto place = places.find(text("center"));
        if (place == places.end())
            throw std::runtime_error("the skeleton has no bone " + text("center"));
        skeleton.centerBone = place->second;
    }
}

struct Moved
{
    uint32_t bone = 0;
    bool translation = false, rotation = false, scale = false;
};
std::vector<Moved> ReadBones(const BUJson& json, const RZHierarchy& skeleton)
{
    std::vector<Moved> out;
    for (const auto& [name, channels] : json["bones"].Members())
    {
        const uint32_t crc = ReadCRC(name);
        const auto bone = std::find_if(skeleton.bones.begin(), skeleton.bones.end(),
                                       [&](const RZHierarchy::Bone& other) { return other.crc == crc; });
        if (bone == skeleton.bones.end())
            throw std::runtime_error("the skeleton has no bone " + name);
        const std::string& letters = channels.AsString();
        if (letters.empty() || letters.find_first_not_of("trs") != std::string::npos)
            throw std::runtime_error("the bone " + name + " needs some of the letters t, r and s");
        out.push_back({uint32_t(bone - skeleton.bones.begin()), letters.find('t') != std::string::npos,
                       letters.find('r') != std::string::npos, letters.find('s') != std::string::npos});
    }
    return out;
}
} // namespace

std::string RZAnimScene::DescriptionPath(const std::string& path)
{
    const size_t dot = path.find_last_of("./\\");
    return (dot != std::string::npos && path[dot] == '.' ? path.substr(0, dot) : path) + ".anim.json";
}

void RZAnimScene::Save(const std::string& path) const
{
    if (!clip.camera.empty())
        throw std::runtime_error("An animation of a camera can't be exported.");
    if (clip.clip.tracks.empty())
        throw std::runtime_error("The animation moves no bones.");
    const RZAnimInfo& info = clip.clip.info;
    const std::vector<int> map = clip.clip.Map(skeleton);
    if (std::find(map.begin(), map.end(), -1) != map.end())
        throw std::runtime_error("The animation moves bones that the skeleton does not have.");
    const size_t count = skeleton.bones.size();

    Writer out;
    SkeletonNodes scene = WriteSkeleton(out, skeleton);
    BUJson &nodes = scene.nodes, &roots = scene.roots;

    BUJson meshes = BUJson::Array();
    std::vector<Mesh> bones;
    if (body.empty())
        bones.push_back(DrawBones(skeleton));
    for (const Mesh& mesh : body.empty() ? bones : body)
    {
        for (const std::array<uint16_t, 4>& vertex : mesh.joints)
            for (const uint16_t joint : vertex)
                if (joint >= count)
                    throw std::runtime_error("The body needs bones that the skeleton does not have.");
        roots.Add(uint64_t(nodes.Items().size()));
        nodes.Add(BUJson::Object({{"name", mesh.name}, {"mesh", uint64_t(meshes.Items().size())}, {"skin", 0}}));
        meshes.Add(BUJson::Object({{"name", mesh.name}, {"primitives", BUJson::Array({WriteMesh(out, mesh)})}}));
    }

    const uint32_t steps = std::max(1u, uint32_t(std::lround(info.duration / info.interval)));
    std::vector<float> times;
    std::vector<std::vector<CMTransforms>> frames;
    for (uint32_t i = 0; i <= steps; ++i)
    {
        times.push_back(i * info.interval);
        const float time = std::min(times.back(), info.duration);
        std::vector<CMTransforms> pose =
            clip.clip.IsAdditive() ? clip.clip.SampleDelta(skeleton, time) : clip.clip.Sample(skeleton, time);
        if (clip.clip.IsAdditive())
            for (size_t bone = 0; bone < count; ++bone)
                pose[bone] = Add(skeleton.bones[bone].bind, pose[bone]);
        for (CMTransforms& t : pose)
            Mirror(t);
        frames.push_back(std::move(pose));
    }
    const uint32_t input = out.Accessor(times, "SCALAR", 1, kFloat, Writer::kNothing, true);
    BUJson channels = BUJson::Array(), samplers = BUJson::Array();
    for (size_t i = 0; i < map.size(); ++i)
    {
        const auto write = [&](const char* target, const std::vector<RZHAnim::Segment>& keys,
                               ANValue CMTransforms::* part, uint32_t parts)
        {
            if (keys.empty())
                return;
            std::vector<float> values;
            ANValue before{};
            for (const std::vector<CMTransforms>& pose : frames)
            {
                ANValue value = pose[map[i]].*part;
                if (parts == 4)
                {
                    value = Normalize(value);
                    float dot = 0;
                    for (int k = 0; k < 4; ++k)
                        dot += value[k] * before[k];
                    if (dot < 0)
                        for (float& x : value)
                            x = -x;
                    before = value;
                }
                values.insert(values.end(), value.begin(), value.begin() + parts);
            }
            channels.Add(BUJson::Object({{"sampler", uint64_t(samplers.Items().size())},
                                         {"target", BUJson::Object({{"node", map[i]}, {"path", target}})}}));
            samplers.Add(BUJson::Object(
                {{"input", input}, {"output", out.Accessor(values, parts == 4 ? "VEC4" : "VEC3", parts, kFloat)}}));
        };
        const RZHAnim::Track& track = clip.clip.tracks[i];
        write("translation", track.translation, &CMTransforms::translation, 3);
        write("rotation", track.rotation, &CMTransforms::rotation, 4);
        write("scale", track.scale, &CMTransforms::scale, 3);
    }
    BUJson animations = BUJson::Array({BUJson::Object(
        {{"name", clip.clip.name}, {"channels", std::move(channels)}, {"samplers", std::move(samplers)}})});

    BUJson json = BUJson::Object();
    json.Set("asset", BUJson::Object({{"version", "2.0"}, {"generator", "PKZLib"}}));
    json.Set("scene", 0).Set("scenes", BUJson::Array({BUJson::Object({{"nodes", std::move(roots)}})}));
    json.Set("nodes", std::move(nodes)).Set("meshes", std::move(meshes)).Set("skins", BUJson::Array({scene.skin}));
    json.Set("materials",
             BUJson::Array({BUJson::Object(
                 {{"name", "Body"},
                  {"pbrMetallicRoughness", BUJson::Object({{"baseColorFactor", BUJson::Array({.55, .55, .6, 1})},
                                                           {"metallicFactor", 0},
                                                           {"roughnessFactor", .7}})}})}));
    json.Set("animations", std::move(animations));

    const std::vector<uint8_t> file = out.Finish(json);
    const std::string description = Describe(*this).Write(true);
    WriteAll(path, file.data(), file.size());
    WriteAll(DescriptionPath(path), description.data(), description.size());
}

RZAnimScene RZAnimScene::Load(const std::string& path)
{
    RZAnimScene scene;
    const std::string descriptionPath = DescriptionPath(path);
    std::vector<Moved> moved;
    try
    {
        const std::vector<uint8_t> text = ReadAll(descriptionPath);
        const BUJson json = BUJson::Parse(std::string(text.begin(), text.end()));
        ReadDescription(json, scene);
        moved = ReadBones(json, scene.skeleton);
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(descriptionPath + ": " + error.what());
    }
    const RZHierarchy& skeleton = scene.skeleton;
    RZAnimEdit& clip = scene.clip;
    RZAnimInfo& info = clip.clip.info;
    const size_t count = skeleton.bones.size();

    const SceneFile file(path);
    std::vector<Node> nodes = file.Nodes();

    // Which node is which bone. Programs may add a number when a name was there already.
    std::unordered_map<uint32_t, uint32_t> byCRC;
    for (size_t i = 0; i < count; ++i)
        byCRC.emplace(skeleton.bones[i].crc, uint32_t(i));
    std::vector<uint32_t> nodeOf(count, kNoBone);
    const auto assign = [&](size_t node, const std::string& name)
    {
        uint32_t crc = 0;
        try
        {
            crc = ReadCRC(name);
        }
        catch (const std::exception&)
        {
            return;
        }
        const auto bone = byCRC.find(crc);
        if (bone == byCRC.end() || nodeOf[bone->second] != kNoBone || nodes[node].bone != kNoBone)
            return;
        nodeOf[bone->second] = uint32_t(node);
        nodes[node].bone = bone->second;
    };
    // The animation: the one with the name of the clip, or the only one.
    const std::vector<BUJson>& animations = file.List("animations");
    const BUJson* animation = animations.size() == 1 ? &animations.front() : nullptr;
    for (const BUJson& candidate : animations)
        if (candidate.Find("name") && candidate["name"].AsString() == clip.clip.name)
            animation = &candidate;
    if (!animation)
        throw std::runtime_error(path + (animations.empty() ? " has no animation."
                                                            : " has more than one animation, and none has the name " +
                                                                  clip.clip.name + "."));
    std::vector<bool> isAnimated(nodes.size());
    for (const BUJson& channel : (*animation)["channels"].Items())
        if (const BUJson* node = channel["target"].Find("node"))
            if (node->AsIndex() < nodes.size())
                isAnimated[node->AsIndex()] = true;

    // The bones of the skin first, as an object can have the name of a bone. A scene can have the same skeleton twice,
    // then it is the one that the animation moves.
    const std::vector<BUJson>& skins = file.List("skins");
    std::vector<uint32_t> joints;
    std::vector<float> inverse;
    const BUJson* skin = nullptr;
    std::pair<size_t, size_t> most;
    for (const BUJson& candidate : skins)
    {
        std::pair<size_t, size_t> size{0, candidate["joints"].Items().size()};
        for (const BUJson& joint : candidate["joints"].Items())
            size.first += joint.AsIndex() < nodes.size() && isAnimated[joint.AsIndex()];
        if (!skin || size > most)
        {
            skin = &candidate;
            most = size;
        }
    }
    if (skin)
    {
        for (const BUJson& joint : (*skin)["joints"].Items())
        {
            joints.push_back(joint.AsIndex());
            if (joints.back() >= nodes.size())
                throw std::runtime_error(path + " has a skin with wrong bones.");
        }
        if (skin->Find("inverseBindMatrices"))
            inverse = file.Floats((*skin)["inverseBindMatrices"].AsIndex(), 16);
        if (inverse.size() < joints.size() * 16)
            inverse.clear();
    }
    std::vector<uint32_t> animated, others;
    for (uint32_t node = 0; node < nodes.size(); ++node)
        (isAnimated[node] ? animated : others).push_back(node);
    for (const std::vector<uint32_t>* group : {&joints, &animated, &others})
    {
        for (const uint32_t node : *group)
            assign(node, nodes[node].name);
        for (const uint32_t node : *group)
            assign(node, nodes[node].name.substr(0, nodes[node].name.find_last_of('.')));
    }
    std::vector<bool> hasBoneBelow(nodes.size());
    for (const uint32_t node : nodeOf)
        for (uint32_t at = node == kNoBone ? kNoBone : nodes[node].parent; at != kNoBone && !hasBoneBelow[at];
             at = nodes[at].parent)
            hasBoneBelow[at] = true;
    const auto isAboveBones = [&](uint32_t node)
    {
        for (uint32_t at = node; at != kNoBone; at = nodes[at].parent)
            if (nodes[at].bone != kNoBone)
                return false;
        return true;
    };

    bool hasMovingObject = false;
    float first = INFINITY, last = 0;
    for (const BUJson& channel : (*animation)["channels"].Items())
    {
        const BUJson& target = channel["target"];
        if (!target.Find("node"))
            continue;
        const uint32_t node = target["node"].AsIndex();
        const std::string& part = target["path"].AsString();
        if (node >= nodes.size() || (part != "translation" && part != "rotation" && part != "scale"))
            continue;
        // A camera or another object of the scene has nothing to do with the clip.
        if (nodes[node].bone == kNoBone && !hasBoneBelow[node])
            continue;
        const std::vector<BUJson>& samplers = (*animation)["samplers"].Items();
        const uint32_t index = channel["sampler"].AsIndex();
        if (index >= samplers.size())
            throw std::runtime_error(path + " has a channel without data.");
        Channel data;
        if (const BUJson* kind = samplers[index].Find("interpolation"))
            data.kind = kind->AsString() == "STEP"          ? Channel::Kind::Hold
                        : kind->AsString() == "CUBICSPLINE" ? Channel::Kind::Cubic
                                                            : Channel::Kind::Linear;
        data.times = file.Floats(samplers[index]["input"].AsIndex(), 1);
        const bool isTurn = part == "rotation";
        data.values = file.Values(samplers[index]["output"].AsIndex(), isTurn ? 4 : 3,
                                  isTurn && data.kind != Channel::Kind::Cubic);
        if (data.times.empty() ||
            data.values.size() != data.times.size() * (data.kind == Channel::Kind::Cubic ? 3 : 1) ||
            std::adjacent_find(data.times.begin(), data.times.end(), std::greater_equal<float>()) != data.times.end())
            throw std::runtime_error(path + " has a channel with wrong times.");
        if (nodes[node].bone == kNoBone && isAboveBones(node))
        {
            hasMovingObject |= data.HasMotion();
            continue;
        }
        first = std::min(first, data.times.front());
        last = std::max(last, data.times.back());
        (part == "translation" ? nodes[node].translation
         : isTurn              ? nodes[node].rotation
                               : nodes[node].scale) = std::move(data);
    }
    if (!std::isfinite(first))
        throw std::runtime_error(path + " has an animation that moves none of the bones.");

    // Programs round the length to their own frames, that alone is no change.
    const float length = last - first;
    if (length > kLongest || length / info.interval > kMostFrames)
        throw std::runtime_error(path + " has an animation that is too long.");
    if (length > 0 && std::abs(length - info.duration) > std::max(info.interval, kSlowestFrame) * kSameLength * 1.05f)
    {
        scene.warnings.push_back("the length has changed from " + std::to_string(info.duration) + " to " +
                                 std::to_string(length) + " s");
        info.duration = std::max(std::round(length / info.interval), 1.f) * info.interval;
        clip.blendInfo.clear();
    }
    const uint32_t steps = std::max(1u, uint32_t(std::lround(info.duration / info.interval)));

    // Whether the rest pose is still the one of the game, and else how to get from one to the other.
    const std::vector<BUMatrix> rest = skeleton.WorldPose(BindPose(skeleton));
    std::vector<BUMatrix> fileRest(count), toGame(count);
    std::vector<bool> isKnown(count);
    const std::vector<BUMatrix> restNodes = WorldOf(nodes, 0, true);
    // Nodes between the bones, or above them such as the armature of Blender, move all bones together. Above the
    // first bone that is only the place of the object in the scene, which the game does not know.
    bool hasNodesBetween = false;
    BUMatrix object;
    for (size_t bone = 0; bone < count; ++bone)
    {
        if (nodeOf[bone] == kNoBone)
            continue;
        const uint32_t above = nodes[nodeOf[bone]].parent, parent = skeleton.bones[bone].parent;
        const uint32_t expected = parent < count ? nodeOf[parent] : kNoBone;
        if (above == expected)
            continue;
        if (above != kNoBone && isAboveBones(above))
            object = restNodes[above];
        else
            hasNodesBetween = true;
    }
    const BUMatrix objectInverse = Invert(object);
    if (hasMovingObject || Distance(object, BUMatrix()) > kSameRest)
        scene.warnings.push_back(
            "the armature itself is moved or turned, which the game does not know. Move the bone at the top instead");

    // Programs do not agree on whether the matrices of the skin have the place of the object in them.
    float within = 0, without = 0;
    for (size_t i = 0; i < joints.size() && !inverse.empty(); ++i)
    {
        const uint32_t bone = nodes[joints[i]].bone;
        if (bone == kNoBone)
            continue;
        BUMatrix m;
        for (int k = 0; k < 16; ++k)
            m.m[k / 4][k % 4] = inverse[i * 16 + k];
        fileRest[bone] = Invert(m);
        isKnown[bone] = true;
        const BUMatrix plain = Mirror(fileRest[bone]), taken = Mirror(objectInverse * fileRest[bone]);
        for (int r = 0; r < 3; ++r)
        {
            without += std::abs(plain.m[3][r] - rest[bone].m[3][r]);
            within += std::abs(taken.m[3][r] - rest[bone].m[3][r]);
        }
    }
    const BUMatrix toSkeleton = within < without ? objectInverse : BUMatrix();
    for (size_t bone = 0; bone < count; ++bone)
        if (isKnown[bone])
            fileRest[bone] = Mirror(toSkeleton * fileRest[bone]);
    bool isSameRest = true;
    for (size_t bone = 0; bone < count; ++bone)
    {
        if (nodeOf[bone] == kNoBone)
            continue;
        if (!isKnown[bone])
            fileRest[bone] = Mirror(objectInverse * restNodes[nodeOf[bone]]);
        toGame[bone] = Invert(fileRest[bone]) * rest[bone];
        isSameRest &= Distance(fileRest[bone], rest[bone]) < kSameRest;
        // The bones may point elsewhere, but have to be in their places.
        BUMatrix moved = fileRest[bone];
        for (int r = 0; r < 3; ++r)
            if (std::abs(moved.m[3][r] - rest[bone].m[3][r]) > 10 * kSameRest)
            {
                scene.warnings.push_back("the rest pose of " + BoneName(skeleton.bones[bone]) +
                                         " was moved, which is taken out again");
                break;
            }
    }

    std::vector<std::string> missing;
    for (const Moved& one : moved)
        if (nodeOf[one.bone] == kNoBone)
            missing.push_back(BoneName(skeleton.bones[one.bone]));
    if (missing.size() == moved.size())
        throw std::runtime_error(path + " has none of the bones of the animation.");
    for (const std::string& name : missing)
        scene.warnings.push_back("the bone " + name + " is missing, it stays in its rest pose");

    std::vector<std::vector<CMTransforms>> samples(moved.size());
    // From the node of the parent to that of a bone. Not by way of the world, as the parent can have shrunk to nothing.
    const auto fromParent = [&](uint32_t parent, uint32_t node, float time) -> std::optional<BUMatrix>
    {
        BUMatrix between;
        for (uint32_t at = node; at != kNoBone; at = nodes[at].parent)
        {
            if (at == parent)
                return between;
            between = nodes[at].Sample(time).Matrix() * between;
        }
        return std::nullopt;
    };
    // The body hangs on the center bone. What is beside it are helpers, which can be far away.
    const auto isBody = [&](uint32_t bone)
    {
        while (bone < count && bone != skeleton.centerBone)
            bone = skeleton.bones[bone].parent;
        return bone < count;
    };
    float room = 0;
    ANValue middle = clip.bounds.empty() ? ANValue{} : clip.bounds.front().from;
    for (uint32_t step = 0; step <= steps; ++step)
    {
        const float time = std::min(first + std::min(step * info.interval, info.duration), last);
        std::vector<CMTransforms> pose = BindPose(skeleton);
        if (isSameRest && !hasNodesBetween)
        {
            for (size_t bone = 0; bone < count; ++bone)
            {
                if (nodeOf[bone] == kNoBone)
                    continue;
                pose[bone] = nodes[nodeOf[bone]].Sample(time);
                Mirror(pose[bone]);
            }
        }
        else
        {
            const std::vector<BUMatrix> world = WorldOf(nodes, time, false);
            std::vector<BUMatrix> posed(count);
            for (size_t bone = 0; bone < count; ++bone)
            {
                const uint32_t parent = skeleton.bones[bone].parent;
                const BUMatrix above = parent < count ? posed[parent] : BUMatrix();
                if (nodeOf[bone] == kNoBone)
                {
                    posed[bone] = above * pose[bone].Matrix();
                    continue;
                }
                posed[bone] = Mirror(objectInverse * world[nodeOf[bone]]) * toGame[bone];
                std::optional<BUMatrix> local;
                if (parent < count && nodeOf[parent] != kNoBone)
                    local = fromParent(nodeOf[parent], nodeOf[bone], time);
                if (local)
                    local = Invert(toGame[parent]) * Mirror(*local) * toGame[bone];
                else if (const std::optional<BUMatrix> back = TryInvert(above))
                    local = *back * posed[bone];
                if (!local)
                    continue; // what is in a bone without a size is not seen
                pose[bone] = Decompose(*local);
                for (int i = 0; i < 3; ++i)
                    if (std::abs(pose[bone].scale[i] - skeleton.bones[bone].bind.scale[i]) < kSameRest)
                        pose[bone].scale[i] = skeleton.bones[bone].bind.scale[i];
            }
        }
        const std::vector<BUMatrix> world = skeleton.WorldPose(pose);
        const BUMatrix& center = world[skeleton.centerBone];
        if (clip.bounds.empty() && step == 0)
            for (int r = 0; r < 3; ++r)
                middle[r] = world[moved.front().bone].m[3][r] - center.m[3][r];
        for (size_t i = 0; i < moved.size(); ++i)
        {
            const uint32_t bone = moved[i].bone;
            float distance = 0;
            for (int r = 0; r < 3; ++r)
            {
                const float away = world[bone].m[3][r] - center.m[3][r] - middle[r];
                distance += away * away;
            }
            if (skeleton.bones[bone].crc != clip.moveBone && isBody(bone))
                room = std::max(room, std::sqrt(distance));
            samples[i].push_back(clip.clip.IsAdditive() ? Subtract(pose[bone], skeleton.bones[bone].bind) : pose[bone]);
        }
    }
    for (size_t i = 0; i < moved.size(); ++i)
        clip.SetSamples(skeleton.bones[moved[i].bone].crc, samples[i], moved[i].translation, moved[i].rotation,
                        moved[i].scale);

    middle[3] = std::max(middle[3], room + (clip.bounds.empty() ? 2 * kBoundsRoom : 0));
    clip.bounds = {{0, info.duration, middle, middle}};
    for (RZAnimEdit::Event& event : clip.events)
    {
        if (event.time > info.duration + info.interval / 2)
            scene.warnings.push_back("an event is after the end, now it is at the end");
        event.time = std::min(event.time, info.duration);
    }

    // The body, so that a changed scene can be saved again. Nothing of it gets into a package, so one that can't be
    // read, such as a compressed one, is only left out.
    if (skin && joints.size() <= UINT16_MAX)
    {
        const auto read = [&](const BUJson& node, const BUJson& part)
        {
            const BUJson& attributes = part["attributes"];
            Mesh mesh;
            mesh.name = node.Find("name") ? node["name"].AsString() : "Body";
            mesh.positions = file.Floats(attributes["POSITION"].AsIndex(), 3);
            mesh.normals = file.Floats(attributes["NORMAL"].AsIndex(), 3);
            if (attributes.Find("TEXCOORD_0"))
                mesh.texcoords = file.Floats(attributes["TEXCOORD_0"].AsIndex(), 2);
            const std::vector<float> bones = file.Floats(attributes["JOINTS_0"].AsIndex(), 4);
            const std::vector<float> weights = file.Floats(attributes["WEIGHTS_0"].AsIndex(), 4);
            const size_t vertices = mesh.positions.size() / 3;
            if (vertices == 0 || bones.size() != vertices * 4 || weights.size() != vertices * 4 ||
                mesh.normals.size() != vertices * 3 ||
                (!mesh.texcoords.empty() && mesh.texcoords.size() != vertices * 2))
                throw std::runtime_error("its lists are not of the same length");
            for (size_t v = 0; v < vertices; ++v)
            {
                const auto place = [&](std::vector<float>& values, float move)
                {
                    const std::array<float, 4> old = {values[v * 3], values[v * 3 + 1], values[v * 3 + 2], move};
                    for (size_t r = 0; r < 3; ++r)
                    {
                        float value = 0;
                        for (size_t c = 0; c < 4; ++c)
                            value += toSkeleton.m[c][r] * old[c];
                        values[v * 3 + r] = r == 0 ? -value : value;
                    }
                };
                place(mesh.positions, 1);
                place(mesh.normals, 0); // the length is put right when it is written
                mesh.joints.emplace_back();
                mesh.weights.emplace_back();
                for (size_t i = 0; i < 4; ++i)
                {
                    const float joint = bones[v * 4 + i];
                    const uint32_t bone =
                        joint >= 0 && joint < float(joints.size()) ? nodes[joints[size_t(joint)]].bone : kNoBone;
                    mesh.joints.back()[i] = bone == kNoBone ? 0 : uint16_t(bone);
                    mesh.weights.back()[i] = bone == kNoBone ? 0 : weights[v * 4 + i];
                }
            }
            for (const float value : file.Floats(part["indices"].AsIndex(), 1))
            {
                if (value < 0 || value >= float(vertices))
                    throw std::runtime_error("its triangles are wrong");
                mesh.indices.push_back(uint32_t(value));
            }
            if (mesh.indices.empty())
                throw std::runtime_error("it has no triangles");
            for (size_t i = 0; i + 2 < mesh.indices.size(); i += 3)
                std::swap(mesh.indices[i + 1], mesh.indices[i + 2]);
            scene.body.push_back(std::move(mesh));
        };
        const auto tryRead = [&](const auto& function)
        {
            try
            {
                function();
            }
            catch (const std::exception& error)
            {
                scene.warnings.push_back(std::string("a part of the body is left out: ") + error.what());
            }
        };
        for (const BUJson& node : file.List("nodes"))
        {
            if (!node.Find("mesh") || !node.Find("skin"))
                continue;
            tryRead(
                [&]
                {
                    if (&file.Item("skins", node["skin"].AsIndex()) != skin)
                        return;
                    for (const BUJson& part : file.Item("meshes", node["mesh"].AsIndex())["primitives"].Items())
                        tryRead([&] { read(node, part); });
                });
        }
    }
    return scene;
}
