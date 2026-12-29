#include "../BaseUtils/BUCRC.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/PKChunkBuilders.h"
#include "../Resource/RZModelFiles.h"
#include "../Resource/RZModelScene.h"
#include "../Resource/RZTexture.h"
#include "../Resource/detail/GltfFile.h"
#include "../Resource/detail/ResourcePackage.h"
#include "../Resource/detail/TriangleStrips.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <map>
#include <set>

namespace fs = std::filesystem;
using namespace pkzlib::package_detail;

namespace
{
constexpr uint32_t kFormat = 0x5627; // position, normal, tangent, one set of UVs, bones and shapes
constexpr uint32_t kShapes[] = {0x6F7427CD, 0xBB351812};
constexpr size_t kBones = 100;
constexpr uint32_t kNormalAndTangent = 0x6;

void Check(bool value, const std::string& message)
{
    if (!value)
        throw std::runtime_error(message);
}
std::string ErrorOf(const std::function<void()>& function)
{
    try
    {
        function();
    }
    catch (const std::exception& error)
    {
        return error.what();
    }
    return "";
}

// ---- A model like those of the game ----

RZHierarchy Skeleton()
{
    RZHierarchy skeleton;
    for (size_t i = 0; i < kBones; ++i)
    {
        RZHierarchy::Bone bone;
        bone.name = "Bone" + std::to_string(i);
        bone.crc = BUCRC().Generate(bone.name);
        bone.parent = i ? uint32_t(i - 1) : UINT32_MAX;
        bone.bind.translation[1] = i ? .01f : 0.f;
        skeleton.bones.push_back(bone);
    }
    return skeleton;
}

CMChunk Material(const std::string& name, uint32_t texture)
{
    CMChunk info = CMChunk::Leaf(Geo_MaterialInfo, CMChunkMaterialInfo::kVersionEOT, std::vector<uint8_t>(244));
    std::copy(name.begin(), name.end(), info.data.begin());
    for (const size_t count : {100, 104})
        info.data[count + 3] = 1;
    info.Append<uint32_t>(texture);
    info.Append<uint32_t>(0x01000000);
    info.Append<uint32_t>(0);
    info.AppendBytes(std::string(128, 'x').data(), 128);
    for (int i = 0; i < 4; ++i)
        info.Append(1.0f);
    info.Append(0.0f);
    info.Append<uint32_t>(0);
    info.Append<uint32_t>(0x01000000);
    info.Append<uint32_t>(0);
    CMChunk material = CMChunk::Container(Geo_Material, 1);
    material.AddChild(std::move(info));
    return material;
}

// A sheet of squares, each with its corners at bones of their own.
RZModelScene Sheet(uint32_t material, size_t squares, size_t bonesUsed, bool hasShapes)
{
    RZModelScene scene;
    RZModelScene::Part& part = scene.parts.emplace_back();
    part.material = material;
    part.uvs = 1;
    part.hasNormals = part.hasTangents = true;
    for (size_t y = 0; y <= squares; ++y)
    {
        for (size_t x = 0; x <= squares; ++x)
        {
            RZModelScene::Vertex vertex;
            vertex.position = {float(x) / 8, float(y) / 8, .25f};
            vertex.normal = {0, 0, 1};
            vertex.tangent = {1, 0, 0, 1};
            vertex.uvs[0] = {float(x) / 16, float(y) / 16};
            const size_t bone = (y * (squares + 1) + x) % bonesUsed;
            vertex.bones = {uint16_t(bone), uint16_t((bone + 1) % bonesUsed), 0, 0};
            vertex.weights = {200 / 255.f, 55 / 255.f, 0, 0};
            if (hasShapes)
                vertex.moves = {{0, x == 1 ? .125f : 0.f, 0}, {y == 2 ? .5f : 0.f, 0, 0}};
            part.vertices.push_back(vertex);
        }
    }
    for (size_t y = 0; y < squares; ++y)
    {
        for (size_t x = 0; x < squares; ++x)
        {
            const uint32_t a = uint32_t(y * (squares + 1) + x), b = a + 1, c = a + uint32_t(squares) + 1, d = c + 1;
            for (const uint32_t index : {a, b, d, a, d, c})
                part.triangles.push_back(index);
        }
    }
    return scene;
}

struct Fixture
{
    CMChunk geometry = CMChunk::Container(Geo_Geometry, 3);
    CMChunk buffers = CMChunk::Container(Geo_GeomLOD, 3);
};

Fixture Model(uint32_t texture)
{
    Fixture model;
    CMChunk info = CMChunk::Leaf(Geo_GeomInfo, 7, {});
    for (size_t i = 0; i < 16; ++i)
        info.Append<uint32_t>(i == 5 ? 1 : i == 6 ? 2 : 0);
    model.geometry.AddChild(std::move(info));
    model.geometry.AddChild(Material("Body", texture));
    model.geometry.AddChild(Material("Lens/Glass", texture));
    CMChunk names = CMChunk::Leaf(Geo_MorphCRC, 1, {});
    for (uint32_t i = 0; i < 2; ++i)
    {
        names.Append<uint32_t>(kShapes[i]);
        names.Append<uint32_t>(i);
    }
    CMChunk& lod = model.geometry.AddChild(CMChunk::Container(Geo_GeomLOD, 3));
    CMChunk& lodInfo = lod.AddChild(CMChunk::Leaf(Geo_GeomLODInfo, 6, {}));
    for (const uint32_t word : {1u, 0u, 1u, 0u, 0x20000u, 0u})
        lodInfo.Append<uint32_t>(word);
    for (uint32_t material = 0; material < 2; ++material)
    {
        CMChunk& mesh = lod.AddChild(CMChunk::Leaf(Geo_GeomMesh, 8, {}));
        for (const uint32_t word : {material, 0u, 32u, kFormat, 0u, 0u, 0u, 1u, UINT32_MAX, 1u, material ? 8u : 4u, 0u, 0u})
            mesh.Append<uint32_t>(word);
    }
    model.geometry.AddChild(std::move(names));
    model.buffers.AddChild(*model.geometry.FindChild(Geo_GeomLOD)->FindChild(Geo_GeomLODInfo));
    model.buffers.AddChild(CMChunk::Leaf(GenSub_VertexList, 2, {}));
    model.buffers.AddChild(CMChunk::Leaf(GenSub_IndexList, 2, {}));
    model.buffers.AddChild(CMChunk::Leaf(Geo_Morph, 4, {}));

    RZModelScene scene = Sheet(0, 6, 20, false);
    scene.parts.push_back(Sheet(1, 4, 5, true).parts.front());
    scene.shapes = {kShapes[0], kShapes[1]};
    scene.ToModel(model.geometry, model.buffers);
    return model;
}

// ---- Comparing ----

// Every corner of every triangle with all that the game knows of it, rounded as the game does.
std::multiset<std::string> Corners(const RZModelScene& scene)
{
    std::multiset<std::string> corners;
    for (const RZModelScene::Part& part : scene.parts)
    {
        for (size_t t = 0; t < part.triangles.size(); t += 3)
        {
            std::string names[3];
            for (size_t i = 0; i < 3; ++i)
            {
                const RZModelScene::Vertex& v = part.vertices[part.triangles[t + i]];
                std::map<uint16_t, float> weights;
                for (size_t k = 0; k < 4; ++k)
                    if (v.weights[k] > 0)
                        weights[v.bones[k]] += v.weights[k];
                const auto add = [&](float value) { names[i] += std::to_string(std::lround(value * 250)) + " "; };
                names[i] = std::to_string(part.material) + ": ";
                for (const float value : v.position) add(value);
                for (const float value : v.normal) add(value);
                for (const float value : v.tangent) add(value);
                for (const float value : v.uvs[0]) add(value);
                for (const auto& [bone, weight] : weights)
                {
                    names[i] += "b" + std::to_string(bone) + " ";
                    add(weight);
                }
                for (size_t k = 0; k < 6; ++k)
                    add(k / 3 < v.moves.size() ? v.moves[k / 3][k % 3] : 0.f);
            }
            // The first corner does not matter, the way around does.
            const size_t first = size_t(std::min_element(names, names + 3) - names);
            corners.insert(names[first] + "|" + names[(first + 1) % 3] + "|" + names[(first + 2) % 3]);
        }
    }
    return corners;
}

// Reads the counts as the game does: from the buffers, while the meshes stand in the record.
void CheckCounts(const Fixture& model)
{
    const CMChunk& lod = *model.geometry.FindChild(Geo_GeomLOD);
    const CMChunk &record = *lod.FindChild(Geo_GeomLODInfo), &buffers = *model.buffers.FindChild(Geo_GeomLODInfo);
    size_t meshes = 0;
    for (size_t at = 0; at < 12;)
        meshes += buffers.Read<uint32_t>(at);
    Check(record.data == buffers.data, "the counts of the meshes differ between record and buffers");
    Check(meshes == lod.FindChildren(Geo_GeomMesh).size(), "the count of the meshes is wrong");
    for (const CMChunk* mesh : lod.FindChildren(Geo_GeomMesh))
    {
        size_t palette = 28, shapes = 32, vertices = 16;
        Check(mesh->Read<uint32_t>(palette) <= 59, "a mesh has too many bones");
        const uint32_t table = mesh->Read<uint32_t>(shapes);
        if (table == UINT32_MAX)
            continue;
        const uint32_t count = mesh->Read<uint32_t>(vertices);
        for (size_t entry = table; entry < table + 8;)
        {
            size_t at = model.buffers.FindChild(Geo_Morph)->Read<uint32_t>(entry);
            if (at == UINT32_MAX)
                continue;
            const CMChunk& morph = *model.buffers.FindChild(Geo_Morph);
            for (uint32_t first = morph.Read<uint32_t>(at); first != UINT32_MAX; first = morph.Read<uint32_t>(at))
            {
                const uint32_t run = morph.Read<uint32_t>(at);
                Check(first + run <= count, "a shape moves vertices of another mesh");
                at += run * 12;
            }
        }
    }
}

RZModelScene PackAndRead(const RZModelScene& scene, Fixture model)
{
    scene.ToModel(model.geometry, model.buffers);
    CheckCounts(model);
    return RZModelScene::FromModel(model.geometry, model.buffers);
}

// The game takes the shader by the number of bones and by whether there are shapes, and does not look if it is there.
void ShadersFit()
{
    const auto modelWith = [](std::initializer_list<uint32_t> variants)
    {
        Fixture model = Model(7);
        for (CMChunk& child : model.geometry.children)
        {
            if (child.GetMaskedID() != Geo_Material)
                continue;
            CMChunk& info = *child.FindChild(Geo_MaterialInfo);
            info.data[111] = 1; // techniques
            info.data[115] = 4; // variants
            for (uint32_t variant = 0; variant < 4; ++variant)
            {
                info.AppendBytes(std::string(184, 0).data(), 184);
                info.Append<uint32_t>(variant);
                info.Append<uint32_t>(0); // declaration
                const bool isThere = std::count(variants.begin(), variants.end(), variant) != 0;
                for (const uint32_t word : {1u, isThere ? 4u : 0u, 0u})
                    info.Append<uint32_t>(word);
                if (isThere)
                    info.Append<uint32_t>(0);
                for (const uint32_t word : {1u, 0u, 0u}) // no pixel shader
                    info.Append<uint32_t>(word);
            }
        }
        return model;
    };
    const auto palettes = [](const Fixture& model)
    {
        std::set<uint32_t> sizes;
        for (const CMChunk* mesh : model.geometry.FindChild(Geo_GeomLOD)->FindChildren(Geo_GeomMesh))
        {
            size_t bones = 28;
            sizes.insert(mesh->Read<uint32_t>(bones));
        }
        return sizes;
    };
    // Only one bone: triangles of their own bone give a mesh each, others are refused by name.
    Fixture model = modelWith({0});
    RZModelScene scene = Sheet(0, 4, 5, false);
    Check(ErrorOf([&] { scene.ToModel(model.geometry, model.buffers); }).find("Body: ") == 0, "bones without a shader");
    for (RZModelScene::Vertex& vertex : scene.parts[0].vertices)
    {
        vertex.bones = {uint16_t(vertex.uvs[0][1] > .13f ? 3 : 2), 0, 0, 0};
        vertex.weights = {1, 0, 0, 0};
    }
    std::vector<uint32_t>& triangles = scene.parts[0].triangles;
    for (size_t t = 0; t < triangles.size();)
    {
        const auto bone = [&](size_t i) { return scene.parts[0].vertices[triangles[t + i]].bones[0]; };
        if (bone(0) == bone(1) && bone(1) == bone(2))
            t += 3;
        else
            triangles.erase(triangles.begin() + std::ptrdiff_t(t), triangles.begin() + std::ptrdiff_t(t + 3));
    }
    Check(scene.ToModel(model.geometry, model.buffers).empty() && palettes(model) == std::set<uint32_t>{1},
          "a mesh has bones without a shader");
    CheckCounts(model);
    const auto read = [&] { return Corners(RZModelScene::FromModel(model.geometry, model.buffers)); };
    Check(read() == Corners(scene), "one bone gives another mesh");
    // Only several bones: a second one comes along.
    model = modelWith({1});
    scene.ToModel(model.geometry, model.buffers);
    Check(!palettes(model).count(1), "one bone without a shader");
    Check(read() == Corners(scene), "a second bone moves something");
    // No shapes: they are left out, and that is said.
    model = modelWith({1});
    scene = Sheet(1, 4, 5, true);
    scene.shapes = {kShapes[0], kShapes[1]};
    const std::vector<std::string> lost = scene.ToModel(model.geometry, model.buffers);
    Check(lost.size() == 1 && lost[0].find("Lens/Glass") != std::string::npos, "shapes are lost in silence");
    Check(read() == Corners(Sheet(1, 4, 5, false)), "shapes without a shader");
    model = modelWith({1, 3});
    Check(scene.ToModel(model.geometry, model.buffers).empty() && read() == Corners(scene),
          "shapes with a shader are lost");
}

// Effects and the sky have none, so a file does not need them either.
void WithoutNormals(const RZHierarchy& skeleton)
{
    Fixture model = Model(7);
    RZModelScene scene = RZModelScene::FromModel(model.geometry, model.buffers);
    for (CMChunk& chunk : model.geometry.FindChild(Geo_GeomLOD)->children)
    {
        if (chunk.GetMaskedID() != Geo_GeomMesh)
            continue;
        chunk.data[15] &= uint8_t(~kNormalAndTangent);
        chunk.data[11] -= 8; // the size of a vertex
    }
    scene = PackAndRead(scene, model);
    Check(!scene.parts[0].hasNormals && !scene.parts[0].hasTangents, "the test has normals");
    const RZModelScene back = RZModelScene::FromGlb(scene.ToGlb(skeleton), "test.glb", skeleton, scene);
    Check(back.notes.empty() && Corners(PackAndRead(back, model)) == Corners(scene), "a mesh without normals is lost");
}

void Strips()
{
    std::vector<uint32_t> triangles;
    for (uint32_t y = 0; y < 30; ++y)
        for (uint32_t x = 0; x < 30; ++x)
            for (const uint32_t i : {0u, 1u, 32u, 0u, 32u, 31u})
                triangles.push_back(y * 31 + x + i);
    const std::vector<uint16_t> strips = pkzlib::geometry_detail::MakeStrips(triangles);
    std::multiset<std::string> wanted, found;
    const auto add = [](std::multiset<std::string>& out, uint32_t a, uint32_t b, uint32_t c)
    {
        while (a > b || a > c)
        {
            const uint32_t first = a;
            a = b, b = c, c = first;
        }
        out.insert(std::to_string(a) + " " + std::to_string(b) + " " + std::to_string(c));
    };
    for (size_t i = 0; i < triangles.size(); i += 3)
        add(wanted, triangles[i], triangles[i + 1], triangles[i + 2]);
    size_t place = 0;
    for (size_t i = 0; i < strips.size(); ++i)
    {
        place = strips[i] == pkzlib::geometry_detail::kRestart ? 0 : place + 1;
        if (place >= 3)
            add(found, strips[i - (place % 2 ? 1 : 2)], strips[i - (place % 2 ? 2 : 1)], strips[i]);
    }
    Check(wanted == found, "strips have other triangles");
    Check(strips.size() < triangles.size() * 2 / 3, "strips are too long");
}

// The file with something else in its description. Both texts can have any length.
std::vector<uint8_t> Replace(const std::vector<uint8_t>& glb, const std::string& from, const std::string& to)
{
    const auto word = [&](size_t at)
    { return uint32_t(glb[at] | glb[at + 1] << 8 | glb[at + 2] << 16 | glb[at + 3] << 24); };
    const size_t size = word(12);
    std::string text(glb.begin() + 20, glb.begin() + 20 + std::ptrdiff_t(size));
    Check(text.find(from) != std::string::npos, "the test looks for something that is not there: " + from);
    text.replace(text.find(from), from.size(), to);
    text.resize((text.size() + 3) / 4 * 4, (char)32);
    std::vector<uint8_t> out(glb.begin(), glb.begin() + 20);
    for (int i = 0; i < 4; ++i)
        out[size_t(12 + i)] = uint8_t(text.size() >> (8 * i));
    out.insert(out.end(), text.begin(), text.end());
    out.insert(out.end(), glb.begin() + 20 + std::ptrdiff_t(size), glb.end());
    return out;
}

// What programs do to a file, and what can go wrong in them.
void Exports(const RZHierarchy& skeleton)
{
    const Fixture model = Model(1);
    const RZModelScene scene = RZModelScene::FromModel(model.geometry, model.buffers);
    const std::vector<uint8_t> glb = scene.ToGlb(skeleton);
    const auto read = [&](const std::vector<uint8_t>& file)
    { return RZModelScene::FromGlb(file, "test.glb", skeleton, scene); };
    const auto notes = [&](const std::vector<uint8_t>& file)
    {
        std::string text;
        for (const std::string& note : read(file).notes)
            text += note + "\n";
        return text;
    };
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };

    // Bones that move nothing can have any name, the others need one that the game knows.
    Check(notes(Replace(glb, "\"Bone99\"", "\"IK_Hand\"")).empty(), "a note on a bone that moves nothing");
    Check(has(notes(Replace(glb, "\"Bone4\"", "\"Extra\"")), "no bone Extra"), "a new bone needs a note");
    Check(has(ErrorOf([&] { read(Replace(glb, "\"Bone0\"", "\"Root\"")); }), "hangs on Root"), "a bone without a place");
    Check(has(ErrorOf([&] { read(Replace(glb, "\"Bone0\"", "\"neutral_bone\"")); }), "belong to no bone"),
          "vertices without a bone need a clear message");
    RZHierarchy other = skeleton;
    for (RZHierarchy::Bone& bone : other.bones)
        bone.bind.translation[1] *= 3;
    const std::string away = notes(scene.ToGlb(other));
    Check(has(away, "has them: 19,") && has(away, "Bone19, by 38 cm"), "bones that stand elsewhere: " + away);

    // Copies in another scene
    Check(has(notes(Replace(glb, "\"scenes\":[", "\"scenes\":[{\"nodes\":[0,100]},")), "Lens/Glass is left out"),
          "an object of another scene counts");

    // What is lost
    std::string lost = notes(Replace(Replace(glb, "\"targets\"", "\"none\""), "\"targets\"", "\"none\""));
    Check(has(lost, "any more: 2,"), "lost shapes need a note: " + lost);
    RZModelScene half = scene;
    half.parts.pop_back();
    half.parts.pop_back();
    Check(has(notes(half.ToGlb(skeleton)), "Nothing has the material Lens/Glass"), "a lost material needs a note");

    // Each corner on its own gives the same as shared ones.
    RZModelScene loose = scene;
    for (RZModelScene::Part& part : loose.parts)
    {
        std::vector<RZModelScene::Vertex> vertices;
        for (uint32_t& index : part.triangles)
        {
            vertices.push_back(part.vertices[index]);
            index = uint32_t(vertices.size() - 1);
        }
        part.vertices = std::move(vertices);
        part.hasTangents = false;
    }
    Check(Corners(read(loose.ToGlb(skeleton))) == Corners(scene), "loose corners give other tangents");

    // Two surfaces with one name
    RZModelScene twins = scene;
    twins.materials[1] = "BODY";
    const RZModelScene apart = RZModelScene::FromGlb(twins.ToGlb(skeleton), "test.glb", skeleton, twins);
    Check(Corners(apart) == Corners(scene) && apart.notes.empty(), "surfaces with one name are put together");

    // Extensions
    const auto needs = [&](const char* name)
    {
        const std::string scene = std::string("\"scene\":0,\"extensionsRequired\":[\"") + name + "\"]";
        return ErrorOf([&] { read(Replace(glb, "\"scene\":0", scene)); });
    };
    Check(has(needs("KHR_draco_mesh_compression"), "compressed"), "a compressed file needs a clear message");
    Check(has(needs("EXT_other"), "EXT_other"), "an unknown extension");
    Check(needs("KHR_materials_unlit").empty(), "an extension that does not matter");
}

void Meshes(const RZHierarchy& skeleton)
{
    const Fixture model = Model(1);
    const RZModelScene scene = RZModelScene::FromModel(model.geometry, model.buffers);
    Check(scene.materials == std::vector<std::string>{"Body", "Lens/Glass"}, "materials");
    Check(scene.shapes == std::vector<uint32_t>{kShapes[0], kShapes[1]}, "names of the shapes");
    // What no shape moves has a mesh of its own.
    Check(scene.parts.size() == 3 && !scene.parts[0].HasShapes() && !scene.parts[1].HasShapes() &&
              scene.parts[2].HasShapes(), "shapes are at the wrong part");
    RZModelScene wanted = Sheet(0, 6, 20, false);
    wanted.parts.push_back(Sheet(1, 4, 5, true).parts.front());
    Check(Corners(scene) == Corners(wanted), "the mesh is not what was packed");

    // Through a file and back
    const std::vector<uint8_t> glb = scene.ToGlb(skeleton);
    Check(glb == scene.ToGlb(skeleton), "a file has to be the same each time");
    const RZModelScene back = RZModelScene::FromGlb(glb, "test.glb", skeleton, scene);
    Check(back.notes.empty(), "a note without a reason");
    Check(Corners(back) == Corners(scene), "the file changes the mesh");
    Check(Corners(PackAndRead(back, model)) == Corners(scene), "packing changes the mesh");

    // Without tangents, as Blender writes it. They are made again
    RZModelScene plain = scene;
    for (RZModelScene::Part& part : plain.parts)
        part.hasTangents = false;
    const RZModelScene made = RZModelScene::FromGlb(plain.ToGlb(skeleton), "test.glb", skeleton, scene);
    Check(Corners(made) == Corners(scene), "tangents are made in another way");

    // More bones than a mesh can have
    RZModelScene large = Sheet(0, 30, kBones, false);
    large.shapes = scene.shapes;
    const RZModelScene cut = PackAndRead(large, model);
    Check(cut.parts.size() > 1, "a mesh has too many bones");
    Check(Corners(cut) == Corners(large), "a mesh that is cut has other triangles");

    // The same with shapes, so that several meshes have some
    large = Sheet(1, 30, kBones, true);
    large.shapes = scene.shapes;
    for (RZModelScene::Vertex& vertex : large.parts[0].vertices)
        vertex.moves[1] = {0, 0, vertex.position[0] < 2 ? 0.f : .5f};
    const RZModelScene moving = PackAndRead(large, model);
    size_t shaped = 0;
    for (const RZModelScene::Part& part : moving.parts)
        shaped += part.HasShapes();
    Check(shaped > 1 && shaped < moving.parts.size(), "shapes are not where they belong");
    Check(Corners(moving) == Corners(large), "a mesh that is cut has other shapes");

    // What does not fit
    RZModelScene other = scene;
    other.materials[0] = "Coat";
    Check(ErrorOf([&] { RZModelScene::FromGlb(other.ToGlb(skeleton), "test.glb", skeleton, scene); }).find("Coat") !=
              std::string::npos, "an unknown material needs a clear message");
    other = scene;
    for (RZModelScene::Part& part : other.parts)
        part.hasNormals = false;
    Check(ErrorOf([&] { RZModelScene::FromGlb(other.ToGlb(skeleton), "test.glb", skeleton, scene); }).find("normals") !=
              std::string::npos, "a mesh without normals needs a clear message");
    Check(!ErrorOf([&] { RZModelScene::FromGlb({glb.begin(), glb.begin() + 500}, "test.glb", skeleton, scene); }).empty(),
          "a file that is cut off");
}

// ---- Folders ----

constexpr uint32_t kModelType = kCMResourceType_Geometry, kBonesType = kCMResourceType_Hierarchy;

Resource MakeResource(uint32_t type, const std::string& name, CMChunk body, std::optional<CMChunk> buffers)
{
    const CMChunk header = CMChunkResourceHeader::Build(BUCRC().Generate(name), type, 31, 0, 0, 0, name);
    Resource resource{CMChunk::Container(GenSub_Resource, 1), std::nullopt};
    resource.record.AddChild(header);
    resource.record.AddChild(std::move(body));
    if (buffers)
    {
        resource.buffers = CMChunk::Container(Gen_PostLoadData, 1);
        resource.buffers->AddChild(header);
        resource.buffers->AddChild(std::move(*buffers));
    }
    return resource;
}

Resource Bones(const RZHierarchy& skeleton)
{
    CMChunk hierarchy = CMChunk::Container(Hierarchy, 1);
    CMChunk bones = CMChunk::Leaf(Hierarchy_Bones, 9, {}), places = CMChunk::Leaf(Hierarchy_BonesTRS, 3, {});
    CMChunk names = CMChunk::Leaf(Hierarchy_BoneNames, 1, {});
    for (const uint32_t word : {uint32_t(kBones), 0u, 0u})
        bones.Append<uint32_t>(word);
    for (uint32_t i = 0; i < kBones; ++i)
    {
        bones.Append<uint32_t>(skeleton.bones[i].crc);
        bones.Append<uint32_t>(i);
    }
    for (const RZHierarchy::Bone& bone : skeleton.bones)
    {
        for (size_t i = 0; i < 32; ++i)
            bones.Append<float>(i % 5 == 0 ? 1.f : 0.f);
        bones.Append<uint32_t>(bone.parent);
        for (size_t i = 0; i < 4; ++i)
            bones.Append<uint32_t>(0);
        for (const float value : {0.f, bone.bind.translation[1], 0.f, 0.f, 0.f, 0.f, 1.f, 1.f, 1.f, 1.f})
            places.Append<float>(value);
        std::string name = bone.name;
        name.resize(64);
        names.AppendBytes(name.data(), name.size());
    }
    hierarchy.AddChild(std::move(bones));
    hierarchy.AddChild(std::move(places));
    hierarchy.AddChild(std::move(names));
    return MakeResource(kBonesType, "Rig", std::move(hierarchy), std::nullopt);
}

std::vector<uint8_t> PictureOf(uint32_t size, uint8_t shade, uint32_t levels)
{
    BUImage::Image image;
    image.width = image.height = size;
    for (uint32_t i = 0; i < size * size; ++i)
        image.rgba.insert(image.rgba.end(), {shade, uint8_t(i % 7 * 30), uint8_t(255 - shade), 255});
    return RZTexture::FromImage("Skin", image, BUDds::kDXT1, levels).ToDds();
}

std::vector<uint8_t> Written(const CMChunk& chunk)
{
    std::vector<uint8_t> bytes;
    chunk.Write(bytes, false);
    return bytes;
}

std::vector<uint8_t> BytesOf(const PKPackage& package) { return package.Serialize(); }

PKPackage Reopen(const PKPackage& package)
{
    PKPackage copy;
    copy.ReadFromMemoryAutoEndian(BytesOf(package));
    return copy;
}

const CMChunk& FindRecord(const PKPackage& package, uint32_t type, const std::string& name)
{
    const CMChunk* found = package.FindChunkIf(
        [&](const CMChunk& chunk)
        {
            const CMChunk* header =
                chunk.GetMaskedID() == GenSub_Resource ? chunk.FindChild(GenSub_ResourceHeader) : nullptr;
            return header && CMChunkResourceHeader(*header).GetRawResourceType() == type &&
                   CMChunkResourceHeader(*header).GetName() == name;
        });
    Check(found != nullptr, "the package lacks " + name);
    return *found;
}

RZModelScene SceneOf(const PKPackage& package)
{
    const CMChunk& record = FindRecord(package, kModelType, "Hero[Hi]");
    const CMChunk* buffers =
        package.FindRootAtOffset(CMChunkResourceHeader(*record.FindChild(GenSub_ResourceHeader)).GetDataOffset());
    Check(buffers != nullptr, "the package lacks the mesh");
    return RZModelScene::FromModel(*record.FindChild(Geo_Geometry), *buffers->FindChild(Geo_GeomLOD));
}

RZTexture TextureOf(const PKPackage& package)
{
    const CMChunk& record = FindRecord(package, kCMResourceType_Texture, "Skin");
    return RZTexture::Load(package, CMChunkResourceHeader(*record.FindChild(GenSub_ResourceHeader)));
}

void Folders()
{
    const fs::path root = fs::temp_directory_path() / "pkzlib_model_files_test";
    fs::remove_all(root);
    const fs::path folder = root / "files";

    const RZHierarchy skeleton = Skeleton();
    const RZTexture skin = RZTexture::FromDds("Skin", PictureOf(64, 40, 4));
    const Resource picture{skin.BuildLibraryResource(0), skin.BuildPostLoadData(0)};
    Fixture model = Model(skin.nameCRC);
    Library textures{Gen_TextureLibrary, 2, {picture}}, bones{Gen_HierarchyLibrary, 3, {Bones(skeleton)}};
    Library models{Gen_GeometryLibrary, 3, {MakeResource(kModelType, "Hero[Hi]", model.geometry, model.buffers)}};
    const PKPackage game = Reopen(BuildPackage(5, "Game", {textures, models, bones}));

    const RZModelFiles::Report report = RZModelFiles::Rip(game, "Rig", {"Hero"}, folder);
    Check(report.models.size() == 1 && report.textures.size() == 1 && report.missing.empty(), "something is left out");
    for (const char* file : {"skeleton.chunk", "Hero/Hero.glb", "Hero/model.chunk", "Hero/mesh.chunk",
                             "Hero/Body.chunk", "Hero/Lens_Glass.chunk", "textures/Skin.dds", "textures/Skin.chunk"})
        Check(fs::exists(folder / file), std::string("there is no ") + file);
    Check(fs::file_size(folder / "textures/Skin.chunk") < 500, "the pixels are there twice");

    // Unchanged
    RZModelFiles::Report built;
    const PKPackage same = Reopen(RZModelFiles::Build(folder, 7, "Same", &built));
    Check(built.changed.empty(), "an unchanged folder counts as changed");
    Check(Corners(SceneOf(same)) == Corners(SceneOf(game)), "an unchanged folder gives another mesh");
    Check(TextureOf(same).gpuData == TextureOf(game).gpuData, "an unchanged folder gives another texture");
    Check(PKChunkBuilders::Take(same, kModelType, "Hero").children.size() ==
                  PKChunkBuilders::Take(game, kModelType, "Hero[Hi]").children.size() &&
              Written(PKChunkBuilders::Take(same, kModelType, "Hero")) ==
                  Written(PKChunkBuilders::Take(game, kModelType, "Hero")),
          "an unchanged model is another chunk");
    Check(Written(PKChunkBuilders::Take(same, kCMResourceType_Texture, "Skin")) ==
              Written(PKChunkBuilders::Take(game, kCMResourceType_Texture, "Skin")),
          "an unchanged texture is another chunk");

    // The same mesh with another description, as another version of the library could write it
    const auto write = [&](const std::vector<uint8_t>& file)
    { pkzlib::gltf::WriteAll((folder / "Hero/Hero.glb").u8string(), file.data(), file.size()); };
    const std::vector<uint8_t> first = pkzlib::gltf::ReadAll((folder / "Hero/Hero.glb").u8string());
    write(Replace(first, "\"generator\":\"PKZLib\"", "\"generator\":\"Another version\""));
    RZModelFiles::Build(folder, 7, "Same", &(built = {}));
    Check(built.changed.empty(), "another description counts as a changed mesh");

    // A mesh that was changed, with everything else as it was
    RZModelScene scene = SceneOf(game);
    scene.parts[0].vertices[3].position[1] += .5f;
    const std::vector<uint8_t> glb = scene.ToGlb(skeleton);
    write(glb);
    RZModelFiles::Report moved;
    const PKPackage edited = Reopen(RZModelFiles::Build(folder, 7, "Edited", &moved));
    Check(moved.changed == std::vector<std::string>{"Hero[Hi]"}, "the changed model is not named");
    Check(Corners(SceneOf(edited)) == Corners(scene), "the changed mesh does not arrive");
    Check(Corners(SceneOf(edited)) != Corners(SceneOf(game)), "the test changes nothing");
    const auto checksum = [](const PKPackage& package)
    {
        const CMChunk& record = FindRecord(package, kModelType, "Hero[Hi]");
        return CMChunkResourceHeader(*record.FindChild(GenSub_ResourceHeader)).GetPostLoadDataCRC();
    };
    Check(checksum(edited) != checksum(game) && checksum(same) == checksum(game), "a changed mesh needs another checksum");

    // What somebody changed stays, and what is gone comes back
    fs::remove(folder / "Hero/Body.chunk");
    RZModelFiles::Rip(game, "Rig", {"Hero"}, folder);
    Check(pkzlib::gltf::ReadAll((folder / "Hero/Hero.glb").u8string()) == glb, "a changed file is written over");
    Check(fs::exists(folder / "Hero/Body.chunk"), "a file that is gone does not come back");
    for (const auto& entry : fs::recursive_directory_iterator(folder))
        Check(entry.path().extension() != ".part", "a file is there by halves");

    // Another picture, then one of another size
    for (const uint32_t size : {64u, 128u})
    {
        const std::vector<uint8_t> dds = PictureOf(size, 200, 4);
        pkzlib::gltf::WriteAll((folder / "textures/Skin.dds").u8string(), dds.data(), dds.size());
        const PKPackage painted = Reopen(RZModelFiles::Build(folder, 7, "Painted", &(built = {})));
        Check(built.changed.size() == 2 && built.changed[0] == "Skin", "the changed texture is not named");
        const RZTexture texture = TextureOf(painted);
        Check(texture.desc.width == size && texture.ToDds() == dds, "the changed texture does not arrive");
        const CMChunk& record = FindRecord(painted, kCMResourceType_Texture, "Skin");
        Check(CMChunkResourceHeader(*record.FindChild(GenSub_ResourceHeader)).GetPostLoadDataCRC() ==
                  RZTexture::PostLoadCRC(texture.BuildTextureData().data, false), "the texture has a wrong checksum");
    }

    // What is not in the package is said, and failures say which file it is
    const auto messageFor = [&](const std::string& text)
    {
        pkzlib::gltf::WriteAll((folder / "Hero/Hero.glb").u8string(), text.data(), text.size());
        return ErrorOf([&] { RZModelFiles::Build(folder, 7, "Broken"); });
    };
    Check(messageFor("{\"asset\" 1}").find("Hero") != std::string::npos, "a damaged file needs its name in the message");
    Check(messageFor("{\"buffers\":[{\"uri\":\"CON\"}]}").find("cannot open") != std::string::npos, "a device is read");
    write(first);
    fs::copy_file(folder / "textures/Skin.dds", folder / "textures/New.dds");
    RZModelFiles::Build(folder, 7, "Same", &(built = {}));
    Check(built.notes.size() == 1 && built.notes[0].find("New.dds") != std::string::npos, "a picture is lost in silence");
    fs::remove(folder / "Hero/Body.chunk");
    Check(ErrorOf([&] { RZModelFiles::Build(folder, 7, "Broken"); }).find("Body.chunk") != std::string::npos,
          "a missing surface needs a clear message");
    const auto wrong = [&](const char* skeleton, const char* model)
    { return ErrorOf([&] { RZModelFiles::Rip(game, skeleton, {"Hero", model}, root / "none"); }); };
    Check(wrong("Rig", "Nobody").find("Nobody") != std::string::npos, "a wrong model needs its name in the message");
    Check(wrong("Nothing", "Hero").find("Nothing") != std::string::npos, "a wrong skeleton needs its name");
    Check(wrong("Rig", "0x1234").find("0x1234") != std::string::npos, "a wrong CRC needs its number");
    Check(wrong("Rig", "Hero[Hi]").find("twice") != std::string::npos, "a model is there twice");
    Check(!fs::exists(root / "none"), "a failed rip leaves files behind");
    // Another resource with the same file
    const PKPackage other = Reopen(BuildPackage(5, "Other", {textures, bones,
        {Gen_GeometryLibrary, 3, {MakeResource(kModelType, "Hero[Lo]", model.geometry, model.buffers)}}}));
    Check(ErrorOf([&] { RZModelFiles::Rip(other, "Rig", {"Hero[Lo]"}, folder); }).find("Hero[Lo]") != std::string::npos,
          "the file of another model is taken for this one");
    fs::remove_all(root);
}
} // namespace

int main()
{
    try
    {
        Strips();
        ShadersFit();
        WithoutNormals(Skeleton());
        Meshes(Skeleton());
        Exports(Skeleton());
        Folders();
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "model_files_test: %s\n", error.what());
        return 1;
    }
    std::puts("model_files_test: ok");
    return 0;
}
