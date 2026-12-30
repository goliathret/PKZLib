#pragma once
#include "../RZHierarchy.h"
#include "GltfFile.h"
#include <optional>

namespace pkzlib::gltf
{
void Mirror(CMTransforms& t);
BUMatrix Mirror(BUMatrix m);

std::string Hex(uint32_t value);
uint32_t ParseCRC(const std::string& text);
std::string BoneName(const RZHierarchy::Bone& bone);

std::vector<CMTransforms> BindPose(const RZHierarchy& skeleton);
std::optional<BUMatrix> TryInvert(const BUMatrix& m);
BUMatrix Invert(const BUMatrix& m);

BUJson WriteTransforms(BUJson node, const CMTransforms& t);

struct SkeletonNodes
{
    BUJson nodes, roots, skin;
};
SkeletonNodes WriteSkeleton(Writer& out, const RZHierarchy& skeleton);
} // namespace pkzlib::gltf
