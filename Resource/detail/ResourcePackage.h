#pragma once
#include "../../Package/CMChunk.h"
#include "../../Package/PKPackage.h"
#include <optional>
#include <string>
#include <vector>

// Makes a package of resources that are there as chunks already.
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

// The same resource under another name and at another place. All else in the header stays.
CMChunk WithHeader(const CMChunk& chunk, uint32_t crc, const std::string& name, uint64_t offset);

// Fills in where the buffers of each resource are. Libraries without resources are left out.
PKPackage BuildPackage(uint32_t id, const std::string& name, std::vector<Library> libraries);
} // namespace pkzlib::package_detail
