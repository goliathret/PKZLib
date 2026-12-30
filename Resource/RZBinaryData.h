#pragma once

#include "../BaseUtils/BUCRC.h"
#include "../Package/PKChunkBuilders.h"
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

class RZBinaryData
{
public:
    static constexpr uint16_t kVersion = 2;

    std::string name;
    std::vector<uint8_t> data;

    static RZBinaryData Load(const PKPackage& package, const CMChunk& resource)
    {
        const CMChunk* const header = resource.FindChild(GenSub_ResourceHeader);
        const CMChunk* const info = resource.FindDescendant(BinaryData_Info);
        if (!header || !info || info->data.size() < 4)
            throw std::runtime_error("RZBinaryData: this is another kind of resource");
        const CMChunkResourceHeader parsed(*header);
        const CMChunk* owner = resource.FindChild(Gen_PostLoadData);
        if (!owner)
            owner = package.FindRootAtOffset(parsed.GetDataOffset());
        const CMChunk* const bytes = owner ? owner->FindChild(BinaryData_Data) : nullptr;
        if (!bytes)
            throw std::runtime_error("RZBinaryData: the package has no data for " + parsed.GetName());
        RZBinaryData file{parsed.GetName(), bytes->data};
        size_t at = 0;
        const uint64_t size = info->Read<uint32_t>(at);
        if ((size + 3) / 4 * 4 == file.data.size())
            file.data.resize(static_cast<size_t>(size));
        return file;
    }

    static RZBinaryData FromFile(const std::filesystem::path& folder, const std::string& name)
    {
        std::ifstream stream(folder / std::filesystem::u8path(name), std::ios::binary);
        if (!stream)
            throw std::runtime_error(name + " can't be read");
        return {name, std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), {})};
    }

    CMChunk Build() const
    {
        if (name.empty() || name.size() >= CMChunkResourceHeader::kNameSize)
            throw std::runtime_error("the name of a resource has 1 to 63 letters: " + name);
        if (data.size() > UINT32_MAX - 3)
            throw std::runtime_error(name + " is too large for a package");
        std::vector<uint8_t> bytes = data;
        bytes.resize((bytes.size() + 3) / 4 * 4);
        uint32_t crc = BUCRC().GenerateRaw(bytes.data(), bytes.size());
        CMChunk::ByteSwap(&crc, sizeof(crc));
        const CMChunk header = CMChunkResourceHeader::Build(BUCRC().Generate(name), kCMResourceType_BinaryData, 0x1F, 0,
                                                            0, crc, name);
        CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
        resource.insert(header);
        resource.insert(CMChunk::Container(BinaryData_Header, kVersion));
        resource.last().insert(CMChunk::Leaf(BinaryData_Info, kVersion, {}));
        resource.last().last().Append<uint32_t>(static_cast<uint32_t>(data.size()));
        CMChunk content = CMChunk::Container(Gen_PostLoadData, 1);
        content.insert(header);
        content.insert(CMChunk::Leaf(BinaryData_Data, kVersion, std::move(bytes)));
        return PKChunkBuilders::AttachPostLoadData(std::move(resource), std::move(content));
    }
};
