#pragma once

#include "../LayeredMaterialLayout.h"

namespace PKZFormat::TASM2::Xbox360
{
    inline constexpr LayeredMaterialLayout kMaterialLayout{16, 280, 44, 152, 112, 113, 64, 37, false, false, 0, 128};
    inline constexpr uint16_t kMeshVersion = 9;
    inline constexpr size_t kMeshMorphTableOffset = 32;
    inline constexpr uint32_t kPackedVertexUVs = 0x200;
    inline constexpr uint16_t kTextureDataVersion = 9;
    inline constexpr uint16_t kTextureMetadataVersion = 7;
    inline constexpr size_t kTextureDataPrefixSize = 24;
    inline constexpr size_t kInlineLowMipMetadataSize = 12;
    inline constexpr uint16_t kWorldPrimitiveVersion = 8;
    inline constexpr size_t kWorldPrimitiveSize = 76;
    inline constexpr char kAudioStreamFile[] = "Streams2.dat";

    struct ParamGraphLayout
    {
        static constexpr uint16_t kNodeVersion = 3;
        static constexpr size_t kNodeSize = 24;
    };

    struct CutsceneLayout
    {
        static constexpr uint16_t kHeaderVersion = 4;
        static constexpr uint16_t kActorsVersion = 3;
        static constexpr uint16_t kStreamHeaderVersion = 4;
        static constexpr size_t kActorSize = 24;
        static constexpr size_t kEventSize = 24;
        static constexpr size_t kStreamEntrySize = 16;
        static constexpr float kMorphWeightUnit = 100.f;
    };

    struct CameraTrackLayout
    {
        static constexpr uint32_t kVersion = 3;
        static constexpr uint32_t kTransformChannel = 0x231b5d4b;
        static constexpr uint32_t kPointChannel = 0x85e44fb8;
        static constexpr size_t kTransformSize = 64;
        static constexpr size_t kPointSize = 12;
    };

    struct EffectsLayout
    {
        static constexpr uint16_t kParticleVersion = 19;
        static constexpr uint16_t kMotionTrailVersion = 6;
        static constexpr size_t kParticleSize = 280;
        static constexpr size_t kParticleFrameSize = 36;
        static constexpr size_t kMotionTrailSize = 316;
    };

    struct AudioStreamEntryLayout
    {
        static constexpr size_t kSize = 32;
        static constexpr size_t kStreamOffset = 0;
        static constexpr size_t kResourceCRC = 8;
        static constexpr size_t kWaveOffset = 20;
        static constexpr size_t kWaveSize = 24;
    };
}
