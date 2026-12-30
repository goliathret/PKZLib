#include "RZModelFiles.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/PKChunkBuilders.h"
#include "RZModelScene.h"
#include "RZTexture.h"
#include "ResourceReferences.h"
#include "detail/GltfFile.h"
#include <algorithm>
#include <cstdio>
#include <set>
#include <tuple>

using pkzlib::gltf::ReadAll;
using pkzlib::gltf::WriteAll;
namespace fs = std::filesystem;

namespace
{
constexpr const char* kSkeleton = "skeleton.chunk";
constexpr const char* kModel = "model.chunk";
constexpr const char* kMesh = "mesh.chunk";
constexpr const char* kTextures = "textures";

// ---- Files ----

// In the order in which they are written. The first of each resource is the one that says whose they are.
using Files = std::vector<std::pair<fs::path, std::vector<uint8_t>>>;

// What is there already stays as it is, as somebody may have changed it.
void WriteNew(const fs::path& path, const std::vector<uint8_t>& bytes)
{
    if (fs::exists(path))
        return;
    fs::create_directories(path.parent_path());
    // Under another name first, so that nothing is there by halves when the program is stopped.
    fs::path part = path;
    part += ".part";
    WriteAll(part.u8string(), bytes.data(), bytes.size());
    fs::rename(part, path);
}

std::vector<uint8_t> Bytes(const CMChunk& chunk)
{
    std::vector<uint8_t> bytes;
    chunk.Write(bytes, false);
    return bytes;
}

// The names of the game have signs that a file can't have on every system.
std::string FileName(const std::string& name)
{
    std::string file;
    for (const char c : name)
        file += (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ? c : '_';
    return file.empty() ? "_" : file;
}

// No two of them may differ only in capitals, as some systems do not tell those apart.
class FileNames
{
public:
    FileNames(std::initializer_list<const char*> taken = {})
    {
        for (const char* name : taken)
            Take(name);
    }
    std::string Take(const std::string& name)
    {
        const std::string file = FileName(name);
        std::string found = file;
        for (int i = 2; !used.insert(Small(found)).second; ++i)
            found = file + "_" + std::to_string(i);
        return found;
    }

private:
    static std::string Small(std::string text)
    {
        for (char& c : text)
            c = c >= 'A' && c <= 'Z' ? char(c - 'A' + 'a') : c;
        return text;
    }
    std::set<std::string> used;
};

// ---- Resources ----

CMChunk& Need(CMChunk& chunk, uint32_t id, const std::string& what)
{
    CMChunk* child = chunk.FindChild(id);
    if (!child)
        throw std::runtime_error(what + " is damaged: a part of it is not there");
    return *child;
}
CMChunkResourceHeader HeaderOf(const CMChunk& resource)
{
    const CMChunk* header = resource.FindChild(GenSub_ResourceHeader);
    if (!header)
        throw std::runtime_error("a resource has no header");
    return CMChunkResourceHeader(*header);
}

// The game keeps what it has loaded by this number, so other data needs another one.
void SetChecksum(CMChunk& resource, const std::string& name, uint32_t crc)
{
    for (CMChunk* owner : {&resource, &Need(resource, Gen_PostLoadData, name)})
        CMChunkResourceHeader::SetPostLoadDataCRC(Need(*owner, GenSub_ResourceHeader, name), crc);
}

// Two resources can have the same name but for the end, and so the same file.
void CheckOwner(const fs::path& path, const CMChunk& resource)
{
    if (fs::exists(path) && HeaderOf(CMChunk::ReadFromFile(path)).GetCRC() != HeaderOf(resource).GetCRC())
        throw std::runtime_error(path.u8string() + " is there already, but it is not " + HeaderOf(resource).GetName());
}

// ---- Models ----

bool IsSame(const RZModelScene& a, const RZModelScene& b)
{
    const auto values = [](const RZModelScene::Vertex& v)
    { return std::tie(v.position, v.normal, v.tangent, v.color, v.uvs, v.bones, v.weights, v.moves); };
    return std::equal(a.parts.begin(), a.parts.end(), b.parts.begin(), b.parts.end(),
                      [&](const RZModelScene::Part& x, const RZModelScene::Part& y)
                      {
                          return x.material == y.material && x.triangles == y.triangles &&
                                 std::equal(x.vertices.begin(), x.vertices.end(), y.vertices.begin(), y.vertices.end(),
                                            [&](const auto& v, const auto& w) { return values(v) == values(w); });
                      });
}

// The mesh of the folder. As long as the .glb has the mesh that the chunks give, they stay as they are.
void ReadMesh(CMChunk& model, const std::string& name, const fs::path& path, const RZHierarchy& skeleton,
              RZModelFiles::Report& report)
{
    CMChunk& geometry = Need(model, Geo_Geometry, name);
    CMChunk& buffers = Need(Need(model, Gen_PostLoadData, name), Geo_GeomLOD, name);
    const std::vector<uint8_t> file = ReadAll(path.u8string());
    const RZModelScene original = RZModelScene::FromModel(geometry, buffers);
    const std::vector<uint8_t> untouched = original.ToGlb(skeleton);
    if (file == untouched)
        return;
    const RZModelScene scene = RZModelScene::FromGlb(file, path.u8string(), skeleton, original);
    // Another version of this library can describe the same mesh in other words.
    if (IsSame(scene, RZModelScene::FromGlb(untouched, path.u8string(), skeleton, original)))
        return;
    for (const auto& notes : {scene.notes, scene.ToModel(geometry, buffers)})
        for (const std::string& note : notes)
            report.notes.push_back(name + ": " + note);
    SetChecksum(model, name, PKChunkBuilders::DataChecksum(Need(model, Gen_PostLoadData, name)));
    report.changed.push_back(name);
}

void AddModel(Files& files, CMChunk model, const RZHierarchy& skeleton, const fs::path& folder)
{
    const std::string name = HeaderOf(model).GetName();
    CMChunk& geometry = Need(model, Geo_Geometry, name);
    const RZModelScene scene =
        RZModelScene::FromModel(geometry, Need(Need(model, Gen_PostLoadData, name), Geo_GeomLOD, name));
    CheckOwner(folder / kModel, model);
    const size_t first = files.size();
    files.emplace_back(folder / kModel, std::vector<uint8_t>());
    FileNames names{"model", "mesh"};
    size_t index = 0;
    for (CMChunk& child : geometry.children)
    {
        if (child.GetMaskedID() != Geo_Material)
            continue;
        // In the place of a surface stands the name of its file.
        const std::string file = names.Take(scene.materials.at(index++)) + ".chunk";
        files.emplace_back(folder / fs::u8path(file), Bytes(child));
        child = CMChunk::Leaf(Geo_Material, child.version, {file.begin(), file.end()});
    }
    files.emplace_back(folder / kMesh, Bytes(model.last()));
    model.children.pop_back();
    files[first].second = Bytes(model);
    files.emplace_back(folder / fs::u8path(folder.filename().u8string() + ".glb"), scene.ToGlb(skeleton));
}

CMChunk ReadModel(const RZHierarchy& skeleton, const fs::path& folder, RZModelFiles::Report& report)
{
    CMChunk model = CMChunk::ReadFromFile(folder / kModel);
    const std::string name = HeaderOf(model).GetName();
    for (CMChunk& child : Need(model, Geo_Geometry, name).children)
    {
        if (child.GetMaskedID() != Geo_Material)
            continue;
        const std::string file(child.data.begin(), child.data.end());
        if (file != FileName(file.substr(0, file.rfind('.'))) + ".chunk")
            throw std::runtime_error(name + " names a surface that can't be a file: " + file);
        child = CMChunk::ReadFromFile(folder / fs::u8path(file));
        if (child.GetMaskedID() != Geo_Material)
            throw std::runtime_error((folder / fs::u8path(file)).u8string() + " is no surface");
    }
    model.insert(CMChunk::ReadFromFile(folder / kMesh));
    ReadMesh(model, name, folder / fs::u8path(folder.filename().u8string() + ".glb"), skeleton, report);
    report.models.push_back(name);
    return model;
}

// ---- Textures ----

struct Picture
{
    RZTexture texture;
    CMChunk* data = nullptr; // Texture_Data
    bool isWhole = false;    // else the pixels are only in the .dds
};

Picture OpenPicture(CMChunk& resource)
{
    Picture picture;
    picture.texture.name = HeaderOf(resource).GetName();
    picture.data = &Need(Need(resource, Gen_PostLoadData, picture.texture.name), Texture_Data, picture.texture.name);
    if (picture.data->version != RZTexture::kTextureDataVersion || picture.data->isLittleEndian)
        throw std::runtime_error(picture.texture.name + " is no texture of Edge of Time for the Xbox 360");
    picture.texture.desc = RZTexture::Descriptor::Parse(*picture.data);
    const size_t size = picture.texture.desc.Size();
    picture.isWhole = picture.data->data.size() > size;
    picture.texture.gpuData.assign(picture.data->data.begin() + std::ptrdiff_t(size), picture.data->data.end());
    if (!picture.isWhole)
        picture.texture.gpuData.resize(picture.texture.desc.Layout().Total());
    return picture;
}

// Puts a .dds into the texture. It can have another size, but the format of the game stays, as the shaders need it.
void SetPicture(CMChunk& resource, const std::vector<uint8_t>& file, const std::string& path,
                std::vector<std::string>& notes)
{
    Picture picture = OpenPicture(resource);
    RZTexture& texture = picture.texture;
    BUDds::Image image;
    try
    {
        image = BUDds::Decode(file);
        if (image.width == texture.desc.width && image.height == texture.desc.height)
            texture.ReplaceDds(file);
        else
        {
            const BUDds::Image old = BUDds::Decode(texture.ToDds());
            if (image.volume || image.cubemap || !texture.desc.Is2D())
                throw std::runtime_error("only a flat picture can have another size");
            for (const uint32_t side : {image.width, image.height})
                if (side < 32 || side > 8192 || side % 4)
                    throw std::runtime_error("each side has to have 32 to 8192 pixels, and 4 has to divide it");
            std::vector<BUDds::Level> levels = image.levels;
            for (size_t i = 0; i < levels.size() && (!image.fourCC || image.fourCC != old.fourCC); ++i)
                levels[i].data = XenosTexture::EncodeRGBA8(BUDds::DecodeRGBA8(image, i).data(), levels[i].width,
                                                           levels[i].height, texture.desc.Format());
            texture.desc.width = image.width;
            texture.desc.height = image.height;
            texture.SetLevels(levels);
            if (levels.size() == 1 && old.levels.size() > 1)
                notes.push_back(path + " has no smaller copies of the picture (mipmaps), so it flickers from afar.");
        }
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(path + ": " + error.what());
    }
    CMChunk data = CMChunk::Leaf(Texture_Data, picture.data->version, {});
    texture.desc.Write(data);
    data.AppendBytes(texture.gpuData.data(), texture.gpuData.size());
    const uint32_t crc = RZTexture::PostLoadCRC(data.data, false);
    *picture.data = std::move(data);
    SetChecksum(resource, texture.name, crc);
}

void AddTexture(Files& files, const CMChunk& resource, const fs::path& folder, const std::string& name)
{
    CMChunk copy = resource;
    const Picture picture = OpenPicture(copy);
    const std::vector<uint8_t> dds = picture.texture.ToDds();
    // Without the pixels, if the .dds gives them back exactly.
    picture.data->data.resize(picture.texture.desc.Size());
    CMChunk again = copy;
    std::vector<std::string> notes;
    SetPicture(again, dds, name, notes);
    const fs::path path = folder / fs::u8path(name + ".chunk");
    CheckOwner(path, resource);
    files.emplace_back(path, Bytes(Bytes(again) == Bytes(resource) ? copy : resource));
    files.emplace_back(folder / fs::u8path(name + ".dds"), dds);
}

CMChunk ReadTexture(const fs::path& path, RZModelFiles::Report& report)
{
    CMChunk texture = CMChunk::ReadFromFile(path);
    const CMChunkResourceHeader header = HeaderOf(texture);
    const fs::path file = fs::path(path).replace_extension(".dds");
    const std::vector<uint8_t> dds = ReadAll(file.u8string());
    const Picture picture = OpenPicture(texture);
    if (!picture.isWhole || dds != picture.texture.ToDds())
        SetPicture(texture, dds, file.u8string(), report.notes);
    if (HeaderOf(texture).GetPostLoadDataCRC() != header.GetPostLoadDataCRC())
        report.changed.push_back(header.GetName());
    report.textures.push_back(header.GetName());
    return texture;
}

// ---- Folders ----

std::vector<fs::path> Sorted(const fs::path& folder)
{
    std::vector<fs::path> paths;
    if (fs::is_directory(folder))
        for (const auto& entry : fs::directory_iterator(folder))
            paths.push_back(entry.path());
    std::sort(paths.begin(), paths.end());
    return paths;
}

// Says which file is wrong, if the message does not name it.
template <class Read>
auto WithPath(const fs::path& path, Read&& read)
{
    try
    {
        return read();
    }
    catch (const std::exception& error)
    {
        const std::string text = error.what(), name = path.u8string();
        throw std::runtime_error(text.find(name) != std::string::npos ? text : name + ": " + text);
    }
}

void Add(std::vector<CMChunk>& resources, CMChunk resource)
{
    const uint32_t crc = HeaderOf(resource).GetCRC();
    for (const CMChunk& other : resources)
        if (HeaderOf(other).GetCRC() == crc)
            throw std::runtime_error(HeaderOf(resource).GetName() + " is there twice");
    resources.push_back(std::move(resource));
}

// What the surfaces of a model ask for.
std::set<uint32_t> TexturesOf(const CMChunk& record)
{
    std::set<uint32_t> crcs;
    if (const CMChunk* table = record.FindChild(GenSub_RefResourceArray))
        for (const ResourceReference& reference : ReadResourceReferences(*table))
            if (reference.type == kCMResourceType_Texture)
                crcs.insert(reference.crc);
    record.ForEachDescendant(
        [&](const CMChunk& chunk)
        {
            if (chunk.GetMaskedID() == Geo_MaterialInfo)
                for (const auto& sampler : CMChunkMaterialInfo::Parse(chunk).samplers)
                    crcs.insert(sampler.crc);
        });
    crcs.erase(0); // the game puts one in
    return crcs;
}

} // namespace

RZModelFiles::Report RZModelFiles::Rip(const PKPackage& source, const std::string& skeleton,
                                       const std::vector<std::string>& models, const fs::path& folder)
{
    if (source.isLittleEndian)
        throw std::runtime_error("only models of the Xbox 360 can be ripped");
    const CMChunk rig = PKChunkBuilders::Take(source, kCMResourceType_Hierarchy, skeleton);
    const RZHierarchy bones = RZHierarchy::Load(rig, false);
    std::vector<CMChunk> found;
    for (const std::string& name : models)
        Add(found, PKChunkBuilders::Take(source, kCMResourceType_Geometry, name));

    CheckOwner(folder / kSkeleton, rig);
    Files files{{folder / kSkeleton, Bytes(rig)}};
    Report report;
    std::set<uint32_t> wanted;
    FileNames folders{kTextures}, pictures;
    for (const CMChunk& model : found)
    {
        // [Hi] stands behind the name of each model for this console.
        const std::string name = HeaderOf(model).GetName();
        const fs::path path = folder / fs::u8path(folders.Take(name.substr(0, name.find('['))));
        WithPath(path, [&] { AddModel(files, model, bones, path); });
        const std::set<uint32_t> textures = TexturesOf(model);
        wanted.insert(textures.begin(), textures.end());
        report.models.push_back(name);
    }
    for (const uint32_t crc : wanted)
    {
        const CMChunk* record = PKChunkBuilders::FindResource(source, [&](const CMChunkResourceHeader& header)
        { return header.GetRawResourceType() == kCMResourceType_Texture && header.GetCRC() == crc; });
        if (!record)
        {
            char text[16];
            std::snprintf(text, sizeof(text), "0x%08X", crc);
            report.missing.push_back(text);
            continue;
        }
        const std::string name = HeaderOf(*record).GetName();
        AddTexture(files, PKChunkBuilders::Take(source, *record), folder / kTextures,
                   pictures.Take(name.substr(0, name.find('['))));
        report.textures.push_back(name);
    }
    // Only now, so that a mistake leaves nothing behind.
    for (const auto& [path, bytes] : files)
        WriteNew(path, bytes);
    return report;
}

std::vector<uint8_t> RZModelFiles::ExportMesh(const CMChunk& model, const RZHierarchy& skeleton)
{
    CMChunk copy = model;
    const std::string name = HeaderOf(copy).GetName();
    CMChunk& buffers = Need(Need(copy, Gen_PostLoadData, name), Geo_GeomLOD, name);
    return RZModelScene::FromModel(Need(copy, Geo_Geometry, name), buffers).ToGlb(skeleton);
}

std::vector<std::string> RZModelFiles::ImportMesh(CMChunk& model, const std::vector<uint8_t>& glb,
                                                  const std::string& path, const RZHierarchy& skeleton)
{
    const std::string name = HeaderOf(model).GetName();
    CMChunk& geometry = Need(model, Geo_Geometry, name);
    CMChunk& buffers = Need(Need(model, Gen_PostLoadData, name), Geo_GeomLOD, name);
    const RZModelScene original = RZModelScene::FromModel(geometry, buffers);
    const RZModelScene scene = RZModelScene::FromGlb(glb, path, skeleton, original);
    std::vector<std::string> notes = scene.notes;
    for (std::string& note : scene.ToModel(geometry, buffers))
        notes.push_back(std::move(note));
    SetChecksum(model, name, PKChunkBuilders::DataChecksum(Need(model, Gen_PostLoadData, name)));
    return notes;
}

CMChunk RZModelFiles::LoadSkeleton(const fs::path& folder)
{
    return CMChunk::ReadFromFile(folder / kSkeleton);
}

std::vector<CMChunk> RZModelFiles::LoadTextures(const fs::path& folder, Report* report)
{
    Report local;
    Report& out = report ? *report : local;
    std::vector<CMChunk> textures;
    for (const fs::path& path : Sorted(folder / kTextures))
    {
        if (path.extension() == ".chunk")
            Add(textures, WithPath(path, [&] { return ReadTexture(path, out); }));
        else if (path.extension() == ".dds" && !fs::exists(fs::path(path).replace_extension(".chunk")))
            out.notes.push_back(path.u8string() + " is left out, as it has no .chunk beside it.");
    }
    return textures;
}

std::vector<CMChunk> RZModelFiles::LoadModels(const fs::path& folder, Report* report)
{
    Report local;
    Report& out = report ? *report : local;
    const fs::path bones = folder / kSkeleton;
    const RZHierarchy skeleton =
        WithPath(bones, [&] { return RZHierarchy::Load(LoadSkeleton(folder), false); });
    std::vector<CMChunk> models;
    for (const fs::path& path : Sorted(folder))
        if (fs::exists(path / kModel))
            Add(models, WithPath(path, [&] { return ReadModel(skeleton, path, out); }));
    if (models.empty())
        throw std::runtime_error(folder.u8string() + " has no models");
    return models;
}

PKPackage RZModelFiles::Build(const fs::path& folder, uint32_t packageId, const std::string& name, Report* report)
{
    using PKChunkBuilders::Library;
    PKPackage package;
    package.insert(PKChunkBuilders::PackageRoot(packageId, name));
    for (CMChunk& texture : LoadTextures(folder, report))
        Library(package, Gen_TextureLibrary).insert(std::move(texture));
    for (CMChunk& model : LoadModels(folder, report))
        Library(package, Gen_GeometryLibrary).insert(std::move(model));
    Library(package, Gen_HierarchyLibrary).insert(LoadSkeleton(folder));
    PKChunkBuilders::Link(package);
    return package;
}
