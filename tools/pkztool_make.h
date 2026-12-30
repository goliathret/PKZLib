#pragma once

#include <array>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <optional>
#include <string>
#include <vector>

#include "../Package/PKPackageBuilder.h"
#include "../Resource/RZStringTable.h"
#include "../Resource/RZTexture.h"
#include "pkztool_buttons.h"
#include "pkztool_package.h"
#include "pkztool_sources.h"
#include "pkztool_suits.h"

namespace pkztool
{
    inline std::string DirOf(const std::string& path)
    {
        const size_t slash = path.find_last_of("/\\");
        return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
    }

    inline bool IsAbsolute(const std::string& p)
    {
        return !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':'));
    }

    inline bool FileExists(const std::string& p)
    {
        std::ifstream f(p, std::ios::binary);
        return f.good();
    }

    inline std::string SwapPackageExtension(const std::string& p)
    {
        const size_t dot = p.rfind('.');
        if (dot == std::string::npos)
            return std::string();
        const std::string ext = p.substr(dot);
        if (ext == ".pak" || ext == ".PAK")
            return p.substr(0, dot) + ".pkz";
        if (ext == ".pkz" || ext == ".PKZ")
            return p.substr(0, dot) + ".pak";
        return std::string();
    }

    inline std::string Resolve(const std::string& p, const std::string& manifestDir, const std::string& paksDir)
    {
        if (IsAbsolute(p))
            return p;
        const std::string sibling = SwapPackageExtension(p);
        for (const std::string& name : { p, sibling })
        {
            if (name.empty())
                continue;
            if (FileExists(manifestDir + name))
                return manifestDir + name;
            if (!paksDir.empty() && FileExists(paksDir + name))
                return paksDir + name;
        }
        return manifestDir + p;
    }

    inline std::string Unescape(const std::string& text)
    {
        std::string out;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\\' && i + 1 < text.size())
            {
                const char n = text[++i];
                out.push_back(n == 'n' ? '\n' : n == 't' ? '\t' : n == 'r' ? '\r' : n);
            }
            else
                out.push_back(text[i]);
        }
        return out;
    }

    inline RZStringTable LoadTranslation(const std::string& path, const std::string& tableName, uint32_t salt, uint32_t languageMask)
    {
        RZStringTable table;
        table.name = tableName;
        table.languageMask = languageMask;
        std::ifstream list(path);
        if (!list)
            throw std::runtime_error("cannot open " + path);
        std::string line;
        while (std::getline(list, line))
        {
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            if (line.empty() || line[0] == '#')
                continue;
            std::vector<std::string> cols;
            size_t from = 0;
            for (int i = 0; i < 8; ++i)
            {
                const size_t tab = line.find('\t', from);
                if (tab == std::string::npos)
                    break;
                cols.push_back(line.substr(from, tab - from));
                from = tab + 1;
            }
            if (cols.size() != 8)
                throw std::runtime_error("expected 9 tab-separated columns: " + line);
            const uint32_t crc = static_cast<uint32_t>(std::strtoul(cols[5].c_str(), nullptr, 16)) ^ salt;
            const uint32_t sub = static_cast<uint32_t>(std::strtoul(cols[4].c_str(), nullptr, 10));
            RZStringTable::SubString s;
            s.text = RZStringTable::FromUtf8(Unescape(line.substr(from)));
            s.startTime = static_cast<float>(std::atof(cols[6].c_str()));
            s.endTime = static_cast<float>(std::atof(cols[7].c_str()));
            if (table.entries.empty() || crc != table.entries.back().nameCRC || sub == 0)
                table.entries.emplace_back().nameCRC = crc;
            table.entries.back().subs.push_back(std::move(s));
        }
        return table;
    }

    inline bool ParseFloats(const std::string& v, float* out, size_t n)
    {
        std::istringstream is(v);
        for (size_t i = 0; i < n; ++i)
        {
            char comma;
            if (!(is >> out[i])) return false;
            if (i + 1 < n && !(is >> comma)) return false;
        }
        return true;
    }

    inline uint32_t ParseCRC(const std::string& v)
    {
        if (v.size() > 2 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X'))
            return static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 16));
        return BUCRC().Generate(v);
    }

    inline RZHudWindow ParseWindow(const std::vector<std::string>& t, const std::string& where)
    {
        uint32_t type = 0, prio = 1, flags = 0, textFlags = 0, alignH = 0, alignV = 0;
        uint32_t parent = UINT32_MAX, texture = 0, string = UINT32_MAX;
        float rect[4] = { 0, 0, 1, 1 };
        std::optional<std::array<float, 4>> wide;
        std::optional<uint32_t> style;
        for (size_t i = 2; i < t.size(); ++i)
        {
            const size_t eq = t[i].find('=');
            if (eq == std::string::npos) throw std::runtime_error(where + "expected key=value: " + t[i]);
            const std::string k = t[i].substr(0, eq), v = t[i].substr(eq + 1);
            if (k == "type") type = ParseUint(v);
            else if (k == "prio") prio = ParseUint(v);
            else if (k == "flags") flags = ParseUint(v);
            else if (k == "textflags") textFlags = ParseUint(v);
            else if (k == "parent") parent = ParseCRC(v);
            else if (k == "texture") texture = ParseCRC(v);
            else if (k == "style") style = ParseCRC(v);
            else if (k == "string") string = ParseCRC(v);
            else if (k == "rect") { if (!ParseFloats(v, rect, 4)) throw std::runtime_error(where + "bad rect"); }
            else if (k == "wide") { if (!ParseFloats(v, wide.emplace().data(), 4)) throw std::runtime_error(where + "bad wide rect"); }
            else if (k == "align") { float a[2]; if (!ParseFloats(v, a, 2)) throw std::runtime_error(where + "bad align"); alignH = uint32_t(a[0]); alignV = uint32_t(a[1]); }
            else throw std::runtime_error(where + "unknown window key: " + k);
        }
        RZHudWindow w = RZHudWindow::Make(t[1], type, parent, prio, rect, wide ? wide->data() : nullptr, flags);
        if (texture) w.SetTexture(texture);
        if (style) w.SetText(*style, string, textFlags, alignH, alignV);
        return w;
    }

    inline PictureOptions ReadPictureOptions(const std::vector<std::string>& t, size_t from, const std::string& where)
    {
        PictureOptions options;
        for (size_t i = from; i < t.size(); ++i)
            if (!options.Read(t[i]))
                throw std::runtime_error(where + "unknown texture option " + t[i]);
        return options;
    }

    inline void AddWindowGrid(PKPackageBuilder& b, const std::vector<std::string>& t, const std::string& where)
    {
        const uint32_t columns = ParseUint(t[2]);
        const uint32_t count = ParseUint(t[3]);
        float step[2] = { 0, 0 };
        std::string value;
        std::vector<std::string> shared{ t[0], t[1] };
        for (size_t i = 4; i < t.size(); ++i)
            if (!ReadOption(t[i], "step=", value))
                shared.push_back(t[i]);
            else if (!ParseFloats(value, step, 2))
                throw std::runtime_error(where + "bad step");
        if (!columns || !count)
            throw std::runtime_error(where + "windowgrid needs a column count and a cell count");
        for (uint32_t cell = 0; cell < count; ++cell)
        {
            std::vector<std::string> one = shared;
            char suffix[8];
            std::snprintf(suffix, sizeof(suffix), "%02u", cell);
            one[1] = t[1] + suffix;
            RZHudWindow w = ParseWindow(one, where);
            w.Offset(step[0] * static_cast<float>(cell % columns), step[1] * static_cast<float>(cell / columns));
            b.windows.push_back(std::move(w));
        }
    }

    inline void PrintPackage(const std::string& outPath, const PKPackageBuilder& b, uint64_t size, bool compress)
    {
        std::printf("%s: package %u (0x%X) \"%s\"%s\n", outPath.c_str(), b.packageId, b.packageId, b.packageName.c_str(),
                    compress ? ", compressed container" : "");
        for (const RZStringTable& s : b.stringTables)
            std::printf("  strings   %-40s %zu entries, languages 0x%02X, handles 0x%08X + id\n", s.name.c_str(), s.entries.size(),
                        s.languageMask, b.packageId << 20);
        for (const RZTexture& t : b.textures)
            std::printf("  texture   %-40s crc %08X %ux%u %s, %zu bytes\n", t.name.c_str(), t.nameCRC, t.desc.width, t.desc.height,
                        t.desc.Format().Name(), t.gpuData.size());
        for (const RZFont& f : b.fonts)
            std::printf("  font      %-40s crc %08X %zu glyphs, atlas %08X\n", f.name.c_str(), f.nameCRC,
                        f.glyphs.size(), f.textureCRC);
        for (const RZTextStyle& s : b.textStyles)
            std::printf("  textstyle %-40s crc %08X font %08X\n", s.name.c_str(), s.nameCRC, s.fontCRC);
        for (const RZHudWindow& w : b.windows)
            std::printf("  window    %-40s crc %08X type %u\n", w.name.c_str(), w.nameCRC,
                        w.layouts.empty() ? 0u : w.layouts[0].header.type);
        std::printf("  %llu bytes raw\n", static_cast<unsigned long long>(size));
    }

    inline int Make(const std::string& manifestPath, const std::string& outPath, const std::string& paksDirIn, bool littleEndian)
    {
        std::ifstream mf(manifestPath);
        if (!mf)
            throw std::runtime_error("cannot open " + manifestPath);
        const std::string dir = DirOf(manifestPath);
        std::string paksDir = paksDirIn;
        if (!paksDir.empty() && paksDir.back() != '/' && paksDir.back() != '\\')
            paksDir += '/';

        PKPackageBuilder b;
        b.isLittleEndian = littleEndian;
        bool compress = false;
        struct StringFile
        {
            std::string path;
            std::string table;
            uint32_t languageMask;
            size_t tableIndex;
            std::string base, achievements, prefix;
        };
        std::vector<StringFile> stringFiles;
        SourcePackages sources(littleEndian);
        std::optional<SuitShine> shine;
        const auto find = [&](const std::string& path) { return Resolve(path, dir, paksDir); };
        std::string line, value;
        int lineNo = 0;
        while (std::getline(mf, line))
        {
            ++lineNo;
            if (!line.empty() && line.back() == '\r')
                line.pop_back();
            line = line.substr(0, line.find('#'));
            const std::vector<std::string> t = Split(line);
            if (t.empty())
                continue;
            const std::string where = manifestPath + ":" + std::to_string(lineNo) + ": ";
            if (t[0] == "package" && t.size() >= 3)
            {
                b.packageId = ParseUint(t[1]);
                b.packageName = t[2];
            }
            else if (t[0] == "languages" && t.size() >= 2)
            {
                b.languages.clear();
                for (size_t i = 1; i < t.size(); ++i)
                    b.languages.push_back(ParseUint(t[i]));
            }
            else if (t[0] == "strings" && t.size() >= 2)
            {
                StringFile file{ find(t[1]), {}, 0x1F, b.stringTables.size(), {}, {}, {} };
                for (size_t i = 2; i < t.size(); ++i)
                {
                    if (ReadOption(t[i], "lang=", value))
                        file.languageMask = ParseUint(value);
                    else if (ReadOption(t[i], "base=", value))
                        file.base = find(value);
                    else if (ReadOption(t[i], "achievements=", value))
                        file.achievements = find(value);
                    else if (!ReadOption(t[i], "prefix=", file.prefix))
                        file.table = t[i];
                }
                b.stringTables.emplace_back();
                stringFiles.push_back(std::move(file));
            }
            else if (t[0] == "translation" && t.size() >= 2)
            {
                uint32_t salt = 0;
                uint32_t languageMask = 0x1;
                std::string table = "Translation";
                for (size_t i = 2; i < t.size(); ++i)
                {
                    if (ReadOption(t[i], "salt=", value))
                        salt = ParseUint(value);
                    else if (ReadOption(t[i], "lang=", value))
                        languageMask = ParseUint(value);
                    else
                        table = t[i];
                }
                b.stringTables.push_back(LoadTranslation(find(t[1]), table, salt, languageMask));
            }
            else if (t[0] == "texture" && t.size() >= 5 && t[2] == "from")
            {
                std::string name = t[4];
                for (size_t i = 5; i < t.size(); ++i)
                    name += ' ' + t[i];
                b.textures.push_back(sources.CopyTexture(find(t[3]), name, t[1]));
            }
            else if (t[0] == "texture" && t.size() >= 4 && t[2] == "dds")
            {
                std::ifstream f(find(t[3]), std::ios::binary);
                if (!f)
                    throw std::runtime_error(where + "cannot open " + t[3]);
                const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
                bool baseLevelOnly = false;
                RZTexture::DdsColor color = RZTexture::DdsColor::Gamma;
                float scale = 1.0f;
                for (size_t i = 4; i < t.size(); ++i)
                {
                    if (t[i] == "nomips")
                        baseLevelOnly = true;
                    else if (t[i] == "linear")
                        color = RZTexture::DdsColor::Linear;
                    else if (t[i] == "normal")
                        color = RZTexture::DdsColor::NormalMap;
                    else if (ReadOption(t[i], "bump=", value))
                        scale = std::strtof(value.c_str(), nullptr);
                    else
                        throw std::runtime_error(where + "unknown texture option " + t[i]);
                }
                b.textures.push_back(RZTexture::FromDds(t[1], bytes, baseLevelOnly, color, scale));
            }
            else if (t[0] == "texture" && t.size() >= 4)
            {
                const std::string& source = t[2];
                const size_t words = source == "png" ? 4 : source == "atlas" || source == "dimred" ? 6 : source == "key" ? 9 : 0;
                if (!words || t.size() < words)
                    throw std::runtime_error(where + "unknown texture source: " + line);
                PictureOptions options;
                uint32_t cell = 0;
                std::string last;
                float gain = 1.0f;
                for (size_t i = words; i < t.size(); ++i)
                {
                    if (source == "atlas" && ReadOption(t[i], "cell=", value))
                        cell = ParseUint(value);
                    else if (source == "atlas" && ReadOption(t[i], "last=", value))
                        last = find(value);
                    else if (source == "dimred" && ReadOption(t[i], "gain=", value))
                        gain = std::strtof(value.c_str(), nullptr);
                    else if (!options.Read(t[i]))
                        throw std::runtime_error(where + "unknown texture option " + t[i]);
                }
                BUImage::Image image;
                if (source == "png")
                    image = BUImage::Load(find(t[3]));
                else if (source == "atlas")
                    image = BuildAtlas(find(t[5]), ParseUint(t[3]), ParseUint(t[4]), cell, last);
                else if (source == "key")
                    image = BuildKeyStates(find(t[3]), find(t[4]), ParseUint(t[5]), ParseUint(t[6]), ParseUint(t[7]), ParseUint(t[8]));
                else
                    image = DimRed(sources.GetPicture(find(t[3]), t[4]), BUImage::Load(find(t[5])), gain);
                b.textures.push_back(TextureFromPicture(t[1], std::move(image), options));
            }
            else if (t[0] == "buttons" && t.size() >= 6)
            {
                const PictureOptions options = ReadPictureOptions(t, 6, where);
                ButtonSheet sheet = ButtonSheetBuilder(find(t[5])).Build(find(t[4]));
                StringRows rows;
                for (const std::string& row : sheet.rows)
                {
                    char place[16];
                    std::snprintf(place, sizeof(place), "%04u", unsigned(rows.size()));
                    rows.emplace_back(t[3] + place, row);
                }
                b.textures.push_back(TextureFromPicture(t[1], std::move(sheet.image), options));
                b.stringTables.push_back(MakeTable(rows, t[2], 0x1F));
            }
            else if (t[0] == "shine" && t.size() >= 3)
            {
                shine.emplace();
                for (size_t i = 2; i < t.size(); ++i)
                    shine->Learn(sources.GetPicture(find(t[1]), t[i] + "_D[Hi]"),
                                 sources.GetPicture(find(t[1]), t[i] + "_S[Hi]"));
                shine->Finish();
            }
            else if (t[0] == "suit" && t.size() >= 6)
            {
                if (!shine)
                    throw std::runtime_error(where + "a suit needs a shine line before it");
                const PictureOptions options = ReadPictureOptions(t, 6, where);
                const BUImage::Image oldDiffuse = sources.GetPicture(find(t[2]), t[3] + "_D[Hi]");
                const BUImage::Image oldNormal = sources.GetPicture(find(t[2]), t[3] + "_N[Hi]");
                const BUImage::Image oldSpecular = sources.GetPicture(find(t[2]), t[3] + "_S[Hi]");
                BUImage::Image diffuse = BUImage::Load(find(t[4]));
                BUImage::Image normal = SwizzleNormalMap(BUImage::Load(find(t[5])));
                BUImage::Image specular = shine->Make(diffuse, oldDiffuse, oldSpecular);
                const SuitEar ear(oldDiffuse);
                ear.CopyEar(diffuse, oldDiffuse);
                ear.CopyEar(normal, oldNormal);
                ear.CopyEar(specular, oldSpecular);
                using Color = RZTexture::DdsColor;
                b.textures.push_back(RZTexture::FromImage(t[1] + "_D", diffuse, BUDds::kDXT1, options.levels));
                b.textures.push_back(RZTexture::FromImage(t[1] + "_N", normal, BUDds::kDXT5, options.levels,
                                                          Color::NormalMap, options.scale));
                b.textures.push_back(
                    RZTexture::FromImage(t[1] + "_S", specular, BUDds::kDXT1, options.levels, Color::Linear));
            }
            else if (t[0] == "font" && t.size() >= 5 && t[2] == "from")
            {
                std::string atlas;
                for (size_t i = 5; i < t.size(); ++i)
                    ReadOption(t[i], "atlas=", atlas);
                b.fonts.push_back(sources.CopyFont(find(t[3]), t[4], t[1], atlas));
            }
            else if (t[0] == "textstyle" && t.size() >= 5 && t[2] == "from")
                b.textStyles.push_back(sources.CopyTextStyle(find(t[3]), t[4], t[1]));
            else if (t[0] == "window" && t.size() >= 2)
                b.windows.push_back(ParseWindow(t, where));
            else if (t[0] == "windowgrid" && t.size() >= 4)
                AddWindowGrid(b, t, where);
            else if (t[0] == "compress" && t.size() >= 2)
                compress = (t[1] == "true" || t[1] == "1" || t[1] == "yes");
            else
                throw std::runtime_error(where + "unknown directive: " + line);
        }
        if (!b.packageId || b.packageName.empty())
            throw std::runtime_error("manifest needs a `package <id> <name>` line");
        for (const StringFile& file : stringFiles)
        {
            StringRows rows;
            if (!file.achievements.empty())
                rows = LoadAchievements(file.achievements, file.prefix);
            const StringRows own = file.base.empty() ? LoadRows(file.path) : Translate(LoadRows(file.base), file.path);
            rows.insert(rows.end(), own.begin(), own.end());
            b.stringTables[file.tableIndex] =
                MakeTable(rows, file.table.empty() ? b.packageName : file.table, file.languageMask);
        }

        const PKPackage pkg = b.Build();
        pkg.WriteToFile(outPath, compress);
        PrintPackage(outPath, b, pkg.GetPackageSize(), compress);
        return 0;
    }
}
