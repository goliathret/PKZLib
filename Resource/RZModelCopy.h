#pragma once
#include "ResourceHeader.h"
#include <cstdint>
#include <string>
#include <vector>

// Takes a model of a package over into a new package: the geometry with its materials and buffers, and what it
// refers to. The model gets a new name and with it a new CRC. The game keeps one resource for each CRC, so a copy
// with the old one would never be seen. Everything the model refers to keeps its CRC, as the materials ask for it.
class RZModelCopy
{
public:
    struct Item
    {
        uint32_t type = 0, crc = 0;
        std::string name; // empty when the source does not have it
        bool operator<(const Item& other) const
        {
            return type != other.type ? type < other.type : crc < other.crc;
        }
    };
    struct Model
    {
        uint32_t crc = 0, languageMask = 0;
        std::string name;
        uint32_t lods = 0, materials = 0, meshes = 0, vertices = 0, indices = 0;
        uint32_t bones = 0;           // that the skeleton needs at least
        std::vector<uint32_t> parts;  // other models that it falls apart into
        std::vector<Item> textures;
    };
    struct Options
    {
        std::string name;
        uint32_t packageId = 0;
        // What is loaded before the new package. It only takes what these do not have.
        std::vector<const PKPackage*> parents;
        bool withSkeleton = true; // the one with the CRC of the model, when there is one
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
