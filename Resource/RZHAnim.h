#pragma once
#include "RZHierarchy.h"

struct RZAnimInfo
{
    uint32_t hierarchyCRC = 0, flags = 0, displacementBone = UINT32_MAX;
    uint32_t boneCount = 0, morphCount = 0;
    float duration = 0, interval = 0;
    CMTransforms displacement;
};

class RZHAnim
{
public:
    enum class LoadMode
    {
        Metadata,
        Cutscene,
        Keyframes
    };

    struct Segment
    {
        float start = 0, end = 0;
        ANValue from{}, to{};
        bool interpolate = false;
    };
    struct Track
    {
        uint32_t boneCRC = 0;
        std::vector<Segment> translation, rotation, scale;
    };
    struct MorphTrack
    {
        uint32_t crc = 0;
        std::vector<Segment> weights;
    };

    std::string name;
    RZAnimInfo info;
    std::vector<Track> tracks;
    std::vector<MorphTrack> morphTracks;

    // v21 info and v5 packed keys.
    static RZHAnim Load(const PKPackage& package, const CMChunk& resource,
                        LoadMode mode = LoadMode::Keyframes);
    bool IsAdditive() const { return (info.flags & 1) != 0; }
    std::vector<int> Map(const RZHierarchy& skeleton) const;
    std::vector<CMTransforms> Sample(const RZHierarchy& skeleton, float time) const;
    RZMorphWeights SampleMorphs(float time) const;
    // a track get the identity delta (no translation, no rotation, unit scale).
    std::vector<CMTransforms> SampleDelta(const RZHierarchy& skeleton, float time) const;
    void AppendKeyframes(const CMChunk& buffer, bool littleEndian, float byteRange);
    static float ByteRange(const CMChunkResourceHeader& header, bool littleEndian)
    {
        return header.version == 3 && littleEndian ? .25f : .05f;
    }
};
