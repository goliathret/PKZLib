#include "RZEffects.h"
#include "detail/AnimationReader.h"
#include "../Formats/TASM/PC.h"
#include "../Formats/TASM2/Xbox360.h"
#include <algorithm>

using pkzlib::animation_detail::Reader;
using PKZFormat::TASM2::Xbox360::EffectsLayout;
using PCEffectsLayout = PKZFormat::TASM::PC::EffectsLayout;

namespace
{
template<size_t N>
std::array<float, N> ReadFloats(Reader& reader)
{
    std::array<float, N> values;
    for (float& value : values)
        value = reader.F32();
    return values;
}

float Weight(float start, float end, float age)
{
    return end > start ? std::clamp((age - start) / (end - start), 0.f, 1.f) : 0.f;
}

template<size_t N>
std::array<float, N> Blend(const std::array<float, N>& left, const std::array<float, N>& right, float weight)
{
    std::array<float, N> result;
    for (size_t i = 0; i < N; ++i)
        result[i] = (1 - weight) * left[i] + weight * right[i];
    return result;
}
}

bool RZParticle::Matches(const CMChunk& chunk)
{
    if (chunk.GetMaskedID() != Particle_Resource)
        return false;
    return chunk.isLittleEndian ? chunk.version == PCEffectsLayout::kParticleVersion
                                : chunk.version == EffectsLayout::kParticleVersion && chunk.HasWideLength();
}

RZParticle RZParticle::Load(const CMChunk& chunk)
{
    const size_t size = chunk.isLittleEndian ? PCEffectsLayout::kParticleSize : EffectsLayout::kParticleSize;
    if (!Matches(chunk) || chunk.data.size() < size)
        throw std::runtime_error("Unsupported particle layout.");
    Reader reader(chunk.data, chunk.isLittleEndian);
    RZParticle particle{};
    particle.flags = reader.U32();
    particle.textureCRC = reader.U32();
    particle.lifetime = ReadFloats<2>(reader);
    for (size_t i = 1; i < particle.keys.size(); ++i)
        particle.keys[i].time = reader.F32();
    reader.Skip(8);
    for (auto& key : particle.keys)
        key.size = ReadFloats<2>(reader);
    for (auto& key : particle.keys)
        key.color = ReadFloats<4>(reader);
    reader.Skip(12);
    particle.frameCount = reader.U16();
    reader.Skip(2);
    particle.framesPerSecond = reader.F32();
    reader.Skip(4);
    for (auto& key : particle.keys)
        key.rotation = reader.F32();
    reader.at = size;
    const uint32_t storedFrames = particle.frameCount ? reader.U32() : 0;
    if (storedFrames != (reader.limit - reader.at) / EffectsLayout::kParticleFrameSize ||
        (reader.limit - reader.at) % EffectsLayout::kParticleFrameSize)
        throw std::runtime_error("Invalid particle atlas frame table.");
    for (uint32_t i = 0; i < storedFrames; ++i)
    {
        Frame frame;
        frame.index = reader.U32();
        if (frame.index >= particle.frameCount)
            throw std::runtime_error("Particle atlas frame index is out of range.");
        for (auto& point : frame.uv)
            point = ReadFloats<2>(reader);
        particle.frames.push_back(frame);
    }
    std::stable_sort(particle.frames.begin(), particle.frames.end(),
                     [](const Frame& a, const Frame& b) { return a.index < b.index; });
    return particle;
}

RZParticle::Key RZParticle::Sample(float age) const
{
    size_t right = 1;
    while (right + 1 < keys.size() && age > keys[right].time)
        ++right;
    const auto& a = keys[right - 1];
    const auto& b = keys[right];
    const float weight = Weight(a.time, b.time, age);
    return {age, (1 - weight) * a.rotation + weight * b.rotation, Blend(a.size, b.size, weight),
            Blend(a.color, b.color, weight)};
}

bool RZMotionTrail::Matches(const CMChunk& chunk)
{
    return chunk.GetMaskedID() == MotionTrail && chunk.version == EffectsLayout::kMotionTrailVersion;
}

RZMotionTrail RZMotionTrail::Load(const CMChunk& chunk)
{
    if (!Matches(chunk) || chunk.data.size() != EffectsLayout::kMotionTrailSize)
        throw std::runtime_error("Unsupported motion trail layout.");
    Reader reader(chunk.data, chunk.isLittleEndian);
    RZMotionTrail trail{};
    trail.flags = reader.U32();
    trail.textureCRC = reader.U32();
    trail.lifetime = reader.F32();
    trail.samplesPerSecond = reader.U32();
    trail.subdivisions = reader.U32();
    for (size_t i = 1; i < trail.times.size(); ++i)
        trail.times[i] = reader.F32();
    for (auto& channel : trail.channels)
        for (auto& key : channel)
            key = ReadFloats<4>(reader);
    trail.parameters = ReadFloats<7>(reader);
    return trail;
}

std::array<float, 4> RZMotionTrail::Sample(size_t channel, float age) const
{
    size_t right = 1;
    while (right + 1 < times.size() && age > times[right])
        ++right;
    const auto& keys = channels.at(channel);
    return Blend(keys[right - 1], keys[right], Weight(times[right - 1], times[right], age));
}
