#pragma once
#include "RZHAnim.h"
#include <functional>
#include <string>
#include <vector>

// An animation that can be changed and written back: take the arm of one clip, put it on another, turn the
// whole body, cut out a part. Everything that is not a bone track (events, bounds, morphs) goes along as it is.
class RZAnimEdit
{
public:
    using BoneFilter = std::function<bool(uint32_t boneCRC)>;

    // What a frame has beside its tracks, byte for byte in the order of the package.
    struct FrameExtra
    {
        float time = 0;
        uint8_t flags = 0, morphCount = 0;
        std::vector<uint8_t> motion, morphs;
    };

    RZHAnim clip;
    uint32_t crc = 0, languageMask = 0x1F;
    bool littleEndian = false;

    static RZAnimEdit Load(const PKPackage& package, const CMChunk& resource);
    // Looks for a CRC in all animation libraries. Throws when it is not there.
    static RZAnimEdit Load(const PKPackage& package, uint32_t crc);

    // A new name also gets a new CRC, from the name in capitals as for all resources.
    void Rename(const std::string& name);

    // Bones without a track keep what the animation below them in the blend tree says.
    void KeepBones(const BoneFilter& keep);
    // Takes these bones from another clip, in place of the own ones. A shorter part holds its last pose,
    // or starts again with repeat. With events, also takes what the part does (sounds, the moment of a shot).
    void MergeBones(const RZAnimEdit& part, const BoneFilter& take, bool repeat = false, bool events = false);
    // Turns a bone and all below it around an axis of its parent, from one angle to another over the clip.
    // Without the skeleton, the animation needs a track for the bone.
    void TurnBone(const RZHierarchy& skeleton, uint32_t boneCRC, const ANValue& axis, float fromDegrees,
                  float toDegrees);
    void TurnBone(uint32_t boneCRC, const ANValue& axis, float fromDegrees, float toDegrees);
    // Keeps the part between two times, which begins at 0 after that. Drops events outside of it.
    void Cut(float start, float end);

    // Both halves of the resource, big or little endian as it was loaded. The first belongs into the library
    // 0x6, the second is the data at that offset of the package.
    CMChunk BuildResource(uint64_t dataOffset) const;
    CMChunk BuildPostLoad(uint64_t dataOffset) const;
    CMChunk BuildKeyframes() const;

    // A package with these animations, each with a cue of the same name to play it by.
    static PKPackage BuildPackage(const std::vector<RZAnimEdit>& clips, uint32_t packageId);
    // CRC of the cue that BuildPackage makes for this clip.
    uint32_t CueCRC() const;

private:
    CMChunk resource, postLoad; // as they were loaded
    std::vector<FrameExtra> extras;

    void ReadExtras(const CMChunk& buffer);
    uint32_t PostLoadCRC(const CMChunk& post) const;
};
