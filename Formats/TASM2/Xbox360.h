#pragma once

#include "../LayeredMaterialLayout.h"

namespace PKZFormat::TASM2::Xbox360
{
    inline constexpr LayeredMaterialLayout kMaterialLayout{16, 280, 44, 152, 112, 113, 64, 37, false, false, 0, 128};
    inline constexpr uint16_t kMeshVersion = 9;
    inline constexpr uint32_t kPackedVertexUVs = 0x200;
    inline constexpr uint16_t kTextureDataVersion = 9;
    inline constexpr uint16_t kTextureMetadataVersion = 7;
    inline constexpr size_t kTextureDataPrefixSize = 24;
    inline constexpr size_t kInlineLowMipMetadataSize = 12;
    inline constexpr uint16_t kWorldPrimitiveVersion = 8;
    inline constexpr size_t kWorldPrimitiveSize = 76;
    inline constexpr char kAudioStreamFile[] = "Streams2.dat";

    struct AudioStreamEntryLayout
    {
        static constexpr size_t kSize = 32;
        static constexpr size_t kStreamOffset = 0;
        static constexpr size_t kResourceCRC = 8;
        static constexpr size_t kWaveOffset = 20;
        static constexpr size_t kWaveSize = 24;
    };
}
