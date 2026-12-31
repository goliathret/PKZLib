#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <vector>

// The Vorbis codebooks of Wwise, which only the executable of the game holds
class RZWwiseCodebooks
{
public:
    static RZWwiseCodebooks FromExecutable(std::vector<uint8_t> bytes);
    static std::shared_ptr<const RZWwiseCodebooks> Find(const std::filesystem::path& package);

    size_t Count() const { return offsets.size(); }
    const uint8_t* Data(size_t index) const { return image.data() + offsets.at(index); }
    size_t Size(size_t index) const { return image.size() - offsets.at(index); }

private:
    std::vector<uint8_t> image;
    std::vector<size_t> offsets;
};

struct RZWwiseVorbis
{
    static constexpr uint16_t kFormatTag = 0xFFFF;

    static std::vector<uint8_t> BuildOgg(const std::vector<uint8_t>& riff, const RZWwiseCodebooks& codebooks);
    static std::vector<uint8_t> DecodePCM16(const std::vector<uint8_t>& riff, const RZWwiseCodebooks& codebooks);
};
