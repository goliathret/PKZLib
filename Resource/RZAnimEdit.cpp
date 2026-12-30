#include "RZAnimEdit.h"
#include "../BaseUtils/BUCRC.h"
#include "../Package/PKChunkBuilders.h"
#include "detail/AnimationReader.h"
#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <unordered_map>

using namespace pkzlib::animation_detail;

namespace
{
using Segment = RZHAnim::Segment;

constexpr size_t kFrameHeader = 12;
constexpr size_t kBoundsSize = 36;
constexpr uint8_t kHasBounds = 1, kHasCamera = 2;
constexpr uint8_t kLastFrame = 255;
constexpr size_t kLongestSegment = 255;
constexpr uint32_t kNoOffset = 0;
constexpr int kMorphZero = 100, kMorphMost = 200;
constexpr float kMorphUnit = .01f;

enum Bits : uint16_t
{
    kMoveFrom = 1,
    kMoveTo = 2,
    kMoveTimed = 4,
    kMoveHalf = 8,
    kScaleFrom = 16,
    kScaleTo = 32,
    kScaleTimed = 64,
    kScaleHalf = 128,
    kScaleIsOne = 256,
    kTurnFrom = 512,
    kTurnTo = 1024,
    kTurnTimed = 2048,
    kScaleBits = 0x1F0,
    kTurnBits = 0xE00,
};

ANValue Multiply(const ANValue& a, const ANValue& b)
{
    return {
        a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1], a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
        a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3], a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

ANValue Rotate(const ANValue& q, const ANValue& v)
{
    const ANValue turned = Multiply(Multiply(q, {v[0], v[1], v[2], 0}), {-q[0], -q[1], -q[2], q[3]});
    return {turned[0], turned[1], turned[2], v[3]};
}

ANValue TurnAround(const ANValue& axis, float degrees)
{
    const float half = degrees * 3.14159265f / 360.f;
    const float sine = std::sin(half) / std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    return {axis[0] * sine, axis[1] * sine, axis[2] * sine, std::cos(half)};
}

uint32_t ToSteps(float time, float interval)
{
    return static_cast<uint32_t>(std::lround(std::max(time, 0.f) / interval));
}

// Which segment a time is in, as the reader sees it.
Segment At(const std::vector<Segment>& keys, float time)
{
    auto next =
        std::upper_bound(keys.begin(), keys.end(), time, [](float t, const Segment& key) { return t < key.start; });
    return next == keys.begin() ? keys.front() : *std::prev(next);
}

ANValue Blend(const Segment& key, float time, bool rotation)
{
    if (!key.interpolate || key.end <= key.start)
        return key.interpolate ? key.to : key.from;
    const float t = std::clamp((time - key.start) / (key.end - key.start), 0.f, 1.f);
    ANValue a = key.from, b = key.to;
    float left = 1 - t, right = t;
    if (rotation)
    {
        float dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
        if (dot < 0)
        {
            for (float& x : b)
                x = -x;
            dot = -dot;
        }
        if (dot < .9995f)
        {
            const float angle = std::acos(std::min(dot, 1.f));
            left = std::sin((1 - t) * angle) / std::sin(angle);
            right = std::sin(t * angle) / std::sin(angle);
        }
    }
    ANValue value{};
    for (int i = 0; i < 4; ++i)
        value[i] = left * a[i] + right * b[i];
    return rotation ? Normalize(value) : value;
}

// Between the four values of two bounds.
ANValue Mix(const Segment& key, float time) { return Blend(key, time, false); }

std::vector<Segment> Slice(const std::vector<Segment>& keys, float start, float end, bool rotation)
{
    std::vector<Segment> out;
    for (size_t i = 0; i < keys.size(); ++i)
    {
        const Segment& key = keys[i];
        const float until = i + 1 < keys.size() ? keys[i + 1].start : std::max(end, key.start);
        const bool isLast = i + 1 == keys.size();
        if ((until <= start && !isLast) || key.start >= end)
            continue;
        Segment part = key;
        part.start = std::max(key.start, start);
        part.end = std::min(key.end, end);
        part.from = Blend(key, part.start, rotation);
        part.to = Blend(key, part.end, rotation);
        if (part.end <= part.start)
        {
            part.end = part.start;
            part.from = part.to;
            part.interpolate = false;
        }
        part.start -= start;
        part.end -= start;
        out.push_back(part);
    }
    return out;
}

void MoveInTime(std::vector<Segment>& keys, float seconds)
{
    for (Segment& key : keys)
    {
        key.start += seconds;
        key.end += seconds;
    }
}

// Where a track has its bone, without the scale.
struct Place
{
    ANValue move{0, 0, 0, 0}, turn{0, 0, 0, 1};

    static Place At(const RZHAnim::Track& track, float time)
    {
        Place place;
        if (!track.translation.empty())
            place.move = Blend(::At(track.translation, time), time, false);
        if (!track.rotation.empty())
            place.turn = Normalize(Blend(::At(track.rotation, time), time, true));
        return place;
    }
    // What brings this place back to the origin.
    Place Back() const
    {
        const ANValue turned{-turn[0], -turn[1], -turn[2], turn[3]}, moved = Rotate(turned, move);
        return {{-moved[0], -moved[1], -moved[2], 0}, turned};
    }
    ANValue Apply(const ANValue& value) const
    {
        const ANValue turned = Rotate(turn, value);
        return {turned[0] + move[0], turned[1] + move[1], turned[2] + move[2], value[3]};
    }
    // This place, and from there the other one.
    Place operator*(const Place& other) const { return {Apply(other.move), Normalize(Multiply(turn, other.turn))}; }

    void Apply(RZHAnim::Track& track, float duration) const
    {
        if (track.translation.empty() && Dot(move, move) > 0)
            track.translation.push_back({0, duration, {}, {}, false});
        if (track.rotation.empty() && std::abs(turn[3]) < .999999f)
            track.rotation.push_back({0, duration, {0, 0, 0, 1}, {0, 0, 0, 1}, false});
        for (Segment& key : track.translation)
        {
            key.from = Apply(key.from);
            key.to = Apply(key.to);
        }
        for (Segment& key : track.rotation)
        {
            key.from = Multiply(turn, key.from);
            key.to = Multiply(turn, key.to);
        }
    }

private:
    static float Dot(const ANValue& a, const ANValue& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
};

void Resample(std::vector<Segment>& keys, float duration, float interval, bool rotation)
{
    if (keys.empty())
        return;
    const uint32_t steps = std::max(ToSteps(duration, interval), 1u);
    std::vector<Segment> out;
    for (uint32_t i = 0; i < steps; ++i)
    {
        Segment key;
        key.start = i * interval;
        key.end = std::min((i + 1) * interval, duration);
        key.from = Blend(At(keys, key.start), key.start, rotation);
        key.to = Blend(At(keys, key.end), key.end, rotation);
        key.interpolate = true;
        out.push_back(key);
    }
    keys = std::move(out);
}

// Half a unit of the numbers that a package has, so that nothing visible gets lost.
constexpr float kMoveTolerance = 1.6e-4f, kTurnTolerance = 5e-5f, kScaleTolerance = 5e-5f;

// The cosine of half the turn between the ends of a piece, so about 170 degrees.
constexpr float kFarthestTurn = .09f;

float Dot(const ANValue& a, const ANValue& b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3]; }

float Distance(const ANValue& a, const ANValue& b, bool rotation)
{
    float most = 0;
    const float sign = rotation && Dot(a, b) < 0 ? -1.f : 1.f;
    for (int i = 0; i < 4; ++i)
        most = std::max(most, std::abs(a[i] - sign * b[i]));
    return most;
}

// Makes the longest straight pieces out of a value for each frame, the opposite of sampling them.
std::vector<Segment> Reduce(const std::vector<ANValue>& values, float interval, float tolerance, bool rotation)
{
    std::vector<Segment> keys;
    const size_t last = values.size() - 1;
    for (size_t at = 0; at < std::max<size_t>(last, 1);)
    {
        // As long as it stays the same.
        size_t end = at;
        while (end < last && Distance(values[at], values[end + 1], rotation) <= tolerance)
            ++end;
        const size_t still = end;
        end = std::max(at + 1, still);
        const auto fits = [&](size_t to)
        {
            // Half a turn could go either way round, and rounding would decide which.
            if (rotation && std::abs(Dot(values[at], values[to])) < kFarthestTurn)
                return false;
            const Segment piece{at * interval, to * interval, values[at], values[to], true};
            for (size_t i = at + 1; i < to; ++i)
                if (Distance(Blend(piece, i * interval, rotation), values[i], rotation) > tolerance)
                    return false;
            return true;
        };
        while (end < last && end - at < kLongestSegment && fits(end + 1))
            ++end;
        if (still == last || (still > at && still == end))
        {
            keys.push_back({at * interval, end * interval, values[at], values[at], false});
            at = end;
            continue;
        }
        keys.push_back({at * interval, end * interval, values[at], values[end], true});
        at = end;
    }
    return keys;
}

class FrameWriter
{
public:
    FrameWriter(CMChunk& chunk) : chunk(chunk) {}

    void Align(size_t n)
    {
        while (chunk.data.size() % n)
            chunk.Append<uint8_t>(0);
    }
    void Patch32(size_t at, uint32_t value)
    {
        for (size_t i = 0; i < 4; ++i)
            chunk.data[at + i] = uint8_t(value >> (chunk.isLittleEndian ? 8 * i : 24 - 8 * i));
    }

    CMChunk& chunk;
};

struct Quantized
{
    std::array<int16_t, 4> half{};
    std::array<float, 3> full{};
    bool isHalf = true;
};

enum class Kind
{
    Scale,
    Translation,
    Rotation
};

uint8_t ToMorphByte(float weight)
{
    return static_cast<uint8_t>(std::clamp<long>(std::lround(weight / kMorphUnit) + kMorphZero, 0, kMorphMost));
}

int16_t ToInt16(float value, float one)
{
    return static_cast<int16_t>(std::clamp(std::lround(value * one), -32767l, 32767l));
}

Quantized Quantize(const ANValue& value, Kind kind)
{
    Quantized out;
    if (kind == Kind::Rotation)
    {
        const ANValue q = Normalize(value);
        for (int i = 0; i < 4; ++i)
            out.half[i] = ToInt16(q[i], 32767.f);
        return out;
    }
    const float one = kind == Kind::Translation ? 32767.f / 10.f : 16383.f;
    for (int i = 0; i < 3; ++i)
    {
        if (!std::isfinite(value[i]))
            throw std::runtime_error("Animation contains a non-finite value.");
        out.isHalf &= std::abs(value[i] * one) <= 32767.f;
        out.full[i] = value[i];
        out.half[i] = ToInt16(value[i], one);
    }
    return out;
}

bool IsSame(const Quantized& a, const Quantized& b, Kind kind)
{
    if (kind == Kind::Rotation)
    {
        return a.half == b.half;
    }
    return a.isHalf && b.isHalf ? a.half == b.half : !a.isHalf && !b.isHalf && a.full == b.full;
}

struct Key
{
    uint32_t start = 0, steps = 0;
    ANValue from{}, to{};
};

std::vector<Key> ToKeys(const std::vector<Segment>& segments, Kind kind, uint32_t last, float interval)
{
    std::vector<Key> keys;
    for (const Segment& segment : segments)
    {
        Key key{ToSteps(segment.start, interval), 0, segment.from, segment.to};
        if (key.start >= last && !(keys.empty() && last == 0))
            continue;
        const uint32_t end = std::min(ToSteps(segment.end, interval), last);
        if (segment.interpolate && end <= key.start)
            key.from = key.to; // a jump, after which the game has the second value
        const Quantized from = Quantize(key.from, kind), to = Quantize(key.to, kind);
        if (segment.interpolate && end > key.start && !IsSame(from, to, kind))
            key.steps = end - key.start;
        while (key.steps > kLongestSegment)
        {
            Segment whole = segment;
            Key part = key;
            part.steps = kLongestSegment;
            whole.start = key.start * interval;
            whole.end = (key.start + key.steps) * interval;
            whole.from = key.from;
            part.to = Blend(whole, (key.start + kLongestSegment) * interval, kind == Kind::Rotation);
            keys.push_back(part);
            key.start += kLongestSegment;
            key.steps -= kLongestSegment;
            key.from = part.to;
        }
        if (!keys.empty() && keys.back().start == key.start)
            keys.back() = key;
        else
            keys.push_back(key);
    }
    return keys;
}

struct Channel
{
    Kind kind;
    std::vector<Key> keys;
    size_t next = 0;
    std::optional<Quantized> before; // what the game still knows from the key before

    static uint16_t Bit(Kind kind, uint16_t move, uint16_t scale, uint16_t turn)
    {
        return kind == Kind::Translation ? move : kind == Kind::Scale ? scale : turn;
    }

    const Key* Take(uint32_t step) { return next < keys.size() && keys[next].start == step ? &keys[next++] : nullptr; }

    uint16_t Marks(const Key& key) const
    {
        uint16_t bits = 0;
        const Quantized from = Quantize(key.from, kind), to = Quantize(key.to, kind);
        const bool isOne = kind == Kind::Scale && from.isHalf && from.half[0] == 16383 && from.half[1] == 16383 &&
                           from.half[2] == 16383;
        if (key.steps == 0 || !before || !IsSame(*before, from, kind))
            bits |= Bit(kind, kMoveFrom, kScaleFrom, kTurnFrom) | (isOne ? kScaleIsOne : 0);
        if (key.steps > 0)
            bits |= Bit(kind, kMoveTo, kScaleTo, kTurnTo);
        if (key.steps > 1)
            bits |= Bit(kind, kMoveTimed, kScaleTimed, kTurnTimed);
        const bool writesFrom = (bits & Bit(kind, kMoveFrom, kScaleFrom, kTurnFrom)) && !isOne;
        if (kind != Kind::Rotation && (!writesFrom || from.isHalf) && (key.steps == 0 || to.isHalf))
            bits |= Bit(kind, kMoveHalf, kScaleHalf, 0);
        return bits;
    }

    void Write(FrameWriter& out, const Key& key, uint16_t bits)
    {
        const bool isHalf = kind == Kind::Rotation || (bits & Bit(kind, kMoveHalf, kScaleHalf, 0));
        const auto put = [&](const Quantized& value)
        {
            out.Align(isHalf ? 2 : 4);
            for (int i = 0; i < (kind == Kind::Rotation ? 4 : 3); ++i)
            {
                if (isHalf)
                    out.chunk.Append<int16_t>(value.half[i]);
                else
                    out.chunk.Append<float>(value.full[i]);
            }
        };
        if ((bits & Bit(kind, kMoveFrom, kScaleFrom, kTurnFrom)) && !(kind == Kind::Scale && (bits & kScaleIsOne)))
            put(Quantize(key.from, kind));
        if (key.steps > 0)
            put(Quantize(key.to, kind));
        if (key.steps > 1)
            out.chunk.Append<uint8_t>(static_cast<uint8_t>(key.steps));
        before = Quantize(key.steps > 0 ? key.to : key.from, kind);
    }
};

void WriteMarks(FrameWriter& out, uint16_t bits, uint8_t index)
{
    uint8_t control = 0;
    if (!(bits & ~kScaleBits))
        control = static_cast<uint8_t>(bits >> 2 | 1);
    else if (!(bits & ~kTurnBits))
        control = static_cast<uint8_t>(bits >> 7 | 2);
    else if (!(bits & ~15))
        control = static_cast<uint8_t>(bits << 2 | 3);
    out.chunk.Append<uint8_t>(control);
    out.chunk.Append<uint8_t>(index);
    if (!control)
    {
        out.Align(2);
        out.chunk.Append<uint16_t>(bits);
    }
}

const CMChunk* FindResource(const CMChunk& chunk, uint32_t crc)
{
    if (chunk.GetMaskedID() == GenSub_Resource)
    {
        const CMChunk* header = chunk.FindChild(GenSub_ResourceHeader);
        if (!header)
            return nullptr;
        const CMChunkResourceHeader parsed(*header);
        return parsed.GetResourceType() == kCMResourceType_HAnim && parsed.GetCRC() == crc ? &chunk : nullptr;
    }
    for (const CMChunk& child : chunk.children)
        if (const CMChunk* found = FindResource(child, crc))
            return found;
    return nullptr;
}

// The game takes row and track by the same index and never looks at the index in the table. The exporter of
// the game sorts both by CRC.
std::vector<const RZHAnim::Track*> InTableOrder(const RZHAnim& clip)
{
    std::vector<const RZHAnim::Track*> tracks;
    for (const RZHAnim::Track& track : clip.tracks)
        tracks.push_back(&track);
    std::sort(tracks.begin(), tracks.end(),
              [](const RZHAnim::Track* a, const RZHAnim::Track* b) { return a->boneCRC < b->boneCRC; });
    return tracks;
}

bool Mentions(const std::vector<uint8_t>& parameters, uint32_t crc, bool little)
{
    for (size_t at = 12; at + 4 <= parameters.size(); at += 4)
    {
        uint32_t word = 0;
        for (size_t i = 0; i < 4; ++i)
            word |= uint32_t(parameters[at + i]) << (little ? 8 * i : 24 - 8 * i);
        if (word == crc)
            return true;
    }
    return false;
}

// Track marks as the reader and the writer know them, from their short or long form.
uint16_t ReadMarks(Reader& r)
{
    const uint8_t control = r.U8();
    r.U8();
    if (!control)
    {
        r.Align(2);
        return r.U16();
    }
    if ((control & 3) == 1)
        return (control & 124) << 2;
    if ((control & 3) == 2)
        return (control & 28) << 7;
    return ((control & 60) >> 2) | ((control & 64) << 7);
}

void SkipTrack(Reader& r)
{
    const uint16_t bits = ReadMarks(r);
    const auto skip = [&](uint16_t from, uint16_t to, uint16_t timed, size_t align, size_t length, bool one)
    {
        for (const uint16_t bit : {from, to})
        {
            if ((bits & bit) && !(bit == from && one))
            {
                r.Align(align);
                r.Skip(length);
            }
        }
        if ((bits & timed) && (bits & (from | to)))
            r.Skip(1);
    };
    const bool scaleHalf = bits & kScaleHalf, moveHalf = bits & kMoveHalf, moveByte = bits & 0x2000;
    skip(kScaleFrom, kScaleTo, kScaleTimed, scaleHalf ? 2 : 4, scaleHalf ? 6 : 12, bits & kScaleIsOne);
    skip(kMoveFrom, kMoveTo, kMoveTimed, moveByte ? 1 : moveHalf ? 2 : 4, moveByte ? 3 : moveHalf ? 6 : 12, false);
    skip(kTurnFrom, kTurnTo, kTurnTimed, 2, 8, false);
}
} // namespace

RZAnimEdit RZAnimEdit::Load(const PKPackage& package, const CMChunk& resource)
{
    RZAnimEdit edit;
    edit.clip = RZHAnim::Load(package, resource);
    const CMChunkResourceHeader header(*resource.FindChild(GenSub_ResourceHeader));
    if (header.bWideOffset || header.version != 5)
        throw std::runtime_error("Only animations of Edge of Time can be changed.");
    edit.crc = header.GetCRC();
    edit.languageMask = header.GetLanguageMask();
    edit.littleEndian = package.isLittleEndian;
    const RZAnimInfo& info = edit.clip.info;
    if (info.displacementBone < edit.clip.tracks.size())
        edit.moveBone = edit.clip.tracks[info.displacementBone].boneCRC;
    if (const CMChunk* references = resource.FindChild(GenSub_RefResourceArray))
    {
        Reader r(references->data, edit.littleEndian);
        while (r.at + 8 <= r.data.size())
        {
            const uint32_t type = r.U32();
            edit.references.push_back({type, r.U32()});
        }
    }
    size_t buffers = 0;
    for (const CMChunk& child : package.FindRootAtOffset(header.GetDataOffset())->children)
    {
        Reader r(child.data, edit.littleEndian);
        switch (child.GetMaskedID())
        {
        case HAnim_Events: edit.ReadEvents(child); break;
        case HAnim_MorphCRC:
            for (uint32_t i = 0; i < info.morphCount; ++i)
            {
                const uint32_t crc = r.U32();
                if (r.U32() != i)
                    throw std::runtime_error("The morphs of the animation are in an unknown order.");
                edit.clip.morphTracks.push_back({crc, {}});
            }
            break;
        case HAnim_Resource:
            edit.ReadExtras(child);
            ++buffers;
            break;
        case HAnim_BlendInfo: edit.blendInfo = child.data; break;
        }
    }
    if (buffers != 1)
        throw std::runtime_error("Only animations with one keyframe buffer can be changed.");
    return edit;
}

RZAnimEdit RZAnimEdit::Load(const PKPackage& package, uint32_t crc)
{
    for (const CMChunk& root : package.rootChunks)
        if (const CMChunk* resource = FindResource(root, crc))
            return Load(package, *resource);
    throw std::runtime_error("The package does not have this animation.");
}

std::vector<RZAnimEdit> RZAnimEdit::LoadAll(const PKPackage& package)
{
    std::vector<RZAnimEdit> clips;
    const auto visit = [&](const auto& self, const CMChunk& chunk) -> void
    {
        if (chunk.GetMaskedID() != Gen_HAnimLibrary)
        {
            for (const CMChunk& child : chunk.children)
                self(self, child);
            return;
        }
        for (const CMChunk& resource : chunk.children)
        {
            const CMChunk* const header = resource.FindChild(GenSub_ResourceHeader);
            if (header && CMChunkResourceHeader(*header).GetResourceType() == kCMResourceType_HAnim)
                clips.push_back(Load(package, resource));
        }
    };
    for (const CMChunk& root : package.rootChunks)
        visit(visit, root);
    return clips;
}

void RZAnimEdit::ReadEvents(const CMChunk& chunk)
{
    // One table with the times, and then the parameters of each event in the same order.
    std::vector<const CMChunk*> parameters;
    for (const CMChunk& child : chunk.children)
    {
        if (child.GetMaskedID() != HAnim_EventsHeader)
        {
            parameters.push_back(&child);
            continue;
        }
        if (!events.empty() || child.version != 2 || child.data.size() % 12 != 0)
            throw std::runtime_error("The events of the animation have an unknown form.");
        Reader r(child.data, littleEndian);
        while (r.at < r.data.size())
        {
            Event event;
            event.time = r.F32();
            event.type = r.U32();
            event.flags = r.U32();
            events.push_back(std::move(event));
        }
    }
    if (parameters.size() != events.size())
        throw std::runtime_error("Not every event of the animation has parameters.");
    for (size_t i = 0; i < events.size(); ++i)
    {
        if (parameters[i]->GetMaskedID() != GenSub_ParamBlock || parameters[i]->version != 6)
            throw std::runtime_error("The parameters of an event have an unknown form.");
        Reader r(parameters[i]->data, littleEndian);
        events[i].key = r.U32();
        events[i].parameters.assign(r.data.begin() + r.at, r.data.end());
    }
}

void RZAnimEdit::ReadExtras(const CMChunk& buffer)
{
    Reader r(buffer.data, littleEndian);
    while (r.at < r.data.size())
    {
        const float time = r.F32();
        const uint16_t count = r.U16();
        const uint8_t flags = r.U8(), morphs = r.U8();
        const uint32_t size = r.U32();
        r.Require(size);
        const size_t end = r.at + size;
        if (morphs == kLastFrame)
            break;
        if (flags & kHasBounds)
        {
            Bounds sphere;
            sphere.start = time;
            for (float& value : sphere.from)
                value = r.F32();
            for (float& value : sphere.to)
                value = r.F32();
            sphere.end = r.F32();
            bounds.push_back(sphere);
        }
        if (flags & kHasCamera)
        {
            const size_t begin = r.at;
            const uint32_t curves = r.U32();
            if (curves & 0x800)
                r.Skip(4);
            for (uint32_t bit = 1; bit <= 0x40; bit <<= 1)
                if (curves & bit)
                    r.Skip(12);
            camera.emplace_back(time, std::vector<uint8_t>(r.data.begin() + begin, r.data.begin() + r.at));
        }
        if (morphs)
        {
            for (uint16_t i = 0; i < count; ++i)
                SkipTrack(r);
            r.Align(4);
            for (uint8_t i = 0; i < morphs; ++i)
            {
                const uint8_t index = r.U8(), steps = r.U8();
                const float from = (int(r.U8()) - kMorphZero) * kMorphUnit;
                const float to = (int(r.U8()) - kMorphZero) * kMorphUnit;
                if (index >= clip.morphTracks.size() || r.at > end)
                    throw std::runtime_error("Animation morph keys do not match the frame.");
                clip.morphTracks[index].weights.push_back(
                    {time, time + steps * clip.info.interval, {from, 0, 0, 0}, {to, 0, 0, 0}, true});
            }
        }
        r.at = end;
    }
}

void RZAnimEdit::Rename(const std::string& name)
{
    if (name.size() >= CMChunkResourceHeader::kNameSize)
        throw std::runtime_error("The name of an animation has at most 63 letters.");
    clip.name = name;
    crc = BUCRC().Generate(name);
}

uint32_t RZAnimEdit::CueCRC() const { return BUCRC().Generate(clip.name + "CUE"); }

void RZAnimEdit::KeepBones(const BoneFilter& keep)
{
    auto& tracks = clip.tracks;
    tracks.erase(
        std::remove_if(tracks.begin(), tracks.end(), [&](const RZHAnim::Track& track) { return !keep(track.boneCRC); }),
        tracks.end());
}

void RZAnimEdit::MergeBones(const RZAnimEdit& part, const BoneFilter& take, bool repeat, bool withEvents)
{
    if (part.littleEndian != littleEndian)
        throw std::runtime_error("The animations have different orders of bytes.");
    if (part.clip.info.hierarchyCRC != clip.info.hierarchyCRC)
        throw std::runtime_error("The two animations are for different skeletons.");
    if (part.clip.IsAdditive() != clip.IsAdditive())
        throw std::runtime_error("An additive animation can't be merged with a plain one.");
    if (std::abs(part.clip.info.interval - clip.info.interval) > 1e-4f)
        throw std::runtime_error("The two animations have different frame rates.");
    const float duration = clip.info.duration, length = part.clip.info.duration;
    // Whether a round of the part begins there. Not at the end, where there is only room for rounding.
    const auto isInside = [&](float at) { return at == 0 || at < duration - clip.info.interval / 2; };
    for (const RZHAnim::Track& track : part.clip.tracks)
    {
        if (!take(track.boneCRC))
            continue;
        RZHAnim::Track merged{track.boneCRC, {}, {}, {}};
        // The game moves the object by the steps of this bone, so each round goes on where the last one ended.
        const bool isMoveBone = part.moveBone && track.boneCRC == part.moveBone;
        const Place whole = Place::At(track, length);
        Place begin;
        for (float at = 0; isInside(at); at += length)
        {
            const float until = std::min(length, duration - at);
            RZHAnim::Track round{track.boneCRC, Slice(track.translation, 0, until, false),
                                 Slice(track.rotation, 0, until, true), Slice(track.scale, 0, until, false)};
            if (isMoveBone && at > 0)
                begin.Apply(round, until);
            begin = begin * whole;
            using Keys = std::vector<Segment> RZHAnim::Track::*;
            for (const Keys channel : {&RZHAnim::Track::translation, &RZHAnim::Track::rotation, &RZHAnim::Track::scale})
            {
                MoveInTime(round.*channel, at);
                (merged.*channel).insert((merged.*channel).end(), (round.*channel).begin(), (round.*channel).end());
            }
            if (!repeat || length <= 0)
                break;
        }
        const auto same = std::find_if(clip.tracks.begin(), clip.tracks.end(),
                                       [&](const RZHAnim::Track& own) { return own.boneCRC == track.boneCRC; });
        if (same != clip.tracks.end())
            *same = std::move(merged);
        else
            clip.tracks.push_back(std::move(merged));
    }
    if (withEvents)
    {
        for (const Event& event : part.events)
        {
            if (event.time > duration)
                continue;
            for (float at = 0; isInside(at) && event.time + at <= duration + clip.info.interval / 2; at += length)
            {
                events.push_back(event);
                events.back().time = std::min(event.time + at, duration);
                if (!repeat || length <= 0)
                    break;
            }
            for (const Reference& reference : part.references)
            {
                const auto isSame = [&](const Reference& own)
                { return own.type == reference.type && own.crc == reference.crc; };
                if (Mentions(event.parameters, reference.crc, littleEndian) &&
                    std::none_of(references.begin(), references.end(), isSame))
                    references.push_back(reference);
            }
        }
        std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.time < b.time; });
    }
}

void RZAnimEdit::TurnBone(const RZHierarchy& skeleton, uint32_t boneCRC, const ANValue& axis, float fromDegrees,
                          float toDegrees)
{
    const auto bone = std::find_if(skeleton.bones.begin(), skeleton.bones.end(),
                                   [&](const RZHierarchy::Bone& other) { return other.crc == boneCRC; });
    if (bone == skeleton.bones.end())
        throw std::runtime_error("The skeleton does not have this bone.");
    auto track = std::find_if(clip.tracks.begin(), clip.tracks.end(),
                              [&](const RZHAnim::Track& own) { return own.boneCRC == boneCRC; });
    if (track == clip.tracks.end())
        track = clip.tracks.insert(track, RZHAnim::Track{boneCRC, {}, {}, {}});
    const float duration = clip.info.duration;
    const CMTransforms rest = clip.IsAdditive() ? CMTransforms() : bone->bind; // an additive clip has differences
    if (track->rotation.empty())
        track->rotation.push_back({0, duration, rest.rotation, rest.rotation, false});
    if (track->translation.empty())
        track->translation.push_back({0, duration, rest.translation, rest.translation, false});
    if (track->scale.empty())
        track->scale.push_back({0, duration, rest.scale, rest.scale, false});
    TurnBone(boneCRC, axis, fromDegrees, toDegrees);

    // The spheres around the body turn with it.
    const uint32_t index = uint32_t(bone - skeleton.bones.begin());
    uint32_t at = skeleton.centerBone;
    while (at < skeleton.bones.size() && at != index)
        at = skeleton.bones[at].parent;
    if (at != index)
        return;
    ANValue around = axis;
    for (at = bone->parent; at < skeleton.bones.size(); at = skeleton.bones[at].parent)
        around = Rotate(skeleton.bones[at].bind.rotation, around);
    const auto turn = [&](ANValue& sphere, float time)
    {
        const float part = duration > 0 ? std::clamp(time / duration, 0.f, 1.f) : 1.f;
        sphere = Rotate(TurnAround(around, fromDegrees + (toDegrees - fromDegrees) * part), sphere);
    };
    for (Bounds& sphere : bounds)
    {
        turn(sphere.from, sphere.start);
        turn(sphere.to, sphere.end);
    }
}

void RZAnimEdit::TurnBone(uint32_t boneCRC, const ANValue& axis, float fromDegrees, float toDegrees)
{
    if (!(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2] > 0))
        throw std::runtime_error("The axis to turn around has no direction.");
    const auto track = std::find_if(clip.tracks.begin(), clip.tracks.end(),
                                    [&](const RZHAnim::Track& own) { return own.boneCRC == boneCRC; });
    if (track == clip.tracks.end() || track->rotation.empty() || track->translation.empty())
        throw std::runtime_error("The animation does not move the bone to turn.");
    const float duration = clip.info.duration, interval = clip.info.interval;
    if (fromDegrees != toDegrees)
    {
        Resample(track->rotation, duration, interval, true);
        Resample(track->translation, duration, interval, false);
    }
    const auto turn = [&](float time)
    {
        const float part = duration > 0 ? std::clamp(time / duration, 0.f, 1.f) : 1.f;
        return TurnAround(axis, fromDegrees + (toDegrees - fromDegrees) * part);
    };
    for (Segment& key : track->rotation)
    {
        key.from = Multiply(turn(key.start), key.from);
        key.to = Multiply(turn(key.end), key.to);
    }
    for (Segment& key : track->translation)
    {
        key.from = Rotate(turn(key.start), key.from);
        key.to = Rotate(turn(key.end), key.to);
    }
}

void RZAnimEdit::Cut(float start, float end)
{
    const float interval = clip.info.interval;
    start = ToSteps(start, interval) * interval;
    end = std::min(ToSteps(end, interval) * interval, clip.info.duration);
    if (!(end > start))
        throw std::runtime_error("Nothing is left of the animation.");
    if (!camera.empty())
        throw std::runtime_error("An animation with camera curves can't be cut.");
    for (RZHAnim::Track& track : clip.tracks)
    {
        // The game takes the first place of this bone as a step from the origin, and the last one as the whole way.
        const bool isMoveBone = moveBone && track.boneCRC == moveBone;
        const Place first = isMoveBone ? Place::At(track, start) : Place();
        track.translation = Slice(track.translation, start, end, false);
        track.rotation = Slice(track.rotation, start, end, true);
        track.scale = Slice(track.scale, start, end, false);
        if (isMoveBone)
            first.Back().Apply(track, end - start);
    }
    for (RZHAnim::MorphTrack& track : clip.morphTracks)
        track.weights = Slice(track.weights, start, end, false);
    std::vector<Bounds> kept;
    for (const Bounds& sphere : bounds)
    {
        const bool isLast = &sphere == &bounds.back();
        if ((sphere.end <= start && !isLast) || sphere.start >= end)
            continue;
        const Segment whole{sphere.start, sphere.end, sphere.from, sphere.to, true};
        const float from = std::max(sphere.start, start), to = isLast ? end : std::min(sphere.end, end);
        kept.push_back({from - start, to - start, Mix(whole, from), Mix(whole, to)});
    }
    bounds = std::move(kept);
    std::vector<Event> inside, gone;
    for (Event& event : events)
    {
        event.time -= start;
        if (event.time >= -interval / 2 && event.time <= end - start + interval / 2)
        {
            event.time = std::clamp(event.time, 0.f, end - start);
            inside.push_back(std::move(event));
        }
        else
            gone.push_back(std::move(event));
    }
    events = std::move(inside);
    DropReferences(gone);
    blendInfo.clear();
    clip.info.duration = end - start;
}

void RZAnimEdit::DropReferences(const std::vector<Event>& gone)
{
    const auto isUsedBy = [&](const std::vector<Event>& list, const Reference& reference)
    {
        return std::any_of(list.begin(), list.end(),
                           [&](const Event& event) { return Mentions(event.parameters, reference.crc, littleEndian); });
    };
    references.erase(std::remove_if(references.begin(), references.end(), [&](const Reference& reference)
                                    { return isUsedBy(gone, reference) && !isUsedBy(events, reference); }),
                     references.end());
}

CMChunk RZAnimEdit::BuildKeyframes() const
{
    const float interval = clip.info.interval;
    const uint32_t last = ToSteps(clip.info.duration, interval);
    struct Frame
    {
        const Bounds* bounds = nullptr;
        const std::vector<uint8_t>* camera = nullptr;
        std::vector<std::array<uint8_t, 4>> morphs;
    };
    std::vector<std::array<Channel, 3>> tracks;
    std::map<uint32_t, Frame> frames;
    for (const RZHAnim::Track* track : InTableOrder(clip))
    {
        tracks.push_back({Channel{Kind::Scale, ToKeys(track->scale, Kind::Scale, last, interval)},
                          Channel{Kind::Translation, ToKeys(track->translation, Kind::Translation, last, interval)},
                          Channel{Kind::Rotation, ToKeys(track->rotation, Kind::Rotation, last, interval)}});
        for (const Channel& channel : tracks.back())
            for (const Key& key : channel.keys)
                frames[key.start];
    }
    for (const Bounds& sphere : bounds)
        frames[ToSteps(sphere.start, interval)].bounds = &sphere;
    for (const auto& [time, curves] : camera)
        frames[ToSteps(time, interval)].camera = &curves;
    for (size_t i = 0; i < clip.morphTracks.size(); ++i)
    {
        for (const Segment& key : clip.morphTracks[i].weights)
        {
            const uint32_t start = ToSteps(key.start, interval);
            const uint32_t end = std::max(std::min(ToSteps(key.end, interval), last), start + 1);
            for (uint32_t at = start; at < end; at += kLongestSegment)
            {
                const uint32_t until = std::min<uint32_t>(end, at + kLongestSegment);
                frames[at].morphs.push_back({uint8_t(i), uint8_t(until - at),
                                             ToMorphByte(Blend(key, at * interval, false)[0]),
                                             ToMorphByte(Blend(key, until * interval, false)[0])});
            }
        }
    }

    CMChunk chunk = CMChunk::Leaf(HAnim_Resource, 5, {});
    chunk.isLittleEndian = littleEndian;
    FrameWriter out(chunk);
    for (const auto& [step, frame] : frames)
    {
        if (frame.morphs.size() >= kLastFrame)
            throw std::runtime_error("Too many morphs change in one frame of the animation.");
        const size_t begin = chunk.data.size();
        uint16_t count = 0;
        chunk.Append<float>(step * interval);
        chunk.Append<uint16_t>(0);
        chunk.Append<uint8_t>((frame.bounds ? kHasBounds : 0) | (frame.camera ? kHasCamera : 0));
        chunk.Append<uint8_t>(static_cast<uint8_t>(frame.morphs.size()));
        chunk.Append<uint32_t>(0);
        if (frame.bounds)
        {
            for (const float value : frame.bounds->from)
                chunk.Append<float>(value);
            for (const float value : frame.bounds->to)
                chunk.Append<float>(value);
            chunk.Append<float>(frame.bounds->end);
        }
        if (frame.camera)
            chunk.AppendBytes(frame.camera->data(), frame.camera->size());
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            std::array<const Key*, 3> keys{};
            uint16_t bits = 0;
            for (size_t k = 0; k < 3; ++k)
                if ((keys[k] = tracks[i][k].Take(step)))
                    bits |= tracks[i][k].Marks(*keys[k]);
            if (!bits)
                continue;
            ++count;
            WriteMarks(out, bits, static_cast<uint8_t>(i));
            for (size_t k = 0; k < 3; ++k)
                if (keys[k])
                    tracks[i][k].Write(out, *keys[k], bits);
        }
        out.Align(4);
        for (const std::array<uint8_t, 4>& key : frame.morphs)
            chunk.AppendBytes(key.data(), key.size());
        const uint8_t high = uint8_t(count >> 8), low = uint8_t(count);
        chunk.data[begin + 4] = littleEndian ? low : high;
        chunk.data[begin + 5] = littleEndian ? high : low;
        out.Patch32(begin + 8, static_cast<uint32_t>(chunk.data.size() - begin - kFrameHeader));
    }
    chunk.Append<float>(clip.info.duration);
    chunk.Append<uint16_t>(0);
    chunk.Append<uint8_t>(0);
    chunk.Append<uint8_t>(kLastFrame);
    chunk.Append<uint32_t>(0);
    return chunk;
}

void RZAnimEdit::SetSamples(uint32_t boneCRC, const std::vector<CMTransforms>& frames, bool translation, bool rotation,
                            bool scale)
{
    RZHAnim::Track track{boneCRC, {}, {}, {}};
    const float interval = clip.info.interval;
    std::vector<ANValue> values(frames.size());
    const auto fill = [&](std::vector<Segment>& keys, ANValue CMTransforms::* part, float tolerance, bool isTurn)
    {
        for (size_t i = 0; i < frames.size(); ++i)
            values[i] = frames[i].*part;
        keys = Reduce(values, interval, tolerance, isTurn);
    };
    if (translation)
        fill(track.translation, &CMTransforms::translation, kMoveTolerance, false);
    if (rotation)
        fill(track.rotation, &CMTransforms::rotation, kTurnTolerance, true);
    if (scale)
        fill(track.scale, &CMTransforms::scale, kScaleTolerance, false);
    const auto same = std::find_if(clip.tracks.begin(), clip.tracks.end(),
                                   [&](const RZHAnim::Track& own) { return own.boneCRC == boneCRC; });
    if (same != clip.tracks.end())
        *same = std::move(track);
    else
        clip.tracks.push_back(std::move(track));
}

uint32_t RZAnimEdit::PostLoadCRC(const CMChunk& post) const
{
    // The sum of the CRCs of all chunks with data, without the header, and with its bytes turned around.
    uint32_t sum = 0;
    const std::function<void(const CMChunk&)> add = [&](const CMChunk& chunk)
    {
        if (chunk.children.empty() && chunk.GetMaskedID() != GenSub_ResourceHeader)
            sum += BUCRC().GenerateRaw(chunk.data.data(), chunk.data.size());
        for (const CMChunk& child : chunk.children)
            add(child);
    };
    add(post);
    return sum >> 24 | (sum >> 8 & 0xFF00) | (sum << 8 & 0xFF0000) | sum << 24;
}

CMChunk RZAnimEdit::BuildPostLoad(uint64_t dataOffset) const
{
    if (clip.tracks.empty() || clip.tracks.size() > 255 || clip.morphTracks.size() > 255)
        throw std::runtime_error("An animation needs 1 to 255 bones.");
    if (ToSteps(clip.info.duration, clip.info.interval) < 1)
        throw std::runtime_error("The animation is shorter than a frame.");
    CMChunk post = CMChunk::Container(Gen_PostLoadData, 1);
    post.isLittleEndian = littleEndian;
    post.offset = dataOffset;
    const auto leaf = [&](uint32_t id, uint16_t version)
    {
        CMChunk chunk = CMChunk::Leaf(id, version, {});
        chunk.isLittleEndian = littleEndian;
        return chunk;
    };
    // The game reads the parts in this order.
    if (!events.empty())
    {
        CMChunk list = CMChunk::Container(HAnim_Events, 3);
        list.isLittleEndian = littleEndian;
        CMChunk times = leaf(HAnim_EventsHeader, 2);
        for (const Event& event : events)
        {
            times.Append<float>(event.time);
            times.Append<uint32_t>(event.type);
            times.Append<uint32_t>(event.flags);
        }
        list.AddChild(std::move(times));
        for (const Event& event : events)
        {
            CMChunk parameters = leaf(GenSub_ParamBlock, 6);
            parameters.Append<uint32_t>(event.key);
            parameters.AppendBytes(event.parameters.data(), event.parameters.size());
            list.AddChild(std::move(parameters));
        }
        post.AddChild(std::move(list));
    }
    uint32_t index = 0;
    if (!clip.morphTracks.empty())
    {
        CMChunk table = leaf(HAnim_MorphCRC, 1);
        for (const RZHAnim::MorphTrack& track : clip.morphTracks)
        {
            table.Append<uint32_t>(track.crc);
            table.Append<uint32_t>(index++);
        }
        post.AddChild(std::move(table));
        index = 0;
    }
    CMChunk table = leaf(HAnim_BoneCRC, 1);
    for (const RZHAnim::Track* track : InTableOrder(clip))
    {
        table.Append<uint32_t>(track->boneCRC);
        table.Append<uint32_t>(index++);
    }
    post.AddChild(std::move(table));
    post.AddChild(BuildKeyframes());
    // The game makes room for a row for each frame, and then reads all that is there.
    constexpr size_t kBlendRow = 24;
    const size_t frames = size_t(clip.info.duration / clip.info.interval + .5f) + 1;
    if (!blendInfo.empty() && blendInfo.size() % (kBlendRow * frames) == 0)
    {
        CMChunk blend = leaf(HAnim_BlendInfo, 1);
        blend.data = blendInfo;
        post.AddChild(std::move(blend));
    }
    post.children.insert(post.children.begin(),
                         CMChunkResourceHeader::Build(crc, kCMResourceType_HAnim, languageMask, 0, dataOffset,
                                                      PostLoadCRC(post), clip.name, littleEndian));
    post.ComputeLength();
    return post;
}

CMChunk RZAnimEdit::BuildResource(uint64_t dataOffset) const
{
    CMChunk out = CMChunk::Container(GenSub_Resource, 1);
    out.isLittleEndian = littleEndian;
    out.AddChild(*BuildPostLoad(dataOffset).FindChild(GenSub_ResourceHeader));
    if (!references.empty())
    {
        CMChunk list = CMChunk::Leaf(GenSub_RefResourceArray, 1, {});
        list.isLittleEndian = littleEndian;
        for (const Reference& reference : references)
        {
            list.Append<uint32_t>(reference.type);
            list.Append<uint32_t>(reference.crc);
        }
        out.AddChild(std::move(list));
    }
    // Which row of the table moves the hero through the world, and where it is at the end.
    uint32_t moveIndex = UINT32_MAX, index = 0;
    CMTransforms moved = clip.info.displacement;
    for (const RZHAnim::Track* track : InTableOrder(clip))
    {
        if (moveBone && track->boneCRC == moveBone)
        {
            moveIndex = index;
            const float end = clip.info.duration;
            if (!track->translation.empty())
                moved.translation = Blend(At(track->translation, end), end, false);
            if (!track->rotation.empty())
                moved.rotation = Blend(At(track->rotation, end), end, true);
            if (!track->scale.empty())
                moved.scale = Blend(At(track->scale, end), end, false);
        }
        ++index;
    }
    CMChunk info = CMChunk::Leaf(HAnim_Info, 21, {});
    info.isLittleEndian = littleEndian;
    info.Append<uint32_t>(clip.info.hierarchyCRC);
    info.Append<float>(clip.info.duration);
    info.Append<float>(clip.info.interval);
    info.Append<float>(0); // the part of the source file that it was made from, which nobody reads
    info.Append<float>(0);
    info.Append<uint32_t>(clip.info.flags);
    info.Append<uint32_t>(moveIndex);
    for (int i = 0; i < 3; ++i)
        info.Append<float>(moveIndex == UINT32_MAX ? 0 : moved.translation[i]);
    for (int i = 0; i < 4; ++i)
        info.Append<float>(moveIndex == UINT32_MAX ? float(i == 3) : moved.rotation[i]);
    for (int i = 0; i < 3; ++i)
        info.Append<float>(moveIndex == UINT32_MAX ? 1 : moved.scale[i]);
    info.Append<uint32_t>(1); // keyframe buffers
    info.Append<uint32_t>(0);
    info.Append<uint32_t>(static_cast<uint32_t>(clip.tracks.size()));
    info.Append<uint32_t>(static_cast<uint32_t>(clip.morphTracks.size()));
    CMChunk header = CMChunk::Container(HAnim_Header, 11);
    header.isLittleEndian = littleEndian;
    header.AddChild(std::move(info));
    out.AddChild(std::move(header));
    out.ComputeLength();
    return out;
}

CMChunk RZAnimEdit::Build() const
{
    return PKChunkBuilders::Join(BuildResource(0), BuildPostLoad(0));
}

CMChunk RZAnimEdit::BuildCue() const
{
    CMChunk cue = CMChunk::Container(GenSub_Resource, 1);
    cue.AddChild(CMChunkResourceHeader::Build(CueCRC(), kCMResourceType_AnimCue, languageMask, 0, 0, 0xFFFFFFFFu,
                                              clip.name, littleEndian));
    CMChunk needed = CMChunk::Leaf(GenSub_RefResourceArray, 1, {});
    needed.isLittleEndian = littleEndian;
    needed.Append<uint32_t>(kCMResourceType_HAnim);
    needed.Append<uint32_t>(crc);
    cue.AddChild(std::move(needed));
    CMChunk entries = CMChunk::Leaf(Anim_Cue, 3, {});
    entries.isLittleEndian = littleEndian;
    entries.Append<uint32_t>(1);
    entries.Append<uint32_t>(crc);
    entries.Append<uint32_t>(1); // an animation, not a tree
    entries.Append<float>(1.f);
    entries.Append<uint32_t>(0);
    cue.AddChild(std::move(entries));
    return cue;
}

PKPackage RZAnimEdit::BuildPackage(const std::vector<RZAnimEdit>& clips, uint32_t packageId)
{
    if (clips.empty())
        throw std::runtime_error("A package of animations needs at least one.");
    const bool little = clips.front().littleEndian;
    const auto library = [&](uint32_t id, uint16_t version)
    {
        CMChunk chunk = CMChunk::Container(id, version);
        chunk.isLittleEndian = little;
        CMChunk& info = chunk.AddChild(CMChunk::Leaf(GenSub_Info, 1, {}));
        info.isLittleEndian = little;
        info.Append<uint32_t>(static_cast<uint32_t>(clips.size()));
        return chunk;
    };
    // The offsets are part of the data, but do not change its size. So the first round finds them.
    std::vector<uint64_t> offsets(clips.size(), kNoOffset);
    PKPackage package;
    for (int round = 0; round < 2; ++round)
    {
        CMChunk root = PKChunkBuilders::Root(little);
        root.AddChild(PKChunkBuilders::PackageHeader(packageId, "animations", "", little));
        CMChunk animations = library(Gen_HAnimLibrary, 4), cues = library(Gen_AnimCueLibrary, 2);
        std::vector<CMChunk> posts;
        for (size_t i = 0; i < clips.size(); ++i)
        {
            const RZAnimEdit& edit = clips[i];
            if (edit.littleEndian != little)
                throw std::runtime_error("The animations have different orders of bytes.");
            animations.AddChild(edit.BuildResource(offsets[i]));
            posts.push_back(edit.BuildPostLoad(offsets[i]));
            cues.AddChild(edit.BuildCue());
        }
        root.AddChild(std::move(animations));
        root.AddChild(std::move(cues));
        root.ComputeLength();
        uint64_t offset = root.SerializedSize();
        for (size_t i = 0; i < posts.size(); ++i)
        {
            posts[i].offset = offsets[i] = offset;
            offset += posts[i].SerializedSize();
            root.AddChild(std::move(posts[i]));
        }
        package = PKPackage();
        package.isLittleEndian = little;
        package.insert(std::move(root));
        package.ComputeLengths();
    }
    return package;
}
