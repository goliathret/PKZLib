#pragma once

#include "ResourceHeader.h"
#include "ResourceReferences.h"
#include <unordered_map>

struct ResourceLocation
{
    const PKPackage* package = nullptr;
    const CMChunk* chunk = nullptr;
    const CMChunk* header = nullptr;

    explicit operator bool() const { return chunk != nullptr; }
};

using ResourceLocations = std::unordered_map<uint64_t, ResourceLocation>;

ResourceLocations ResolveResources(const PKPackage& primary, const std::vector<const PKPackage*>& dependencies,
                                   const std::vector<ResourceReference>& references,
                                   const CMChunkResourceHeader* variant);
