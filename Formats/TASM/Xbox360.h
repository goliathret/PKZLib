#pragma once

#include "../LayeredMaterialLayout.h"

namespace PKZFormat::TASM::Xbox360
{
    inline constexpr LayeredMaterialLayout kMaterialLayout{13, 268, 44, 152, 104, 105, 64, 37, false, false, 0, 128};
    inline constexpr size_t kTextureDataPrefixSize = 16;
    inline constexpr uint16_t kMeshVersion = 9;

    inline constexpr uint32_t kPictureVertexFormat = 0x623;
    inline constexpr size_t kPictureVertexSize = 20;
    inline constexpr uint32_t kSkinnedVertex = 0x1000;

    struct MaterialHeaderLayout
    {
        static constexpr size_t kDrawFlags = 64;
        static constexpr size_t kNameCRC = 72;
        static constexpr size_t kRenderState = 76;
        static constexpr size_t kRenderFlags = 80;
        static constexpr size_t kVertexFormat = 84;
    };

    struct MaterialStageLayout
    {
        static constexpr size_t kMapping = 32;
        static constexpr size_t kMode = 36;
        static constexpr uint8_t kTextureMode = 4;
    };

    struct MeshLayout
    {
        static constexpr size_t kMaterialCount = 0;
        static constexpr size_t kVertexOffset = 4;
        static constexpr size_t kStride = 8;
        static constexpr size_t kVertexFormat = 12;
        static constexpr size_t kVertexCount = 16;
        static constexpr size_t kIndexOffset = 20;
        static constexpr size_t kIndexCount = 24;
    };
}

// more structs for cutscenes and such when I find the paks