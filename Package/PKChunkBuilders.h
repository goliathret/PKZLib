#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>
#include "../BaseUtils/BUCRC.h"
#include "../Resource/ResourceHeader.h"

#include "CMChunk.h"
#include "PKPackage.h"

namespace PKChunkBuilders
{

    inline CMChunk PackageHeader(uint32_t packageId, const std::string& buildInfo, const std::string& toolVersion = "",
                                 bool littleEndian = false, bool wideLength = false)
    {
        CMChunk c = CMChunk::Leaf(Gen_LevelHeader, 3, {}, wideLength);
        c.isLittleEndian = littleEndian;
        c.Append<uint32_t>(packageId);
        c.Append<uint16_t>(2);
        c.Append<uint16_t>(0);
        char a[128] = {};
        char b[128] = {};
        std::strncpy(a, buildInfo.c_str(), sizeof(a) - 1);
        std::strncpy(b, toolVersion.c_str(), sizeof(b) - 1);
        c.AppendBytes(a, sizeof(a));
        c.AppendBytes(b, sizeof(b));
        return c;
    }

    inline CMChunk Languages(const std::vector<uint32_t>& languages, bool littleEndian = false,
                             bool wideLength = false)
    {
        CMChunk c = CMChunk::Leaf(Gen_Languages, 1, {}, wideLength);
        c.isLittleEndian = littleEndian;
        for (uint32_t l : languages)
            c.Append<uint32_t>(l);
        return c;
    }

    inline CMChunk ExportContext(const std::string& quality, const std::string& platform, const std::string& region,
                                 bool littleEndian = false, bool wideLength = false)
    {
        CMChunk c = CMChunk::Leaf(Gen_ExportContext, 2, {}, wideLength);
        c.isLittleEndian = littleEndian;
        for (const std::string* s : { &quality, &platform, &region })
            c.AppendBytes(s->c_str(), s->size() + 1);
        return c;
    }

    inline CMChunk LodDistances(float d0, float d1, float d2, float d3, bool littleEndian = false,
                                bool wideLength = false)
    {
        CMChunk c = CMChunk::Leaf(Gen_LODDistances, 1, {}, wideLength);
        c.isLittleEndian = littleEndian;
        c.Append<float>(d0);
        c.Append<float>(d1);
        c.Append<float>(d2);
        c.Append<float>(d3);
        return c;
    }

    inline CMChunk EmptyLibrary(uint32_t libraryType, uint16_t version, bool littleEndian = false,
                                bool wideLength = false)
    {
        CMChunk lib = CMChunk::Container(libraryType, version, wideLength);
        lib.isLittleEndian = littleEndian;
        CMChunk info = CMChunk::Leaf(GenSub_Info, 1, {}, wideLength);
        info.isLittleEndian = littleEndian;
        info.Append<uint32_t>(0);
        lib.AddChild(std::move(info));
        return lib;
    }

    struct LibraryKind
    {
        uint32_t type;
        uint16_t version;
        bool isRequired;
    };

    inline constexpr LibraryKind kLibraries[] = {
        {Gen_StringTableLibrary, 4, true},    {Gen_TextureLibrary, 2, false},     {Gen_FontLibrary, 4, true},
        {Gen_TextStyleLibrary, 2, true},      {Gen_EnvironmentLibrary, 2, false}, {Gen_GeometryLibrary, 3, false},
        {Gen_HierarchyLibrary, 3, true},      {Gen_HAnimLibrary, 4, false},       {Gen_AudioSampleLibrary, 2, false},
        {Gen_AudioCategoryLibrary, 4, true},  {Gen_AudioRPCLibrary, 4, true},     {Gen_AudioSoundLibrary, 4, true},
        {Gen_AudioCueLibrary, 4, true},       {Gen_AudioReverbLibrary, 2, true},  {Gen_ParticleLibrary, 4, true},
        {Gen_HUDLibrary, 4, true},            {Gen_BinaryDataLibrary, 4, false},  {Gen_FoliageLibrary, 4, true},
        {Gen_CutSceneLibrary, 4, true},       {Gen_MotionTrailLibrary, 4, true},  {Gen_ParamBlockLibrary, 2, true},
        {Gen_AnimCueLibrary, 2, true},        {Gen_AnimTreeLibrary, 2, true},     {Gen_AnimationGraphLibrary, 2, true},
        {Gen_CurveLibrary, 1, true},          {Gen_ResourcesListLibrary, 1, true}, {Gen_LogicLibrary, 4, false},
        {Gen_GameObjLibrary, 4, true},
    };

    inline CMChunk EmptyLibrary(const LibraryKind& kind)
    {
        CMChunk library = EmptyLibrary(kind.type, kind.version);
        if (kind.type == Gen_FoliageLibrary)
            library.insert(CMChunk::Leaf(Foliage_LibraryHeader, 1, std::vector<uint8_t>(12)));
        return library;
    }

    inline CMChunk GameObjects(const std::vector<CMChunk>& objects)
    {
        if (objects.size() > UINT32_MAX)
            throw std::length_error("Too many game objects");
        CMChunk lib = CMChunk::Container(Gen_GameObjLibrary, 4);
        lib.children.reserve(objects.size() + 1);
        lib.insert(CMChunk::Leaf(GenSub_Info, 1, {})).Append<uint32_t>(static_cast<uint32_t>(objects.size()));
        std::unordered_set<uint32_t> ids;
        for (const CMChunk& obj : objects)
        {
            const CMChunk* header = obj.FindChild(GenSub_ResourceHeader);
            if (obj.GetMaskedID() != GenSub_Resource || obj.isLittleEndian || !header ||
                !obj.FindChild(GO_Header))
                throw std::invalid_argument("Expected an Xbox game object resource");
            if (!ids.insert(CMChunkResourceHeader(*header).GetCRC()).second)
                throw std::invalid_argument("Duplicate game object ID");
            lib.insert(obj);
        }
        return lib;
    }

    inline CMChunk Root(bool littleEndian = false, bool wideLength = false)
    {
        CMChunk root = CMChunk::Container(::Root, 1, wideLength);
        root.isLittleEndian = littleEndian;
        return root;
    }

    inline CMChunk PackageRoot(uint32_t packageId, const std::string& name, const std::string& tool = "")
    {
        CMChunk root = PKChunkBuilders::Root();
        root.insert(PackageHeader(packageId, name, tool));
        root.insert(Languages({1, 2, 5, 3, 4}));
        root.insert(ExportContext("HiRez", "Xbox360", "WorldWide"));
        root.insert(LodDistances(0, 3, 6, 18));
        for (const LibraryKind& kind : kLibraries)
            if (kind.isRequired)
                root.insert(EmptyLibrary(kind));
        return root;
    }

    inline CMChunk& Library(PKPackage& package, uint32_t type)
    {
        std::vector<CMChunk>& children = package.last().children;
        const auto placeOf = [](uint32_t wanted)
        {
            return std::find_if(std::begin(kLibraries), std::end(kLibraries),
                                [&](const LibraryKind& kind) { return kind.type == wanted; });
        };
        const LibraryKind* const kind = placeOf(type);
        if (kind == std::end(kLibraries) || package.isLittleEndian)
            throw std::runtime_error("the packages of the game have no such library");
        const auto found = std::find_if(children.begin(), children.end(),
                                        [&](const CMChunk& child) { return child.GetMaskedID() == type; });
        if (found != children.end())
            return *found;
        const auto after = std::find_if(children.begin(), children.end(), [&](const CMChunk& child)
        {
            const LibraryKind* const other = placeOf(child.GetMaskedID());
            return child.GetMaskedID() == Gen_PostLoadData || (other != std::end(kLibraries) && other > kind);
        });
        return *children.insert(after, EmptyLibrary(*kind));
    }

    inline CMChunk& HeaderOf(CMChunk& resource)
    {
        CMChunk* header = resource.FindChild(GenSub_ResourceHeader);
        if (!header)
            throw std::runtime_error("a resource has no header");
        return *header;
    }

    inline bool HasPostLoadData(const CMChunkResourceHeader& header)
    {
        return header.GetDataOffset() && header.GetDataOffset() != UINT32_MAX;
    }

    template <class Matches>
    const CMChunk* FindResource(const PKPackage& package, Matches&& matches)
    {
        const CMChunk* found = nullptr;
        for (const CMChunk& root : package.rootChunks)
            for (const CMChunk& library : root.children)
                for (const CMChunk* record : library.FindChildren(GenSub_Resource))
                {
                    const CMChunk* chunk = record->FindChild(GenSub_ResourceHeader);
                    if (!chunk || !matches(CMChunkResourceHeader(*chunk)))
                        continue;
                    if (found)
                        throw std::runtime_error(CMChunkResourceHeader(*chunk).GetName() + " is there more than once");
                    found = record;
                }
        return found;
    }

    inline std::vector<uint32_t> GetPreloaded(const CMChunk& library)
    {
        std::vector<uint32_t> crcs;
        if (const CMChunk* const list = library.FindChild(GenSub_LibPreloadList))
            for (size_t at = 0; at + 4 <= list->data.size();)
                crcs.push_back(list->Read<uint32_t>(at));
        return crcs;
    }

    inline void Preload(CMChunk& library, uint32_t crc)
    {
        if (!library.FindChild(GenSub_LibPreloadList))
            library.insert(CMChunk::Leaf(GenSub_LibPreloadList, 1, {}));
        library.FindChild(GenSub_LibPreloadList)->Append<uint32_t>(crc);
    }

    inline CMChunk AttachPostLoadData(CMChunk record, CMChunk data)
    {
        CMChunkResourceHeader::SetDataOffset(HeaderOf(record), 0);
        CMChunkResourceHeader::SetDataOffset(HeaderOf(data), 0);
        record.insert(std::move(data));
        return record;
    }

    inline const CMChunk* FindPostLoadData(const PKPackage& package, const CMChunkResourceHeader& header)
    {
        if (!HasPostLoadData(header))
            return nullptr;
        const CMChunk* data = package.FindRootAtOffset(header.GetDataOffset());
        const CMChunk* owner = data && data->GetMaskedID() == Gen_PostLoadData ? data->FindChild(GenSub_ResourceHeader)
                                                                               : nullptr;
        if (!owner || CMChunkResourceHeader(*owner).GetCRC() != header.GetCRC())
            throw std::runtime_error("the package has no data for " + header.GetName());
        return data;
    }

    inline CMChunk CopyResource(const PKPackage& package, const CMChunk& record)
    {
        CMChunk resource = record;
        const CMChunk* data = FindPostLoadData(package, CMChunkResourceHeader(HeaderOf(resource)));
        return data ? AttachPostLoadData(std::move(resource), *data) : resource;
    }

    inline CMChunk CopyResource(const PKPackage& package, uint32_t type, const std::string& name)
    {
        const bool isNumber = name.rfind("0x", 0) == 0;
        const uint32_t crc = isNumber ? static_cast<uint32_t>(std::strtoul(name.c_str(), nullptr, 16)) : 0;
        const CMChunk* record = FindResource(package, [&](const CMChunkResourceHeader& header)
        {
            return header.GetRawResourceType() == type &&
                   (isNumber ? header.GetCRC() == crc : header.GetName() == name || header.GetName() == name + "[Hi]");
        });
        if (!record)
            throw std::runtime_error("the package has no " + ToString(static_cast<CMResourceType>(type)) + " " + name);
        return CopyResource(package, *record);
    }

    inline uint64_t SetOffsets(CMChunk& chunk, uint64_t offset)
    {
        chunk.offset = offset;
        uint64_t at = offset + chunk.HeaderSize();
        for (CMChunk& child : chunk.children)
            at = SetOffsets(child, at);
        return chunk.hasChildren ? at : at + chunk.data.size();
    }

    inline void Link(PKPackage& package)
    {
        if (package.rootChunks.size() != 1 || package.last().GetMaskedID() != ::Root)
            throw std::runtime_error("a package needs one Root chunk with everything in it");
        CMChunk& root = package.last();
        if (root.SerializedSize() > UINT32_MAX)
            throw std::runtime_error("the package gets too large");
        if (root.FindChild(Gen_TextureHiMips))
            throw std::runtime_error("textures of The Amazing Spider-Man have parts outside of their data, so nothing in "
                                     "this package can move");

        const auto nameOf = [](CMChunk& resource) { return CMChunkResourceHeader(HeaderOf(resource)).GetName(); };
        struct Part
        {
            CMChunk *record, *data;
            uint64_t place;
        };
        const auto collect = [&]
        {
            std::unordered_map<uint64_t, CMChunk*> known;
            for (CMChunk& child : root.children)
            {
                const bool isData = child.GetMaskedID() == Gen_PostLoadData;
                if (CMChunk* lost = isData ? child.FindChild(GenSub_Resource) : &child;
                    lost && lost->GetMaskedID() == GenSub_Resource)
                    throw std::runtime_error(nameOf(*lost) + " is not in a library. In a package that was read, the last "
                                             "chunk is data, so ask Library() for it");
                if (isData)
                    known[CMChunkResourceHeader(HeaderOf(child)).GetDataOffset()] = &child;
            }
            std::vector<Part> parts;
            for (CMChunk& library : root.children)
                for (CMChunk* record : library.FindChildren(GenSub_Resource))
                {
                    const CMChunkResourceHeader header(HeaderOf(*record));
                    if (header.isLittleEndian != package.isLittleEndian)
                        throw std::runtime_error(header.GetName() + " is of another system than the package");
                    CMChunk* data = record->FindChild(Gen_PostLoadData);
                    const uint64_t place = data ? UINT64_MAX : header.GetDataOffset();
                    if (!data && HasPostLoadData(header))
                    {
                        const auto found = known.find(place);
                        if (found != known.end())
                            data = found->second;
                        known.erase(place);
                        if (!data || CMChunkResourceHeader(HeaderOf(*data)).GetCRC() != header.GetCRC())
                            throw std::runtime_error("the package has no data for " + header.GetName());
                    }
                    if (data)
                    {
                        HeaderOf(*data);
                        parts.push_back({record, data, place});
                    }
                }
            return parts;
        };

        collect();
        for (CMChunk& library : root.children)
            if (const CMChunk* const list = library.FindChild(GenSub_LibPreloadList))
            {
                const auto at = library.children.begin() + (list - library.children.data());
                std::rotate(at, at + 1, library.children.end());
            }
        std::vector<Part> parts = collect();

        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b) { return a.place < b.place; });
        std::vector<CMChunk> data;
        data.reserve(parts.size());
        for (const Part& part : parts)
        {
            data.push_back(std::move(*part.data));
            std::vector<CMChunk>& children = part.record->children;
            if (const CMChunk* inside = part.record->FindChild(Gen_PostLoadData))
                children.erase(children.begin() + (inside - children.data()));
        }
        root.children.erase(std::remove_if(root.children.begin(), root.children.end(), [](const CMChunk& child)
                                           { return child.GetMaskedID() == Gen_PostLoadData; }), root.children.end());

        uint64_t offset = root.HeaderSize();
        for (CMChunk& library : root.children)
        {
            CMChunk* info = library.FindChild(GenSub_Info);
            const auto count = static_cast<uint32_t>(library.FindChildren(GenSub_Resource).size());
            size_t at = 0;
            if (count && info && info->data.size() >= 4 &&
                (library.length != library.PayloadSize() || !info->Read<uint32_t>(at)))
                for (size_t i = 0; i < 4; ++i)
                    info->data[i] = static_cast<uint8_t>(count >> 8 * (info->isLittleEndian ? i : 3 - i));
            offset = SetOffsets(library, offset);
        }
        for (size_t i = 0; i < data.size(); ++i)
        {
            CMChunkResourceHeader::SetDataOffset(HeaderOf(*parts[i].record), offset);
            CMChunkResourceHeader::SetDataOffset(HeaderOf(data[i]), offset);
            offset = SetOffsets(data[i], offset);
        }
        std::move(data.begin(), data.end(), std::back_inserter(root.children));
        package.ComputeLengths();
    }

    inline uint32_t SumPostLoadDataCRCs(const CMChunk& data)
    {
        uint32_t sum = 0;
        const auto add = [&](const CMChunk& chunk)
        {
            if (!chunk.hasChildren && !chunk.data.empty())
                sum += BUCRC().GenerateRaw(chunk.data.data(), chunk.data.size());
        };
        for (const CMChunk& child : data.children)
            if (child.GetMaskedID() != GenSub_ResourceHeader)
            {
                add(child);
                child.ForEachDescendant(add);
            }
        return sum;
    }

    inline uint32_t DataChecksum(const CMChunk& data)
    {
        uint32_t sum = SumPostLoadDataCRCs(data);
        if (!data.isLittleEndian)
            CMChunk::ByteSwap(&sum, sizeof(sum));
        return sum;
    }

    inline void Replace(PKPackage& package, const CMChunk& old, CMChunk chunk)
    {
        if (old.GetMaskedID() != chunk.GetMaskedID())
            throw std::runtime_error(ToString(chunk.GetIDToEnum()) + " can't take the place of " +
                                     ToString(old.GetIDToEnum()));
        CMChunk* place = nullptr;
        CMChunk* owner = nullptr;
        const auto find = [&](CMChunk& in, CMChunk* parent, const auto& self) -> void
        {
            if (in.GetMaskedID() == GenSub_Resource || in.GetMaskedID() == Gen_PostLoadData)
                parent = &in;
            if (&in == &old)
            {
                place = &in;
                owner = parent;
            }
            for (size_t i = 0; i < in.children.size() && !place; ++i)
                self(in.children[i], parent, self);
        };
        for (CMChunk& root : package.rootChunks)
            find(root, nullptr, find);
        if (!owner || (place == owner && owner->GetMaskedID() == Gen_PostLoadData) ||
            place->GetMaskedID() == GenSub_ResourceHeader)
            throw std::runtime_error("only a resource or a part of one can get another chunk");

        CMChunk *record = owner, *data = nullptr;
        if (owner->GetMaskedID() == Gen_PostLoadData)
        {
            const uint64_t offset = CMChunkResourceHeader(HeaderOf(*owner)).GetDataOffset();
            record = const_cast<CMChunk*>(FindResource(package, [&](const CMChunkResourceHeader& other)
                                                       { return other.GetDataOffset() == offset; }));
            if (!record)
                throw std::runtime_error("this data belongs to no resource");
        }
        const CMChunkResourceHeader before(HeaderOf(*record));
        data = const_cast<CMChunk*>(FindPostLoadData(package, before));
        if (owner->GetMaskedID() == Gen_PostLoadData && owner != data)
            throw std::runtime_error("the package has no data for " + before.GetName());
        if (chunk.isLittleEndian != place->isLittleEndian)
            throw std::runtime_error("the chunk is of another system than the package");

        std::vector<std::pair<CMChunk*, CMChunk>> changes;
        const auto swapAll = [&]
        {
            for (auto& [where, what] : changes)
                std::swap(*where, what);
        };
        const auto newSum = [&, old = data ? SumPostLoadDataCRCs(*data) : 0](const CMChunk& now)
        {
            uint32_t oldSwapped = old, sum = SumPostLoadDataCRCs(now), swapped = sum;
            CMChunk::ByteSwap(&oldSwapped, sizeof(old));
            CMChunk::ByteSwap(&swapped, sizeof(sum));
            const uint32_t stored = before.GetPostLoadDataCRC();
            return stored == oldSwapped ? swapped : stored == old ? sum : stored;
        };
        CMChunk header = HeaderOf(*record);

        if (place == record)
        {
            const CMChunkResourceHeader after(HeaderOf(chunk));
            if (before.GetRawResourceType() != after.GetRawResourceType())
                throw std::runtime_error(after.GetName() + " is another kind of resource than " + before.GetName());
            if (after.isLittleEndian != before.isLittleEndian)
                throw std::runtime_error("the chunk is of another system than the package");
            CMChunk* const own = chunk.FindChild(Gen_PostLoadData);
            if (!own != !data)
                throw std::runtime_error("the chunk of " + after.GetName() + (own ? " has data in it, and " : " has no data in it, but ") +
                                         before.GetName() + (own ? " has none" : " has some"));
            if (own)
            {
                CMChunkResourceHeader::SetPostLoadDataCRC(header, newSum(*own));
                HeaderOf(*own) = header;
                HeaderOf(chunk) = header;
                changes.emplace_back(data, std::move(*own));
                chunk.children.erase(chunk.children.begin() + (own - chunk.children.data()));
            }
            else
                HeaderOf(chunk) = header;
        }
        else
        {
            const size_t size = chunk.data.size();
            if (!chunk.hasChildren)
                chunk.SetData([&] { chunk.data.resize((size + 3) / 4 * 4); return chunk.data; }());
            if (CMChunk* const info = place->GetMaskedID() == BinaryData_Data
                                          ? const_cast<CMChunk*>(record->FindDescendant(BinaryData_Info)) : nullptr;
                info && info->data.size() >= 4)
            {
                CMChunk count = *info;
                for (size_t i = 0; i < 4; ++i)
                    count.data[i] = static_cast<uint8_t>(size >> 8 * (count.isLittleEndian ? i : 3 - i));
                changes.emplace_back(info, std::move(count));
            }
        }
        changes.emplace_back(place, std::move(chunk));
        swapAll();
        if (place != record && owner == data)
        {
            CMChunkResourceHeader::SetPostLoadDataCRC(header, newSum(*data));
            for (CMChunk* const half : {record, data})
            {
                changes.emplace_back(&HeaderOf(*half), header);
                std::swap(*changes.back().first, changes.back().second);
            }
        }
        try
        {
            Link(package);
        }
        catch (const std::exception&)
        {
            swapAll();
            throw;
        }
    }
}
