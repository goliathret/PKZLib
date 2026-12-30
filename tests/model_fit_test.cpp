#include "../BaseUtils/BUCRC.h"
#include "../BaseUtils/BUPng.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/PKChunkBuilders.h"
#include "../Resource/RZModelFit.h"
#include "../Resource/RZModelScene.h"
#include "../Resource/RZTexture.h"
#include "../Resource/detail/ResourcePackage.h"
#include "test_helpers.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace TestHelpers;
using namespace pkzlib::package_detail;

namespace
{
constexpr uint32_t kFormat = 0x5627;
constexpr float kClose = .002f;

struct Place
{
    std::string name, parent;
    float x, y, z;
};

RZHierarchy Skeleton()
{
    std::vector<Place> places = {{"Root", "", 0, 0, 0},
                                 {"Bone_Hips", "Root", 0, 1.1f, 0},
                                 {"Bone_Spine_A", "Bone_Hips", 0, 1.12f, 0},
                                 {"Bone_Spine_B", "Bone_Spine_A", 0, 1.25f, 0},
                                 {"Bone_Spine_C", "Bone_Spine_B", 0, 1.38f, 0},
                                 {"Bone_Neck", "Bone_Spine_C", 0, 1.57f, 0},
                                 {"Bone_Head", "Bone_Neck", 0, 1.67f, 0}};
    for (const auto& [side, sign] : {std::pair("_L", -1.f), std::pair("_R", 1.f)})
        for (const Place& place : std::vector<Place>{{"Bone_Shoulder", "Bone_Spine_C", .02f, 1.5f, 0},
                                                     {"Bone_UpperArm", "Bone_Shoulder", .18f, 1.48f, 0},
                                                     {"Bone_ForeArm", "Bone_UpperArm", .36f, 1.3f, 0},
                                                     {"Bone_Hand", "Bone_ForeArm", .54f, 1.12f, 0},
                                                     {"Bone_Thigh", "Bone_Hips", .08f, 1.05f, 0},
                                                     {"Bone_Calf", "Bone_Thigh", .11f, .55f, .01f},
                                                     {"Bone_Foot", "Bone_Calf", .13f, .1f, -.02f},
                                                     {"Bone_Toes", "Bone_Foot", .13f, .02f, .1f}})
            places.push_back({place.name + side, place.parent == "Bone_Spine_C" || place.parent == "Bone_Hips"
                                                     ? place.parent : place.parent + side, place.x * sign, place.y, place.z});
    RZHierarchy skeleton;
    skeleton.name = "Rig";
    skeleton.crc = BUCRC().Generate(skeleton.name);
    for (const Place& place : places)
    {
        RZHierarchy::Bone bone;
        bone.name = place.name;
        bone.crc = BUCRC().Generate(bone.name);
        bone.bind.translation = {place.x, place.y, place.z, 0};
        for (uint32_t i = 0; i < skeleton.bones.size(); ++i)
            if (places[i].name == place.parent)
            {
                bone.parent = i;
                bone.bind.translation = {place.x - places[i].x, place.y - places[i].y, place.z - places[i].z, 0};
            }
        skeleton.bones.push_back(bone);
    }
    return skeleton;
}

RZModelScene Person(const RZHierarchy& skeleton)
{
    RZModelScene scene;
    scene.materials = {"Body"};
    RZModelScene::Part& part = scene.parts.emplace_back();
    part.uvs = 1;
    part.hasNormals = true;
    const std::vector<BUMatrix> world = skeleton.WorldPose(skeleton.BindPose());
    for (size_t bone = 1; bone < world.size(); ++bone)
        for (int side = 0; side < 6; ++side)
        {
            const uint32_t first = uint32_t(part.vertices.size());
            const size_t axis = size_t(side / 2), u = (axis + 1) % 3, v = (axis + 2) % 3;
            const float sign = side % 2 ? 1.f : -1.f;
            for (int corner = 0; corner < 4; ++corner)
            {
                RZModelScene::Vertex vertex;
                vertex.normal = {};
                vertex.normal[axis] = sign;
                vertex.position = {world[bone].m[3][0], world[bone].m[3][1], world[bone].m[3][2]};
                vertex.position[axis] += .02f * sign;
                vertex.position[u] += corner % 2 ? .02f : -.02f;
                vertex.position[v] += corner / 2 ? .02f : -.02f;
                vertex.uvs[0] = {corner % 2 ? 1.f : 0.f, corner / 2 ? 1.f : 0.f};
                vertex.bones = {uint16_t(bone), 0, 0, 0};
                vertex.weights = {1, 0, 0, 0};
                part.vertices.push_back(vertex);
            }
            for (const uint32_t corner : side % 2 ? std::array<uint32_t, 6>{0, 3, 1, 0, 2, 3}
                                                  : std::array<uint32_t, 6>{0, 1, 3, 0, 3, 2})
                part.triangles.push_back(first + corner);
        }
    return scene;
}

float Facing(const RZModelScene::Part& part, size_t triangle)
{
    BUVector3 corners[3], normal;
    for (size_t i = 0; i < 3; ++i)
    {
        const RZModelScene::Vertex& vertex = part.vertices[part.triangles[triangle * 3 + i]];
        corners[i] = {vertex.position[0], vertex.position[1], vertex.position[2]};
        normal = {vertex.normal[0], vertex.normal[1], vertex.normal[2]};
    }
    return (corners[1] - corners[0]).Cross(corners[2] - corners[0]).Dot(normal);
}

CMChunk Material(const std::vector<std::pair<uint32_t, std::string>>& samplers)
{
    CMChunk info = CMChunk::Leaf(Geo_MaterialInfo, CMChunkMaterialInfo::kVersionEOT, std::vector<uint8_t>(244));
    std::copy_n("Body", 4, info.data.begin());
    info.data[103] = uint8_t(samplers.size());
    info.data[107] = 1;
    for (const auto& [crc, path] : samplers)
    {
        info.Append<uint32_t>(crc);
        info.Append<uint32_t>(0x01000000);
        info.Append<uint32_t>(0);
        std::string text = path;
        text.resize(128);
        info.AppendBytes(text.data(), text.size());
    }
    for (int i = 0; i < 4; ++i)
        info.Append(1.0f);
    info.Append(0.0f);
    info.Append<uint32_t>(1);
    info.Append<uint32_t>(0);
    info.Append<uint32_t>(0);
    CMChunk material = CMChunk::Container(Geo_Material, 1);
    material.AddChild(std::move(info));
    return material;
}

Resource MakeResource(uint32_t type, const std::string& name, CMChunk body, CMChunk buffers)
{
    const CMChunk header = CMChunkResourceHeader::Build(BUCRC().Generate(name), type, 31, 0, 0, 0, name);
    Resource resource{CMChunk::Container(GenSub_Resource, 1), std::nullopt};
    resource.record.AddChild(header);
    resource.record.AddChild(std::move(body));
    resource.buffers = CMChunk::Container(Gen_PostLoadData, 1);
    resource.buffers->AddChild(header);
    resource.buffers->AddChild(std::move(buffers));
    return resource;
}

Resource Model(const std::string& name, const CMChunk& material, const RZModelScene& scene)
{
    CMChunk geometry = CMChunk::Container(Geo_Geometry, 3), buffers = CMChunk::Container(Geo_GeomLOD, 3);
    CMChunk& info = geometry.AddChild(CMChunk::Leaf(Geo_GeomInfo, 7, {}));
    for (size_t i = 0; i < 16; ++i)
        info.Append<uint32_t>(i == 5 || i == 6 ? 1 : 0);
    geometry.AddChild(material);
    CMChunk& lod = geometry.AddChild(CMChunk::Container(Geo_GeomLOD, 3));
    CMChunk lodInfo = CMChunk::Leaf(Geo_GeomLODInfo, 6, {});
    for (const uint32_t word : {1u, 0u, 1u, 0u, 0x20000u, 0u})
        lodInfo.Append<uint32_t>(word);
    lod.AddChild(lodInfo);
    CMChunk& mesh = lod.AddChild(CMChunk::Leaf(Geo_GeomMesh, 8, {}));
    for (const uint32_t word : {0u, 0u, 32u, kFormat, 0u, 0u, 0u, 1u, UINT32_MAX, 1u, 4u, 0u, 0u})
        mesh.Append<uint32_t>(word);
    buffers.AddChild(std::move(lodInfo));
    buffers.AddChild(CMChunk::Leaf(GenSub_VertexList, 2, {}));
    buffers.AddChild(CMChunk::Leaf(GenSub_IndexList, 2, {}));
    scene.ToModel(geometry, buffers);
    return MakeResource(kCMResourceType_Geometry, name, std::move(geometry), std::move(buffers));
}

BUImage::Image Plain(uint32_t size, std::array<uint8_t, 4> color)
{
    BUImage::Image image;
    image.width = image.height = size;
    for (uint32_t i = 0; i < size * size; ++i)
        image.rgba.insert(image.rgba.end(), color.begin(), color.end());
    return image;
}

Resource Picture(const std::string& name)
{
    const RZTexture texture = RZTexture::FromImage(name, Plain(64, {9, 9, 9, 255}), BUDds::kDXT1, 1);
    return {texture.BuildLibraryResource(0), texture.BuildPostLoadData(0)};
}

std::string Base64(const std::vector<uint8_t>& bytes)
{
    const char* letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    for (size_t i = 0; i < bytes.size(); i += 3)
    {
        uint32_t word = 0;
        for (size_t k = 0; k < 3; ++k)
            word = word << 8 | (i + k < bytes.size() ? bytes[i + k] : 0);
        for (size_t k = 0; k < 4; ++k)
            text += i + k > bytes.size() ? '=' : letters[word >> (18 - 6 * k) & 63];
    }
    return text;
}

std::vector<uint8_t> Painted(const std::vector<uint8_t>& glb, std::array<uint8_t, 4> color, std::array<uint8_t, 4> normal)
{
    const size_t size = size_t(glb[12] | glb[13] << 8 | glb[14] << 16 | glb[15] << 24);
    std::string text(glb.begin() + 20, glb.begin() + 20 + std::ptrdiff_t(size));
    const auto uri = [](std::array<uint8_t, 4> pixel)
    {
        const BUImage::Image image = Plain(8, pixel);
        return "{\"uri\":\"data:image/png;base64," + Base64(BUPng::EncodeRGBA8(image.rgba.data(), 8, 8)) + "\"}";
    };
    const size_t materials = text.find("\"materials\":[{");
    Check(materials != std::string::npos, "the file has no materials");
    const size_t end = text.find("}]", text.find("pbrMetallicRoughness", materials));
    text.replace(materials, end + 2 - materials,
                 "\"images\":[" + uri(color) + "," + uri(normal) + "],\"textures\":[{\"source\":0},{\"source\":1}],"
                 "\"materials\":[{\"name\":\"Body\",\"normalTexture\":{\"index\":1},"
                 "\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}]");
    text.resize((text.size() + 3) / 4 * 4, ' ');
    std::vector<uint8_t> out(glb.begin(), glb.begin() + 20);
    for (size_t i = 0; i < 4; ++i)
        out[12 + i] = uint8_t(text.size() >> (8 * i));
    out.insert(out.end(), text.begin(), text.end());
    out.insert(out.end(), glb.begin() + 20 + std::ptrdiff_t(size), glb.end());
    for (size_t i = 0; i < 4; ++i)
        out[8 + i] = uint8_t(out.size() >> (8 * i));
    return out;
}

std::array<int, 4> PixelOf(const PKPackage& package, const std::string& name)
{
    const CMChunk* record = PKChunkBuilders::FindResource(package, [&](const CMChunkResourceHeader& header)
    { return header.GetRawResourceType() == kCMResourceType_Texture && header.GetName() == name; });
    Check(record != nullptr, "the package lacks " + name);
    const RZTexture texture = RZTexture::Load(package, CMChunkResourceHeader(*record->FindChild(GenSub_ResourceHeader)));
    const std::vector<uint8_t> pixels = BUDds::DecodeRGBA8(BUDds::Decode(texture.ToDds()));
    return {pixels[0], pixels[1], pixels[2], pixels[3]};
}

bool IsNear(const std::array<int, 4>& a, const std::array<int, 4>& b)
{
    for (size_t i = 0; i < 4; ++i)
        if (std::abs(a[i] - b[i]) > 8)
            return false;
    return true;
}

RZModelScene SceneOf(const PKPackage& package, const std::string& name)
{
    const CMChunk model = PKChunkBuilders::CopyResource(package, kCMResourceType_Geometry, name);
    return RZModelScene::FromModel(*model.FindChild(Geo_Geometry), *model.FindChild(Gen_PostLoadData)->FindChild(Geo_GeomLOD));
}

void Fits()
{
    const RZHierarchy skeleton = Skeleton();
    const RZModelScene person = Person(skeleton);
    const auto crc = [](const char* name) { return BUCRC().Generate(name); };
    const CMChunk body = Material({{crc("Wave_D"), "Y:\\Wave_D.tga"},
                                   {crc("Suit_D"), "Y:\\Suit_D[Hi].dds"},
                                   {crc("Wave_N"), "Y:\\Wave_N.tga"},
                                   {crc("Suit_N"), "Y:\\Suit_N[Hi].dds"}});
    const Library textures{Gen_TextureLibrary, {Picture("Wave_D"), Picture("Suit_D"), Picture("Wave_N"), Picture("Suit_N")}};
    const Library models{Gen_GeometryLibrary, {Model("Hero", body, person), Model("Ghost", body, person)}};
    const Library bones{Gen_HierarchyLibrary, {{skeleton.Build(), std::nullopt}}};
    PKPackage package;
    package.ReadFromMemoryAutoEndian(BuildPackage(5, "Game", {textures, models, bones}).Serialize());
    const PKPackage before = package;

    const std::vector<uint8_t> glb = Painted(person.ToGlb(skeleton), {200, 40, 40, 255}, {200, 60, 220, 255});
    const auto report = RZModelFit::Apply(package, "Hero", glb, "hero.glb", {"", 24000, 256});
    Check(report.skeleton == "Rig" && report.textures.size() == 2, "the wrong skeleton or textures");
    Check(IsNear(PixelOf(package, "Suit_D"), {200, 40, 40, 255}), "the colors do not arrive");
    Check(IsNear(PixelOf(package, "Suit_N"), {255, 195, 0, 200}), "the normal map is not that of the game");
    for (const char* name : {"Wave_D", "Wave_N"})
        Check(PixelOf(package, name) == PixelOf(before, name), std::string(name) + " is changed");
    const auto isNote = [](const std::string& note) { return note.find("Ghost also uses Suit_D") == 0; };
    Check(std::count_if(report.notes.begin(), report.notes.end(), isNote) == 1, "a shared texture needs a note");

    const RZModelScene fitted = SceneOf(package, "Hero");
    size_t vertices = 0;
    for (const RZModelScene::Part& part : fitted.parts)
    {
        for (const RZModelScene::Vertex& vertex : part.vertices)
        {
            float least = 1;
            for (const RZModelScene::Vertex& old : person.parts[0].vertices)
            {
                const bool isSame = old.bones[0] == vertex.bones[0] ||
                                    skeleton.bones[old.bones[0]].name.find("Bone_") != 0;
                float away = 0;
                for (size_t axis = 0; axis < 3; ++axis)
                    away += std::abs(old.position[axis] - vertex.position[axis]) + .01f * std::abs(old.normal[axis] - vertex.normal[axis]);
                least = isSame ? std::min(least, away) : least;
            }
            Check(least < kClose, "a vertex of the suit moves by " + std::to_string(least));
        }
        for (size_t i = 0; i < part.triangles.size() / 3; ++i)
            Check(Facing(part, i) * Facing(person.parts[0], 0) > 0, "a triangle faces inwards");
        vertices += part.vertices.size();
    }
    Check(vertices >= person.parts[0].vertices.size(), "vertices are lost");
    Check(SceneOf(package, "Ghost").parts[0].vertices.size() == SceneOf(before, "Ghost").parts[0].vertices.size(),
          "another model is changed");

    const std::vector<uint8_t> done = package.Serialize();
    const auto rejects = [&](const char* model, const std::vector<uint8_t>& file, const RZModelFit::Options& options)
    { return Rejects([&] { RZModelFit::Apply(package, model, file, "hero.glb", options); }); };
    Check(rejects("Hero", glb, {"", 24000, 300}) && rejects("Hero", glb, {"", 10, 256}), "a wrong option is taken");
    Check(rejects("Nobody", glb, {}) && rejects("Hero", glb, {"Nothing"}), "a wrong name is taken");
    Check(rejects("Hero", {glb.begin(), glb.begin() + 200}, {}), "a damaged file is taken");
    Check(package.Serialize() == done, "a failure changes the package");
}
} // namespace

int main()
{
    try
    {
        Fits();
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    std::puts("model fit: ok");
    return 0;
}
