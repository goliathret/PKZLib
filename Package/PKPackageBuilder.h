#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "../Resource/RZFont.h"
#include "../Resource/RZHud.h"
#include "../Resource/RZStringTable.h"
#include "../Resource/RZTextStyle.h"
#include "../Resource/RZTexture.h"
#include "CMChunk.h"
#include "PKChunkBuilders.h"
#include "PKPackage.h"

class PKPackageBuilder
{
public:
    uint32_t packageId = 0;
    std::string packageName;
    std::vector<uint32_t> languages = { 1, 2, 5, 3, 4 };
    std::string exportQuality = "HiRez", exportPlatform = "Xbox360", exportRegion = "WorldWide";
    float lodDistances[4] = { 0.0f, 3.0f, 6.0f, 18.0f };
    bool isLittleEndian = false;

    std::vector<RZStringTable> stringTables;
    std::vector<RZTexture> textures;
    std::vector<RZFont> fonts;
    std::vector<RZHudWindow> windows;
    std::vector<RZTextStyle> textStyles;
    std::vector<CMChunk> gameObjects;

    PKPackage Build() const
    {
        if (packageId == 0 || packageId >= 4096)
            throw std::runtime_error("PKPackageBuilder: package id must be 1..4095");

        std::vector<CMChunk> postLoads;
        postLoads.reserve(textures.size());
        for (const RZTexture& texture : textures)
            postLoads.push_back(texture.BuildPostLoadData(0, isLittleEndian));

        PKPackage pkg = AssembleLibraries(postLoads);
        if (postLoads.empty())
            return pkg;

        CMChunk& root = pkg.rootChunks.front();
        const auto resources = root.FindChild(Gen_TextureLibrary)->FindChildren(GenSub_Resource);
        uint64_t offset = root.SerializedSize();
        for (size_t i = 0; i < postLoads.size(); ++i)
        {
            if (offset > UINT32_MAX)
                throw std::runtime_error("PKPackageBuilder: texture post-load offset exceeds 32 bits");
            CMChunk& post = postLoads[i];
            CMChunk& postHeader = *post.FindChild(GenSub_ResourceHeader);
            const uint32_t crc = CMChunkResourceHeader(postHeader).GetPostLoadDataCRC();
            postHeader = textures[i].BuildResourceHeader(offset, crc, isLittleEndian);
            *resources[i]->FindChild(GenSub_ResourceHeader) = postHeader;
            offset += post.SerializedSize();
        }
        for (CMChunk& post : postLoads)
            root.AddChild(std::move(post));
        return pkg;
    }

private:
    PKPackage AssembleLibraries(const std::vector<CMChunk>& postLoads) const
    {
        PKPackage pkg;
        pkg.isLittleEndian = isLittleEndian;
        CMChunk root = PKChunkBuilders::Root(isLittleEndian);
        root.AddChild(PKChunkBuilders::PackageHeader(packageId, packageName, "", isLittleEndian));
        root.AddChild(PKChunkBuilders::Languages(languages, isLittleEndian));
        root.AddChild(PKChunkBuilders::ExportContext(exportQuality, exportPlatform, exportRegion, isLittleEndian));
        root.AddChild(PKChunkBuilders::LodDistances(lodDistances[0], lodDistances[1], lodDistances[2], lodDistances[3], isLittleEndian));

        for (const PKChunkBuilders::LibraryKind& kind : PKChunkBuilders::kLibraries)
            if (HasLibrary(kind))
                root.AddChild(BuildLibrary(kind, postLoads));
        pkg.rootChunks.push_back(std::move(root));
        return pkg;
    }

    bool HasLibrary(const PKChunkBuilders::LibraryKind& kind) const
    {
        if (kind.type == Gen_TextureLibrary)
            return !textures.empty() || gameObjects.empty();
        if (kind.type == Gen_EnvironmentLibrary)
            return !gameObjects.empty();
        return kind.isRequired;
    }

    CMChunk BuildLibrary(const PKChunkBuilders::LibraryKind& kind, const std::vector<CMChunk>& postLoads) const
    {
        if (kind.type == Gen_StringTableLibrary)
            return RZStringTable::BuildLibrary(stringTables, isLittleEndian);
        if (kind.type == Gen_FontLibrary && !fonts.empty())
            return RZFont::BuildLibrary(fonts, isLittleEndian);
        if (kind.type == Gen_TextStyleLibrary && !textStyles.empty())
            return RZTextStyle::BuildLibrary(textStyles, isLittleEndian);
        if (kind.type == Gen_HUDLibrary && !windows.empty())
            return RZHudWindow::BuildLibrary(windows, isLittleEndian);
        if (kind.type == Gen_GameObjLibrary && !gameObjects.empty())
        {
            if (isLittleEndian)
                throw std::invalid_argument("Xbox game objects require big-endian output");
            return PKChunkBuilders::GameObjects(gameObjects);
        }
        if (kind.type != Gen_TextureLibrary)
            return PKChunkBuilders::EmptyLibrary(kind, isLittleEndian);

        CMChunk library = PKChunkBuilders::EmptyLibrary(kind.type, kind.version, isLittleEndian, false,
                                                        static_cast<uint32_t>(postLoads.size()));
        for (const CMChunk& post : postLoads)
            library.AddChild(RZTexture::BuildLibraryResourceFromHeader(*post.FindChild(GenSub_ResourceHeader)));
        return library;
    }
};
