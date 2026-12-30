#pragma once
#include "FitModel.h"

namespace pkzlib::fit
{
Model LoadModel(const std::vector<uint8_t>& glb, const std::string& path);
} // namespace pkzlib::fit
