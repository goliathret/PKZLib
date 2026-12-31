#pragma once

#include "../LayeredMaterialLayout.h"

namespace PKZFormat::TASM::PC
{
    inline constexpr LayeredMaterialLayout kMaterialLayout{9, 236, 44, 152, 104, 105, 64, 37, false, false, 0, 128};

    struct EffectsLayout
    {
        static constexpr uint16_t kParticleVersion = 16;
        static constexpr size_t kParticleSize = 252;
    };

    struct WorldLayout
    {
        static constexpr uint16_t kPrimitiveVersion = 9;
        static constexpr size_t kPrimitiveSize = 60;
        static constexpr uint16_t kObjectVersion = 14;
        static constexpr size_t kObjectLodSize = 20;
        static constexpr size_t kObjectMeshSize = 28;
        static constexpr uint16_t kInstanceVersion = 10;
    };
}
