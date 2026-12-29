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
    PKPackage package;
    package.insert(PKChunkBuilders::PackageRoot(id, name));
    for (Library& library : libraries)
    {
        if (library.resources.empty())
            continue;
        package.last().insert(PKChunkBuilders::EmptyLibrary(library.id, library.version));
        for (Resource& resource : library.resources)
        {
            CMChunk& record = package.last().last().insert(std::move(resource.record));
            if (resource.buffers)
                record.insert(std::move(*resource.buffers));
        }
    }
    PKChunkBuilders::Link(package);
    return package;
}
} // namespace pkzlib::package_detail
