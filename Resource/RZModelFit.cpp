#include "RZModelFit.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/PKChunkBuilders.h"
#include "Fit/FitAtlas.h"
#include "Fit/FitRig.h"
#include "Fit/FitShape.h"
#include "Fit/FitSimplify.h"
#include "Fit/FitSource.h"
#include "RZModelFiles.h"
#include "RZModelScene.h"
#include "RZTexture.h"
#include "TextureUsage.h"
#include <algorithm>
#include <cmath>
#include <optional>
#include <set>

using namespace pkzlib;

namespace
{
constexpr double kSameDistance = .001;

const CMChunk& RequireDescendant(const CMChunk& chunk, uint32_t id, const std::string& name)
{
    const CMChunk* child = chunk.FindDescendant(id);
    if (!child)
        throw std::runtime_error(name + " is no model of Edge of Time for the Xbox 360");
    return *child;
}

RZModelScene ReadScene(const CMChunk& model, const std::string& name)
{
    return RZModelScene::FromModel(RequireDescendant(model, Geo_Geometry, name),
                                   RequireDescendant(RequireDescendant(model, Gen_PostLoadData, name), Geo_GeomLOD, name));
}

double SkinDistance(const RZModelScene& scene, const RZHierarchy& skeleton)
{
    const std::vector<BUMatrix> world = skeleton.WorldPose(skeleton.BindPose());
    double total = 0;
    size_t count = 0;
    for (const RZModelScene::Part& part : scene.parts)
        for (const RZModelScene::Vertex& vertex : part.vertices)
        {
            std::array<float, 3> away{};
            for (size_t i = 0; i < 4; ++i)
            {
                if (!(vertex.weights[i] > 0))
                    continue;
                if (vertex.bones[i] >= world.size())
                    return INFINITY;
                for (size_t axis = 0; axis < 3; ++axis)
                    away[axis] += vertex.weights[i] * (world[vertex.bones[i]].m[3][axis] - vertex.position[axis]);
            }
            total += std::sqrt(double(away[0]) * away[0] + double(away[1]) * away[1] + double(away[2]) * away[2]);
            ++count;
        }
    return count ? total / double(count) : INFINITY;
}

RZHierarchy FindSkeleton(const PKPackage& package, const std::string& name, const std::string& model,
                         const RZModelScene& scene)
{
    if (!name.empty())
        return RZHierarchy::Load(PKChunkBuilders::CopyResource(package, kCMResourceType_Hierarchy, name), false);
    std::optional<RZHierarchy> best;
    double least = INFINITY;
    for (const CMChunk& root : package.rootChunks)
        for (const CMChunk* library : root.FindChildren(Gen_HierarchyLibrary))
            for (const CMChunk* resource : library->FindChildren(GenSub_Resource))
            {
                RZHierarchy skeleton = RZHierarchy::Load(PKChunkBuilders::CopyResource(package, *resource), false);
                const double distance = SkinDistance(scene, skeleton);
                if (distance < least - kSameDistance ||
                    (skeleton.name == model && distance < least + kSameDistance))
                {
                    least = distance;
                    best = std::move(skeleton);
                }
            }
    if (!best)
        throw std::runtime_error("the package has no skeleton for this model");
    return std::move(*best);
}

uint32_t MainMaterial(const RZModelScene& scene)
{
    std::vector<size_t> triangles(scene.materials.size());
    for (const RZModelScene::Part& part : scene.parts)
        triangles.at(part.material) += part.triangles.size();
    return uint32_t(std::max_element(triangles.begin(), triangles.end()) - triangles.begin());
}

RZModelScene ToScene(const fit::Model& model, const RZModelScene& original, uint32_t material)
{
    RZModelScene scene;
    scene.materials = original.materials;
    scene.morphCRCs = original.morphCRCs;
    for (const fit::Mesh& mesh : model.meshes)
    {
        RZModelScene::Part part;
        part.material = material;
        for (const RZModelScene::Part& old : original.parts)
            if (old.material == material)
                part.uvs = std::max(part.uvs, old.uvs);
        part.hasNormals = true;
        for (const fit::Vertex& from : mesh.vertices)
        {
            RZModelScene::Vertex vertex;
            vertex.position = {-from.position.x, from.position.y, from.position.z};
            vertex.normal = {-from.normal.x, from.normal.y, from.normal.z};
            vertex.uvs.fill(from.uv);
            for (size_t i = 0; i < 4; ++i)
            {
                vertex.bones[i] = uint16_t(from.joints[i]);
                vertex.weights[i] = from.weights[i];
            }
            part.vertices.push_back(std::move(vertex));
        }
        part.triangles = mesh.triangles;
        for (size_t i = 0; i + 2 < part.triangles.size(); i += 3)
            std::swap(part.triangles[i + 1], part.triangles[i + 2]);
        scene.parts.push_back(std::move(part));
    }
    return scene;
}

BUImage::Image ToGameNormals(BUImage::Image image)
{
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4)
    {
        uint8_t* pixel = &image.rgba[i];
        pixel[3] = pixel[0];
        pixel[0] = 255;
        pixel[1] = uint8_t(255 - pixel[1]);
        pixel[2] = 0;
    }
    return image;
}

std::string FileName(const std::string& path)
{
    return path.substr(path.find_last_of("\\/") + 1);
}

std::string LowerCase(std::string text)
{
    for (char& c : text)
        c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
    return text;
}

struct MapName
{
    std::string base, role;
    bool isEffect = false;

    explicit MapName(const std::string& path)
    {
        const std::string name = LowerCase(FileName(path));
        base = name.substr(0, name.find_first_of("[."));
        const size_t at = base.find_last_of('_');
        role = at == std::string::npos ? "" : base.substr(at + 1);
        base = base.substr(0, at);
        const std::string folders = LowerCase(path);
        isEffect = folders.find("\\fx\\") != std::string::npos || folders.find("/fx/") != std::string::npos;
    }
};

struct Maps
{
    using Sampler = CMChunkMaterialInfo::Sampler;
    const Sampler *color = nullptr, *normal = nullptr, *specular = nullptr;

    explicit Maps(const CMChunkMaterialInfo& material)
    {
        std::set<size_t> masks;
        for (const CMChunkMaterialInfo::Stage& stage : material.stages)
            masks.insert(stage.maskSampler);
        const auto isUsable = [&](size_t i)
        { return i < material.samplers.size() && !masks.count(i) && !MapName(material.samplers[i].sourcePath).isEffect; };
        for (const CMChunkMaterialInfo::Stage& stage : material.stages)
            if (!color && isUsable(stage.sampler))
                color = &material.samplers[stage.sampler];
        const auto find = [&](const std::set<std::string>& roles)
        {
            const Sampler* found = nullptr;
            for (size_t i = 0; i < material.samplers.size(); ++i)
            {
                const Sampler& sampler = material.samplers[i];
                const MapName name(sampler.sourcePath);
                if (!isUsable(i) || !roles.count(name.role))
                    continue;
                if (color && name.base == MapName(color->sourcePath).base)
                    return &sampler;
                found = found ? found : &sampler;
            }
            return found;
        };
        if (!color)
            color = find({"d", "da"});
        normal = find({"n"});
        specular = find({"s"});
    }
};

uint32_t LevelCount(uint32_t size)
{
    uint32_t count = 1;
    while (size >> count >= 16)
        ++count;
    return count;
}

const CMChunk& FindRecord(const PKPackage& package, uint32_t type, uint32_t crc)
{
    const CMChunk* record = PKChunkBuilders::FindResource(package, [&](const CMChunkResourceHeader& header)
    { return header.GetRawResourceType() == type && header.GetCRC() == crc; });
    if (!record)
        throw std::runtime_error("a texture of the model is in another package, so it can't get a new picture");
    return *record;
}

void SetTexture(PKPackage& package, const Maps::Sampler& sampler, const BUImage::Image& image, uint32_t fourCC,
                RZTexture::DdsColor color, const std::string& model, RZModelFit::Report& report)
{
    const CMChunk& record = FindRecord(package, kCMResourceType_Texture, sampler.crc);
    const CMChunkResourceHeader header(*record.FindChild(GenSub_ResourceHeader));
    TextureUsageIndex usages;
    usages.Build(&package);
    std::set<std::string> others;
    for (const TextureUsageIndex::Usage& usage : usages.Find(header))
        if (usage.resourceName != model)
            others.insert(usage.resourceName);
    for (const std::string& other : others)
        report.notes.push_back(other + " also uses " + header.GetName() + ", so its look changes too.");
    const RZTexture texture = RZTexture::FromImage(header.GetName(), image, fourCC, LevelCount(image.width), color);
    PKChunkBuilders::Replace(package, record, texture.Build());
    report.textures.push_back(FileName(sampler.sourcePath));
}

fit::Atlas Reduce(fit::Model& model, const RZModelFit::Options& options)
{
    const fit::Model whole = model;
    size_t limit = options.maxVertices;
    for (int round = 0;; ++round)
    {
        fit::Simplify(model, limit);
        fit::Atlas atlas = fit::BakeAtlas(model, options.textureSize);
        const size_t count = model.VertexCount();
        if (count <= options.maxVertices)
            return atlas;
        if (round == 3)
        {
            model.notes.push_back("The model has " + std::to_string(count) + " vertices, more than the " +
                                  std::to_string(options.maxVertices) + " asked for.");
            return atlas;
        }
        limit = limit * options.maxVertices / count * 98 / 100;
        model = whole;
    }
}
} // namespace

RZModelFit::Report RZModelFit::Apply(PKPackage& package, const std::string& name, const std::vector<uint8_t>& glb,
                                     const std::string& path, const Options& options)
{
    if (options.maxVertices < 1000)
        throw std::runtime_error("the model needs at least 1000 vertices");
    if (package.isLittleEndian)
        throw std::runtime_error("only models of the Xbox 360 can be replaced");
    if (options.textureSize < 256 || options.textureSize > 4096 || options.textureSize & (options.textureSize - 1))
        throw std::runtime_error("the size of the textures can be 256, 512, 1024, 2048 or 4096");
    CMChunk target = PKChunkBuilders::CopyResource(package, kCMResourceType_Geometry, name);
    const CMChunkResourceHeader header(PKChunkBuilders::HeaderOf(target));
    const RZModelScene original = ReadScene(target, header.GetName());
    const RZHierarchy skeleton = FindSkeleton(package, options.skeleton, header.GetName(), original);

    fit::Model model = fit::LoadModel(glb, path);
    Report report;
    report.skeleton = skeleton.name;
    report.sourceVertices = model.VertexCount();
    report.sourceTriangles = model.TriangleCount();
    if (!fit::FitRig(model, skeleton))
        fit::FitShape(model, skeleton, original);
    const fit::Atlas atlas = Reduce(model, options);

    const uint32_t material = MainMaterial(original);
    report.glb = ToScene(model, original, material).ToGlb(skeleton);
    report.notes = model.notes;
    for (std::string& note : RZModelFiles::ImportMesh(target, report.glb, path, skeleton))
        report.notes.push_back(std::move(note));
    report.vertices = model.VertexCount();
    report.triangles = model.TriangleCount();

    const CMChunk* surface = RequireDescendant(target, Geo_Geometry, header.GetName()).FindChildren(Geo_Material).at(material);
    const CMChunkMaterialInfo info =
        CMChunkMaterialInfo::Parse(RequireDescendant(*surface, Geo_MaterialInfo, header.GetName()));
    const Maps maps(info);
    if (!maps.color)
        throw std::runtime_error(header.GetName() + " has no texture for the colors");
    PKPackage result = package;
    using Color = RZTexture::DdsColor;
    const auto set = [&](const Maps::Sampler* sampler, const BUImage::Image& image, uint32_t fourCC, Color color)
    {
        if (sampler)
            SetTexture(result, *sampler, image, fourCC, color, header.GetName(), report);
    };
    set(maps.color, atlas.color, BUDds::kDXT1, Color::Gamma);
    set(maps.normal, ToGameNormals(atlas.normal), BUDds::kDXT5, Color::NormalMap);
    set(maps.specular, atlas.specular, BUDds::kDXT1, Color::Linear);
    PKChunkBuilders::Replace(result, FindRecord(result, kCMResourceType_Geometry, header.GetCRC()), std::move(target));
    package = std::move(result);
    return report;
}
