#pragma once

#include <algorithm>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "../BaseUtils/BUCRC.h"
#include "PKPackage.h"

class PKModPack
{
public:
    static constexpr uint16_t kVersion = 1;

    struct File
    {
        std::string path;
        const CMChunk* chunk = nullptr;
        bool intact = false;
    };

    static std::optional<PKModPack> Read(const PKPackage& package)
    {
        if (package.rootChunks.empty() || package.isLittleEndian)
            return std::nullopt;
        const CMChunk& root = package.rootChunks.front();
        if (root.GetMaskedID() != Mod_Pack || root.GetVersion() != kVersion)
            return std::nullopt;
        const CMChunk* index = root.FindChild(Mod_Index);
        if (!index)
            throw std::runtime_error("PKModPack: the pack has no index");

        std::unordered_map<uint64_t, const CMChunk*> chunks;
        for (const CMChunk* chunk : root.FindChildren(Mod_File))
            chunks[chunk->offset + chunk->HeaderSize()] = chunk;

        PKModPack pack;
        size_t offset = 0;
        const uint32_t count = index->Read<uint32_t>(offset);
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint32_t crc = index->Read<uint32_t>(offset);
            const uint32_t place = index->Read<uint32_t>(offset);
            const uint32_t size = index->Read<uint32_t>(offset);
            const uint16_t length = index->Read<uint16_t>(offset);
            if (length > index->data.size() - offset)
                throw std::runtime_error("PKModPack: the index is truncated");
            File file;
            file.path.assign(index->data.begin() + std::ptrdiff_t(offset),
                             index->data.begin() + std::ptrdiff_t(offset + length));
            offset += length;
            const auto chunk = chunks.find(place);
            if (chunk != chunks.end() && chunk->second->data.size() == size)
            {
                file.chunk = chunk->second;
                file.intact = BUCRC().GenerateRaw(file.chunk->data.data(), size) == crc;
            }
            if (file.chunk)
                pack.positions[file.chunk] = pack.files.size();
            pack.files.push_back(std::move(file));
        }
        return pack;
    }

    const std::vector<File>& Files() const { return files; }

    const File* Find(const CMChunk* chunk) const
    {
        const auto position = positions.find(chunk);
        return position == positions.end() ? nullptr : &files[position->second];
    }

    static bool IsUtf8(std::string_view text)
    {
        for (size_t i = 0; i < text.size();)
        {
            const uint8_t first = uint8_t(text[i]);
            const size_t more = first < 0x80 ? 0 : first >> 5 == 6 ? 1 : first >> 4 == 14 ? 2 : first >> 3 == 30 ? 3 : 4;
            if (more == 4 || i + more >= text.size())
                return false;
            uint32_t letter = more ? first & (0x3Fu >> more) : first;
            for (size_t k = 1; k <= more; ++k)
            {
                const uint8_t next = uint8_t(text[i + k]);
                if (next >> 6 != 2)
                    return false;
                letter = letter << 6 | (next & 0x3F);
            }
            constexpr uint32_t kMinCodePoint[] = {0, 0x80, 0x800, 0x10000};
            if (letter < kMinCodePoint[more] || letter > 0x10FFFF || (letter >= 0xD800 && letter < 0xE000))
                return false;
            i += more + 1;
        }
        return true;
    }

    static bool IsSafePath(std::string_view path)
    {
        constexpr size_t kMaxPathLength = 240;
        if (path.empty() || path.size() > kMaxPathLength || path.back() == '/' || !IsUtf8(path))
            return false;
        while (!path.empty())
        {
            const std::string_view part = path.substr(0, path.find('/'));
            if (part.empty() || part.back() == '.' || part.back() == ' ' ||
                part.find_first_of("\\:*?\"<>|") != std::string_view::npos ||
                std::any_of(part.begin(), part.end(), [](char letter) { return uint8_t(letter) < 32; }))
                return false;
            path.remove_prefix(std::min(part.size() + 1, path.size()));
        }
        return true;
    }

private:
    std::vector<File> files;
    std::unordered_map<const CMChunk*, size_t> positions;
};
