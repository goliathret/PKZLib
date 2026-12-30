#pragma once
#include "../../BaseUtils/BUImage.h"
#include "../../BaseUtils/BUMath.h"
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace pkzlib::fit
{
struct Texture
{
    static constexpr uint32_t kNone = UINT32_MAX;
    enum class Wrap
    {
        Repeat,
        Clamp,
        Mirror,
    };
    uint32_t image = kNone;
    Wrap wrapU = Wrap::Repeat, wrapV = Wrap::Repeat;
    float scale = 1;
};

struct Material
{
    std::string name;
    std::array<float, 4> color{1, 1, 1, 1};
    std::array<float, 3> emissive{};
    float metallic = 1, roughness = 1;
    Texture colorMap, normalMap, metallicRoughnessMap, emissiveMap;
    bool isMasked = false;
    float alphaCutoff = .5f;
};

struct Joint
{
    std::string name;
    uint32_t parent = UINT32_MAX;
    BUVector3 position;
};

struct Vertex
{
    static constexpr size_t kMaxInfluences = 8;

    BUVector3 position, normal;
    std::array<float, 2> uv{};
    std::array<float, 4> color{1, 1, 1, 1};
    std::array<uint32_t, kMaxInfluences> joints{};
    std::array<float, kMaxInfluences> weights{};
};

struct Mesh
{
    std::string name;
    uint32_t material = 0;
    std::vector<Vertex> vertices;
    std::vector<uint32_t> triangles;
};

struct Model
{
    std::vector<BUImage::Image> images;
    std::vector<Material> materials;
    std::vector<Joint> joints;
    std::vector<Mesh> meshes;
    std::vector<std::string> notes;

    size_t VertexCount() const;
    size_t TriangleCount() const;
};
} // namespace pkzlib::fit
