#pragma once
#include "RZHierarchy.h"
#include <array>
#include <string>
#include <vector>

// The mesh of a model, as a glTF file (.glb) that Blender and others edit, and back.
//
//     RZModelScene scene = RZModelScene::FromModel(geometry, buffers);
//     write(scene.ToGlb(skeleton));
//     ...
//     RZModelScene::FromGlb(file, "model.glb", skeleton, scene).ToModel(geometry, buffers);
//
// The file has an object for each material, with everything that the game knows of a vertex: normal, tangent, color,
// all sets of UVs, bones, and the shapes that an animation can turn on, such as narrowed eyes. The game's space is
// left handed, glTF is right handed. So x has the other sign in the file.
class RZModelScene
{
public:
    static constexpr size_t kMostUVs = 8;

    struct Vertex
    {
        std::array<float, 3> position{}, normal{0, 1, 0};
        std::array<float, 4> tangent{1, 0, 0, 1}; // the last one is the side, 1 or -1
        std::array<float, 4> color{1, 1, 1, 1};
        std::array<std::array<float, 2>, kMostUVs> uvs{};
        std::array<uint16_t, 4> bones{}; // numbers in the skeleton
        std::array<float, 4> weights{};  // sum 1
        std::vector<std::array<float, 3>> moves; // for each shape. Empty when the part has none
    };
    struct Part
    {
        uint32_t material = 0;
        size_t uvs = 0; // how many sets
        bool hasNormals = false, hasTangents = false, hasColors = false;
        std::vector<Vertex> vertices;
        std::vector<uint32_t> triangles; // three each, counterclockwise from the front

        bool HasShapes() const { return !vertices.empty() && !vertices.front().moves.empty(); }
    };

    std::vector<std::string> materials;
    std::vector<uint32_t> shapes; // CRCs of their names
    std::vector<Part> parts;
    // What was not as expected in a file, but could be read anyway.
    std::vector<std::string> notes;

    // Takes Geo_Geometry of the model and Geo_GeomLOD of its buffers.
    static RZModelScene FromModel(const CMChunk& geometry, const CMChunk& buffers);
    // Puts the mesh in place of the old one. Each material keeps the format of its vertices, as its shaders need it.
    // Returns what they can not show.
    std::vector<std::string> ToModel(CMChunk& geometry, CMChunk& buffers) const;

    // The same scene always gives the same bytes.
    std::vector<uint8_t> ToGlb(const RZHierarchy& skeleton) const;
    // Reads .glb or .gltf, from any program. Bones, materials and shapes are found by their names in the original.
    static RZModelScene FromGlb(const std::vector<uint8_t>& file, const std::string& path,
                                const RZHierarchy& skeleton, const RZModelScene& original);
};
