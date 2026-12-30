#include "RZTexture.h"
#include "../BaseUtils/BUPng.h"
#include "../Formats/ChunkLayouts.h"
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace
{
    const CMChunk* FindHighMipsContainer(const PKPackage& package, const CMChunkResourceHeader& resourceHeader)
    {
        const auto* resource = package.FindChunkIf([&](const CMChunk& chunk) {
            if (chunk.GetMaskedID() != GenSub_Resource || !chunk.FindChild(Texture))
                return false;
            const auto* candidateHeader = chunk.FindChild(GenSub_ResourceHeader);
            return candidateHeader && CMChunkResourceHeader(*candidateHeader).IsSameResource(resourceHeader);
        });
        return resource ? RZTexture::HighMipsContainer(package, *resource) : nullptr;
    }
}

const CMChunk* RZTexture::HighMipsOffsetChunk(const CMChunk& resource)
{
    const auto* metadata = resource.FindChild(Texture);
    if (!metadata || metadata->version != PKZFormat::TASM2::Xbox360::kTextureMetadataVersion)
        return nullptr;
    const auto* offsetChunk = metadata->FindChild(Texture_Header);
    return offsetChunk && !offsetChunk->isLittleEndian && offsetChunk->version == 1 &&
                   offsetChunk->data.size() == (offsetChunk->HasWideLength() ? sizeof(uint64_t) : sizeof(uint32_t))
               ? offsetChunk : nullptr;
}

const CMChunk* RZTexture::HighMipsContainer(const PKPackage& package, const CMChunk& resource)
{
    const auto* offsetChunk = HighMipsOffsetChunk(resource);
    const auto* libraryHeader = resource.FindChild(GenSub_ResourceHeader);
    if (!offsetChunk || !libraryHeader)
        return nullptr;
    size_t offsetField = 0;
    const bool wide = offsetChunk->HasWideLength();
    const uint64_t highMipOffset = wide ? offsetChunk->Read<uint64_t>(offsetField)
                                        : offsetChunk->Read<uint32_t>(offsetField);
    if (!highMipOffset || highMipOffset == (wide ? UINT64_MAX : UINT32_MAX))
        return nullptr;
    const auto* highMipContainer = package.FindRootAtOffset(highMipOffset);
    if (!highMipContainer || highMipContainer->GetMaskedID() != Gen_TextureHiMips)
        return nullptr;
    const auto* highMipHeader = highMipContainer->FindChild(GenSub_ResourceHeader);
    return highMipHeader && CMChunkResourceHeader(*libraryHeader).IsSameResource(CMChunkResourceHeader(*highMipHeader))
               ? highMipContainer : nullptr;
}

RZTexture RZTexture::FromFile(const std::filesystem::path& path)
{
    const auto utf8 = path.stem().u8string();
    const std::string plain(utf8.begin(), utf8.end());
    const auto fail = [&](const std::string& why)
    { return std::runtime_error(plain + path.extension().string() + ": " + why); };
    std::ifstream stream(path, std::ios::binary);
    if (!stream)
        throw fail("can't be read");
    const std::vector<uint8_t> file(std::istreambuf_iterator<char>(stream), {});
    const std::string name = plain + "[Hi]";
    if (name.size() >= CMChunkResourceHeader::kNameSize)
        throw fail("the name of a texture has at most 59 letters");

    constexpr uint32_t largest = 8192;
    constexpr size_t pngBitDepth = 24;
    RZTexture texture;
    try
    {
        if (file.size() >= 4 && BUDds::ReadU32LE(file.data()) == BUDds::FourCC('D', 'D', 'S', ' '))
        {
            const BUDds::Image image = BUDds::Decode(file);
            const bool hasBlocks = image.fourCC != 0;
            if (hasBlocks && image.fourCC != BUDds::kDXT1 && image.fourCC != BUDds::kDXT3 && image.fourCC != BUDds::kDXT5)
                throw std::runtime_error("the console only has DXT1, DXT3, DXT5 and RGBA with 8 bits");
            if (image.width > largest || image.height > largest || (hasBlocks && (image.width % 4 || image.height % 4)))
                throw std::runtime_error("a texture has up to 8192 pixels a side, and with blocks a multiple of 4");
            texture = FromDds(name, file);
        }
        else
        {
            const BUPng::Image image = BUPng::Decode(file);
            if (file.size() > pngBitDepth && file[pngBitDepth] > 8)
                throw std::runtime_error("a texture has 8 bits for each color");
            if (image.width > largest || image.height > largest)
                throw std::runtime_error("a texture has up to 8192 pixels a side");
            texture = FromRGBA8(name, image.rgba.data(), image.width, image.height);
        }
    }
    catch (const std::exception& error)
    {
        throw fail(error.what());
    }
    const bool isNumber = plain.size() == 10 && plain[0] == '0' && (plain[1] == 'x' || plain[1] == 'X') &&
                          plain.find_first_not_of("0123456789abcdefABCDEF", 2) == std::string::npos;
    texture.nameCRC = isNumber ? static_cast<uint32_t>(std::strtoul(plain.c_str() + 2, nullptr, 16))
                               : BUCRC().Generate(plain);
    return texture;
}

RZTexture RZTexture::Load(const PKPackage& package, const CMChunkResourceHeader& resourceHeader)
{
    const auto* postLoad = package.FindRootAtOffset(resourceHeader.GetDataOffset());
    const auto* textureData = postLoad && postLoad->GetMaskedID() == Gen_PostLoadData
                                  ? postLoad->FindChild(Texture_Data) : nullptr;
    if (!textureData)
        throw std::runtime_error("RZTexture: no post-load Texture_Data for " + resourceHeader.GetName());

    RZTexture texture;
    texture.name = resourceHeader.GetName();
    texture.nameCRC = resourceHeader.GetCRC();
    texture.languageMask = resourceHeader.GetLanguageMask();
    texture.originalHeader = resourceHeader;
    texture.dataVersion = textureData->version;
    texture.desc = Descriptor::Parse(*textureData);
    if (texture.desc.IsPC())
        texture.pcHeader.assign(textureData->data.begin(), textureData->data.begin() + Descriptor::kPCHeaderSize);
    if (texture.desc.UsesSplitMipLayout())
    {
        size_t sizeField = 0;
        const bool wide = texture.desc.wideSplitMipHeader;
        const uint64_t expectedHighMipSize = wide ? textureData->Read<uint64_t>(sizeField)
                                                  : textureData->Read<uint32_t>(sizeField);
        if (expectedHighMipSize && expectedHighMipSize != (wide ? UINT64_MAX : UINT32_MAX))
        {
            const auto* highMipContainer = FindHighMipsContainer(package, resourceHeader);
            const auto* highMipData = highMipContainer ? highMipContainer->FindChild(Texture_HiMips) : nullptr;
            if (!highMipData || highMipData->data.size() != expectedHighMipSize)
                throw std::runtime_error("RZTexture: missing or truncated high mips for " + texture.name);
            texture.highMipDataSize = highMipData->data.size();
            texture.gpuData.reserve(texture.highMipDataSize + textureData->data.size() - texture.desc.Size());
            texture.gpuData.insert(texture.gpuData.end(), highMipData->data.begin(), highMipData->data.end());
        }
    }
    texture.gpuData.insert(texture.gpuData.end(),
                           textureData->data.begin() + static_cast<std::ptrdiff_t>(texture.desc.Size()),
                           textureData->data.end());
    return texture;
}

size_t RZTexture::Descriptor::Size() const
{
    if (IsPC())
        return kPCHeaderSize;
    const size_t shapeSize = Is2D() ? 52 : IsCube() ? 44 : 40;
    size_t descriptorSize = 8 + shapeSize + (flags & kFlagLightmapScale ? 12 : 0) +
                            (flags & kFlagNormalScale ? 4 : 0);
    if (UsesSplitMipLayout())
    {
        descriptorSize += PKZFormat::SplitMipTexturePrefixSize(wideSplitMipHeader);
        if (!IsVolume())
            descriptorSize -= PKZFormat::TASM2::Xbox360::kInlineLowMipMetadataSize;
    }
    return descriptorSize;
}

RZTexture::Descriptor RZTexture::Descriptor::Parse(const CMChunk& textureData)
{
    if (textureData.GetMaskedID() != Texture_Data || textureData.data.size() < 8)
        throw std::runtime_error("RZTexture: not a Texture_Data chunk");
    if (PKZFormat::IsSplitMipTextureData(textureData.version, textureData.isLittleEndian) ||
        textureData.data.size() < kPCHeaderSize + 4 ||
        BUDds::ReadU32LE(textureData.data.data() + kPCHeaderSize) != BUDds::FourCC('D', 'D', 'S', ' '))
        return ParseXbox(textureData);
    if (!textureData.isLittleEndian)
        throw std::runtime_error("RZTexture: PC DDS texture data in a big-endian package; port it as an Xbox 360 texture");
    return ParsePC(textureData);
}

void RZTexture::Descriptor::Write(CMChunk& data) const
{
    if (IsPC() || UsesSplitMipLayout())
        throw std::runtime_error("RZTexture: preserve the original texture wrapper when writing");
    WriteXbox(data);
}

std::vector<uint8_t> RZTexture::DecodeLevel0() const
{
    return desc.IsPC() ? DecodePC() : DecodeXbox();
}

std::vector<uint8_t> RZTexture::ToDds() const
{
    return desc.IsPC() ? gpuData : XboxDds();
}

void RZTexture::ReplaceDds(const std::vector<uint8_t>& file)
{
    const auto image = BUDds::Decode(file);
    if (desc.IsPC())
        ReplacePC(image);
    else
        ReplaceXbox(image);
}

void RZTexture::Reencode(const uint8_t* rgba, uint32_t width, uint32_t height)
{
    if (desc.IsPC())
        ReencodePC(rgba, width, height);
    else
        ReencodeXbox(rgba, width, height);
}

void RZTexture::SetLevels(const std::vector<BUDds::Level>& levels)
{
    if (desc.IsPC())
    {
        auto image = BUDds::Decode(gpuData);
        image.levels = levels;
        ReplacePC(image);
    }
    else
        SetXboxLevels(levels);
}

std::vector<BUDds::Level> RZTexture::Levels(uint32_t count) const
{
    if (!desc.IsPC())
        return XboxLevels(count);
    const auto image = BUDds::Decode(gpuData);
    std::vector<BUDds::Level> levels;
    for (size_t face = 0; face < image.Faces(); ++face)
        for (size_t mip = 0; mip < std::min<size_t>(count, image.Mips()); ++mip)
            levels.push_back(image.levels[face * image.Mips() + mip]);
    return levels;
}

void RZTexture::Store(PKPackage& package) const
{
    auto* libraryResource = FindLibraryResource(package);
    if (!libraryResource)
        throw std::runtime_error("RZTexture: no texture header for " + name);
    auto* libraryHeader = libraryResource->FindChild(GenSub_ResourceHeader);
    auto* postLoad = package.FindRootAtOffset(CMChunkResourceHeader(*libraryHeader).GetDataOffset());
    auto* textureData = postLoad ? postLoad->FindChild(Texture_Data) : nullptr;
    if (!textureData)
        throw std::runtime_error("RZTexture: no Texture_Data for " + name);
    const auto descriptorSize = desc.Size();
    if (descriptorSize > textureData->data.size() || highMipDataSize > gpuData.size() ||
        gpuData.size() - highMipDataSize != textureData->data.size() - descriptorSize)
        throw std::runtime_error("RZTexture: the new data for " + name + " changes the Texture_Data size");

    CMChunk* highMipContainer = nullptr;
    if (desc.IsPC())
    {
        if (!textureData->isLittleEndian || textureData->version != dataVersion ||
            pcHeader.size() != Descriptor::kPCHeaderSize)
            throw std::runtime_error("RZTexture: the PC texture wrapper changed");
        std::copy(pcHeader.begin(), pcHeader.end(), textureData->data.begin());
    }
    else if (desc.UsesSplitMipLayout())
    {
        if (textureData->version != dataVersion || textureData->isLittleEndian ||
            textureData->HasWideLength() != desc.wideSplitMipHeader)
            throw std::runtime_error("RZTexture: the Xbox 360 texture wrapper changed");
        if (highMipDataSize)
        {
            highMipContainer = const_cast<CMChunk*>(HighMipsContainer(package, *libraryResource));
            auto* highMipData = highMipContainer ? highMipContainer->FindChild(Texture_HiMips) : nullptr;
            if (!highMipData || highMipData->data.size() != highMipDataSize)
                throw std::runtime_error("RZTexture: the high mip buffer changed");
        }
    }
    else
    {
        CMChunk descriptor;
        descriptor.isLittleEndian = textureData->isLittleEndian;
        desc.Write(descriptor);
        if (descriptor.data.size() != descriptorSize ||
            !std::equal(descriptor.data.begin(), descriptor.data.end(), textureData->data.begin()))
            throw std::runtime_error("RZTexture: the texture descriptor of " + name + " changed");
    }
    std::copy(gpuData.begin() + highMipDataSize, gpuData.end(), textureData->data.begin() + descriptorSize);

    // Split-mip textures store the sum of both payload CRCs in big-endian order.
    uint32_t checksum = PostLoadCRC(textureData->data, textureData->isLittleEndian || desc.UsesSplitMipLayout());
    if (highMipContainer)
    {
        auto* highMipData = highMipContainer->FindChild(Texture_HiMips);
        std::copy_n(gpuData.begin(), highMipDataSize, highMipData->data.begin());
        checksum += BUCRC().GenerateRaw(highMipData->data.data(), highMipData->data.size());
    }
    auto updateChecksum = [&](CMChunk& header) {
        if (desc.IsPC() && header.version <= 3 && CMChunkResourceHeader(header).GetPostLoadDataCRC() == 0)
            return;
        CMChunkResourceHeader::SetPostLoadDataCRC(header, checksum);
    };
    updateChecksum(*libraryHeader);
    if (CMChunk* postHeader = postLoad->FindChild(GenSub_ResourceHeader))
        updateChecksum(*postHeader);
    if (highMipContainer)
        updateChecksum(*highMipContainer->FindChild(GenSub_ResourceHeader));
}

std::vector<uint8_t> RZTexture::HalveRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height)
{
    const uint32_t w = std::max(1u, width / 2), h = std::max(1u, height / 2);
    std::vector<uint8_t> out(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y)
    {
        const uint32_t y0 = std::min(y * 2, height - 1), y1 = std::min(y * 2 + 1, height - 1);
        for (uint32_t x = 0; x < w; ++x)
        {
            const uint32_t x0 = std::min(x * 2, width - 1), x1 = std::min(x * 2 + 1, width - 1);
            for (int c = 0; c < 4; ++c)
            {
                const uint32_t sum =
                    rgba[(size_t(y0) * width + x0) * 4 + c] + rgba[(size_t(y0) * width + x1) * 4 + c] +
                    rgba[(size_t(y1) * width + x0) * 4 + c] + rgba[(size_t(y1) * width + x1) * 4 + c];
                out[(size_t(y) * w + x) * 4 + c] = static_cast<uint8_t>((sum + 2) / 4);
            }
        }
    }
    return out;
}

std::vector<uint8_t> RZTexture::ReorderSlices(const std::vector<uint8_t>& source, uint32_t width,
                                              uint32_t height, uint32_t depth, SliceLayout output)
{
    std::vector<uint8_t> result(source.size());
    const size_t rowBytes = size_t(width) * 4;
    for (uint32_t z = 0; z < depth; ++z)
    {
        for (uint32_t y = 0; y < height; ++y)
        {
            const size_t sliceOffset = (size_t(z) * height + y) * rowBytes;
            const size_t stripOffset = (size_t(y) * depth + z) * rowBytes;
            if (output == SliceLayout::HorizontalStrip)
                std::copy_n(source.data() + sliceOffset, rowBytes, result.data() + stripOffset);
            else
                std::copy_n(source.data() + stripOffset, rowBytes, result.data() + sliceOffset);
        }
    }
    return result;
}
