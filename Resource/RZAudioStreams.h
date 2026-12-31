#pragma once

#include "../Package/CMChunk.h"
#include <filesystem>
#include <vector>

// Streams2.dat, the audio that packages do not hold themselves
class RZAudioStreams
{
public:
    static constexpr char kFileName[] = "Streams2.dat";

    struct Entry
    {
        uint64_t offset = 0;
        uint32_t crc = 0;
        uint32_t subtitleSize = 0;
        uint32_t waveOffset = 0;
        uint32_t waveSize = 0;
        uint32_t packageId = 0;
        uint32_t languageMask = 0;
    };

    struct Subtitle
    {
        size_t language = 0;
        float start = 0;
        float end = -1;
        std::string speaker;
        std::string text;
    };

    static RZAudioStreams Open(const std::filesystem::path& file);
    static std::filesystem::path FindFile(const std::filesystem::path& package);

    const std::vector<Entry>& Entries() const { return entries; }
    const Entry* Find(uint32_t crc) const;
    std::vector<uint8_t> ReadWave(const Entry& entry) const;
    std::vector<Subtitle> ReadSubtitles(const Entry& entry) const;

    const std::filesystem::path& File() const { return file; }
    bool IsLittleEndian() const { return isLittleEndian; }

private:
    std::filesystem::path file;
    std::vector<Entry> entries;
    size_t languageCount = 0;
    bool isLittleEndian = false;
};
