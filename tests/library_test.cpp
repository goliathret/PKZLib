// Packages that are put together from files: do they look like those of the game, and does everything come back?

#include "BaseUtils/BUPng.h"
#include "Resource/RZBinaryData.h"
#include "Resource/RZTexture.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>

using namespace PKChunkBuilders;
namespace fs = std::filesystem;

static void Check(bool value, const std::string& what)
{
    if (!value)
        throw std::runtime_error("library test failed: " + what);
}

template<class F>
static void Reject(F operation, const std::string& what)
{
    try { operation(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error("library test failed: accepted " + what);
}

static void WriteFile(const fs::path& path, const std::vector<uint8_t>& bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary)
        .write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

static std::vector<uint8_t> Noise(size_t size)
{
    std::vector<uint8_t> bytes(size);
    uint32_t value = 1;
    for (uint8_t& byte : bytes)
        byte = static_cast<uint8_t>((value = value * 1664525 + 1013904223) >> 24);
    return bytes;
}

static PKPackage Again(const PKPackage& package)
{
    PKPackage read;
    read.ReadFromMemoryAutoEndian(BUCompress::Compress(package.Serialize()));
    Check(read.Serialize() == package.Serialize(), "a package does not come back");
    return read;
}

// The place of each library in the packages of the game
static void Order()
{
    PKPackage pak;
    pak.insert(PackageRoot(5, "Order", "tool"));
    const size_t always = pak.last().children.size();
    Check(always == 4 + 21, "the libraries that are always there");
    const CMChunk texture = RZTexture::FromRGBA8("Dot", Noise(16 * 16 * 4).data(), 16, 16).Build();
    Library(pak, Gen_GeometryLibrary);
    Library(pak, Gen_BinaryDataLibrary).insert(RZBinaryData{"One", {1}}.Build());
    Library(pak, Gen_TextureLibrary).insert(texture);
    Link(pak);
    Library(pak, Gen_HAnimLibrary); // now there is data behind the libraries
    Library(pak, Gen_LogicLibrary);
    Check(pak.last().children.size() == always + 5 + 2, "Library() makes each library once");
    const std::vector<CMChunk>& chunks = pak.last().children;
    size_t at = 4;
    for (const LibraryKind& kind : kLibraries)
    {
        if (chunks[at].GetMaskedID() != kind.type)
            continue;
        Check(chunks[at].version == kind.version, "the version of a library");
        ++at;
    }
    Check(at == always + 5 && chunks[at].GetMaskedID() == Gen_PostLoadData, "the order of the libraries");
    Reject([&] { Library(pak, Gen_PostLoadData); }, "a library that is none");
    Link(pak);
    Again(pak);
}

static void Binary()
{
    PKPackage pak;
    pak.insert(PackageRoot(0, "Binary"));
    const std::string longest(63, 'x');
    for (size_t size : {0, 1, 2, 3, 4, 5, 70001})
        Library(pak, Gen_BinaryDataLibrary).insert(RZBinaryData{"files/" + std::to_string(size), Noise(size)}.Build());
    Library(pak, Gen_BinaryDataLibrary).insert(RZBinaryData{longest, {7}}.Build());
    Reject([&] { RZBinaryData{longest + "x", {7}}.Build(); }, "a name that is too long");
    Reject([&] { RZBinaryData{"", {7}}.Build(); }, "no name");
    Link(pak);
    PKPackage read = Again(pak);
    const auto resources = Library(read, Gen_BinaryDataLibrary).FindChildren(GenSub_Resource);
    Check(resources.size() == 8, "the number of files");
    size_t index = 0;
    for (size_t size : {0, 1, 2, 3, 4, 5, 70001})
    {
        const RZBinaryData file = RZBinaryData::Load(read, *resources[index++]);
        Check(file.name == "files/" + std::to_string(size) && file.data == Noise(size), file.name);
    }
    Check(RZBinaryData::Load(read, *resources[7]).name == longest, "the longest name");
    for (const CMChunk* data : read.last().FindChildren(Gen_PostLoadData))
    {
        const CMChunk& bytes = *data->FindChild(BinaryData_Data);
        const CMChunkResourceHeader header(*data->FindChild(GenSub_ResourceHeader));
        Check(bytes.data.size() % 4 == 0 && data->offset % 4 == 0, "the alignment");
        Check(header.GetPostLoadDataCRC() == RZTexture::PostLoadCRC(bytes.data, false), "the CRC of the data");
        Check(read.FindRootAtOffset(header.GetDataOffset()) == data, "the place of the data");
    }
    // The bytes of the game: WoDNodeScale of WebOfSkills
    const CMChunk known = RZBinaryData{"WoDNodeScale", std::vector<uint8_t>(72)}.Build();
    Check(CMChunkResourceHeader(*known.FindChild(GenSub_ResourceHeader)).GetCRC() == 0x35DBED57, "the CRC of a name");
    Check(known.children[1].SerializedSize() == 28 && known.children[1].FindDescendant(BinaryData_Info)->data.back() == 72,
          "the size in the record");

    // Somebody puts other data into the chunk, and leaves the size as it was
    for (CMChunk* data : read.last().FindChildren(Gen_PostLoadData))
        if (CMChunk* bytes = data->FindChild(BinaryData_Data); bytes->data.size() == 8)
            bytes->SetData(Noise(100));
    read.ComputeLengths();
    Check(RZBinaryData::Load(read, *Library(read, Gen_BinaryDataLibrary).FindChildren(GenSub_Resource)[5]).data ==
              Noise(100), "data of another size");
}

static std::vector<uint8_t> Dds(uint32_t fourCC, uint32_t width, uint32_t height, uint32_t levels)
{
    BUDds::Image image;
    image.width = width;
    image.height = height;
    image.fourCC = fourCC;
    image.blockBytes = BUDds::BlockBytes(fourCC);
    for (uint32_t i = 0; i < levels; ++i)
    {
        BUDds::Level level;
        level.width = std::max(1u, width >> i);
        level.height = std::max(1u, height >> i);
        level.data = Noise(fourCC ? BUDds::LevelSize(level.width, level.height, image.blockBytes)
                                  : size_t(level.width) * level.height * 4);
        image.levels.push_back(std::move(level));
    }
    return BUDds::Encode(image);
}

static void Pictures(const fs::path& folder)
{
    PKPackage pak;
    pak.insert(PackageRoot(0, "Pictures"));
    std::vector<std::vector<uint8_t>> expected;
    const auto add = [&](const std::string& name, const std::vector<uint8_t>& file)
    {
        WriteFile(folder / name, file);
        const RZTexture texture = RZTexture::FromFile(folder / name);
        Library(pak, Gen_TextureLibrary).insert(texture.Build());
        const BUDds::Image image = BUDds::Decode(texture.ToDds());
        for (size_t i = 0; name.find(".dds") != std::string::npos && i < image.levels.size(); ++i)
            Check(image.levels[i].data == BUDds::Decode(file).levels[i].data, name);
        expected.push_back(texture.ToDds());
    };
    for (const auto& [width, height] : {std::pair{1u, 1u}, {4u, 4u}, {13u, 7u}, {64u, 64u}, {300u, 200u}, {512u, 256u}})
    {
        const std::vector<uint8_t> pixels = Noise(size_t(width) * height * 4);
        const std::string name = "p" + std::to_string(width);
        add(name + ".png", BUPng::EncodeRGBA8(pixels.data(), width, height));
        Check(RZTexture::FromFile(folder / (name + ".png")).DecodeLevel0() == pixels, name);
    }
    for (const uint32_t code : {BUDds::kDXT1, BUDds::kDXT3, BUDds::kDXT5, 0u})
        for (const auto& [width, height, levels] : {std::tuple{4u, 4u, 1u}, {16u, 16u, 5u}, {32u, 128u, 1u},
                                                    {256u, 64u, 9u}, {2048u, 1024u, 12u}, {100u, 60u, 1u}})
            add("d" + std::to_string(code) + "_" + std::to_string(width) + ".dds", Dds(code, width, height, levels));
    Link(pak);
    const PKPackage read = Again(pak);
    const std::vector<CMChunkResourceHeader> headers = RZTexture::Headers(read);
    Check(headers.size() == expected.size(), "the number of textures");
    for (size_t i = 0; i < headers.size(); ++i)
        Check(RZTexture::Load(read, headers[i]).ToDds() == expected[i], headers[i].GetName());

    const std::vector<uint8_t> small = Dds(BUDds::kDXT1, 4, 4, 1);
    WriteFile(folder / "SMA_Suit_D.dds", small);
    WriteFile(folder / "0x17ce8e22.dds", small);
    const RZTexture named = RZTexture::FromFile(folder / "SMA_Suit_D.dds");
    Check(named.name == "SMA_Suit_D[Hi]" && named.nameCRC == BUCRC().Generate("sma_suit_d"), "the name of a texture");
    Check(RZTexture::FromFile(folder / "0x17ce8e22.dds").nameCRC == 0x17CE8E22, "a texture without a name");
    WriteFile(folder / (std::string(60, 'n') + ".dds"), small);
    Reject([&] { RZTexture::FromFile(folder / (std::string(60, 'n') + ".dds")); }, "a name that is too long");
    WriteFile(folder / "bad.png", {1, 2, 3});
    Reject([&] { RZTexture::FromFile(folder / "bad.png"); }, "a file that is no picture");
    Reject([&] { RZTexture::FromFile(folder / "nothing.png"); }, "a file that is not there");
}

static void Preloaded()
{
    PKPackage pak;
    pak.insert(PackageRoot(0, "Preloaded"));
    CMChunk& library = Library(pak, Gen_TextureLibrary);
    Check(GetPreloaded(library).empty(), "an empty list");
    for (const char* name : {"One", "Two", "Three"})
    {
        const RZTexture texture = RZTexture::FromRGBA8(name, Noise(64).data(), 4, 4);
        library.insert(texture.Build());
        if (texture.name != "Two")
            Preload(library, texture.nameCRC);
    }
    Link(pak);
    PKPackage read = Again(pak);
    const CMChunk& found = Library(read, Gen_TextureLibrary);
    Check(GetPreloaded(found) == std::vector<uint32_t>{BUCRC().Generate("One"), BUCRC().Generate("Three")}, "the list");
    Check(found.last().GetMaskedID() == GenSub_LibPreloadList && found.children.size() == 5, "the place of the list");
}

static std::vector<uint8_t> Written(const CMChunk& chunk)
{
    std::vector<uint8_t> bytes;
    chunk.Write(bytes, false);
    return bytes;
}

// Other content in the place of a resource, or of a part of one
static void Swapped()
{
    PKPackage pak;
    pak.insert(PackageRoot(0, "Swapped"));
    const auto picture = [](const std::string& name, uint32_t side)
    { return RZTexture::FromRGBA8(name, Noise(size_t(side) * side * 4).data(), side, side).Build(); };
    Library(pak, Gen_TextureLibrary).insert(picture("One", 16));
    Library(pak, Gen_TextureLibrary).insert(picture("Two", 64));
    Library(pak, Gen_BinaryDataLibrary).insert(RZBinaryData{"note", Noise(10)}.Build());
    Link(pak);
    pak = Again(pak);
    for (const CMChunk* data : pak.last().FindChildren(Gen_PostLoadData))
        Check(DataChecksum(*data) == CMChunkResourceHeader(*data->FindChild(GenSub_ResourceHeader)).GetPostLoadDataCRC(),
              "the checksum");

    const auto resource = [&](uint32_t library, size_t index) -> const CMChunk&
    { return *Library(pak, library).FindChildren(GenSub_Resource)[index]; };
    const std::vector<uint8_t> two = Written(Take(pak, kCMResourceType_Texture, "Two"));
    Replace(pak, resource(Gen_TextureLibrary, 0), picture("Another", 128));
    pak = Again(pak);
    const CMChunkResourceHeader header(HeaderOf(const_cast<CMChunk&>(resource(Gen_TextureLibrary, 0))));
    Check(header.GetName() == "One" && header.GetCRC() == BUCRC().Generate("One"), "a new content keeps the name");
    Check(RZTexture::Load(pak, header).desc.width == 128, "the new content");
    Check(Written(Take(pak, kCMResourceType_Texture, "Two")) == two, "the other resources stay");

    // The same back gives the same file
    const std::vector<uint8_t> before = pak.Serialize();
    Replace(pak, resource(Gen_TextureLibrary, 1), Take(pak, kCMResourceType_Texture, "Two"));
    Check(pak.Serialize() == before, "the same content");

    // A part of the data
    CMChunk* data = pak.last().FindChildren(Gen_PostLoadData).back();
    Replace(pak, *data->FindChild(BinaryData_Data), CMChunk::Leaf(BinaryData_Data, 2, Noise(400)));
    pak = Again(pak);
    Check(RZBinaryData::Load(pak, resource(Gen_BinaryDataLibrary, 0)).data == Noise(400), "a part of the data");
    for (const CMChunk& child : pak.last().children)
        for (const CMChunk& inner : child.children)
            Check(inner.offset > child.offset && inner.offset < child.offset + child.SerializedSize(), "the places");
    data = pak.last().FindChildren(Gen_PostLoadData).back();
    const uint32_t sum = CMChunkResourceHeader(HeaderOf(*data)).GetPostLoadDataCRC();
    Check(sum == DataChecksum(*data) &&
              sum == CMChunkResourceHeader(*resource(Gen_BinaryDataLibrary, 0).FindChild(GenSub_ResourceHeader))
                         .GetPostLoadDataCRC(), "both checksums");

    // One of any size, which is filled up
    for (const size_t size : {397, 0, 1, 12})
    {
        data = pak.last().FindChildren(Gen_PostLoadData).back();
        Replace(pak, *data->FindChild(BinaryData_Data), CMChunk::Leaf(BinaryData_Data, 2, Noise(size)));
        pak = Again(pak);
        Check(RZBinaryData::Load(pak, resource(Gen_BinaryDataLibrary, 0)).data == Noise(size), "the size of a part");
        Check(pak.last().last().SerializedSize() % 4 == 0, "the alignment of a part");
    }
    data = pak.last().FindChildren(Gen_PostLoadData).back();
    Replace(pak, *data->FindChild(BinaryData_Data), CMChunk::Leaf(BinaryData_Data, 2, Noise(400)));

    // A part of the record
    const CMChunk& note = resource(Gen_BinaryDataLibrary, 0);
    CMChunk info = CMChunk::Leaf(BinaryData_Info, 2, {});
    info.Append<uint32_t>(399);
    Replace(pak, *note.FindDescendant(BinaryData_Info), info);
    Check(RZBinaryData::Load(pak, resource(Gen_BinaryDataLibrary, 0)).data.size() == 399, "a part of the record");

    const PKPackage other = pak;
    data = pak.last().FindChildren(Gen_PostLoadData).back();
    const std::vector<uint8_t> whole = pak.Serialize();
    const auto rejects = [&](const CMChunk& old, const CMChunk& chunk, const std::string& what)
    {
        Reject([&] { Replace(pak, old, chunk); }, what);
        Check(pak.Serialize() == whole, "a package stays as it was after " + what);
    };
    rejects(resource(Gen_TextureLibrary, 0), RZBinaryData{"note", {1}}.Build(), "another kind of resource");
    rejects(resource(Gen_TextureLibrary, 0), CMChunk::Leaf(BinaryData_Data, 2, {}), "another kind of chunk");
    rejects(resource(Gen_TextureLibrary, 0), resource(Gen_TextureLibrary, 1), "a resource without its data");
    rejects(pak.last().children[0], CMChunk::Leaf(Gen_LevelHeader, 3, {}), "a chunk that is no part of a resource");
    rejects(*data, *data, "all of the data");
    rejects(*other.last().FindChild(Gen_TextureLibrary)->FindChild(GenSub_Resource), picture("One", 8),
            "a chunk of another package");
    CMChunk little = CMChunk::Leaf(BinaryData_Data, 2, Noise(8));
    little.isLittleEndian = true;
    rejects(*data->FindChild(BinaryData_Data), little, "a chunk of a PC");

    // Packages with a mistake: the data of a resource is a library, or belongs to nobody, or to two
    const auto damaged = [&](const auto& change, const std::string& what)
    {
        PKPackage bad;
        bad.ReadFromMemoryAutoEndian(whole);
        CMChunk& library = Library(bad, Gen_TextureLibrary);
        CMChunk* const record = library.FindChildren(GenSub_Resource)[0];
        const CMChunk* const target = change(bad, *record);
        const std::vector<uint8_t> before = bad.Serialize();
        Reject([&] { Replace(bad, *target, target == record ? picture("New", 8) : *target); }, what);
        Check(bad.Serialize() == before, "a package stays as it was with " + what);
    };
    for (const uint32_t library : {uint32_t(Gen_TextureLibrary), uint32_t(Gen_LevelHeader)})
        damaged([&](PKPackage& bad, CMChunk& record) -> const CMChunk*
        {
            CMChunkResourceHeader::SetDataOffset(HeaderOf(record), bad.last().FindChild(library)->offset);
            return &record;
        }, "data that is something else");
    damaged([&](PKPackage& bad, CMChunk&) -> const CMChunk*
    {
        CMChunkResourceHeader::SetDataOffset(HeaderOf(*Library(bad, Gen_TextureLibrary).FindChildren(GenSub_Resource)[1]), 4);
        return Library(bad, Gen_TextureLibrary).FindChildren(GenSub_Resource)[0];
    }, "another resource without data");
    damaged([&](PKPackage& bad, CMChunk& record) -> const CMChunk*
    {
        const CMChunkResourceHeader first(HeaderOf(record));
        CMChunkResourceHeader::SetDataOffset(HeaderOf(record), 0);
        return &bad.FindRootAtOffset(first.GetDataOffset())->last();
    }, "data without a resource");
    damaged([&](PKPackage& bad, CMChunk& record) -> const CMChunk*
    {
        CMChunk* const data = bad.FindRootAtOffset(CMChunkResourceHeader(HeaderOf(record)).GetDataOffset());
        data->children.erase(data->children.begin());
        return &data->last();
    }, "data without a header");
    PKPackage high = pak;
    high.last().insert(CMChunk::Container(Gen_TextureHiMips, 1));
    Reject([&] { Link(high); }, "a package that can't move");

    // The list of a library that stands in front, and a mistake somewhere else
    PKPackage listed;
    listed.insert(PackageRoot(0, "Listed"));
    Preload(Library(listed, Gen_TextureLibrary), 1);
    for (const char* name : {"One", "Two", "Three"})
        Library(listed, Gen_TextureLibrary).insert(RZTexture::FromRGBA8(name, Noise(64).data(), 4, 4).BuildLibraryResource(8));
    const std::vector<uint8_t> unlinked = listed.Serialize();
    Reject([&] { Link(listed); }, "resources without data");
    Check(listed.Serialize() == unlinked, "a list stays where it is when something is wrong");
}

int main()
try
{
    const fs::path folder = fs::temp_directory_path() / "pkzlib_library_test";
    Order();
    Binary();
    Pictures(folder);
    Preloaded();
    Swapped();
    fs::remove_all(folder);
    std::puts("library tests passed");
    return 0;
}
catch (const std::exception& error)
{
    std::puts(error.what());
    return 1;
}
