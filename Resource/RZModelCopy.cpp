#include "RZModelCopy.h"
#include "../BaseUtils/BUCRC.h"
#include "../Geo/MaterialInfo.h"
#include "ResourceReferences.h"
#include "detail/ResourcePackage.h"
#include <algorithm>
#include <map>
#include <set>

using namespace pkzlib::package_detail;

namespace
{
constexpr size_t kSubModelSize = 80, kSubModelCRC = 64;

// The order in which the game needs them: a material looks for its textures only once, when it is loaded.
struct LibraryType
{
    uint32_t type, id;
    uint16_t version;
};
constexpr LibraryType kLibraries[] = {
    {kCMResourceType_Texture, Gen_TextureLibrary, 2},
    {kCMResourceType_Geometry, Gen_GeometryLibrary, 3},
    {kCMResourceType_Hierarchy, Gen_HierarchyLibrary, 3},
};

using Key = std::pair<uint32_t, uint32_t>; // type and CRC
// A CRC can stand there more than once, for different languages.
using Records = std::map<Key, std::vector<const CMChunk*>>;

uint32_t Word(const CMChunk& chunk, size_t at)
{
    return chunk.Read<uint32_t>(at);
}

Records Collect(const PKPackage& package)
{
    Records records;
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
                if (const CMChunk* chunk = record->FindChild(GenSub_ResourceHeader))
                {
                    const CMChunkResourceHeader header(*chunk);
                    records[{header.GetRawResourceType(), header.GetCRC()}].push_back(record);
                }
            }
        }
    }
    return records;
}

const CMChunk& Geometry(const CMChunk& record)
{
    const CMChunk* geometry = record.FindChild(Geo_Geometry);
    if (!geometry || geometry->version != 3)
        throw std::runtime_error("this is no model of Edge of Time for the Xbox 360");
    return *geometry;
}

std::set<uint32_t> TextureCRCs(const CMChunk& record)
{
    std::set<uint32_t> crcs;
    for (const CMChunk* material : Geometry(record).FindChildren(Geo_Material))
    {
        const CMChunk* info = material->FindChild(Geo_MaterialInfo);
        if (!info)
            throw std::runtime_error("a material has no data");
        for (const auto& sampler : CMChunkMaterialInfo::Parse(*info).samplers)
        {
            if (sampler.crc) // without one, the game puts a texture in
                crcs.insert(sampler.crc);
        }
    }
    return crcs;
}

std::vector<uint32_t> PartCRCs(const CMChunk& record)
{
    std::vector<uint32_t> crcs;
    if (const CMChunk* parts = Geometry(record).FindChild(Geo_SubModels))
    {
        const size_t count = Word(*parts, 0);
        if (parts->data.size() != sizeof(uint32_t) + count * kSubModelSize)
            throw std::runtime_error("the table of parts has a wrong size");
        for (size_t i = 0; i < count; ++i)
            crcs.push_back(Word(*parts, sizeof(uint32_t) + i * kSubModelSize + kSubModelCRC));
    }
    return crcs;
}

bool HasPostLoad(const CMChunkResourceHeader& header)
{
    return header.GetDataOffset() && header.GetDataOffset() != UINT32_MAX;
}
}

std::vector<RZModelCopy::Model> RZModelCopy::List(const PKPackage& package)
{
    const Records records = Collect(package);
    std::vector<Model> models;
    for (const auto& [key, found] : records)
    {
        if (key.first != kCMResourceType_Geometry)
            continue;
        const CMChunk& record = *found.front();
        const CMChunkResourceHeader header(*record.FindChild(GenSub_ResourceHeader));
        Model model;
        model.crc = header.GetCRC();
        model.languageMask = header.GetLanguageMask();
        model.name = header.GetName();
        for (const CMChunk& child : Geometry(record).children)
        {
            model.materials += child.GetMaskedID() == Geo_Material;
            if (child.GetMaskedID() != Geo_GeomLOD)
                continue;
            for (const CMChunk* mesh : child.FindChildren(Geo_GeomMesh))
            {
                // Behind the 48 bytes of a mesh stand the bones that its vertices count from.
                for (size_t at = 48; at < mesh->data.size(); at += sizeof(uint32_t))
                    model.bones = std::max(model.bones, Word(*mesh, at) + 1);
                if (!model.lods)
                {
                    ++model.meshes;
                    model.vertices += Word(*mesh, 16);
                    model.indices += Word(*mesh, 24);
                }
            }
            ++model.lods;
        }
        model.parts = PartCRCs(record);
        for (const uint32_t crc : TextureCRCs(record))
        {
            const auto texture = records.find({kCMResourceType_Texture, crc});
            std::string name;
            if (texture != records.end())
                name = CMChunkResourceHeader(*texture->second.front()->FindChild(GenSub_ResourceHeader)).GetName();
            model.textures.push_back({kCMResourceType_Texture, crc, name});
        }
        models.push_back(std::move(model));
    }
    return models;
}

RZModelCopy::Result RZModelCopy::Copy(const PKPackage& source, uint32_t crc, const Options& options)
{
    if (source.isLittleEndian)
        throw std::runtime_error("only models of the Xbox 360 can be copied");
    if (options.name.empty() || options.name.size() >= CMChunkResourceHeader::kNameSize)
        throw std::runtime_error("the new name needs 1 to 63 letters");
    const Records records = Collect(source);
    std::vector<Records> parents;
    for (const PKPackage* parent : options.parents)
        parents.push_back(Collect(*parent));

    Result result;
    result.crc = BUCRC().Generate(options.name);
    const Key wanted{kCMResourceType_Geometry, crc}, renamed{kCMResourceType_Geometry, result.crc};
    if (!records.count(wanted))
        throw std::runtime_error("the package does not have this model");
    const auto isTaken = [&](const Records& all) { return all.count(renamed) != 0; };
    if (isTaken(records) || std::any_of(parents.begin(), parents.end(), isTaken))
        throw std::runtime_error("a model with the name " + options.name + " is there already");

    // Everything that the model needs, the model first.
    std::vector<Key> open{wanted};
    std::set<Key> seen{wanted};
    std::map<uint32_t, std::vector<const CMChunk*>> taken;
    const auto need = [&](uint32_t type, uint32_t id)
    {
        if (id && id != UINT32_MAX && seen.insert({type, id}).second)
            open.push_back({type, id});
    };
    for (size_t i = 0; i < open.size(); ++i)
    {
        const Key key = open[i];
        const auto found = records.find(key);
        Item item{key.first, key.second, ""};
        if (found != records.end())
            item.name = CMChunkResourceHeader(*found->second.front()->FindChild(GenSub_ResourceHeader)).GetName();
        const auto has = [&](const Records& all) { return all.count(key) != 0; };
        if (key != wanted && std::any_of(parents.begin(), parents.end(), has))
        {
            result.inParents.push_back(item);
            continue;
        }
        const auto library = std::find_if(std::begin(kLibraries), std::end(kLibraries),
                                          [&](const LibraryType& entry) { return entry.type == key.first; });
        if (found == records.end() || library == std::end(kLibraries))
        {
            result.missing.push_back(item);
            continue;
        }
        result.copied.push_back(item);
        for (const CMChunk* record : found->second)
        {
            taken[key.first].push_back(record);
            if (const CMChunk* table = record->FindChild(GenSub_RefResourceArray))
            {
                for (const ResourceReference& reference : ReadResourceReferences(*table))
                    need(reference.type, reference.crc);
            }
            const CMChunk* texture = record->FindChild(Texture);
            if (texture && (!texture->children.empty() || !texture->data.empty())) // later games have a second offset there
                throw std::runtime_error("textures in two parts are not supported");
            if (key.first != kCMResourceType_Geometry)
                continue;
            for (const uint32_t texture : TextureCRCs(*record))
                need(kCMResourceType_Texture, texture);
            for (const uint32_t part : PartCRCs(*record))
                need(kCMResourceType_Geometry, part);
            if (options.withSkeleton && records.count({kCMResourceType_Hierarchy, key.second}))
                need(kCMResourceType_Hierarchy, key.second);
        }
    }

    std::vector<Library> libraries;
    for (const LibraryType& entry : kLibraries)
    {
        Library& library = libraries.emplace_back(Library{entry.id, entry.version, {}});
        for (const CMChunk* record : taken[entry.type])
        {
            const CMChunkResourceHeader header(*record->FindChild(GenSub_ResourceHeader));
            const bool isModel = Key{header.GetRawResourceType(), header.GetCRC()} == wanted;
            const uint32_t newCRC = isModel ? result.crc : header.GetCRC();
            const std::string name = isModel ? options.name : header.GetName();
            Resource& resource = library.resources.emplace_back();
            resource.record = WithHeader(*record, newCRC, name, header.GetDataOffset());
            if (!HasPostLoad(header))
                continue;
            const CMChunk* buffer = source.FindRootAtOffset(header.GetDataOffset());
            const CMChunk* owner = buffer && buffer->GetMaskedID() == Gen_PostLoadData
                                       ? buffer->FindChild(GenSub_ResourceHeader) : nullptr;
            if (!owner || CMChunkResourceHeader(*owner).GetCRC() != header.GetCRC())
                throw std::runtime_error("the package has no data for " + header.GetName());
            resource.buffers = WithHeader(*buffer, newCRC, name, 0);
        }
    }
    result.package = BuildPackage(options.packageId, options.name, std::move(libraries));
    return result;
}
