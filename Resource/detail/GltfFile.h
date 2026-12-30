#pragma once
#include "../../BaseUtils/BUJson.h"
#include <algorithm>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

namespace pkzlib::gltf
{
enum Component : uint32_t
{
    kInt8 = 5120,
    kUint8 = 5121,
    kInt16 = 5122,
    kUint16 = 5123,
    kUint32 = 5125,
    kFloat = 5126,
};

std::vector<uint8_t> ReadFile(const std::string& path);
void WriteFile(const std::string& path, const void* data, size_t size);

class Writer
{
public:
    static constexpr uint32_t kNoTarget = 0, kVertices = 34962, kTriangles = 34963;

    template <class T>
    uint32_t Accessor(const std::vector<T>& values, const char* type, uint32_t componentCount, uint32_t componentType,
                      uint32_t target = kNoTarget, bool withRange = false)
    {
        while (bytes.size() % 4)
            bytes.push_back(0);
        BUJson view = BUJson::Object({{"buffer", 0},
                                      {"byteOffset", uint64_t(bytes.size())},
                                      {"byteLength", uint64_t(values.size() * sizeof(T))}});
        if (target)
            view.Set("target", target);
        const auto* data = reinterpret_cast<const uint8_t*>(values.data());
        bytes.insert(bytes.end(), data, data + values.size() * sizeof(T));
        BUJson accessor = BUJson::Object({{"bufferView", uint64_t(views.Items().size())},
                                          {"componentType", componentType},
                                          {"count", uint64_t(values.size() / componentCount)},
                                          {"type", type}});
        if (withRange)
        {
            BUJson least = BUJson::Array(), most = BUJson::Array();
            for (uint32_t part = 0; part < componentCount; ++part)
            {
                float low = float(values[part]), high = low;
                for (size_t i = part; i < values.size(); i += componentCount)
                {
                    low = std::min(low, float(values[i]));
                    high = std::max(high, float(values[i]));
                }
                least.Add(low);
                most.Add(high);
            }
            accessor.Set("min", least).Set("max", most);
        }
        views.Add(std::move(view));
        accessors.Add(std::move(accessor));
        return static_cast<uint32_t>(accessors.Items().size() - 1);
    }

    std::vector<uint8_t> Finish(BUJson json);

    std::vector<uint8_t> bytes;
    BUJson views = BUJson::Array(), accessors = BUJson::Array();
};

class GltfFile
{
public:
    GltfFile(const std::vector<uint8_t>& file, const std::string& path);

    const BUJson* Find(const char* name) const { return json.Find(name); }
    const std::vector<BUJson>& List(const char* name) const
    {
        static const std::vector<BUJson> nothing;
        const BUJson* list = json.Find(name);
        return list ? list->Items() : nothing;
    }
    const BUJson& Item(const char* name, uint32_t index) const
    {
        const std::vector<BUJson>& list = List(name);
        if (index >= list.size())
            throw std::runtime_error(path + " has an index that is too large in \"" + name + "\".");
        return list[index];
    }

    std::vector<float> Floats(uint32_t index, uint32_t componentCount) const;
    std::vector<uint8_t> Bytes(uint32_t view) const;
    std::vector<uint8_t> ReadUri(const std::string& uri) const;

protected:
    std::string path;

private:
    std::vector<float> ReadValues(uint32_t view, size_t offset, uint32_t componentType, size_t count, uint32_t componentCount,
                                  bool isNormalized) const;
    const std::vector<uint8_t>& Buffer(const BUJson& view) const;
    void CheckExtensions() const;
    void ReadBuffers(std::vector<uint8_t> embedded);
    std::vector<uint8_t> FromBase64(const std::string& text) const;

    BUJson json;
    std::vector<std::vector<uint8_t>> buffers;
    mutable size_t empty = 0;
};
} // namespace pkzlib::gltf
