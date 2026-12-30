#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "../Resource/RZModelFiles.h"
#include "../Resource/RZModelFit.h"
#include "../Resource/detail/GltfFile.h"
#include "model_tool.h"

namespace
{
constexpr const char* kUsage =
    "pkzrip - models of Edge of Time as files\n"
    "\n"
    "  rip <in.pkz> <folder> --skeleton <name> <model>...\n"
    "      writes for each model a .glb, and a .chunk for each surface with its shader containers.\n"
    "      The textures become .dds. Files that are there already stay as they are\n"
    "  build <folder> <out.pkz>\n"
    "      makes a package of the files. What nobody changed is as it was, byte for byte\n"
    "      --name <name>      of the package, else the name of the file\n"
    "      --id <number>      of the package, 0 to 4095\n"
    "  fit <in.pkz> <model> <new.glb> <out.pkz>\n"
    "      puts another character on a model. Its pose, size, bones, surfaces and textures are made to fit\n"
    "      --skeleton <name>  of the model, else the one in the package that fits it best\n"
    "      --vertices <most>  that the model may have, 24000 if not given\n"
    "      --texture <size>   256 to 4096, 2048 if not given\n"
    "      --glb <file>       also writes the model as it is after that, to change it by hand\n"
    "\n"
    "Models and skeletons go by name or by CRC as 0x17CE8E22. pkzmodel lists the models of a package.\n";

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

struct Words
{
    std::vector<std::string> plain;
    std::string name, glb;
    uint32_t id = 0;
    RZModelFit::Options fit;

    Words(const std::vector<std::string>& words, const std::vector<std::string>& options)
    {
        for (size_t i = 1; i < words.size(); ++i)
        {
            const std::string& word = words[i];
            if (word.rfind("--", 0) != 0)
                plain.push_back(word);
            else if (std::find(options.begin(), options.end(), word) == options.end())
                throw std::runtime_error("unknown option " + word);
            else if (word == "--skeleton")
                fit.skeleton = Next(words, i);
            else if (word == "--name")
                name = Next(words, i);
            else if (word == "--id")
                id = Number(Next(words, i), 4095, "the number of a package goes from 0 to 4095, it");
            else if (word == "--vertices")
                fit.maxVertices = Number(Next(words, i), 1000000, "the count of vertices");
            else if (word == "--texture")
                fit.textureSize = Number(Next(words, i), UINT32_MAX, "the size of the textures");
            else if (word == "--glb")
                glb = Next(words, i);
        }
    }
};

bool IsSameFile(const std::string& a, const std::string& b)
{
    std::error_code error;
    const auto first = std::filesystem::u8path(a), second = std::filesystem::u8path(b);
    return std::filesystem::equivalent(first, second, error) ||
           std::filesystem::weakly_canonical(first, error) == std::filesystem::weakly_canonical(second, error);
}

void Print(const char* title, const std::vector<std::string>& lines)
{
    for (const std::string& line : lines)
        std::printf("%s%s\n", title, line.c_str());
}

int Rip(const Words& words)
{
    if (words.plain.size() < 3 || words.fit.skeleton.empty())
        throw std::runtime_error("rip needs a package, a folder, --skeleton and at least one model");
    const auto report =
        RZModelFiles::Rip(Open(words.plain[0]), words.fit.skeleton, {words.plain.begin() + 2, words.plain.end()},
                          std::filesystem::u8path(words.plain[1]));
    Print("model    ", report.models);
    Print("texture  ", report.textures);
    Print("MISSING  ", report.missing);
    std::printf("%s: %zu models and %zu textures\n", words.plain[1].c_str(), report.models.size(),
                report.textures.size());
    return 0;
}

int Build(const Words& words)
{
    if (words.plain.size() != 2)
        throw std::runtime_error("build needs a folder and the package to make");
    const std::string name = std::filesystem::u8path(words.plain[1]).stem().u8string();
    RZModelFiles::Report report;
    const PKPackage package = RZModelFiles::Build(std::filesystem::u8path(words.plain[0]), words.id,
                                                  words.name.empty() ? name : words.name, &report);
    const auto [size, fileSize] = WritePackage(words.plain[1], package);
    Print("note     ", report.notes);
    Print("changed  ", report.changed);
    std::printf("%s: %zu models and %zu textures, %s. %zu bytes, %zu in the file\n", words.plain[1].c_str(),
                report.models.size(), report.textures.size(),
                report.changed.empty() ? "meshes and pictures as in the game" : "the others as in the game", size,
                fileSize);
    return 0;
}

int Fit(const Words& words)
{
    if (words.plain.size() != 4)
        throw std::runtime_error("fit needs a package, a model in it, a .glb and the package to make");
    for (const std::string& path : {words.plain[0], words.plain[2], words.plain[3]})
        if (!words.glb.empty() && IsSameFile(words.glb, path))
            throw std::runtime_error("--glb would write over " + path);
    if (IsSameFile(words.plain[2], words.plain[3]))
        throw std::runtime_error("the package would write over " + words.plain[2]);
    PKPackage package = Open(words.plain[0]);
    const auto report = RZModelFit::Apply(package, words.plain[1], pkzlib::gltf::ReadFile(words.plain[2]),
                                          words.plain[2], words.fit);
    const auto [size, fileSize] = WritePackage(words.plain[3], package);
    if (!words.glb.empty())
        pkzlib::gltf::WriteFile(words.glb, report.glb.data(), report.glb.size());
    Print("note     ", report.notes);
    Print("texture  ", report.textures);
    std::printf("skeleton %s\n", report.skeleton.c_str());
    std::printf("%s: %zu of %zu vertices, %zu of %zu triangles. %zu bytes, %zu in the file\n", words.plain[3].c_str(),
                report.vertices, report.sourceVertices, report.triangles, report.sourceTriangles, size, fileSize);
    return 0;
}

int Run(const std::vector<std::string>& words)
{
    try
    {
        if (!words.empty() && words[0] == "rip")
            return Rip(Words(words, {"--skeleton"}));
        if (!words.empty() && words[0] == "build")
            return Build(Words(words, {"--name", "--id"}));
        if (!words.empty() && words[0] == "fit")
            return Fit(Words(words, {"--skeleton", "--vertices", "--texture", "--glb"}));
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
