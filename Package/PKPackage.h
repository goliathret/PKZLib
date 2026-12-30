#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

#include "../BaseUtils/BUDecompress.h"
#include "CMChunk.h"

class PKPackage
{
public:
    std::vector<CMChunk> rootChunks;
    std::vector<uint8_t> tailBytes;
    std::vector<std::string> warnings;
    bool isLittleEndian = false;
    std::filesystem::path sourcePath;

    bool wasCompressed = false;
    BUCompressHeader compressHeader{};

public:
    PKPackage() = default;

    CMChunk& insert(CMChunk chunk) &
    {
        if (chunk.data.empty() && chunk.children.empty())
            chunk.isLittleEndian = isLittleEndian;
        rootChunks.push_back(std::move(chunk));
        return rootChunks.back();
    }

    CMChunk& last() &
    {
        if (rootChunks.empty())
            throw std::out_of_range("PKPackage has no rootChunks");
        return rootChunks.back();
    }

    const CMChunk& last() const &
    {
        if (rootChunks.empty())
            throw std::out_of_range("PKPackage has no rootChunks");
        return rootChunks.back();
    }

    const CMChunk& last() const && = delete;

    uint64_t GetPackageSize() const
    {
        uint64_t total = tailBytes.size();
        for (const auto& c : rootChunks)
            total += c.SerializedSize();
        return total;
    }

    void ReadFromFile(const std::string& filePath)
    {
        std::ifstream file(filePath, std::ios::binary);
        if (!file.is_open())
            throw std::runtime_error("Failed to open package file: " + filePath);
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        file.close();
        ReadFromMemory(bytes);
        sourcePath = filePath;
    }

    void ReadFromMemory(const std::vector<uint8_t>& bytes)
    {
        sourcePath.clear();
        wasCompressed = BUDecompress::IsCompressed(bytes.data(), bytes.size());
        if (wasCompressed)
        {
            const auto raw = Unpack(bytes);
            ParseChunks(raw.data(), raw.size());
        }
        else
        {
            ParseChunks(bytes.data(), bytes.size());
        }
    }

    void ReadFromMemoryAutoEndian(const std::vector<uint8_t>& bytes)
    {
        sourcePath.clear();
        std::vector<uint8_t> decompressed;
        const std::vector<uint8_t>* raw = &bytes;
        wasCompressed = BUDecompress::IsCompressed(bytes.data(), bytes.size());
        if (wasCompressed)
        {
            decompressed = Unpack(bytes);
            raw = &decompressed;
        }
        if (raw->size() >= 12)
        {
            const uint32_t big = BUDecompress::ReadU32(raw->data(), true) & CMChunk::kIdMask;
            const uint32_t little = BUDecompress::ReadU32(raw->data(), false) & CMChunk::kIdMask;
            if (big == Root || little == Root)
            {
                isLittleEndian = little == Root;
                ParseChunks(raw->data(), raw->size());
                return;
            }
        }
        isLittleEndian = false;
        try
        {
            ParseChunks(raw->data(), raw->size());
            if (!rootChunks.empty() && rootChunks.front().GetMaskedID() != 0)
                return;
        }
        catch (const std::exception&)
        {
        }
        isLittleEndian = true;
        ParseChunks(raw->data(), raw->size());
    }

private:
    std::vector<uint8_t> Unpack(const std::vector<uint8_t>& bytes)
    {
        BUDecompress decoder;
        decoder.ParseHeader(bytes.data(), bytes.size());
        compressHeader = decoder.mCompHeader;
        return decoder.DecodeSectors(bytes.data(), bytes.size());
    }

public:
    std::vector<uint8_t> Serialize() const
    {
        std::vector<uint8_t> bytes;
        const uint64_t size = GetPackageSize();
        if (size > bytes.max_size())
            throw std::length_error("Package exceeds addressable memory");
        bytes.reserve(static_cast<size_t>(size));
        for (const auto& chunk : rootChunks)
            chunk.Write(bytes, isLittleEndian);
        bytes.insert(bytes.end(), tailBytes.begin(), tailBytes.end());
        return bytes;
    }

    void WriteToFile(const std::string& filePath, bool compress = false,
                     const BUCompress::Options& options = BUCompress::Options()) const
    {
        std::vector<uint8_t> bytes = Serialize();
        if (compress)
            bytes = BUCompress::Compress(bytes, options);
        std::ofstream file(filePath, std::ios::binary);
        if (!file.is_open())
            throw std::runtime_error("Failed to open package file for writing: " + filePath);
        file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        if (!file)
            throw std::runtime_error("Failed writing package file: " + filePath);
        file.close();
    }

    BUCompress::Options ContainerOptions() const
    {
        BUCompress::Options options;
        if (wasCompressed)
        {
            options.sectorSize = compressHeader.uiSectorSize;
            options.bigChunkSize = std::max(compressHeader.uiBigChunkSize, compressHeader.uiSectorSize);
            options.bigEndian32 = compressHeader.bigEndian;
            options.wideOffsets = compressHeader.wideOffsets;
            options.lookupFirst = compressHeader.lookupFirst;
            options.wideBigEndian = compressHeader.bigEndian && compressHeader.wideOffsets;
        }
        return options;
    }

    void ComputeLengths()
    {
        for (auto& root : rootChunks)
            root.ComputeLength();
    }

    const CMChunk* FindRootAtOffset(uint64_t fileOffset) const
    {
        for (const auto& root : rootChunks)
        {
            if (root.offset == fileOffset)
                return &root;
            if (root.GetMaskedID() == Root)
                for (const auto& child : root.children)
                    if (child.offset == fileOffset)
                        return &child;
        }
        return nullptr;
    }

    CMChunk* FindRootAtOffset(uint64_t fileOffset)
    {
        return const_cast<CMChunk*>(static_cast<const PKPackage&>(*this).FindRootAtOffset(fileOffset));
    }

    template<typename Predicate>
    const CMChunk* FindChunkIf(Predicate&& matches) const
    {
        for (const auto& root : rootChunks)
        {
            if (matches(root))
                return &root;
            if (const CMChunk* found = root.FindDescendantIf(matches))
                return found;
        }
        return nullptr;
    }

    const CMChunk* FindChunk(uint32_t type) const
    {
        return FindChunkIf([type](const CMChunk& chunk) { return chunk.GetMaskedID() == (type & CMChunk::kIdMask); });
    }

    template<typename Visitor>
    void ForEachChunk(Visitor&& visit) const
    {
        for (const auto& root : rootChunks)
        {
            visit(root);
            root.ForEachDescendant(visit);
        }
    }

    CMChunk* FindRoot(uint32_t type)
    {
        for (auto& c : rootChunks)
            if (c.GetMaskedID() == (type & CMChunk::kIdMask))
                return &c;
        return nullptr;
    }
    const CMChunk* FindRoot(uint32_t type) const
    {
        for (const auto& c : rootChunks)
            if (c.GetMaskedID() == (type & CMChunk::kIdMask))
                return &c;
        return nullptr;
    }

private:
    static constexpr size_t kChunkHeaderSize = 12;
    static constexpr uint32_t kResourceHeaderSize = 88;
    static constexpr uint32_t kDdsMagic = 0x20534444;

    void ParseChunks(const uint8_t* data, size_t size)
    {
        rootChunks.clear();
        tailBytes.clear();
        warnings.clear();
        size_t pos = 0;
        while (pos < size)
        {
            if (size - pos < kChunkHeaderSize || IsZeroRun(data + pos, kChunkHeaderSize))
            {
                tailBytes.assign(data + pos, data + size);
                break;
            }
            CMChunk chunk;
            if (RecoverLegacyPCTexturePost(data, size, pos, chunk))
                warnings.push_back("Recovered a malformed texture container length at " +
                                   std::to_string(pos));
            else
            {
                const uint32_t id = BUDecompress::ReadU32(data + pos, !isLittleEndian);
                const bool wide = (id >> 24) == 0x80;
                const size_t headerSize = wide ? kChunkHeaderSize + 4 : kChunkHeaderSize;
                if (size - pos < headerSize)
                    throw std::runtime_error("Truncated chunk header at file offset " + std::to_string(pos));
                const uint64_t length = wide ? BUDecompress::ReadU64(data + pos + 8, !isLittleEndian)
                                             : BUDecompress::ReadU32(data + pos + 8, !isLittleEndian);
                if (length > size - pos - headerSize)
                    throw std::runtime_error("Chunk at file offset " + std::to_string(pos) +
                                             " extends beyond the end of the file");
                chunk = CMChunk::Read(data + pos, size - pos, isLittleEndian);
                chunk.offset = pos;
            }
            pos += static_cast<size_t>(chunk.HeaderSize() + chunk.length);
            rootChunks.push_back(std::move(chunk));
        }
    }

    bool RecoverLegacyPCTexturePost(const uint8_t* data, size_t size, size_t pos, CMChunk& result)
    {
        if (!isLittleEndian || size - pos < 2 * kChunkHeaderSize ||
            BUDecompress::ReadU32(data + pos, false) != Gen_PostLoadData ||
            BUDecompress::ReadU32(data + pos + 4, false) >> 16 != 1)
            return false;
        const uint32_t declared = BUDecompress::ReadU32(data + pos + 8, false);
        if (declared <= size - pos - kChunkHeaderSize)
            return false;
        const size_t header = pos + kChunkHeaderSize;
        if (BUDecompress::ReadU32(data + header, false) != GenSub_ResourceHeader ||
            BUDecompress::ReadU32(data + header + 4, false) != 3 ||
            BUDecompress::ReadU32(data + header + 8, false) != kResourceHeaderSize ||
            size - header < 2 * kChunkHeaderSize + kResourceHeaderSize)
            return false;
        const size_t texture = header + kChunkHeaderSize + kResourceHeaderSize;
        if (BUDecompress::ReadU32(data + texture, false) != Texture_Data ||
            BUDecompress::ReadU32(data + texture + 4, false) != 5)
            return false;
        const uint32_t length = BUDecompress::ReadU32(data + texture + 8, false);
        if (length < 156 || length > size - texture - kChunkHeaderSize ||
            BUDecompress::ReadU32(data + texture + kChunkHeaderSize + 28, false) != kDdsMagic)
            return false;
        result = CMChunk::Container(Gen_PostLoadData, uint16_t(BUDecompress::ReadU32(data + pos + 4, false)));
        result.isLittleEndian = true;
        result.offset = pos;
        for (const size_t at : {header, texture})
            result.AddChild(CMChunk::Read(data + at, size - at, true)).offset = at;
        result.ComputeLength();
        return true;
    }

    static bool IsZeroRun(const uint8_t* p, size_t n)
    {
        for (size_t i = 0; i < n; ++i)
            if (p[i])
                return false;
        return true;
    }
};
