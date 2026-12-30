#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "BUPng.h"

namespace BUImage
{
    using BUPng::Image;

    enum class Alpha
    {
        Coverage,
        Data,
    };

    Image New(uint32_t width, uint32_t height);

    Image Load(const std::string& path);

    Image Crop(const Image& image, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

    Image Trim(const Image& image);

    Image Resize(const Image& image, uint32_t width, uint32_t height, Alpha alpha = Alpha::Coverage);

    Image Halve(const Image& image, Alpha alpha = Alpha::Coverage);

    void Paste(Image& target, const Image& image, uint32_t x, uint32_t y);

    Image Transpose(const Image& image);

    Image Blur(const Image& image, uint32_t radius);

    Image Darken(const Image& image, float factor);

    Image Fit(const Image& image, uint32_t width, uint32_t height);
}
