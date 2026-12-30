#pragma once
#include "RZHAnim.h"
#include <functional>
#include <string>
#include <utility>
#include <vector>

class RZAnimEdit
{
public:
    using BoneFilter = std::function<bool(uint32_t boneCRC)>;

    struct Event
    {
        static constexpr uint32_t kOwnParameters = 0xFFFFFFFF;

        float time = 0;
        uint32_t type = 0, flags = 0;
        uint32_t key = kOwnParameters;
        std::vector<uint8_t> parameters;
    };
    struct Reference
    {
        uint32_t type = 0, crc = 0;
    };
    struct Bounds
    {
        float start = 0, end = 0;
        ANValue from{}, to{};
    };

    RZHAnim clip;
    uint32_t crc = 0, languageMask = 0x1F;
    bool isLittleEndian = false;
    uint32_t moveBone = 0;
    std::vector<Event> events;
    std::vector<Reference> references;
    std::vector<Bounds> bounds;
    std::vector<std::pair<float, std::vector<uint8_t>>> camera;
    std::vector<uint8_t> blendInfo;

    static RZAnimEdit Load(const PKPackage& package, const CMChunk& resource);
    static RZAnimEdit Load(const PKPackage& package, uint32_t crc);
    static std::vector<RZAnimEdit> LoadAll(const PKPackage& package);

    void Rename(const std::string& name);

    void KeepBones(const BoneFilter& keep);
    void MergeBones(const RZAnimEdit& part, const BoneFilter& take, bool repeat = false, bool withEvents = false);
    void RotateBone(const RZHierarchy& skeleton, uint32_t boneCRC, const ANValue& axis, float fromDegrees,
                  float toDegrees);
    void RotateBone(uint32_t boneCRC, const ANValue& axis, float fromDegrees, float toDegrees);
    void Cut(float start, float end);
    void SetSamples(uint32_t boneCRC, const std::vector<CMTransforms>& frames, bool translation, bool rotation,
                    bool scale);

    CMChunk BuildResource(uint64_t dataOffset) const;
    CMChunk BuildPostLoad(uint64_t dataOffset) const;
    CMChunk BuildKeyframes() const;
    CMChunk Build() const;
    CMChunk BuildCue() const;

    static PKPackage BuildPackage(const std::vector<RZAnimEdit>& clips, uint32_t packageId);
    uint32_t CueCRC() const;

private:
    void ReadEvents(const CMChunk& chunk);
    void ReadExtras(const CMChunk& buffer);
    void DropReferences(const std::vector<Event>& gone);
    uint32_t PostLoadCRC(const CMChunk& post) const;
};
