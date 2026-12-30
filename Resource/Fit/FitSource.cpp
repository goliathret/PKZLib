#include "FitSource.h"
#include "../../BaseUtils/BUMatrix.h"
#include "../detail/GltfFile.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

using namespace pkzlib::gltf;

namespace pkzlib::fit
{
namespace
{
constexpr uint32_t kNone = UINT32_MAX;
constexpr size_t kMaxVertices = 4000000, kMaxIndices = size_t(1) << 24, kMaxNodes = 20000, kMaxCompared = 512;
constexpr float kBlendCutoff = .25f, kPoseTolerance = .01f;
constexpr uint32_t kTriangles = 4, kStrip = 5, kFan = 6;

uint32_t Index(const BUJson& from, const char* name, uint32_t other)
{
    const BUJson* value = from.Find(name);
    return value ? value->AsIndex() : other;
}

float Number(const BUJson& from, const char* name, float other)
{
    const BUJson* value = from.Find(name);
    return value ? value->AsFloat() : other;
}

std::string Text(const BUJson& from, const char* name)
{
    const BUJson* value = from.Find(name);
    return value && value->IsString() ? value->AsString() : "";
}

template <size_t Count>
std::array<float, Count> Numbers(const BUJson& from, const char* name, std::array<float, Count> values)
{
    const BUJson* list = from.Find(name);
    if (!list)
        return values;
    for (size_t i = 0; i < Count && i < list->Items().size(); ++i)
        values[i] = list->Items()[i].AsFloat();
    return values;
}

const BUJson* Extension(const BUJson& from, const char* name)
{
    const BUJson* all = from.Find("extensions");
    return all ? all->Find(name) : nullptr;
}

BUVector3 Place(const BUMatrix& m) { return {m.m[3][0], m.m[3][1], m.m[3][2]}; }

std::optional<BUMatrix> Inverse(const BUMatrix& m)
{
    double size = 0;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            size = std::max(size, std::abs(double(m.m[c][r])));
    if (!(size > 0) || !std::isfinite(size))
        return std::nullopt;
    const auto at = [&](int c, int r) { return m.m[c % 3][r % 3] / size; };
    double cofactor[3][3], determinant = 0;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            cofactor[c][r] = at(c + 1, r + 1) * at(c + 2, r + 2) - at(c + 1, r + 2) * at(c + 2, r + 1);
    for (int r = 0; r < 3; ++r)
        determinant += at(0, r) * cofactor[0][r];
    if (std::abs(determinant) < 1e-9)
        return std::nullopt;
    BUMatrix out;
    for (int c = 0; c < 3; ++c)
        for (int r = 0; r < 3; ++r)
            out.m[c][r] = float(cofactor[r][c] / determinant / size);
    const BUVector3 place = -out.MultiplyMat3Vec3(Place(m));
    out.m[3][0] = place.x;
    out.m[3][1] = place.y;
    out.m[3][2] = place.z;
    return out;
}

struct TextureUse
{
    Texture texture;
    uint32_t uvSet = 0;
    std::array<float, 2> offset{}, scale{1, 1};
    float rotation = 0;

    bool IsUsed() const { return texture.image != Texture::kNone; }
    bool HasSameUVs(const TextureUse& other) const
    {
        return std::tie(uvSet, offset, scale, rotation) ==
               std::tie(other.uvSet, other.offset, other.scale, other.rotation);
    }
    std::array<float, 2> Move(float u, float v) const
    {
        const float c = std::cos(rotation), s = std::sin(rotation);
        u *= scale[0];
        v *= scale[1];
        return {offset[0] + c * u + s * v, offset[1] - s * u + c * v};
    }
};

struct Skin
{
    std::vector<uint32_t> joints;
    std::vector<BUMatrix> inverseBinds;
};

class Loader
{
public:
    Loader(const std::vector<uint8_t>& bytes, const std::string& path) : file(bytes, path), path(path) {}

    Model Load()
    {
        ReadNodes();
        ReadSkins();
        CheckSize();
        FindRest();
        for (size_t i = 0; i < rest.size(); ++i)
            model.joints[i].position = Place(rest[i]);
        for (const BUJson& material : file.List("materials"))
            ReadMaterial(material);
        for (const uint32_t node : shown)
            if (const BUJson* mesh = file.Item("nodes", node).Find("mesh"))
                ReadMesh(node, file.Item("meshes", mesh->AsIndex()));
        if (model.meshes.empty())
            throw std::runtime_error(path + " has no mesh.");
        if (hasLines)
            model.notes.push_back("Lines and points were left out.");
        return std::move(model);
    }

private:
    void ReadNodes()
    {
        const std::vector<BUJson>& nodes = file.List("nodes");
        if (nodes.size() > kMaxNodes)
            throw std::runtime_error(path + " has too many nodes.");
        model.joints.resize(nodes.size());
        local.resize(nodes.size());
        std::vector<std::vector<uint32_t>> children(nodes.size());
        for (uint32_t i = 0; i < nodes.size(); ++i)
        {
            model.joints[i].name = Text(nodes[i], "name");
            local[i] = Local(nodes[i]);
            if (const BUJson* list = nodes[i].Find("children"))
                for (const BUJson& child : list->Items())
                {
                    const uint32_t index = child.AsIndex();
                    if (index >= nodes.size() || model.joints[index].parent != kNone)
                        throw std::runtime_error(path + " has a broken tree of nodes.");
                    model.joints[index].parent = i;
                    children[i].push_back(index);
                }
        }
        std::vector<uint32_t> roots;
        for (uint32_t i = 0; i < nodes.size(); ++i)
            if (model.joints[i].parent == kNone)
                roots.push_back(i);
        order = Below(roots, children);
        if (order.size() != nodes.size())
            throw std::runtime_error(path + " has a broken tree of nodes.");
        world.resize(nodes.size());
        for (const uint32_t i : order)
            world[i] = model.joints[i].parent == kNone ? local[i] : world[model.joints[i].parent] * local[i];

        if (!file.List("scenes").empty())
        {
            const BUJson* scene = file.Find("scene");
            const BUJson* list = file.Item("scenes", scene ? scene->AsIndex() : 0).Find("nodes");
            roots.clear();
            std::set<uint32_t> known;
            for (const BUJson& root : list ? list->Items() : std::vector<BUJson>())
            {
                file.Item("nodes", root.AsIndex());
                if (known.insert(root.AsIndex()).second)
                    roots.push_back(root.AsIndex());
            }
        }
        shown = Below(roots, children);
        std::sort(shown.begin(), shown.end());
        shown.erase(std::unique(shown.begin(), shown.end()), shown.end());
    }

    std::vector<uint32_t> Below(std::vector<uint32_t> list, const std::vector<std::vector<uint32_t>>& children) const
    {
        std::vector<bool> isKnown(children.size());
        for (const uint32_t i : list)
            isKnown[i] = true;
        for (size_t at = 0; at < list.size(); ++at)
            for (const uint32_t child : children[list[at]])
                if (!isKnown[child])
                {
                    isKnown[child] = true;
                    list.push_back(child);
                }
        return list;
    }

    BUMatrix Local(const BUJson& node) const
    {
        BUMatrix out;
        if (node.Find("matrix"))
        {
            const auto values = Numbers<16>(node, "matrix", {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1});
            for (size_t i = 0; i < 16; ++i)
                out.m[i / 4][i % 4] = values[i];
        }
        else
        {
            const auto move = Numbers<3>(node, "translation", {}), scale = Numbers<3>(node, "scale", {1, 1, 1});
            auto turn = Numbers<4>(node, "rotation", {0, 0, 0, 1});
            const float length = std::sqrt(turn[0] * turn[0] + turn[1] * turn[1] + turn[2] * turn[2] + turn[3] * turn[3]);
            if (!(length > 1e-6f))
                turn = {0, 0, 0, 1};
            else
                for (float& part : turn)
                    part /= length;
            BUQuaternion rotation;
            rotation.Set(turn[0], turn[1], turn[2], turn[3]);
            out = BUMatrix::FromQuat(rotation);
            for (size_t c = 0; c < 3; ++c)
            {
                for (size_t r = 0; r < 3; ++r)
                    out.m[c][r] *= scale[c];
                out.m[3][c] = move[c];
            }
        }
        for (const auto& column : out.m)
            for (const float value : column)
                if (!std::isfinite(value))
                    throw std::runtime_error(path + " has a value that is no number.");
        return out;
    }

    void ReadSkins()
    {
        for (const BUJson& from : file.List("skins"))
        {
            Skin skin;
            for (const BUJson& joint : from["joints"].Items())
            {
                file.Item("nodes", joint.AsIndex());
                skin.joints.push_back(joint.AsIndex());
            }
            if (const BUJson* matrices = from.Find("inverseBindMatrices"))
            {
                const std::vector<float> values = file.Floats(matrices->AsIndex(), 16);
                if (values.size() < skin.joints.size() * 16)
                    throw std::runtime_error(path + " has a skin with too few bones.");
                skin.inverseBinds.resize(skin.joints.size());
                for (size_t i = 0; i < skin.joints.size() * 16; ++i)
                    skin.inverseBinds[i / 16].m[i % 16 / 4][i % 4] = values[i];
            }
            skins.push_back(std::move(skin));
        }
    }

    std::set<uint32_t> UsedSkins() const
    {
        std::set<uint32_t> used;
        for (const uint32_t node : shown)
        {
            const BUJson& from = file.Item("nodes", node);
            if (from.Find("mesh") && from.Find("skin"))
            {
                file.Item("skins", from["skin"].AsIndex());
                used.insert(from["skin"].AsIndex());
            }
        }
        return used;
    }

    std::vector<bool> WeightedJoints() const
    {
        std::vector<bool> isWeighted(world.size());
        for (const uint32_t node : shown)
        {
            const BUJson& from = file.Item("nodes", node);
            if (!from.Find("mesh") || !from.Find("skin"))
                continue;
            const std::vector<uint32_t>& joints = skins[from["skin"].AsIndex()].joints;
            for (const BUJson& part : file.Item("meshes", from["mesh"].AsIndex())["primitives"].Items())
                for (const char* set : {"0", "1"})
                {
                    const BUJson* names = part["attributes"].Find(std::string("JOINTS_") + set);
                    const BUJson* weights = part["attributes"].Find(std::string("WEIGHTS_") + set);
                    if (!names || !weights)
                        continue;
                    const std::vector<float> list = file.Floats(names->AsIndex(), 4);
                    const std::vector<float> with = file.Floats(weights->AsIndex(), 4);
                    for (size_t i = 0; i < std::min(list.size(), with.size()); ++i)
                        if (with[i] > 0 && list[i] >= 0 && size_t(list[i]) < joints.size())
                            isWeighted[joints[size_t(list[i])]] = true;
                }
        }
        return isWeighted;
    }

    BUMatrix CommonMove(const Skin& skin, const std::vector<uint32_t>& list, const std::vector<BUMatrix>& binds) const
    {
        std::vector<BUMatrix> moves;
        for (size_t i = 0; i < std::min(list.size(), kMaxCompared); ++i)
            moves.push_back(world[skin.joints[list[i]]] * skin.inverseBinds[list[i]]);
        BUVector3 low = Place(binds[0]), high = low;
        for (const BUMatrix& matrix : binds)
        {
            low.Min(Place(matrix));
            high.Max(Place(matrix));
        }
        const BUVector3 middle = (low + high) / 2;
        const auto center = [&](const BUMatrix& move) { return move.MultiplyMat3Vec3(middle) + Place(move); };
        size_t best = 0, most = 0;
        for (size_t i = 0; i < moves.size(); ++i)
        {
            float size = 0;
            for (int part = 0; part < 9; ++part)
                size = std::max(size, std::abs(moves[i].m[part / 3][part % 3]));
            size_t count = 0;
            for (const BUMatrix& other : moves)
            {
                bool isSame = (center(moves[i]) - center(other)).Length() <= size * (high - low).Length() * .05f;
                for (int part = 0; part < 9; ++part)
                    isSame &= std::abs(moves[i].m[part / 3][part % 3] - other.m[part / 3][part % 3]) <= size * .1f;
                count += isSame ? 1 : 0;
            }
            if (size > 0 && count > most)
            {
                most = count;
                best = i;
            }
        }
        return moves[best];
    }

    void FindRest()
    {
        rest = world;
        std::vector<std::optional<BUMatrix>> bind(world.size());
        std::vector<uint32_t> places(world.size());
        for (size_t i = 0; i < order.size(); ++i)
            places[order[i]] = uint32_t(i);
        std::vector<uint32_t> bySize;
        for (const uint32_t index : UsedSkins())
            if (!skins[index].joints.empty())
                bySize.push_back(index);
        std::stable_sort(bySize.begin(), bySize.end(), [&](uint32_t a, uint32_t b)
                         { return skins[a].joints.size() > skins[b].joints.size(); });
        for (const uint32_t index : bySize)
        {
            const Skin& skin = skins[index];
            if (skin.inverseBinds.empty())
                return;
            std::vector<BUMatrix> binds;
            for (const BUMatrix& matrix : skin.inverseBinds)
            {
                const std::optional<BUMatrix> inverse = Inverse(matrix);
                if (!inverse)
                    return;
                binds.push_back(*inverse);
            }
            std::vector<uint32_t> list(binds.size());
            for (uint32_t i = 0; i < list.size(); ++i)
                list[i] = i;
            std::stable_sort(list.begin(), list.end(), [&](uint32_t a, uint32_t b)
                             { return places[skin.joints[a]] < places[skin.joints[b]]; });
            const auto known = std::find_if(list.begin(), list.end(),
                                            [&](uint32_t i) { return bind[skin.joints[i]].has_value(); });
            const BUMatrix toRest = known != list.end() ? *bind[skin.joints[*known]] * skin.inverseBinds[*known]
                                                        : CommonMove(skin, list, binds);
            BUVector3 low = Place(toRest * binds[0]), high = low;
            for (const BUMatrix& matrix : binds)
            {
                low.Min(Place(toRest * matrix));
                high.Max(Place(toRest * matrix));
            }
            const float size = (high - low).Length();
            if (binds.size() > 1 && !(size > 0))
                return;
            for (size_t i = 0; i < binds.size(); ++i)
            {
                const BUMatrix pose = toRest * binds[i];
                std::optional<BUMatrix>& old = bind[skin.joints[i]];
                if (old && (Place(*old) - Place(pose)).Length() > size * kPoseTolerance)
                    return;
                if (!old)
                    old = pose;
            }
        }
        const std::vector<bool> isWeighted = WeightedJoints();
        for (const uint32_t i : order)
        {
            const uint32_t parent = model.joints[i].parent;
            if (bind[i] && !isWeighted[i] && parent != kNone)
            {
                const float length = (Place(world[i]) - Place(world[parent])).Length();
                const float found = (Place(*bind[i]) - Place(rest[parent])).Length();
                if (std::abs(found - length) > .1f * std::max(found, length))
                    bind[i].reset();
            }
            rest[i] = bind[i] ? *bind[i] : parent == kNone ? local[i] : rest[parent] * local[i];
        }
    }

    TextureUse ReadTexture(const BUJson* from)
    {
        TextureUse use;
        if (!from)
            return use;
        const BUJson& texture = file.Item("textures", (*from)["index"].AsIndex());
        uint32_t source = Index(texture, "source", kNone);
        for (const char* name : {"EXT_texture_webp", "KHR_texture_basisu"})
            if (const BUJson* other = Extension(texture, name); other && source == kNone)
                source = Index(*other, "source", kNone);
        if (source == kNone)
            return use;
        use.texture.image = ReadImage(source);
        use.uvSet = Index(*from, "texCoord", 0);
        if (const BUJson* move = Extension(*from, "KHR_texture_transform"))
        {
            use.uvSet = Index(*move, "texCoord", use.uvSet);
            use.offset = Numbers<2>(*move, "offset", {});
            use.scale = Numbers<2>(*move, "scale", {1, 1});
            use.rotation = Number(*move, "rotation", 0);
        }
        if (const BUJson* sampler = texture.Find("sampler"))
        {
            const BUJson& how = file.Item("samplers", sampler->AsIndex());
            const auto wrap = [&](const char* name)
            {
                const uint32_t value = Index(how, name, 10497);
                return value == 33071   ? Texture::Wrap::Clamp
                       : value == 33648 ? Texture::Wrap::Mirror
                                        : Texture::Wrap::Repeat;
            };
            use.texture.wrapU = wrap("wrapS");
            use.texture.wrapV = wrap("wrapT");
        }
        return use;
    }

    uint32_t ReadImage(uint32_t index)
    {
        const auto known = images.find(index);
        if (known != images.end())
            return known->second;
        const BUJson& image = file.Item("images", index);
        uint32_t place = Texture::kNone;
        try
        {
            const BUJson* uri = image.Find("uri");
            model.images.push_back(
                BUPng::Decode(uri ? file.ReadUri(uri->AsString()) : file.Bytes(image["bufferView"].AsIndex())));
            place = uint32_t(model.images.size() - 1);
        }
        catch (const std::exception& error)
        {
            const std::string name = Text(image, "name");
            model.notes.push_back("The picture " + (name.empty() ? std::to_string(index) : "\"" + name + "\"") +
                                  " could not be read and was left out: " + error.what());
        }
        return images[index] = place;
    }

    void ReadMaterial(const BUJson& from)
    {
        static const BUJson kNothing = BUJson::Object();
        Material out;
        out.name = Text(from, "name");
        const BUJson* metal = from.Find("pbrMetallicRoughness");
        const BUJson& surface = metal ? *metal : kNothing;
        out.color = Numbers<4>(surface, "baseColorFactor", {1, 1, 1, 1});
        out.metallic = Number(surface, "metallicFactor", 1);
        out.roughness = Number(surface, "roughnessFactor", 1);
        TextureUse color = ReadTexture(surface.Find("baseColorTexture"));
        TextureUse roughness = ReadTexture(surface.Find("metallicRoughnessTexture"));
        TextureUse normal = ReadTexture(from.Find("normalTexture"));
        TextureUse emissive = ReadTexture(from.Find("emissiveTexture"));
        if (const BUJson* scale = from.Find("normalTexture"))
            normal.texture.scale = Number(*scale, "scale", 1);
        if (const BUJson* gloss = Extension(from, "KHR_materials_pbrSpecularGlossiness"))
        {
            out.color = Numbers<4>(*gloss, "diffuseFactor", {1, 1, 1, 1});
            out.metallic = 0;
            out.roughness = 1 - Number(*gloss, "glossinessFactor", 1);
            if (gloss->Find("specularGlossinessTexture"))
                out.roughness = std::max(out.roughness, .5f);
            color = ReadTexture(gloss->Find("diffuseTexture"));
            roughness = {};
        }
        if (Extension(from, "KHR_materials_unlit"))
        {
            out.metallic = 0;
            out.roughness = 1;
        }
        out.emissive = Numbers<3>(from, "emissiveFactor", {});
        if (const BUJson* strength = Extension(from, "KHR_materials_emissive_strength"))
            for (float& part : out.emissive)
                part *= Number(*strength, "emissiveStrength", 1);
        const std::string alpha = Text(from, "alphaMode");
        out.isMasked = alpha == "MASK" || (alpha == "BLEND" && color.IsUsed());
        out.alphaCutoff = alpha == "BLEND" ? kBlendCutoff : Number(from, "alphaCutoff", .5f);

        TextureUse leading;
        for (const TextureUse* use : {&color, &normal, &roughness, &emissive})
            if (use->IsUsed() && !leading.IsUsed())
                leading = *use;
        for (TextureUse* use : {&normal, &roughness, &emissive})
            if (use->IsUsed() && !use->HasSameUVs(leading))
            {
                use->texture = {};
                model.notes.push_back("The material \"" + out.name + "\" places its textures in different ways. " +
                                      "Only those placed like its color were kept.");
            }
        out.colorMap = color.texture;
        out.normalMap = normal.texture;
        out.metallicRoughnessMap = roughness.texture;
        out.emissiveMap = emissive.texture;
        model.materials.push_back(std::move(out));
        leadingUses.push_back(leading);
    }

    size_t Count(uint32_t accessor) const { return file.Item("accessors", accessor)["count"].AsIndex(); }

    void CheckSize() const
    {
        size_t vertices = 0, indices = 0;
        for (const uint32_t node : shown)
        {
            const BUJson* mesh = file.Item("nodes", node).Find("mesh");
            if (!mesh)
                continue;
            for (const BUJson& part : file.Item("meshes", mesh->AsIndex())["primitives"].Items())
            {
                const BUJson* position = part["attributes"].Find("POSITION");
                const size_t count = position ? Count(position->AsIndex()) : 0;
                vertices += count;
                const BUJson* list = part.Find("indices");
                indices += list ? Count(list->AsIndex()) : count;
                if (vertices > kMaxVertices || indices > kMaxIndices)
                    throw std::runtime_error(path + " has too many vertices or triangles.");
            }
        }
    }

    void ReadMesh(uint32_t node, const BUJson& from)
    {
        for (const BUJson& part : from["primitives"].Items())
        {
            const uint32_t mode = Index(part, "mode", kTriangles);
            if (mode < kTriangles)
            {
                hasLines = true;
                continue;
            }
            if (mode > kFan)
                throw std::runtime_error(path + " has triangles in an unknown form.");
            const BUJson& places = file.Item("accessors", part["attributes"]["POSITION"].AsIndex());
            if (!places.Find("bufferView") && !places.Find("sparse"))
                throw std::runtime_error(path + " is compressed. Export it without compression.");
            Mesh mesh;
            mesh.name = Text(from, "name");
            if (mesh.name.empty())
                mesh.name = model.joints[node].name;
            mesh.material = Index(part, "material", kNone);
            if (mesh.material == kNone)
                mesh.material = DefaultMaterial();
            else
                file.Item("materials", mesh.material);
            ReadVertices(node, part["attributes"], mesh);
            ReadTriangles(part, mode, mesh);
            if (mesh.triangles.empty())
                continue;
            if (!part["attributes"].Find("NORMAL"))
                MakeNormals(mesh);
            for (Vertex& vertex : mesh.vertices)
                if (!(vertex.normal.LengthSquared() > .5f))
                    vertex.normal = {0, 1, 0};
            model.meshes.push_back(std::move(mesh));
        }
    }

    uint32_t DefaultMaterial()
    {
        if (plainMaterial == kNone)
        {
            plainMaterial = uint32_t(model.materials.size());
            model.materials.emplace_back();
            model.materials.back().metallic = 0;
            leadingUses.emplace_back();
        }
        return plainMaterial;
    }

    std::vector<float> Attribute(const BUJson& attributes, const std::string& name, uint32_t parts, size_t count) const
    {
        const BUJson* index = attributes.Find(name);
        if (!index)
            return {};
        std::vector<float> values = file.Floats(index->AsIndex(), parts);
        if (values.size() != count * parts)
            throw std::runtime_error(path + " has a mesh whose vertices do not fit together.");
        return values;
    }

    void ReadVertices(uint32_t node, const BUJson& attributes, Mesh& mesh)
    {
        const size_t count = Count(attributes["POSITION"].AsIndex());
        const std::vector<float> positions = Attribute(attributes, "POSITION", 3, count);
        const std::vector<float> normals = Attribute(attributes, "NORMAL", 3, count);
        const TextureUse& use = leadingUses[mesh.material];
        const std::vector<float> uvs = Attribute(attributes, "TEXCOORD_" + std::to_string(use.uvSet), 2, count);
        const BUJson* color = attributes.Find("COLOR_0");
        const uint32_t colorParts =
            color && file.Item("accessors", color->AsIndex())["type"].AsString() == "VEC3" ? 3 : 4;
        const std::vector<float> colors = Attribute(attributes, "COLOR_0", colorParts, count);
        const BUJson* skinIndex = file.Item("nodes", node).Find("skin");
        const Skin* skin = skinIndex ? &skins[skinIndex->AsIndex()] : nullptr;
        std::vector<float> joints[2], weights[2];
        std::vector<BUMatrix> toRest;
        if (skin)
        {
            for (size_t set = 0; set < 2; ++set)
            {
                joints[set] = Attribute(attributes, "JOINTS_" + std::to_string(set), 4, count);
                weights[set] = Attribute(attributes, "WEIGHTS_" + std::to_string(set), 4, count);
            }
            for (size_t i = 0; i < skin->joints.size(); ++i)
                toRest.push_back(skin->inverseBinds.empty() ? rest[skin->joints[i]]
                                                            : rest[skin->joints[i]] * skin->inverseBinds[i]);
        }

        mesh.vertices.resize(count);
        for (size_t i = 0; i < count; ++i)
        {
            Vertex& vertex = mesh.vertices[i];
            float sum = 0;
            size_t used = 0;
            BUMatrix move = rest[node];
            for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
            {
                const std::vector<float>&from = joints[k / 4], &with = weights[k / 4];
                const float weight = from.empty() || with.empty() ? 0 : with[i * 4 + k % 4];
                if (!(weight > 0))
                    continue;
                const size_t joint = size_t(std::max(from[i * 4 + k % 4], 0.f));
                if (joint >= skin->joints.size())
                    throw std::runtime_error(path + " has a vertex with a wrong bone.");
                if (!used)
                    std::fill_n(&move.m[0][0], 16, 0.f);
                for (size_t part = 0; part < 16; ++part)
                    move.m[part / 4][part % 4] += toRest[joint].m[part / 4][part % 4] * weight;
                sum += weight;
                size_t place = 0;
                while (place < used && vertex.joints[place] != skin->joints[joint])
                    ++place;
                vertex.joints[place] = skin->joints[joint];
                vertex.weights[place] += weight;
                used = std::max(used, place + 1);
            }
            if (!used)
            {
                vertex.joints[0] = node;
                vertex.weights[0] = sum = 1;
            }
            for (float& weight : vertex.weights)
                weight /= sum;
            for (auto& column : move.m)
                for (float& value : column)
                    value /= sum;
            const BUVector3 position(positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]);
            vertex.position = move.MultiplyMat3Vec3(position) + Place(move);
            if (!std::isfinite(vertex.position.LengthSquared()))
                throw std::runtime_error(path + " has a value that is no number.");
            const BUVector3 x(move.m[0][0], move.m[0][1], move.m[0][2]), y(move.m[1][0], move.m[1][1], move.m[1][2]),
                z(move.m[2][0], move.m[2][1], move.m[2][2]);
            const bool isMirrored = (x ^ y).Dot(z) < 0;
            mirrored += isMirrored ? 1 : 0;
            if (!normals.empty())
            {
                BUVector3 normal =
                    (y ^ z) * normals[i * 3] + (z ^ x) * normals[i * 3 + 1] + (x ^ y) * normals[i * 3 + 2];
                normal /= std::max({std::abs(normal.x), std::abs(normal.y), std::abs(normal.z), 1e-30f});
                normal.Normalize();
                vertex.normal = isMirrored ? -normal : normal;
            }
            vertex.uv = uvs.empty() ? std::array<float, 2>{} : use.Move(uvs[i * 2], uvs[i * 2 + 1]);
            for (size_t part = 0; part < colorParts && !colors.empty(); ++part)
                vertex.color[part] = colors[i * colorParts + part];
        }
    }

    void ReadTriangles(const BUJson& from, uint32_t mode, Mesh& mesh)
    {
        std::vector<uint32_t> list;
        if (const BUJson* indices = from.Find("indices"))
            for (const float value : file.Floats(indices->AsIndex(), 1))
            {
                if (!(value >= 0 && value < float(mesh.vertices.size())))
                    throw std::runtime_error(path + " has a triangle that needs a missing vertex.");
                list.push_back(uint32_t(value));
            }
        else
            for (uint32_t i = 0; i < mesh.vertices.size(); ++i)
                list.push_back(i);
        const bool isTurned = mirrored * 2 > mesh.vertices.size();
        mirrored = 0;
        for (size_t i = 0; i + 2 < list.size(); i += mode == kTriangles ? 3 : 1)
        {
            uint32_t a = list[mode == kFan ? 0 : i], b = list[i + 1], c = list[i + 2];
            if ((mode == kStrip && i % 2 != 0) != isTurned)
                std::swap(b, c);
            if (a != b && b != c && a != c)
                mesh.triangles.insert(mesh.triangles.end(), {a, b, c});
        }
    }

    static void MakeNormals(Mesh& mesh)
    {
        std::map<std::tuple<float, float, float>, BUVector3> sums;
        const auto at = [&](uint32_t i) -> BUVector3&
        {
            const BUVector3& place = mesh.vertices[i].position;
            return sums[{place.x, place.y, place.z}];
        };
        for (size_t i = 0; i < mesh.triangles.size(); i += 3)
        {
            const uint32_t* corner = &mesh.triangles[i];
            const BUVector3& a = mesh.vertices[corner[0]].position;
            const BUVector3 normal =
                (mesh.vertices[corner[1]].position - a) ^ (mesh.vertices[corner[2]].position - a);
            for (size_t k = 0; k < 3; ++k)
                at(corner[k]) += normal;
        }
        for (uint32_t i = 0; i < mesh.vertices.size(); ++i)
        {
            BUVector3 normal = at(i);
            normal /= std::max({std::abs(normal.x), std::abs(normal.y), std::abs(normal.z), 1e-30f});
            normal.Normalize();
            mesh.vertices[i].normal = normal;
        }
    }

    GltfFile file;
    std::string path;
    Model model;
    std::vector<BUMatrix> local, world, rest;
    std::vector<uint32_t> order, shown;
    std::vector<Skin> skins;
    std::map<uint32_t, uint32_t> images;
    std::vector<TextureUse> leadingUses;
    uint32_t plainMaterial = kNone;
    size_t mirrored = 0;
    bool hasLines = false;
};
} // namespace

Model LoadModel(const std::vector<uint8_t>& glb, const std::string& path)
{
    return Loader(glb, path).Load();
}
} // namespace pkzlib::fit
