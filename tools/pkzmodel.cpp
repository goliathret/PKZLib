// Takes models out of packages and makes packages for mods of them.
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "../BaseUtils/BUCRC.h"
#include "../Resource/RZModelCopy.h"

namespace
{
constexpr const char* kUsage =
    "pkzmodel - models of Edge of Time\n"
    "\n"
    "  list <in.pkz> [filter]                          the models of a package\n"
    "  copy <in.pkz> <model> --as <name> <out.pkz>     makes a package with the model under a new name\n"
    "      --parent <pkz>     is loaded before, so what it has is not copied. Can stand there more than once\n"
    "      --id <number>      of the package, 0 to 4095\n"
    "      --no-skeleton      leaves out the skeleton of the model\n"
    "\n"
    "Models go by name or by CRC as 0x17CE8E22.\n";

PKPackage Open(const std::string& path)
{
    std::ifstream file(std::filesystem::u8path(path), std::ios::binary);
    if (!file)
        throw std::runtime_error("cannot open " + path);
    PKPackage package;
    package.ReadFromMemoryAutoEndian({std::istreambuf_iterator<char>(file), {}});
    return package;
}

uint32_t FindModel(const PKPackage& package, const std::string& text)
{
    if (text.rfind("0x", 0) == 0)
        return static_cast<uint32_t>(std::stoul(text, nullptr, 16));
    for (const RZModelCopy::Model& model : RZModelCopy::List(package))
    {
        if (model.name == text || model.name == text + "[Hi]")
            return model.crc;
    }
    throw std::runtime_error("the package has no model " + text);
}

int List(const PKPackage& package, const std::string& filter)
{
    for (const RZModelCopy::Model& model : RZModelCopy::List(package))
    {
        if (model.name.find(filter) == std::string::npos)
            continue;
        // Some models of the game were made from others and still have their name. The game does not find those by it.
        const std::string plain = model.name.substr(0, model.name.find('['));
        const bool hasOwnName = BUCRC().Generate(plain.c_str()) == model.crc ||
                                BUCRC().Generate(model.name.c_str()) == model.crc;
        std::printf("0x%08X  %-44s lods %u  meshes %2u  materials %2u  vertices %6u  indices %6u  bones %3u"
                    "  textures %2zu  parts %zu%s\n", model.crc, model.name.c_str(), model.lods, model.meshes,
                    model.materials, model.vertices, model.indices, model.bones, model.textures.size(),
                    model.parts.size(), hasOwnName ? "" : "  only by number");
    }
    return 0;
}

void Print(const char* title, const std::vector<RZModelCopy::Item>& items)
{
    for (const RZModelCopy::Item& item : items)
        std::printf("%s  type %3u  0x%08X  %s\n", title, item.type, item.crc, item.name.c_str());
}

int Copy(const std::vector<std::string>& words)
{
    RZModelCopy::Options options;
    std::vector<std::string> plain;
    std::vector<PKPackage> parents;
    for (size_t i = 1; i < words.size(); ++i)
    {
        const auto next = [&]() -> const std::string&
        {
            if (++i >= words.size())
                throw std::runtime_error("a word is missing after " + words[i - 1]);
            return words[i];
        };
        if (words[i] == "--as")
            options.name = next();
        else if (words[i] == "--parent")
            parents.push_back(Open(next()));
        else if (words[i] == "--id")
            options.packageId = static_cast<uint32_t>(std::stoul(next()));
        else if (words[i] == "--no-skeleton")
            options.withSkeleton = false;
        else
            plain.push_back(words[i]);
    }
    if (plain.size() != 3)
        throw std::runtime_error("copy needs a package, a model and the file to make");
    for (const PKPackage& parent : parents)
        options.parents.push_back(&parent);
    const PKPackage source = Open(plain[0]);
    const auto result = RZModelCopy::Copy(source, FindModel(source, plain[1]), options);
    std::vector<uint8_t> bytes = result.package.Serialize();
    const size_t size = bytes.size();
    const auto out = std::filesystem::u8path(plain[2]);
    if (out.extension() == ".pkz")
        bytes = BUCompress::Compress(bytes, BUCompress::Options());
    std::ofstream file(out, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    if (!file)
        throw std::runtime_error("cannot write " + plain[2]);
    Print("copied   ", result.copied);
    Print("in parent", result.inParents);
    Print("MISSING  ", result.missing);
    std::printf("%s is 0x%08X, %zu bytes, %zu in the file\n", options.name.c_str(), result.crc, size, bytes.size());
    return 0;
}

int Run(const std::vector<std::string>& words)
{
    try
    {
        if (words.size() >= 2 && words[0] == "list")
            return List(Open(words[1]), words.size() > 2 ? words[2] : "");
        if (!words.empty() && words[0] == "copy")
            return Copy(words);
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "pkzmodel: %s\n", error.what());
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
