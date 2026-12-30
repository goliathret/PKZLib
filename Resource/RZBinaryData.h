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

// A file of any kind in a package. The game keeps the curves of its cameras and menus this way, and in other games of
// the engine whole movies.
class RZBinaryData
{
public:
    static constexpr uint16_t kVersion = 2;

    std::string name; // the game looks for the CRC of it in capitals
    std::vector<uint8_t> data;

    static RZBinaryData Load(const PKPackage& package, const CMChunk& resource)
    {
        const CMChunk* const header = resource.FindChild(GenSub_ResourceHeader);
        const CMChunk* const info = resource.FindDescendant(BinaryData_Info);
        if (!header || !info || info->data.size() < 4)
            throw std::runtime_error("RZBinaryData: this is another kind of resource");
        const CMChunkResourceHeader parsed(*header);
        const CMChunk* owner = resource.FindChild(Gen_PostLoadData); // see PKChunkBuilders::Take
        if (!owner)
            owner = package.FindRootAtOffset(parsed.GetDataOffset());
        const CMChunk* const bytes = owner ? owner->FindChild(BinaryData_Data) : nullptr;
        if (!bytes)
            throw std::runtime_error("RZBinaryData: the package has no data for " + parsed.GetName());
        RZBinaryData file{parsed.GetName(), bytes->data};
        size_t at = 0;
        const uint64_t size = info->Read<uint32_t>(at);
        if ((size + 3) / 4 * 4 == file.data.size()) // else somebody has put other data there and left the info as it was
            file.data.resize(static_cast<size_t>(size));
        return file;
    }

    // A file of a folder. Its name is the path in there, such as "shaders/ink.hlsl".
    static RZBinaryData FromFile(const std::filesystem::path& folder, const std::string& name)
    {
        std::ifstream stream(folder / std::filesystem::u8path(name), std::ios::binary);
        if (!stream)
            throw std::runtime_error(name + " can't be read");
        return {name, std::vector<uint8_t>(std::istreambuf_iterator<char>(stream), {})};
    }

    // As one chunk for insert() into Gen_BinaryDataLibrary.
    CMChunk Build() const
    {
        if (name.empty() || name.size() >= CMChunkResourceHeader::kNameSize)
            throw std::runtime_error("the name of a resource has 1 to 63 letters: " + name);
        if (data.size() > UINT32_MAX - 3)
            throw std::runtime_error(name + " is too large for a package");
        // Everything in a package begins at a multiple of 4. The size without that is in the info.
        std::vector<uint8_t> bytes = data;
        bytes.resize((bytes.size() + 3) / 4 * 4);
        uint32_t crc = BUCRC().GenerateRaw(bytes.data(), bytes.size());
        CMChunk::ByteSwap(&crc, sizeof(crc)); // the game has it in the other order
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
        return PKChunkBuilders::Join(std::move(resource), std::move(content));
    }
};
