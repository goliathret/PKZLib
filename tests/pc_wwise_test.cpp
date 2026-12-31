#include "../BaseUtils/BUDds.h"
#include "../Resource/RZAudioSample.h"
#include "../Resource/RZCutscene.h"
#include "../Resource/RZEffects.h"
#include "../Resource/RZEnvironment.h"
#include "test_helpers.h"
#include <cstdio>

using namespace TestHelpers;

namespace
{
    CMChunk Leaf(uint32_t id, uint16_t version, bool little)
    {
        auto chunk = CMChunk::Leaf(id, version, {});
        chunk.isLittleEndian = little;
        return chunk;
    }

    void AppendWords(CMChunk& chunk, std::initializer_list<uint32_t> words)
    {
        for (uint32_t word : words)
            chunk.Append(word);
    }

    void AppendChunk(CMChunk& out, uint32_t id, const CMChunk& body)
    {
        AppendWords(out, {id});
        out.Append<uint16_t>(1);
        out.Append<uint16_t>(0);
        AppendWords(out, {uint32_t(body.data.size())});
        out.AppendBytes(body.data.data(), body.data.size());
    }

    CMChunk Subtitles(bool little)
    {
        auto text = Leaf(0, 1, little);
        AppendWords(text, {2, 0});
        text.Append(0.f);
        text.Append(1.5f);
        AppendWords(text, {9});
        text.Append(1.5f);
        text.Append(-1.f);
        for (char16_t letter : std::u16string(u"//ANN//\u00e9\0//ANN//B\0", 18))
            text.Append(uint16_t(letter));
        auto header = Leaf(0, 1, little);
        AppendWords(header, {7, ~0u, 0, 0, 0, 0, uint32_t(text.data.size()), 0, 0});
        header.AppendBytes(text.data.data(), text.data.size());
        return header;
    }

    std::vector<uint8_t> StreamFile(bool little)
    {
        auto wave = Leaf(0, 1, little);
        wave.AppendBytes("\xBA\xBA\xBA\xBA" "RIFFwave", 12);
        const auto subtitles = Subtitles(little);
        auto stream = Leaf(0, 1, little);
        AppendChunk(stream, WwiseStreamsExtraHeader, subtitles);
        AppendChunk(stream, WwiseStreamsWaveData, wave);
        auto languages = Leaf(0, 1, little);
        AppendWords(languages, {1, 2});

        constexpr uint32_t table = 12 + 20 + 12 + 24 + 12;
        constexpr uint32_t data = table + 12 + 32 + 12;
        auto refs = Leaf(0, 1, little), localized = Leaf(0, 1, little);
        AppendWords(refs, {2, 77, table});
        AppendChunk(localized, LocalizedStreamsHeader, refs);
        auto entries = Leaf(0, 1, little), packages = Leaf(0, 1, little);
        entries.Append<uint64_t>(data);
        AppendWords(entries, {0x1234, 0, uint32_t(subtitles.data.size()), 4, 8, 0});
        AppendChunk(packages, StreamsPackageHeader, entries);
        auto streams = Leaf(0, 1, little);
        AppendChunk(streams, WwiseStreamsData, stream);

        auto root = Leaf(0, 1, little), file = Leaf(0, 1, little);
        AppendChunk(root, Gen_Languages, languages);
        AppendChunk(root, StreamsHeader, localized);
        AppendChunk(root, StreamsPackages, packages);
        AppendChunk(root, WwiseStreams, streams);
        AppendChunk(file, Streams, root);
        return file.data;
    }

    void StreamTests()
    {
        const auto folder = std::filesystem::temp_directory_path() / "pkzlib_streams_test";
        std::filesystem::create_directories(folder / "Add-ons" / "Pack");
        const auto path = folder / RZAudioStreams::kFileName;
        for (bool little : {true, false})
        {
            const auto bytes = StreamFile(little);
            std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
            const auto streams = RZAudioStreams::Open(path);
            const auto* entry = streams.Find(0x1234);
            Check(entry && streams.IsLittleEndian() == little && entry->packageId == 77 && entry->languageMask == 2,
                  "Stream entries lost their package or language");
            const auto wave = streams.ReadWave(*entry);
            Check(std::string(wave.begin(), wave.end()) == "RIFFwave", "Stream padding was read as audio");
            const auto lines = streams.ReadSubtitles(*entry);
            Check(lines.size() == 2 && lines[0].speaker == "ANN" && lines[0].text == "\xC3\xA9" && lines[1].text == "B" &&
                      lines[1].start == 1.5f && lines[0].language == 0,
                  "Stream subtitles were decoded incorrectly");
            Check(!streams.Find(1), "An unknown stream was found");
        }
        Check(RZAudioStreams::FindFile(folder / "Add-ons" / "Pack" / "a.pkz") == path, "Add-ons do not find the streams of the game");
        std::ofstream(path, std::ios::binary).write("\xF8\x11\0\0", 4);
        Check(Rejects([&] { RZAudioStreams::Open(path); }), "A truncated stream file was accepted");
        std::filesystem::remove_all(folder);
    }

    std::vector<uint8_t> Executable(size_t codebooks)
    {
        constexpr uint32_t base = 0x400000, section = 0x1000, raw = 0x200;
        auto file = Leaf(0, 1, true);
        file.data.resize(raw);
        file.Set<uint32_t>(60, 64);
        file.Set<uint32_t>(64, 0x4550);
        file.Set<uint16_t>(70, 1);
        file.Set<uint16_t>(84, 224);
        file.Set<uint16_t>(88, 0x10B);
        file.Set<uint32_t>(116, base);
        file.Set<uint32_t>(324, section);
        file.Set<uint32_t>(328, uint32_t(codebooks * 4 + 12));
        file.Set<uint32_t>(332, raw);
        for (size_t i = 0; i < codebooks; ++i)
            file.Append<uint32_t>(uint32_t(base + section + codebooks * 4 + 4));
        file.Append<uint32_t>(0);
        // One dimension, two entries, not ordered, one length bit, not sparse, no lookup
        file.Append<uint32_t>(1 | 2 << 4 | 1 << 19);
        file.Append<uint32_t>(0);
        return file.data;
    }

    void CodebookTests()
    {
        Check(RZWwiseCodebooks::FromExecutable(Executable(520)).Count() == 520, "Codebooks were not found in the executable");
        Check(Rejects([] { RZWwiseCodebooks::FromExecutable(Executable(20)); }), "A short pointer table was taken for codebooks");
        Check(Rejects([] { RZWwiseCodebooks::FromExecutable({1, 2, 3}); }), "A file that is no executable was accepted");
        Check(Rejects([] { RZWwiseCodebooks::Find("no-such-folder/a.pkz"); }), "Missing codebooks were not reported");
    }

    void CutsceneTests()
    {
        PKPackage package;
        package.isLittleEndian = true;
        auto root = CMChunk::Container(CutScene_Audio, 0);
        const auto part = [&](uint32_t stream, const CMChunk& body, size_t from, size_t count) {
            auto chunk = Leaf(CutScene_Audio_SampleData, 0, true);
            AppendWords(chunk, {1, stream, 0, 1, uint32_t(count)});
            chunk.AppendBytes(body.data.data() + from, count);
            root.AddChild(std::move(chunk));
        };
        auto wave = Leaf(0, 1, true);
        wave.AppendBytes("RIFF", 4);
        AppendWords(wave, {36});
        wave.AppendBytes("WAVEfmt ", 8);
        AppendWords(wave, {16});
        wave.Append<uint16_t>(2);
        wave.Append<uint16_t>(1);
        AppendWords(wave, {44100, 24806});
        wave.Append<uint16_t>(36);
        wave.Append<uint16_t>(4);
        wave.AppendBytes("data", 4);
        AppendWords(wave, {72});
        for (int block = 0; block < 2; ++block)
        {
            wave.Append<uint16_t>(uint16_t(100 + block));
            wave.Append<uint16_t>(0);
            wave.data.resize(wave.data.size() + 32);
        }
        part(2, wave, 0, 80);
        part(3, wave, 0, 40);
        part(2, wave, 80, wave.data.size() - 80);
        package.rootChunks.push_back(std::move(root));
        const auto& parts = package.rootChunks[0].children;
        const auto sample = RZAudioSample::FromChunk(package, parts[0]);
        Check(sample.IsPC() && sample.data.size() == 256 && sample.data[0] == 100 && sample.data[128] == 101,
              "A split cutscene track was not joined by its stream");
        Check(!RZAudioSample::ContinuesTrack(parts[0]) && RZAudioSample::ContinuesTrack(parts[2]),
              "A later part was taken for the start of a track");
        package.rootChunks[0].children.pop_back();
        Check(Rejects([&] { RZAudioSample::FromChunk(package, package.rootChunks[0].children[0]); }),
              "An incomplete cutscene track was accepted");
    }

    void ParticleTests()
    {
        auto chunk = CMChunk::Leaf(Particle_Resource, 16, std::vector<uint8_t>(252));
        chunk.isLittleEndian = true;
        chunk.Set<uint32_t>(4, 99);
        chunk.Set<uint16_t>(144, 4);
        AppendWords(chunk, {1, 3});
        for (int i = 0; i < 8; ++i)
            chunk.Append(.5f);
        const auto particle = RZParticle::Load(chunk);
        Check(particle.textureCRC == 99 && particle.frameCount == 4 && particle.frames.size() == 1 && particle.frames[0].index == 3,
              "PC particles were decoded incorrectly");
    }

    void HalfFloatTests()
    {
        BUDds::Image image;
        image.width = image.height = 1;
        image.halfFloat = true;
        image.bitCount = 64;
        image.redMask = image.greenMask = image.blueMask = image.alphaMask = 0;
        const uint8_t rgba[] = {0, 1, 128, 255};
        image.levels.push_back({1, 1, BUDds::EncodeRGBA8(image, rgba, 1, 1)});
        const auto decoded = BUDds::Decode(BUDds::Encode(image));
        Check(decoded.halfFloat && BUDds::DecodeRGBA8(decoded) == std::vector<uint8_t>(rgba, rgba + 4),
              "Half-float textures do not survive a round trip");
    }

    void WorldTests()
    {
        PKPackage package;
        package.isLittleEndian = true;
        auto resource = CMChunk::Container(GenSub_Resource, 2);
        resource.AddChild(CMChunkResourceHeader::Build(5, kCMResourceType_EnvironmentRender, ~0u, 0, 0, 0, "Env", true));
        auto material = CMChunk::Leaf(Geo_MaterialInfo, 9, std::vector<uint8_t>(236));
        material.isLittleEndian = true;
        auto materials = CMChunk::Container(RenderOctree_MaterialList, 3);
        materials.AddChild(std::move(material));
        auto render = CMChunk::Container(Env_Render, 1);
        render.AddChild(std::move(materials));

        const auto mesh = [](CMChunk& chunk) {
            AppendWords(chunk, {3, 3});
            chunk.Append<uint16_t>(0);
            chunk.Append<uint8_t>(12);
            chunk.Append<uint8_t>(0);
            AppendWords(chunk, {1, 0, 0});
        };
        auto world = CMChunk::Leaf(RenderOctree_Prims, 9, std::vector<uint8_t>(24));
        world.isLittleEndian = true;
        mesh(world);
        AppendWords(world, {0, 0, 0});
        render.AddChild(std::move(world));
        auto objects = CMChunk::Leaf(RenderOctree_Obj, 14, std::vector<uint8_t>(64));
        objects.isLittleEndian = true;
        objects.Set<uint16_t>(20, 1);
        objects.Set<uint16_t>(48, 1);
        mesh(objects);
        AppendWords(objects, {0});
        render.AddChild(std::move(objects));

        auto vertices = Leaf(GenSub_VertexList, 4, true), indices = Leaf(GenSub_IndexList, 2, true);
        for (float value : {-1.f, 0.f, 0.f, 1.f, 0.f, 0.f, 0.f, 2.f, 0.f})
            vertices.Append(value);
        for (uint16_t index : {0, 1, 2})
            indices.Append(index);
        auto vertexArray = CMChunk::Container(GenSub_VertexBufferArray, 1), indexArray = CMChunk::Container(GenSub_IndexBufferArray, 1);
        vertexArray.AddChild(std::move(vertices));
        indexArray.AddChild(std::move(indices));
        render.AddChild(std::move(vertexArray));
        render.AddChild(std::move(indexArray));
        resource.AddChild(std::move(render));
        package.rootChunks.push_back(std::move(resource));

        const CMChunkResourceHeader header(*package.rootChunks[0].FindChild(GenSub_ResourceHeader));
        const auto environment = RZEnvironment::Load(package, header);
        Check(environment.parts.size() == 3 && environment.Geometry(0).Bounds().mMax.y == 2 &&
                  environment.Geometry(2).meshes[0].indices.size() == 3 && environment.parts[2].localSpace,
              "PC world geometry was decoded incorrectly");
    }
}

int main()
{
    try
    {
        StreamTests();
        CodebookTests();
        CutsceneTests();
        ParticleTests();
        HalfFloatTests();
        WorldTests();
        std::puts("PASS: PC streams, codebooks, cutscene tracks, particles, half floats and world geometry");
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
