#pragma once
#include "../RZHierarchy.h"
#include "GltfFile.h"
#include <optional>

// What scenes with animations and those with models have in common: the skeleton, and its bones by name.
// The game's space is left handed, glTF is right handed. So x has the other sign in a file.
namespace pkzlib::gltf
{
// Into the other hand and back.
void Mirror(CMTransforms& t);
BUMatrix Mirror(BUMatrix m);

std::string Hex(uint32_t value);
// Takes a name, or a CRC as 0x17CE8E22.
uint32_t ReadCRC(const std::string& text);
// The name, or the CRC for a bone whose name the package does not have.
std::string BoneName(const RZHierarchy::Bone& bone);

std::vector<CMTransforms> BindPose(const RZHierarchy& skeleton);
std::optional<BUMatrix> TryInvert(const BUMatrix& m);
BUMatrix Invert(const BUMatrix& m);

BUJson WriteTransforms(BUJson node, const CMTransforms& t);

struct SkeletonNodes
{
    BUJson nodes, roots, skin; // the first nodes are the bones, in their order
};
SkeletonNodes WriteSkeleton(Writer& out, const RZHierarchy& skeleton);
} // namespace pkzlib::gltf
