#pragma once

#include <cstring>
#include <optional>
#include <stdexcept>
#include <string>

#include "../Package/CMChunk.h"
#include "../Package/PKPackage.h"
#include "ResourceTypes.h"

class CMChunkResourceHeader : public CMChunk
{
public:
    static constexpr size_t kNameSize = 64;
    static constexpr size_t kSize32 = 88;
    static constexpr size_t kSize64 = 92;

    uint32_t uiCRC = 0;
    uint32_t uiResourceType = 0;
    uint32_t uiLanguageMask = 0;
    uint32_t uiQualityLevel = 0;
    uint64_t uiDataOffset = 0;
    uint32_t uiPostLoadDataCRC = 0;
    char     zName[kNameSize] = {};
    bool     bWideOffset = false;

    CMChunkResourceHeader(const CMChunk& chunk)
        : CMChunk(chunk)
    {
        Parse();
    }

    static CMChunk Build(uint32_t crc, uint32_t type, uint32_t languageMask, uint32_t qualityLevel,
                         uint64_t dataOffset, uint32_t postLoadDataCRC, const std::string& name,
                         bool littleEndian = false, bool wideOffset = false, uint16_t version = 5)
    {
        CMChunk c = CMChunk::Leaf(static_cast<uint32_t>(GenSub_ResourceHeader), version, {}, wideOffset);
        c.isLittleEndian = littleEndian;
        c.Append<uint32_t>(crc);
        c.Append<uint32_t>(type);
        if (version <= 3 && !wideOffset)
        {
            c.Append<uint32_t>(qualityLevel);
            c.Append<uint32_t>(languageMask);
            c.Append<uint32_t>(static_cast<uint32_t>(dataOffset));
        }
        else
        {
            c.Append<uint32_t>(languageMask);
            if (wideOffset)
            {
                c.Append<uint32_t>(qualityLevel);
                c.Append<uint64_t>(dataOffset);
            }
            else
            {
                c.Append<uint32_t>(static_cast<uint32_t>(dataOffset));
                c.Append<uint32_t>(qualityLevel);
            }
        }
        c.Append<uint32_t>(postLoadDataCRC);
        char buf[kNameSize] = {};
        std::strncpy(buf, name.c_str(), kNameSize - 1);
        c.AppendBytes(buf, kNameSize);
        return c;
    }

    static void SetPostLoadDataCRC(CMChunk& header, uint32_t crc)
    {
        const size_t at = CMChunkResourceHeader(header).bWideOffset ? 24 : 20;
        for (int i = 0; i < 4; ++i)
            header.data[at + size_t(i)] = static_cast<uint8_t>(crc >> (header.isLittleEndian ? 8 * i : 24 - 8 * i));
    }

    static void SetDataOffset(CMChunk& header, uint64_t offset)
    {
        const CMChunkResourceHeader old(header);
        const size_t size = old.bWideOffset ? 8 : 4, at = old.bWideOffset || old.version <= 3 ? 16 : 12;
        for (size_t i = 0; i < size; ++i)
            header.data[at + i] = static_cast<uint8_t>(offset >> 8 * (header.isLittleEndian ? i : size - 1 - i));
    }

    CMResourceType GetResourceType() const { return static_cast<CMResourceType>(uiResourceType); }
    std::string GetResourceTypeName() const { return ToString(GetResourceType()); }
    uint32_t GetRawResourceType() const { return uiResourceType; }
    uint32_t GetLanguageMask() const { return uiLanguageMask; }
    uint32_t GetQualityLevel() const { return uiQualityLevel; }
    uint32_t GetPostLoadDataCRC() const { return uiPostLoadDataCRC; }
    uint32_t GetCRC() const { return uiCRC; }
    uint32_t GetDataOffset32() const { return static_cast<uint32_t>(uiDataOffset); }
    uint64_t GetDataOffset() const { return uiDataOffset; }

    std::string GetName() const
    {
        return std::string(zName, strnlen(zName, sizeof(zName)));
    }

    bool IsSameResource(const CMChunkResourceHeader& other) const
    {
        return uiCRC == other.uiCRC && uiResourceType == other.uiResourceType && uiLanguageMask == other.uiLanguageMask &&
               uiQualityLevel == other.uiQualityLevel && uiDataOffset == other.uiDataOffset && GetName() == other.GetName();
    }

    static std::optional<CMChunkResourceHeader> FindOwner(const PKPackage& pkg, const CMChunk& chunk)
    {
        for (const CMChunk& root : pkg.rootChunks)
            if (const CMChunk* header = FindOwnerHeader(root, chunk, nullptr))
                return CMChunkResourceHeader(*header);
        return std::nullopt;
    }

private:
    static const CMChunk* FindOwnerHeader(const CMChunk& node, const CMChunk& target, const CMChunk* header)
    {
        if (node.GetMaskedID() == GenSub_Resource || node.GetMaskedID() == Gen_PostLoadData)
            header = node.FindChild(GenSub_ResourceHeader);
        if (&node == &target)
            return header;
        for (const CMChunk& child : node.children)
            if (const CMChunk* found = FindOwnerHeader(child, target, header))
                return found;
        return nullptr;
    }

    void Parse()
    {
        if (data.size() == kSize64)
            bWideOffset = true;
        else if (data.size() == kSize32)
            bWideOffset = false;
        else if (data.size() >= kSize64 && lengthFieldSize == 8)
            bWideOffset = true;
        else if (data.size() >= kSize32)
            bWideOffset = false;
        else
            throw std::runtime_error("Resource header too short (" + std::to_string(data.size()) + " bytes)");

        size_t offset = 0;
        uiCRC             = Read<uint32_t>(offset);
        uiResourceType    = Read<uint32_t>(offset);
        if (version <= 3 && !bWideOffset)
        {
            uiQualityLevel = Read<uint32_t>(offset);
            uiLanguageMask = Read<uint32_t>(offset);
            uiDataOffset = Read<uint32_t>(offset);
        }
        else
        {
            uiLanguageMask = Read<uint32_t>(offset);
            if (bWideOffset)
            {
                uiQualityLevel = Read<uint32_t>(offset);
                uiDataOffset = Read<uint64_t>(offset);
            }
            else
            {
                uiDataOffset = Read<uint32_t>(offset);
                uiQualityLevel = Read<uint32_t>(offset);
            }
        }
        uiPostLoadDataCRC = Read<uint32_t>(offset);
        ReadBytes(offset, zName, sizeof(zName));
        zName[kNameSize - 1] = '\0';
    }
};
