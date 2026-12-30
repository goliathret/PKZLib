#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

#include "../BaseUtils/BUImage.h"
#include "../Package/PKPackage.h"
#include "../Resource/RZModelPicture.h"
#include "../Resource/RZTexture.h"

namespace pkztool
{
    inline PKPackage OpenPackage(const std::string& path, bool littleEndian)
    {
        PKPackage package;
        package.isLittleEndian = littleEndian;
        package.ReadFromFile(path);
        return package;
    }

    inline int UnusedTextures(int count, char** paths, bool littleEndian)
    {
        const std::string path = paths[0];
        const PKPackage package = OpenPackage(path, littleEndian);
        auto unused = RZModelPicture::FindUnusedTextures(package);
        for (int i = 1; i < count && !unused.empty(); ++i)
        {
            if (paths[i] == path)
                continue;
            std::unordered_set<uint32_t> crcs;
            for (const auto& header : unused)
                crcs.insert(header.GetCRC());
            const auto used = RZModelPicture::FindReferences(OpenPackage(paths[i], littleEndian), crcs);
            const auto firstUsed = std::stable_partition(
                unused.begin(), unused.end(), [&](const auto& header) { return !used.count(header.GetCRC()); });
            for (auto header = firstUsed; header != unused.end(); ++header)
                std::fprintf(stderr, "%s is used by %s\n", header->GetName().c_str(), paths[i]);
            unused.erase(firstUsed, unused.end());
        }
        for (const auto& header : unused)
        {
            const auto texture = RZTexture::Load(package, header);
            std::printf("%-56s %ux%u\n", header.GetName().c_str(), texture.desc.width, texture.desc.height);
        }
        if (count == 1)
            std::fprintf(stderr, "Only %s was checked. Name the game's other packages too before you overwrite one.\n",
                         paths[0]);
        return 0;
    }

    inline CMChunkResourceHeader FindModel(const PKPackage& package, const std::string& name)
    {
        const CMChunk* model = package.FindChunkIf([&](const CMChunk& chunk) {
            if (chunk.GetMaskedID() != GenSub_Resource || !chunk.FindChild(Geo_Geometry))
                return false;
            const CMChunk* header = chunk.FindChild(GenSub_ResourceHeader);
            return header && CMChunkResourceHeader(*header).GetName() == name;
        });
        if (!model)
            throw std::runtime_error("no model named " + name);
        return CMChunkResourceHeader(*model->FindChild(GenSub_ResourceHeader));
    }

    inline CMChunkResourceHeader FindTexture(const PKPackage& package, const std::string& name)
    {
        for (const auto& header : RZTexture::Headers(package))
            if (header.GetName() == name)
                return header;
        const std::string problem =
            name.empty() ? "choose the texture to overwrite with --texture" : "no texture named " + name;
        throw std::runtime_error(problem + "; `pkztool unused-textures` lists the free ones");
    }

    inline int Picture(int count, char** args, bool littleEndian)
    {
        const std::string in = args[0], out = args[1], modelName = args[2], picturePath = args[3];
        std::string textureName, view;
        RZModelPicture::Options options;
        for (int i = 4; i < count; i += 2)
        {
            const std::string key = args[i];
            if (i + 1 >= count)
                throw std::runtime_error("no value for " + key);
            const std::string value = args[i + 1];
            if (key == "--texture")
                textureName = value;
            else if (key == "--fit" && (value == "fill" || value == "whole"))
                options.fit = value == "fill" ? RZModelPicture::Fit::Fill : RZModelPicture::Fit::Whole;
            else if (key == "--focus")
                options.focus = std::strtof(value.c_str(), nullptr);
            else if (key == "--view" && (value == "phone" || value == "board"))
                view = value;
            else if (key == "--material")
                options.material = std::strtoul(value.c_str(), nullptr, 0);
            else
                throw std::runtime_error("unknown option " + key + " " + value);
        }

        PKPackage package = OpenPackage(in, littleEndian);
        const auto model = FindModel(package, modelName);
        const auto texture = FindTexture(package, textureName);
        if (view == "phone")
            options.view = RZModelPicture::PhoneMenu();
        else if (view == "board")
            options.view = RZModelPicture::FlatBoard(package, model);
        else
            options.view = RZModelPicture::DefaultView(package, model);
        RZModelPicture::Apply(package, model, texture, BUImage::Load(picturePath), options);

        const bool compress = out.size() > 4 && out.compare(out.size() - 4, 4, ".pkz") == 0;
        package.WriteToFile(out, compress || package.wasCompressed, package.ContainerOptions());
        std::printf("%s shows %s, stored in %s\n", modelName.c_str(), picturePath.c_str(), textureName.c_str());
        return 0;
    }
}
