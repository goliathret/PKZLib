// Takes animations out of packages as files that Blender opens, dices them, and makes packages of them again.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "../BaseUtils/BUCRC.h"
#include "../Resource/RZAnimScene.h"
#include "../Resource/RZGeometrySkin.h"

namespace
{
constexpr const char* kUsage =
    "pkzanim - animations of Edge of Time as files, and back\n"
    "\n"
    "  list <in.pkz> [filter]                    the clips of a package\n"
    "  bones <in.pkz> [filter]                   the skeletons and their bones\n"
    "  bodies <in.pkz> [filter]                  the models that --body can take\n"
    "  export <in.pkz> <clip> <out.glb>          one clip, with <out>.anim.json beside it\n"
    "  export-all <in.pkz> <folder> [filter]     every clip, a file for each\n"
    "      --rig <pkz>             where the skeleton is. Default: the package, then BaseGameplay.pkz beside it\n"
    "      --body <pkz> <model>    shows this model, else simple bones\n"
    "  edit <in.glb> <out.glb> <step>...         dices an exported clip\n"
    "      --keep <bones>          only these bones, the others stay as the game plays them\n"
    "      --drop <bones>          all but these\n"
    "      --merge <glb> <bones>   takes these from another clip. --merge-repeat starts a short one again,\n"
    "                              --merge-events also takes its sounds and other events\n"
    "      --turn <bone> <x|y|z> <from> <to>     in degrees, over the length of the clip\n"
    "      --cut <from> <to>       only this part, in seconds\n"
    "      --name <name>           a new clip, which stands beside the one of the game\n"
    "  import <out.pkz> <packageId> <glb or folder>...    makes a package for a mod\n"
    "\n"
    "Clips, models and bones go by name or by CRC as 0x1B87015C. Names are cut at 63 letters in a package,\n"
    "so longer ones need the CRC. Lists have commas, and \"Bone_Shoulder_L+\" is a bone with all below it.\n"
    "--le before the command is for packages of the PC.\n";

using Visitor = std::function<void(const CMChunk&, const CMChunkResourceHeader&)>;

void ForEachResource(const CMChunk& chunk, uint32_t type, const Visitor& visit)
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
void ForEachResource(const PKPackage& package, uint32_t type, const std::string& filter, const Visitor& visit)
{
    for (const CMChunk& root : package.rootChunks)
    {
        ForEachResource(root, type,
                        [&](const CMChunk& chunk, const CMChunkResourceHeader& header)
                        {
                            if (header.GetName().find(filter) != std::string::npos)
                                visit(chunk, header);
                        });
    }
}

uint32_t NameOrCRC(const std::string& text)
{
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X'))
    {
        char* end = nullptr;
        const unsigned long value = std::strtoul(text.c_str(), &end, 16);
        if (*end || text.size() > 10)
            throw std::runtime_error("\"" + text + "\" is no CRC");
        return static_cast<uint32_t>(value);
    }
    return BUCRC().Generate(text);
}

// By CRC or by name. The CRC of a clip of the game is mostly not the one of its name, so names are compared too.
uint32_t FindResource(const PKPackage& package, uint32_t type, const std::string& text)
{
    const uint32_t wanted = NameOrCRC(text);
    std::set<uint32_t> named;
    bool isThere = false;
    ForEachResource(package, type, "",
                    [&](const CMChunk&, const CMChunkResourceHeader& header)
                    {
                        isThere |= header.GetCRC() == wanted;
                        if (header.GetName() == text)
                            named.insert(header.GetCRC());
                    });
    if (isThere || named.empty())
        return wanted;
    if (named.size() == 1)
        return *named.begin();
    std::string all;
    for (const uint32_t crc : named)
    {
        char number[16];
        std::snprintf(number, sizeof(number), " 0x%08X", crc);
        all += number;
    }
    throw std::runtime_error("several have the name " + text + ", take one of the CRCs" + all);
}

float Number(const std::string& text)
{
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end == text.c_str() || *end || !std::isfinite(value))
        throw std::runtime_error("\"" + text + "\" is no number");
    return value;
}

// The words of a command, one after the other.
class Words
{
public:
    explicit Words(std::vector<std::string> words) : words(std::move(words)) {}
    bool IsEmpty() const { return at >= words.size(); }
    const std::string& Next(const char* what)
    {
        if (IsEmpty())
            throw std::runtime_error(std::string(what) + " is missing");
        return words[at++];
    }

private:
    std::vector<std::string> words;
    size_t at = 0;
};

class Tool
{
public:
    explicit Tool(bool isLittle) : isLittle(isLittle) {}

    int Run(const std::string& command, Words words)
    {
        if (command == "list")
            return List(words);
        if (command == "bones")
            return Bones(words);
        if (command == "bodies")
            return Bodies(words);
        if (command == "export")
            return Export(words, false);
        if (command == "export-all")
            return Export(words, true);
        if (command == "edit")
            return Edit(words);
        if (command == "import")
            return Import(words);
        std::fputs(kUsage, stderr);
        return 2;
    }

private:
    // Paths are UTF-8, those of PKPackage are not on Windows.
    static std::vector<uint8_t> ReadFile(const std::string& path)
    {
        std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
        if (!file)
            throw std::runtime_error("cannot open " + path);
        return {std::istreambuf_iterator<char>(file), {}};
    }
    const PKPackage& Open(const std::string& path)
    {
        const auto [place, isNew] = packages.try_emplace(path);
        if (isNew)
        {
            place->second.isLittleEndian = isLittle;
            place->second.ReadFromMemory(ReadFile(path));
        }
        return place->second;
    }
    static std::string Filter(Words& words) { return words.IsEmpty() ? "" : words.Next("filter"); }

    int List(Words& words)
    {
        const PKPackage& package = Open(words.Next("the package"));
        ForEachResource(package, kCMResourceType_HAnim, Filter(words),
                        [&](const CMChunk& chunk, const CMChunkResourceHeader& header)
                        {
                            const RZHAnim clip = RZHAnim::Load(package, chunk, RZHAnim::LoadMode::Metadata);
                            std::printf("0x%08X %6.3f s %3u bones, skeleton 0x%08X  %s\n", header.GetCRC(),
                                        clip.info.duration, clip.info.boneCount, clip.info.hierarchyCRC,
                                        header.GetName().c_str());
                        });
        return 0;
    }

    int Bones(Words& words)
    {
        const PKPackage& package = Open(words.Next("the package"));
        ForEachResource(package, kCMResourceType_Hierarchy, Filter(words),
                        [&](const CMChunk& chunk, const CMChunkResourceHeader& header)
                        {
                            const RZHierarchy skeleton = RZHierarchy::Load(chunk, isLittle);
                            std::printf("0x%08X %s\n", header.GetCRC(), header.GetName().c_str());
                            for (const RZHierarchy::Bone& bone : skeleton.bones)
                            {
                                int depth = 1;
                                for (uint32_t at = bone.parent; at < skeleton.bones.size() && depth < 64; ++depth)
                                    at = skeleton.bones[at].parent;
                                std::printf("%*s%s 0x%08X\n", depth * 2, "", bone.name.c_str(), bone.crc);
                            }
                        });
        return 0;
    }

    int Bodies(Words& words)
    {
        const PKPackage& package = Open(words.Next("the package"));
        ForEachResource(package, kCMResourceType_Geometry, Filter(words),
                        [](const CMChunk&, const CMChunkResourceHeader& header)
                        { std::printf("0x%08X %s\n", header.GetCRC(), header.GetName().c_str()); });
        return 0;
    }

    int Export(Words& words, bool isAll)
    {
        const std::string path = words.Next("the package");
        const std::string clip = isAll ? "" : words.Next("the clip"), out = words.Next("where to write");
        std::string filter;
        std::vector<std::string> rigs;
        while (!words.IsEmpty())
        {
            const std::string option = words.Next("");
            if (option == "--rig")
                rigs.push_back(words.Next("the package of --rig"));
            else if (option == "--body")
            {
                const PKPackage& from = Open(words.Next("the package of --body"));
                LoadBody(from, FindResource(from, kCMResourceType_Geometry, words.Next("the model of --body")));
            }
            else if (isAll && filter.empty() && option.compare(0, 2, "--") != 0)
                filter = option;
            else
                throw std::runtime_error("unknown option " + option);
        }
        if (rigs.empty())
        {
            rigs.push_back(path);
            const std::filesystem::path common = std::filesystem::u8path(path).parent_path() / "BaseGameplay.pkz";
            if (std::filesystem::exists(common))
                rigs.push_back(common.u8string());
        }
        for (const std::string& rig : rigs)
            ForEachResource(Open(rig), kCMResourceType_Hierarchy, "",
                            [&](const CMChunk& chunk, const CMChunkResourceHeader& header)
                            { chunks.emplace_back(header.GetCRC(), &chunk); });

        const PKPackage& package = Open(path);
        if (!isAll)
        {
            RZAnimScene scene;
            scene.clip = RZAnimEdit::Load(package, FindResource(package, kCMResourceType_HAnim, clip));
            Save(scene, out);
            Report(out, scene.clip);
            return 0;
        }
        std::filesystem::create_directories(std::filesystem::u8path(out));
        size_t written = 0, failed = 0;
        ForEachResource(
            package, kCMResourceType_HAnim, filter,
            [&](const CMChunk& chunk, const CMChunkResourceHeader& header)
            {
                // Many names are the same after 63 letters, the CRC keeps the files apart.
                char crc[16];
                std::snprintf(crc, sizeof(crc), "_%08X", header.GetCRC());
                std::string name = header.GetName() + crc;
                for (char& c : name)
                    if (std::string("<>:\"/\\|?*#%").find(c) != std::string::npos ||
                        static_cast<unsigned char>(c) < 0x20)
                        c = '_';
                try
                {
                    RZAnimScene scene;
                    scene.clip = RZAnimEdit::Load(package, chunk);
                    Save(scene, (std::filesystem::u8path(out) / std::filesystem::u8path(name + ".glb")).u8string());
                    ++written;
                }
                catch (const std::exception& error)
                {
                    std::fprintf(stderr, "%s: %s\n", name.c_str(), error.what());
                    ++failed;
                }
            });
        std::printf("%zu clips in %s, %zu could not be exported\n", written, out.c_str(), failed);
        return written ? 0 : 1;
    }

    // Some clips name a skeleton that no package has. Any other with all of their bones is as good.
    void Save(RZAnimScene& scene, const std::string& out)
    {
        const uint32_t wanted = scene.clip.clip.info.hierarchyCRC;
        for (const bool isExact : {true, false})
        {
            for (const auto& [crc, chunk] : chunks)
            {
                if (isExact && crc != wanted)
                    continue;
                RZHierarchy skeleton = RZHierarchy::Load(*chunk, isLittle);
                std::set<uint32_t> has;
                for (const RZHierarchy::Bone& bone : skeleton.bones)
                    has.insert(bone.crc);
                const auto& tracks = scene.clip.clip.tracks;
                if (!std::all_of(tracks.begin(), tracks.end(),
                                 [&](const RZHAnim::Track& track) { return has.count(track.boneCRC) != 0; }))
                    continue;
                skeleton.crc = wanted;
                scene.skeleton = std::move(skeleton);
                for (const auto& [mesh, bones] : body)
                    if (bones <= scene.skeleton.bones.size())
                        scene.body.push_back(mesh);
                scene.Save(out);
                return;
            }
        }
        char text[96];
        std::snprintf(text, sizeof(text), "its skeleton 0x%08X was not found, name its package with --rig", wanted);
        throw std::runtime_error(text);
    }

    void LoadBody(const PKPackage& package, uint32_t crc)
    {
        bool isFound = false;
        ForEachResource(package, kCMResourceType_Geometry, "",
                        [&](const CMChunk&, const CMChunkResourceHeader& header)
                        {
                            if (header.GetCRC() != crc || isFound)
                                return;
                            isFound = true;
                            const RZGeometry geometry = RZGeometry::Load(package, header);
                            const RZGeometrySkin skin = RZGeometrySkin::Load(package, header, geometry);
                            for (size_t i = 0; i < geometry.meshes.size(); ++i)
                            {
                                const RZGeometry::Mesh& from = geometry.meshes[i];
                                const std::string material = from.material < geometry.materials.size()
                                                                 ? geometry.materials[from.material].name
                                                                 : "";
                                // Shells for effects and parts that the game only shows at times.
                                if (material.compare(0, 4, "VFX_") == 0 || material.find("Hidden") != std::string::npos)
                                    continue;
                                RZAnimScene::Mesh mesh;
                                mesh.name = material.empty() ? "Body" : material;
                                mesh.name += "_" + std::to_string(i);
                                mesh.positions = from.positions;
                                mesh.normals = from.normals;
                                mesh.indices = from.indices;
                                if (from.hasUV && from.texcoords.size() == from.VertexCount() * 2)
                                {
                                    mesh.texcoords = from.texcoords;
                                    if (from.integerUV)
                                        for (float& value : mesh.texcoords)
                                            value /= 1024;
                                }
                                for (const RZGeometrySkin::Influence& influence : skin.meshes[i])
                                {
                                    std::array<uint16_t, 4> joints{};
                                    for (size_t k = 0; k < 4; ++k)
                                        joints[k] = static_cast<uint16_t>(influence.bones[k]);
                                    mesh.joints.push_back(joints);
                                    mesh.weights.push_back(influence.weights);
                                }
                                body.emplace_back(std::move(mesh), skin.requiredBoneCount);
                            }
                        });
        if (!isFound)
            throw std::runtime_error("the package of --body does not have this model");
    }

    // ---- edit ----

    static bool IsBelow(const RZHierarchy& skeleton, uint32_t parent, uint32_t top)
    {
        for (size_t steps = 0; parent < skeleton.bones.size() && steps < skeleton.bones.size(); ++steps)
        {
            if (skeleton.bones[parent].crc == top)
                return true;
            parent = skeleton.bones[parent].parent;
        }
        return false;
    }
    static std::set<uint32_t> ReadBones(const RZHierarchy& skeleton, const std::string& list)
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
            if (std::none_of(skeleton.bones.begin(), skeleton.bones.end(),
                             [&](const RZHierarchy::Bone& bone) { return bone.crc == top; }))
                throw std::runtime_error("the skeleton has no bone " + name);
            bones.insert(top);
            if (withChildren)
                for (const RZHierarchy::Bone& bone : skeleton.bones)
                    if (IsBelow(skeleton, bone.parent, top))
                        bones.insert(bone.crc);
        }
        return bones;
    }

    int Edit(Words& words)
    {
        const std::string in = words.Next("the clip"), out = words.Next("where to write");
        RZAnimScene scene = Read(in);
        const RZHierarchy& skeleton = scene.skeleton;
        RZAnimEdit& clip = scene.clip;
        while (!words.IsEmpty())
        {
            const std::string step = words.Next("");
            const auto next = [&]() -> const std::string& { return words.Next(("a value of " + step).c_str()); };
            if (step == "--keep" || step == "--drop")
            {
                const std::set<uint32_t> bones = ReadBones(skeleton, next());
                clip.KeepBones([&](uint32_t bone) { return (bones.count(bone) != 0) == (step == "--keep"); });
            }
            else if (step == "--merge" || step == "--merge-repeat" || step == "--merge-events")
            {
                const std::string from = next();
                const RZAnimScene part = Read(from);
                const std::set<uint32_t> bones = ReadBones(part.skeleton, next());
                const auto& tracks = part.clip.clip.tracks;
                if (step != "--merge-events" && std::none_of(tracks.begin(), tracks.end(), [&](const auto& track)
                                                             { return bones.count(track.boneCRC) != 0; }))
                    throw std::runtime_error(from + " moves none of these bones");
                clip.MergeBones(
                    part.clip, [&](uint32_t bone) { return bones.count(bone) != 0; }, step == "--merge-repeat",
                    step == "--merge-events");
            }
            else if (step == "--turn")
            {
                const uint32_t bone = NameOrCRC(next());
                const std::string axis = next();
                if (axis != "x" && axis != "y" && axis != "z")
                    throw std::runtime_error("the axis is x, y or z");
                const float from = Number(next()), to = Number(next());
                ANValue direction{};
                direction[axis[0] - 'x'] = 1;
                clip.TurnBone(skeleton, bone, direction, from, to);
            }
            else if (step == "--cut")
            {
                const float from = Number(next());
                clip.Cut(from, Number(next()));
            }
            else if (step == "--name")
                clip.Rename(next());
            else
                throw std::runtime_error("unknown step " + step);
        }
        scene.Save(out);
        Report(out, clip);
        return 0;
    }

    static RZAnimScene Read(const std::string& path)
    {
        RZAnimScene scene = RZAnimScene::Load(path);
        for (const std::string& warning : scene.warnings)
            std::fprintf(stderr, "%s: %s\n", path.c_str(), warning.c_str());
        return scene;
    }

    int Import(Words& words)
    {
        const std::string out = words.Next("the package"), id = words.Next("the id of the package");
        char* end = nullptr;
        const unsigned long packageId = std::strtoul(id.c_str(), &end, 0);
        if (*end || packageId == 0 || packageId > UINT32_MAX)
            throw std::runtime_error("\"" + id + "\" is no id for a package");
        std::vector<std::string> files;
        while (!words.IsEmpty())
        {
            const std::string path = words.Next("");
            if (!std::filesystem::is_directory(std::filesystem::u8path(path)))
            {
                files.push_back(path);
                continue;
            }
            for (const auto& entry : std::filesystem::directory_iterator(std::filesystem::u8path(path)))
            {
                std::string ending = entry.path().extension().u8string();
                for (char& c : ending)
                    c = c >= 'A' && c <= 'Z' ? char(c + 'a' - 'A') : c;
                if (ending == ".glb" || ending == ".gltf")
                    files.push_back(entry.path().u8string());
            }
        }
        // The same files make the same package, whatever order the folder has.
        std::sort(files.begin(), files.end());
        if (files.empty())
            throw std::runtime_error("no animations to import");
        std::vector<RZAnimEdit> clips;
        std::map<uint32_t, std::string> names;
        for (const std::string& file : files)
        {
            RZAnimEdit clip;
            try
            {
                clip = Read(file).clip;
            }
            catch (const std::exception& error)
            {
                const std::string text = error.what();
                throw std::runtime_error(text.compare(0, 4, file, 0, 4) == 0 ? text : file + ": " + text);
            }
            const auto [place, isNew] = names.emplace(clip.crc, file);
            if (!isNew)
                throw std::runtime_error(file + " and " + place->second + " are the same clip");
            Report(file, clip);
            clips.push_back(std::move(clip));
        }
        const bool isCompressed = std::filesystem::u8path(out).extension() == ".pkz";
        std::vector<uint8_t> bytes = RZAnimEdit::BuildPackage(clips, static_cast<uint32_t>(packageId)).Serialize();
        if (isCompressed)
            bytes = BUCompress::Compress(bytes, BUCompress::Options());
        std::ofstream file(std::filesystem::u8path(out), std::ios::binary);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        file.close();
        if (!file)
            throw std::runtime_error("cannot write " + out);
        std::printf("%s: %zu clips\n", out.c_str(), clips.size());
        return 0;
    }

    static void Report(const std::string& path, const RZAnimEdit& clip)
    {
        std::printf("%s: %s 0x%08X, %zu bones, %.3f s, %zu events\n", path.c_str(), clip.clip.name.c_str(), clip.crc,
                    clip.clip.tracks.size(), clip.clip.info.duration, clip.events.size());
    }

    const bool isLittle;
    std::map<std::string, PKPackage> packages;
    std::vector<std::pair<uint32_t, const CMChunk*>> chunks;  // skeletons
    std::vector<std::pair<RZAnimScene::Mesh, uint32_t>> body; // and how many bones it needs
};

int Run(std::vector<std::string> words)
{
    const bool isLittle = !words.empty() && words.front() == "--le";
    if (isLittle)
        words.erase(words.begin());
    if (words.empty())
    {
        std::fputs(kUsage, stderr);
        return 2;
    }
    const std::string command = words.front();
    words.erase(words.begin());
    try
    {
        return Tool(isLittle).Run(command, Words(std::move(words)));
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "pkzanim: %s\n", error.what());
        return 1;
    }
}
} // namespace

#ifdef _MSC_VER
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i)
        words.push_back(std::filesystem::path(argv[i]).u8string());
    return Run(std::move(words));
}
#else
int main(int argc, char** argv) { return Run({argv + 1, argv + argc}); }
#endif
