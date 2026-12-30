#pragma once
#include "ResourceHeader.h"
#include <cstdint>
#include <string>
#include <vector>

class RZModelCopy
{
public:
    struct Item
    {
        uint32_t type = 0, crc = 0;
        std::string name;
        bool operator<(const Item& other) const
        {
            return type != other.type ? type < other.type : crc < other.crc;
        }
    };
    struct Model
    {
        uint32_t crc = 0, languageMask = 0;
        std::string name;
        uint32_t lodCount = 0, materialCount = 0, meshCount = 0, vertexCount = 0, indexCount = 0;
        uint32_t requiredBoneCount = 0;
        std::vector<uint32_t> parts;
        std::vector<Item> textures;
    };
    struct Options
    {
        std::string name;
        uint32_t packageId = 0;
        std::vector<const PKPackage*> parents;
        bool withSkeleton = true;
    };
    struct Result
    {
        PKPackage package;
        uint32_t crc = 0;
        std::vector<Item> copied, inParents, missing;
    };

    static std::vector<Model> List(const PKPackage& package);
    static Result Copy(const PKPackage& source, uint32_t crc, const Options& options);
};
