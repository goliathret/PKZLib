#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS   // stb_image_write uses sprintf
#endif

#include "BUPng.h"

#include <climits>
#include <stdexcept>
#include <string>

#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#define STBI_WRITE_NO_STDIO
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

namespace BUPng
{
    namespace
    {
        void Append(void* context, void* data, int size)
        {
            auto* bytes = static_cast<const uint8_t*>(data);
            auto* out = static_cast<std::vector<uint8_t>*>(context);
            out->insert(out->end(), bytes, bytes + size);
        }

        void CheckSize(uint32_t width, uint32_t height)
        {
            if (!width || !height || width > INT_MAX / 4 || height > INT_MAX / 4 / width)
                throw std::runtime_error("BUPng: invalid image size");
        }
    }

    std::vector<uint8_t> EncodeRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height)
    {
        CheckSize(width, height);
        std::vector<uint8_t> out;
        if (!stbi_write_png_to_func(Append, &out, int(width), int(height), 4, rgba, int(width) * 4))
            throw std::runtime_error("BUPng: PNG encoding failed");
        return out;
    }

    std::vector<uint8_t> EncodeBmpRGBA8(const uint8_t* rgba, uint32_t width, uint32_t height)
    {
        CheckSize(width, height);
        std::vector<uint8_t> out;
        if (!stbi_write_bmp_to_func(Append, &out, int(width), int(height), 4, rgba))
            throw std::runtime_error("BUPng: BMP encoding failed");
        return out;
    }

    Image Decode(const uint8_t* bytes, size_t size)
    {
        if (size > size_t(INT_MAX))
            throw std::runtime_error("BUPng: file too large");
        if (size >= 12 && std::string(bytes, bytes + 4) == "RIFF" && std::string(bytes + 8, bytes + 12) == "WEBP")
            throw std::runtime_error("BUPng: WebP is not supported, save the picture as PNG or JPEG first");
        int width = 0, height = 0, channels = 0;
        stbi_uc* pixels = stbi_load_from_memory(bytes, int(size), &width, &height, &channels, 4);
        if (!pixels)
            throw std::runtime_error(std::string("BUPng: ") + stbi_failure_reason());
        Image img;
        img.width = uint32_t(width);
        img.height = uint32_t(height);
        img.rgba.assign(pixels, pixels + size_t(width) * size_t(height) * 4);
        stbi_image_free(pixels);
        return img;
    }
}
