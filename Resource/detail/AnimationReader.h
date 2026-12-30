#pragma once
#include "AnimationMath.h"
#include "../../Package/CMChunk.h"
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace pkzlib::animation_detail
{
struct Reader
{
    const std::vector<uint8_t>& data;
    bool little;
    size_t at = 0, limit;
    Reader(const std::vector<uint8_t>& bytes, bool le) : data(bytes), little(le), limit(bytes.size()) {}
    void Require(size_t n) const
    {
        if (at > limit || n > limit - at)
            throw std::runtime_error("Animation data is truncated.");
    }
    void Skip(size_t n)
    {
        Require(n);
        at += n;
    }
    void Align(size_t n) { Skip((n - at % n) % n); }
    uint8_t U8()
    {
        Require(1);
        return data[at++];
    }
    uint16_t U16()
    {
        uint16_t a = U8(), b = U8();
        return little ? a | (b << 8) : (a << 8) | b;
    }
    uint32_t U32()
    {
        uint32_t a = U16(), b = U16();
        return little ? a | (b << 16) : (a << 16) | b;
    }
    float F32()
    {
        const uint32_t bits = U32();
        float value;
        std::memcpy(&value, &bits, 4);
        if (!std::isfinite(value))
            throw std::runtime_error("Animation contains a non-finite value.");
        return value;
    }
};

constexpr size_t kFrameHeader = 12, kBoundsSize = 36;
constexpr uint8_t kHasBounds = 1, kHasCamera = 2;
constexpr uint8_t kLastFrame = 255;
constexpr uint16_t kScaleIsOne = 256, kTranslationByte = 0x2000;

enum class ChannelKind
{
    Scale,
    Translation,
    Rotation
};
struct ChannelFlags
{
    uint16_t from, to, timed, half;
};
inline ChannelFlags GetFlags(ChannelKind kind)
{
    if (kind == ChannelKind::Scale)
        return {16, 32, 64, 128};
    return kind == ChannelKind::Translation ? ChannelFlags{1, 2, 4, 8} : ChannelFlags{512, 1024, 2048, 0};
}

inline uint16_t ReadTrackFlags(Reader& reader, uint8_t control)
{
    if (!control)
    {
        reader.Align(2);
        return reader.U16();
    }
    if ((control & 3) == 1)
        return (control & 124) << 2;
    if ((control & 3) == 2)
        return (control & 28) << 7;
    if ((control & 3) == 3)
        return ((control & 60) >> 2) | ((control & 64) << 7);
    throw std::runtime_error("Unknown animation track encoding.");
}

inline const CMChunk* Find(const CMChunk& chunk, uint32_t id)
{
    if (chunk.GetMaskedID() == id)
        return &chunk;
    for (const auto& child : chunk.children)
        if (auto* found = Find(child, id))
            return found;
    return nullptr;
}
} // namespace pkzlib::animation_detail
