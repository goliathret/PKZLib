#pragma once

#include "../Package/PKModPack.h"
#include <string>
#include <utility>
#include <vector>

namespace ModPackFixture
{
    using Files = std::vector<std::pair<std::string, std::vector<uint8_t>>>;

    inline std::vector<uint8_t> Bytes(const std::string& text) { return {text.begin(), text.end()}; }

    inline PKPackage Build(const Files& files)
    {
        auto index = CMChunk::Leaf(Mod_Index, PKModPack::kVersion, {});
        size_t indexSize = 4;
        for (const auto& [path, bytes] : files)
            indexSize += 14 + path.size();
        auto root = CMChunk::Container(Mod_Pack, PKModPack::kVersion);
        uint64_t place = root.HeaderSize() + index.HeaderSize() + indexSize + index.HeaderSize();
        index.Append<uint32_t>(uint32_t(files.size()));
        for (const auto& [path, bytes] : files)
        {
            index.Append<uint32_t>(BUCRC().GenerateRaw(bytes.data(), bytes.size()));
            index.Append<uint32_t>(uint32_t(place));
            index.Append<uint32_t>(uint32_t(bytes.size()));
            index.Append<uint16_t>(uint16_t(path.size()));
            index.AppendBytes(reinterpret_cast<const uint8_t*>(path.data()), path.size());
            place += bytes.size() + index.HeaderSize();
        }
        root.AddChild(std::move(index));
        for (const auto& [path, bytes] : files)
            root.AddChild(CMChunk::Leaf(Mod_File, PKModPack::kVersion, bytes));
        PKPackage written, package;
        written.rootChunks.push_back(std::move(root));
        package.ReadFromMemory(written.Serialize());
        return package;
    }
}
