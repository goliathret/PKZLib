#pragma once
#include <cstdint>
#include <vector>

namespace pkzlib::geometry_detail
{
// Ends a strip.
inline constexpr uint16_t kRestart = 0xFFFF;

// Makes strips with a restart between them, in an order that suits the memory of a graphics card. The game takes the
// corners x, y, z of the triangles in a strip as y, x, z and x, y, z in turns.
// Each triangle has three vertices below 0xFFFF, different from each other.
std::vector<uint16_t> MakeStrips(const std::vector<uint32_t>& triangles);
} // namespace pkzlib::geometry_detail
