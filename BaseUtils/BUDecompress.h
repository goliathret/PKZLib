#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <zlib.h>

struct BUCompressHeader
{
    uint32_t uiMagicNumber;
    uint32_t uiSectorSize;
    uint32_t uiTotalHeaderSize;
    uint32_t uiBigChunkSize;
    uint64_t uiCompDataSize;
    uint64_t uiUncompFileSize;
    uint32_t uiNbSectorsCompData;
    uint32_t uiPadding;
    bool bigEndian = true;
    bool wideOffsets = false;
    bool lookupFirst = false;
};

class BUDecompress
{
public:
    static constexpr uint32_t kMagic = 0xBABEB1B0u;
    static constexpr uint32_t kDefaultSectorSize = 0x8000;
    static constexpr uint32_t kDefaultBigChunkSize = 0x40000;

    BUCompressHeader mCompHeader{};
    uint32_t muiNbSectors = 0;
    std::vector<uint64_t> mSectorTable;
    std::vector<uint32_t> mLookup;
    std::vector<uint8_t>* mpDecompBuffer = nullptr;
    uint32_t muiDecompSize = 0;
    bool mbCopy = false;
    bool mbBigEndian32 = true;

    uint32_t GetNbSectors() const { return muiNbSectors; }
    const uint64_t* GetSectorTable() const { return mSectorTable.data(); }
    uint32_t GetDecompSize() const { return muiDecompSize; }
    bool GetCopy() const { return mbCopy; }

    static uint32_t ReadU32(const uint8_t* p, bool bigEndian)
    {
        return bigEndian ? (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | p[3]
                         : (uint32_t(p[3]) << 24) | (uint32_t(p[2]) << 16) | (uint32_t(p[1]) << 8) | p[0];
    }
    static uint64_t ReadU64(const uint8_t* p, bool bigEndian)
    {
        return bigEndian ? (uint64_t(ReadU32(p, true)) << 32) | ReadU32(p + 4, true)
                         : (uint64_t(ReadU32(p + 4, false)) << 32) | ReadU32(p, false);
    }

    static bool IsCompressed(const uint8_t* file, size_t size)
    {
        if (size < 28)
            return false;
        return ReadU32(file, true) == kMagic || ReadU32(file, false) == kMagic;
    }

    void ParseHeader(const uint8_t* file, size_t size)
    {
        if (size < 28)
            throw std::runtime_error("BUDecompress: file too small for a header");
        const bool bigEndian = ReadU32(file, true) == kMagic;
        if (!bigEndian && ReadU32(file, false) != kMagic)
            throw std::runtime_error("BUDecompress: bad magic");
        mCompHeader = {};
        mCompHeader.uiMagicNumber = kMagic;
        mCompHeader.bigEndian = bigEndian;
        mbBigEndian32 = bigEndian;
        mCompHeader.uiSectorSize = ReadU32(file + 4, bigEndian);
        mCompHeader.uiTotalHeaderSize = ReadU32(file + 8, bigEndian);
        mCompHeader.uiBigChunkSize = ReadU32(file + 12, bigEndian);
        if (!mCompHeader.uiSectorSize || mCompHeader.uiTotalHeaderSize > size)
            throw std::runtime_error("BUDecompress: bad header sizes");
        if (!bigEndian && (ReadTables(file, size, true, false) || ReadTables(file, size, true, true)))
            return;
        if (ReadTables(file, size, false, false) || ReadTables(file, size, false, true))
            return;
        if (bigEndian && ReadTables(file, size, true, true))
            return;
        throw std::runtime_error("BUDecompress: invalid sector or lookup tables");
    }

private:
    bool ReadTables(const uint8_t* container, size_t containerSize, bool wideOffsets, bool lookupFirst)
    {
        const bool bigEndian = mCompHeader.bigEndian;
        const size_t fixedHeaderSize = wideOffsets ? 40 : 28;
        const size_t sectorEndSize = wideOffsets ? 8 : 4;
        if (containerSize < fixedHeaderSize)
            return false;
        const uint64_t compressedSize = wideOffsets ? ReadU64(container + 16, bigEndian)
                                                    : ReadU32(container + 20, bigEndian);
        const uint64_t uncompressedSize = wideOffsets ? ReadU64(container + 24, bigEndian)
                                                      : ReadU32(container + 24, bigEndian);
        const uint32_t sectorCount = ReadU32(container + (wideOffsets ? 32 : 16), bigEndian);
        const uint32_t sectorSize = mCompHeader.uiSectorSize;
        const uint64_t headerSize = mCompHeader.uiTotalHeaderSize;
        if (headerSize < fixedHeaderSize || compressedSize > containerSize - headerSize ||
            sectorCount != (compressedSize + sectorSize - 1) / sectorSize)
            return false;
        const uint64_t lookupCount = uncompressedSize / sectorSize + (uncompressedSize % sectorSize != 0);
        if (lookupCount > headerSize / 4 || sectorCount > headerSize / sectorEndSize)
            return false;
        const size_t lookupOffset = lookupFirst ? fixedHeaderSize : fixedHeaderSize + size_t(sectorCount) * sectorEndSize;
        const size_t lookupEnd = lookupOffset + size_t(lookupCount) * sizeof(uint32_t);
        const size_t sectorEndsOffset = lookupFirst ? AlignTo(lookupEnd, sectorEndSize) : fixedHeaderSize;
        if (lookupEnd > headerSize || sectorEndsOffset + size_t(sectorCount) * sectorEndSize > headerSize)
            return false;
        std::vector<uint64_t> sectorEnds;
        sectorEnds.reserve(sectorCount);
        uint64_t previousEnd = 0;
        for (uint32_t sectorIndex = 0; sectorIndex < sectorCount; ++sectorIndex)
        {
            const auto* entryBytes = container + sectorEndsOffset + size_t(sectorIndex) * sectorEndSize;
            const uint64_t sectorEnd = wideOffsets ? ReadU64(entryBytes, bigEndian) : ReadU32(entryBytes, bigEndian);
            if (sectorEnd <= previousEnd || sectorEnd > uncompressedSize)
                return false;
            sectorEnds.push_back(sectorEnd);
            previousEnd = sectorEnd;
        }
        if (previousEnd != uncompressedSize)
            return false;
        std::vector<uint32_t> sectorLookup;
        sectorLookup.reserve(static_cast<size_t>(lookupCount));
        for (uint64_t lookupIndex = 0; lookupIndex < lookupCount; ++lookupIndex)
        {
            const auto sectorIndex = ReadU32(container + lookupOffset + size_t(lookupIndex) * 4, bigEndian);
            if (sectorIndex >= sectorCount)
                return false;
            sectorLookup.push_back(sectorIndex);
        }
        mSectorTable = std::move(sectorEnds);
        mLookup = std::move(sectorLookup);
        muiNbSectors = sectorCount;
        muiDecompSize = static_cast<uint32_t>(uncompressedSize);
        mCompHeader.uiCompDataSize = compressedSize;
        mCompHeader.uiUncompFileSize = uncompressedSize;
        mCompHeader.uiNbSectorsCompData = sectorCount;
        mCompHeader.uiPadding = wideOffsets ? ReadU32(container + 36, bigEndian) : 0;
        mCompHeader.wideOffsets = wideOffsets;
        mCompHeader.lookupFirst = lookupFirst;
        mbBigEndian32 = bigEndian && !wideOffsets;
        return true;
    }

    static constexpr size_t AlignTo(size_t offset, size_t alignment)
    {
        return (offset + alignment - 1) / alignment * alignment;
    }

    friend class BUCompress;

public:
    uint64_t SectorStart(uint32_t sector) const { return sector ? mSectorTable[sector - 1] : 0; }
    uint64_t SectorEnd(uint32_t sector) const { return mSectorTable[sector]; }

    size_t DecompressSector(const uint8_t* container, size_t containerSize, uint32_t sectorIndex,
                            uint8_t* output, size_t outputCapacity) const
    {
        if (sectorIndex >= muiNbSectors)
            throw std::runtime_error("BUDecompress: sector out of range");
        const uint64_t expectedSize = SectorEnd(sectorIndex) - SectorStart(sectorIndex);
        if (expectedSize > outputCapacity)
            throw std::runtime_error("BUDecompress: output buffer too small for the sector");

        const uint64_t inputOffset = uint64_t(mCompHeader.uiTotalHeaderSize) +
                                     uint64_t(sectorIndex) * mCompHeader.uiSectorSize;
        if (inputOffset >= containerSize)
            throw std::runtime_error("BUDecompress: sector beyond the file");
        const size_t availableInput =
            static_cast<size_t>(std::min<uint64_t>(mCompHeader.uiSectorSize, containerSize - inputOffset));

        z_stream stream{};
        if (inflateInit(&stream) != Z_OK)
            throw std::runtime_error("BUDecompress: inflateInit failed");
        stream.next_in = const_cast<Bytef*>(container + inputOffset);
        stream.avail_in = static_cast<uInt>(availableInput);
        stream.next_out = output;
        stream.avail_out = static_cast<uInt>(expectedSize);

        int result = Z_OK;
        while (result == Z_OK && stream.avail_in && stream.avail_out)
            result = inflate(&stream, Z_NO_FLUSH);
        const size_t decodedSize = stream.total_out;
        inflateEnd(&stream);
        if (decodedSize < expectedSize)
            throw std::runtime_error("BUDecompress: sector " + std::to_string(sectorIndex) + " produced " +
                                     std::to_string(decodedSize) + " bytes, table expects " + std::to_string(expectedSize) +
                                     " (zlib rc " + std::to_string(result) + ")");
        return static_cast<size_t>(expectedSize);
    }

    static std::vector<uint8_t> Decompress(const uint8_t* container, size_t containerSize)
    {
        BUDecompress decoder;
        decoder.ParseHeader(container, containerSize);
        return decoder.DecodeSectors(container, containerSize);
    }

    static std::vector<uint8_t> Decompress(const std::vector<uint8_t>& file)
    {
        return Decompress(file.data(), file.size());
    }

private:
    friend class PKPackage;

    std::vector<uint8_t> DecodeSectors(const uint8_t* container, size_t containerSize) const
    {
        if (mCompHeader.uiUncompFileSize > SIZE_MAX)
            throw std::runtime_error("BUDecompress: uncompressed data exceeds addressable memory");
        std::vector<uint8_t> output(static_cast<size_t>(mCompHeader.uiUncompFileSize));
        const uint32_t n = muiNbSectors;
        if (n == 0)
            return output;

        unsigned threads = std::thread::hardware_concurrency();
        if (threads < 2 || n < 8)
        {
            z_stream strm{};
            if (inflateInit(&strm) != Z_OK)
                throw std::runtime_error("BUDecompress: inflateInit failed");
            for (uint32_t i = 0; i < n; ++i)
            {
                const uint64_t outOff = SectorStart(i);
                const uint64_t expected = SectorEnd(i) - outOff;
                const uint64_t inOff = uint64_t(mCompHeader.uiTotalHeaderSize) + uint64_t(i) * mCompHeader.uiSectorSize;
                if (inOff >= containerSize)
                {
                    inflateEnd(&strm);
                    throw std::runtime_error("BUDecompress: sector beyond the file");
                }
                const size_t availIn = static_cast<size_t>(std::min<uint64_t>(mCompHeader.uiSectorSize, containerSize - inOff));
                if (inflateReset(&strm) != Z_OK)
                {
                    inflateEnd(&strm);
                    throw std::runtime_error("BUDecompress: inflateReset failed");
                }
                strm.next_in = const_cast<Bytef*>(container + inOff);
                strm.avail_in = static_cast<uInt>(availIn);
                strm.next_out = output.data() + outOff;
                strm.avail_out = static_cast<uInt>(expected);
                int rc = Z_OK;
                while (rc == Z_OK && strm.avail_in && strm.avail_out)
                    rc = inflate(&strm, Z_NO_FLUSH);
                if (strm.total_out < expected)
                {
                    inflateEnd(&strm);
                    throw std::runtime_error("BUDecompress: sector under-produced");
                }
            }
            inflateEnd(&strm);
            return output;
        }

        std::atomic<bool> failed{false};
        std::string errorMsg;
        std::vector<std::thread> workers;
        const uint32_t per = (n + threads - 1) / threads;
        for (unsigned t = 0; t < threads; ++t)
        {
            const uint32_t begin = t * per;
            if (begin >= n)
                break;
            const uint32_t end = std::min(begin + per, n);
            workers.emplace_back([&, begin, end]() {
                z_stream strm{};
                if (inflateInit(&strm) != Z_OK)
                {
                    failed = true;
                    return;
                }
                for (uint32_t i = begin; i < end && !failed; ++i)
                {
                    const uint64_t outOff = SectorStart(i);
                    const uint64_t expected = SectorEnd(i) - outOff;
                    const uint64_t inOff = uint64_t(mCompHeader.uiTotalHeaderSize) + uint64_t(i) * mCompHeader.uiSectorSize;
                    if (inOff >= containerSize)
                    {
                        failed = true;
                        break;
                    }
                    const size_t availIn = static_cast<size_t>(std::min<uint64_t>(mCompHeader.uiSectorSize, containerSize - inOff));
                    if (inflateReset(&strm) != Z_OK)
                    {
                        failed = true;
                        break;
                    }
                    strm.next_in = const_cast<Bytef*>(container + inOff);
                    strm.avail_in = static_cast<uInt>(availIn);
                    strm.next_out = output.data() + outOff;
                    strm.avail_out = static_cast<uInt>(expected);
                    int rc = Z_OK;
                    while (rc == Z_OK && strm.avail_in && strm.avail_out)
                        rc = inflate(&strm, Z_NO_FLUSH);
                    if (strm.total_out < expected)
                    {
                        failed = true;
                        break;
                    }
                }
                inflateEnd(&strm);
            });
        }
        for (auto& w : workers)
            w.join();
        if (failed)
            throw std::runtime_error("BUDecompress: parallel decompress failed");
        return output;
    }

public:
    void DecompressInto(const uint8_t* file, size_t size, std::vector<uint8_t>& out)
    {
        out = Decompress(file, size);
        mpDecompBuffer = &out;
        muiDecompSize = static_cast<uint32_t>(out.size());
    }
};

struct BUCompressOptions
{
    uint32_t sectorSize = BUDecompress::kDefaultSectorSize;
    uint32_t bigChunkSize = BUDecompress::kDefaultBigChunkSize;
    int level = Z_BEST_SPEED;
    bool bigEndian32 = true;
    bool wideOffsets = true;
    bool lookupFirst = false;
    bool wideBigEndian = false;
};

class BUCompress
{
public:
    using Options = BUCompressOptions;

    static constexpr uint8_t kChunkPadding = 0xDA;

    static std::vector<uint8_t> Compress(const uint8_t* input, size_t inputSize, const Options& options = Options())
    {
        if (options.sectorSize < 1024 || options.bigChunkSize < options.sectorSize)
            throw std::runtime_error("BUCompress: bad options");

        std::vector<std::vector<uint8_t>> sectors;
        std::vector<uint64_t> sectorEnds;
        std::vector<uint8_t> inflateBuffer(options.bigChunkSize);
        size_t lastSectorSize = 0;
        uint32_t maxUncompressedSectorSize = 0;
        for (size_t inputOffset = 0; inputOffset < inputSize;)
        {
            const size_t chunkSize = std::min<size_t>(options.bigChunkSize, inputSize - inputOffset);
            Sector sector = PackSector(input + inputOffset, chunkSize, inputOffset + chunkSize == inputSize,
                                       options, inflateBuffer);
            inputOffset += sector.input;
            sectorEnds.push_back(inputOffset);
            maxUncompressedSectorSize = std::max(maxUncompressedSectorSize, static_cast<uint32_t>(sector.input));
            lastSectorSize = sector.used;
            sectors.push_back(std::move(sector.bytes));
        }

        const uint32_t sectorCount = static_cast<uint32_t>(sectors.size());
        const uint64_t lookupCount = (uint64_t(inputSize) + options.sectorSize - 1) / options.sectorSize;
        std::vector<uint32_t> sectorLookup(static_cast<size_t>(lookupCount));
        {
            uint32_t sectorIndex = 0;
            for (uint64_t lookupIndex = 0; lookupIndex < lookupCount; ++lookupIndex)
            {
                const uint64_t lastByte = std::min<uint64_t>((lookupIndex + 1) * options.sectorSize, inputSize) - 1;
                while (sectorIndex + 1 < sectorCount && sectorEnds[sectorIndex] <= lastByte)
                    ++sectorIndex;
                sectorLookup[static_cast<size_t>(lookupIndex)] = sectorIndex;
            }
        }

        const bool bigEndian = options.wideBigEndian || options.bigEndian32;
        const bool wideOffsets = options.wideBigEndian || (!bigEndian && options.wideOffsets);
        const bool lookupFirst = options.wideBigEndian || options.lookupFirst;
        const size_t fixedHeaderSize = wideOffsets ? 40 : 28;
        const size_t sectorEndSize = wideOffsets ? 8 : 4;
        const size_t lookupSize = sectorLookup.size() * sizeof(uint32_t);
        const size_t sectorEndsOffset = lookupFirst ? BUDecompress::AlignTo(fixedHeaderSize + lookupSize, sectorEndSize)
                                                    : fixedHeaderSize;
        const size_t reservedSectorEnds =
            options.wideBigEndian ? std::max(sectorLookup.size(), sectors.size()) : sectors.size();
        const size_t tablesEndOffset = sectorEndsOffset + reservedSectorEnds * sectorEndSize +
                                       (lookupFirst ? 0 : lookupSize);
        const uint64_t headerSize = BUDecompress::AlignTo(tablesEndOffset, options.sectorSize);

        const uint64_t compressedSize = sectorCount ? uint64_t(sectorCount - 1) * options.sectorSize + lastSectorSize : 0;

        std::vector<uint8_t> container;
        container.reserve(static_cast<size_t>(headerSize + uint64_t(sectorCount) * options.sectorSize));
        auto writeU32 = [&](uint32_t value) {
            if (bigEndian)
                container.insert(container.end(),
                                 {uint8_t(value >> 24), uint8_t(value >> 16), uint8_t(value >> 8), uint8_t(value)});
            else
                container.insert(container.end(),
                                 {uint8_t(value), uint8_t(value >> 8), uint8_t(value >> 16), uint8_t(value >> 24)});
        };
        auto writeU64 = [&](uint64_t value) {
            const auto high = static_cast<uint32_t>(value >> 32);
            const auto low = static_cast<uint32_t>(value);
            writeU32(bigEndian ? high : low);
            writeU32(bigEndian ? low : high);
        };

        writeU32(BUDecompress::kMagic);
        writeU32(options.sectorSize);
        writeU32(static_cast<uint32_t>(headerSize));
        writeU32(sectorCount ? maxUncompressedSectorSize : options.sectorSize);
        if (!wideOffsets)
        {
            writeU32(sectorCount);
            writeU32(static_cast<uint32_t>(compressedSize));
            writeU32(static_cast<uint32_t>(inputSize));
        }
        else
        {
            writeU64(compressedSize);
            writeU64(inputSize);
            writeU32(sectorCount);
            writeU32(0);
        }
        auto writeSectorEnds = [&] {
            for (uint64_t value : sectorEnds)
                if (wideOffsets)
                    writeU64(value);
                else
                    writeU32(static_cast<uint32_t>(value));
        };
        if (lookupFirst)
        {
            for (uint32_t value : sectorLookup)
                writeU32(value);
            container.resize(sectorEndsOffset, 0xAA);
            writeSectorEnds();
        }
        else
        {
            writeSectorEnds();
            for (uint32_t value : sectorLookup)
                writeU32(value);
        }
        container.resize(tablesEndOffset, 0);
        container.resize(static_cast<size_t>(headerSize), options.wideBigEndian ? 0xAA : 0);
        if (options.wideBigEndian && !sectors.empty())
            std::fill(sectors.back().begin() + lastSectorSize, sectors.back().end(), kChunkPadding);
        for (const auto& sectorBytes : sectors)
            container.insert(container.end(), sectorBytes.begin(), sectorBytes.end());
        return container;
    }

    static std::vector<uint8_t> Compress(const std::vector<uint8_t>& data, const Options& opt = Options())
    {
        return Compress(data.data(), data.size(), opt);
    }

private:
    static constexpr long kSymbolsPerBlock = (1L << (8 + 6)) - 1;   // zlib's lit_bufsize - 1 at memLevel 8

    struct Sector
    {
        std::vector<uint8_t> bytes;
        size_t input = 0;
        size_t used = 0;
    };

    static Sector PackSector(const uint8_t* data, size_t chunk, bool endsFile, const Options& opt,
                             std::vector<uint8_t>& inflated)
    {
        const size_t cap = size_t(opt.sectorSize) + 16;
        std::vector<uint8_t> stream = DeflateChunk(data, chunk, opt.level, cap, false);
        if (stream.size() < cap && EndsWithFullBlock(stream))
            stream = DeflateChunk(data, chunk, opt.level, cap, true);

        Sector sector;
        sector.used = std::min<size_t>(stream.size(), opt.sectorSize);
        if (stream.size() <= opt.sectorSize)
        {
            sector.input = chunk;
            stream.resize(opt.sectorSize, endsFile ? uint8_t(0) : kChunkPadding);
        }
        else
        {
            stream.resize(opt.sectorSize);
            sector.input = InflatableSize(stream, inflated) & ~size_t(3);
            if (!sector.input)
                throw std::runtime_error("BUCompress: a sector holds less than 4 bytes of input");
        }
        sector.bytes = std::move(stream);
        return sector;
    }

    static std::vector<uint8_t> DeflateChunk(const uint8_t* data, size_t size, int level, size_t cap, bool emptyBlock)
    {
        std::vector<uint8_t> out(cap);
        z_stream strm{};
        if (deflateInit(&strm, level) != Z_OK)
            throw std::runtime_error("BUCompress: deflateInit failed");
        strm.next_in = const_cast<Bytef*>(data);
        strm.avail_in = static_cast<uInt>(size);
        strm.next_out = out.data();
        strm.avail_out = static_cast<uInt>(out.size());
        int rc = deflate(&strm, emptyBlock ? Z_PARTIAL_FLUSH : Z_SYNC_FLUSH);
        if (emptyBlock && rc == Z_OK && strm.avail_out)
            rc = deflate(&strm, Z_SYNC_FLUSH);
        out.resize(out.size() - strm.avail_out);
        deflateEnd(&strm);
        if (rc != Z_OK && rc != Z_BUF_ERROR)
            throw std::runtime_error("BUCompress: deflate failed");
        return out;
    }

    static size_t InflatableSize(const std::vector<uint8_t>& stream, std::vector<uint8_t>& out)
    {
        z_stream strm{};
        if (inflateInit(&strm) != Z_OK)
            throw std::runtime_error("BUCompress: inflateInit failed");
        strm.next_in = const_cast<Bytef*>(stream.data());
        strm.avail_in = static_cast<uInt>(stream.size());
        strm.next_out = out.data();
        strm.avail_out = static_cast<uInt>(out.size());
        int rc = Z_OK;
        while (rc == Z_OK && strm.avail_in && strm.avail_out)
            rc = inflate(&strm, Z_NO_FLUSH);
        const size_t produced = strm.total_out;
        inflateEnd(&strm);
        return produced;
    }

    static bool EndsWithFullBlock(const std::vector<uint8_t>& stream)
    {
        static const uint8_t kLengthExtra[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                  2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
        static const uint8_t kDistanceExtra[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6,
                                                    6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
        static const uint8_t kCodeLengthOrder[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
        BitReader br{ stream.data(), stream.size() };
        try
        {
            br.Bits(16);
            long lastSymbols = -1;
            for (;;)
            {
                const uint32_t last = br.Bits(1);
                const uint32_t type = br.Bits(2);
                long symbols = -1;
                if (type == 0)
                {
                    br.pos = (br.pos + 7) & ~size_t(7);
                    const uint32_t len = br.Bits(16);
                    br.Bits(16);
                    if (len == 0)
                        return lastSymbols == kSymbolsPerBlock;
                    br.pos += size_t(len) * 8;
                }
                else if (type == 1 || type == 2)
                {
                    uint8_t lengths[320] = {};
                    int nlen = 288, ndist = 30;
                    if (type == 1)
                    {
                        std::fill(lengths, lengths + 144, uint8_t(8));
                        std::fill(lengths + 144, lengths + 256, uint8_t(9));
                        std::fill(lengths + 256, lengths + 280, uint8_t(7));
                        std::fill(lengths + 280, lengths + 288, uint8_t(8));
                        std::fill(lengths + 288, lengths + 318, uint8_t(5));
                    }
                    else
                    {
                        nlen = static_cast<int>(br.Bits(5)) + 257;
                        ndist = static_cast<int>(br.Bits(5)) + 1;
                        const int ncode = static_cast<int>(br.Bits(4)) + 4;
                        uint8_t codeLengths[19] = {};
                        for (int i = 0; i < ncode; ++i)
                            codeLengths[kCodeLengthOrder[i]] = static_cast<uint8_t>(br.Bits(3));
                        const Huffman lencode(codeLengths, 19);
                        for (int i = 0; i < nlen + ndist;)
                        {
                            const int s = lencode.Decode(br);
                            int repeat = 1;
                            uint8_t value = static_cast<uint8_t>(s);
                            if (s == 16)
                            {
                                if (i == 0)
                                    return false;
                                value = lengths[i - 1];
                                repeat = 3 + static_cast<int>(br.Bits(2));
                            }
                            else if (s == 17 || s == 18)
                            {
                                value = 0;
                                repeat = s == 17 ? 3 + static_cast<int>(br.Bits(3)) : 11 + static_cast<int>(br.Bits(7));
                            }
                            if (i + repeat > nlen + ndist)
                                return false;
                            while (repeat--)
                                lengths[i++] = value;
                        }
                    }
                    const Huffman lit(lengths, nlen), dist(lengths + nlen, ndist);
                    for (symbols = 0;; ++symbols)
                    {
                        const int s = lit.Decode(br);
                        if (s == 256)
                            break;
                        if (s > 256)
                        {
                            if (s > 285)
                                return false;
                            br.Bits(kLengthExtra[s - 257]);
                            const int d = dist.Decode(br);
                            if (d > 29)
                                return false;
                            br.Bits(kDistanceExtra[d]);
                        }
                    }
                }
                else
                    return false;
                if (last)
                    return false;
                lastSymbols = symbols;
            }
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    struct BitReader
    {
        const uint8_t* data;
        size_t size;
        size_t pos = 0;

        uint32_t Bits(int n)
        {
            if (pos + size_t(n) > size * 8)
                throw std::out_of_range("BitReader: past the end");
            uint32_t v = 0;
            for (int i = 0; i < n; ++i, ++pos)
                v |= uint32_t((data[pos >> 3] >> (pos & 7)) & 1) << i;
            return v;
        }
    };

    struct Huffman
    {
        uint16_t count[16] = {};
        std::vector<uint16_t> symbol;

        Huffman(const uint8_t* lengths, int n) : symbol(size_t(n))
        {
            for (int s = 0; s < n; ++s)
                ++count[lengths[s]];
            uint16_t offs[16] = {};
            for (int len = 1; len < 15; ++len)
                offs[len + 1] = static_cast<uint16_t>(offs[len] + count[len]);
            for (int s = 0; s < n; ++s)
                if (lengths[s])
                    symbol[offs[lengths[s]]++] = static_cast<uint16_t>(s);
        }

        int Decode(BitReader& br) const
        {
            int code = 0, first = 0, index = 0;
            for (int len = 1; len < 16; ++len)
            {
                code |= static_cast<int>(br.Bits(1));
                if (code - count[len] < first)
                    return symbol[size_t(index + (code - first))];
                index += count[len];
                first = (first + count[len]) << 1;
                code <<= 1;
            }
            throw std::runtime_error("BUCompress: bad Huffman code");
        }
    };
};
