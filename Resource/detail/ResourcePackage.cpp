#include "ResourcePackage.h"
#include "../../Package/PKChunkBuilders.h"
#include "../ResourceHeader.h"
#include <stdexcept>

namespace pkzlib::package_detail
{
CMChunk WithHeader(const CMChunk& chunk, uint32_t crc, const std::string& name, uint64_t offset)
{
    CMChunk copy = chunk;
    CMChunk* header = copy.FindChild(GenSub_ResourceHeader);
    if (!header)
        throw std::runtime_error("a resource has no header");
    const CMChunkResourceHeader old(*header);
    *header = CMChunkResourceHeader::Build(crc, old.GetRawResourceType(), old.GetLanguageMask(), old.GetQualityLevel(),
                                           offset, old.GetPostLoadDataCRC(), name, header->isLittleEndian,
                                           old.bWideOffset, header->version);
    return copy;
}

PKPackage BuildPackage(uint32_t id, const std::string& name, std::vector<Library> libraries)
{
    CMChunk root = PKChunkBuilders::Root();
    root.AddChild(PKChunkBuilders::PackageHeader(id, name));
    root.AddChild(PKChunkBuilders::Languages({1, 2, 5, 3, 4}));
    root.AddChild(PKChunkBuilders::ExportContext("HiRez", "Xbox360", "WorldWide"));
    root.AddChild(PKChunkBuilders::LodDistances(0, 3, 6, 18));

    // The places of the buffers are part of the records, but do not change their size. So they are filled in last.
    struct Place
    {
        size_t library, record;
        CMChunk* buffers;
    };
    std::vector<Place> places;
    for (Library& entry : libraries)
    {
        if (entry.resources.empty())
            continue;
        const size_t at = root.children.size();
        CMChunk& library = root.AddChild(CMChunk::Container(entry.id, entry.version));
        library.AddChild(CMChunk::Leaf(GenSub_Info, 1, {}))
            .Append<uint32_t>(static_cast<uint32_t>(entry.resources.size()));
        for (Resource& resource : entry.resources)
        {
            if (resource.buffers)
                places.push_back({at, library.children.size(), &*resource.buffers});
            library.AddChild(std::move(resource.record));
        }
    }
    uint64_t offset = root.SerializedSize();
    for (const Place& place : places)
    {
        CMChunk& record = root.children[place.library].children[place.record];
        const CMChunkResourceHeader header(*record.FindChild(GenSub_ResourceHeader));
        record = WithHeader(record, header.GetCRC(), header.GetName(), offset);
        *place.buffers = WithHeader(*place.buffers, header.GetCRC(), header.GetName(), offset);
        offset += place.buffers->SerializedSize();
    }
    if (offset > UINT32_MAX)
        throw std::runtime_error("the package gets too large");
    for (const Place& place : places)
        root.AddChild(std::move(*place.buffers));
    PKPackage package;
    package.insert(std::move(root));
    package.ComputeLengths();
    return package;
}
} // namespace pkzlib::package_detail
