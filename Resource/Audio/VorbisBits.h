#pragma once

#include <cstdint>
#include <stdexcept>
#include <vector>

namespace VorbisBits
{
    class Reader
    {
    public:
        Reader(const uint8_t* bytes, size_t size) : bytes(bytes), limit(size * 8) {}

        uint32_t Read(int count)
        {
            if (limit - at < size_t(count))
                throw std::runtime_error("RZWwiseVorbis: truncated packet");
            uint32_t value = 0;
            for (int i = 0; i < count; ++i, ++at)
                value |= uint32_t((bytes[at / 8] >> (at % 8)) & 1) << i;
            return value;
        }

    private:
        const uint8_t* bytes;
        size_t limit;
        size_t at = 0;
    };

    class Writer
    {
    public:
        void Write(uint32_t value, int count)
        {
            for (int i = 0; i < count; ++i, ++at)
            {
                if (at % 8 == 0)
                    bytes.push_back(0);
                bytes.back() |= uint8_t(((value >> i) & 1) << (at % 8));
            }
        }

        uint32_t Copy(Reader& reader, int count)
        {
            const uint32_t value = reader.Read(count);
            Write(value, count);
            return value;
        }

        std::vector<uint8_t> Take() { return std::move(bytes); }

    private:
        std::vector<uint8_t> bytes;
        size_t at = 0;
    };

    inline int BitLength(uint32_t value)
    {
        int length = 0;
        for (; value; value >>= 1)
            ++length;
        return length;
    }

    bool CopyCodebook(Reader& packed, Writer& out);
}
