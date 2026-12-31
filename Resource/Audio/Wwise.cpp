#include "../RZAudioSample.h"
#include "../RZAudioStreams.h"
#include "../RZWwiseVorbis.h"
#include <algorithm>
#include <cstring>

namespace
{
    std::vector<uint8_t> ReadStreamedWave(const PKPackage& package, const CMChunk& prefetch)
    {
        const auto header = CMChunkResourceHeader::FindOwner(package, prefetch);
        const auto file = RZAudioStreams::FindFile(package.sourcePath);
        if (!header || file.empty())
            throw std::runtime_error("RZAudioSample: the streamed Wwise sample needs its source package and Streams2.dat");
        const auto streams = RZAudioStreams::Open(file);
        for (const auto& entry : streams.Entries())
        {
            if (entry.crc != header->GetCRC() || entry.waveSize < prefetch.data.size())
                continue;
            auto wave = streams.ReadWave(entry);
            if (std::equal(prefetch.data.begin(), prefetch.data.end(), wave.begin()))
                return wave;
        }
        throw std::runtime_error("RZAudioSample: no matching sample in Streams2.dat for " + header->GetName());
    }

    // The size of the RIFF itself is wrong in split cutscene tracks
    size_t WaveSize(const CMChunk& chunk, size_t offset)
    {
        for (size_t at = offset + 12; at < chunk.data.size() && chunk.data.size() - at >= 8;)
        {
            const bool isData = !std::memcmp(chunk.data.data() + at, "data", 4);
            at += 4;
            const size_t size = chunk.Read<uint32_t>(at);
            if (isData)
                return at + size - offset;
            at += size + (size & 1);
        }
        throw std::runtime_error("RZAudioSample: missing Wwise audio payload");
    }

    // Long cutscene tracks go on in later chunks of the same language and stream
    std::vector<uint8_t> JoinCutsceneWave(const PKPackage& package, const CMChunk& first, size_t offset, size_t size)
    {
        std::vector<uint8_t> wave;
        wave.reserve(size);
        const auto matches = [&](const CMChunk& chunk) {
            return chunk.GetMaskedID() == CutScene_Audio_SampleData && chunk.data.size() > offset &&
                   std::equal(first.data.begin(), first.data.begin() + 8, chunk.data.begin());
        };
        for (const CMChunk& root : package.rootChunks)
        {
            bool found = false;
            root.ForEachDescendant([&](const CMChunk& chunk) {
                found = found || &chunk == &first;
                if (!found || wave.size() >= size || !matches(chunk))
                    return;
                size_t at = 16;
                const size_t part = std::min<size_t>({chunk.Read<uint32_t>(at), chunk.data.size() - offset, size - wave.size()});
                wave.insert(wave.end(), chunk.data.begin() + std::ptrdiff_t(offset),
                            chunk.data.begin() + std::ptrdiff_t(offset + part));
            });
            if (found)
                break;
        }
        if (wave.size() < size)
            throw std::runtime_error("RZAudioSample: a cutscene track misses its later parts");
        return wave;
    }

    std::vector<uint8_t> DecodeWwiseADPCM(const std::vector<uint8_t>& data, uint16_t channels)
    {
        constexpr size_t kBlockSize = 36;
        constexpr size_t kBlockFrames = 64;
        const size_t blocks = data.size() / (kBlockSize * channels);
        std::vector<uint8_t> pcm(blocks * kBlockFrames * channels * 2);
        for (size_t block = 0; block < blocks; ++block)
            for (size_t channel = 0; channel < channels; ++channel)
            {
                const uint8_t* source = data.data() + (block * channels + channel) * kBlockSize;
                RZAdpcmState state;
                state.sample = int16_t(source[0] | source[1] << 8);
                state.index = std::min<int>(source[2], 88);
                for (size_t frame = 0; frame < kBlockFrames; ++frame)
                {
                    const uint8_t nibble = (source[4 + frame / 2] >> (frame % 2 * 4)) & 15;
                    const auto sample = uint16_t(state.Decode(nibble));
                    const size_t at = ((block * kBlockFrames + frame) * channels + channel) * 2;
                    pcm[at] = uint8_t(sample);
                    pcm[at + 1] = uint8_t(sample >> 8);
                }
            }
        return pcm;
    }
}

void RZAudioSample::ReadPCWwiseData(const PKPackage& package, const CMChunk& chunk, size_t offset)
{
    if (chunk.data.size() < offset + 36 || std::memcmp(chunk.data.data() + offset, "RIFF", 4))
        throw std::runtime_error("RZAudioSample: unsupported PC Wwise media format");
    const size_t size = WaveSize(chunk, offset);
    if (size <= chunk.data.size() - offset)
        data.assign(chunk.data.begin() + std::ptrdiff_t(offset), chunk.data.begin() + std::ptrdiff_t(offset + size));
    else if (chunk.GetMaskedID() == WwiseMediaData)
        data = ReadStreamedWave(package, chunk);
    else
        data = JoinCutsceneWave(package, chunk, offset, size);
    executableHint = package.sourcePath;
    ReadPCWave();
}

RZAudioSample RZAudioSample::FromStream(const RZAudioStreams& streams, const RZAudioStreams::Entry& entry)
{
    RZAudioSample sample;
    if (!streams.IsLittleEndian())
        sample = FromChunk({}, CMChunk::Leaf(WwiseMediaData, 1, streams.ReadWave(entry)));
    char name[16];
    std::snprintf(name, sizeof(name), "%08X", entry.crc);
    sample.name = name;
    if (!streams.IsLittleEndian())
        return sample;
    sample.data = streams.ReadWave(entry);
    sample.executableHint = streams.File();
    sample.ReadPCWave();
    return sample;
}

void RZAudioSample::ReadPCWave()
{
    CMChunk wave = CMChunk::Leaf(WwiseMediaData, 1, std::move(data));
    wave.isLittleEndian = true;
    size_t payload = 0, payloadSize = 0;
    for (size_t at = 12; wave.data.size() - std::min(at, wave.data.size()) >= 8;)
    {
        const uint8_t* tag = wave.data.data() + at;
        at += 4;
        const size_t size = wave.Read<uint32_t>(at);
        if (size > wave.data.size() - at)
            throw std::runtime_error("RZAudioSample: truncated Wwise wave");
        if (!std::memcmp(tag, "fmt ", 4) && size >= 16)
        {
            size_t field = at;
            format.formatTag = wave.Read<uint16_t>(field);
            format.channels = wave.Read<uint16_t>(field);
            format.samplesPerSec = wave.Read<uint32_t>(field);
            format.avgBytesPerSec = wave.Read<uint32_t>(field);
            format.blockAlign = wave.Read<uint16_t>(field);
            format.bitsPerSample = wave.Read<uint16_t>(field);
        }
        else if (!std::memcmp(tag, "data", 4))
        {
            payload = at;
            payloadSize = size;
        }
        at += size + (size & 1);
    }
    if (!format.channels || format.channels > 8 || !format.samplesPerSec || !payloadSize)
        throw std::runtime_error("RZAudioSample: invalid PC Wwise wave");
    if (format.formatTag == RZWwiseVorbis::kFormatTag)
    {
        isVorbis = true;
        data = std::move(wave.data);
        return;
    }
    if (format.formatTag != 2 || format.blockAlign != format.channels * 36)
        throw std::runtime_error("RZAudioSample: unsupported Wwise codec " + std::to_string(format.formatTag));
    data = DecodeWwiseADPCM({wave.data.begin() + std::ptrdiff_t(payload),
                             wave.data.begin() + std::ptrdiff_t(payload + payloadSize)}, format.channels);
    SetPCMFormat();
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
            {
                const auto wave = ReadStreamedWave(package, mediaChunk);
                if (chunkOffset > wave.size() || payloadSize > wave.size() - chunkOffset)
                    throw std::runtime_error("RZAudioSample: truncated Streams2.dat audio payload");
                data.assign(wave.begin() + std::ptrdiff_t(chunkOffset),
                            wave.begin() + std::ptrdiff_t(chunkOffset + payloadSize));
            }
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
