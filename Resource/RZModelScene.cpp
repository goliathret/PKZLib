#include "RZModelScene.h"
#include "../BaseUtils/BUCRC.h"
#include "../Geo/MaterialInfo.h"
#include "detail/GltfSkeleton.h"
#include "detail/TriangleStrips.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>

using namespace pkzlib::gltf;
using namespace pkzlib::geometry_detail;

namespace
{
using Vector = std::array<float, 3>;
using Part = RZModelScene::Part;
using Vertex = RZModelScene::Vertex;

// The game checks neither. More bones write over its stack, and 0xAAAA fills up the indices.
constexpr size_t kMostBones = 59, kMostVertices = 43000;
constexpr uint8_t kFill = 0xAA;
constexpr size_t kVertexAlign = 32;
constexpr float kLeastMove = 1e-5f; // of a shape, in metres. Programs round, so none of them gives exact zeros

// The bits of a vertex format. After the place, the values stand in this order.
constexpr uint32_t kNormal = 0x2, kTangent = 0x4, kColor = 0x10, kPacked = 0x600, kSkin = 0x1000, kMorph = 0x4000;
constexpr uint32_t kUVs = 0x1E0;

// Words of Geo_GeomInfo, Geo_GeomLODInfo and Geo_GeomMesh
constexpr size_t kInfoSphere = 0, kInfoLods = 5, kInfoMeshes = 13, kInfoPalettes = 14;
constexpr size_t kMeshWords = 12;
constexpr uint32_t kNoShapes = UINT32_MAX;

uint32_t UVCount(uint32_t format) { return (format & kUVs) >> 5; }
uint32_t Stride(uint32_t format)
{
    return 12 + (format & kNormal ? 4 : 0) + (format & kTangent ? 4 : 0) + (format & kColor ? 4 : 0) +
           UVCount(format) * 4 + (format & kSkin ? 8 : 0);
}

const CMChunk& Child(const CMChunk& chunk, uint32_t id, const char* what)
{
    const CMChunk* child = chunk.FindChild(id);
    if (!child || chunk.isLittleEndian)
        throw std::runtime_error(std::string("this is no model of Edge of Time for the Xbox 360, it lacks ") + what);
    return *child;
}
CMChunk& Child(CMChunk& chunk, uint32_t id, const char* what)
{
    return const_cast<CMChunk&>(Child(std::as_const(chunk), id, what));
}
uint32_t Word(const CMChunk& chunk, size_t index)
{
    size_t at = index * 4;
    return chunk.Read<uint32_t>(at);
}
void SetWord(CMChunk& chunk, size_t index, uint32_t value)
{
    for (size_t i = 0; i < 4; ++i)
        chunk.data.at(index * 4 + i) = uint8_t(value >> (24 - 8 * i));
}
uint32_t Bits(float value)
{
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    return bits;
}
float Number(uint32_t bits)
{
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
uint32_t Get16(const uint8_t* data) { return uint32_t(data[0]) << 8 | data[1]; }
uint32_t Get32(const uint8_t* data) { return Get16(data) << 16 | Get16(data + 2); }

// A part of -1 to 1 in some bits.
uint32_t PackPart(float value, uint32_t bits)
{
    const float scale = float((1u << (bits - 1)) - 1);
    return uint32_t(std::lround(std::clamp(value, -1.f, 1.f) * scale)) & ((1u << bits) - 1);
}
float UnpackPart(uint32_t value, uint32_t bits)
{
    const float scale = float((1u << (bits - 1)) - 1);
    return std::max(float(int32_t(value << (32 - bits)) >> (32 - bits)) / scale, -1.f);
}

Vector Subtract(const Vector& a, const Vector& b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
Vector AddScaled(const Vector& a, const Vector& b, float scale)
{
    return {a[0] + b[0] * scale, a[1] + b[1] * scale, a[2] + b[2] * scale};
}
float Dot(const Vector& a, const Vector& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
Vector Cross(const Vector& a, const Vector& b)
{
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
// The other one when this one has no direction.
Vector Unit(const Vector& a, const Vector& other = {})
{
    const float length = float(std::sqrt(double(a[0]) * a[0] + double(a[1]) * a[1] + double(a[2]) * a[2]));
    return length > 1e-18f && std::isfinite(length) ? Vector{a[0] / length, a[1] / length, a[2] / length} : other;
}
// Any direction across this one, which has the length 1.
Vector Across(const Vector& a)
{
    return Unit(Cross(a, std::abs(a[0]) < .7f ? Vector{1, 0, 0} : Vector{0, 1, 0}), {1, 0, 0});
}

// ---- The mesh of the game ----

struct Mesh
{
    std::vector<uint32_t> words; // as in Geo_GeomMesh, without the palette
    std::vector<uint32_t> palette;

    uint32_t Material() const { return words[0]; }
    uint32_t VertexOffset() const { return words[1]; }
    uint32_t Format() const { return words[3]; }
    uint32_t Vertices() const { return words[4]; }
    uint32_t FirstIndex() const { return words[5]; }
    uint32_t Indices() const { return words[6]; }
    uint32_t ShapeOffset() const { return words[8]; } // of its table in Geo_Morph, or kNoShapes
};

std::vector<Mesh> ReadMeshes(const CMChunk& lod)
{
    std::vector<Mesh> meshes;
    for (const CMChunk* chunk : lod.FindChildren(Geo_GeomMesh))
    {
        Mesh mesh;
        for (size_t i = 0; i < kMeshWords; ++i)
            mesh.words.push_back(Word(*chunk, i));
        for (size_t i = 0; i < mesh.words[7]; ++i)
            mesh.palette.push_back(Word(*chunk, kMeshWords + i));
        const uint32_t format = mesh.Format();
        if (chunk->version != 8 || (format & kPacked) != kPacked || UVCount(format) > RZModelScene::kMostUVs ||
            (format & ~(kNormal | kTangent | kColor | kPacked | kSkin | kMorph | kUVs | 1)) ||
            mesh.words[2] != Stride(format) || mesh.palette.empty())
            throw std::runtime_error("a mesh has the format " + Hex(format) + ", which is not supported");
        meshes.push_back(std::move(mesh));
    }
    if (meshes.empty())
        throw std::runtime_error("the model has no mesh");
    return meshes;
}

const CMChunk& OnlyLod(const CMChunk& geometry)
{
    if (geometry.FindChildren(Geo_GeomLOD).size() != 1 ||
        Word(Child(geometry, Geo_GeomInfo, "its size"), kInfoLods) != 1)
        throw std::runtime_error("models with more than one level of detail are not supported");
    return Child(geometry, Geo_GeomLOD, "its meshes");
}

Vertex ReadVertex(const uint8_t* data, const Mesh& mesh)
{
    const uint32_t format = mesh.Format();
    Vertex vertex;
    const auto next = [&]
    {
        data += 4;
        return Get32(data - 4);
    };
    for (float& value : vertex.position)
        value = Number(next());
    if (format & kNormal)
    {
        const uint32_t word = next();
        vertex.normal = {UnpackPart(word, 11), UnpackPart(word >> 11, 11), UnpackPart(word >> 22, 10)};
    }
    if (format & kTangent)
    {
        const uint32_t word = next();
        vertex.tangent = {UnpackPart(word, 10), UnpackPart(word >> 10, 10), UnpackPart(word >> 20, 10),
                          word >> 31 ? -1.f : 1.f};
    }
    if (format & kColor)
    {
        const uint32_t word = next();
        for (size_t i = 0; i < 4; ++i)
            vertex.color[i] = float(word >> (i < 3 ? 16 - 8 * i : 24) & 0xFF) / 255;
    }
    for (size_t i = 0; i < UVCount(format); ++i)
    {
        const uint32_t word = next();
        vertex.uvs[i] = {float(int16_t(word >> 16)) / 1024, float(int16_t(word)) / 1024};
    }
    if (!(format & kSkin))
    {
        vertex.bones[0] = uint16_t(mesh.palette[0]);
        vertex.weights[0] = 1;
        return vertex;
    }
    // The shader reads the last byte first, so the heaviest is at the end.
    for (size_t i = 0; i < 4; ++i)
    {
        const uint8_t weight = data[7 - i], bone = data[3 - i];
        if (!weight)
            continue;
        if (bone >= mesh.palette.size())
            throw std::runtime_error("a vertex has a wrong bone");
        vertex.weights[i] = float(weight) / 255;
        vertex.bones[i] = uint16_t(mesh.palette[bone]);
    }
    return vertex;
}

std::vector<uint32_t> ReadStrips(const CMChunk& list, const Mesh& mesh)
{
    if ((uint64_t(mesh.FirstIndex()) + mesh.Indices()) * 2 > list.data.size())
        throw std::runtime_error("the triangles of a mesh are cut off");
    std::vector<uint32_t> triangles;
    size_t place = 0; // in the strip
    uint32_t before = 0, last = 0;
    for (size_t i = 0; i < mesh.Indices(); ++i)
    {
        const uint32_t index = Get16(&list.data[(mesh.FirstIndex() + i) * 2]);
        if (index == kRestart)
        {
            place = 0;
            continue;
        }
        if (index >= mesh.Vertices())
            throw std::runtime_error("a triangle needs a vertex that its mesh does not have");
        if (++place >= 3 && before != last && last != index && before != index)
        {
            const bool isTurned = place % 2 != 0;
            triangles.insert(triangles.end(), {isTurned ? last : before, isTurned ? before : last, index});
        }
        before = last;
        last = index;
    }
    return triangles;
}

// How far the vertices of a mesh move in each shape. The mesh has a table with the offset of each shape, or kNoShapes
// where it does not move. A shape has runs of vertices: the first one, their count and the moves. 0xFFFFFFFF ends it.
void ReadShapes(const CMChunk& morph, size_t shapes, const Mesh& mesh, Part& part)
{
    for (Vertex& vertex : part.vertices)
        vertex.moves.resize(shapes);
    for (size_t shape = 0; shape < shapes; ++shape)
    {
        const uint32_t offset = Word(morph, mesh.ShapeOffset() / 4 + shape);
        if (offset == kNoShapes)
            continue;
        size_t at = offset / 4;
        for (uint32_t first = Word(morph, at++); first != UINT32_MAX; first = Word(morph, at++))
        {
            const uint32_t count = Word(morph, at++);
            if (uint64_t(first) + count > part.vertices.size())
                throw std::runtime_error("a shape moves a vertex that its mesh does not have");
            for (uint32_t i = first; i < first + count; ++i, at += 3)
                part.vertices[i].moves[shape] = {Number(Word(morph, at)), Number(Word(morph, at + 1)),
                                                 Number(Word(morph, at + 2))};
        }
    }
}

// ---- Packing ----

// A vertex as the game has it, but with the numbers of the skeleton.
struct PackedVertex
{
    std::vector<uint32_t> words; // all but bones and weights
    std::array<uint16_t, 4> bones{};
    std::array<uint8_t, 4> weights{}; // the largest first, sum 255
    std::vector<Vector> moves;

    bool operator<(const PackedVertex& other) const
    {
        return std::tie(words, bones, weights, moves) < std::tie(other.words, other.bones, other.weights, other.moves);
    }
};

// Rounds so that the sum stays 255.
void PackWeights(const Vertex& vertex, PackedVertex& out)
{
    struct Share
    {
        uint16_t bone;
        float exact;
        int whole;
    };
    std::array<Share, 4> shares;
    float sum = 0;
    for (size_t i = 0; i < 4; ++i)
        sum += std::max(vertex.weights[i], 0.f);
    if (!(sum > 0) || !std::isfinite(sum))
        throw std::runtime_error("a vertex belongs to no bone");
    int left = 255;
    for (size_t i = 0; i < 4; ++i)
    {
        const float exact = std::max(vertex.weights[i], 0.f) * 255 / sum;
        shares[i] = {vertex.bones[i], exact, int(exact)};
        left -= shares[i].whole;
    }
    std::stable_sort(shares.begin(), shares.end(), [](const Share& a, const Share& b)
                     { return a.exact - float(a.whole) > b.exact - float(b.whole); });
    for (int i = 0; i < left; ++i)
        ++shares[size_t(i) % 4].whole;
    std::sort(shares.begin(), shares.end(),
              [](const Share& a, const Share& b) { return std::pair(-a.whole, a.bone) < std::pair(-b.whole, b.bone); });
    for (size_t i = 0; i < 4; ++i)
    {
        out.weights[i] = uint8_t(shares[i].whole);
        out.bones[i] = shares[i].whole > 0 ? shares[i].bone : uint16_t(0);
    }
}

PackedVertex Pack(const Vertex& vertex, uint32_t format, size_t shapes)
{
    PackedVertex out;
    const auto finite = [](const auto& values)
    {
        if (!std::all_of(values.begin(), values.end(), [](float value) { return std::isfinite(value); }))
            throw std::runtime_error("a vertex has a value that is no number");
    };
    finite(vertex.position);
    for (const float value : vertex.position)
        out.words.push_back(Bits(value + 0.f)); // -0 becomes 0
    if (format & kNormal)
    {
        finite(vertex.normal);
        out.words.push_back(PackPart(vertex.normal[0], 11) | PackPart(vertex.normal[1], 11) << 11 |
                            PackPart(vertex.normal[2], 10) << 22);
    }
    if (format & kTangent)
    {
        finite(vertex.tangent);
        out.words.push_back(PackPart(vertex.tangent[0], 10) | PackPart(vertex.tangent[1], 10) << 10 |
                            PackPart(vertex.tangent[2], 10) << 20 | (vertex.tangent[3] < 0 ? 3u : 1u) << 30);
    }
    if (format & kColor)
    {
        finite(vertex.color);
        uint32_t word = 0;
        for (size_t i = 0; i < 4; ++i)
            word |= uint32_t(std::lround(std::clamp(vertex.color[i], 0.f, 1.f) * 255)) << (i < 3 ? 16 - 8 * i : 24);
        out.words.push_back(word);
    }
    for (size_t i = 0; i < UVCount(format); ++i)
    {
        finite(vertex.uvs[i]);
        const auto pack = [](float value)
        { return uint32_t(uint16_t(int16_t(std::lround(std::clamp(value * 1024, -32768.f, 32767.f))))); };
        out.words.push_back(pack(vertex.uvs[i][0]) << 16 | pack(vertex.uvs[i][1]));
    }
    PackWeights(vertex, out);
    out.moves = vertex.moves;
    out.moves.resize(shapes);
    bool moves = false;
    for (Vector& move : out.moves)
    {
        finite(move);
        if (std::max({std::abs(move[0]), std::abs(move[1]), std::abs(move[2])}) < kLeastMove)
            move = {};
        moves = moves || move != Vector{};
    }
    if (!moves)
        out.moves.clear();
    return out;
}

// What the shaders of a material can do. The game does not look before it takes one that is not there.
class Shaders
{
public:
    explicit Shaders(const CMChunk& material)
    {
        const CMChunkMaterialInfo info = CMChunkMaterialInfo::Parse(Child(material, Geo_MaterialInfo, "a surface"));
        name = info.name;
        for (const CMChunkMaterialInfo::Pass& pass : info.passes)
            if (pass.variant < has.size() && pass.vertex.virtualSize)
                has[pass.variant] = true;
        if (info.passes.empty())
            has.fill(true); // it says nothing about them
    }
    const std::string& GetName() const { return name; }
    bool HasShapes() const { return has[Info::kVariantMorph] || has[Info::kVariantSkinnedMorph]; }
    size_t MostBones(bool shapes) const { return HasSeveral(shapes) ? kMostBones : 1; }
    size_t FewestBones(bool shapes) const
    {
        return HasSeveral(shapes) && !has[shapes ? Info::kVariantMorph : Info::kVariantRigid] ? 2 : 1;
    }

private:
    using Info = CMChunkMaterialInfo;
    bool HasSeveral(bool shapes) const { return has[shapes ? Info::kVariantSkinnedMorph : Info::kVariantSkinned]; }
    std::string name;
    std::array<bool, Info::kVariantCount> has{};
};

// All triangles of one material, with vertices of their own.
struct Group
{
    std::vector<PackedVertex> vertices;
    std::vector<uint32_t> triangles;

    void AddTriangle(const PackedVertex& a, const PackedVertex& b, const PackedVertex& c)
    {
        const uint32_t corners[] = {Add(a), Add(b), Add(c)};
        // Two of them can be the same after the rounding.
        if (corners[0] != corners[1] && corners[1] != corners[2] && corners[0] != corners[2])
            triangles.insert(triangles.end(), std::begin(corners), std::end(corners));
    }

private:
    uint32_t Add(const PackedVertex& vertex)
    {
        const auto [entry, isNew] = known.try_emplace(vertex, uint32_t(vertices.size()));
        if (isNew)
            vertices.push_back(vertex);
        return entry->second;
    }
    std::map<PackedVertex, uint32_t> known;
};

// Cuts a group that has too many bones or vertices for one mesh of the game.
class Splitter
{
public:
    Splitter(const Group& group, size_t mostBones)
        : vertices(group.vertices), left(group.triangles), owner(vertices.size()), mostBones(mostBones)
    {
        for (const PackedVertex& vertex : vertices)
        {
            const uint32_t last = *std::max_element(vertex.bones.begin(), vertex.bones.end());
            hasBone.resize(std::max<size_t>(hasBone.size(), last + 1u));
        }
    }

    // The triangles of the next mesh, none when all are taken.
    std::vector<uint32_t> Next()
    {
        std::vector<uint32_t> mesh;
        std::fill(hasBone.begin(), hasBone.end(), false);
        bones = count = 0;
        ++number;
        // Each round takes all triangles that need no new bone, then the one that needs the fewest. So a mesh grows
        // over parts that move together.
        size_t next = left.empty() ? kNone : 0;
        if (next != kNone && NewBones(next) > mostBones)
            throw std::runtime_error("its shaders can follow only one bone, so all corners of a triangle have to hang "
                                     "on the same one, with the full weight");
        while (next != kNone)
        {
            Take(next, mesh);
            next = kNone;
            size_t fewest = mostBones + 1, kept = 0;
            for (size_t t = 0; t < left.size(); t += 3)
            {
                if (left[t] == kTaken)
                    continue;
                const size_t more = NewBones(t);
                const bool fits = count + NewVertices(t) <= kMostVertices;
                if (fits && !more)
                {
                    Take(t, mesh);
                    continue;
                }
                std::copy_n(left.begin() + std::ptrdiff_t(t), 3, left.begin() + std::ptrdiff_t(kept));
                if (fits && more < fewest && bones + more <= mostBones)
                {
                    fewest = more;
                    next = kept;
                }
                kept += 3;
            }
            left.resize(kept);
        }
        return mesh;
    }

private:
    static constexpr uint32_t kTaken = UINT32_MAX;
    static constexpr size_t kNone = SIZE_MAX;

    void Take(size_t at, std::vector<uint32_t>& mesh)
    {
        for (size_t i = at; i < at + 3; ++i)
        {
            const uint32_t vertex = std::exchange(left[i], kTaken);
            mesh.push_back(vertex);
            count += std::exchange(owner[vertex], number) != number;
            for (size_t k = 0; k < 4 && vertices[vertex].weights[k]; ++k)
            {
                const uint16_t bone = vertices[vertex].bones[k];
                bones += !hasBone[bone];
                hasBone[bone] = true;
            }
        }
    }
    size_t NewBones(size_t at) const
    {
        std::set<uint16_t> found;
        for (size_t i = at; i < at + 3; ++i)
            for (size_t k = 0; k < 4 && vertices[left[i]].weights[k]; ++k)
                if (!hasBone[vertices[left[i]].bones[k]])
                    found.insert(vertices[left[i]].bones[k]);
        return found.size();
    }
    size_t NewVertices(size_t at) const
    {
        size_t found = 0;
        for (size_t i = at; i < at + 3; ++i)
            found += owner[left[i]] != number;
        return found;
    }

    const std::vector<PackedVertex>& vertices;
    std::vector<uint32_t> left, owner; // the last mesh that has the vertex
    std::vector<bool> hasBone;
    const size_t mostBones;
    size_t bones = 0, count = 0;
    uint32_t number = 0;
};

// The buffers of the model while it grows.
struct Buffers
{
    std::vector<uint8_t> vertices, indices;
    std::vector<uint32_t> shapes; // Geo_Morph, in words

    static void Put(std::vector<uint8_t>& out, uint32_t value, int bytes)
    {
        for (int i = bytes - 1; i >= 0; --i)
            out.push_back(uint8_t(value >> (8 * i)));
    }
    void Align()
    {
        vertices.resize((vertices.size() + kVertexAlign - 1) / kVertexAlign * kVertexAlign, kFill);
        indices.resize((indices.size() + 3) / 4 * 4, kFill);
    }

    // Returns the offset of the table.
    uint32_t AddShapes(const std::vector<const PackedVertex*>& order, size_t count)
    {
        const size_t table = shapes.size();
        shapes.resize(table + count, kNoShapes);
        for (size_t shape = 0; shape < count; ++shape)
        {
            size_t length = 0; // where the count of the run stands
            for (size_t v = 0; v < order.size(); ++v)
            {
                const Vector move = order[v]->moves.empty() ? Vector{} : order[v]->moves[shape];
                if (move == Vector{})
                {
                    length = 0;
                    continue;
                }
                if (shapes[table + shape] == kNoShapes)
                    shapes[table + shape] = uint32_t(shapes.size() * 4);
                if (!length)
                {
                    shapes.push_back(uint32_t(v));
                    length = shapes.size();
                    shapes.push_back(0);
                }
                ++shapes[length];
                for (const float value : move)
                    shapes.push_back(Bits(value));
            }
            if (shapes[table + shape] != kNoShapes)
                shapes.push_back(UINT32_MAX);
        }
        return uint32_t(table * 4);
    }
};

// Writes one mesh, like the one of the game that has the same material.
Mesh WriteMesh(const Group& group, const std::vector<uint32_t>& corners, const Mesh& original, size_t shapes,
               size_t fewestBones, Buffers& out)
{
    out.Align();
    // Small numbers for the strips, then again in the order in which the strips need the vertices.
    std::unordered_map<uint32_t, uint32_t> numbers;
    std::vector<uint32_t> used, triangles;
    for (const uint32_t vertex : corners)
    {
        const auto [number, isNew] = numbers.try_emplace(vertex, uint32_t(used.size()));
        if (isNew)
            used.push_back(vertex);
        triangles.push_back(number->second);
    }
    Mesh mesh = original;
    mesh.words[1] = uint32_t(out.vertices.size());
    mesh.words[5] = uint32_t(out.indices.size() / 2);
    const std::vector<uint16_t> strips = MakeStrips(triangles);
    mesh.words[6] = uint32_t(strips.size());
    std::vector<const PackedVertex*> order;
    std::vector<uint16_t> places(used.size(), kRestart);
    for (const uint16_t index : strips)
    {
        if (index != kRestart && places[index] == kRestart)
        {
            places[index] = uint16_t(order.size());
            order.push_back(&group.vertices[used[index]]);
        }
        Buffers::Put(out.indices, index == kRestart ? kRestart : places[index], 2);
    }
    mesh.words[4] = uint32_t(order.size());

    std::set<uint32_t> bones;
    uint32_t influences = 1;
    bool hasShapes = false;
    for (const PackedVertex* vertex : order)
    {
        hasShapes = hasShapes || !vertex->moves.empty();
        for (uint32_t i = 0; i < 4 && vertex->weights[i]; ++i)
        {
            bones.insert(vertex->bones[i]);
            influences = std::max(influences, i + 1);
        }
    }
    for (uint32_t bone = 0; bones.size() < fewestBones; ++bone)
        bones.insert(bone); // nothing hangs on it
    mesh.palette.assign(bones.begin(), bones.end());
    if (mesh.palette.size() > 1)
        mesh.words[3] |= kSkin;
    mesh.words[2] = Stride(mesh.Format());
    mesh.words[7] = uint32_t(mesh.palette.size());
    mesh.words[8] = hasShapes ? out.AddShapes(order, shapes) : kNoShapes;
    mesh.words[9] = influences;
    for (const PackedVertex* vertex : order)
    {
        for (const uint32_t word : vertex->words)
            Buffers::Put(out.vertices, word, 4);
        if (!(mesh.Format() & kSkin))
            continue;
        for (size_t i = 4; i-- > 0;)
        {
            const auto bone = std::lower_bound(mesh.palette.begin(), mesh.palette.end(), vertex->bones[i]);
            out.vertices.push_back(vertex->weights[i] ? uint8_t(bone - mesh.palette.begin()) : uint8_t(0));
        }
        out.vertices.insert(out.vertices.end(), vertex->weights.rbegin(), vertex->weights.rend());
    }
    return mesh;
}

// ---- Tangents ----

// The angles of a triangle at its corners. Weighted by them, a face counts the same however it is cut.
std::array<float, 3> Angles(const std::array<Vector, 3>& corners)
{
    std::array<float, 3> angles;
    for (size_t i = 0; i < 3; ++i)
    {
        const Vector left = Unit(Subtract(corners[(i + 1) % 3], corners[i]));
        const Vector right = Unit(Subtract(corners[(i + 2) % 3], corners[i]));
        angles[i] = std::acos(std::clamp(Dot(left, right), -1.f, 1.f));
    }
    return angles;
}

// How one map of UVs lies on a triangle.
struct Slope
{
    enum Side : uint8_t
    {
        kMirrored,
        kStraight,
        kFlat // the triangle has no place in the picture
    };
    Side side = kFlat;
    std::array<Vector, 3> along{}; // the way of u, across the normal of each corner

    Slope(const Part& part, size_t triangle, size_t map)
    {
        std::array<const Vertex*, 3> v;
        for (size_t i = 0; i < 3; ++i)
            v[i] = &part.vertices[part.triangles[triangle * 3 + i]];
        const auto &a = v[0]->uvs[map], &b = v[1]->uvs[map], &c = v[2]->uvs[map];
        const float u1 = b[0] - a[0], v1 = b[1] - a[1], u2 = c[0] - a[0], v2 = c[1] - a[1];
        const float area = u1 * v2 - u2 * v1;
        if (area == 0)
            return;
        side = area > 0 ? kStraight : kMirrored;
        const float turn = area > 0 ? 1.f : -1.f;
        const Vector way = AddScaled(AddScaled({}, Subtract(v[1]->position, v[0]->position), v2 * turn),
                                     Subtract(v[2]->position, v[0]->position), -v1 * turn);
        for (size_t i = 0; i < 3; ++i)
            along[i] = Unit(AddScaled(way, v[i]->normal, -Dot(way, v[i]->normal)));
    }
};

// The map of UVs that the tangents of the game follow. It is the first one for nearly all models.
size_t FindTangentMap(const RZModelScene& original, uint32_t material)
{
    std::array<float, RZModelScene::kMostUVs> scores{};
    float corners = 0;
    for (const Part& part : original.parts)
    {
        if (part.material != material || !part.hasTangents)
            continue;
        for (size_t t = 0; t < part.triangles.size() / 3; ++t)
        {
            corners += 3;
            for (size_t map = 0; map < part.uvs; ++map)
            {
                const Slope slope(part, t, map);
                for (size_t i = 0; i < 3 && slope.side != Slope::kFlat; ++i)
                {
                    const auto& tangent = part.vertices[part.triangles[t * 3 + i]].tangent;
                    scores[map] += Dot(slope.along[i], {tangent[0], tangent[1], tangent[2]}) +
                                   ((tangent[3] > 0) == (slope.side == Slope::kStraight) ? 1.f : 0.f);
                }
            }
        }
    }
    const auto best = std::max_element(scores.begin(), scores.end());
    return *best > scores[0] + corners * .02f ? size_t(best - scores.begin()) : 0;
}

// As the game has them: along u, and with the side at which v grows. Vertices between a part of the picture and a
// mirrored one are split.
void MakeTangents(Part& part, size_t map)
{
    const size_t count = part.vertices.size();
    // A program can write a vertex more than once, so those that are the same share their sums.
    std::map<std::array<float, 8>, uint32_t> known;
    std::vector<uint32_t> group;
    for (const Vertex& v : part.vertices)
        group.push_back(known.try_emplace({v.position[0], v.position[1], v.position[2], v.normal[0], v.normal[1],
                                           v.normal[2], v.uvs[map][0], v.uvs[map][1]}, uint32_t(known.size()))
                            .first->second);
    std::vector<std::array<Vector, 2>> sums(known.size());
    std::vector<std::array<bool, 2>> isUsed(count);
    std::vector<uint8_t> sides(part.triangles.size() / 3);
    for (size_t t = 0; t < sides.size(); ++t)
    {
        const Slope slope(part, t, map);
        sides[t] = slope.side;
        if (slope.side == Slope::kFlat)
            continue;
        std::array<Vector, 3> corners;
        for (size_t i = 0; i < 3; ++i)
            corners[i] = part.vertices[part.triangles[t * 3 + i]].position;
        const std::array<float, 3> angles = Angles(corners);
        for (size_t i = 0; i < 3; ++i)
        {
            const uint32_t vertex = part.triangles[t * 3 + i];
            Vector& sum = sums[group[vertex]][slope.side];
            sum = AddScaled(sum, slope.along[i], angles[i]);
            isUsed[vertex][slope.side] = true;
        }
    }
    std::vector<uint32_t> mirrored(count); // the vertex for triangles with a mirrored picture
    for (uint32_t v = 0; v < count; ++v)
    {
        const auto set = [&](Vertex& vertex, Slope::Side side)
        {
            const Vector tangent = Unit(sums[group[v]][side], Across(vertex.normal));
            vertex.tangent = {tangent[0], tangent[1], tangent[2], side == Slope::kStraight ? 1.f : -1.f};
        };
        mirrored[v] = v;
        const auto [isMirrored, isStraight] = isUsed[v];
        if (isMirrored && isStraight)
        {
            Vertex copy = part.vertices[v];
            set(copy, Slope::kMirrored);
            mirrored[v] = uint32_t(part.vertices.size());
            part.vertices.push_back(std::move(copy));
        }
        set(part.vertices[v], isStraight || !isMirrored ? Slope::kStraight : Slope::kMirrored);
    }
    for (size_t i = 0; i < part.triangles.size(); ++i)
        if (sides[i / 3] == Slope::kMirrored)
            part.triangles[i] = mirrored[part.triangles[i]];
    part.hasTangents = true;
}

// ---- The file ----

// The names of the surfaces in the file. A few models have two with the same name, so the second one gets a number.
std::vector<std::string> UniqueNames(const std::vector<std::string>& materials)
{
    std::set<uint32_t> taken;
    std::vector<std::string> names;
    for (const std::string& material : materials)
    {
        std::string name = material;
        for (int number = 2; !taken.insert(BUCRC().Generate(name)).second; ++number)
            name = material + "_" + std::to_string(number);
        names.push_back(name);
    }
    return names;
}

BUJson WritePart(Writer& out, const Part& part, size_t shapes, bool hasShapes)
{
    std::vector<float> positions, normals, tangents, colors, weights;
    std::vector<std::vector<float>> uvs(part.uvs), moves(hasShapes ? shapes : 0);
    std::vector<uint16_t> joints;
    for (const Vertex& vertex : part.vertices)
    {
        const Vector normal = Unit(vertex.normal, {0, 1, 0});
        const Vector tangent = Unit({vertex.tangent[0], vertex.tangent[1], vertex.tangent[2]}, Across(normal));
        positions.insert(positions.end(), {-vertex.position[0], vertex.position[1], vertex.position[2]});
        normals.insert(normals.end(), {-normal[0], normal[1], normal[2]});
        // The side stays: the mirror changes it, and glTF counts it upwards in the picture where the game counts
        // downwards.
        tangents.insert(tangents.end(), {-tangent[0], tangent[1], tangent[2], vertex.tangent[3]});
        colors.insert(colors.end(), vertex.color.begin(), vertex.color.end());
        for (size_t i = 0; i < uvs.size(); ++i)
            uvs[i].insert(uvs[i].end(), vertex.uvs[i].begin(), vertex.uvs[i].end());
        for (size_t i = 0; i < 4; ++i)
            joints.push_back(vertex.weights[i] > 0 ? vertex.bones[i] : uint16_t(0));
        weights.insert(weights.end(), vertex.weights.begin(), vertex.weights.end());
        for (size_t i = 0; i < moves.size(); ++i)
        {
            const Vector move = vertex.moves.empty() ? Vector{} : vertex.moves[i];
            moves[i].insert(moves[i].end(), {move[0] == 0 ? 0 : -move[0], move[1], move[2]});
        }
    }
    std::vector<uint32_t> indices = part.triangles;
    for (size_t i = 0; i + 2 < indices.size(); i += 3)
        std::swap(indices[i + 1], indices[i + 2]);

    BUJson attributes = BUJson::Object();
    attributes.Set("POSITION", out.Accessor(positions, "VEC3", 3, kFloat, Writer::kVertices, true));
    if (part.hasNormals)
        attributes.Set("NORMAL", out.Accessor(normals, "VEC3", 3, kFloat, Writer::kVertices));
    if (part.hasTangents)
        attributes.Set("TANGENT", out.Accessor(tangents, "VEC4", 4, kFloat, Writer::kVertices));
    for (size_t i = 0; i < uvs.size(); ++i)
        attributes.Set("TEXCOORD_" + std::to_string(i), out.Accessor(uvs[i], "VEC2", 2, kFloat, Writer::kVertices));
    if (part.hasColors)
        attributes.Set("COLOR_0", out.Accessor(colors, "VEC4", 4, kFloat, Writer::kVertices));
    attributes.Set("JOINTS_0", out.Accessor(joints, "VEC4", 4, kUint16, Writer::kVertices));
    attributes.Set("WEIGHTS_0", out.Accessor(weights, "VEC4", 4, kFloat, Writer::kVertices));
    const uint32_t triangles = out.Accessor(indices, "SCALAR", 1, kUint32, Writer::kTriangles);
    BUJson json = BUJson::Object(
        {{"attributes", std::move(attributes)}, {"indices", triangles}, {"material", part.material}});
    if (!moves.empty())
    {
        BUJson targets = BUJson::Array();
        for (const std::vector<float>& shape : moves)
            targets.Add(BUJson::Object({{"POSITION", out.Accessor(shape, "VEC3", 3, kFloat, Writer::kVertices, true)}}));
        json.Set("targets", std::move(targets));
    }
    return json;
}

// Programs add a number when a name was there already: Hips.001
std::string WithoutNumber(const std::string& name)
{
    const size_t dot = name.rfind('.');
    return dot != std::string::npos && dot + 1 < name.size() &&
                   name.find_first_not_of("0123456789", dot + 1) == std::string::npos
               ? name.substr(0, dot) : name;
}

class SceneReader : GltfFile
{
public:
    SceneReader(const std::vector<uint8_t>& file, const std::string& path, const RZHierarchy& skeleton,
                const RZModelScene& original)
        : GltfFile(file, path), skeleton(skeleton), original(original), names(UniqueNames(original.materials))
    {
        for (size_t i = 0; i < skeleton.bones.size(); ++i)
            bones.emplace(skeleton.bones[i].crc, uint16_t(i));
    }

    RZModelScene Read()
    {
        scene.materials = original.materials;
        scene.shapes = original.shapes;
        ReadNodes();
        const std::vector<BUJson>& nodes = List("nodes");
        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            const BUJson* mesh = nodes[i].Find("mesh");
            if (!mesh)
                continue;
            const std::string name = Name(nodes[i], "an object");
            if (!IsInScene(i))
            {
                Note(name + " is left out, as it is not in the scene that the file shows.");
                continue;
            }
            const BUJson* skin = nodes[i].Find("skin");
            if (!skin)
                throw std::runtime_error(path + ": " + name + " does not belong to the skeleton. Give it an armature.");
            ReadMesh(Item("meshes", mesh->AsIndex()), name, ReadSkin(skin->AsIndex()));
        }
        if (scene.parts.empty())
            throw std::runtime_error(path + " has no mesh.");
        CompareBones();
        CompareParts();
        return std::move(scene);
    }

private:
    struct Joint
    {
        std::string name;
        uint32_t node = 0;
        std::optional<uint16_t> bone; // the one of the game, or the next one above
        bool isExact = false, isUsed = false;
        BUMatrix place; // from the mesh to the scene, while nothing moves
    };

    static std::string Name(const BUJson& json, const char* other)
    {
        const BUJson* name = json.Find("name");
        return name && !name->AsString().empty() ? name->AsString() : other;
    }
    void Note(const std::string& text)
    {
        if (std::find(scene.notes.begin(), scene.notes.end(), text) == scene.notes.end())
            scene.notes.push_back(text);
    }

    void ReadNodes()
    {
        const std::vector<BUJson>& nodes = List("nodes");
        std::vector<BUMatrix> local(nodes.size());
        parents.assign(nodes.size(), UINT32_MAX);
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            const auto numbers = [&](const char* name, size_t count, auto&& set)
            {
                const BUJson* list = nodes[i].Find(name);
                if (!list)
                    return false;
                if (list->Items().size() != count)
                    throw std::runtime_error(path + " has a wrong " + name + ".");
                for (size_t k = 0; k < count; ++k)
                    set(k, list->Items()[k].AsFloat());
                return true;
            };
            if (!numbers("matrix", 16, [&](size_t k, float value) { local[i].m[k / 4][k % 4] = value; }))
            {
                CMTransforms t;
                numbers("translation", 3, [&](size_t k, float value) { t.translation[k] = value; });
                numbers("rotation", 4, [&](size_t k, float value) { t.rotation[k] = value; });
                numbers("scale", 3, [&](size_t k, float value) { t.scale[k] = value; });
                local[i] = t.Matrix();
            }
            if (const BUJson* children = nodes[i].Find("children"))
            {
                for (const BUJson& child : children->Items())
                {
                    const uint32_t index = child.AsIndex();
                    if (index >= nodes.size() || parents[index] != UINT32_MAX)
                        throw std::runtime_error(path + " has nodes that are no tree.");
                    parents[index] = uint32_t(i);
                }
            }
        }
        for (size_t i = 0; i < nodes.size(); ++i)
        {
            BUMatrix place = local[i];
            size_t steps = 0;
            for (uint32_t at = parents[i]; at != UINT32_MAX; at = parents[at])
            {
                if (++steps > nodes.size())
                    throw std::runtime_error(path + " has nodes that are no tree.");
                place = local[at] * place;
            }
            world.push_back(place);
        }
    }

    // Blender writes all scenes of a file, also those that only keep copies.
    bool IsInScene(uint32_t node) const
    {
        const std::vector<BUJson>& scenes = List("scenes");
        if (scenes.empty())
            return true;
        const BUJson* shown = Find("scene");
        const BUJson* roots = Item("scenes", shown ? shown->AsIndex() : 0).Find("nodes");
        for (; roots && node != UINT32_MAX; node = parents[node])
            for (const BUJson& root : roots->Items())
                if (root.AsIndex() == node)
                    return true;
        return false;
    }

    const uint16_t* FindBone(const std::string& name) const
    {
        for (const std::string& text : {name, WithoutNumber(name)})
        {
            try
            {
                const auto bone = bones.find(ReadCRC(text));
                if (bone != bones.end())
                    return &bone->second;
            }
            catch (const std::exception&)
            {
                // It begins like a number, but is none.
            }
        }
        return nullptr;
    }

    std::vector<Joint>& ReadSkin(uint32_t index)
    {
        const auto [entry, isNew] = skins.try_emplace(index);
        if (!isNew)
            return entry->second;
        const BUJson& skin = Item("skins", index);
        const std::vector<BUJson>& list = skin["joints"].Items();
        std::vector<float> inverse;
        if (const BUJson* matrices = skin.Find("inverseBindMatrices"))
            inverse = Floats(matrices->AsIndex(), 16);
        if (!inverse.empty() && inverse.size() < list.size() * 16)
            throw std::runtime_error(path + " has a skin that is cut off.");
        for (size_t i = 0; i < list.size(); ++i)
        {
            const uint32_t node = list[i].AsIndex();
            Joint joint;
            joint.name = Name(Item("nodes", node), "without a name");
            joint.node = node;
            joint.place = world[node];
            if (!inverse.empty())
            {
                BUMatrix toBone;
                for (size_t k = 0; k < 16; ++k)
                    toBone.m[k / 4][k % 4] = inverse[i * 16 + k];
                joint.place = joint.place * toBone;
            }
            for (uint32_t at = node; at != UINT32_MAX && !joint.bone; at = parents[at])
                if (const uint16_t* bone = FindBone(Name(Item("nodes", at), "")))
                {
                    joint.bone = *bone;
                    joint.isExact = at == node;
                }
            entry->second.push_back(std::move(joint));
        }
        return entry->second;
    }

    // Only bones that move something have to be bones of the game.
    uint16_t UseBone(Joint& joint, const std::string& object)
    {
        // Where Blender puts all vertices that have no bone.
        if (!joint.isExact && WithoutNumber(joint.name) == "neutral_bone")
            throw WithoutBone(object);
        if (!joint.bone)
            throw std::runtime_error(path + ": " + object + " hangs on " + joint.name +
                                     ". The game has no such bone, and none above it.");
        if (!joint.isExact && !joint.isUsed)
            Note("The game has no bone " + joint.name + ". What it moves goes with the next one above.");
        joint.isUsed = true;
        return *joint.bone;
    }
    std::runtime_error WithoutBone(const std::string& object) const
    {
        return std::runtime_error(path + ": some vertices of " + object +
                                  " belong to no bone. In Blender, Select > All by Trait > Ungrouped Vertices finds "
                                  "them.");
    }

    // The mesh turns around the bones of the game, wherever they are in the file.
    void CompareBones()
    {
        const std::vector<BUMatrix> game = skeleton.WorldPose(BindPose(skeleton));
        std::set<uint16_t> away;
        float most = .01f; // in metres
        std::string worst;
        for (const auto& [index, joints] : skins)
        {
            for (const Joint& joint : joints)
            {
                if (!joint.isUsed || !joint.isExact)
                    continue;
                const auto &here = world[joint.node].m[3], &there = game[*joint.bone].m[3];
                const Vector between = {-here[0] - there[0], here[1] - there[1], here[2] - there[2]};
                const float distance = std::sqrt(Dot(between, between));
                if (distance > .01f)
                    away.insert(*joint.bone);
                if (distance > most)
                {
                    most = distance;
                    worst = joint.name;
                }
            }
        }
        if (!away.empty())
            Note("Bones that are not where the game has them: " + std::to_string(away.size()) + ", most of all " + worst +
                 ", by " + std::to_string(std::lround(most * 100)) +
                 " cm. Export with +Y Up and the armature in its rest position, and do not move or scale the bones.");
    }

    // What an export can lose without a word.
    void CompareParts()
    {
        size_t lost = 0, some = 0;
        for (size_t i = 0; i < scene.shapes.size(); ++i)
        {
            const auto moves = [&](const Part& part, const Vertex& vertex)
            {
                return part.HasShapes() && !vertex.moves.empty() &&
                       Dot(vertex.moves[i], vertex.moves[i]) > kLeastMove * kLeastMove;
            };
            if (HasVertex(original, moves) && !HasVertex(scene, moves))
                some = lost++ ? some : i;
        }
        if (lost)
            Note("Shapes that move nothing any more: " + std::to_string(lost) + ", such as " + Hex(scene.shapes[some]) +
                 ". Export with shape keys, and without applying the modifiers.");
        for (uint32_t i = 0; i < scene.materials.size(); ++i)
        {
            const auto has = [&](const RZModelScene& in, auto&& test)
            {
                return HasVertex(in, [&](const Part& part, const Vertex& vertex)
                                 { return part.material == i && test(part, vertex); });
            };
            const auto isThere = [](const Part&, const Vertex&) { return true; };
            const auto isColored = [](const Part& part, const Vertex& v)
            { return part.hasColors && std::min({v.color[0], v.color[1], v.color[2]}) < .999f; };
            const auto isClear = [](const Part& part, const Vertex& v) { return part.hasColors && v.color[3] < .999f; };
            const std::string& name = names[i];
            if (!has(original, isThere))
                continue;
            if (!has(scene, isThere))
            {
                Note("Nothing has the material " + name + " any more, so the game does not draw it.");
                continue;
            }
            if (has(original, isColored) && !has(scene, isColored))
                Note("The colors at the vertices of " + name + " are all white now. The game has others there.");
            if (has(original, isClear) && !has(scene, isClear))
                Note("The colors at the vertices of " + name + " have lost their alpha, with which the game fades it.");
        }
    }
    template <class Test>
    static bool HasVertex(const RZModelScene& in, Test&& test)
    {
        for (const Part& part : in.parts)
            for (const Vertex& vertex : part.vertices)
                if (test(part, vertex))
                    return true;
        return false;
    }

    // Which shape of the game each target of a mesh is.
    std::vector<size_t> ReadShapeNames(const BUJson& mesh, const std::string& object, size_t count)
    {
        std::vector<size_t> shapes(count, SIZE_MAX);
        const BUJson* extras = mesh.Find("extras");
        const BUJson* names = extras ? extras->Find("targetNames") : nullptr;
        for (size_t i = 0; i < count; ++i)
        {
            const std::string name = names && i < names->Items().size() ? names->Items()[i].AsString()
                                     : i < scene.shapes.size()          ? Hex(scene.shapes[i])
                                                                        : std::to_string(i);
            for (size_t k = 0; k < scene.shapes.size(); ++k)
                if (name == Hex(scene.shapes[k]))
                    shapes[i] = k;
            if (shapes[i] == SIZE_MAX)
                Note("The shape " + name + " of " + object + " is left out, the game does not know it.");
        }
        return shapes;
    }

    uint32_t FindMaterial(const BUJson& primitive, const std::string& object) const
    {
        const BUJson* index = primitive.Find("material");
        const std::string name = index ? Name(Item("materials", index->AsIndex()), "without a name") : "none";
        for (const std::string& text : {name, WithoutNumber(name)})
            for (size_t i = 0; i < names.size(); ++i)
                if (BUCRC().Generate(text) == BUCRC().Generate(names[i]) && OriginalPart(uint32_t(i)))
                    return uint32_t(i);
        std::string known;
        for (size_t i = 0; i < names.size(); ++i)
            if (OriginalPart(uint32_t(i)))
                known += (known.empty() ? "" : ", ") + names[i];
        throw std::runtime_error(path + ": " + object + " has the material " + name + ". The model has " + known + ".");
    }
    const Part* OriginalPart(uint32_t material) const
    {
        for (const Part& part : original.parts)
            if (part.material == material)
                return &part;
        return nullptr;
    }

    void ReadMesh(const BUJson& mesh, const std::string& object, std::vector<Joint>& joints)
    {
        for (const BUJson& primitive : mesh["primitives"].Items())
        {
            const BUJson* mode = primitive.Find("mode");
            if (mode && mode->AsIndex() != 4)
                throw std::runtime_error(path + ": " + object + " has something else than triangles.");
            ReadPart(mesh, primitive, object, joints);
        }
    }

    void ReadPart(const BUJson& mesh, const BUJson& primitive, const std::string& object, std::vector<Joint>& joints)
    {
        const BUJson& attributes = primitive["attributes"];
        Part part;
        part.material = FindMaterial(primitive, object);
        const Part& like = *OriginalPart(part.material);
        const std::vector<float> positions = Floats(attributes["POSITION"].AsIndex(), 3);
        const size_t count = positions.size() / 3;
        const auto read = [&](const std::string& name, uint32_t parts)
        {
            const BUJson* index = attributes.Find(name.c_str());
            std::vector<float> values = index ? Floats(index->AsIndex(), parts) : std::vector<float>();
            if (index && values.size() != count * parts)
                throw std::runtime_error(path + ": " + object + " has a wrong count of " + name + ".");
            return values;
        };
        const std::vector<float> normals = read("NORMAL", 3), tangents = read("TANGENT", 4);
        if (normals.empty() && like.hasNormals)
            throw std::runtime_error(path + ": " + object + " has no normals. Export it with them.");
        // Blender can write a set that is all white before the one of the mesh.
        std::vector<float> colors;
        uint32_t colorParts = 4;
        for (const char* name : {"COLOR_0", "COLOR_1"})
        {
            const BUJson* index = attributes.Find(name);
            if (!index || std::any_of(colors.begin(), colors.end(), [](float value) { return value < 1; }))
                continue;
            colorParts = Item("accessors", index->AsIndex())["type"].AsString() == "VEC3" ? 3 : 4;
            colors = read(name, colorParts);
        }
        std::vector<std::vector<float>> uvs;
        size_t maps = 0;
        for (size_t i = 0; i < like.uvs; ++i)
        {
            uvs.push_back(read("TEXCOORD_" + std::to_string(i), 2));
            maps += !uvs.back().empty();
            if (uvs.front().empty())
                throw std::runtime_error(path + ": " + object + " has no UV map.");
            if (uvs.back().empty())
                uvs.back() = uvs.front();
        }
        if (maps < like.uvs)
            Note(object + " has " + std::to_string(maps) + " of " + std::to_string(like.uvs) +
                 " UV maps. The others are like the first one.");
        std::vector<std::vector<float>> bonesOf, weightsOf;
        for (int set = 0; attributes.Find(("JOINTS_" + std::to_string(set)).c_str()); ++set)
        {
            bonesOf.push_back(read("JOINTS_" + std::to_string(set), 4));
            weightsOf.push_back(read("WEIGHTS_" + std::to_string(set), 4));
            if (weightsOf.back().empty())
                throw std::runtime_error(path + ": " + object + " has bones without weights.");
        }
        std::vector<std::vector<float>> targets;
        std::vector<size_t> shapes;
        if (const BUJson* list = primitive.Find("targets"))
        {
            for (const BUJson& target : list->Items())
            {
                const BUJson* index = target.Find("POSITION");
                targets.push_back(index ? Floats(index->AsIndex(), 3) : std::vector<float>());
                if (index && targets.back().size() != count * 3)
                    throw std::runtime_error(path + ": " + object + " has a wrong shape.");
            }
            shapes = ReadShapeNames(mesh, object, targets.size());
        }

        bool isTurnedOver = false;
        for (size_t v = 0; v < count; ++v)
        {
            Vertex vertex;
            const BUMatrix place = ReadBones(vertex, v, bonesOf, weightsOf, joints, object);
            const Vector right = {place.m[0][0], place.m[0][1], place.m[0][2]};
            const Vector up = {place.m[1][0], place.m[1][1], place.m[1][2]};
            const Vector front = {place.m[2][0], place.m[2][1], place.m[2][2]};
            const auto turn = [&](const float* value)
            { return AddScaled(AddScaled(AddScaled({}, right, value[0]), up, value[1]), front, value[2]); };
            const auto mirror = [](const Vector& value) { return Vector{-value[0], value[1], value[2]}; };
            const float side = Dot(right, Cross(up, front)) < 0 ? -1.f : 1.f;
            isTurnedOver = isTurnedOver || (!v && side < 0);
            const Vector n = normals.empty() ? Vector{0, 1, 0}
                                             : Vector{normals[v * 3], normals[v * 3 + 1], normals[v * 3 + 2]};
            const Vector move = {place.m[3][0], place.m[3][1], place.m[3][2]};
            vertex.position = mirror(AddScaled(turn(&positions[v * 3]), move, 1));
            // Across the turned axes, so that it also fits when one of them is longer.
            vertex.normal = mirror(Unit(AddScaled(AddScaled(AddScaled({}, Cross(up, front), n[0] * side),
                                                            Cross(front, right), n[1] * side),
                                                  Cross(right, up), n[2] * side), {0, 1, 0}));
            if (!tangents.empty())
            {
                const Vector tangent = mirror(Unit(turn(&tangents[v * 4]), Across(vertex.normal)));
                vertex.tangent = {tangent[0], tangent[1], tangent[2], tangents[v * 4 + 3] * side < 0 ? -1.f : 1.f};
            }
            for (size_t i = 0; i < uvs.size(); ++i)
                vertex.uvs[i] = {uvs[i][v * 2], uvs[i][v * 2 + 1]};
            for (size_t i = 0; i < colorParts && !colors.empty(); ++i)
                vertex.color[i] = colors[v * colorParts + i];
            for (size_t i = 0; i < targets.size(); ++i)
            {
                if (shapes[i] == SIZE_MAX)
                    continue;
                vertex.moves.resize(scene.shapes.size());
                if (!targets[i].empty())
                    vertex.moves[shapes[i]] = mirror(turn(&targets[i][v * 3]));
            }
            part.vertices.push_back(std::move(vertex));
        }
        ReadTriangles(primitive, part, object, isTurnedOver);
        if (part.triangles.empty())
            return;
        part.uvs = like.uvs;
        part.hasNormals = like.hasNormals;
        part.hasColors = like.hasColors;
        part.hasTangents = !tangents.empty();
        if (like.hasTangents && !part.hasTangents)
            MakeTangents(part, FindTangentMap(original, part.material));
        scene.parts.push_back(std::move(part));
    }

    // Fills in the four strongest bones. Returns where the vertex goes from the mesh.
    BUMatrix ReadBones(Vertex& vertex, size_t index, const std::vector<std::vector<float>>& bonesOf,
                       const std::vector<std::vector<float>>& weightsOf, std::vector<Joint>& joints,
                       const std::string& object)
    {
        std::vector<std::pair<float, uint16_t>> found;
        float sum = 0;
        BUMatrix place;
        for (auto& column : place.m)
            std::fill(std::begin(column), std::end(column), 0.f);
        for (size_t set = 0; set < bonesOf.size(); ++set)
        {
            for (size_t i = 0; i < 4; ++i)
            {
                const float weight = weightsOf[set][index * 4 + i];
                if (!(weight > 0))
                    continue;
                const size_t number = size_t(bonesOf[set][index * 4 + i]);
                if (number >= joints.size())
                    throw std::runtime_error(path + ": " + object + " has a wrong bone.");
                Joint& joint = joints[number];
                const uint16_t bone = UseBone(joint, object);
                sum += weight;
                for (int c = 0; c < 4; ++c)
                    for (int r = 0; r < 4; ++r)
                        place.m[c][r] += joint.place.m[c][r] * weight;
                const auto same = std::find_if(found.begin(), found.end(),
                                               [&](const auto& other) { return other.second == bone; });
                if (same == found.end())
                    found.push_back({weight, bone});
                else
                    same->first += weight;
            }
        }
        if (!(sum > 0))
            throw WithoutBone(object);
        for (auto& column : place.m)
            for (float& value : column)
                value /= sum;
        std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        if (found.size() > 4)
        {
            Note(object + " has vertices with more than four bones. The four strongest count.");
            found.resize(4);
        }
        sum = 0;
        for (const auto& [weight, bone] : found)
            sum += weight;
        for (size_t i = 0; i < found.size(); ++i)
        {
            vertex.weights[i] = found[i].first / sum;
            vertex.bones[i] = found[i].second;
        }
        return place;
    }

    void ReadTriangles(const BUJson& primitive, Part& part, const std::string& object, bool isTurnedOver) const
    {
        if (const BUJson* index = primitive.Find("indices"))
        {
            for (const float value : Floats(index->AsIndex(), 1))
                part.triangles.push_back(uint32_t(value));
        }
        else
        {
            for (size_t i = 0; i < part.vertices.size(); ++i)
                part.triangles.push_back(uint32_t(i));
        }
        part.triangles.resize(part.triangles.size() / 3 * 3);
        for (const uint32_t vertex : part.triangles)
            if (vertex >= part.vertices.size())
                throw std::runtime_error(path + ": " + object + " has a triangle with a vertex that is not there.");
        for (size_t i = 0; i < part.triangles.size() && !isTurnedOver; i += 3)
            std::swap(part.triangles[i + 1], part.triangles[i + 2]);
    }

    const RZHierarchy& skeleton;
    const RZModelScene& original;
    const std::vector<std::string> names; // of the materials
    std::unordered_map<uint32_t, uint16_t> bones; // by CRC
    std::vector<uint32_t> parents;
    std::vector<BUMatrix> world;
    std::map<uint32_t, std::vector<Joint>> skins;
    RZModelScene scene;
};
} // namespace

RZModelScene RZModelScene::FromModel(const CMChunk& geometry, const CMChunk& buffers)
{
    RZModelScene scene;
    for (const CMChunk* material : geometry.FindChildren(Geo_Material))
        scene.materials.push_back(CMChunkMaterialInfo::Parse(Child(*material, Geo_MaterialInfo, "a surface")).name);
    if (const CMChunk* names = geometry.FindChild(Geo_MorphCRC))
    {
        scene.shapes.resize(names->data.size() / 8);
        for (size_t i = 0; i < scene.shapes.size(); ++i)
            scene.shapes.at(Word(*names, i * 2 + 1)) = Word(*names, i * 2);
    }
    const std::vector<Mesh> meshes = ReadMeshes(OnlyLod(geometry));
    const CMChunk& vertices = Child(buffers, GenSub_VertexList, "its vertices");
    const CMChunk& indices = Child(buffers, GenSub_IndexList, "its triangles");
    for (const Mesh& mesh : meshes)
    {
        const uint32_t format = mesh.Format(), stride = Stride(format);
        if (mesh.Material() >= scene.materials.size() ||
            mesh.VertexOffset() + uint64_t(mesh.Vertices()) * stride > vertices.data.size())
            throw std::runtime_error("a mesh is cut off");
        Part part;
        part.material = mesh.Material();
        part.uvs = UVCount(format);
        part.hasNormals = format & kNormal;
        part.hasTangents = format & kTangent;
        part.hasColors = format & kColor;
        for (size_t i = 0; i < mesh.Vertices(); ++i)
            part.vertices.push_back(ReadVertex(&vertices.data[mesh.VertexOffset() + i * stride], mesh));
        part.triangles = ReadStrips(indices, mesh);
        scene.parts.push_back(std::move(part));
    }
    for (size_t i = 0; i < meshes.size(); ++i)
        if (meshes[i].ShapeOffset() != kNoShapes)
            ReadShapes(Child(buffers, Geo_Morph, "its shapes"), scene.shapes.size(), meshes[i], scene.parts[i]);
    return scene;
}

std::vector<std::string> RZModelScene::ToModel(CMChunk& geometry, CMChunk& buffers) const
{
    std::vector<std::string> lost;
    CMChunk& info = Child(geometry, Geo_GeomInfo, "its size");
    CMChunk& lod = const_cast<CMChunk&>(OnlyLod(geometry));
    const CMChunk& lodInfo = Child(lod, Geo_GeomLODInfo, "its meshes");
    const std::vector<Mesh> old = ReadMeshes(lod);
    const std::vector<const CMChunk*> surfaces = std::as_const(geometry).FindChildren(Geo_Material);
    Buffers out;

    // The game draws the meshes in three groups: solid ones, others, and those that one can see through.
    std::array<uint32_t, 3> counts{};
    std::vector<Mesh> meshes;
    std::set<uint32_t> done;
    size_t end = 0;
    for (size_t kind = 0, i = 0; kind < counts.size(); ++kind)
    {
        end += Word(lodInfo, kind);
        for (; i < std::min(end, old.size()); ++i)
        {
            const uint32_t material = old[i].Material();
            if (!done.insert(material).second)
                continue;
            const Shaders shaders(*surfaces.at(material));
            bool isLost = false;
            // What a shape moves is worked out for the whole mesh, so it goes into one of its own, as in the game.
            Group still, moving;
            for (const Part& part : parts)
            {
                if (part.material != material)
                    continue;
                std::vector<PackedVertex> packed;
                for (const Vertex& vertex : part.vertices)
                {
                    packed.push_back(Pack(vertex, old[i].Format(), shapes.size()));
                    if (!packed.back().moves.empty() && !shaders.HasShapes())
                    {
                        packed.back().moves.clear();
                        isLost = true;
                    }
                }
                for (size_t t = 0; t + 2 < part.triangles.size(); t += 3)
                {
                    const PackedVertex &a = packed.at(part.triangles[t]), &b = packed.at(part.triangles[t + 1]),
                                       &c = packed.at(part.triangles[t + 2]);
                    Group& group = a.moves.empty() && b.moves.empty() && c.moves.empty() ? still : moving;
                    group.AddTriangle(a, b, c);
                }
            }
            if (isLost)
                lost.push_back("The shapes do not move " + shaders.GetName() + ", as its shaders can not do that.");
            for (const Group* group : {&still, &moving})
            {
                const size_t fewest = shaders.FewestBones(group == &moving);
                Splitter splitter(*group, shaders.MostBones(group == &moving));
                try
                {
                    for (std::vector<uint32_t> corners = splitter.Next(); !corners.empty(); corners = splitter.Next())
                    {
                        meshes.push_back(WriteMesh(*group, corners, old[i], shapes.size(), fewest, out));
                        ++counts[kind];
                    }
                }
                catch (const std::exception& error)
                {
                    throw std::runtime_error(shaders.GetName() + ": " + error.what());
                }
            }
        }
    }
    for (const Part& part : parts)
        if (!done.count(part.material))
            throw std::runtime_error("the model draws nothing with one of the materials");
    if (meshes.empty())
        throw std::runtime_error("the mesh has no triangles");
    out.Align();

    Vector least = parts.front().vertices.front().position, most = least;
    for (const Part& part : parts)
        for (const Vertex& vertex : part.vertices)
            for (size_t i = 0; i < 3; ++i)
            {
                least[i] = std::min(least[i], vertex.position[i]);
                most[i] = std::max(most[i], vertex.position[i]);
            }
    const Vector center = {(least[0] + most[0]) / 2, (least[1] + most[1]) / 2, (least[2] + most[2]) / 2};
    float radius = 0;
    for (const Part& part : parts)
        for (const Vertex& vertex : part.vertices)
        {
            const Vector away = Subtract(vertex.position, center);
            radius = std::max(radius, std::sqrt(Dot(away, away)));
        }

    uint32_t palettes = 0;
    std::vector<CMChunk> children;
    size_t place = lod.children.size();
    for (CMChunk& child : lod.children)
    {
        if (child.GetMaskedID() == Geo_GeomMesh)
            place = std::min(place, children.size());
        else
            children.push_back(std::move(child));
    }
    std::vector<CMChunk> records;
    for (const Mesh& mesh : meshes)
    {
        CMChunk& chunk = records.emplace_back(CMChunk::Leaf(Geo_GeomMesh, 8, {}));
        for (const uint32_t word : mesh.words)
            chunk.Append<uint32_t>(word);
        for (const uint32_t bone : mesh.palette)
            chunk.Append<uint32_t>(bone);
        palettes += uint32_t(mesh.palette.size());
    }
    children.insert(children.begin() + std::ptrdiff_t(std::min(place, children.size())),
                    std::make_move_iterator(records.begin()), std::make_move_iterator(records.end()));
    lod.children = std::move(children);
    // The game takes the counts from the buffers, and the meshes from the record.
    for (CMChunk* chunk : {&lod, &buffers})
        for (size_t kind = 0; kind < counts.size(); ++kind)
            SetWord(Child(*chunk, Geo_GeomLODInfo, "its meshes"), kind, counts[kind]);
    for (size_t i = 0; i < 3; ++i)
        SetWord(info, kInfoSphere + i, Bits(center[i]));
    SetWord(info, kInfoSphere + 3, Bits(radius));
    SetWord(info, kInfoMeshes, uint32_t(meshes.size()));
    SetWord(info, kInfoPalettes, palettes);

    Child(buffers, GenSub_VertexList, "its vertices").data = std::move(out.vertices);
    Child(buffers, GenSub_IndexList, "its triangles").data = std::move(out.indices);
    if (CMChunk* morph = buffers.FindChild(Geo_Morph))
    {
        if (out.shapes.empty())
            out.shapes.assign(shapes.size(), kNoShapes); // so that it is never without data
        morph->data.clear();
        for (const uint32_t word : out.shapes)
            Buffers::Put(morph->data, word, 4);
    }
    else if (!out.shapes.empty())
        throw std::runtime_error("the model has no place for shapes");
    return lost;
}

std::vector<uint8_t> RZModelScene::ToGlb(const RZHierarchy& skeleton) const
{
    for (const Part& part : parts)
        for (const Vertex& vertex : part.vertices)
            for (const uint16_t bone : vertex.bones)
                if (bone >= skeleton.bones.size())
                    throw std::runtime_error("the model needs bones that the skeleton does not have");
    Writer out;
    SkeletonNodes scene = WriteSkeleton(out, skeleton);
    BUJson meshes = BUJson::Array(), looks = BUJson::Array();
    const std::vector<std::string> materialNames = UniqueNames(materials);
    for (uint32_t material = 0; material < materials.size(); ++material)
    {
        const std::string& name = materialNames[material];
        bool hasShapes = false, isClear = false;
        for (const Part& part : parts)
        {
            if (part.material != material)
                continue;
            hasShapes = hasShapes || part.HasShapes();
            for (const Vertex& vertex : part.vertices)
                isClear = isClear || (part.hasColors && vertex.color[3] < 1);
        }
        BUJson look = BUJson::Object({{"name", name},
                                      {"pbrMetallicRoughness",
                                       BUJson::Object({{"baseColorFactor", BUJson::Array({.6, .6, .6, 1})},
                                                       {"metallicFactor", 0},
                                                       {"roughnessFactor", .6}})}});
        if (isClear) // else Blender leaves the alpha of the vertices out when it writes the file again
            look.Set("alphaMode", "BLEND");
        looks.Add(std::move(look));
        BUJson list = BUJson::Array();
        for (const Part& part : parts)
            if (part.material == material && !part.triangles.empty())
                list.Add(WritePart(out, part, shapes.size(), hasShapes));
        if (list.Items().empty())
            continue;
        BUJson mesh = BUJson::Object({{"name", name}, {"primitives", std::move(list)}});
        if (hasShapes)
        {
            BUJson names = BUJson::Array(), weights = BUJson::Array();
            for (const uint32_t shape : shapes)
            {
                names.Add(Hex(shape));
                weights.Add(0);
            }
            mesh.Set("weights", std::move(weights)).Set("extras", BUJson::Object({{"targetNames", std::move(names)}}));
        }
        scene.roots.Add(uint64_t(scene.nodes.Items().size()));
        scene.nodes.Add(BUJson::Object({{"name", name}, {"mesh", uint64_t(meshes.Items().size())}, {"skin", 0}}));
        meshes.Add(std::move(mesh));
    }
    BUJson json = BUJson::Object();
    json.Set("asset", BUJson::Object({{"version", "2.0"}, {"generator", "PKZLib"}}));
    json.Set("scene", 0).Set("scenes", BUJson::Array({BUJson::Object({{"nodes", std::move(scene.roots)}})}));
    json.Set("nodes", std::move(scene.nodes)).Set("meshes", std::move(meshes));
    json.Set("skins", BUJson::Array({std::move(scene.skin)})).Set("materials", std::move(looks));
    return out.Finish(std::move(json));
}

RZModelScene RZModelScene::FromGlb(const std::vector<uint8_t>& file, const std::string& path,
                                   const RZHierarchy& skeleton, const RZModelScene& original)
{
    return SceneReader(file, path, skeleton, original).Read();
}
