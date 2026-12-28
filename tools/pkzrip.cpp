// Rips models out of packages into files that other programs can edit, and builds packages from them.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "../Resource/RZModelFiles.h"
#include "../Resource/ResourceHeader.h"

namespace
{
constexpr const char* kUsage =
    "pkzrip - models of Edge of Time as files\n"
    "\n"
    "  rip <in.pkz> <folder> --skeleton <name> <model>...\n"
    "      writes for each model a .glb, and a .chunk for each surface with its shader containers.\n"
    "      The textures become .dds. The folder has to be new or empty\n"
    "  build <folder> <out.pkz>\n"
    "      makes a package of the files. What nobody changed is as it was, byte for byte\n"
    "      --name <name>      of the package, else the name of the file\n"
    "      --id <number>      of the package, 0 to 4095\n"
    "\n"
    "Models and skeletons go by name or by CRC as 0x17CE8E22. pkzmodel lists the models of a package.\n";

PKPackage Open(const std::string& path)
{
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    PKPackage package;
    package.ReadFromMemoryAutoEndian({std::istreambuf_iterator<char>(file), {}});
    return package;
}

// A whole number in the word, and nothing else.
uint32_t Number(const std::string& word, uint32_t most, const std::string& what)
{
    const bool isHex = word.rfind("0x", 0) == 0;
    const std::string digits = isHex ? word.substr(2) : word;
    const char* known = isHex ? "0123456789abcdefABCDEF" : "0123456789";
    if (!digits.empty() && digits.size() <= 10 && digits.find_first_not_of(known) == std::string::npos)
    {
        const unsigned long long value = std::stoull(digits, nullptr, isHex ? 16 : 10);
        if (value <= most)
            return static_cast<uint32_t>(value);
    }
    throw std::runtime_error(what + " can not be " + word);
}

uint32_t Find(const PKPackage& package, uint32_t type, const std::string& text, const char* what)
{
    if (text.rfind("0x", 0) == 0)
        return Number(text, UINT32_MAX, std::string("the CRC of a ") + what);
    uint32_t crc = 0;
    package.ForEachChunk(
        [&](const CMChunk& chunk)
        {
            if (chunk.GetMaskedID() != GenSub_ResourceHeader)
                return;
            const CMChunkResourceHeader header(chunk);
            if (header.GetRawResourceType() == type && (header.GetName() == text || header.GetName() == text + "[Hi]"))
                crc = header.GetCRC();
        });
    if (!crc)
        throw std::runtime_error(std::string("the package has no ") + what + " " + text);
    return crc;
}

struct Words
{
    std::vector<std::string> plain;
    std::string skeleton, name;
    uint32_t id = 0;

    explicit Words(const std::vector<std::string>& words)
    {
        for (size_t i = 1; i < words.size(); ++i)
        {
            const auto next = [&]() -> const std::string&
            {
                if (++i >= words.size())
                    throw std::runtime_error("a word is missing after " + words[i - 1]);
                return words[i];
            };
            if (words[i] == "--skeleton")
                skeleton = next();
            else if (words[i] == "--name")
                name = next();
            else if (words[i] == "--id")
                id = Number(next(), 4095, "the number of a package goes from 0 to 4095, it");
            else if (words[i].rfind("--", 0) == 0)
                throw std::runtime_error("unknown option " + words[i]);
            else
                plain.push_back(words[i]);
        }
    }
};

void Print(const char* title, const std::vector<std::string>& lines)
{
    for (const std::string& line : lines)
        std::printf("%s%s\n", title, line.c_str());
}

int Rip(const Words& words)
{
    if (words.plain.size() < 3 || words.skeleton.empty())
        throw std::runtime_error("rip needs a package, a folder, --skeleton and at least one model");
    const PKPackage source = Open(words.plain[0]);
    std::vector<uint32_t> models;
    for (size_t i = 2; i < words.plain.size(); ++i)
        models.push_back(Find(source, kCMResourceType_Geometry, words.plain[i], "model"));
    const auto report = RZModelFiles::Rip(source, Find(source, kCMResourceType_Hierarchy, words.skeleton, "skeleton"),
                                          models, std::filesystem::u8path(words.plain[1]));
    Print("model    ", report.models);
    Print("texture  ", report.textures);
    Print("MISSING  ", report.missing);
    std::printf("%s: %zu models and %zu textures. They give the same back as in the package\n", words.plain[1].c_str(),
                report.models.size(), report.textures.size());
    return 0;
}

int Build(const Words& words)
{
    if (words.plain.size() != 2)
        throw std::runtime_error("build needs a folder and the package to make");
    const auto out = std::filesystem::u8path(words.plain[1]);
    RZModelFiles::Report report;
    const PKPackage package = RZModelFiles::Build(std::filesystem::u8path(words.plain[0]), words.id,
                                                  words.name.empty() ? out.stem().u8string() : words.name, &report);
    std::vector<uint8_t> bytes = package.Serialize();
    const size_t size = bytes.size();
    if (out.extension() == ".pkz")
        bytes = BUCompress::Compress(bytes, BUCompress::Options());
    std::ofstream file(out, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file.flush())
        throw std::runtime_error("cannot write " + words.plain[1]);
    Print("note     ", report.notes);
    Print("changed  ", report.changed);
    std::printf("%s: %zu models and %zu textures, %s. %zu bytes, %zu in the file\n", words.plain[1].c_str(),
                report.models.size(), report.textures.size(),
                report.changed.empty() ? "meshes and pictures as in the game" : "the others as in the game", size,
                bytes.size());
    return 0;
}

int Run(const std::vector<std::string>& words)
{
    try
    {
        if (!words.empty() && words[0] == "rip")
            return Rip(Words(words));
        if (!words.empty() && words[0] == "build")
            return Build(Words(words));
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "pkzrip: %s\n", error.what());
        return 1;
    }
    std::fputs(kUsage, stderr);
    return 2;
}
}

#ifdef _WIN32
int wmain(int argc, wchar_t** argv)
{
    std::vector<std::string> words;
    for (int i = 1; i < argc; ++i)
        words.push_back(std::filesystem::path(argv[i]).u8string());
    return Run(words);
}
#else
int main(int argc, char** argv) { return Run({argv + 1, argv + argc}); }
#endif
