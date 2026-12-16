#pragma once

#include "../LayeredMaterialLayout.h"

namespace PKZFormat::TASM::Xbox360
{
    inline constexpr LayeredMaterialLayout kMaterialLayout{13, 268, 44, 152, 104, 105, 64, 37, false, false, 0, 128};
    inline constexpr size_t kTextureDataPrefixSize = 16;
}

// more structs for cutscenes and such when I find the paks