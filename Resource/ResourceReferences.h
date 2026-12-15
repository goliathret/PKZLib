#pragma once

#include "../Package/CMChunk.h"

struct ResourceReference
{
    uint32_t type, crc;

    uint64_t Key() const { return (uint64_t(type) << 32) | crc; }
};

inline std::vector<ResourceReference> ReadResourceReferences(const CMChunk& chunk)
{
    constexpr size_t entrySize = 2 * sizeof(uint32_t);
    if (chunk.GetMaskedID() != GenSub_RefResourceArray || chunk.version != 1)
        throw std::runtime_error("Unsupported resource reference table version.");
    if (!chunk.children.empty() || chunk.data.size() % entrySize)
        throw std::runtime_error("Invalid resource reference table.");
    std::vector<ResourceReference> references;
    references.reserve(chunk.data.size() / entrySize);
    for (size_t at = 0; at < chunk.data.size();)
        references.push_back({chunk.Read<uint32_t>(at), chunk.Read<uint32_t>(at)});
    return references;
}
