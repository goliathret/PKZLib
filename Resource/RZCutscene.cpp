#include "RZCutscene.h"
#include "RZAudioSample.h"
#include "ResourceLookup.h"
#include "detail/AnimationReader.h"
#include "../Formats/TASM2/Xbox360.h"
#include <algorithm>

using pkzlib::animation_detail::Reader;
using PKZFormat::TASM2::Xbox360::CameraTrackLayout;
using PKZFormat::TASM2::Xbox360::CutsceneLayout;

RZCutscene RZCutscene::Load(const PKPackage& package, const CMChunk& resource,
                           const std::vector<const PKPackage*>& dependencies)
{
    const auto* rawHeader = resource.FindChild(GenSub_ResourceHeader);
    const auto* body = resource.FindChild(CutScene);
    const auto* header = body ? body->FindChild(CutScene_Header) : nullptr;
    const auto* actorData = body ? body->FindChild(CutScene_Data) : nullptr;
    if (!rawHeader || !header || !actorData || !(resource.isLittleEndian || resource.HasWideLength()) ||
        header->version != CutsceneLayout::kHeaderVersion || actorData->version != CutsceneLayout::kActorsVersion)
        throw std::runtime_error("Unsupported cutscene layout.");

    const CMChunkResourceHeader resourceHeader(*rawHeader);
    const auto* post = package.FindRootAtOffset(resourceHeader.GetDataOffset());
    const auto* postHeader = post && post->GetMaskedID() == Gen_PostLoadData ? post->FindChild(GenSub_ResourceHeader) : nullptr;
    const auto* streamTable = postHeader ? post->FindChild(CutScene_PostLoadHeader) : nullptr;
    if (!streamTable || streamTable->version != CutsceneLayout::kStreamHeaderVersion ||
        !CMChunkResourceHeader(*postHeader).IsSameResource(resourceHeader))
        throw std::runtime_error("Cutscene post-load data is missing or incompatible.");

    const bool little = resource.isLittleEndian;
    RZCutscene scene;
    scene.name = resourceHeader.GetName();
    Reader info(header->data, little);
    scene.duration = info.F32();
    const uint32_t actorCount = info.U32();
    info.Skip(4);
    const size_t listCount = info.U32();
    if (listCount > (info.limit - info.at) / 4 || scene.duration < 0 || scene.duration > 86400 ||
        actorCount != actorData->data.size() / CutsceneLayout::kActorSize ||
        actorData->data.size() % CutsceneLayout::kActorSize)
        throw std::runtime_error("Invalid cutscene header or actor table.");
    info.Skip(listCount * 4);
    const uint32_t eventCount = info.U32();
    if (eventCount != (info.limit - info.at) / CutsceneLayout::kEventSize ||
        (info.limit - info.at) % CutsceneLayout::kEventSize)
        throw std::runtime_error("Invalid cutscene event table.");
    for (uint32_t i = 0; i < eventCount; ++i)
        scene.events.push_back({info.U32(), info.U32(), info.F32(), {info.U32(), info.U32(), info.U32()}});

    Reader actors(actorData->data, little);
    std::vector<ResourceReference> animations;
    animations.reserve(actorCount);
    scene.actors.reserve(actorCount);
    for (uint32_t i = 0; i < actorCount; ++i)
    {
        scene.actors.push_back({actors.U32(), actors.U32(), actors.U32(), actors.U32(), actors.F32(), actors.F32(), {}});
        animations.push_back({kCMResourceType_HAnim, scene.actors.back().animationCRC});
    }
    const auto locations = ResolveResources(package, dependencies, animations, &resourceHeader);
    for (size_t i = 0; i < animations.size(); ++i)
        if (const auto found = locations.find(animations[i].Key()); found != locations.end() && found->second)
            scene.actors[i].animation = RZHAnim::Load(*found->second.package, *found->second.chunk,
                                                      RZHAnim::LoadMode::Cutscene);

    Reader streams(streamTable->data, little);
    const uint32_t streamCount = streams.U32();
    if (streamCount != (streams.limit - streams.at) / CutsceneLayout::kStreamEntrySize ||
        (streams.limit - streams.at) % CutsceneLayout::kStreamEntrySize)
        throw std::runtime_error("Invalid cutscene stream table.");
    for (uint32_t i = 0; i < streamCount; ++i)
        scene.streams.push_back({streams.F32(), streams.F32(), streams.U32(), streams.U32()});

    const auto* firstKeys = post->FindChild(HAnim_Resource);
    for (const StreamEntry& entry : scene.streams)
    {
        if ((entry.flags & 1) == 0 || scene.actors.empty())
            continue;
        auto key = std::find_if(post->children.begin(), post->children.end(), [&](const CMChunk& chunk) {
            return firstKeys && chunk.offset >= firstKeys->offset && chunk.offset - firstKeys->offset == entry.offset;
        });
        for (Actor& actor : scene.actors)
        {
            if (key == post->children.end() || key->GetMaskedID() != HAnim_Resource || key->version != 3)
                throw std::runtime_error("Cutscene animation stream is missing an actor slice.");
            if (actor.animation)
                actor.animation->AppendKeyframes(*key, little, RZHAnim::ByteRange(resourceHeader, little));
            ++key;
        }
    }

    for (const CMChunk* block : post->FindChildren(CutScene_Audio))
        for (const CMChunk* sample : block->FindChildren(CutScene_Audio_SampleData))
            if (RZAudioSample::IsSampleChunk(*sample) && !RZAudioSample::ContinuesTrack(*sample))
            {
                Reader audio(sample->data, little);
                scene.audio.push_back({sample, audio.U32(), audio.U32(), audio.F32()});
            }
    return scene;
}

bool RZCameraTrack::Matches(const CMChunk& chunk)
{
    if (chunk.GetMaskedID() != BinaryData_Data || chunk.version != 2 ||
        !(chunk.isLittleEndian || chunk.HasWideLength()) || chunk.data.size() < 40)
        return false;
    Reader reader(chunk.data, chunk.isLittleEndian);
    if (reader.U32() != CameraTrackLayout::kVersion)
        return false;
    reader.Skip(12);
    return reader.U32() == CameraTrackLayout::kTransformChannel &&
           reader.U32() == CameraTrackLayout::kTransformSize;
}

RZCameraTrack RZCameraTrack::Load(const CMChunk& chunk)
{
    if (!Matches(chunk))
        throw std::runtime_error("Unsupported camera track layout.");
    Reader reader(chunk.data, chunk.isLittleEndian);
    reader.Skip(4);
    const size_t frameCount = reader.U32();
    RZCameraTrack track;
    track.framesPerSecond = reader.U32();
    const uint32_t channelCount = reader.U32();
    reader.Skip(8);
    const size_t transformsOffset = reader.U32();
    const uint32_t pointTag = reader.U32();
    const uint32_t pointStride = reader.U32();
    const size_t pointsOffset = reader.U32();
    if (frameCount == 0 || track.framesPerSecond == 0 || channelCount != 2 || transformsOffset != reader.at ||
        pointTag != CameraTrackLayout::kPointChannel || pointStride != CameraTrackLayout::kPointSize ||
        pointsOffset < transformsOffset || pointsOffset > reader.limit ||
        (pointsOffset - transformsOffset) % CameraTrackLayout::kTransformSize ||
        frameCount != (pointsOffset - transformsOffset) / CameraTrackLayout::kTransformSize ||
        (reader.limit - pointsOffset) % pointStride || frameCount != (reader.limit - pointsOffset) / pointStride)
        throw std::runtime_error("Invalid camera track channel table.");

    for (size_t i = 0; i < frameCount; ++i)
    {
        BUMatrix matrix;
        for (auto& column : matrix.m)
            for (float& component : column)
                component = reader.F32();
        matrix.m[3][3] = 1;
        track.transforms.push_back(matrix);
    }
    for (size_t i = 0; i < frameCount; ++i)
    {
        const float x = reader.F32(), z = reader.F32(), y = reader.F32();
        track.points.emplace_back(x, y, z);
    }
    return track;
}
