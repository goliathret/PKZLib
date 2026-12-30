#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "../BaseUtils/BUCRC.h"
#include "../BaseUtils/BUDds.h"
#include "../BaseUtils/BUImage.h"
#include "../Graphics/XenosTexture.h"
#include "../Package/CMChunk.h"
#include "../Package/PKChunkBuilders.h"
#include "../Package/PKPackage.h"
#include "ResourceHeader.h"

class RZTexture
{
public:
    static constexpr uint16_t kTextureDataVersion = 7;

    struct Descriptor
    {
        enum Kind : uint32_t
        {
            k2D = 0,
            kCube = 1,
            kVolume = 2,
        };

        static constexpr size_t kPCHeaderSize = 28;
        static constexpr uint32_t kFlagSRGB = 1;
        static constexpr uint32_t kFlagLightmapScale = 2;
        static constexpr uint32_t kFlagNormalScale = 4;
        static constexpr uint32_t kNormalMap = kFlagSRGB | kFlagNormalScale;

        // PS3 needs its own texture reader later.
        // 3DS needs its own texture reader too.
        enum class Storage
        {
            Xbox360,
            PC,
            Xbox360SplitMips,
        };
        Storage storage = Storage::Xbox360;
        bool IsPC() const { return storage == Storage::PC; }
        bool UsesSplitMipLayout() const { return storage == Storage::Xbox360SplitMips; }
        bool wideSplitMipHeader = false;
        uint32_t kind = k2D;
        uint32_t flags = kFlagSRGB;
        float lightmapScale[3] = {1, 1, 1};
        float normalScale = 1.0f;

        uint32_t width = 0, height = 0;
        uint32_t depth = 0;
        uint32_t mipLevels = 1;
        uint32_t usage = 0;
        uint32_t d3dFormat = 0;
        uint32_t expBias = 0;
        uint32_t xgFlags = 0;
        uint32_t baseOffset = 0;
        uint32_t mipOffset = XenosTexture::kXGContiguousMipOffset;
        uint32_t pitch = 0;

        uint32_t lowDataOffset = 0xFFFFFFFFu;
        uint32_t lowLevels = 1;
        uint16_t lowWidth = 0, lowHeight = 0;

        static Descriptor Parse(const CMChunk& textureData);
        void Write(CMChunk& textureData) const;

        XenosTexture::D3DFormat Format() const;

        bool Is2D() const { return kind == k2D; }
        bool IsCube() const { return kind == kCube; }
        bool IsVolume() const { return kind == kVolume; }
        uint32_t PreviewWidth() const { return width * (IsVolume() ? depth : IsCube() ? 6 : 1); }

        size_t Size() const;

        XenosTexture::Layout Layout() const;

        void UpdateLowHeader();

        bool SameLowHeader(const Descriptor& other) const
        {
            return lowDataOffset == other.lowDataOffset && lowLevels == other.lowLevels &&
                   lowWidth == other.lowWidth && lowHeight == other.lowHeight;
        }

    private:
        static Descriptor ParsePC(const CMChunk& textureData);
        static Descriptor ParseXbox(const CMChunk& textureData);
        void WriteXbox(CMChunk& textureData) const;
    };

    std::string name;
    uint32_t nameCRC = 0;
    uint32_t languageMask = 0x1F;
    Descriptor desc;
    // DDS bytes on PC; an XG texture allocation on Xbox 360.
    std::vector<uint8_t> gpuData;

    static RZTexture Load(const PKPackage& pkg, const CMChunkResourceHeader& header);

    static const CMChunk* HighMipsOffsetChunk(const CMChunk& resource);
    static const CMChunk* HighMipsContainer(const PKPackage& pkg, const CMChunk& resource);

    static std::vector<CMChunkResourceHeader> Headers(const PKPackage& pkg)
    {
        std::vector<CMChunkResourceHeader> out;
        for (const CMChunk& root : pkg.rootChunks)
        {
            const std::vector<const CMChunk*> libs = root.GetMaskedID() == Root
                                                         ? root.FindChildren(Gen_TextureLibrary)
                                                         : std::vector<const CMChunk*>{};
            for (const CMChunk* lib : libs)
                for (const CMChunk* res : lib->FindChildren(GenSub_Resource))
                    if (const CMChunk* h = res->FindChild(GenSub_ResourceHeader))
                        out.emplace_back(*h);
        }
        return out;
    }

    static std::optional<CMChunkResourceHeader> FindHeader(const PKPackage& pkg, uint32_t crc,
                                                           uint32_t languageMask, uint32_t qualityLevel)
    {
        std::optional<CMChunkResourceHeader> found;
        if (!crc)
            return found;
        pkg.ForEachChunk([&](const CMChunk& chunk) {
            const CMChunk* h =
                chunk.GetMaskedID() == GenSub_Resource ? chunk.FindChild(GenSub_ResourceHeader) : nullptr;
            if (!h)
                return;
            CMChunkResourceHeader header(*h);
            if (header.GetResourceType() != kCMResourceType_Texture || header.GetCRC() != crc)
                return;
            if (!found ||
                (header.GetLanguageMask() == languageMask && header.GetQualityLevel() == qualityLevel))
                found = std::move(header);
        });
        return found;
    }

    static const CMChunk* FindRootAtOffset(const PKPackage& pkg, uint64_t fileOffset)
    {
        return pkg.FindRootAtOffset(fileOffset);
    }

    static CMChunk* FindRootAtOffset(PKPackage& pkg, uint64_t fileOffset)
    {
        return pkg.FindRootAtOffset(fileOffset);
    }

    uint32_t PreviewWidth() const { return desc.PreviewWidth(); }
    std::vector<uint8_t> DecodeLevel0() const;
    std::vector<uint8_t> ToDds() const;
    void ReplaceDds(const std::vector<uint8_t>& file);

    // These factories create Xbox 360 textures; Load detects the platform of existing assets.
    static RZTexture FromRGBA8(const std::string& name, const uint8_t* rgba, uint32_t width, uint32_t height,
                               uint32_t d3dFormat = XenosTexture::D3DFormat::kA8R8G8B8Tiled);

    // The picture of a PNG or DDS file just as it is. A DDS keeps its blocks and levels, so ToDds() gives the same ones.
    // The texture gets the name of the file with [Hi] behind it, as those of the game. "0x17CE8E22.dds" is one whose
    // name is not known.
    static RZTexture FromFile(const std::filesystem::path& path);

    enum class DdsColor
    {
        Gamma,
        Linear,
        NormalMap
    };

    static RZTexture FromDds(const std::string& name, const std::vector<uint8_t>& file,
                             bool baseLevelOnly = false, DdsColor color = DdsColor::Gamma,
                             float scale = 1.0f);

    // Compresses a picture with its mip levels, fourCC is kDXT1 or kDXT5. A normal map has the layout of the game
    // already: X in alpha, Y in green and 255 in red.
    static RZTexture FromImage(const std::string& name, const BUImage::Image& image, uint32_t fourCC,
                               uint32_t levels = 1, DdsColor color = DdsColor::Gamma, float scale = 1.0f);

    // Lays linear mip levels out as retail does and sets the descriptor's mip fields to match.
    void SetLevels(const std::vector<BUDds::Level>& levels);

    // The inverse of SetLevels: the first count mip levels as linear blocks.
    std::vector<BUDds::Level> Levels(uint32_t count = UINT32_MAX) const;

    // Re-encodes from an RGBA8 image in the texture's own size, format and mip count, so the data keeps its
    // layout.
    void Reencode(const uint8_t* rgba, uint32_t width, uint32_t height);

    // Writes gpuData over this texture's data in pkg (it must keep its size) and updates both post-load CRCs.
    void Store(PKPackage& pkg) const;

    CMChunk BuildTextureData(bool littleEndian = false) const
    {
        CMChunk data = CMChunk::Leaf(Texture_Data, desc.IsPC() ? dataVersion : kTextureDataVersion, {});
        data.isLittleEndian = littleEndian || desc.IsPC();
        if (desc.IsPC())
            data.data = pcHeader;
        else
            desc.Write(data);
        data.AppendBytes(gpuData.data(), gpuData.size());
        return data;
    }

    CMChunk BuildLibraryResource(uint64_t dataOffset, bool littleEndian = false) const
    {
        const uint32_t crc = PostLoadCRC(BuildTextureData(littleEndian).data, littleEndian);
        return BuildLibraryResourceFromHeader(BuildResourceHeader(dataOffset, crc, littleEndian));
    }

    static CMChunk BuildLibraryResourceFromHeader(CMChunk header)
    {
        CMChunk res = CMChunk::Container(GenSub_Resource, 1);
        res.isLittleEndian = header.isLittleEndian;
        CMChunk tex = CMChunk::Container(Texture, 6);
        tex.isLittleEndian = header.isLittleEndian;
        res.AddChild(std::move(header));
        res.AddChild(std::move(tex));
        return res;
    }

    CMChunk BuildResourceHeader(uint64_t dataOffset, uint32_t crc, bool littleEndian = false) const
    {
        return CMChunkResourceHeader::Build(nameCRC, kCMResourceType_Texture, languageMask, 0, dataOffset, crc,
                                            name, littleEndian);
    }

    CMChunk BuildPostLoadData(uint64_t dataOffset, bool littleEndian = false) const
    {
        CMChunk post = CMChunk::Container(Gen_PostLoadData, 1);
        post.isLittleEndian = littleEndian;
        CMChunk data = BuildTextureData(littleEndian);
        const uint32_t crc = PostLoadCRC(data.data, littleEndian);
        post.AddChild(BuildResourceHeader(dataOffset, crc, littleEndian));
        post.AddChild(std::move(data));
        return post;
    }

    // Both halves as one chunk for insert() into Gen_TextureLibrary, see PKChunkBuilders::Link.
    CMChunk Build() const { return PKChunkBuilders::Join(BuildLibraryResource(0), BuildPostLoadData(0)); }

    // CRC-32 of the Texture_Data payload, stored little-endian even in big-endian packages.
    static uint32_t PostLoadCRC(const std::vector<uint8_t>& textureData, bool littleEndian)
    {
        const uint32_t crc = BUCRC().GenerateRaw(textureData.data(), textureData.size());
        return littleEndian ? crc
                            : (crc >> 24) | ((crc >> 8) & 0xFF00u) | ((crc << 8) & 0xFF0000u) | (crc << 24);
    }

    static uint64_t RootChunkOffset(const PKPackage& pkg, size_t rootIndex)
    {
        uint64_t off = 0;
        for (size_t i = 0; i < rootIndex && i < pkg.rootChunks.size(); ++i)
            off += pkg.rootChunks[i].SerializedSize();
        return off;
    }

private:
    enum class SliceLayout
    {
        Slices,
        HorizontalStrip
    };
    static std::vector<uint8_t> ReorderSlices(const std::vector<uint8_t>& source, uint32_t width,
                                              uint32_t height, uint32_t slices, SliceLayout output);
    static RZTexture FromBlocks(const std::string& name, uint32_t fourCC, const std::vector<BUDds::Level>& levels,
                                DdsColor color, float scale);
    void SetXboxLevels(const std::vector<BUDds::Level>& levels);
    std::vector<BUDds::Level> XboxLevels(uint32_t count) const;
    void ReencodeXbox(const uint8_t* rgba, uint32_t width, uint32_t height);
    std::vector<uint8_t> DecodeXbox() const;
    std::vector<uint8_t> XboxDds() const;
    void ReplaceXbox(const BUDds::Image& image);
    std::vector<uint8_t> pcHeader;
    size_t highMipDataSize = 0;
    uint16_t dataVersion = kTextureDataVersion;
    std::optional<CMChunkResourceHeader> originalHeader;
    std::vector<uint8_t> DecodePC() const;
    void ReencodePC(const uint8_t* rgba, uint32_t width, uint32_t height);
    void ReplacePC(const BUDds::Image& source);
    std::vector<BUDds::Level> VolumeLevels() const;
    void SetVolumeLevel(const std::vector<BUDds::Level>& levels);
    void ReencodeVolume(const uint8_t* rgba, uint32_t width, uint32_t height);
    void ReplaceLevels(const std::vector<BUDds::Level>& levels);

    CMChunk* FindLibraryResource(PKPackage& package) const
    {
        for (auto& root : package.rootChunks)
        {
            if (root.GetMaskedID() != Root)
                continue;
            for (auto* library : root.FindChildren(Gen_TextureLibrary))
            {
                for (auto& resource : library->children)
                {
                    const auto* headerChunk = resource.FindChild(GenSub_ResourceHeader);
                    if (!headerChunk)
                        continue;
                    const CMChunkResourceHeader header(*headerChunk);
                    if (header.GetCRC() == nameCRC && (!originalHeader || header.IsSameResource(*originalHeader)))
                        return &resource;
                }
            }
        }
        return nullptr;
    }

    static std::vector<uint8_t> HalveRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height);
};
