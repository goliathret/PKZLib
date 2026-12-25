#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../BaseUtils/BUImage.h"
#include "../Package/PKPackage.h"
#include "../Resource/RZFont.h"
#include "../Resource/RZStringTable.h"
#include "../Resource/RZTextStyle.h"
#include "../Resource/RZTexture.h"
#include "pkztool_achievements.h"

// What the manifests of `pkztool make` take in: rows of text, other packages and pictures.
namespace pkztool
{
    // ---- Text ----

    inline StringRows LoadRows(const std::string& path)
    {
        std::ifstream list(path);
        if (!list)
            throw std::runtime_error("cannot open " + path);
        StringRows rows;
        std::string line;
        while (std::getline(list, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            const size_t tab = line.find('\t');
            if (tab == std::string::npos)
                throw std::runtime_error(path + ": expected NAME<TAB>text: " + line);
            rows.emplace_back(line.substr(0, tab), line.substr(tab + 1));
        }
        return rows;
    }

    // The rows of the first language in their order, with the text of a translation where it has one. Windows find a
    // string by its place, so the tables of all languages need the same rows.
    inline StringRows Translate(StringRows rows, const std::string& path)
    {
        std::map<std::string, std::string> own;
        for (auto& [name, text] : LoadRows(path))
            own[name] = text;
        for (auto& [name, text] : rows)
        {
            const auto found = own.find(name);
            if (found == own.end())
                continue;
            text = found->second;
            own.erase(found);
        }
        if (!own.empty())
            throw std::runtime_error(path + " has " + own.begin()->first + ", which the first language does not");
        return rows;
    }

    inline RZStringTable MakeTable(const StringRows& rows, const std::string& tableName, uint32_t languageMask)
    {
        RZStringTable table;
        table.name = tableName;
        table.languageMask = languageMask;
        for (const auto& [name, text] : rows)
            table.Add(name, RZStringTable::FromUtf8(text));
        return table;
    }

    // ---- Other packages ----

    // The packages that a manifest copies from, each read only once.
    class SourcePackages
    {
    public:
        explicit SourcePackages(bool littleEndian) : littleEndian_(littleEndian) {}

        RZTexture GetTexture(const std::string& path, const std::string& name)
        {
            const PKPackage& package = Get(path);
            for (const CMChunkResourceHeader& h : RZTexture::Headers(package))
                if (h.GetName() == name)
                    return RZTexture::Load(package, h);
            throw std::runtime_error("no texture named " + name + " in " + path);
        }

        RZTexture CopyTexture(const std::string& path, const std::string& name, const std::string& newName)
        {
            RZTexture texture = GetTexture(path, name);
            texture.name = newName;
            texture.nameCRC = BUCRC().Generate(newName);
            return texture;
        }

        BUImage::Image GetPicture(const std::string& path, const std::string& name)
        {
            const RZTexture texture = GetTexture(path, name);
            BUImage::Image image;
            image.width = texture.desc.width;
            image.height = texture.desc.height;
            image.rgba = texture.DecodeLevel0();
            return image;
        }

        RZTextStyle CopyTextStyle(const std::string& path, const std::string& name, const std::string& newName)
        {
            for (const RZTextStyle& s : RZTextStyle::All(Get(path)))
                if (s.name == name)
                    return s.Renamed(newName);
            throw std::runtime_error("no text style named " + name + " in " + path);
        }

        RZFont CopyFont(const std::string& path, const std::string& name, const std::string& newName,
                        const std::string& atlas)
        {
            for (const RZFont& f : RZFont::All(Get(path)))
            {
                if (f.name != name)
                    continue;
                const RZFont copy = f.Renamed(newName);
                return atlas.empty() ? copy : copy.WithAtlas(atlas);
            }
            throw std::runtime_error("no font named " + name + " in " + path);
        }

    private:
        const PKPackage& Get(const std::string& path)
        {
            std::unique_ptr<PKPackage>& package = packages_[path];
            if (!package)
            {
                auto loaded = std::make_unique<PKPackage>();
                loaded->isLittleEndian = littleEndian_;
                loaded->ReadFromFile(path);
                package = std::move(loaded);
            }
            return *package;
        }

        bool littleEndian_;
        std::map<std::string, std::unique_ptr<PKPackage>> packages_;
    };

    // ---- Pictures ----

    // What can follow a texture made from pictures: dxt1 or dxt5 (else plain RGBA), mips=N, size=WxH, linear for data
    // such as shine, normal for a usual normal map, bump=X for its strength.
    struct PictureOptions
    {
        uint32_t fourCC = 0;
        uint32_t levels = 1;
        uint32_t width = 0, height = 0;
        RZTexture::DdsColor color = RZTexture::DdsColor::Gamma;
        float scale = 1.0f;

        // False when the word is not for a picture.
        bool Read(const std::string& word)
        {
            if (word == "dxt1")
                fourCC = BUDds::kDXT1;
            else if (word == "dxt5")
                fourCC = BUDds::kDXT5;
            else if (word == "linear")
                color = RZTexture::DdsColor::Linear;
            else if (word == "normal")
                color = RZTexture::DdsColor::NormalMap;
            else if (word.rfind("mips=", 0) == 0)
                levels = uint32_t(std::strtoul(word.c_str() + 5, nullptr, 0));
            else if (word.rfind("bump=", 0) == 0)
                scale = std::strtof(word.c_str() + 5, nullptr);
            else if (word.rfind("size=", 0) == 0)
                return std::sscanf(word.c_str() + 5, "%ux%u", &width, &height) == 2 && width && height;
            else
                return false;
            return true;
        }
    };

    // Usual normal maps have X in red and Y in green. The game reads X from alpha.
    inline BUImage::Image NormalForGame(BUImage::Image image)
    {
        for (size_t i = 0; i < image.rgba.size(); i += 4)
        {
            image.rgba[i + 3] = image.rgba[i];
            image.rgba[i] = 255;
            image.rgba[i + 2] = 0;
        }
        return image;
    }

    inline RZTexture TextureFromPicture(const std::string& name, BUImage::Image image, const PictureOptions& options)
    {
        using Color = RZTexture::DdsColor;
        if (options.width)
            image = BUImage::Resize(image, options.width, options.height,
                                    options.color == Color::Gamma ? BUImage::Alpha::Coverage : BUImage::Alpha::Data);
        if (options.color == Color::NormalMap)
            return RZTexture::FromImage(name, NormalForGame(std::move(image)), BUDds::kDXT5, options.levels,
                                        options.color, options.scale);
        if (options.fourCC)
            return RZTexture::FromImage(name, image, options.fourCC, options.levels, options.color, options.scale);
        if (options.levels != 1 || options.color != Color::Gamma)
            throw std::runtime_error(name + " needs dxt1 or dxt5 for its options");
        return RZTexture::FromRGBA8(name, image.rgba.data(), image.width, image.height);
    }

    // 1.png, 2.png and so on in cells. Without a cell size all have to be as large as the first one. `last` goes into
    // the last cell, then pictures may be missing before it.
    inline BUImage::Image BuildAtlas(const std::string& dir, uint32_t columns, uint32_t slots, uint32_t cell,
                                     const std::string& last)
    {
        if (!columns || !slots)
            throw std::runtime_error("atlas needs a column count and at least one slot");
        const bool isScaled = cell != 0;
        BUImage::Image sheet;
        uint32_t pictures = 0;
        for (uint32_t slot = 0; slot < slots; ++slot)
        {
            const bool isLast = !last.empty() && slot + 1 == slots;
            const std::string path = isLast ? last : dir + "/" + std::to_string(slot + 1) + ".png";
            if (!last.empty() && !isLast && !std::ifstream(path, std::ios::binary))
                continue;
            BUImage::Image image = BUImage::Load(path);
            if (!cell)
                cell = image.width;
            if (isScaled)
                image = BUImage::Resize(image, cell, cell);
            else if (image.width != cell || image.height != cell)
                throw std::runtime_error("atlas: " + path + " is not square or not as large as the first one");
            if (sheet.rgba.empty())
                sheet = BUImage::New(cell * columns, cell * ((slots + columns - 1) / columns));
            BUImage::Paste(sheet, image, (slot % columns) * cell, (slot / columns) * cell);
            pictures += !isLast;
        }
        if (!pictures)
            throw std::runtime_error("atlas: no pictures in " + dir);
        return sheet;
    }

    // A key for a prompt to hammer on it, above in its normal state and below pressed. Both stand on the same line and
    // have the same scale.
    inline BUImage::Image BuildKeyStates(const std::string& raisedPath, const std::string& pressedPath, uint32_t width,
                                         uint32_t height, uint32_t top, uint32_t foot)
    {
        if (foot <= top || foot > height)
            throw std::runtime_error("the foot of a key lies between its top and its height");
        const BUImage::Image states[2] = { BUImage::Load(raisedPath), BUImage::Load(pressedPath) };
        const double scale = double(foot - top) / states[0].height;
        BUImage::Image sheet = BUImage::New(width, height * 2);
        for (uint32_t i = 0; i < 2; ++i)
        {
            const uint32_t w = uint32_t(std::lround(states[i].width * scale));
            const uint32_t h = uint32_t(std::lround(states[i].height * scale));
            if (w > width || h > foot)
                throw std::runtime_error("the key is too large for its cell");
            BUImage::Paste(sheet, BUImage::Resize(states[i], w, h), (width - w) / 2, i * height + foot - h);
        }
        return sheet;
    }
}
