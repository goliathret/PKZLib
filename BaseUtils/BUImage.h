#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "BUPng.h"

// Work on RGBA8 pictures before they become textures (BUImage.cpp).
namespace BUImage
{
    using BUPng::Image;

    // What the fourth channel is. Colours of clear pixels must not bleed into others, plain data has no such pixels.
    enum class Alpha
    {
        Coverage,
        Data,
    };

    Image New(uint32_t width, uint32_t height);

    // Reads a .png or the first level of a .dds.
    Image Load(const std::string& path);

    // Cuts a part out. It has to lie inside the picture.
    Image Crop(const Image& image, uint32_t x, uint32_t y, uint32_t width, uint32_t height);

    // Cuts away the clear border.
    Image Trim(const Image& image);

    Image Resize(const Image& image, uint32_t width, uint32_t height, Alpha alpha = Alpha::Coverage);

    // The next smaller mip level.
    Image Halve(const Image& image, Alpha alpha = Alpha::Coverage);

    // Copies a picture with its alpha into another one. It has to fit.
    void Paste(Image& target, const Image& image, uint32_t x, uint32_t y);

    Image Transpose(const Image& image);

    Image Blur(const Image& image, uint32_t radius);

    Image Darken(const Image& image, float factor);

    // Scales a picture without changing its shape and puts it in the middle of a clear one.
    Image Fit(const Image& image, uint32_t width, uint32_t height);
}
