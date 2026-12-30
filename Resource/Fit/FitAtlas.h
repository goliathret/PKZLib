#pragma once
#include "FitModel.h"

namespace pkzlib::fit
{
struct Atlas
{
    BUImage::Image color, normal, specular;
};

Atlas BakeAtlas(Model& model, uint32_t size);
} // namespace pkzlib::fit
