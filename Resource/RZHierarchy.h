#pragma once
#include "AnimationTypes.h"
#include "ResourceHeader.h"
#include <string>
#include <vector>

class RZHierarchy
{
public:
    struct Bone
    {
        std::string name;
        uint32_t crc = 0, parent = UINT32_MAX;
        CMTransforms bind;
        BUMatrix localBind, inverseBind;
    };

    std::string name;
    uint32_t crc = 0;
    std::vector<Bone> bones;
    // The bone that spheres around the body are measured from, such as the hips.
    uint32_t centerBone = 0;

    static RZHierarchy Load(const CMChunk& resource, bool littleEndian);
    static RZHierarchy Load(const PKPackage& package, const CMChunkResourceHeader& header);
    std::vector<BUMatrix> WorldPose(const std::vector<CMTransforms>& local) const;

    // One chunk for insert() into Gen_HierarchyLibrary, for the Xbox 360. It has the bones and their rest pose. What
    // the game also has for its own ones is left out: the shapes for collisions and the limits of the bones.
    CMChunk Build() const;
};
