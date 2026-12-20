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
    std::string buildStamp;
    std::vector<uint32_t> languages = { 1, 2, 5, 3, 4 };
    std::string exportQuality = "HiRez", exportPlatform = "Xbox360", exportRegion = "WorldWide";
    float lodDistances[4] = { 0.0f, 3.0f, 6.0f, 18.0f };
    bool littleEndian = false;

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
            postLoads.push_back(texture.BuildPostLoadData(0, littleEndian));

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
            postHeader = textures[i].BuildResourceHeader(offset, crc, littleEndian);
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
        pkg.isLittleEndian = littleEndian;
        CMChunk root = PKChunkBuilders::Root(littleEndian);
        root.AddChild(PKChunkBuilders::PackageHeader(packageId, buildStamp.empty() ? packageName : buildStamp, "", littleEndian));
        root.AddChild(PKChunkBuilders::Languages(languages, littleEndian));
        root.AddChild(PKChunkBuilders::ExportContext(exportQuality, exportPlatform, exportRegion, littleEndian));
        root.AddChild(PKChunkBuilders::LodDistances(lodDistances[0], lodDistances[1], lodDistances[2], lodDistances[3], littleEndian));

        struct Slot { uint32_t id; uint16_t version; };
        static const Slot kOrder[] = {
            { Gen_StringTableLibrary, 4 }, { Gen_TextureLibrary, 2 },      { Gen_FontLibrary, 4 },
            { Gen_TextStyleLibrary, 2 },   { Gen_EnvironmentLibrary, 2 }, { Gen_HierarchyLibrary, 3 },    { Gen_AudioCategoryLibrary, 4 },
            { Gen_AudioRPCLibrary, 4 },    { Gen_AudioSoundLibrary, 4 },   { Gen_AudioCueLibrary, 4 },
            { Gen_AudioReverbLibrary, 2 }, { Gen_ParticleLibrary, 4 },     { Gen_HUDLibrary, 4 },
            { Gen_FoliageLibrary, 4 },     { Gen_CutSceneLibrary, 4 },     { Gen_MotionTrailLibrary, 4 },
            { Gen_ParamBlockLibrary, 2 },  { Gen_AnimCueLibrary, 2 },      { Gen_AnimTreeLibrary, 2 },
            { Gen_AnimationGraphLibrary, 2 }, { Gen_CurveLibrary, 1 },     { Gen_ResourcesListLibrary, 1 },
            { Gen_GameObjLibrary, 4 },
        };
        for (const Slot& slot : kOrder)
        {
            // Keep existing non-logic builds unchanged. EOT logic packages
            // carry an environment library and omit unused texture libraries.
            if (slot.id == Gen_EnvironmentLibrary && gameObjects.empty())
                continue;
            if (slot.id == Gen_TextureLibrary && textures.empty() && !gameObjects.empty())
                continue;
            if (slot.id == Gen_GameObjLibrary && !gameObjects.empty())
            {
                if (littleEndian)
                    throw std::invalid_argument("Xbox game objects require big-endian output");
                root.insert(PKChunkBuilders::GameObjects(gameObjects));
                continue;
            }
            if (slot.id == Gen_StringTableLibrary)
            {
                root.AddChild(RZStringTable::BuildLibrary(stringTables, littleEndian));
                continue;
            }
            if (slot.id == Gen_TextureLibrary && !textures.empty())
            {
                CMChunk lib = CMChunk::Container(Gen_TextureLibrary, 2);
                lib.isLittleEndian = littleEndian;
                CMChunk info = CMChunk::Leaf(GenSub_Info, 1, {});
                info.isLittleEndian = littleEndian;
                info.Append<uint32_t>(static_cast<uint32_t>(textures.size()));
                lib.AddChild(std::move(info));
                for (const CMChunk& post : postLoads)
                    lib.AddChild(RZTexture::BuildLibraryResourceFromHeader(*post.FindChild(GenSub_ResourceHeader)));
                root.AddChild(std::move(lib));
                continue;
            }
            if (slot.id == Gen_FontLibrary && !fonts.empty())
            {
                root.AddChild(RZFont::BuildLibrary(fonts, littleEndian));
                continue;
            }
            if (slot.id == Gen_TextStyleLibrary && !textStyles.empty())
            {
                root.AddChild(RZTextStyle::BuildLibrary(textStyles, littleEndian));
                continue;
            }
            if (slot.id == Gen_HUDLibrary && !windows.empty())
            {
                root.AddChild(RZHudWindow::BuildLibrary(windows, littleEndian));
                continue;
            }
            CMChunk lib = CMChunk::Container(slot.id, slot.version);
            lib.isLittleEndian = littleEndian;
            CMChunk info = CMChunk::Leaf(GenSub_Info, 1, {});
            info.isLittleEndian = littleEndian;
            info.Append<uint32_t>(0);
            lib.AddChild(std::move(info));
            if (slot.id == Gen_FoliageLibrary)
            {

                CMChunk fh = CMChunk::Leaf(Foliage_LibraryHeader, 1, std::vector<uint8_t>(12, 0));
                fh.isLittleEndian = littleEndian;
                lib.AddChild(std::move(fh));
            }
            root.AddChild(std::move(lib));
        }
        pkg.rootChunks.push_back(std::move(root));
        return pkg;
    }
};
