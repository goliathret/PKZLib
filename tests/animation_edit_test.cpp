#include "../Resource/RZAnimEdit.h"
#include <cmath>
#include <cstdio>
#include <functional>
#include <stdexcept>

namespace
{
constexpr uint32_t kRig = 123, kRoot = 0x20, kArm = 0x10, kHand = 0x30;
constexpr uint32_t kEventType = 0x500, kSound = 0x0C, kSoundCRC = 0xABCD;
constexpr float kFrame = 1.f / 30, kEventTimes[] = {.1f, .5f, .9f};

void Check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}
bool Near(float a, float b) { return std::abs(a - b) < .002f; }
template <class Function> bool Rejects(Function function)
{
    try
    {
        function();
    }
    catch (const std::exception&)
    {
        return true;
    }
    return false;
}
void PutQuat(CMChunk& data)
{
    for (int i = 0; i < 3; ++i)
        data.Append<int16_t>(0);
    data.Append<int16_t>(32767);
}
// Two bones for a second: the root goes from 0 to `distance` along x, the arm stands still at y = 1.
// Three events: one near the start that needs a sound, one at half a second and one near the end.
RZAnimEdit Clip(bool little, uint32_t crc, float distance)
{
    PKPackage package;
    package.isLittleEndian = little;
    auto header = CMChunkResourceHeader::Build(crc, kCMResourceType_HAnim, 31, 0, 4096, 0, "test clip", little);
    auto resource = CMChunk::Container(GenSub_Resource, 1);
    resource.AddChild(header);
    auto info = CMChunk::Leaf(0x4b2, 21, {});
    info.isLittleEndian = little;
    info.Append<uint32_t>(kRig);
    info.Append(1.f);
    info.Append(kFrame);
    info.data.resize(76);
    info.Append<uint32_t>(2);
    info.Append<uint32_t>(0);
    resource.AddChild(std::move(info));

    auto post = CMChunk::Container(Gen_PostLoadData, 1);
    post.offset = 4096;
    post.AddChild(std::move(header));
    auto events = CMChunk::Container(HAnim_Events, 3);
    auto times = CMChunk::Leaf(HAnim_EventsHeader, 2, {});
    times.isLittleEndian = little;
    std::vector<CMChunk> parameters;
    for (uint32_t i = 0; i < 3; ++i)
    {
        times.Append(kEventTimes[i]);
        times.Append<uint32_t>(kEventType + i);
        times.Append<uint32_t>(i);
        auto block = CMChunk::Leaf(GenSub_ParamBlock, 6, {});
        block.isLittleEndian = little;
        // The key, three words that say what follows, and the value.
        for (uint32_t word : {crc * 10 + i, 16u, 0x55u, 16u, i == 0 ? kSoundCRC : 7u})
            block.Append<uint32_t>(word);
        parameters.push_back(std::move(block));
    }
    events.AddChild(std::move(times));
    for (CMChunk& block : parameters)
        events.AddChild(std::move(block));
    post.AddChild(std::move(events));
    auto table = CMChunk::Leaf(0x4bc, 1, {});
    table.isLittleEndian = little;
    for (uint32_t value : {kArm, 0u, kRoot, 1u})
        table.Append<uint32_t>(value);
    post.AddChild(std::move(table));

    auto data = CMChunk::Leaf(0x4b1, 5, {});
    data.isLittleEndian = little;
    data.Append(0.f);
    data.Append<uint16_t>(2);
    data.Append<uint8_t>(1);
    data.Append<uint8_t>(0);
    const size_t size = data.data.size();
    data.Append<uint32_t>(0);
    for (int i = 0; i < 9; ++i)
        data.Append(0.f);
    data.Append<uint8_t>(0);
    data.Append<uint8_t>(0);
    data.Append<uint16_t>(0x399);
    data.Append<int16_t>(0);
    data.Append<int16_t>(3277);
    data.Append<int16_t>(0);
    PutQuat(data);
    data.Append<uint8_t>(0);
    data.Append<uint8_t>(1);
    data.Append<uint16_t>(0x39f);
    for (int i = 0; i < 3; ++i)
        data.Append<int16_t>(0);
    data.Append<int16_t>(int16_t(std::lround(distance * 3276.7f)));
    data.Append<int16_t>(0);
    data.Append<int16_t>(0);
    data.Append<uint8_t>(30);
    while (data.data.size() % 2)
        data.Append<uint8_t>(0);
    PutQuat(data);
    while (data.data.size() % 4)
        data.Append<uint8_t>(0);
    const uint32_t length = uint32_t(data.data.size() - 12);
    for (size_t i = 0; i < 4; ++i)
        data.data[size + i] = uint8_t(length >> (little ? 8 * i : 24 - 8 * i));
    data.Append(1.f);
    data.Append<uint16_t>(0);
    data.Append<uint8_t>(0);
    data.Append<uint8_t>(255);
    data.Append<uint32_t>(0);
    post.AddChild(std::move(data));
    package.rootChunks.push_back(std::move(resource));
    package.rootChunks.push_back(std::move(post));
    return RZAnimEdit::Load(package, crc);
}
RZHierarchy Rig()
{
    RZHierarchy rig;
    rig.crc = kRig;
    rig.bones.resize(3);
    rig.bones[0].crc = kRoot;
    rig.bones[1].crc = kArm;
    rig.bones[1].parent = 0;
    rig.bones[2].crc = kHand;
    rig.bones[2].parent = 1;
    return rig;
}
bool Has(const RZAnimEdit& edit, uint32_t bone)
{
    for (const auto& track : edit.clip.tracks)
        if (track.boneCRC == bone)
            return true;
    return false;
}
size_t CountEvents(const RZAnimEdit& edit)
{
    const CMChunk post = edit.BuildPostLoad(4096);
    const CMChunk* list = post.FindChild(HAnim_Events);
    if (!list)
        return edit.events.empty() ? 0 : SIZE_MAX;
    // One table, and then a block for each row of it.
    const CMChunk* times = list->FindChild(HAnim_EventsHeader);
    const size_t rows = times->data.size() / 12;
    return list->children.size() == rows + 1 && rows == edit.events.size() ? rows : SIZE_MAX;
}
// Through a package and its bytes, as a game or a tool gets it.
RZAnimEdit Again(const RZAnimEdit& edit)
{
    const auto bytes = RZAnimEdit::BuildPackage({edit}, 900).Serialize();
    PKPackage package;
    package.isLittleEndian = edit.littleEndian;
    package.ReadFromMemory(bytes);
    return RZAnimEdit::Load(package, edit.crc);
}

void WriteAndRead(bool little)
{
    const auto clip = Clip(little, 99, 1);
    const auto back = Again(clip);
    Check(back.littleEndian == little, "The byte order was not kept");
    Check(back.clip.info.hierarchyCRC == kRig && Near(back.clip.info.duration, 1), "The info was not kept");
    Check(CountEvents(back) == 3, "The events were lost");
    for (uint32_t i = 0; i < 3; ++i)
    {
        const RZAnimEdit::Event& event = back.events[i];
        Check(Near(event.time, kEventTimes[i]) && event.type == kEventType + i && event.flags == i &&
                  event.key == 990 + i && event.parameters == clip.events[i].parameters &&
                  event.parameters.size() == 16,
              "An event has changed");
    }
    for (float time : {0.f, .25f, .5f, 1.f})
    {
        const auto pose = back.clip.Sample(Rig(), time);
        Check(Near(pose[0].translation[0], time), "The motion changed on the way");
        Check(Near(pose[1].translation[1], 1), "The still bone moved");
    }
    // The game takes row and track by the same index, so both have to be in the order of the CRCs.
    const CMChunk post = clip.BuildPostLoad(4096);
    const CMChunk* table = post.FindChild(0x4bc);
    uint32_t before = 0;
    for (size_t row = 0, at = 0; row < 2; ++row)
    {
        const uint32_t bone = table->Read<uint32_t>(at);
        Check(bone > before && table->Read<uint32_t>(at) == row, "Rows and tracks are not in the same order");
        before = bone;
    }
}
void Keep(bool little)
{
    auto clip = Clip(little, 99, 1);
    clip.KeepBones([](uint32_t bone) { return bone == kArm; });
    const auto back = Again(clip);
    Check(back.clip.tracks.size() == 1 && Has(back, kArm) && back.clip.info.boneCount == 1,
          "A bone that was cut away is still there");
    Check(Near(back.clip.Sample(Rig(), .5f)[1].translation[1], 1), "The kept bone changed");
}
void Merge(bool little)
{
    auto clip = Clip(little, 99, 1);
    auto part = Clip(little, 100, 2);
    part.Cut(0, .5f);
    const auto takesRoot = [](uint32_t bone) { return bone == kRoot; };
    auto holds = clip;
    holds.MergeBones(part, takesRoot);
    holds = Again(holds);
    Check(holds.clip.tracks.size() == 2, "Merging made a second track for a bone");
    Check(Near(holds.clip.Sample(Rig(), .25f)[0].translation[0], .5f), "The part did not replace the bone");
    Check(Near(holds.clip.Sample(Rig(), .9f)[0].translation[0], 1), "A short part did not hold its end");
    Check(CountEvents(holds) == 3, "Events came along unasked");
    auto repeats = clip;
    repeats.MergeBones(part, takesRoot, true, true);
    repeats = Again(repeats);
    auto start = part;
    start.events[0].time = 0;
    auto once = clip;
    once.MergeBones(start, takesRoot, true, true);
    Check(CountEvents(once) == 3 + 4, "An event of the start came at the end too, where no round begins");
    Check(Near(repeats.clip.Sample(Rig(), .75f)[0].translation[0], .5f), "A short part did not start again");
    // The part has events at 0.1 and 0.5 s, and starts again at 0.5 s.
    Check(CountEvents(repeats) == 3 + 4, "The events of the part did not come along each time");
    for (size_t i = 1; i < repeats.events.size(); ++i)
        Check(repeats.events[i - 1].time <= repeats.events[i].time, "The events are not in order");

    auto other = Clip(little, 101, 1);
    other.clip.info.hierarchyCRC = kRig + 1;
    Check(Rejects([&] { clip.MergeBones(other, takesRoot); }), "A clip of another skeleton was merged");
}
void Turn(bool little)
{
    auto clip = Clip(little, 99, 1);
    clip.TurnBone(kRoot, {0, 1, 0, 0}, 0, 180);
    clip = Again(clip);
    const auto rig = Rig();
    const auto half = rig.WorldPose(clip.clip.Sample(rig, .5f));
    const auto end = rig.WorldPose(clip.clip.Sample(rig, 1));
    Check(Near(half[0].m[0][0], 0) && Near(std::abs(half[0].m[0][2]), 1), "Half of the turn is not 90 degrees");
    Check(Near(end[0].m[0][0], -1) && Near(end[0].m[2][2], -1), "The turn did not end at 180 degrees");
    Check(Near(end[1].m[3][1], 1), "A bone below did not stay on the axis");
    Check(Rejects([&] { clip.TurnBone(kHand, {0, 1, 0, 0}, 0, 180); }), "A bone without a track was turned");
}
void Cut(bool little)
{
    auto clip = Clip(little, 99, 1);
    clip.Cut(.4f, .8f);
    clip = Again(clip);
    Check(Near(clip.clip.info.duration, .4f), "The cut clip has the wrong length");
    Check(Near(clip.clip.Sample(Rig(), 0)[0].translation[0], .4f) &&
              Near(clip.clip.Sample(Rig(), .4f)[0].translation[0], .8f),
          "The cut clip does not begin and end where it was cut");
    Check(CountEvents(clip) == 1 && clip.events[0].type == kEventType + 1 && Near(clip.events[0].time, .1f) &&
              clip.events[0].key == 991,
          "The event inside the cut is not the one that was there");
    clip.Cut(.2f, .4f);
    Check(CountEvents(clip) == 0, "An event outside the cut is still there");
}
void References(bool little)
{
    // A sound that only a gone event needs is not loaded for nothing.
    auto clip = Clip(little, 99, 1);
    clip.references.push_back({kSound, kSoundCRC});
    clip = Again(clip);
    Check(clip.references.size() == 1 && clip.references[0].crc == kSoundCRC, "The reference was lost");
    auto both = clip;
    both.events[2].parameters = both.events[0].parameters; // two gone events with the same sound
    both.Cut(.4f, .8f);
    Check(both.references.empty(), "The reference of two gone events is still there");
    clip.Cut(.4f, .8f);
    Check(clip.references.empty(), "The reference of a gone event is still there");
}
// The game moves the object by the steps of one bone, from the origin on.
void Motion(bool little)
{
    constexpr float kTurn = 1.5707963f;
    const auto walk = [&]
    {
        auto clip = Clip(little, 99, 1);
        clip.moveBone = kRoot;
        std::vector<CMTransforms> frames(31);
        for (int i = 0; i <= 30; ++i)
        {
            // A quarter of a circle to the left, a meter in radius.
            const float angle = kTurn * i / 30;
            frames[i].translation = {std::cos(angle) - 1, 0, std::sin(angle), 0};
            frames[i].rotation = {0, -std::sin(angle / 2), 0, std::cos(angle / 2)};
        }
        clip.SetSamples(kRoot, frames, true, true, false);
        return clip;
    };
    auto cut = walk();
    cut.Cut(.4f, .8f);
    cut = Again(cut);
    // The same arc, only shorter.
    for (const float time : {0.f, .2f, .4f})
    {
        const auto pose = cut.clip.Sample(Rig(), time)[0], want = walk().clip.Sample(Rig(), time)[0];
        for (int i = 0; i < 4; ++i)
            Check(Near(pose.translation[i], want.translation[i]) && Near(pose.rotation[i], want.rotation[i]),
                  "A cut clip does not begin at the origin and go the same way");
    }
    auto part = walk(), rounds = walk();
    part.Cut(0, .5f);
    rounds.MergeBones(part, [](uint32_t bone) { return bone == kRoot; }, true);
    rounds = Again(rounds);
    for (int i = 0; i <= 30; ++i)
    {
        const auto pose = rounds.clip.Sample(Rig(), i * kFrame)[0], want = walk().clip.Sample(Rig(), i * kFrame)[0];
        for (int k = 0; k < 4; ++k)
            Check(Near(pose.translation[k], want.translation[k]) && Near(pose.rotation[k], want.rotation[k]),
                  "A second round does not go on where the first one ended");
    }
}
void Jump(bool little)
{
    auto clip = Clip(little, 99, 1);
    for (auto& track : clip.clip.tracks)
        if (track.boneCRC == kArm)
            track.translation = {{0, .5f, {}, {}, false}, {.5f, .5f, {}, {3, 0, 0, 0}, true}};
    clip = Again(clip);
    Check(Near(clip.clip.Sample(Rig(), .4f)[1].translation[0], 0) &&
              Near(clip.clip.Sample(Rig(), .9f)[1].translation[0], 3),
          "A jump keeps the value before it");
}
void TurnAdditive(bool little)
{
    auto clip = Clip(little, 99, 1);
    clip.clip.info.flags |= 1;
    Check(clip.clip.IsAdditive(), "The flag for additive clips is another one");
    auto rig = Rig();
    rig.bones[2].bind.translation = {1, 2, 3, 0};
    clip.TurnBone(rig, kHand, {0, 1, 0, 0}, 90, 90);
    for (const auto& track : clip.clip.tracks)
        if (track.boneCRC == kHand)
            Check(Near(track.translation[0].from[1], 0) && Near(track.rotation[0].from[1], std::sqrt(.5f)),
                  "A turn in an additive clip brought the rest pose with it");
}
void TurnBounds()
{
    auto clip = Clip(false, 99, 1);
    auto rig = Rig();
    rig.centerBone = 1;
    const RZAnimEdit::Bounds sphere{0, 1, {1, 2, 3, .5f}, {1, 2, 3, .5f}};
    clip.bounds = {sphere};
    clip.TurnBone(rig, kHand, {0, 1, 0, 0}, 180, 180);
    Check(clip.bounds[0].from == sphere.from, "A hand turned the sphere around the body");
    clip.TurnBone(rig, kRoot, {0, 1, 0, 0}, 0, 180);
    const ANValue& from = clip.bounds[0].from;
    const ANValue& to = clip.bounds[0].to;
    Check(Near(from[0], 1) && Near(from[2], 3), "The sphere turned before the body");
    Check(Near(to[0], -1) && Near(to[1], 2) && Near(to[2], -3) && Near(to[3], .5f),
          "The sphere did not turn with the body");
}
void Samples(bool little)
{
    auto clip = Clip(little, 99, 1);
    std::vector<CMTransforms> frames(31);
    for (int i = 0; i <= 30; ++i)
        frames[i].translation = {i < 15 ? 0.f : 1.f, i * .1f, 0, 0};
    clip.SetSamples(kHand, frames, true, false, false);
    clip = Again(clip);
    Check(Has(clip, kHand) && clip.clip.tracks.size() == 3, "The new bone has no track");
    for (const auto& track : clip.clip.tracks)
        if (track.boneCRC == kHand)
            Check(track.translation.size() <= 4 && track.rotation.empty(), "Straight parts have too many keys");
    for (int i = 0; i <= 30; ++i)
    {
        const auto pose = clip.clip.Sample(Rig(), i * kFrame);
        Check(Near(pose[2].translation[0], i < 15 ? 0.f : 1.f) && Near(pose[2].translation[1], i * .1f),
              "A frame has another value");
    }
}
void Unknown(bool little)
{
    // Better no clip than one whose events are guessed.
    auto clip = Clip(little, 99, 1);
    auto package = RZAnimEdit::BuildPackage({clip}, 900);
    const std::function<void(CMChunk&)> damage = [&](CMChunk& chunk)
    {
        if (chunk.GetMaskedID() == HAnim_Events)
            chunk.children.pop_back();
        for (CMChunk& child : chunk.children)
            damage(child);
    };
    for (CMChunk& root : package.rootChunks)
        damage(root);
    Check(Rejects([&] { RZAnimEdit::LoadAll(package); }), "A row without parameters was accepted");
}
void Rename(bool little)
{
    auto clip = Clip(little, 99, 1);
    clip.Rename("My Shot");
    auto same = Clip(little, 99, 1);
    same.Rename("MY SHOT");
    Check(clip.crc != 99 && clip.crc == same.crc, "The CRC does not come from the name");
    Check(Again(clip).clip.name == "My Shot", "The new name was not written");
    Check(Rejects([&] { clip.Rename(std::string(64, 'a')); }), "A name was accepted that does not fit");
}
} // namespace

int main()
{
    try
    {
        for (bool little : {false, true})
        {
            WriteAndRead(little);
            Keep(little);
            Merge(little);
            Turn(little);
            Cut(little);
            Rename(little);
            References(little);
            Motion(little);
            Jump(little);
            TurnAdditive(little);
            Samples(little);
            Unknown(little);
        }
        TurnBounds();
        std::puts("Animation edit tests passed");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
