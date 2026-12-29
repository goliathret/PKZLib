#include "BUImage.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iterator>
#include <stdexcept>

#include "BUDds.h"

#define STB_IMAGE_RESIZE_STATIC
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>

namespace BUImage
{
    Image New(uint32_t width, uint32_t height)
    {
        Image image;
        image.width = width;
        image.height = height;
        image.rgba.assign(size_t(width) * height * 4, 0);
        return image;
    }

    Image Load(const std::string& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            throw std::runtime_error("cannot open " + path);
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        try
        {
            if (bytes.size() < 4 || std::memcmp(bytes.data(), "DDS ", 4) != 0)
                return BUPng::Decode(bytes);
            const BUDds::Image dds = BUDds::Decode(bytes);
            Image image;
            image.width = dds.width;
            image.height = dds.height;
            image.rgba = BUDds::DecodeRGBA8(dds);
            return image;
        }
        catch (const std::exception& error)
        {
            throw std::runtime_error(path + ": " + error.what());
        }
    }

    Image Crop(const Image& image, uint32_t x, uint32_t y, uint32_t width, uint32_t height)
    {
        if (x > image.width || width > image.width - x || y > image.height || height > image.height - y)
            throw std::runtime_error("BUImage: the part lies outside the picture");
        Image out = New(width, height);
        for (uint32_t row = 0; row < height; ++row)
            std::memcpy(out.rgba.data() + size_t(row) * width * 4,
                        image.rgba.data() + (size_t(y + row) * image.width + x) * 4, size_t(width) * 4);
        return out;
    }

    Image Trim(const Image& image)
    {
        uint32_t left = image.width, top = image.height, right = 0, bottom = 0;
        for (uint32_t y = 0; y < image.height; ++y)
            for (uint32_t x = 0; x < image.width; ++x)
                if (image.rgba[(size_t(y) * image.width + x) * 4 + 3])
                {
                    left = std::min(left, x);
                    right = std::max(right, x + 1);
                    top = std::min(top, y);
                    bottom = y + 1;
                }
        return right > left ? Crop(image, left, top, right - left, bottom - top) : image;
    }

    Image Resize(const Image& image, uint32_t width, uint32_t height, Alpha alpha)
    {
        if (image.width == width && image.height == height)
            return image;
        Image out = New(width, height);
        const stbir_pixel_layout layout = alpha == Alpha::Coverage ? STBIR_RGBA : STBIR_4CHANNEL;
        if (!stbir_resize(image.rgba.data(), int(image.width), int(image.height), 0, out.rgba.data(), int(width),
                          int(height), 0, layout, STBIR_TYPE_UINT8, STBIR_EDGE_CLAMP, STBIR_FILTER_CATMULLROM))
            throw std::runtime_error("BUImage: the picture cannot be resized");
        return out;
    }

    Image Halve(const Image& image, Alpha alpha)
    {
        Image out = New(std::max(1u, image.width / 2), std::max(1u, image.height / 2));
        for (uint32_t y = 0; y < out.height; ++y)
            for (uint32_t x = 0; x < out.width; ++x)
            {
                uint32_t colour[3] = {}, sum = 0;
                for (uint32_t i = 0; i < 4; ++i)
                {
                    const uint32_t sx = std::min(x * 2 + (i & 1), image.width - 1);
                    const uint32_t sy = std::min(y * 2 + (i >> 1), image.height - 1);
                    const uint8_t* p = image.rgba.data() + (size_t(sy) * image.width + sx) * 4;
                    const uint32_t weight = alpha == Alpha::Coverage ? p[3] : 1;
                    for (int c = 0; c < 3; ++c)
                        colour[c] += p[c] * weight;
                    sum += p[3];
                }
                const uint32_t weights = alpha == Alpha::Coverage ? sum : 4;
                uint8_t* q = out.rgba.data() + (size_t(y) * out.width + x) * 4;
                for (int c = 0; c < 3; ++c)
                    q[c] = weights ? uint8_t((colour[c] + weights / 2) / weights) : uint8_t(0);
                q[3] = uint8_t((sum + 2) / 4);
            }
        return out;
    }

    void Paste(Image& target, const Image& image, uint32_t x, uint32_t y)
    {
        if (x > target.width || image.width > target.width - x || y > target.height ||
            image.height > target.height - y)
            throw std::runtime_error("BUImage: the picture does not fit into the other one");
        for (uint32_t row = 0; row < image.height; ++row)
            std::memcpy(target.rgba.data() + (size_t(y + row) * target.width + x) * 4,
                        image.rgba.data() + size_t(row) * image.width * 4, size_t(image.width) * 4);
    }

    Image Transpose(const Image& image)
    {
        Image out = New(image.height, image.width);
        for (uint32_t y = 0; y < image.height; ++y)
            for (uint32_t x = 0; x < image.width; ++x)
                std::memcpy(out.rgba.data() + (size_t(x) * out.width + y) * 4,
                            image.rgba.data() + (size_t(y) * image.width + x) * 4, 4);
        return out;
    }

    Image Blur(const Image& image, uint32_t radius)
    {
        if (!radius || image.rgba.empty())
            return image;
        constexpr int kPassesPerAxis = 3;
        Image out = image;
        const int64_t reach = radius, size = 2 * reach + 1;
        for (int pass = 0; pass < 2 * kPassesPerAxis; ++pass)
        {
            Image next = New(out.width, out.height);
            const int64_t last = int64_t(out.width) - 1;
            for (uint32_t y = 0; y < out.height; ++y)
            {
                const uint8_t* row = out.rgba.data() + size_t(y) * out.width * 4;
                uint8_t* target = next.rgba.data() + size_t(y) * out.width * 4;
                for (int c = 0; c < 4; ++c)
                {
                    const auto at = [&](int64_t x) { return int64_t(row[std::clamp<int64_t>(x, 0, last) * 4 + c]); };
                    int64_t sum = 0;
                    for (int64_t x = -reach; x <= reach; ++x)
                        sum += at(x);
                    for (int64_t x = 0; x <= last; ++x)
                    {
                        target[x * 4 + c] = uint8_t((sum + size / 2) / size);
                        sum += at(x + reach + 1) - at(x - reach);
                    }
                }
            }
            out = Transpose(next);
        }
        return out;
    }

    Image Darken(const Image& image, float factor)
    {
        Image out = image;
        for (size_t i = 0; i < out.rgba.size(); ++i)
            if (i % 4 != 3)
                out.rgba[i] = uint8_t(std::clamp(std::lround(out.rgba[i] * factor), 0l, 255l));
        return out;
    }

    Image Fit(const Image& image, uint32_t width, uint32_t height)
    {
        const double scale = std::min(double(width) / image.width, double(height) / image.height);
        const uint32_t w = std::clamp(uint32_t(std::lround(image.width * scale)), 1u, width);
        const uint32_t h = std::clamp(uint32_t(std::lround(image.height * scale)), 1u, height);
        Image out = New(width, height);
        Paste(out, Resize(image, w, h), (width - w) / 2, (height - h) / 2);
        return out;
    }
}
