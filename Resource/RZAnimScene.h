#pragma once
#include "RZAnimEdit.h"
#include <array>
#include <string>
#include <vector>

class RZAnimScene
{
public:
    struct Mesh
    {
        std::string name;
        std::vector<float> positions, normals, texcoords;
        std::vector<std::array<uint16_t, 4>> joints;
        std::vector<std::array<float, 4>> weights;
        std::vector<uint32_t> indices;
    };

    RZAnimEdit clip;
    RZHierarchy skeleton;
    std::vector<Mesh> body;
    std::vector<std::string> warnings;

    void Save(const std::string& path) const;
    static RZAnimScene Load(const std::string& path);

    static std::string DescriptionPath(const std::string& path);
};
