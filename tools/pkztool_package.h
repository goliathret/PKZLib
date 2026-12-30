#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "../Package/PKPackage.h"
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

    inline std::optional<CMChunkResourceHeader> FindTextureHeader(const PKPackage& package, const std::string& name)
    {
        for (const CMChunkResourceHeader& header : RZTexture::Headers(package))
            if (header.GetName() == name)
                return header;
        return std::nullopt;
    }

    inline bool HasExtension(const std::string& path, const std::string& extension)
    {
        return path.size() > extension.size() &&
               path.compare(path.size() - extension.size(), extension.size(), extension) == 0;
    }

    inline std::vector<std::string> Split(const std::string& line)
    {
        std::vector<std::string> out;
        std::istringstream words(line);
        for (std::string word; words >> word;)
            out.push_back(word);
        return out;
    }

    inline uint32_t ParseUint(const std::string& text)
    {
        return uint32_t(std::strtoul(text.c_str(), nullptr, 0));
    }

    inline bool ReadOption(const std::string& word, const std::string& key, std::string& value)
    {
        if (word.rfind(key, 0) != 0)
            return false;
        value = word.substr(key.size());
        return true;
    }

    inline std::string ToLower(std::string text)
    {
        for (char& c : text)
            c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return text;
    }
}
