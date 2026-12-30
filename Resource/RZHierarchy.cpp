#include "RZHierarchy.h"
#include "detail/AnimationReader.h"
#include <algorithm>
#include <cstring>
#include <functional>
#include <unordered_set>

using namespace pkzlib::animation_detail;

RZHierarchy RZHierarchy::Load(const CMChunk& resource, bool little)
{
    const auto* header = resource.FindChild(GenSub_ResourceHeader);
    const auto* bones = Find(resource, Hierarchy_Bones);
    const auto* trs = Find(resource, Hierarchy_BonesTRS);
    const auto* names = Find(resource, Hierarchy_BoneNames);
    if (!header || !bones || (bones->version != 9 && bones->version != 11 && bones->version != 12))
        throw std::runtime_error("Missing supported hierarchy bones (v9, v11 or v12).");
    RZHierarchy result;
    CMChunkResourceHeader h(*header);
    if (h.GetResourceType() != kCMResourceType_Hierarchy)
        throw std::runtime_error("Resource is not a hierarchy.");
    result.name = h.GetName();
    result.crc = h.GetCRC();
    Reader r(bones->data, little);
    const size_t count = bones->version == 12 ? r.U8() : r.U32();
    if (bones->version == 12)
        r.Skip(3);
    if (bones->version == 9)
    {
        result.centerBone = r.U32();
        r.Skip(4);
        if (result.centerBone >= count)
            result.centerBone = 0;
    }
    else
        r.Skip(bones->version == 11 ? 12 : 4);
    if (!count || count > 512)
        throw std::runtime_error("Invalid hierarchy bone count.");
    r.Require(count * (8 + 148));
    result.bones.resize(count);
    std::unordered_set<uint32_t> hashes, indices;
    for (size_t i = 0; i < count; ++i)
    {
        const uint32_t hash = r.U32(), index = r.U32();
        if (index >= count || !hashes.insert(hash).second || !indices.insert(index).second)
            throw std::runtime_error("Invalid or ambiguous hierarchy bone CRC table.");
        result.bones[index].crc = hash;
    }
    for (size_t i = 0; i < count; ++i)
    {
        Bone& bone = result.bones[i];
        for (auto& column : bone.localBind.m)
            for (float& x : column)
                x = r.F32();
        for (auto& column : bone.inverseBind.m)
            for (float& x : column)
                x = r.F32();
        if (bones->version >= 11)
        {
            const auto parent = r.U16();
            bone.parent = parent == UINT16_MAX ? UINT32_MAX : parent;
            r.Skip(2);
        }
        else
            bone.parent = r.U32();
        r.Skip(16);
        if (bone.parent != UINT32_MAX && bone.parent >= count)
            throw std::runtime_error("Hierarchy parent index is out of range.");
        if (names && names->data.size() / 64 > i)
        {
            const char* text = reinterpret_cast<const char*>(names->data.data() + i * 64);
            bone.name.assign(text, strnlen(text, 64));
        }
    }
    if (!trs || trs->version != 3 || trs->data.size() != count * 40)
        throw std::runtime_error("Animation requires a complete v3 hierarchy bind pose.");
    Reader t(trs->data, little);
    for (auto& bone : result.bones)
    {
        for (int i = 0; i < 3; ++i)
            bone.bind.translation[i] = t.F32();
        for (float& x : bone.bind.rotation)
            x = t.F32();
        bone.bind.rotation = Normalize(bone.bind.rotation);
        for (int i = 0; i < 3; ++i)
            bone.bind.scale[i] = t.F32();
    }
    std::vector<CMTransforms> bind;
    for (auto& bone : result.bones)
        bind.push_back(bone.bind);
    result.WorldPose(bind);
    return result;
}
RZHierarchy RZHierarchy::Load(const PKPackage& package, const CMChunkResourceHeader& header)
{
    const auto* resource = package.FindChunkIf([&](const CMChunk& chunk) {
        const auto* candidate = chunk.FindChild(GenSub_ResourceHeader);
        return chunk.GetMaskedID() == GenSub_Resource && candidate &&
               CMChunkResourceHeader(*candidate).IsSameResource(header);
    });
    if (!resource)
        throw std::runtime_error("Hierarchy resource is missing from the package.");
    return Load(*resource, package.isLittleEndian);
}

CMChunk RZHierarchy::Build() const
{
    if (bones.empty() || bones.size() > 512 || name.empty() || name.size() >= CMChunkResourceHeader::kNameSize)
        throw std::runtime_error("A skeleton needs a name of up to 63 letters, and 1 to 512 bones.");
    std::vector<CMTransforms> bind;
    for (const Bone& bone : bones)
        bind.push_back(bone.bind);
    WorldPose(bind); // says so if a bone has no place
    std::vector<BUMatrix> inverse(bones.size());
    for (size_t i = 0; i < bones.size(); ++i)
    {
        inverse[i] = bones[i].bind.InverseMatrix();
        for (uint32_t above = bones[i].parent; above != UINT32_MAX; above = bones[above].parent)
            inverse[i] = inverse[i] * bones[above].bind.InverseMatrix();
    }

    CMChunk table = CMChunk::Leaf(Hierarchy_Bones, 9, {});
    table.Append<uint32_t>(static_cast<uint32_t>(bones.size()));
    table.Append<uint32_t>(centerBone);
    table.Append<float>(0);
    std::vector<std::pair<uint32_t, uint32_t>> numbers;
    for (size_t i = 0; i < bones.size(); ++i)
        numbers.emplace_back(bones[i].crc, static_cast<uint32_t>(i));
    std::sort(numbers.begin(), numbers.end());
    for (const auto& [hash, index] : numbers)
    {
        table.Append<uint32_t>(hash);
        table.Append<uint32_t>(index);
    }
    CMChunk poses = CMChunk::Leaf(Hierarchy_BonesTRS, 3, {}), names = CMChunk::Leaf(Hierarchy_BoneNames, 1, {});
    for (size_t i = 0; i < bones.size(); ++i)
    {
        const Bone& bone = bones[i];
        for (const BUMatrix& matrix : {bone.bind.Matrix(), inverse[i]})
            for (const auto& column : matrix.m)
                for (const float x : column)
                    table.Append<float>(x);
        table.Append<uint32_t>(bone.parent);
        for (int k = 0; k < 4; ++k)
            table.Append<uint32_t>(0);
        for (int k = 0; k < 3; ++k)
            poses.Append<float>(bone.bind.translation[k]);
        for (const float x : bone.bind.rotation)
            poses.Append<float>(x);
        for (int k = 0; k < 3; ++k)
            poses.Append<float>(bone.bind.scale[k]);
        char text[64] = {};
        std::memcpy(text, bone.name.data(), std::min(bone.name.size(), sizeof(text) - 1));
        names.AppendBytes(text, sizeof(text));
    }

    CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
    resource.insert(CMChunkResourceHeader::Build(crc, kCMResourceType_Hierarchy, 0x1F, 0, 0, UINT32_MAX, name));
    CMChunk& hierarchy = resource.insert(CMChunk::Container(Hierarchy, 2));
    hierarchy.insert(CMChunk::Leaf(Hierarchy_Info, 1, {})).Append<uint32_t>(0);
    hierarchy.insert(std::move(table));
    hierarchy.insert(std::move(poses));
    hierarchy.insert(std::move(names));
    return resource;
}

std::vector<BUMatrix> RZHierarchy::WorldPose(const std::vector<CMTransforms>& local) const
{
    if (local.size() != bones.size())
        throw std::runtime_error("Pose size does not match the skeleton.");
    std::vector<BUMatrix> world(bones.size());
    std::vector<uint8_t> visited(bones.size());
    std::function<void(size_t)> visit = [&](size_t i) {
        if (visited[i] == 2)
            return;
        if (visited[i] == 1)
            throw std::runtime_error("Hierarchy contains a parent cycle.");
        visited[i] = 1;
        const uint32_t parent = bones[i].parent;
        if (parent != UINT32_MAX)
        {
            if (parent >= bones.size())
                throw std::runtime_error("Invalid bone parent.");
            visit(parent);
        }
        world[i] = parent == UINT32_MAX ? local[i].Matrix() : world[parent] * local[i].Matrix();
        visited[i] = 2;
    };
    for (size_t i = 0; i < bones.size(); ++i)
        visit(i);
    return world;
}
