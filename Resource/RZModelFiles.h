#pragma once
#include "../Package/PKPackage.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Rips models out of a package into a folder of files that other programs can edit, and builds a package from them:
//
//     skeleton.chunk              the bones that the models hang on
//     <model>/<model>.glb         the mesh with its weights and shapes, for Blender and others
//     <model>/<surface>.chunk     a surface: its values, its textures by name, and its original shader containers
//     <model>/model.chunk         everything else of the model: size, parts, names of the shapes
//     <model>/mesh.chunk          the mesh as the game has it
//     textures/<texture>.dds      the picture
//     textures/<texture>.chunk    how the game stores the picture
//
// A .chunk has one or more chunks of a package, just as they stand there. What nobody changed goes back byte for byte.
// A .glb that was changed is packed again in the format that its surfaces need.
class RZModelFiles
{
public:
    struct Report
    {
        std::vector<std::string> models, textures;
        std::vector<std::string> changed; // names of those whose mesh or picture is not as the game has it
        std::vector<std::string> missing; // textures that the package does not have
        std::vector<std::string> notes;
    };

    // The CRC of a resource of this type, such as kCMResourceType_Geometry. The [Hi] behind most names can be left out.
    static uint32_t Find(const PKPackage& source, uint32_t type, const std::string& name);

    // The folder has to be new or empty. The skeleton and the models go by CRC.
    static Report Rip(const PKPackage& source, uint32_t skeleton, const std::vector<uint32_t>& models,
                      const std::filesystem::path& folder);
    static PKPackage Build(const std::filesystem::path& folder, uint32_t packageId, const std::string& name,
                           Report* report = nullptr);
};
