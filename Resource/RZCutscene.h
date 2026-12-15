#pragma once
#include "RZHAnim.h"

class RZCutscene
{
    // *insert "wow" sound effect*
public:
    struct Actor
    {
        uint32_t objectCRC, animationCRC, attachmentObjectCRC, attachmentBoneCRC;
        float start, duration;
        std::optional<RZHAnim> animation;
    };
    struct Event
    {
        uint32_t type, flags;
        float time;
        std::array<uint32_t, 3> arguments;
    };
    struct StreamEntry
    {
        float start, end;
        uint32_t offset, flags;
    };
    struct AudioTrack
    {
        const CMChunk* sample;
        uint32_t languageMask, streamIndex;
        float start;
    };

    std::string name;
    float duration = 0;
    std::vector<Actor> actors;
    std::vector<Event> events;
    std::vector<StreamEntry> streams;
    std::vector<AudioTrack> audio;

    static RZCutscene Load(const PKPackage& package, const CMChunk& resource,
                           const std::vector<const PKPackage*>& dependencies = {});
};

class RZCameraTrack
{
public:
    uint32_t framesPerSecond = 0;
    std::vector<BUMatrix> transforms;
    std::vector<BUVector3> points;

    float Duration() const { return transforms.empty() ? 0 : float(transforms.size() - 1) / framesPerSecond; }
    static bool Matches(const CMChunk& chunk);
    static RZCameraTrack Load(const CMChunk& chunk);
};
