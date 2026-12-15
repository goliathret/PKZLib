#include "ResourceLookup.h"
#include <unordered_set>

ResourceLocations ResolveResources(const PKPackage& primary, const std::vector<const PKPackage*>& dependencies,
                                   const std::vector<ResourceReference>& references,
                                   const CMChunkResourceHeader* variant)
{
    ResourceLocations result;
    for (const auto& reference : references)
        if (reference.crc && reference.crc != UINT32_MAX)
            result.try_emplace(reference.Key());
    size_t remaining = result.size();
    const auto find = [&](const PKPackage& package) {
        if (!remaining)
            return;
        std::unordered_map<uint64_t, int> ranks;
        const size_t unresolved = remaining;
        size_t exact = 0;
        package.FindChunkIf([&](const CMChunk& chunk) {
            const auto* raw = chunk.GetMaskedID() == GenSub_Resource ? chunk.FindChild(GenSub_ResourceHeader) : nullptr;
            if (!raw || raw->data.size() < CMChunkResourceHeader::kSize32)
                return false;
            size_t at = 0;
            const uint32_t crc = raw->Read<uint32_t>(at);
            const uint32_t type = raw->Read<uint32_t>(at);
            const uint64_t key = ResourceReference{type, crc}.Key();
            auto slot = result.find(key);
            if (slot == result.end() || (slot->second && slot->second.package != &package))
                return false;
            const CMChunkResourceHeader header(*raw);
            int rank = 1;
            if (!variant)
                rank = 3;
            else if (header.GetQualityLevel() == variant->GetQualityLevel())
            {
                if (header.GetLanguageMask() == variant->GetLanguageMask())
                    rank = 3;
                else if (header.GetLanguageMask() & variant->GetLanguageMask())
                    rank = 2;
            }
            int& previous = ranks[key];
            if (rank > previous)
            {
                if (previous == 0)
                    --remaining;
                if (rank == 3)
                    ++exact;
                previous = rank;
                slot->second = {&package, &chunk, raw};
            }
            return exact == unresolved;
        });
    };
    find(primary);
    std::unordered_set<const PKPackage*> visited{&primary};
    for (const auto* package : dependencies)
        if (package && visited.insert(package).second && package->isLittleEndian == primary.isLittleEndian &&
            !package->rootChunks.empty() && !primary.rootChunks.empty() &&
            package->rootChunks.front().HasWideLength() == primary.rootChunks.front().HasWideLength())
            find(*package);
    return result;
}
