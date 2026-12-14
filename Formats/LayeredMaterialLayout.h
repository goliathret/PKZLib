#pragma once

#include <cstddef>
#include <cstdint>

namespace PKZFormat
{
    struct LayeredMaterialLayout
    {
        uint16_t chunkVersion;
        size_t headerSize;
        size_t stageSize;
        size_t samplerSize;
        size_t stageCountOffset;
        size_t samplerCountOffset;
        size_t nameSize;
        size_t stageSamplerOffset;
        bool usesWordCounts;
        bool samplersBeforeStages;
        size_t samplerPathOffset;
        size_t samplerCRCOffset;
    };
}
