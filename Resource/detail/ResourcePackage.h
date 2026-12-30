#pragma once
#include "../../Package/CMChunk.h"
#include "../../Package/PKPackage.h"
#include <optional>
#include <string>
#include <vector>

namespace pkzlib::package_detail
{
struct Resource
{
    CMChunk record;                 // GenSub_Resource
    std::optional<CMChunk> buffers; // Gen_PostLoadData, with the same header
};
struct Library
{
    uint32_t id = 0;
    uint16_t version = 0;
    std::vector<Resource> resources;
};

CMChunk WithHeader(const CMChunk& chunk, uint32_t crc, const std::string& name, uint64_t offset);

PKPackage BuildPackage(uint32_t id, const std::string& name, std::vector<Library> libraries);
} // namespace pkzlib::package_detail
