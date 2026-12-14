#pragma once

#include "TASM2/Xbox360.h"

namespace PKZFormat
{
    inline constexpr uint16_t kMeshVersionWithMaterialList = 10;
    inline constexpr size_t kMeshDescriptorSize = 48;

    inline bool IsSplitMipTextureData(uint16_t version, bool littleEndian)
    {
        return !littleEndian && version == TASM2::Xbox360::kTextureDataVersion;
    }

    inline bool IsXboxMeshWithMaterialList(uint16_t version, bool littleEndian)
    {
        return !littleEndian && version == TASM2::Xbox360::kMeshVersion;
    }

    inline bool HasMeshMaterialList(uint16_t version, bool littleEndian)
    {
        return version == kMeshVersionWithMaterialList || IsXboxMeshWithMaterialList(version, littleEndian);
    }
}
