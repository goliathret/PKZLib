#pragma once

#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// Reads the achievements that rexglue writes from an executable (achievements.toml) as rows of a string table.
namespace pkztool
{
    using StringRows = std::vector<std::pair<std::string, std::string>>;

    // The text between quotes, or the plain value.
    inline std::string TomlValue(const std::string& text)
    {
        if (text.empty() || text[0] != '"')
            return text.substr(0, text.find_first_of(" \t#"));
        std::string out;
        for (size_t i = 1; i < text.size() && text[i] != '"'; ++i)
        {
            if (text[i] == '\\' && i + 1 < text.size())
            {
                const char next = text[++i];
                out.push_back(next == 'n' ? '\n' : next == 't' ? '\t' : next);
            }
            else
                out.push_back(text[i]);
        }
        return out;
    }

    // <prefix><id>_NAME, _DESC, _LOCKED and _SCORE for each achievement.
    inline StringRows LoadAchievements(const std::string& path, const std::string& prefix)
    {
        std::ifstream file(path);
        if (!file)
            throw std::runtime_error("cannot open " + path);
        std::vector<std::map<std::string, std::string>> achievements;
        for (std::string line; std::getline(file, line);)
        {
            const size_t begin = line.find_first_not_of(" \t\r");
            if (begin == std::string::npos || line[begin] == '#')
                continue;
            line = line.substr(begin, line.find_last_not_of(" \t\r") + 1 - begin);
            if (line[0] == '[')
            {
                achievements.emplace_back();
                if (line != "[[achievements]]")
                    throw std::runtime_error(path + ": unknown table " + line);
                continue;
            }
            const size_t equals = line.find('=');
            if (equals == std::string::npos || achievements.empty())
                continue;
            const size_t keyEnd = line.find_last_not_of(" \t", equals - 1);
            const size_t value = line.find_first_not_of(" \t", equals + 1);
            if (value != std::string::npos)
                achievements.back()[line.substr(0, keyEnd + 1)] = TomlValue(line.substr(value));
        }
        if (achievements.empty())
            throw std::runtime_error("no achievements in " + path);
        StringRows rows;
        for (auto& one : achievements)
        {
            const std::string name = prefix + one["id"];
            for (const auto& [suffix, key] : { std::pair("_NAME", "label"), std::pair("_DESC", "description"),
                                               std::pair("_LOCKED", "unachieved_description") })
                if (!one[key].empty())
                    rows.emplace_back(name + suffix, one[key]);
            if (!one["gamerscore"].empty())
                rows.emplace_back(name + "_SCORE", one["gamerscore"] + " G");
        }
        return rows;
    }
}
