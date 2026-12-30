#pragma once
#include "RZHAnim.h"
#include <functional>
#include <string>
#include <utility>
#include <vector>

// An animation that can be changed and written back: take the arm of one clip, put it on another, turn the
// whole body, cut out a part. It holds everything that a package has about a clip, so it can also be made from
// nothing. RZAnimScene.h turns it into a file that other programs can edit.
class RZAnimEdit
{
public:
    using BoneFilter = std::function<bool(uint32_t boneCRC)>;

    // Something that happens at a time: a sound, a web that leaves the hand. The type says what, the
    // parameters say which. An object that does not know a type ignores it.
    struct Event
    {
        static constexpr uint32_t kOwnParameters = 0xFFFFFFFF;

        float time = 0;
        uint32_t type = 0, flags = 0;
        // Events with the same key share one block of parameters in the game, whichever was loaded first. So
        // it stays only as long as the parameters are the same, and kOwnParameters is for changed ones.
        uint32_t key = kOwnParameters;
        std::vector<uint8_t> parameters; // in the byte order of the package
    };
    // A resource that an event needs, such as a sound.
    struct Reference
    {
        uint32_t type = 0, crc = 0;
    };
    // A sphere around the body, from the center bone of the skeleton: x, y, z and the radius. The game does not draw
    // what is outside of the picture.
    struct Bounds
    {
        float start = 0, end = 0;
        ANValue from{}, to{};
    };

    RZHAnim clip; // with its morphs
    uint32_t crc = 0, languageMask = 0x1F;
    bool littleEndian = false;
    uint32_t moveBone = 0;     // CRC of the bone that moves the object through the world, or 0
    std::vector<Event> events; // by time
    std::vector<Reference> references;
    std::vector<Bounds> bounds;
    // As in the package, only a few clips have them: curves of a camera, and points for blending.
    std::vector<std::pair<float, std::vector<uint8_t>>> camera;
    std::vector<uint8_t> blendInfo;

    static RZAnimEdit Load(const PKPackage& package, const CMChunk& resource);
    // Looks for a CRC in all animation libraries. Throws when it is not there.
    static RZAnimEdit Load(const PKPackage& package, uint32_t crc);
    // Every clip of a package. Throws if one of them can not be changed.
    static std::vector<RZAnimEdit> LoadAll(const PKPackage& package);

    // A new name also gets a new CRC, from the name in capitals as for all resources.
    void Rename(const std::string& name);

    // Bones without a track keep what the animation below them in the blend tree says.
    void KeepBones(const BoneFilter& keep);
    // Takes these bones from another clip, in place of the own ones. A shorter part holds its last pose,
    // or starts again with repeat. With events, also takes what the part does (sounds, the moment of a shot).
    void MergeBones(const RZAnimEdit& part, const BoneFilter& take, bool repeat = false, bool withEvents = false);
    // Turns a bone and all below it around an axis of its parent, from one angle to another over the clip.
    // Without the skeleton, the animation needs a track for the bone.
    void TurnBone(const RZHierarchy& skeleton, uint32_t boneCRC, const ANValue& axis, float fromDegrees,
                  float toDegrees);
    void TurnBone(uint32_t boneCRC, const ANValue& axis, float fromDegrees, float toDegrees);
    // Keeps the part between two times, which begins at 0 after that. Drops events outside of it.
    void Cut(float start, float end);
    // Gives a bone these values, one for each frame from 0 to the end, with as few keys as they need.
    void SetSamples(uint32_t boneCRC, const std::vector<CMTransforms>& frames, bool translation, bool rotation,
                    bool scale);

    // Both halves of the resource, big or little endian as it was loaded. The first belongs into the library
    // 0x6, the second is the data at that offset of the package.
    CMChunk BuildResource(uint64_t dataOffset) const;
    CMChunk BuildPostLoad(uint64_t dataOffset) const;
    CMChunk BuildKeyframes() const;
    // Both halves as one chunk for insert() into Gen_HAnimLibrary, see PKChunkBuilders::Link.
    CMChunk Build() const;
    // The cue of the same name to play it by, for Gen_AnimCueLibrary.
    CMChunk BuildCue() const;

    // A package with these animations, each with a cue of the same name to play it by.
    static PKPackage BuildPackage(const std::vector<RZAnimEdit>& clips, uint32_t packageId);
    // CRC of the cue that BuildCue makes for this clip.
    uint32_t CueCRC() const;

private:
    void ReadEvents(const CMChunk& chunk);
    void ReadExtras(const CMChunk& buffer);
    void DropReferences(const std::vector<Event>& gone);
    uint32_t PostLoadCRC(const CMChunk& post) const;
};
