#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "../BaseUtils/BUDecompress.h"
#include "../Package/PKPackage.h"

inline PKPackage Open(const std::string& path)
{
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    PKPackage package;
    package.ReadFromMemoryAutoEndian({std::istreambuf_iterator<char>(file), {}});
    return package;
}

inline const std::string& Next(const std::vector<std::string>& words, size_t& at)
{
    if (++at >= words.size())
        throw std::runtime_error("a word is missing after " + words[at - 1]);
    return words[at];
}

inline std::pair<size_t, size_t> WritePackage(const std::string& path, const PKPackage& package)
{
    std::vector<uint8_t> bytes = package.Serialize();
    const size_t size = bytes.size();
    const auto out = std::filesystem::u8path(path);
    if (out.extension() == ".pkz")
        bytes = BUCompress::Compress(bytes, BUCompress::Options());
    auto part = out;
    part += ".part";
    std::ofstream file(part, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    file.close();
    std::error_code error;
    if (file)
        std::filesystem::rename(part, out, error);
    if (!file || error)
    {
        std::filesystem::remove(part, error);
        throw std::runtime_error("cannot write " + path);
    }
    return {size, bytes.size()};
}
