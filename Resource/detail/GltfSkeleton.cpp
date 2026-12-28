#include "GltfSkeleton.h"
#include "../../BaseUtils/BUCRC.h"
#include "AnimationMath.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace pkzlib::animation_detail;

namespace pkzlib::gltf
{
void Mirror(CMTransforms& t)
{
    t.translation[0] = -t.translation[0];
    t.rotation[1] = -t.rotation[1];
    t.rotation[2] = -t.rotation[2];
}
BUMatrix Mirror(BUMatrix m)
{
    for (int i = 1; i < 4; ++i)
    {
        m.m[0][i] = -m.m[0][i];
        m.m[i][0] = -m.m[i][0];
    }
    m.m[0][3] = -m.m[0][3];
    return m;
}

std::string Hex(uint32_t value)
{
    char text[12];
    std::snprintf(text, sizeof(text), "0x%08X", value);
    return text;
}
uint32_t ReadCRC(const std::string& text)
{
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        char* end = nullptr;
        const unsigned long value = std::strtoul(text.c_str() + 2, &end, 16);
        if (*end || text.size() > 10)
            throw std::runtime_error("\"" + text + "\" is no CRC.");
        return static_cast<uint32_t>(value);
    }
    return BUCRC().Generate(text);
}
std::string BoneName(const RZHierarchy::Bone& bone)
{
    return !bone.name.empty() && BUCRC().Generate(bone.name) == bone.crc ? bone.name : Hex(bone.crc);
}
std::vector<CMTransforms> BindPose(const RZHierarchy& skeleton)
{
    std::vector<CMTransforms> pose;
    for (const RZHierarchy::Bone& bone : skeleton.bones)
        pose.push_back(bone.bind);
    return pose;
}

std::optional<BUMatrix> TryInvert(const BUMatrix& m)
{
    // The upper part by its cofactors, so that any scale works.
    const auto at = [&](int r, int c) { return double(m.m[c][r]); };
    double cofactor[3][3], determinant = 0;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            cofactor[r][c] = at((r + 1) % 3, (c + 1) % 3) * at((r + 2) % 3, (c + 2) % 3) -
                             at((r + 1) % 3, (c + 2) % 3) * at((r + 2) % 3, (c + 1) % 3);
    for (int c = 0; c < 3; ++c)
        determinant += at(0, c) * cofactor[0][c];
    if (std::abs(determinant) < 1e-12)
        return std::nullopt;
    BUMatrix out;
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out.m[c][r] = float(cofactor[c][r] / determinant);
    for (int r = 0; r < 3; ++r)
        out.m[3][r] =
            float(-(double(out.m[0][r]) * at(0, 3) + double(out.m[1][r]) * at(1, 3) + double(out.m[2][r]) * at(2, 3)));
    return out;
}
BUMatrix Invert(const BUMatrix& m)
{
    const std::optional<BUMatrix> inverse = TryInvert(m);
    if (!inverse)
        throw std::runtime_error("A bone has no size.");
    return *inverse;
}
BUJson WriteTransforms(BUJson node, const CMTransforms& t)
{
    const auto list = [](const ANValue& value, size_t count)
    {
        BUJson out = BUJson::Array();
        for (size_t i = 0; i < count; ++i)
            out.Add(value[i]);
        return out;
    };
    node.Set("translation", list(t.translation, 3))
        .Set("rotation", list(Normalize(t.rotation), 4))
        .Set("scale", list(t.scale, 3));
    return node;
}

SkeletonNodes WriteSkeleton(Writer& out, const RZHierarchy& skeleton)
{
    const size_t count = skeleton.bones.size();
    BUJson nodes = BUJson::Array(), roots = BUJson::Array(), joints = BUJson::Array();
    std::vector<BUJson> children(count, BUJson::Array());
    std::vector<uint32_t> rootBones;
    for (size_t i = 0; i < count; ++i)
    {
        joints.Add(uint64_t(i));
        const uint32_t parent = skeleton.bones[i].parent;
        if (parent < count)
            children[parent].Add(uint64_t(i));
        else
            rootBones.push_back(uint32_t(i));
    }
    for (size_t i = 0; i < count; ++i)
    {
        CMTransforms bind = skeleton.bones[i].bind;
        Mirror(bind);
        BUJson node = WriteTransforms(BUJson::Object({{"name", BoneName(skeleton.bones[i])}}), bind);
        if (!children[i].Items().empty())
            node.Set("children", std::move(children[i]));
        nodes.Add(std::move(node));
    }
    // A skin needs one bone above all others.
    if (rootBones.size() > 1)
    {
        BUJson list = BUJson::Array();
        for (const uint32_t bone : rootBones)
            list.Add(bone);
        roots.Add(uint64_t(nodes.Items().size()));
        nodes.Add(BUJson::Object({{"name", "Skeleton"}, {"children", std::move(list)}}));
    }
    else
        roots.Add(rootBones.at(0));

    std::vector<float> inverse;
    for (const BUMatrix& world : skeleton.WorldPose(BindPose(skeleton)))
    {
        const BUMatrix m = Mirror(Invert(world));
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r)
                inverse.push_back(r == 3 ? float(c == 3) : m.m[c][r]);
    }
    BUJson skin = BUJson::Object(
        {{"joints", std::move(joints)}, {"inverseBindMatrices", out.Accessor(inverse, "MAT4", 16, kFloat)}});
    return {std::move(nodes), std::move(roots), std::move(skin)};
}
} // namespace pkzlib::gltf
