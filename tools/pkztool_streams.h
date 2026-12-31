#pragma once

#include <cstdio>
#include <fstream>
#include <string>

#include "../Resource/RZAudioSample.h"
#include "pkztool_package.h"

namespace pkztool
{
    inline int ListStreams(const std::string& path, const std::string& filter)
    {
        const auto streams = RZAudioStreams::Open(std::filesystem::u8path(path));
        size_t shown = 0;
        for (const auto& entry : streams.Entries())
        {
            std::string line;
            for (const auto& subtitle : streams.ReadSubtitles(entry))
                if (subtitle.language == 0)
                    line += (line.empty() ? subtitle.speaker + ": " : " ") + subtitle.text;
            if (!filter.empty() && ToLower(line).find(ToLower(filter)) == std::string::npos)
                continue;
            std::printf("%08X  package %4u  languages %08X  %8u bytes  %s\n", entry.crc, entry.packageId,
                        entry.languageMask, entry.waveSize, line.c_str());
            ++shown;
        }
        std::printf("%zu of %zu streams\n", shown, streams.Entries().size());
        return 0;
    }

    inline int ExportStream(const std::string& path, const std::string& crc, const std::string& output)
    {
        const auto streams = RZAudioStreams::Open(std::filesystem::u8path(path));
        const auto* entry = streams.Find(uint32_t(std::stoul(crc, nullptr, 16)));
        if (!entry)
            throw std::runtime_error("no stream " + crc);
        const auto wave = RZAudioSample::FromStream(streams, *entry).BuildWave();
        std::ofstream file(std::filesystem::u8path(output), std::ios::binary);
        if (!file.write(reinterpret_cast<const char*>(wave.data()), std::streamsize(wave.size())))
            throw std::runtime_error("cannot write " + output);
        for (const auto& subtitle : streams.ReadSubtitles(*entry))
            std::printf("[%zu] %6.2f  %s: %s\n", subtitle.language, subtitle.start, subtitle.speaker.c_str(),
                        subtitle.text.c_str());
        return 0;
    }
}
