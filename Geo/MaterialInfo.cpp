#include "MaterialInfo.h"
#include "../Formats/SD/PC.h"
#include "../Formats/TASM/PC.h"
#include "../Formats/TASM2/PC.h"
#include <algorithm>

namespace
{
    const PKZFormat::LayeredMaterialLayout& GetMaterialLayout(const CMChunk& chunk)
    {
        using namespace PKZFormat;
        if (!chunk.isLittleEndian && chunk.version == TASM2::Xbox360::kMaterialLayout.chunkVersion)
            return TASM2::Xbox360::kMaterialLayout;
        if (!chunk.isLittleEndian && chunk.version == TASM::Xbox360::kMaterialLayout.chunkVersion)
            return TASM::Xbox360::kMaterialLayout;
        if (chunk.isLittleEndian)
        {
            for (const auto* layout : {&SD::PC::kMaterialLayout, &TASM::PC::kMaterialLayout, &TASM2::PC::kMaterialLayout})
                if (chunk.version == layout->chunkVersion)
                    return *layout;
        }
        throw std::runtime_error("CMChunkMaterialInfo: unsupported layered material version " +
                                 std::to_string(chunk.version));
    }
}

CMChunkMaterialInfo CMChunkMaterialInfo::ParseLayered(const CMChunk& chunk)
{
    const auto& layout = GetMaterialLayout(chunk);
    Reader reader(chunk);
    reader.Skip(layout.headerSize);
    const auto readCount = [&](size_t offset) -> uint32_t {
        return layout.usesWordCounts ? reader.Word(offset) : reader.Byte(offset);
    };
    const uint32_t samplerCount = readCount(layout.samplerCountOffset);
    const uint32_t stageCount = readCount(layout.stageCountOffset);
    if (samplerCount > 12 || stageCount > 4)
        throw std::runtime_error("CMChunkMaterialInfo: invalid sampler or stage count");
    reader.Skip(samplerCount * layout.samplerSize + stageCount * layout.stageSize);

    CMChunkMaterialInfo material;
    material.source = &chunk;
    material.name = reader.String(0, layout.nameSize);
    const size_t samplerStart = layout.headerSize + (layout.samplersBeforeStages ? 0 : stageCount * layout.stageSize);
    const size_t stageStart = layout.headerSize + (layout.samplersBeforeStages ? samplerCount * layout.samplerSize : 0);
    for (uint32_t samplerIndex = 0; samplerIndex < samplerCount; ++samplerIndex)
    {
        const size_t samplerOffset = samplerStart + samplerIndex * layout.samplerSize;
        Sampler sampler;
        sampler.crc = reader.Word(samplerOffset + layout.samplerCRCOffset);
        sampler.clamp = reader.Byte(samplerOffset + layout.samplerCRCOffset + sizeof(uint32_t));
        sampler.sourcePath = reader.String(samplerOffset + layout.samplerPathOffset, 128);
        material.samplers.push_back(std::move(sampler));
    }
    for (uint32_t stageIndex = 0; stageIndex < stageCount; ++stageIndex)
    {
        const size_t stageOffset = stageStart + stageIndex * layout.stageSize;
        Stage stage;
        for (size_t channel = 0; channel < 4; ++channel)
            stage.color[channel] = reader.Float(stageOffset + channel * sizeof(float));
        stage.sampler = reader.Byte(stageOffset + layout.stageSamplerOffset);
        if (layout.samplersBeforeStages)
        {
            stage.flags = reader.Half(stageOffset + 20);
            stage.blendMode = reader.Byte(stageOffset + 22);
            stage.uvSet = reader.Byte(stageOffset + 24);
            stage.maskSampler = reader.Byte(stageOffset + 25);
            stage.maskUvSet = reader.Byte(stageOffset + 26);
            stage.maskComponent = char(reader.Byte(stageOffset + 27));
        }
        material.stages.push_back(stage);
    }
    if (!material.stages.empty())
    {
        const auto& stage = material.stages.front();
        std::copy(stage.color, stage.color + 4, material.color);
        material.uvSet = stage.uvSet;
        if (stage.sampler < material.samplers.size())
        {
            const auto& sampler = material.samplers[stage.sampler];
            material.textureCRC = sampler.crc;
            material.clamp = sampler.clamp;
        }
    }
    return material;
}

CMChunkMaterialInfo::VertexDeclaration CMChunkMaterialInfo::BuildPCDeclaration(uint32_t format, bool packedSkin)
{
    using V = VertexElement;
    VertexDeclaration declaration;
    declaration.format = format;
    uint16_t offset = 0;
    const auto add = [&](uint32_t type, uint8_t usage, uint8_t index = 0) {
        V element{0, offset, type, usage, index};
        declaration.elements.push_back(element);
        offset += uint16_t(element.Size());
    };
    if (!(format & 1))
        throw std::runtime_error("CMChunkMaterialInfo: PC vertices have no position");
    add(V::kFormat_32_32_32_FLOAT, V::kUsagePosition);
    if (format & 2)
        add(V::kFormat_32_32_32_FLOAT, V::kUsageNormal);
    if (format & 4)
        add(V::kFormat_32_32_32_32_FLOAT, V::kUsageTangent);
    if (format & 8)
        add(V::kFormat_32_32_32_FLOAT, V::kUsageBinormal);
    if (format & 16)
        add(V::kFormat_8_8_8_8, V::kUsageColor);
    for (uint8_t i = 0; i < ((format >> 5) & 15); ++i)
        add((format & 0x200) ? V::kFormat_16_16_FLOAT : V::kFormat_32_32_FLOAT, V::kUsageTexCoord, i);
    if (format & 0x1000)
    {
        add(V::kFormat_8_8_8_8, V::kUsageBlendIndices);
        add(packedSkin ? V::kFormat_8_8_8_8 : V::kFormat_32_32_32_32_FLOAT, V::kUsageBlendWeight);
    }
    return declaration;
}
