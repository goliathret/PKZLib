#pragma once
#include "../BaseUtils/BUMatrix.h"
#include <array>
#include <cstdint>
#include <utility>
#include <vector>

using ANValue = std::array<float, 4>;
using RZMorphWeights = std::vector<std::pair<uint32_t, float>>;

// Decoded transforms, not a binary overlay of the engine's runtime objects.
struct CMTransforms
{
    ANValue translation{0, 0, 0, 0};
    ANValue rotation{0, 0, 0, 1};
    ANValue scale{1, 1, 1, 0};
    BUMatrix Matrix() const;
    BUMatrix InverseMatrix() const;
};
