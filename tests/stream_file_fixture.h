#pragma once

#include "../Package/CMChunk.h"
#include <initializer_list>
#include <string>

namespace StreamFileFixture
{
    inline CMChunk Leaf(uint32_t id, uint16_t version, bool little)
    {
        auto chunk = CMChunk::Leaf(id, version, {});
        chunk.isLittleEndian = little;
        return chunk;
    }

    inline void AppendWords(CMChunk& chunk, std::initializer_list<uint32_t> words)
    {
        for (uint32_t word : words)
            chunk.Append(word);
    }

    inline void AppendChunk(CMChunk& out, uint32_t id, const CMChunk& body)
    {
        AppendWords(out, {id});
        out.Append<uint16_t>(1);
        out.Append<uint16_t>(0);
        AppendWords(out, {uint32_t(body.data.size())});
        out.AppendBytes(body.data.data(), body.data.size());
    }

    inline CMChunk Subtitles(bool little)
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

    inline std::vector<uint8_t> Build(bool little)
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
}
