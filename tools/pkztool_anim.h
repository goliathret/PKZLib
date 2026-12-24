#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "../BaseUtils/BUCRC.h"
#include "../Resource/RZAnimEdit.h"

// The commands `animations`, `bones` and `animation`: list clips and skeletons, and make a new clip from parts
// of others.
namespace pkztool
{
    using ResourceVisitor = std::function<void(const CMChunk&, const CMChunkResourceHeader&)>;

    inline void ForEachResource(const CMChunk& chunk, uint32_t type, const ResourceVisitor& visit)
    {
        if (chunk.GetMaskedID() == GenSub_Resource)
        {
            const CMChunk* data = chunk.FindChild(GenSub_ResourceHeader);
            if (!data)
                return;
            const CMChunkResourceHeader header(*data);
            if (header.GetResourceType() == type)
                visit(chunk, header);
            return;
        }
        for (const CMChunk& child : chunk.children)
            ForEachResource(child, type, visit);
    }

    inline PKPackage OpenPackage(const std::string& path, bool little)
    {
        PKPackage package;
        package.isLittleEndian = little;
        package.ReadFromFile(path);
        return package;
    }

    // A name, or its CRC as 0x1B87015C. Names are cut at 63 letters in a package, so longer ones need the CRC.
    inline uint32_t NameOrCRC(const std::string& text)
    {
        if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
            return static_cast<uint32_t>(std::strtoul(text.c_str(), nullptr, 16));
        return BUCRC().Generate(text);
    }

    inline int Animations(const std::string& path, const std::string& filter, bool little)
    {
        const PKPackage package = OpenPackage(path, little);
        for (const CMChunk& root : package.rootChunks)
        {
            ForEachResource(root, kCMResourceType_HAnim, [&](const CMChunk& chunk, const CMChunkResourceHeader& header) {
                const std::string name = header.GetName();
                if (name.find(filter) == std::string::npos)
                    return;
                const RZHAnim clip = RZHAnim::Load(package, chunk, RZHAnim::LoadMode::Metadata);
                std::printf("0x%08X %6.3f s %3u bones, skeleton 0x%08X  %s\n", header.GetCRC(), clip.info.duration,
                            clip.info.boneCount, clip.info.hierarchyCRC, name.c_str());
            });
        }
        return 0;
    }

    inline int Bones(const std::string& path, const std::string& filter, bool little)
    {
        const PKPackage package = OpenPackage(path, little);
        for (const CMChunk& root : package.rootChunks)
        {
            ForEachResource(root, kCMResourceType_Hierarchy, [&](const CMChunk& chunk, const CMChunkResourceHeader& header) {
                if (header.GetName().find(filter) == std::string::npos)
                    return;
                const RZHierarchy skeleton = RZHierarchy::Load(chunk, little);
                std::printf("0x%08X %s\n", header.GetCRC(), header.GetName().c_str());
                for (const RZHierarchy::Bone& bone : skeleton.bones)
                {
                    int depth = 1;
                    for (uint32_t at = bone.parent; at < skeleton.bones.size() && depth < 64; ++depth)
                        at = skeleton.bones[at].parent;
                    std::printf("%*s%s 0x%08X\n", depth * 2, "", bone.name.c_str(), bone.crc);
                }
            });
        }
        return 0;
    }

    class AnimationMaker
    {
    public:
        AnimationMaker(bool little) : little(little) {}

        int Run(const std::string& out, uint32_t packageId, const std::string& package, const std::string& name,
                const std::vector<std::string>& steps)
        {
            edit = RZAnimEdit::Load(Open(package), NameOrCRC(name));
            for (at = 0; at < steps.size();)
            {
                const std::string step = steps[at++];
                const auto next = [&]() -> const std::string& {
                    if (at >= steps.size())
                        throw std::runtime_error(step + " needs more values");
                    return steps[at++];
                };
                const auto number = [&] { return std::strtof(next().c_str(), nullptr); };
                if (step == "--rig")
                    LoadRig(next());
                else if (step == "--keep")
                    edit.KeepBones([bones = ReadBones(next())](uint32_t bone) { return bones.count(bone) != 0; });
                else if (step == "--drop")
                    edit.KeepBones([bones = ReadBones(next())](uint32_t bone) { return bones.count(bone) == 0; });
                else if (step == "--merge" || step == "--merge-repeat" || step == "--merge-events")
                {
                    const std::string& from = next();
                    const RZAnimEdit part = RZAnimEdit::Load(Open(from), NameOrCRC(next()));
                    const std::set<uint32_t> bones = ReadBones(next());
                    edit.MergeBones(part, [&](uint32_t bone) { return bones.count(bone) != 0; },
                                    step == "--merge-repeat", step == "--merge-events");
                }
                else if (step == "--turn")
                {
                    const uint32_t bone = NameOrCRC(next());
                    const std::string axis = next();
                    if (axis != "x" && axis != "y" && axis != "z")
                        throw std::runtime_error("the axis is x, y or z");
                    const float from = number();
                    const float to = number();
                    ANValue direction{};
                    direction[axis[0] - 'x'] = 1;
                    if (rig)
                        edit.TurnBone(*rig, bone, direction, from, to);
                    else
                        edit.TurnBone(bone, direction, from, to);
                }
                else if (step == "--cut")
                {
                    const float from = number();
                    edit.Cut(from, number());
                }
                else if (step == "--name")
                    edit.Rename(next());
                else
                    throw std::runtime_error("unknown step " + step);
            }
            const bool isCompressed = out.size() >= 4 && out.compare(out.size() - 4, 4, ".pkz") == 0;
            RZAnimEdit::BuildPackage({edit}, packageId).WriteToFile(out, isCompressed);
            std::printf("%s: clip 0x%08X, cue 0x%08X, %zu bones, %.3f s\n", out.c_str(), edit.crc, edit.CueCRC(),
                        edit.clip.tracks.size(), edit.clip.info.duration);
            return 0;
        }

    private:
        const PKPackage& Open(const std::string& path)
        {
            const auto [place, isNew] = packages.try_emplace(path);
            if (isNew)
                place->second = OpenPackage(path, little);
            return place->second;
        }

        void LoadRig(const std::string& path)
        {
            for (const CMChunk& root : Open(path).rootChunks)
            {
                ForEachResource(root, kCMResourceType_Hierarchy, [&](const CMChunk& chunk, const CMChunkResourceHeader& header) {
                    if (header.GetCRC() == edit.clip.info.hierarchyCRC)
                        rig = std::make_unique<RZHierarchy>(RZHierarchy::Load(chunk, little));
                });
            }
            if (!rig)
                throw std::runtime_error("the skeleton of the clip is not in " + path);
        }

        // "Bone_Shoulder_L+,Bone_Head": with a + also everything below the bone, which needs --rig before.
        std::set<uint32_t> ReadBones(const std::string& list) const
        {
            std::set<uint32_t> bones;
            for (size_t begin = 0; begin < list.size();)
            {
                const size_t end = std::min(list.find(',', begin), list.size());
                std::string name = list.substr(begin, end - begin);
                begin = end + 1;
                if (name.empty())
                    continue;
                const bool withChildren = name.back() == '+';
                if (withChildren)
                    name.pop_back();
                const uint32_t top = NameOrCRC(name);
                bones.insert(top);
                if (!withChildren)
                    continue;
                if (!rig)
                    throw std::runtime_error("a bone with + needs --rig before it");
                for (const RZHierarchy::Bone& bone : rig->bones)
                    if (IsBelow(bone, top))
                        bones.insert(bone.crc);
            }
            return bones;
        }

        bool IsBelow(const RZHierarchy::Bone& bone, uint32_t top) const
        {
            size_t steps = 0;
            for (uint32_t parent = bone.parent; parent < rig->bones.size() && steps++ < rig->bones.size();
                 parent = rig->bones[parent].parent)
                if (rig->bones[parent].crc == top)
                    return true;
            return false;
        }

        const bool little;
        size_t at = 0;
        RZAnimEdit edit;
        std::unique_ptr<RZHierarchy> rig;
        std::map<std::string, PKPackage> packages;
    };
}
