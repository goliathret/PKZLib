#include "../RZWwiseVorbis.h"
#include "../../BaseUtils/BUDecompress.h"
#include "VorbisBits.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

#define STB_VORBIS_HEADER_ONLY
#define STB_VORBIS_NO_STDIO
#define STB_VORBIS_NO_PUSHDATA_API
#include "stb_vorbis.c"

namespace
{
    using VorbisBits::BitLength;
    using VorbisBits::Reader;
    using VorbisBits::Writer;

    // Fields of the Vorbis block, which follows the first 24 bytes of the fmt chunk
    struct Stream
    {
        static constexpr size_t kFormatSize = 66;

        uint16_t channels = 0;
        uint32_t sampleRate = 0;
        uint32_t averageBytes = 0;
        uint32_t frameCount = 0;
        uint32_t setupOffset = 0;
        uint32_t audioOffset = 0;
        bool shortPackets = false;
        uint8_t smallBlock = 0;
        uint8_t largeBlock = 0;
        const uint8_t* data = nullptr;
        size_t size = 0;
    };

    struct Packet
    {
        const uint8_t* data;
        size_t size;
        size_t next;
    };

    struct Modes
    {
        std::vector<bool> large;
        int bits = 0;
    };

    uint32_t Word(const uint8_t* bytes) { return BUDecompress::ReadU32(bytes, false); }
    uint16_t Half(const uint8_t* bytes) { return uint16_t(bytes[0] | bytes[1] << 8); }

    Stream ReadStream(const std::vector<uint8_t>& riff)
    {
        Stream stream;
        if (riff.size() < 12 || std::memcmp(riff.data(), "RIFF", 4) || std::memcmp(riff.data() + 8, "WAVE", 4))
            throw std::runtime_error("RZWwiseVorbis: not a RIFF wave");
        for (size_t at = 12; riff.size() - at >= 8;)
        {
            const uint8_t* chunk = riff.data() + at;
            const size_t size = Word(chunk + 4);
            at += 8;
            if (size > riff.size() - at)
                throw std::runtime_error("RZWwiseVorbis: truncated wave");
            const uint8_t* body = chunk + 8;
            if (!std::memcmp(chunk, "fmt ", 4))
            {
                if (size != Stream::kFormatSize || Half(body) != RZWwiseVorbis::kFormatTag)
                    throw std::runtime_error("RZWwiseVorbis: unsupported Vorbis header");
                stream.channels = Half(body + 2);
                stream.sampleRate = Word(body + 4);
                stream.averageBytes = Word(body + 8);
                stream.frameCount = Word(body + 24);
                const uint32_t signal = Word(body + 28);
                stream.shortPackets = signal != 0x4A && signal != 0x4B && signal != 0x69 && signal != 0x70;
                stream.setupOffset = Word(body + 40);
                stream.audioOffset = Word(body + 44);
                stream.smallBlock = body[64];
                stream.largeBlock = body[65];
            }
            else if (!std::memcmp(chunk, "data", 4))
            {
                stream.data = body;
                stream.size = size;
            }
            at += std::min(size + (size & 1), riff.size() - at);
        }
        if (!stream.channels || stream.channels > 8 || !stream.sampleRate || !stream.data || stream.smallBlock < 6 ||
            stream.largeBlock > 13 || stream.smallBlock > stream.largeBlock)
            throw std::runtime_error("RZWwiseVorbis: invalid Vorbis stream");
        return stream;
    }

    Packet ReadPacket(const Stream& stream, size_t offset)
    {
        if (offset > stream.size || stream.size - offset < 2)
            throw std::runtime_error("RZWwiseVorbis: truncated packet header");
        const size_t size = Half(stream.data + offset);
        if (size > stream.size - offset - 2)
            throw std::runtime_error("RZWwiseVorbis: truncated packet");
        return {stream.data + offset + 2, size, offset + 2 + size};
    }

    class OggWriter
    {
    public:
        void Write(const std::vector<uint8_t>& packet, uint64_t position, bool last = false)
        {
            const size_t segments = packet.size() / 255 + 1;
            for (size_t segment = 0; segment < segments;)
            {
                const size_t count = std::min<size_t>(255, segments - segment);
                const bool ends = segment + count == segments;
                const size_t start = segment * 255;
                const size_t size = ends ? packet.size() - start : count * 255;
                WritePage(packet.data() + start, size, count, ends ? position : UINT64_MAX,
                          (segment ? 1 : 0) | (sequence ? 0 : 2) | (last && ends ? 4 : 0));
                segment += count;
            }
        }

        std::vector<uint8_t> Take() { return std::move(bytes); }

    private:
        void Append(uint64_t value, int count)
        {
            for (int i = 0; i < count; ++i)
                bytes.push_back(uint8_t(value >> (i * 8)));
        }

        void WritePage(const uint8_t* data, size_t size, size_t segments, uint64_t position, int flags)
        {
            const size_t page = bytes.size();
            bytes.insert(bytes.end(), {'O', 'g', 'g', 'S', 0, uint8_t(flags)});
            Append(position, 8);
            Append(1, 4);
            Append(sequence++, 4);
            Append(0, 4);
            bytes.push_back(uint8_t(segments));
            for (size_t i = 0; i < segments; ++i)
                bytes.push_back(uint8_t(std::min<size_t>(255, size - i * 255)));
            bytes.insert(bytes.end(), data, data + size);
            const uint32_t crc = Checksum(bytes.data() + page, bytes.size() - page);
            for (int i = 0; i < 4; ++i)
                bytes[page + 22 + i] = uint8_t(crc >> (i * 8));
        }

        static uint32_t Checksum(const uint8_t* data, size_t size)
        {
            static const auto table = [] {
                std::array<uint32_t, 256> values{};
                for (uint32_t i = 0; i < 256; ++i)
                {
                    uint32_t value = i << 24;
                    for (int bit = 0; bit < 8; ++bit)
                        value = (value << 1) ^ ((value >> 31) * 0x04C11DB7u);
                    values[i] = value;
                }
                return values;
            }();
            uint32_t crc = 0;
            for (size_t i = 0; i < size; ++i)
                crc = (crc << 8) ^ table[(crc >> 24) ^ data[i]];
            return crc;
        }

        std::vector<uint8_t> bytes;
        uint32_t sequence = 0;
    };

    void WriteMagic(Writer& out, uint32_t type)
    {
        out.Write(type, 8);
        for (char letter : {'v', 'o', 'r', 'b', 'i', 's'})
            out.Write(uint8_t(letter), 8);
    }

    std::vector<uint8_t> BuildIdentification(const Stream& stream)
    {
        Writer out;
        WriteMagic(out, 1);
        out.Write(0, 32);
        out.Write(stream.channels, 8);
        out.Write(stream.sampleRate, 32);
        out.Write(0, 32);
        out.Write(stream.averageBytes * 8, 32);
        out.Write(0, 32);
        out.Write(stream.smallBlock, 4);
        out.Write(stream.largeBlock, 4);
        out.Write(1, 1);
        return out.Take();
    }

    std::vector<uint8_t> BuildComment()
    {
        Writer out;
        WriteMagic(out, 3);
        out.Write(0, 32);
        out.Write(0, 32);
        out.Write(1, 1);
        return out.Take();
    }

    void CopyFloors(Reader& in, Writer& out)
    {
        const uint32_t floors = out.Copy(in, 6) + 1;
        for (uint32_t floor = 0; floor < floors; ++floor)
        {
            out.Write(1, 16);
            std::vector<uint32_t> partitions(out.Copy(in, 5));
            uint32_t classes = 0;
            for (uint32_t& partition : partitions)
            {
                partition = out.Copy(in, 4);
                classes = std::max(classes, partition + 1);
            }
            std::vector<uint32_t> dimensions(classes);
            for (uint32_t& dimension : dimensions)
            {
                dimension = out.Copy(in, 3) + 1;
                const uint32_t subclasses = out.Copy(in, 2);
                if (subclasses)
                    out.Copy(in, 8);
                for (uint32_t i = 0; i < (1u << subclasses); ++i)
                    out.Copy(in, 8);
            }
            out.Copy(in, 2);
            const int rangeBits = int(out.Copy(in, 4));
            for (uint32_t partition : partitions)
                for (uint32_t i = 0; i < dimensions[partition]; ++i)
                    out.Copy(in, rangeBits);
        }
    }

    void CopyResidues(Reader& in, Writer& out)
    {
        const uint32_t residues = out.Copy(in, 6) + 1;
        for (uint32_t residue = 0; residue < residues; ++residue)
        {
            out.Write(in.Read(2), 16);
            for (int i = 0; i < 3; ++i)
                out.Copy(in, 24);
            std::vector<uint32_t> cascades(out.Copy(in, 6) + 1);
            out.Copy(in, 8);
            for (uint32_t& cascade : cascades)
            {
                cascade = out.Copy(in, 3);
                if (out.Copy(in, 1))
                    cascade |= out.Copy(in, 5) << 3;
            }
            for (uint32_t cascade : cascades)
                for (; cascade; cascade &= cascade - 1)
                    out.Copy(in, 8);
        }
    }

    void CopyMappings(Reader& in, Writer& out, uint32_t channels)
    {
        const uint32_t mappings = out.Copy(in, 6) + 1;
        for (uint32_t mapping = 0; mapping < mappings; ++mapping)
        {
            out.Write(0, 16);
            const uint32_t submaps = out.Copy(in, 1) ? out.Copy(in, 4) + 1 : 1;
            if (out.Copy(in, 1))
            {
                const uint32_t steps = out.Copy(in, 8) + 1;
                for (uint32_t i = 0; i < steps * 2; ++i)
                    out.Copy(in, BitLength(channels - 1));
            }
            out.Copy(in, 2);
            if (submaps > 1)
                for (uint32_t channel = 0; channel < channels; ++channel)
                    out.Copy(in, 4);
            for (uint32_t i = 0; i < submaps * 3; ++i)
                out.Copy(in, 8);
        }
    }

    std::vector<uint8_t> BuildSetup(const Stream& stream, const RZWwiseCodebooks& codebooks, Modes& modes)
    {
        const Packet packet = ReadPacket(stream, stream.setupOffset);
        Reader in(packet.data, packet.size);
        Writer out;
        WriteMagic(out, 5);
        const uint32_t books = out.Copy(in, 8) + 1;
        for (uint32_t i = 0; i < books; ++i)
        {
            const uint32_t id = in.Read(10);
            if (id >= codebooks.Count())
                throw std::runtime_error("RZWwiseVorbis: unknown codebook " + std::to_string(id));
            Reader book(codebooks.Data(id), codebooks.Size(id));
            if (!VorbisBits::CopyCodebook(book, out))
                throw std::runtime_error("RZWwiseVorbis: invalid codebook " + std::to_string(id));
        }
        out.Write(0, 6);
        out.Write(0, 16);
        CopyFloors(in, out);
        CopyResidues(in, out);
        CopyMappings(in, out, stream.channels);
        modes.large.resize(out.Copy(in, 6) + 1);
        modes.bits = BitLength(uint32_t(modes.large.size() - 1));
        for (size_t i = 0; i < modes.large.size(); ++i)
        {
            modes.large[i] = out.Copy(in, 1) != 0;
            out.Write(0, 32);
            out.Copy(in, 8);
        }
        out.Write(1, 1);
        return out.Take();
    }

    bool IsLarge(const Packet& packet, const Modes& modes, bool shortPackets)
    {
        if (!packet.size)
            return false;
        const uint32_t mode = (packet.data[0] >> (shortPackets ? 0 : 1)) & ((1u << modes.bits) - 1);
        if (mode >= modes.large.size())
            throw std::runtime_error("RZWwiseVorbis: invalid packet mode");
        return modes.large[mode];
    }

    // Short packets leave out the packet type and the window flags of their neighbours
    std::vector<uint8_t> RestorePacket(const Packet& packet, const Modes& modes, bool large, bool previous, bool next)
    {
        Writer out;
        Reader in(packet.data, packet.size);
        out.Write(0, 1);
        out.Copy(in, modes.bits);
        if (large)
        {
            out.Write(previous, 1);
            out.Write(next, 1);
        }
        out.Copy(in, 8 - modes.bits);
        for (size_t i = 1; i < packet.size; ++i)
            out.Copy(in, 8);
        return out.Take();
    }

    std::vector<uint8_t> ToBytes(const short* samples, size_t count)
    {
        std::vector<uint8_t> bytes(count * 2);
        for (size_t i = 0; i < count; ++i)
        {
            bytes[i * 2] = uint8_t(samples[i]);
            bytes[i * 2 + 1] = uint8_t(uint16_t(samples[i]) >> 8);
        }
        return bytes;
    }
}

bool VorbisBits::CopyCodebook(Reader& packed, Writer& out)
{
    const uint32_t dimensions = packed.Read(4), entries = packed.Read(14);
    if (!dimensions || !entries)
        return false;
    out.Write(0x564342, 24);
    out.Write(dimensions, 16);
    out.Write(entries, 24);
    if (out.Copy(packed, 1))
    {
        out.Copy(packed, 5);
        for (uint32_t entry = 0, length = 0; entry < entries; ++length)
        {
            entry += out.Copy(packed, BitLength(entries - entry));
            if (entry > entries || length > 32)
                return false;
        }
    }
    else
    {
        const int lengthBits = int(packed.Read(3));
        const bool sparse = out.Copy(packed, 1) != 0;
        if (!lengthBits || lengthBits > 5)
            return false;
        for (uint32_t entry = 0; entry < entries; ++entry)
            if (!sparse || out.Copy(packed, 1))
                out.Write(packed.Read(lengthBits), 5);
    }
    const uint32_t lookup = packed.Read(1);
    out.Write(lookup, 4);
    if (!lookup)
        return true;
    out.Copy(packed, 32);
    out.Copy(packed, 32);
    const int valueBits = int(out.Copy(packed, 4)) + 1;
    out.Copy(packed, 1);
    const auto fits = [&](uint64_t side) {
        uint64_t power = 1;
        for (uint32_t i = 0; i < dimensions && power <= entries; ++i)
            power *= side;
        return power <= entries;
    };
    uint32_t values = 1;
    while (fits(values + 1))
        ++values;
    for (uint32_t i = 0; i < values; ++i)
        out.Copy(packed, valueBits);
    return true;
}

std::vector<uint8_t> RZWwiseVorbis::BuildOgg(const std::vector<uint8_t>& riff, const RZWwiseCodebooks& codebooks)
{
    const Stream stream = ReadStream(riff);
    Modes modes;
    OggWriter ogg;
    ogg.Write(BuildIdentification(stream), 0);
    ogg.Write(BuildComment(), 0);
    ogg.Write(BuildSetup(stream, codebooks, modes), 0);

    uint64_t position = 0;
    size_t previousBlock = 0;
    bool previous = false;
    for (size_t offset = stream.audioOffset; offset < stream.size;)
    {
        const Packet packet = ReadPacket(stream, offset);
        const bool last = packet.next >= stream.size;
        const bool large = IsLarge(packet, modes, stream.shortPackets);
        const bool next = !last && IsLarge(ReadPacket(stream, packet.next), modes, stream.shortPackets);
        const size_t block = size_t(1) << (large ? stream.largeBlock : stream.smallBlock);
        if (previousBlock)
            position += (previousBlock + block) / 4;
        previousBlock = block;
        if (packet.size)
            ogg.Write(stream.shortPackets ? RestorePacket(packet, modes, large, previous, next)
                                          : std::vector<uint8_t>(packet.data, packet.data + packet.size),
                      last ? std::min<uint64_t>(position, stream.frameCount) : position, last);
        previous = large;
        offset = packet.next;
    }
    return ogg.Take();
}

std::vector<uint8_t> RZWwiseVorbis::DecodePCM16(const std::vector<uint8_t>& riff, const RZWwiseCodebooks& codebooks)
{
    const auto ogg = BuildOgg(riff, codebooks);
    int channels = 0, sampleRate = 0;
    short* samples = nullptr;
    const int frames = stb_vorbis_decode_memory(ogg.data(), int(ogg.size()), &channels, &sampleRate, &samples);
    const std::unique_ptr<short, decltype(&std::free)> cleanup(samples, std::free);
    if (frames <= 0 || !samples)
        throw std::runtime_error("RZWwiseVorbis: cannot decode the Vorbis stream");
    const size_t wanted = std::min<size_t>(size_t(frames), ReadStream(riff).frameCount);
    return ToBytes(samples, wanted * size_t(channels));
}
