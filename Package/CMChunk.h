#pragma once
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>
#include <algorithm>

#include "CMChunkTypes.h"
#include "../Data/Field.h"

class CMChunk
{
public:
    static constexpr uint32_t kWideLengthFlag = 0x80000000u;
    static constexpr uint32_t kIdMask = 0x00FFFFFFu;

    uint32_t id = 0;
    uint16_t hasChildren = 0;
    uint16_t version = 0;
    uint64_t length = 0;

    uint8_t lengthFieldSize = 4;

    uint64_t offset = 0;

    std::vector<uint8_t> data;

    std::vector<Field> Fields;

    std::vector<CMChunk> children;

    bool isLittleEndian = false;

    CMChunk() = default;

    CMChunk(uint32_t id, uint16_t hasChildren, uint16_t version, uint64_t length)
        : id(id), hasChildren(hasChildren), version(version), length(length)
    {
        lengthFieldSize = (id & kWideLengthFlag) ? 8 : 4;
    }

    static CMChunk Leaf(uint32_t type, uint16_t version, std::vector<uint8_t> payload, bool wideLength = false)
    {
        CMChunk c;
        c.id = (type & kIdMask) | (wideLength ? kWideLengthFlag : 0);
        c.version = version;
        c.hasChildren = 0;
        c.lengthFieldSize = wideLength ? 8 : 4;
        c.data = std::move(payload);
        c.length = c.data.size();
        return c;
    }

    static CMChunk Container(uint32_t type, uint16_t version, bool wideLength = false)
    {
        CMChunk c;
        c.id = (type & kIdMask) | (wideLength ? kWideLengthFlag : 0);
        c.version = version;
        c.hasChildren = 1;
        c.lengthFieldSize = wideLength ? 8 : 4;
        return c;
    }

    CMChunk& AddChild(CMChunk child)
    {
        if (!hasChildren)
            throw std::runtime_error("Cannot add a child to a leaf chunk");
        children.push_back(std::move(child));
        return children.back();
    }

    // Like vector::back(), references may expire when siblings are added.
    // Look up the last element on demand so copies and moves never alias it.
    CMChunk& insert(CMChunk chunk) &
    {
        if (chunk.data.empty() && chunk.children.empty())
            chunk.isLittleEndian = isLittleEndian;
        return AddChild(std::move(chunk));
    }

    CMChunk& last() &
    {
        if (children.empty())
            throw std::out_of_range("CMChunk has no children");
        return children.back();
    }

    const CMChunk& last() const &
    {
        if (children.empty())
            throw std::out_of_range("CMChunk has no children");
        return children.back();
    }

    const CMChunk& last() const && = delete;

    uint32_t GetMaskedID() const { return id & kIdMask; }
    CMChunkTypes GetIDToEnum() const { return static_cast<CMChunkTypes>(GetMaskedID()); }
    uint32_t GetID() const { return id; }
    uint32_t GetVersion() const { return version; }
    uint64_t GetLength() const { return length; }
    bool GetHasChildren() const { return hasChildren != 0; }
    bool HasWideLength() const { return lengthFieldSize == 8; }
    uint32_t HeaderSize() const { return 8u + lengthFieldSize; }

    std::vector<CMChunk> FindInChildren(uint32_t searchID) const
    {
        const uint32_t mask = searchID & kIdMask;
        std::vector<CMChunk> found;
        for (const auto& child : children)
            if (child.GetMaskedID() == mask)
                found.push_back(child);
        return found;
    }
    std::vector<CMChunk> FindInChildren(CMChunkTypes searchType) const
    {
        return FindInChildren(static_cast<uint32_t>(searchType));
    }

    std::vector<CMChunk*> FindChildren(uint32_t searchID)
    {
        const uint32_t mask = searchID & kIdMask;
        std::vector<CMChunk*> found;
        for (auto& child : children)
            if (child.GetMaskedID() == mask)
                found.push_back(&child);
        return found;
    }
    std::vector<const CMChunk*> FindChildren(uint32_t searchID) const
    {
        const uint32_t mask = searchID & kIdMask;
        std::vector<const CMChunk*> found;
        for (const auto& child : children)
            if (child.GetMaskedID() == mask)
                found.push_back(&child);
        return found;
    }
    CMChunk* FindChild(uint32_t searchID)
    {
        const uint32_t mask = searchID & kIdMask;
        for (auto& child : children)
            if (child.GetMaskedID() == mask)
                return &child;
        return nullptr;
    }
    const CMChunk* FindChild(uint32_t searchID) const
    {
        const uint32_t mask = searchID & kIdMask;
        for (const auto& child : children)
            if (child.GetMaskedID() == mask)
                return &child;
        return nullptr;
    }

    template<typename Predicate>
    const CMChunk* FindDescendantIf(Predicate&& matches) const
    {
        for (const auto& child : children)
        {
            if (matches(child))
                return &child;
            if (const CMChunk* found = child.FindDescendantIf(matches))
                return found;
        }
        return nullptr;
    }

    const CMChunk* FindDescendant(uint32_t searchID) const
    {
        const uint32_t mask = searchID & kIdMask;
        return FindDescendantIf([mask](const CMChunk& chunk) { return chunk.GetMaskedID() == mask; });
    }

    template<typename Visitor>
    void ForEachDescendant(Visitor&& visit) const
    {
        for (const auto& child : children)
        {
            visit(child);
            child.ForEachDescendant(visit);
        }
    }

    const std::vector<CMChunk>& GetChildren() const { return children; }

    void SetData(const std::vector<uint8_t>& newData)
    {
        if (hasChildren)
            throw std::runtime_error("Cannot set data for a chunk that has children");
        data = newData;
        length = static_cast<uint64_t>(data.size());
    }

    uint64_t PayloadSize() const
    {
        if (!hasChildren)
            return data.size();
        uint64_t total = 0;
        for (const auto& child : children)
            total += child.SerializedSize();
        return total;
    }

    uint64_t SerializedSize() const { return HeaderSize() + PayloadSize(); }

    uint64_t ComputeLength()
    {
        if (hasChildren)
        {
            uint64_t total = 0;
            for (auto& child : children)
                total += child.HeaderSize() + child.ComputeLength();
            length = total;
        }
        else
        {
            length = data.size();
        }
        return length;
    }

    static void ByteSwap(void* data, size_t size)
    {
        uint8_t* bytes = static_cast<uint8_t*>(data);
        uint8_t* end = bytes + size;
        while (bytes < --end)
        {
            uint8_t tmp = *bytes;
            *bytes++ = *end;
            *end = tmp;
        }
    }

    void Write(std::ostream& stream, bool isLittleEndian) const
    {
        std::vector<uint8_t> buf;
        buf.reserve(static_cast<size_t>(SerializedSize()));
        Write(buf, isLittleEndian);
        stream.write(reinterpret_cast<const char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
        if (!stream)
            throw std::runtime_error("Failed writing chunk");
    }

    void Write(std::vector<uint8_t>& out, bool littleEndian) const
    {
        const uint64_t payload = PayloadSize();
        if (lengthFieldSize == 4 && payload > 0xFFFFFFFFull)
            throw std::runtime_error("Chunk payload exceeds a 32-bit length field");

        const size_t start = out.size();
        out.resize(start + HeaderSize());

        uint32_t outID = (id & kIdMask) | (lengthFieldSize == 8 ? kWideLengthFlag : 0u);
        uint16_t outHasChildren = hasChildren;
        uint16_t outVersion = version;

        if (!littleEndian)
        {
            ByteSwap(&outID, sizeof(outID));
            ByteSwap(&outVersion, sizeof(outVersion));
            ByteSwap(&outHasChildren, sizeof(outHasChildren));
        }

        std::memcpy(out.data() + start, &outID, 4);
        std::memcpy(out.data() + start + 4, &outVersion, 2);
        std::memcpy(out.data() + start + 6, &outHasChildren, 2);

        if (lengthFieldSize == 8)
        {
            uint64_t outLength = payload;
            if (!littleEndian)
                ByteSwap(&outLength, sizeof(outLength));
            std::memcpy(out.data() + start + 8, &outLength, 8);
        }
        else
        {
            uint32_t outLength = static_cast<uint32_t>(payload);
            if (!littleEndian)
                ByteSwap(&outLength, sizeof(outLength));
            std::memcpy(out.data() + start + 8, &outLength, 4);
        }

        if (hasChildren)
        {
            for (const auto& child : children)
                child.Write(out, littleEndian);
        }
        else if (!data.empty())
        {
            out.insert(out.end(), data.begin(), data.end());
        }
    }

    static CMChunk Read(std::istream& stream, bool isLittleEndian)
    {
        std::streampos startPos = stream.tellg();
        if (startPos == std::streampos(-1))
            throw std::runtime_error("Failed to get stream position for chunk offset");

        stream.seekg(0, std::ios::end);
        std::streampos endPos = stream.tellg();
        stream.seekg(startPos);

        if (endPos == std::streampos(-1) || endPos < startPos)
            throw std::runtime_error("Failed to determine remaining stream size");

        const size_t remaining = static_cast<size_t>(endPos - startPos);
        std::vector<uint8_t> buffer(remaining);
        if (remaining > 0)
        {
            stream.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(remaining));
            if (!stream && !stream.eof())
                throw std::runtime_error("Failed to read stream into buffer");
        }

        size_t consumed = 0;
        CMChunk chunk = Read(buffer.data(), buffer.size(), isLittleEndian, &consumed);
        chunk.offset = static_cast<uint64_t>(startPos);

        stream.seekg(startPos + static_cast<std::streamoff>(consumed));
        return chunk;
    }

    static CMChunk Read(const uint8_t* data, size_t size, bool isLittleEndian, size_t* bytesConsumed = nullptr)
    {
        size_t pos = 0;
        CMChunk chunk = ReadInternal(data, size, pos, isLittleEndian);
        if (bytesConsumed)
            *bytesConsumed = pos;
        return chunk;
    }

    // A chunk in a file of its own, just as it stands in a package.
    static CMChunk ReadFromFile(const std::filesystem::path& path, bool isLittleEndian = false)
    {
        std::ifstream file;
        std::error_code ignored;
        if (std::filesystem::is_regular_file(path, ignored)) // and no device, which would wait for the keyboard
            file.open(path, std::ios::binary);
        if (!file.is_open())
            throw std::runtime_error("cannot open " + PathText(path));
        const std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
        try
        {
            size_t size = 0;
            CMChunk chunk = Read(bytes.data(), bytes.size(), isLittleEndian, &size);
            if (size != bytes.size())
                throw std::runtime_error("There is more than one chunk");
            return chunk;
        }
        catch (const std::exception& error)
        {
            throw std::runtime_error(PathText(path) + " is damaged: " + error.what());
        }
    }

    void WriteToFile(const std::filesystem::path& path) const
    {
        std::ofstream file(path, std::ios::binary);
        if (!file.is_open())
            throw std::runtime_error("cannot write " + PathText(path));
        Write(file, isLittleEndian);
        if (!file.flush())
            throw std::runtime_error("cannot write " + PathText(path));
    }

private:
    static std::string PathText(const std::filesystem::path& path)
    {
        const auto text = path.u8string(); // of char8_t since C++20
        return std::string(text.begin(), text.end());
    }

    // Far more than any package has. A file made to be deeper would use up the stack.
    static constexpr uint32_t kMostNested = 256;

    static CMChunk ReadInternal(const uint8_t* data, size_t size, size_t& pos, bool isLittleEndian, uint32_t depth = 0)
    {
        if (depth > kMostNested)
            throw std::runtime_error("Chunks are nested too deeply");
        if (pos + 8 > size)
            throw std::runtime_error("Failed to read chunk header");

        CMChunk chunk;
        chunk.isLittleEndian = isLittleEndian;
        chunk.offset = pos;

        uint32_t rawID = 0;
        uint16_t version = 0;
        uint16_t hasChildren = 0;
        std::memcpy(&rawID, data + pos, 4);
        std::memcpy(&version, data + pos + 4, 2);
        std::memcpy(&hasChildren, data + pos + 6, 2);
        pos += 8;

        if (!isLittleEndian)
        {
            ByteSwap(&rawID, 4);
            ByteSwap(&version, 2);
            ByteSwap(&hasChildren, 2);
        }

        chunk.id = rawID;
        chunk.version = version;
        chunk.hasChildren = hasChildren;

        const bool wideLength = (rawID & kWideLengthFlag) != 0;
        chunk.lengthFieldSize = wideLength ? 8 : 4;

        if (wideLength)
        {
            if (pos + 8 > size)
                throw std::runtime_error("Failed to read chunk length");
            uint64_t len = 0;
            std::memcpy(&len, data + pos, 8);
            pos += 8;
            if (!isLittleEndian)
                ByteSwap(&len, 8);
            chunk.length = len;
        }
        else
        {
            if (pos + 4 > size)
                throw std::runtime_error("Failed to read chunk length");
            uint32_t len32 = 0;
            std::memcpy(&len32, data + pos, 4);
            pos += 4;
            if (!isLittleEndian)
                ByteSwap(&len32, 4);
            chunk.length = len32;
        }

        if (chunk.hasChildren)
        {
            const size_t endPos = pos + static_cast<size_t>(chunk.length);
            if (endPos > size)
                throw std::runtime_error("Child chunk length exceeds available data");

            if (chunk.length > 0)
                chunk.children.reserve(std::min<size_t>(static_cast<size_t>(chunk.length / 16) + 1, 64));

            uint64_t bytesRead = 0;
            while (bytesRead < chunk.length)
            {
                const size_t childStart = pos;
                CMChunk child = ReadInternal(data, size, pos, isLittleEndian, depth + 1);
                const uint64_t childTotal = pos - childStart;
                bytesRead += childTotal;
                chunk.children.push_back(std::move(child));
            }
            if (bytesRead != chunk.length)
                throw std::runtime_error("Child chunk length mismatch");
        }
        else
        {
            if (chunk.length > 1024ULL * 1024ULL * 1024ULL)
                throw std::runtime_error("Invalid chunk length");
            if (pos + chunk.length > size)
                throw std::runtime_error("Chunk data exceeds available data");

            chunk.data.resize(static_cast<size_t>(chunk.length));
            if (chunk.length > 0)
            {
                std::memcpy(chunk.data.data(), data + pos, static_cast<size_t>(chunk.length));
                pos += static_cast<size_t>(chunk.length);
            }
        }

        return chunk;
    }

public:
    void Parse() { size_t offset = 0; for (const Field& field : Fields) { ReadField(field, offset); } }

    template<typename T>
    T Read(size_t& offset) const
    {
        if (offset + sizeof(T) > data.size())
        {
            throw std::runtime_error("Chunk payload read out of bounds (offset 0x" +
                                     ToHex(offset) + ", need " + std::to_string(sizeof(T)) +
                                     " bytes, have 0x" + ToHex(data.size()) + ")");
        }
        T value;
        std::memcpy(&value, data.data() + offset, sizeof(T));
        offset += sizeof(T);
        if (!isLittleEndian)
            ByteSwap(&value, sizeof(T));
        return value;
    }

    void ReadBytes(size_t& offset, void* dst, size_t count) const
    {
        if (offset + count > data.size())
            throw std::runtime_error("Chunk payload read out of bounds (offset 0x" + ToHex(offset) +
                                     ", need " + std::to_string(count) + " bytes, have 0x" +
                                     ToHex(data.size()) + ")");
        std::memcpy(dst, data.data() + offset, count);
        offset += count;
    }

    template<typename T>
    void Append(T value)
    {
        if (hasChildren)
            throw std::runtime_error("Cannot append data to a container chunk");
        if (!isLittleEndian)
            ByteSwap(&value, sizeof(T));
        const uint8_t* p = reinterpret_cast<const uint8_t*>(&value);
        data.insert(data.end(), p, p + sizeof(T));
        length = data.size();
    }

    void AppendBytes(const void* src, size_t count)
    {
        if (hasChildren)
            throw std::runtime_error("Cannot append data to a container chunk");
        const uint8_t* p = reinterpret_cast<const uint8_t*>(src);
        data.insert(data.end(), p, p + count);
        length = data.size();
    }

    void ReadField(const Field& field, size_t& offset)
    {
        void* dst = reinterpret_cast<char*>(this) + field.objectOffset;

        switch (field.type)
        {
        case FieldType::UInt8:
            *reinterpret_cast<uint8_t*>(dst) = Read<uint8_t>(offset);
            break;

        case FieldType::UInt16:
            *reinterpret_cast<uint16_t*>(dst) = Read<uint16_t>(offset);
            break;

        case FieldType::UInt32:
            *reinterpret_cast<uint32_t*>(dst) = Read<uint32_t>(offset);
            break;

        case FieldType::UInt64:
            *reinterpret_cast<uint64_t*>(dst) = Read<uint64_t>(offset);
            break;

        case FieldType::Int8:
            *reinterpret_cast<int8_t*>(dst) = Read<int8_t>(offset);
            break;

        case FieldType::Int16:
            *reinterpret_cast<int16_t*>(dst) = Read<int16_t>(offset);
            break;

        case FieldType::Int32:
            *reinterpret_cast<int32_t*>(dst) = Read<int32_t>(offset);
            break;

        case FieldType::Int64:
            *reinterpret_cast<int64_t*>(dst) = Read<int64_t>(offset);
            break;

        case FieldType::Float:
            *reinterpret_cast<float*>(dst) = Read<float>(offset);
            break;

        case FieldType::Double:
            *reinterpret_cast<double*>(dst) = Read<double>(offset);
            break;

        case FieldType::CharArray:
            ReadBytes(offset, dst, field.fileSize);
            break;
        }
    }

    const Field* GetField(const std::string& name, VersionFlags version) const
    {
        for (const Field& field : Fields)
        {
            if (name == field.name && HasVersion(field.versions, version))
            {
                return &field;
            }
        }

        return nullptr;
    }
    template<typename T>
    T& GetFieldValue(const Field& field)
    {
        return *reinterpret_cast<T*>(
            reinterpret_cast<char*>(this) + field.objectOffset);
    }

    template<typename T>
    const T& GetFieldValue(const Field& field) const
    {
        return *reinterpret_cast<const T*>(
            reinterpret_cast<const char*>(this) + field.objectOffset);
    }

    template<typename T>
    T GetFieldValue(const char* name, VersionFlags version)
    {
        const Field* field = GetField(name, version);

        if (!field)
            return T{};

        return GetFieldValue<T>(*field);
    }

protected:
    void SetFields(std::initializer_list<Field> fields)
    {
        Fields.assign(fields.begin(), fields.end());
    }
    size_t dataOffset = 0;

private:
    static std::string ToHex(uint64_t v)
    {
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%llx", static_cast<unsigned long long>(v));
        return buf;
    }
};
