#pragma once
#include "../Package/PKPackage.h"
#include <cstdint>
#include <string>
#include <vector>

class RZModelFit
{
public:
    struct Options
    {
        std::string skeleton;
        size_t maxVertices = 24000;
        uint32_t textureSize = 2048;
    };
    struct Report
    {
        std::string skeleton;
        size_t sourceVertices = 0, sourceTriangles = 0;
        size_t vertices = 0, triangles = 0;
        std::vector<std::string> textures;
        std::vector<std::string> notes;
        std::vector<uint8_t> glb;
    };

    static Report Apply(PKPackage& package, const std::string& model, const std::vector<uint8_t>& glb,
                        const std::string& path, const Options& options);
};
