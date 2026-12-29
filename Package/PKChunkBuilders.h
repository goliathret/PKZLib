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

    // The first chunk of a package for the Xbox 360, with what the game wants to know about it. Libraries go into it.
    inline CMChunk PackageRoot(uint32_t packageId, const std::string& name)
    {
        CMChunk root = PKChunkBuilders::Root();
        root.insert(PackageHeader(packageId, name));
        root.insert(Languages({1, 2, 5, 3, 4}));
        root.insert(ExportContext("HiRez", "Xbox360", "WorldWide"));
        root.insert(LodDistances(0, 3, 6, 18));
        return root;
    }

    inline CMChunk& HeaderOf(CMChunk& resource)
    {
        CMChunk* header = resource.FindChild(GenSub_ResourceHeader);
        if (!header)
            throw std::runtime_error("a resource has no header");
        return *header;
    }

    // Some have none, such as fonts.
    inline bool HasData(const CMChunkResourceHeader& header)
    {
        return header.GetDataOffset() && header.GetDataOffset() != UINT32_MAX;
    }

    // The record of a resource, or nothing.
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

    // A resource as one chunk, with its data inside. So insert() can put it into a library of another package.
    inline CMChunk Take(const PKPackage& package, const CMChunk& record)
    {
        CMChunk resource = record;
        const CMChunkResourceHeader header(HeaderOf(resource));
        if (!HasData(header))
            return resource;
        const CMChunk* data = package.FindRootAtOffset(header.GetDataOffset());
        const CMChunk* owner = data && data->GetMaskedID() == Gen_PostLoadData ? data->FindChild(GenSub_ResourceHeader)
                                                                               : nullptr;
        if (!owner || CMChunkResourceHeader(*owner).GetCRC() != header.GetCRC())
            throw std::runtime_error("the package has no data for " + header.GetName());
        resource.insert(*data);
        CMChunkResourceHeader::SetDataOffset(HeaderOf(resource), 0);
        CMChunkResourceHeader::SetDataOffset(HeaderOf(resource.last()), 0);
        return resource;
    }

    // By its type, such as kCMResourceType_Texture, and its name. The [Hi] behind most names can be left out. For those
    // whose name is not known, the CRC does it too: "0x17CE8E22".
    inline CMChunk Take(const PKPackage& package, uint32_t type, const std::string& name)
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
        return Take(package, *record);
    }

    // The last step after insert(). A new resource brings its data (Gen_PostLoadData) along as a child. This puts all
    // data behind the libraries, where the game wants it, and fills in where it is and how many resources there are.
    // Data that no resource has any more goes away.
    inline void Link(PKPackage& package)
    {
        if (package.rootChunks.size() != 1 || package.last().GetMaskedID() != ::Root)
            throw std::runtime_error("a package needs one Root chunk with everything in it");
        CMChunk& root = package.last();
        if (root.SerializedSize() > UINT32_MAX)
            throw std::runtime_error("the package gets too large");

        // All of it is looked at before anything moves, so a package with a mistake stays as it was.
        const auto nameOf = [](CMChunk& resource) { return CMChunkResourceHeader(HeaderOf(resource)).GetName(); };
        std::unordered_map<uint64_t, CMChunk*> known; // the data that has a place already
        for (CMChunk& child : root.children)
        {
            const bool isData = child.GetMaskedID() == Gen_PostLoadData;
            if (CMChunk* lost = isData ? child.FindChild(GenSub_Resource) : &child;
                lost && lost->GetMaskedID() == GenSub_Resource)
                throw std::runtime_error(nameOf(*lost) + " is not in a library. In a package that was read, the last "
                                         "chunk is data, so look for the library with FindChild");
            if (isData)
                known[CMChunkResourceHeader(HeaderOf(child)).GetDataOffset()] = &child;
        }
        struct Part
        {
            CMChunk *record, *data;
            uint64_t place; // of the data until now
        };
        std::vector<Part> parts;
        for (CMChunk& library : root.children)
            for (CMChunk* record : library.FindChildren(GenSub_Resource))
            {
                const CMChunkResourceHeader header(HeaderOf(*record));
                if (header.isLittleEndian != package.isLittleEndian)
                    throw std::runtime_error(header.GetName() + " is of another system than the package");
                CMChunk* data = record->FindChild(Gen_PostLoadData);
                const uint64_t place = data ? UINT64_MAX : header.GetDataOffset();
                if (!data && HasData(header))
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
                    HeaderOf(*data); // says so if it has none
                    parts.push_back({record, data, place});
                }
            }

        // The game has the data in an order of its own. New data goes behind it.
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
            // Some libraries of the game have another number there. It stays, as long as nothing in them changes.
            CMChunk* info = library.FindChild(GenSub_Info);
            const auto count = static_cast<uint32_t>(library.FindChildren(GenSub_Resource).size());
            size_t at = 0;
            if (count && info && info->data.size() >= 4 &&
                (library.length != library.PayloadSize() || !info->Read<uint32_t>(at)))
                for (size_t i = 0; i < 4; ++i)
                    info->data[i] = static_cast<uint8_t>(count >> 8 * (info->isLittleEndian ? i : 3 - i));
            library.offset = offset;
            offset += library.SerializedSize();
        }
        for (size_t i = 0; i < data.size(); ++i)
        {
            data[i].offset = offset;
            CMChunkResourceHeader::SetDataOffset(HeaderOf(*parts[i].record), offset);
            CMChunkResourceHeader::SetDataOffset(HeaderOf(data[i]), offset);
            offset += data[i].SerializedSize();
        }
        std::move(data.begin(), data.end(), std::back_inserter(root.children));
        package.ComputeLengths();
    }
}
