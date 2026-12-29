#include "mod_pack_fixture.h"
#include <cstdio>

namespace
{
    void Check(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    void ReadTests()
    {
        const ModPackFixture::Files files = {
            {"logic.wasm", ModPackFixture::Bytes("logic")}, {"textures/a.png", {1, 2, 3}}, {"empty.txt", {}}};
        auto package = ModPackFixture::Build(files);
        const auto pack = PKModPack::Read(package);
        Check(pack && pack->Files().size() == files.size(), "The files of the pack were not found");
        for (size_t i = 0; i < files.size(); ++i)
        {
            const auto& file = pack->Files()[i];
            Check(file.path == files[i].first && file.intact && file.chunk && file.chunk->data == files[i].second &&
                      pack->Find(file.chunk) == &file,
                  "A path was paired with the wrong file");
        }
        Check(!pack->Find(nullptr) && !pack->Find(&package.rootChunks[0]), "Another chunk was taken for a file");
        Check(ToString(package.rootChunks[0].GetIDToEnum()) == "Mod_Pack", "The chunk types have no names");

        package.rootChunks[0].children[1].data[0] ^= 1;
        const auto damaged = PKModPack::Read(package);
        Check(damaged && !damaged->Files()[0].intact && damaged->Files()[1].intact, "A damaged file was not noticed");
    }

    void MalformedTests()
    {
        const auto fails = [](const PKPackage& package) {
            try
            {
                PKModPack::Read(package);
            }
            catch (const std::exception&)
            {
                return true;
            }
            return false;
        };
        auto package = ModPackFixture::Build({{"a.txt", {1}}});
        auto& index = package.rootChunks[0].children[0];
        index.data[17] = 200;
        Check(fails(package), "A path that runs past the index was accepted");
        index.data.resize(10);
        Check(fails(package), "A truncated index was accepted");
        package.rootChunks[0].children.erase(package.rootChunks[0].children.begin());
        Check(fails(package), "A pack without an index was accepted");
        package.rootChunks[0].version = 2;
        Check(!PKModPack::Read(package), "An unknown version was read");
        package.rootChunks[0] = CMChunk::Container(Root, 1);
        Check(!PKModPack::Read(package) && !PKModPack::Read(PKPackage()), "A package of the game was taken for a mod");
    }

    void PathTests()
    {
        for (const char* path : {"a", "a/b.png", "files/Data/Common.pkz", "caf\xC3\xA9/x.txt", ".hidden"})
            Check(PKModPack::IsSafePath(path), "A good path was refused");
        for (const char* path : {"", "/a", "a/", "a//b", "../a", "a/../b", "a/.", "C:/a", "a\\b", "a ", "a\nb", "\xFF", "\xC3"})
            Check(!PKModPack::IsSafePath(path), "A dangerous path was accepted");
    }
}

int main()
{
    try
    {
        ReadTests();
        MalformedTests();
        PathTests();
        std::puts("PASS: mod packs, damaged files, malformed indexes and paths");
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
