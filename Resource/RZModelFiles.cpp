#include "RZModelFiles.h"
#include "../BaseUtils/BUCRC.h"
#include "../Geo/MaterialInfo.h"
#include "RZModelCopy.h"
#include "RZModelScene.h"
#include "RZTexture.h"
#include "ResourceReferences.h"
#include "detail/GltfFile.h"
#include "detail/ResourcePackage.h"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>

using namespace pkzlib::package_detail;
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

void WriteChunks(const fs::path& path, const std::vector<const CMChunk*>& chunks)
{
    std::vector<uint8_t> bytes;
    for (const CMChunk* chunk : chunks)
        chunk->Write(bytes, false);
    WriteAll(path.u8string(), bytes.data(), bytes.size());
}

std::vector<CMChunk> ReadChunks(const fs::path& path, size_t count)
{
    const std::vector<uint8_t> bytes = ReadAll(path.u8string());
    std::vector<CMChunk> chunks;
    try
    {
        for (size_t at = 0; at < bytes.size();)
        {
            size_t size = 0;
            chunks.push_back(CMChunk::Read(bytes.data() + at, bytes.size() - at, false, &size));
            at += size;
        }
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(path.u8string() + " is damaged: " + error.what());
    }
    if (chunks.size() != count)
        throw std::runtime_error(path.u8string() + " is damaged: it has another number of chunks");
    return chunks;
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
CMChunkResourceHeader HeaderOf(const Resource& resource)
{
    const CMChunk* header = resource.record.FindChild(GenSub_ResourceHeader);
    if (!header)
        throw std::runtime_error("a resource has no header");
    return CMChunkResourceHeader(*header);
}

// The place of the buffers is that of the package, so it is no part of a file.
Resource Take(const PKPackage& package, const CMChunk& record)
{
    const CMChunkResourceHeader header(*record.FindChild(GenSub_ResourceHeader));
    Resource resource{WithHeader(record, header.GetCRC(), header.GetName(), 0), std::nullopt};
    if (!header.GetDataOffset() || header.GetDataOffset() == UINT32_MAX)
        return resource;
    const CMChunk* buffers = package.FindRootAtOffset(header.GetDataOffset());
    const CMChunk* owner = buffers && buffers->GetMaskedID() == Gen_PostLoadData
                               ? buffers->FindChild(GenSub_ResourceHeader) : nullptr;
    if (!owner || CMChunkResourceHeader(*owner).GetCRC() != header.GetCRC())
        throw std::runtime_error("the package has no data for " + header.GetName());
    resource.buffers = WithHeader(*buffers, header.GetCRC(), header.GetName(), 0);
    return resource;
}

const CMChunk* Find(const PKPackage& package, uint32_t type, uint32_t crc)
{
    const CMChunk* found = nullptr;
    for (const CMChunk& root : package.rootChunks)
    {
        if (root.GetMaskedID() != Root)
            continue;
        for (const CMChunk& library : root.children)
        {
            if (library.GetMaskedID() == Gen_PostLoadData)
                continue;
            for (const CMChunk* record : library.FindChildren(GenSub_Resource))
            {
                const CMChunk* chunk = record->FindChild(GenSub_ResourceHeader);
                if (!chunk)
                    continue;
                const CMChunkResourceHeader header(*chunk);
                if (header.GetRawResourceType() != type || header.GetCRC() != crc)
                    continue;
                if (found)
                    throw std::runtime_error(header.GetName() + " is there for more than one language");
                found = record;
            }
        }
    }
    return found;
}

// The game keeps what it has loaded by this number, so other data needs another one.
void SetChecksum(Resource& resource, const std::string& name, uint32_t crc)
{
    for (CMChunk* owner : {&resource.record, &*resource.buffers})
        CMChunkResourceHeader::SetPostLoadDataCRC(Need(*owner, GenSub_ResourceHeader, name), crc);
}

// ---- Models ----

struct ModelFile
{
    Resource resource;
    std::string name;
    bool isChanged = false;
    std::vector<std::string> notes;
};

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
void ReadMesh(ModelFile& model, const fs::path& path, const RZHierarchy& skeleton)
{
    CMChunk& geometry = Need(model.resource.record, Geo_Geometry, model.name);
    CMChunk& buffers = Need(*model.resource.buffers, Geo_GeomLOD, model.name);
    const std::vector<uint8_t> file = ReadAll(path.u8string());
    const RZModelScene original = RZModelScene::FromModel(geometry, buffers);
    const std::vector<uint8_t> untouched = original.ToGlb(skeleton);
    if (file == untouched)
        return;
    const RZModelScene scene = RZModelScene::FromGlb(file, path.u8string(), skeleton, original);
    // Another version of this library can describe the same mesh in other words.
    if (IsSame(scene, RZModelScene::FromGlb(untouched, path.u8string(), skeleton, original)))
        return;
    model.notes = scene.notes;
    for (std::string& lost : scene.ToModel(geometry, buffers))
        model.notes.push_back(std::move(lost));
    const std::vector<uint8_t> bytes = Bytes(buffers);
    SetChecksum(model.resource, model.name, BUCRC().GenerateRaw(bytes.data(), bytes.size()));
    model.isChanged = true;
}

void WriteModel(const Resource& resource, const RZHierarchy& skeleton, const fs::path& folder)
{
    const CMChunkResourceHeader header = HeaderOf(resource);
    CMChunk record = resource.record, buffers = resource.buffers.value();
    CMChunk& geometry = Need(record, Geo_Geometry, header.GetName());
    const RZModelScene scene =
        RZModelScene::FromModel(geometry, Need(buffers, Geo_GeomLOD, header.GetName()));

    fs::create_directories(folder);
    FileNames names{"model", "mesh"};
    size_t index = 0;
    for (CMChunk& child : geometry.children)
    {
        if (child.GetMaskedID() != Geo_Material)
            continue;
        // In the place of a surface stands the name of its file.
        const std::string file = names.Take(scene.materials.at(index++)) + ".chunk";
        WriteChunks(folder / fs::u8path(file), {&child});
        child = CMChunk::Leaf(Geo_Material, child.version, {file.begin(), file.end()});
    }
    WriteChunks(folder / kModel, {&record});
    WriteChunks(folder / kMesh, {&buffers});
    const std::vector<uint8_t> glb = scene.ToGlb(skeleton);
    WriteAll((folder / fs::u8path(folder.filename().u8string() + ".glb")).u8string(), glb.data(), glb.size());
}

ModelFile ReadModel(const RZHierarchy& skeleton, const fs::path& folder)
{
    ModelFile model;
    model.resource.record = std::move(ReadChunks(folder / kModel, 1).front());
    model.resource.buffers = std::move(ReadChunks(folder / kMesh, 1).front());
    model.name = HeaderOf(model.resource).GetName();
    for (CMChunk& child : Need(model.resource.record, Geo_Geometry, model.name).children)
    {
        if (child.GetMaskedID() != Geo_Material)
            continue;
        const std::string file(child.data.begin(), child.data.end());
        if (file != FileName(file.substr(0, file.rfind('.'))) + ".chunk")
            throw std::runtime_error(model.name + " names a surface that can't be a file: " + file);
        child = std::move(ReadChunks(folder / fs::u8path(file), 1).front());
        if (child.GetMaskedID() != Geo_Material)
            throw std::runtime_error((folder / fs::u8path(file)).u8string() + " is no surface");
    }
    ReadMesh(model, folder / fs::u8path(folder.filename().u8string() + ".glb"), skeleton);
    return model;
}

// ---- Textures ----

struct Picture
{
    RZTexture texture;
    CMChunk* data = nullptr; // Texture_Data
    bool isWhole = false;    // else the pixels are only in the .dds
};

Picture OpenPicture(Resource& resource)
{
    Picture picture;
    picture.texture.name = HeaderOf(resource).GetName();
    if (!resource.buffers)
        throw std::runtime_error(picture.texture.name + " has no picture");
    picture.data = &Need(*resource.buffers, Texture_Data, picture.texture.name);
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
void SetPicture(Resource& resource, const std::vector<uint8_t>& file, const std::string& path,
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

bool IsSame(const Resource& a, const Resource& b)
{
    return Bytes(a.record) == Bytes(b.record) && a.buffers.has_value() == b.buffers.has_value() &&
           (!a.buffers || Bytes(*a.buffers) == Bytes(*b.buffers));
}

void WriteTexture(const Resource& resource, const fs::path& folder, const std::string& name)
{
    Resource copy = resource;
    const Picture picture = OpenPicture(copy);
    const std::vector<uint8_t> dds = picture.texture.ToDds();
    WriteAll((folder / fs::u8path(name + ".dds")).u8string(), dds.data(), dds.size());
    // Without the pixels, if the .dds gives them back exactly.
    picture.data->data.resize(picture.texture.desc.Size());
    Resource again = copy;
    std::vector<std::string> notes;
    SetPicture(again, dds, name, notes);
    const Resource& kept = IsSame(again, resource) ? copy : resource;
    WriteChunks(folder / fs::u8path(name + ".chunk"), {&kept.record, &*kept.buffers});
}

struct TextureFile
{
    Resource resource;
    std::string name;
    bool isChanged = false;
};

TextureFile ReadTexture(const fs::path& path, std::vector<std::string>& notes)
{
    std::vector<CMChunk> chunks = ReadChunks(path, 2);
    TextureFile texture{{std::move(chunks[0]), std::move(chunks[1])}, "", false};
    texture.name = HeaderOf(texture.resource).GetName();
    fs::path file = path;
    file.replace_extension(".dds");
    const std::vector<uint8_t> dds = ReadAll(file.u8string());
    const Picture picture = OpenPicture(texture.resource);
    if (picture.isWhole && dds == picture.texture.ToDds())
        return texture;
    const uint32_t crc = HeaderOf(texture.resource).GetPostLoadDataCRC();
    SetPicture(texture.resource, dds, file.u8string(), notes);
    texture.isChanged = HeaderOf(texture.resource).GetPostLoadDataCRC() != crc;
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

struct Contents
{
    std::vector<ModelFile> models;
    std::vector<TextureFile> textures;
};

Contents ReadFolder(const fs::path& folder, std::vector<std::string>& notes)
{
    const fs::path bones = folder / kSkeleton;
    const RZHierarchy skeleton =
        WithPath(bones, [&] { return RZHierarchy::Load(ReadChunks(bones, 1).front(), false); });
    Contents contents;
    for (const fs::path& path : Sorted(folder))
    {
        if (!fs::exists(path / kModel))
            continue;
        contents.models.push_back(WithPath(path, [&] { return ReadModel(skeleton, path); }));
        for (const std::string& note : contents.models.back().notes)
            notes.push_back(contents.models.back().name + ": " + note);
    }
    for (const fs::path& path : Sorted(folder / kTextures))
    {
        if (path.extension() == ".chunk")
            contents.textures.push_back(WithPath(path, [&] { return ReadTexture(path, notes); }));
        else if (path.extension() == ".dds" && !fs::exists(fs::path(path).replace_extension(".chunk")))
            notes.push_back(path.u8string() + " is left out, as it has no .chunk beside it.");
    }
    if (contents.models.empty())
        throw std::runtime_error(folder.u8string() + " has no models");
    return contents;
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

void RipInto(const PKPackage& source, uint32_t skeletonCRC, const std::vector<uint32_t>& crcs, const fs::path& folder,
             RZModelFiles::Report& report)
{
    const CMChunk* skeletonRecord = Find(source, kCMResourceType_Hierarchy, skeletonCRC);
    if (!skeletonRecord)
        throw std::runtime_error("the package does not have this skeleton");
    const Resource bones = Take(source, *skeletonRecord);
    WriteChunks(folder / kSkeleton, {&bones.record});
    const RZHierarchy skeleton = RZHierarchy::Load(bones.record, false);

    std::map<std::string, Resource> originals;
    std::set<uint32_t> wanted;
    FileNames folders{kTextures};
    for (const uint32_t crc : std::set<uint32_t>(crcs.begin(), crcs.end()))
    {
        const CMChunk* record = Find(source, kCMResourceType_Geometry, crc);
        if (!record)
            throw std::runtime_error("the package does not have one of the models");
        Resource resource = Take(source, *record);
        const std::string name = HeaderOf(resource).GetName();
        if (!resource.buffers)
            throw std::runtime_error(name + " has no mesh");
        try
        {
            // [Hi] stands behind the name of each model for this console.
            WriteModel(resource, skeleton, folder / fs::u8path(folders.Take(name.substr(0, name.find('[')))));
        }
        catch (const std::exception& error)
        {
            throw std::runtime_error(name + ": " + error.what());
        }
        const std::set<uint32_t> textures = TexturesOf(*record);
        wanted.insert(textures.begin(), textures.end());
        report.models.push_back(name);
        originals.emplace("model " + name, std::move(resource));
    }
    fs::create_directories(folder / kTextures);
    FileNames files;
    for (const uint32_t crc : wanted)
    {
        const CMChunk* record = Find(source, kCMResourceType_Texture, crc);
        if (!record)
        {
            char text[16];
            std::snprintf(text, sizeof(text), "0x%08X", crc);
            report.missing.push_back(text);
            continue;
        }
        Resource resource = Take(source, *record);
        const std::string name = HeaderOf(resource).GetName();
        WriteTexture(resource, folder / kTextures, files.Take(name.substr(0, name.find('['))));
        report.textures.push_back(name);
        originals.emplace("texture " + name, std::move(resource));
    }

    // Everything has to come back as it was.
    const Contents contents = ReadFolder(folder, report.notes);
    size_t same = 0;
    const auto check = [&](const std::string& name, const Resource& resource)
    {
        const auto original = originals.find(name);
        if (original == originals.end() || !IsSame(resource, original->second))
            throw std::runtime_error("the files do not give the same " + name);
        ++same;
    };
    for (const ModelFile& model : contents.models)
        check("model " + model.name, model.resource);
    for (const TextureFile& texture : contents.textures)
        check("texture " + texture.name, texture.resource);
    if (same != originals.size())
        throw std::runtime_error("the files do not give everything back");
}
} // namespace

uint32_t RZModelFiles::Find(const PKPackage& source, uint32_t type, const std::string& name)
{
    uint32_t crc = 0;
    source.ForEachChunk(
        [&](const CMChunk& chunk)
        {
            if (chunk.GetMaskedID() != GenSub_ResourceHeader)
                return;
            const CMChunkResourceHeader header(chunk);
            if (header.GetRawResourceType() == type && (header.GetName() == name || header.GetName() == name + "[Hi]"))
                crc = header.GetCRC();
        });
    if (!crc)
    {
        const char* kind = type == kCMResourceType_Geometry ? "model " : type == kCMResourceType_Hierarchy ? "skeleton " : "";
        throw std::runtime_error(std::string("the package has no ") + kind + name);
    }
    return crc;
}

RZModelFiles::Report RZModelFiles::Rip(const PKPackage& source, uint32_t skeleton, const std::vector<uint32_t>& models,
                                       const fs::path& folder)
{
    if (source.isLittleEndian)
        throw std::runtime_error("only models of the Xbox 360 can be ripped");
    if (fs::exists(folder) && !fs::is_empty(folder))
        throw std::runtime_error(folder.u8string() + " is not empty. Nothing in it is written over");
    std::vector<fs::path> made; // the lowest first
    for (fs::path at = fs::absolute(folder); at.has_relative_path() && !fs::exists(at); at = at.parent_path())
        made.push_back(at);
    fs::create_directories(folder);
    Report report;
    try
    {
        RipInto(source, skeleton, models, folder, report);
    }
    catch (...)
    {
        // It was empty, so all in it is from here.
        std::error_code ignored;
        for (const auto& entry : fs::directory_iterator(folder, ignored))
            fs::remove_all(entry.path(), ignored);
        for (const fs::path& path : made)
            fs::remove(path, ignored);
        throw;
    }
    return report;
}

PKPackage RZModelFiles::Build(const fs::path& folder, uint32_t packageId, const std::string& name, Report* report)
{
    Report local;
    Report& out = report ? *report : local;
    Contents contents = ReadFolder(folder, out.notes);
    Library textures{Gen_TextureLibrary, 2, {}}, models{Gen_GeometryLibrary, 3, {}};
    std::set<uint32_t> known;
    const auto add = [&](Library& library, Resource& resource, const std::string& resourceName, bool isChanged)
    {
        if (!known.insert(HeaderOf(resource).GetCRC() ^ library.id).second)
            throw std::runtime_error(resourceName + " is there twice");
        if (isChanged)
            out.changed.push_back(resourceName);
        library.resources.push_back(std::move(resource));
    };
    for (TextureFile& texture : contents.textures)
    {
        out.textures.push_back(texture.name);
        add(textures, texture.resource, texture.name, texture.isChanged);
    }
    for (ModelFile& model : contents.models)
    {
        out.models.push_back(model.name);
        add(models, model.resource, model.name, model.isChanged);
    }
    // A material looks for its textures when it is loaded, so they come first.
    return BuildPackage(packageId, name, {std::move(textures), std::move(models)});
}
