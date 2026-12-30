#pragma once
#include <cstdint>
#include <vector>

namespace pkzlib::geometry_detail
{
inline constexpr uint16_t kRestart = 0xFFFF;

std::vector<uint16_t> MakeStrips(const std::vector<uint32_t>& triangles);
} // namespace pkzlib::geometry_detail
