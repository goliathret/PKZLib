#include "GltfFile.h"
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>

namespace pkzlib::gltf
{
std::vector<uint8_t> ReadFile(const std::string& path)
{
    std::error_code ignored;
    const auto place = std::filesystem::u8path(path);
    std::ifstream file;
    if (std::filesystem::is_regular_file(place, ignored))
        file.open(place, std::ios::binary);
    if (!file.is_open())
        throw std::runtime_error("cannot open " + path);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

void WriteFile(const std::string& path, const void* data, size_t size)
{
    std::ofstream file(std::filesystem::u8path(path), std::ios::binary);
    file.write(static_cast<const char*>(data), static_cast<std::streamsize>(size));
    if (!file)
        throw std::runtime_error("cannot write " + path);
}

std::vector<uint8_t> Writer::Finish(BUJson json)
{
    json.Set("accessors", accessors).Set("bufferViews", views);
    json.Set("buffers", BUJson::Array({BUJson::Object({{"byteLength", uint64_t(bytes.size())}})}));
    std::string text = json.Write();
    text.resize((text.size() + 3) / 4 * 4, ' ');
    bytes.resize((bytes.size() + 3) / 4 * 4);
    std::vector<uint8_t> file;
    const auto word = [&](size_t value)
    {
        for (int i = 0; i < 4; ++i)
            file.push_back(uint8_t(value >> (8 * i)));
    };
    word(0x46546C67);
    word(2);
    word(12 + 8 + text.size() + 8 + bytes.size());
    word(text.size());
    word(0x4E4F534A);
    file.insert(file.end(), text.begin(), text.end());
    word(bytes.size());
    word(0x004E4942);
    file.insert(file.end(), bytes.begin(), bytes.end());
    return file;
}

GltfFile::GltfFile(const std::vector<uint8_t>& file, const std::string& path) : path(path)
{
    const auto word = [&](size_t at)
    {
        if (at + 4 > file.size())
            throw std::runtime_error(path + " is cut off.");
        return uint32_t(file[at] | file[at + 1] << 8 | file[at + 2] << 16) | uint32_t(file[at + 3]) << 24;
    };
    if (file.size() >= 12 && word(0) == 0x46546C67)
    {
        if (word(4) != 2)
            throw std::runtime_error(path + " is not glTF 2.0.");
        std::vector<uint8_t> embedded;
        for (size_t at = 12; at + 8 <= file.size();)
        {
            const size_t size = word(at), begin = at + 8;
            if (size > file.size() - begin)
                throw std::runtime_error(path + " is cut off.");
            if (word(at + 4) == 0x4E4F534A)
                json = BUJson::Parse(std::string(file.begin() + begin, file.begin() + begin + size));
            else if (word(at + 4) == 0x004E4942)
                embedded.assign(file.begin() + begin, file.begin() + begin + size);
            at = begin + size;
        }
        CheckExtensions();
        ReadBuffers(embedded);
    }
    else
    {
        json = BUJson::Parse(std::string(file.begin(), file.end()));
        CheckExtensions();
        ReadBuffers({});
    }
}

void GltfFile::CheckExtensions() const
{
    for (const BUJson& extension : List("extensionsRequired"))
    {
        const std::string& name = extension.AsString();
        if (name.find("compression") != std::string::npos)
            throw std::runtime_error(path + " is compressed (" + name + "). Export it without compression.");
        const auto begins = [&](const char* text) { return name.rfind(text, 0) == 0; };
        if (!begins("KHR_materials_") && !begins("KHR_texture_") && !begins("EXT_texture_") &&
            name != "KHR_mesh_quantization")
            throw std::runtime_error(path + " needs " + name + ", which is not supported.");
    }
}

static size_t Optional(const BUJson& from, const char* name, size_t other)
{
    const BUJson* value = from.Find(name);
    return value ? size_t(value->AsIndex()) : other;
}

std::vector<float> GltfFile::Floats(uint32_t index, uint32_t componentCount) const
{
    const BUJson& accessor = Item("accessors", index);
    static const std::map<std::string, uint32_t> sizes = {
        {"SCALAR", 1}, {"VEC2", 2}, {"VEC3", 3}, {"VEC4", 4}, {"MAT4", 16}};
    const auto size = sizes.find(accessor["type"].AsString());
    if (size == sizes.end() || size->second != componentCount)
        throw std::runtime_error(path + " stores its data in a way that is not supported.");
    const uint32_t componentType = accessor["componentType"].AsIndex(), count = accessor["count"].AsIndex();
    const BUJson* normalized = accessor.Find("normalized");
    const bool isNormalized = normalized && normalized->AsBool();
    const BUJson* view = accessor.Find("bufferView");
    const BUJson* sparse = accessor.Find("sparse");
    if (!view)
    {
        empty += size_t(count) * componentCount;
        if (empty > (size_t(1) << 26))
            throw std::runtime_error(path + " has too much data.");
    }
    std::vector<float> values = view ? ReadValues(view->AsIndex(), Optional(accessor, "byteOffset", 0), componentType,
                                                  count, componentCount, isNormalized)
                                     : std::vector<float>(size_t(count) * componentCount);
    if (!sparse)
        return values;
    const uint32_t changed = (*sparse)["count"].AsIndex();
    const BUJson &places = (*sparse)["indices"], &with = (*sparse)["values"];
    const std::vector<float> indices = ReadValues(places["bufferView"].AsIndex(), Optional(places, "byteOffset", 0),
                                                  places["componentType"].AsIndex(), changed, 1, false);
    const std::vector<float> news = ReadValues(with["bufferView"].AsIndex(), Optional(with, "byteOffset", 0),
                                               componentType, changed, componentCount, isNormalized);
    for (size_t i = 0; i < changed; ++i)
    {
        if (!(indices[i] >= 0 && indices[i] < float(count)))
            throw std::runtime_error(path + " has an index that is too large.");
        std::copy_n(news.begin() + std::ptrdiff_t(i * componentCount), componentCount,
                    values.begin() + std::ptrdiff_t(size_t(indices[i]) * componentCount));
    }
    return values;
}

std::vector<float> GltfFile::ReadValues(uint32_t viewIndex, size_t offset, uint32_t componentType, size_t count,
                                        uint32_t componentCount, bool isNormalized) const
{
    const size_t width = componentType == kInt8 || componentType == kUint8     ? 1
                         : componentType == kInt16 || componentType == kUint16 ? 2
                                                                       : 4;
    const BUJson& view = Item("bufferViews", viewIndex);
    const std::vector<uint8_t>& data = Buffer(view);
    const size_t begin = Optional(view, "byteOffset", 0) + offset;
    const size_t stride = Optional(view, "byteStride", width * componentCount);
    if (count && (begin > data.size() || stride > data.size() || stride < width * componentCount ||
                  (count - 1) * uint64_t(stride) + width * componentCount > data.size() - begin))
        throw std::runtime_error(path + " is cut off.");
    std::vector<float> values;
    values.reserve(size_t(count) * componentCount);
    for (size_t i = 0; i < count; ++i)
    {
        for (size_t part = 0; part < componentCount; ++part)
        {
            const uint8_t* at = data.data() + begin + i * stride + part * width;
            uint32_t bits = 0;
            for (size_t k = 0; k < width; ++k)
                bits |= uint32_t(at[k]) << (8 * k);
            float value = 0;
            switch (componentType)
            {
            case kFloat: std::memcpy(&value, &bits, 4); break;
            case kUint32: value = float(bits); break;
            case kUint16: value = isNormalized ? bits / 65535.f : float(bits); break;
            case kUint8: value = isNormalized ? bits / 255.f : float(bits); break;
            case kInt16: value = isNormalized ? std::max(int16_t(bits) / 32767.f, -1.f) : float(int16_t(bits)); break;
            case kInt8: value = isNormalized ? std::max(int8_t(bits) / 127.f, -1.f) : float(int8_t(bits)); break;
            default: throw std::runtime_error(path + " has an unknown type of numbers.");
            }
            if (!std::isfinite(value))
                throw std::runtime_error(path + " has a value that is no number.");
            values.push_back(value);
        }
    }
    return values;
}

const std::vector<uint8_t>& GltfFile::Buffer(const BUJson& view) const
{
    const uint32_t buffer = view["buffer"].AsIndex();
    if (buffer >= buffers.size())
        throw std::runtime_error(path + " has an index that is too large in \"buffers\".");
    return buffers[buffer];
}

std::vector<uint8_t> GltfFile::Bytes(uint32_t viewIndex) const
{
    const BUJson& view = Item("bufferViews", viewIndex);
    const std::vector<uint8_t>& data = Buffer(view);
    const size_t begin = Optional(view, "byteOffset", 0), size = view["byteLength"].AsIndex();
    if (begin > data.size() || size > data.size() - begin)
        throw std::runtime_error(path + " is cut off.");
    return {data.data() + begin, data.data() + begin + size};
}

void GltfFile::ReadBuffers(std::vector<uint8_t> embedded)
{
    for (const BUJson& buffer : List("buffers"))
    {
        const BUJson* uri = buffer.Find("uri");
        buffers.push_back(uri ? ReadUri(uri->AsString()) : std::move(embedded));
    }
}

std::vector<uint8_t> GltfFile::ReadUri(const std::string& uri) const
{
    const std::string marker = ";base64,";
    if (uri.compare(0, 5, "data:") == 0)
    {
        const size_t at = uri.find(marker);
        if (at == std::string::npos)
            throw std::runtime_error(path + " has data in an unknown form.");
        return FromBase64(uri.substr(at + marker.size()));
    }
    std::string name;
    for (size_t i = 0; i < uri.size(); ++i)
    {
        if (uri[i] == '%' && i + 2 < uri.size())
        {
            name += char(std::strtoul(uri.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        }
        else
            name += uri[i];
    }
    std::replace(name.begin(), name.end(), '\\', '/');
    const std::string outside = path + " needs a file in another folder: " + name;
    if (name.compare(0, 1, "/") == 0 || name.find(':') != std::string::npos ||
        ("/" + name + "/").find("/../") != std::string::npos)
        throw std::runtime_error(outside);
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path folder = fs::canonical(fs::absolute(fs::u8path(path)).parent_path(), error);
    if (error)
        throw std::runtime_error("cannot open " + name);
    const fs::path place = fs::weakly_canonical(folder / fs::u8path(name), error);
    if (error || std::mismatch(folder.begin(), folder.end(), place.begin(), place.end()).first != folder.end())
        throw std::runtime_error(outside);
    return ReadFile(place.u8string());
}

std::vector<uint8_t> GltfFile::FromBase64(const std::string& text) const
{
    static const std::string letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::vector<uint8_t> out;
    uint32_t bits = 0;
    int count = 0;
    for (const char c : text)
    {
        if (c == '=')
            break;
        const size_t value = letters.find(c);
        if (value == std::string::npos)
            throw std::runtime_error(path + " has wrong data.");
        bits = bits << 6 | uint32_t(value);
        count += 6;
        if (count >= 8)
        {
            count -= 8;
            out.push_back(uint8_t(bits >> count));
        }
    }
    return out;
}
} // namespace pkzlib::gltf
