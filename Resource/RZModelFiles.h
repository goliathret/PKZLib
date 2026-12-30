#pragma once
#include "../Package/PKPackage.h"
#include "RZHierarchy.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

// Rips models out of a package into files that other programs can edit, and loads them again for another package:
//
//     skeleton.chunk              the bones that the models hang on
//     <model>/<model>.glb         the mesh with its weights and shapes, for Blender and others
//     <model>/<surface>.chunk     a surface: its values, its textures by name, and its original shader containers
//     <model>/model.chunk         everything else of the model: size, parts, names of the shapes
//     <model>/mesh.chunk          the mesh as the game has it
//     textures/<texture>.dds      the picture
//     textures/<texture>.chunk    how the game stores the picture
//
// A .chunk is one chunk of a package, just as it stands there. What nobody changed goes back byte for byte. A .glb that
// was changed is packed again in the format that its surfaces need.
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

    // The skeleton and the models go by name, see PKChunkBuilders::Take. Files that are there already stay as they are.
    static Report Rip(const PKPackage& source, const std::string& skeleton, const std::vector<std::string>& models,
                      const std::filesystem::path& folder);

    // The bones that the models hang on, for Gen_HierarchyLibrary.
    static CMChunk LoadSkeleton(const std::filesystem::path& folder);
    // All textures or models of the folder, each as one chunk for insert(). PKChunkBuilders::Link comes after them.
    static std::vector<CMChunk> LoadTextures(const std::filesystem::path& folder, Report* report = nullptr);
    static std::vector<CMChunk> LoadModels(const std::filesystem::path& folder, Report* report = nullptr);

    // The mesh of a model as a .glb, and back into the model. It is one chunk with its data inside, as
    // PKChunkBuilders::Take gives it and Replace takes it. Import returns what the surfaces can not show.
    static std::vector<uint8_t> ExportMesh(const CMChunk& model, const RZHierarchy& skeleton);
    static std::vector<std::string> ImportMesh(CMChunk& model, const std::vector<uint8_t>& glb, const std::string& path,
                                               const RZHierarchy& skeleton);

    // A package of all three.
    static PKPackage Build(const std::filesystem::path& folder, uint32_t packageId, const std::string& name,
                           Report* report = nullptr);
};
