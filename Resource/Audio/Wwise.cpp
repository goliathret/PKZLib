#include "../RZAudioSample.h"
#include "../../Formats/TASM2/Xbox360.h"
#include <array>
#include <cstring>

namespace
{
    using PKZFormat::TASM2::Xbox360::AudioStreamEntryLayout;

    struct StreamChunk
    {
        uint32_t id;
        uint64_t dataOffset;
        uint64_t endOffset;

        static constexpr size_t kHeaderSize = 16;
        uint64_t DataSize() const { return endOffset - dataOffset; }
    };

    struct AudioStreamEntry
    {
        uint64_t streamOffset;
        uint32_t resourceCRC;
        uint32_t relativeWaveOffset;
        uint32_t waveSize;

        static AudioStreamEntry Read(const uint8_t* bytes)
        {
            return {BUDecompress::ReadU64(bytes + AudioStreamEntryLayout::kStreamOffset, true),
                    BUDecompress::ReadU32(bytes + AudioStreamEntryLayout::kResourceCRC, true),
                    BUDecompress::ReadU32(bytes + AudioStreamEntryLayout::kWaveOffset, true),
                    BUDecompress::ReadU32(bytes + AudioStreamEntryLayout::kWaveSize, true)};
        }
    };

    bool ReadAt(std::ifstream& stream, uint64_t offset, uint8_t* destination, size_t byteCount)
    {
        stream.clear();
        stream.seekg(static_cast<std::streamoff>(offset));
        return static_cast<bool>(stream.read(reinterpret_cast<char*>(destination), static_cast<std::streamsize>(byteCount)));
    }

    StreamChunk ReadStreamChunk(std::ifstream& stream, uint64_t chunkOffset, uint64_t containerEnd)
    {
        std::array<uint8_t, StreamChunk::kHeaderSize> header;
        if (chunkOffset > containerEnd || containerEnd - chunkOffset < header.size() ||
            !ReadAt(stream, chunkOffset, header.data(), header.size()))
            throw std::runtime_error("RZAudioSample: truncated Streams2.dat chunk header");
        const uint32_t rawId = BUDecompress::ReadU32(header.data(), true);
        const uint64_t dataSize = BUDecompress::ReadU64(header.data() + 8, true);
        const uint64_t dataOffset = chunkOffset + header.size();
        if ((rawId & 0xFF000000u) != CMChunk::kWideLengthFlag || dataSize > containerEnd - dataOffset)
            throw std::runtime_error("RZAudioSample: invalid Streams2.dat chunk length");
        return {rawId & CMChunk::kIdMask, dataOffset, dataOffset + dataSize};
    }

    std::optional<StreamChunk> FindPackageTableGroup(std::ifstream& stream, const StreamChunk& root)
    {
        for (uint64_t chunkOffset = root.dataOffset; chunkOffset < root.endOffset;)
        {
            const auto chunk = ReadStreamChunk(stream, chunkOffset, root.endOffset);
            if (chunk.id == StreamsPackages)
                return chunk;
            chunkOffset = chunk.endOffset;
        }
        return std::nullopt;
    }

    std::vector<uint8_t> ReadStreamedSample(const PKPackage& package, const CMChunk& prefetchChunk,
                                           size_t sampleOffset, uint32_t sampleSize)
    {
        const auto resourceHeader = CMChunkResourceHeader::FindOwner(package, prefetchChunk);
        if (!resourceHeader || package.sourcePath.empty())
            throw std::runtime_error("RZAudioSample: the streamed Wwise sample needs its source package and Streams2.dat");
        const auto streamPath = package.sourcePath.parent_path() / PKZFormat::TASM2::Xbox360::kAudioStreamFile;
        std::ifstream stream(streamPath, std::ios::binary | std::ios::ate);
        if (!stream)
            throw std::runtime_error("RZAudioSample: cannot open Streams2.dat beside the source package");
        const auto fileEnd = stream.tellg();
        if (fileEnd < 0)
            throw std::runtime_error("RZAudioSample: cannot determine Streams2.dat size");
        const auto root = ReadStreamChunk(stream, 0, static_cast<uint64_t>(fileEnd));
        if (root.id != Streams)
            throw std::runtime_error("RZAudioSample: invalid Streams2.dat root");
        const auto tableGroup = FindPackageTableGroup(stream, root);
        if (!tableGroup)
            throw std::runtime_error("RZAudioSample: missing Streams2.dat package tables");

        for (uint64_t tableOffset = tableGroup->dataOffset; tableOffset < tableGroup->endOffset;)
        {
            const auto table = ReadStreamChunk(stream, tableOffset, tableGroup->endOffset);
            if (table.id != StreamsPackageHeader || table.DataSize() % AudioStreamEntryLayout::kSize)
                throw std::runtime_error("RZAudioSample: invalid Streams2.dat package table");
            std::vector<uint8_t> tableBytes(static_cast<size_t>(table.DataSize()));
            if (!ReadAt(stream, table.dataOffset, tableBytes.data(), tableBytes.size()))
                throw std::runtime_error("RZAudioSample: truncated Streams2.dat package table");
            tableOffset = table.endOffset;

            for (size_t entryOffset = 0; entryOffset < tableBytes.size(); entryOffset += AudioStreamEntryLayout::kSize)
            {
                const auto entry = AudioStreamEntry::Read(tableBytes.data() + entryOffset);
                if (entry.resourceCRC != resourceHeader->GetCRC())
                    continue;
                const auto streamChunk = ReadStreamChunk(stream, entry.streamOffset, root.endOffset);
                const uint64_t waveOffset = streamChunk.dataOffset + StreamChunk::kHeaderSize + entry.relativeWaveOffset;
                if (streamChunk.id != WwiseStreamsData || waveOffset > streamChunk.endOffset ||
                    entry.waveSize > streamChunk.endOffset - waveOffset ||
                    entry.waveSize < sampleOffset + uint64_t(sampleSize) ||
                    entry.waveSize < prefetchChunk.data.size())
                    continue;

                std::vector<uint8_t> streamPrefix(prefetchChunk.data.size());
                if (!ReadAt(stream, waveOffset, streamPrefix.data(), streamPrefix.size()) ||
                    streamPrefix != prefetchChunk.data)
                    continue;
                std::vector<uint8_t> sample(sampleSize);
                if (!ReadAt(stream, waveOffset + sampleOffset, sample.data(), sample.size()))
                    throw std::runtime_error("RZAudioSample: truncated Streams2.dat audio payload");
                return sample;
            }
        }
        throw std::runtime_error("RZAudioSample: no matching sample in Streams2.dat for " + resourceHeader->GetName());
    }
}

void RZAudioSample::ReadWwiseData(const PKPackage& package, const CMChunk& mediaChunk, size_t offset, size_t length)
{
    const auto& mediaBytes = mediaChunk.data;
    if (offset > mediaBytes.size() || length > mediaBytes.size() - offset || length < 12 ||
        std::memcmp(mediaBytes.data() + offset, "RIFX", 4) ||
        std::memcmp(mediaBytes.data() + offset + 8, "WAVE", 4))
        throw std::runtime_error("RZAudioSample: unsupported Xbox 360 Wwise media format");

    const size_t end = offset + length;
    for (size_t chunkOffset = offset + 12; end - chunkOffset >= 8;)
    {
        const auto* chunkTag = mediaBytes.data() + chunkOffset;
        chunkOffset += 4;
        const auto payloadSize = mediaChunk.Read<uint32_t>(chunkOffset);
        if (std::memcmp(chunkTag, "data", 4) == 0)
        {
            if (payloadSize <= end - chunkOffset)
                AssignData(mediaChunk, chunkOffset, payloadSize);
            else if (mediaChunk.GetMaskedID() == WwiseMediaData)
                data = ReadStreamedSample(package, mediaChunk, chunkOffset, payloadSize);
            else
                throw std::runtime_error("RZAudioSample: truncated embedded Wwise audio payload");
            return;
        }
        const uint64_t paddedSize = uint64_t(payloadSize) + (payloadSize & 1);
        if (paddedSize > end - chunkOffset)
            throw std::runtime_error("RZAudioSample: truncated Wwise chunk");
        if (std::memcmp(chunkTag, "fmt ", 4) == 0)
        {
            if (payloadSize < Xma2Format::kSize)
                throw std::runtime_error("RZAudioSample: truncated Wwise XMA2 format");
            format = Xma2Format::Parse(mediaChunk, chunkOffset);
        }
        chunkOffset += static_cast<size_t>(paddedSize);
    }
    throw std::runtime_error("RZAudioSample: missing Wwise audio payload");
}
