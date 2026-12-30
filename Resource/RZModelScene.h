#pragma once
#include "RZHierarchy.h"
#include <array>
#include <string>
#include <vector>

class RZModelScene
{
public:
    static constexpr size_t kMaxUVs = 8;

    struct Vertex
    {
        std::array<float, 3> position{}, normal{0, 1, 0};
        std::array<float, 4> tangent{1, 0, 0, 1};
        std::array<float, 4> color{1, 1, 1, 1};
        std::array<std::array<float, 2>, kMaxUVs> uvs{};
        std::array<uint16_t, 4> bones{};
        std::array<float, 4> weights{};
        std::vector<std::array<float, 3>> morphDeltas;
    };
    struct Part
    {
        uint32_t material = 0;
        size_t uvs = 0;
        bool hasNormals = false, hasTangents = false, hasColors = false;
        std::vector<Vertex> vertices;
        std::vector<uint32_t> triangles;

        bool HasMorphs() const { return !vertices.empty() && !vertices.front().morphDeltas.empty(); }
    };

    std::vector<std::string> materials;
    std::vector<uint32_t> morphCRCs;
    std::vector<Part> parts;
    std::vector<std::string> notes;

    static RZModelScene FromModel(const CMChunk& geometry, const CMChunk& buffers);
    std::vector<std::string> ToModel(CMChunk& geometry, CMChunk& buffers) const;

    std::vector<uint8_t> ToGlb(const RZHierarchy& skeleton) const;
    static RZModelScene FromGlb(const std::vector<uint8_t>& file, const std::string& path,
                                const RZHierarchy& skeleton, const RZModelScene& original);
};
