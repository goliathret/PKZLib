#pragma once
#include "../Package/CMChunk.h"
#include <array>

struct RZParticle
{
    struct Key
    {
        float time, rotation;
        std::array<float, 2> size;
        std::array<float, 4> color;
    };
    struct Frame
    {
        uint32_t index;
        std::array<std::array<float, 2>, 4> uv;
    };

    uint32_t flags, textureCRC;
    std::array<float, 2> lifetime;
    std::array<Key, 4> keys;
    uint16_t frameCount;
    float framesPerSecond;
    std::vector<Frame> frames;

    static bool Matches(const CMChunk& chunk);
    static RZParticle Load(const CMChunk& chunk);
    Key Sample(float age) const;
};

struct RZMotionTrail
{
    uint32_t flags, textureCRC;
    float lifetime;
    uint32_t samplesPerSecond, subdivisions;
    std::array<float, 4> times;
    std::array<std::array<std::array<float, 4>, 4>, 4> channels;
    std::array<float, 7> parameters;

    static bool Matches(const CMChunk& chunk);
    static RZMotionTrail Load(const CMChunk& chunk);
    std::array<float, 4> Sample(size_t channel, float age) const;
};
