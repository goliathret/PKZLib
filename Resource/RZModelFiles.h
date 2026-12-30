#pragma once
#include "../Package/PKPackage.h"
#include "RZHierarchy.h"
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

class RZModelFiles
{
public:
    struct Report
    {
        std::vector<std::string> models, textures;
        std::vector<std::string> changed;
        std::vector<std::string> missing;
        std::vector<std::string> notes;
    };

    static Report Rip(const PKPackage& source, const std::string& skeleton, const std::vector<std::string>& models,
                      const std::filesystem::path& folder);

    static CMChunk LoadSkeleton(const std::filesystem::path& folder);
    static std::vector<CMChunk> LoadTextures(const std::filesystem::path& folder, Report* report = nullptr);
    static std::vector<CMChunk> LoadModels(const std::filesystem::path& folder, Report* report = nullptr);

    static std::vector<uint8_t> ExportMesh(const CMChunk& model, const RZHierarchy& skeleton);
    static std::vector<std::string> ImportMesh(CMChunk& model, const std::vector<uint8_t>& glb, const std::string& path,
                                               const RZHierarchy& skeleton);

    static PKPackage Build(const std::filesystem::path& folder, uint32_t packageId, const std::string& name,
                           Report* report = nullptr);
};
