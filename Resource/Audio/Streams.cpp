#include "../RZAudioStreams.h"
#include "../../BaseUtils/BUDecompress.h"
#include <algorithm>
#include <fstream>
#include <unordered_map>

namespace
{
    constexpr size_t kEntrySize = 32;
    constexpr size_t kSubtitleHeaderSize = 20;
    constexpr size_t kSubtitleLineSize = 12;
    constexpr uint32_t kMaxSubtitleLines = 4096;

    struct Node
    {
        uint32_t id = 0;
        uint64_t data = 0;
        uint64_t end = 0;
        uint64_t Size() const { return end - data; }
    };

    class StreamReader
    {
    public:
        StreamReader(const std::filesystem::path& path) : stream(path, std::ios::binary | std::ios::ate)
        {
            if (!stream)
                throw std::runtime_error("RZAudioStreams: cannot open " + path.u8string());
            size = uint64_t(stream.tellg());
            const auto id = Read(0, 4);
            isLittleEndian = (BUDecompress::ReadU32(id.data(), false) & CMChunk::kIdMask) == Streams;
        }

        std::vector<uint8_t> Read(uint64_t offset, uint64_t length)
        {
            if (offset > size || length > size - offset)
                throw std::runtime_error("RZAudioStreams: truncated stream file");
            std::vector<uint8_t> bytes(static_cast<size_t>(length));
            stream.clear();
            stream.seekg(static_cast<std::streamoff>(offset));
            if (!stream.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length)))
                throw std::runtime_error("RZAudioStreams: cannot read the stream file");
            return bytes;
        }

        uint32_t Word(const std::vector<uint8_t>& bytes, size_t offset) const
        {
            if (offset > bytes.size() || bytes.size() - offset < 4)
                throw std::runtime_error("RZAudioStreams: truncated stream table");
            return BUDecompress::ReadU32(bytes.data() + offset, !isLittleEndian);
        }

        Node ReadNode(uint64_t offset, uint64_t end)
        {
            const auto header = Read(offset, 12);
            const uint32_t id = Word(header, 0);
            const bool wide = (id & CMChunk::kWideLengthFlag) != 0;
            const uint64_t length = wide ? BUDecompress::ReadU64(Read(offset + 8, 8).data(), !isLittleEndian)
                                         : Word(header, 8);
            const uint64_t data = offset + (wide ? 16 : 12);
            if (data > end || length > end - data)
                throw std::runtime_error("RZAudioStreams: a chunk exceeds the stream file");
            return {id & CMChunk::kIdMask, data, data + length};
        }

        template<class Visit>
        void ForEachChild(const Node& parent, Visit&& visit)
        {
            for (uint64_t at = parent.data; at < parent.end;)
            {
                const Node child = ReadNode(at, parent.end);
                visit(child, at);
                at = child.end;
            }
        }

        Node Child(const Node& parent, uint32_t id)
        {
            Node found;
            ForEachChild(parent, [&](const Node& child, uint64_t) {
                if (child.id == id && !found.id)
                    found = child;
            });
            if (!found.id)
                throw std::runtime_error("RZAudioStreams: missing " + ToString(CMChunkTypes(id)));
            return found;
        }

        uint64_t size = 0;
        bool isLittleEndian = false;

    private:
        std::ifstream stream;
    };

    void AppendUtf8(std::string& text, uint32_t code)
    {
        if (code < 0x80)
            text += char(code);
        else if (code < 0x800)
        {
            text += char(0xC0 | (code >> 6));
            text += char(0x80 | (code & 63));
        }
        else
        {
            text += char(0xE0 | (code >> 12));
            text += char(0x80 | ((code >> 6) & 63));
            text += char(0x80 | (code & 63));
        }
    }

    void SplitSpeaker(RZAudioStreams::Subtitle& subtitle)
    {
        constexpr char mark[] = "//";
        if (subtitle.text.rfind(mark, 0) != 0)
            return;
        const size_t end = subtitle.text.find(mark, 2);
        if (end == std::string::npos)
            return;
        subtitle.speaker = subtitle.text.substr(2, end - 2);
        subtitle.text.erase(0, end + 2);
    }
}

RZAudioStreams RZAudioStreams::Open(const std::filesystem::path& path)
{
    StreamReader reader(path);
    const Node root = reader.ReadNode(0, reader.size);
    if (root.id != Streams)
        throw std::runtime_error("RZAudioStreams: not a stream file");

    RZAudioStreams streams;
    streams.file = path;
    streams.isLittleEndian = reader.isLittleEndian;
    reader.ForEachChild(root, [&](const Node& node, uint64_t) {
        if (node.id == Gen_Languages)
            streams.languageCount = size_t(node.Size() / 4);
    });

    struct Owner
    {
        uint32_t packageId, languageMask;
    };
    std::unordered_map<uint64_t, Owner> owners;
    reader.ForEachChild(reader.Child(root, StreamsHeader), [&](const Node& node, uint64_t) {
        if (node.id != LocalizedStreamsHeader)
            return;
        const auto table = reader.Read(node.data, node.Size());
        for (size_t at = 4; at + 8 <= table.size(); at += 8)
            owners[reader.Word(table, at + 4)] = {reader.Word(table, at), reader.Word(table, 0)};
    });

    reader.ForEachChild(reader.Child(root, StreamsPackages), [&](const Node& node, uint64_t offset) {
        if (node.id != StreamsPackageHeader || node.Size() % kEntrySize)
            throw std::runtime_error("RZAudioStreams: invalid package table");
        const auto owner = owners.find(offset);
        const auto table = reader.Read(node.data, node.Size());
        for (size_t at = 0; at < table.size(); at += kEntrySize)
        {
            Entry entry;
            entry.offset = BUDecompress::ReadU64(table.data() + at, !reader.isLittleEndian);
            entry.crc = reader.Word(table, at + 8);
            entry.subtitleSize = reader.Word(table, at + 16);
            entry.waveOffset = reader.Word(table, at + 20);
            entry.waveSize = reader.Word(table, at + 24);
            if (owner != owners.end())
            {
                entry.packageId = owner->second.packageId;
                entry.languageMask = owner->second.languageMask;
            }
            streams.entries.push_back(entry);
        }
    });
    return streams;
}

std::filesystem::path RZAudioStreams::FindFile(const std::filesystem::path& package)
{
    auto folder = package.parent_path();
    for (int depth = 0; depth < 3 && !folder.empty(); ++depth, folder = folder.parent_path())
    {
        std::error_code error;
        if (std::filesystem::is_regular_file(folder / kFileName, error))
            return folder / kFileName;
    }
    return {};
}

const RZAudioStreams::Entry* RZAudioStreams::Find(uint32_t crc) const
{
    const auto found = std::find_if(entries.begin(), entries.end(), [&](const Entry& entry) { return entry.crc == crc; });
    return found == entries.end() ? nullptr : &*found;
}

std::vector<uint8_t> RZAudioStreams::ReadWave(const Entry& entry) const
{
    StreamReader reader(file);
    const Node wave = reader.Child(reader.ReadNode(entry.offset, reader.size), WwiseStreamsWaveData);
    if (entry.waveOffset > wave.Size() || entry.waveSize > wave.Size() - entry.waveOffset)
        throw std::runtime_error("RZAudioStreams: a wave exceeds its stream");
    return reader.Read(wave.data + entry.waveOffset, entry.waveSize);
}

std::vector<RZAudioStreams::Subtitle> RZAudioStreams::ReadSubtitles(const Entry& entry) const
{
    std::vector<Subtitle> subtitles;
    if (!entry.subtitleSize)
        return subtitles;
    StreamReader reader(file);
    const Node node = reader.Child(reader.ReadNode(entry.offset, reader.size), WwiseStreamsExtraHeader);
    const auto bytes = reader.Read(node.data, node.Size());
    const size_t texts = kSubtitleHeaderSize + languageCount * 8;
    for (size_t language = 0; language < languageCount; ++language)
    {
        const size_t block = texts + reader.Word(bytes, kSubtitleHeaderSize + language * 8);
        if (!reader.Word(bytes, kSubtitleHeaderSize + language * 8 + 4))
            continue;
        const uint32_t count = reader.Word(bytes, block);
        if (count > kMaxSubtitleLines)
            throw std::runtime_error("RZAudioStreams: invalid subtitle count");
        const size_t characters = block + 4 + count * kSubtitleLineSize;
        for (uint32_t line = 0; line < count; ++line)
        {
            const size_t record = block + 4 + line * kSubtitleLineSize;
            Subtitle subtitle;
            subtitle.language = language;
            const uint32_t start = reader.Word(bytes, record + 4), end = reader.Word(bytes, record + 8);
            std::memcpy(&subtitle.start, &start, 4);
            std::memcpy(&subtitle.end, &end, 4);
            for (size_t at = characters + size_t(reader.Word(bytes, record)) * 2; at + 2 <= bytes.size(); at += 2)
            {
                const uint32_t code = isLittleEndian ? bytes[at] | bytes[at + 1] << 8 : bytes[at] << 8 | bytes[at + 1];
                if (!code)
                    break;
                AppendUtf8(subtitle.text, code);
            }
            SplitSpeaker(subtitle);
            subtitles.push_back(std::move(subtitle));
        }
    }
    return subtitles;
}
