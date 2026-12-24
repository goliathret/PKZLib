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
constexpr uint8_t kHasBounds = 1, kHasRootMotion = 2;
constexpr uint8_t kLastFrame = 255;
constexpr size_t kLongestSegment = 255;
constexpr uint32_t kNoOffset = 0;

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
    return {a[3] * b[0] + a[0] * b[3] + a[1] * b[2] - a[2] * b[1],
            a[3] * b[1] - a[0] * b[2] + a[1] * b[3] + a[2] * b[0],
            a[3] * b[2] + a[0] * b[1] - a[1] * b[0] + a[2] * b[3],
            a[3] * b[3] - a[0] * b[0] - a[1] * b[1] - a[2] * b[2]};
}

ANValue Rotate(const ANValue& q, const ANValue& v)
{
    const ANValue turned = Multiply(Multiply(q, {v[0], v[1], v[2], 0}), {-q[0], -q[1], -q[2], q[3]});
    return {turned[0], turned[1], turned[2], v[3]};
}

uint32_t ToSteps(float time, float interval)
{
    return static_cast<uint32_t>(std::lround(std::max(time, 0.f) / interval));
}

// Which segment a time is in, as the reader sees it.
Segment At(const std::vector<Segment>& keys, float time)
{
    auto next = std::upper_bound(keys.begin(), keys.end(), time,
                                 [](float t, const Segment& key) { return t < key.start; });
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

    const Key* Take(uint32_t step)
    {
        return next < keys.size() && keys[next].start == step ? &keys[next++] : nullptr;
    }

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
        const auto put = [&](const Quantized& value) {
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

void Replace(CMChunk& parent, uint32_t id, CMChunk chunk)
{
    for (CMChunk& child : parent.children)
    {
        if (child.GetMaskedID() == id)
        {
            child = std::move(chunk);
            return;
        }
    }
    parent.AddChild(std::move(chunk));
}

CMChunk* FindMutable(CMChunk& chunk, uint32_t id)
{
    return const_cast<CMChunk*>(Find(chunk, id));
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

struct Event
{
    float time = 0;
    std::vector<CMChunk> chunks;
};

std::vector<Event> TakeEvents(const CMChunk& post, bool little)
{
    std::vector<Event> events;
    const CMChunk* list = post.FindChild(HAnim_Events);
    if (!list)
        return events;
    for (const CMChunk& chunk : list->children)
    {
        if (chunk.GetMaskedID() == HAnim_EventsHeader)
            events.push_back({Reader(chunk.data, little).F32(), {}});
        if (events.empty())
            throw std::runtime_error("Animation events do not begin with a header.");
        events.back().chunks.push_back(chunk);
    }
    return events;
}

void PutEvents(CMChunk& post, std::vector<Event> events, bool little)
{
    CMChunk list = CMChunk::Container(HAnim_Events, 3);
    if (const CMChunk* old = post.FindChild(HAnim_Events))
        list.version = old->version;
    list.isLittleEndian = little;
    std::stable_sort(events.begin(), events.end(), [](const Event& a, const Event& b) { return a.time < b.time; });
    for (Event& event : events)
    {
        FrameWriter header(event.chunks.front());
        uint32_t time;
        std::memcpy(&time, &event.time, 4);
        header.Patch32(0, time);
        for (CMChunk& chunk : event.chunks)
            list.AddChild(std::move(chunk));
    }
    auto& children = post.children;
    const auto isOld = [](const CMChunk& chunk) { return chunk.GetMaskedID() == HAnim_Events; };
    children.erase(std::remove_if(children.begin(), children.end(), isOld), children.end());
    if (list.children.empty())
        return;
    children.insert(children.begin() + std::min<size_t>(1, children.size()), std::move(list));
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
    edit.resource = resource;
    edit.postLoad = *package.FindRootAtOffset(header.GetDataOffset());
    size_t buffers = 0;
    for (const CMChunk& child : edit.postLoad.children)
    {
        if (child.GetMaskedID() == HAnim_Resource)
        {
            edit.ReadExtras(child);
            ++buffers;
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

void RZAnimEdit::ReadExtras(const CMChunk& buffer)
{
    Reader r(buffer.data, littleEndian);
    while (r.at < r.data.size())
    {
        FrameExtra extra;
        extra.time = r.F32();
        const uint16_t count = r.U16();
        extra.flags = r.U8();
        extra.morphCount = r.U8();
        const uint32_t size = r.U32();
        r.Require(size);
        const size_t end = r.at + size;
        if (extra.morphCount == kLastFrame)
            break;
        const size_t motion = r.at;
        if (extra.flags & kHasBounds)
            r.Skip(kBoundsSize);
        if (extra.flags & kHasRootMotion)
        {
            const uint32_t root = r.U32();
            if (root & 0x800)
                r.Skip(4);
            for (uint32_t bit = 1; bit <= 0x40; bit <<= 1)
                if (root & bit)
                    r.Skip(12);
        }
        extra.motion.assign(r.data.begin() + motion, r.data.begin() + r.at);
        if (extra.morphCount)
        {
            for (uint16_t i = 0; i < count; ++i)
            {
                const uint8_t control = r.U8();
                r.U8();
                uint16_t bits = 0;
                if (!control)
                {
                    r.Align(2);
                    bits = r.U16();
                }
                else if ((control & 3) == 1)
                    bits = (control & 124) << 2;
                else if ((control & 3) == 2)
                    bits = (control & 28) << 7;
                else
                    bits = ((control & 60) >> 2) | ((control & 64) << 7);
                const auto skip = [&](uint16_t from, uint16_t to, uint16_t timed, size_t align, size_t length, bool one) {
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
                skip(kMoveFrom, kMoveTo, kMoveTimed, moveByte ? 1 : moveHalf ? 2 : 4, moveByte ? 3 : moveHalf ? 6 : 12,
                     false);
                skip(kTurnFrom, kTurnTo, kTurnTimed, 2, 8, false);
            }
            r.Align(4);
            if (r.at > end)
                throw std::runtime_error("Animation frame size does not match its tracks.");
            extra.morphs.assign(r.data.begin() + r.at, r.data.begin() + end);
        }
        r.at = end;
        if (extra.flags || extra.morphCount)
            extras.push_back(std::move(extra));
    }
}

void RZAnimEdit::Rename(const std::string& name)
{
    if (name.size() >= CMChunkResourceHeader::kNameSize)
        throw std::runtime_error("The name of an animation has at most 63 letters.");
    clip.name = name;
    crc = BUCRC().Generate(name);
}

uint32_t RZAnimEdit::CueCRC() const
{
    return BUCRC().Generate(clip.name + "CUE");
}

void RZAnimEdit::KeepBones(const BoneFilter& keep)
{
    auto& tracks = clip.tracks;
    tracks.erase(std::remove_if(tracks.begin(), tracks.end(),
                                [&](const RZHAnim::Track& track) { return !keep(track.boneCRC); }),
                 tracks.end());
}

void RZAnimEdit::MergeBones(const RZAnimEdit& part, const BoneFilter& take, bool repeat, bool events)
{
    if (part.clip.info.hierarchyCRC != clip.info.hierarchyCRC)
        throw std::runtime_error("The two animations are for different skeletons.");
    if (part.clip.IsAdditive() != clip.IsAdditive())
        throw std::runtime_error("An additive animation can't be merged with a plain one.");
    if (std::abs(part.clip.info.interval - clip.info.interval) > 1e-4f)
        throw std::runtime_error("The two animations have different frame rates.");
    const float duration = clip.info.duration, length = part.clip.info.duration;
    for (const RZHAnim::Track& track : part.clip.tracks)
    {
        if (!take(track.boneCRC))
            continue;
        RZHAnim::Track merged{track.boneCRC, {}, {}, {}};
        using Keys = std::vector<Segment> RZHAnim::Track::*;
        for (const Keys channel : {&RZHAnim::Track::translation, &RZHAnim::Track::rotation, &RZHAnim::Track::scale})
        {
            const bool isTurn = channel == &RZHAnim::Track::rotation;
            const float most = std::min(length, duration);
            for (float at = 0; at < duration || at == 0; at += length)
            {
                std::vector<Segment> keys = Slice(track.*channel, 0, std::min(most, duration - at), isTurn);
                MoveInTime(keys, at);
                (merged.*channel).insert((merged.*channel).end(), keys.begin(), keys.end());
                if (!repeat || length <= 0)
                    break;
            }
        }
        const auto same = std::find_if(clip.tracks.begin(), clip.tracks.end(),
                                       [&](const RZHAnim::Track& own) { return own.boneCRC == track.boneCRC; });
        if (same != clip.tracks.end())
            *same = std::move(merged);
        else
            clip.tracks.push_back(std::move(merged));
    }
    if (events)
    {
        auto all = TakeEvents(postLoad, littleEndian);
        for (Event& event : TakeEvents(part.postLoad, part.littleEndian))
            if (event.time <= duration)
                all.push_back(std::move(event));
        PutEvents(postLoad, std::move(all), littleEndian);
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
    if (track->rotation.empty())
        track->rotation.push_back({0, duration, bone->bind.rotation, bone->bind.rotation, false});
    if (track->translation.empty())
        track->translation.push_back({0, duration, bone->bind.translation, bone->bind.translation, false});
    if (track->scale.empty())
        track->scale.push_back({0, duration, bone->bind.scale, bone->bind.scale, false});
    TurnBone(boneCRC, axis, fromDegrees, toDegrees);
}

void RZAnimEdit::TurnBone(uint32_t boneCRC, const ANValue& axis, float fromDegrees, float toDegrees)
{
    const float length = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    if (!(length > 0))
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
    const auto turn = [&](float time) {
        const float part = duration > 0 ? std::clamp(time / duration, 0.f, 1.f) : 1.f;
        const float half = (fromDegrees + (toDegrees - fromDegrees) * part) * 3.14159265f / 360.f;
        const float sine = std::sin(half) / length;
        return ANValue{axis[0] * sine, axis[1] * sine, axis[2] * sine, std::cos(half)};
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
    for (RZHAnim::Track& track : clip.tracks)
    {
        track.translation = Slice(track.translation, start, end, false);
        track.rotation = Slice(track.rotation, start, end, true);
        track.scale = Slice(track.scale, start, end, false);
    }
    // Bounds and morphs hold until the next ones, so the last ones before the start are the first ones now.
    std::vector<FrameExtra> kept;
    for (FrameExtra extra : extras)
    {
        extra.time = std::max(extra.time - start, 0.f);
        if (extra.time >= end - start)
            continue;
        if (!kept.empty() && kept.back().time == 0 && extra.time == 0)
        {
            if (extra.motion.empty())
            {
                extra.flags = kept.back().flags;
                extra.motion = kept.back().motion;
            }
            if (extra.morphCount == 0)
            {
                extra.morphCount = kept.back().morphCount;
                extra.morphs = kept.back().morphs;
            }
            kept.back() = std::move(extra);
        }
        else
            kept.push_back(std::move(extra));
    }
    extras = std::move(kept);
    std::vector<Event> events;
    for (Event& event : TakeEvents(postLoad, littleEndian))
    {
        event.time -= start;
        if (event.time >= 0 && event.time <= end - start)
            events.push_back(std::move(event));
    }
    PutEvents(postLoad, std::move(events), littleEndian);
    clip.info.duration = end - start;
}

CMChunk RZAnimEdit::BuildKeyframes() const
{
    const float interval = clip.info.interval;
    const uint32_t last = ToSteps(clip.info.duration, interval);
    std::vector<std::array<Channel, 3>> tracks;
    std::map<uint32_t, FrameExtra> frames;
    for (const RZHAnim::Track* track : InTableOrder(clip))
    {
        tracks.push_back({Channel{Kind::Scale, ToKeys(track->scale, Kind::Scale, last, interval)},
                          Channel{Kind::Translation, ToKeys(track->translation, Kind::Translation, last, interval)},
                          Channel{Kind::Rotation, ToKeys(track->rotation, Kind::Rotation, last, interval)}});
        for (const Channel& channel : tracks.back())
            for (const Key& key : channel.keys)
                frames[key.start];
    }
    for (const FrameExtra& extra : extras)
        frames[ToSteps(extra.time, interval)] = extra;

    CMChunk chunk = CMChunk::Leaf(HAnim_Resource, 5, {});
    chunk.isLittleEndian = littleEndian;
    FrameWriter out(chunk);
    for (const auto& [step, extra] : frames)
    {
        const size_t begin = chunk.data.size();
        uint16_t count = 0;
        chunk.Append<float>(step * interval);
        chunk.Append<uint16_t>(0);
        chunk.Append<uint8_t>(extra.flags);
        chunk.Append<uint8_t>(extra.morphCount);
        chunk.Append<uint32_t>(0);
        chunk.AppendBytes(extra.motion.data(), extra.motion.size());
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
        chunk.AppendBytes(extra.morphs.data(), extra.morphs.size());
        out.Align(4);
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

uint32_t RZAnimEdit::PostLoadCRC(const CMChunk& post) const
{
    // The sum of the CRCs of all chunks with data, without the header, and with its bytes turned around.
    uint32_t sum = 0;
    const std::function<void(const CMChunk&)> add = [&](const CMChunk& chunk) {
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
    if (clip.tracks.empty() || clip.tracks.size() > 255)
        throw std::runtime_error("An animation needs 1 to 255 bones.");
    CMChunk post = postLoad;
    CMChunk table = CMChunk::Leaf(HAnim_BoneCRC, 1, {});
    table.isLittleEndian = littleEndian;
    uint32_t index = 0;
    for (const RZHAnim::Track* track : InTableOrder(clip))
    {
        table.Append<uint32_t>(track->boneCRC);
        table.Append<uint32_t>(index++);
    }
    Replace(post, HAnim_BoneCRC, std::move(table));
    Replace(post, HAnim_Resource, BuildKeyframes());
    Replace(post, GenSub_ResourceHeader,
            CMChunkResourceHeader::Build(crc, kCMResourceType_HAnim, languageMask, 0, dataOffset, PostLoadCRC(post),
                                         clip.name, littleEndian));
    post.ComputeLength();
    return post;
}

CMChunk RZAnimEdit::BuildResource(uint64_t dataOffset) const
{
    CMChunk out = resource;
    const CMChunk post = BuildPostLoad(dataOffset);
    Replace(out, GenSub_ResourceHeader, *post.FindChild(GenSub_ResourceHeader));
    CMChunk* info = FindMutable(out, HAnim_Info);
    FrameWriter writer(*info);
    uint32_t duration;
    std::memcpy(&duration, &clip.info.duration, 4);
    writer.Patch32(4, duration);
    writer.Patch32(76, static_cast<uint32_t>(clip.tracks.size()));
    out.ComputeLength();
    return out;
}

PKPackage RZAnimEdit::BuildPackage(const std::vector<RZAnimEdit>& clips, uint32_t packageId)
{
    if (clips.empty())
        throw std::runtime_error("A package of animations needs at least one.");
    const bool little = clips.front().littleEndian;
    const auto library = [&](uint32_t id, uint16_t version) {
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
            CMChunk cue = CMChunk::Container(GenSub_Resource, 1);
            cue.AddChild(CMChunkResourceHeader::Build(edit.CueCRC(), kCMResourceType_AnimCue, edit.languageMask, 0, 0,
                                                      0xFFFFFFFFu, edit.clip.name, little));
            CMChunk references = CMChunk::Leaf(GenSub_RefResourceArray, 1, {});
            references.isLittleEndian = little;
            references.Append<uint32_t>(kCMResourceType_HAnim);
            references.Append<uint32_t>(edit.crc);
            cue.AddChild(std::move(references));
            CMChunk entries = CMChunk::Leaf(Anim_Cue, 3, {});
            entries.isLittleEndian = little;
            entries.Append<uint32_t>(1);
            entries.Append<uint32_t>(edit.crc);
            entries.Append<uint32_t>(1); // an animation, not a tree
            entries.Append<float>(1.f);
            entries.Append<uint32_t>(0);
            cue.AddChild(std::move(entries));
            cues.AddChild(std::move(cue));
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
