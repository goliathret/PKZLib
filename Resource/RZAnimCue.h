#pragma once

#include "ResourceReferences.h"
#include "ResourceTypes.h"
#include <cmath>
#include <iterator>

struct RZAnimCueEntry
{
    uint32_t crc, kind;
    float weight;
    uint32_t extra;

    ResourceReference Reference() const
    {
        constexpr uint32_t types[]{0, kCMResourceType_HAnim, kCMResourceType_AnimTree, kCMResourceType_HAnimProc};
        return {kind < std::size(types) ? types[kind] : 0, crc};
    }
};

inline std::vector<RZAnimCueEntry> ReadAnimCue(const CMChunk& chunk)
{
    constexpr size_t entrySize = 16;
    if (chunk.GetMaskedID() != Anim_Cue || chunk.version != 3)
        throw std::runtime_error("Unsupported animation cue version.");
    if (chunk.data.size() < sizeof(uint32_t))
        throw std::runtime_error("Animation cue has no entry count.");
    size_t at = 0;
    const uint32_t count = chunk.Read<uint32_t>(at);
    const size_t bytes = chunk.data.size() - at;
    if (bytes % entrySize || bytes / entrySize != count)
        throw std::runtime_error("Animation cue entry count does not match its table.");
    std::vector<RZAnimCueEntry> entries;
    entries.reserve(count);
    for (uint32_t i = 0; i < count; ++i)
    {
        RZAnimCueEntry entry{chunk.Read<uint32_t>(at), chunk.Read<uint32_t>(at),
                             chunk.Read<float>(at), chunk.Read<uint32_t>(at)};
        if (!std::isfinite(entry.weight))
            throw std::runtime_error("Animation cue has a non-finite weight.");
        entries.push_back(entry);
    }
    return entries;
}
