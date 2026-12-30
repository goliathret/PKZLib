#include "GameObj/GOTrigger.h"
#include "BaseUtils/BUCRC.h"
#include "Package/PKPackageBuilder.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <utility>

static void Check(bool value)
{
    if (!value)
        throw std::runtime_error("insert test failed");
}

template<class F>
static void Reject(F operation)
{
    try { operation(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error("invalid operation accepted");
}

static CMChunk Resource(const std::string& name, std::vector<uint8_t> data)
{
    const CMChunk header =
        CMChunkResourceHeader::Build(BUCRC().Generate(name), kCMResourceType_Texture, 31, 0, 0, 7, name);
    CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
    resource.insert(header);
    resource.insert(CMChunk::Container(Gen_PostLoadData, 1)).insert(header);
    resource.last().insert(CMChunk::Leaf(Texture_Data, 7, std::move(data)));
    return resource;
}

static std::vector<uint8_t> Written(const CMChunk& chunk)
{
    std::vector<uint8_t> bytes;
    chunk.Write(bytes, false);
    return bytes;
}

static void Scripts()
{
    using namespace PKChunkBuilders;
    const auto take = [](const PKPackage& from, const std::string& name)
    { return Take(from, kCMResourceType_Texture, name); };
    const CMChunk one = Resource("One", {1, 2, 3}), two = Resource("Two[Hi]", {4}), three = Resource("Three", {5, 6});

    PKPackage pak;
    pak.insert(PackageRoot(9, "Script"));
    pak.last().insert(EmptyLibrary(Gen_TextureLibrary, 2));
    pak.last().last().insert(one);
    pak.last().last().insert(two);
    Link(pak);
    const std::vector<uint8_t> first = pak.Serialize();
    Link(pak);
    Check(pak.Serialize() == first);

    // The game finds the data by the place in the file
    PKPackage read;
    read.ReadFromMemoryAutoEndian(first);
    Check(read.Serialize() == first);
    const CMChunk& library = *read.last().FindChild(Gen_TextureLibrary);
    size_t at = 0;
    Check(library.FindChild(GenSub_Info)->Read<uint32_t>(at) == 2);
    Check(read.last().last().GetMaskedID() == Gen_PostLoadData);
    Check(Written(take(read, "One")) == Written(one) && Written(take(read, "Two")) == Written(two));
    char crc[16];
    std::snprintf(crc, sizeof(crc), "0x%08X", static_cast<unsigned>(BUCRC().Generate("One")));
    Check(Written(take(read, crc)) == Written(one));
    Reject([&] { take(read, "Tw"); });

    // The data keeps its order, even if that is not the one of the resources
    PKPackage turned = read;
    std::swap(turned.last().FindChild(Gen_TextureLibrary)->children[1],
              turned.last().FindChild(Gen_TextureLibrary)->children[2]);
    const std::vector<uint8_t> before = turned.Serialize();
    Link(turned);
    Check(turned.Serialize() == before);

    // One more in a package that is there already
    read.last().FindChild(Gen_TextureLibrary)->insert(three);
    Reject([&] { take(read, "Nothing"); });
    Link(read);
    PKPackage more;
    more.ReadFromMemoryAutoEndian(read.Serialize());
    Check(more.last().FindChild(Gen_TextureLibrary)->FindChildren(GenSub_Resource).size() == 3);
    at = 0;
    Check(more.last().FindChild(Gen_TextureLibrary)->FindChild(GenSub_Info)->Read<uint32_t>(at) == 3);
    Check(Written(take(more, "One")) == Written(one) && Written(take(more, "Two")) == Written(two) &&
          Written(take(more, "Three")) == Written(three));

    // Some packages of the game have another count. It stays, if nobody changes the library
    CMChunk& info = *more.last().FindChild(Gen_TextureLibrary)->FindChild(GenSub_Info);
    info.data[3] = 9;
    Link(more);
    Check(more.last().FindChild(Gen_TextureLibrary)->FindChild(GenSub_Info)->data[3] == 9);

    // Lengths that somebody has worked out before, and libraries of the same size that move
    PKPackage early;
    early.insert(PackageRoot(9, "Script"));
    const size_t font = early.last().children.size();
    early.last().insert(EmptyLibrary(Gen_FontLibrary, 1));
    early.last().insert(EmptyLibrary(Gen_TextureLibrary, 2)).insert(one);
    early.last().last().children.back().children.pop_back(); // without data
    early.last().insert(EmptyLibrary(Gen_HUDLibrary, 1));
    early.last().children[font + 1].insert(two);
    early.ComputeLengths();
    Link(early);
    at = 0;
    Check(early.last().FindChild(Gen_TextureLibrary)->FindChild(GenSub_Info)->Read<uint32_t>(at) == 2);
    early.last().children.erase(early.last().children.begin() + std::ptrdiff_t(font));
    Link(early);
    Check(Written(take(early, "Two")) == Written(two));

    // A resource that is changed for another one or goes away takes its data along
    PKPackage other;
    other.ReadFromMemoryAutoEndian(first);
    CMChunk* textures = other.last().FindChild(Gen_TextureLibrary);
    *textures->FindChildren(GenSub_Resource)[0] = take(pak, "One");
    Link(other);
    Check(other.GetPackageSize() == first.size() && Written(take(other, "One")) == Written(one));
    other.last().FindChild(Gen_TextureLibrary)->children.pop_back();
    Link(other);
    Check(other.last().FindChildren(Gen_PostLoadData).size() == 1 && Written(take(other, "One")) == Written(one));

    // What can not be put together is said, and stays as it was
    const auto fails = [&](const auto& change)
    {
        PKPackage wrong;
        wrong.ReadFromMemoryAutoEndian(first);
        change(wrong.last());
        const std::vector<uint8_t> before = wrong.Serialize();
        Reject([&] { Link(wrong); });
        Check(wrong.Serialize() == before);
    };
    fails([&](CMChunk& root) { root.last().insert(three); });
    fails([&](CMChunk& root) { root.insert(three); });
    fails([&](CMChunk& root) { root.children.pop_back(); });
    fails([&](CMChunk& root)
    {
        CMChunk foreign = Resource("Uno", {1, 2, 3}); // the place of another one
        foreign.children.pop_back();
        CMChunkResourceHeader::SetDataOffset(*foreign.FindChild(GenSub_ResourceHeader), root.last().offset);
        root.FindChild(Gen_TextureLibrary)->insert(foreign);
    });
    fails([&](CMChunk& root)
    {
        CMChunk little = three;
        little.FindChild(GenSub_ResourceHeader)->isLittleEndian = true;
        root.FindChild(Gen_TextureLibrary)->insert(little);
    });
    PKPackage none;
    Reject([&] { Link(none); });
    PKPackage lost = pak;
    lost.last().children.pop_back();
    Reject([&] { Link(lost); });
    PKPackage twice = pak;
    twice.last().FindChild(Gen_TextureLibrary)->insert(one);
    Link(twice);
    Reject([&] { take(twice, "One"); });

    // A chunk in a file
    const auto path = std::filesystem::temp_directory_path() / "pkzlib_insert_test.chunk";
    CMChunk little = CMChunk::Leaf(Texture_Data, 7, {});
    little.isLittleEndian = true;
    little.Append<uint32_t>(5);
    little.WriteToFile(path);
    at = 0;
    Check(CMChunk::ReadFromFile(path, true).Read<uint32_t>(at) == 5);
    one.WriteToFile(path);
    Check(Written(CMChunk::ReadFromFile(path)) == Written(one));
    std::ofstream(path, std::ios::binary | std::ios::app) << "more";
    Reject([&] { CMChunk::ReadFromFile(path); });
    std::filesystem::remove(path);
    Reject([&] { CMChunk::ReadFromFile(path); });
    Reject([&] { one.WriteToFile(path / "nowhere"); });
}

int main()
{
    Scripts();
    for (bool little : {false, true})
    {
        PKPackage pak;
        pak.isLittleEndian = little;
        Reject([&] { pak.last(); });
        auto& root = pak.insert(CMChunk::Container(Root, 1));
        Check(&root == &pak.last());
        Reject([&] { root.last(); });
        pak.last().insert(CMChunk::Container(Gen_GameObjLibrary, 4));
        auto& info = pak.last().last().insert(CMChunk::Leaf(GenSub_Info, 1, {}));
        info.Append<uint32_t>(0);
        Check(info.isLittleEndian == little);
        Reject([&] { info.insert(CMChunk{}); });
        for (unsigned i = 1; i <= 128; ++i)
            root.insert(CMChunk::Leaf(GenSub_Info, 1, {})).Append<uint32_t>(i);
        Check(root.last().data[little ? 0 : 3] == 128);
        PKPackage copy = pak;
        copy.last().last().Append<uint32_t>(2);
        Check(root.last().data.size() == 4);
        const PKPackage moved = std::move(copy);
        Check(moved.last().last().data.size() == 8);
        PKPackage parsed;
        parsed.ReadFromMemoryAutoEndian(pak.Serialize());
        Check(parsed.Serialize() == pak.Serialize());
        Check(parsed.last().last().length == 4);
    }

    using namespace GOTrigger;
    const Object object{0x110011, "TestClock"};
    const auto clock = Timer(object, 1, {{Self, Action::StartTimer}});
    Reject([&] { PKChunkBuilders::GameObjects({clock, clock}); });
    Reject([&] { Timer(object, 0, {}); });
    Reject([&] { Counter(object, {{3, {}}, {2, {}}}); });
    Reject([&] { Timer(object, 1, std::vector<Event>(3300, {Self, Action::StartTimer})); });
    PKPackageBuilder builder;
    builder.packageId = 22;
    builder.gameObjects = {clock};
    auto package = builder.Build();
    Check(package.last().last().GetMaskedID() == Gen_GameObjLibrary);
    Check(package.last().last().children.size() == 2);
    builder.littleEndian = true;
    Reject([&] { builder.Build(); });
}
