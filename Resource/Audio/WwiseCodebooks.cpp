#include "../RZWwiseVorbis.h"
#include "../../BaseUtils/BUDecompress.h"
#include "VorbisBits.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <mutex>

namespace
{
    constexpr size_t kLeastCodebooks = 500;

    struct Section
    {
        uint32_t address, offset, size;
    };

    uint32_t Word(const std::vector<uint8_t>& bytes, size_t offset)
    {
        if (offset > bytes.size() || bytes.size() - offset < 4)
            throw std::runtime_error("RZWwiseCodebooks: truncated executable");
        return BUDecompress::ReadU32(bytes.data() + offset, false);
    }

    std::vector<Section> ReadSections(const std::vector<uint8_t>& bytes)
    {
        const size_t header = Word(bytes, 60);
        if (Word(bytes, header) != 0x4550 || (Word(bytes, header + 24) & 0xFFFF) != 0x10B)
            throw std::runtime_error("RZWwiseCodebooks: not a 32-bit Windows executable");
        const size_t count = Word(bytes, header + 6) & 0xFFFF;
        const size_t table = header + 24 + (Word(bytes, header + 20) & 0xFFFF);
        const uint32_t base = Word(bytes, header + 52);
        std::vector<Section> sections;
        for (size_t i = 0; i < count; ++i)
        {
            const size_t at = table + i * 40;
            const Section section{base + Word(bytes, at + 12), Word(bytes, at + 20), Word(bytes, at + 16)};
            if (section.offset <= bytes.size() && section.size <= bytes.size() - section.offset)
                sections.push_back(section);
        }
        return sections;
    }

    bool IsCodebook(const uint8_t* data, size_t size)
    {
        try
        {
            VorbisBits::Reader reader(data, size);
            VorbisBits::Writer ignored;
            return VorbisBits::CopyCodebook(reader, ignored);
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    bool IsExecutable(const std::filesystem::directory_entry& entry)
    {
        std::error_code error;
        std::string extension = entry.path().extension().u8string();
        std::transform(extension.begin(), extension.end(), extension.begin(),
                       [](unsigned char c) { return char(std::tolower(c)); });
        return extension == ".exe" && entry.is_regular_file(error);
    }
}

RZWwiseCodebooks RZWwiseCodebooks::FromExecutable(std::vector<uint8_t> bytes)
{
    const auto sections = ReadSections(bytes);
    const auto locate = [&](uint32_t address) -> size_t {
        for (const Section& section : sections)
            if (address >= section.address && address - section.address < section.size)
                return section.offset + (address - section.address);
        return 0;
    };
    RZWwiseCodebooks codebooks;
    for (const Section& section : sections)
    {
        std::vector<size_t> run;
        const auto finish = [&] {
            if (run.size() >= kLeastCodebooks)
            {
                std::vector<size_t> valid;
                for (size_t offset : run)
                {
                    if (!IsCodebook(bytes.data() + offset, bytes.size() - offset))
                        break;
                    valid.push_back(offset);
                }
                if (valid.size() >= kLeastCodebooks && valid.size() > codebooks.offsets.size())
                    codebooks.offsets = std::move(valid);
            }
            run.clear();
        };
        for (size_t at = section.offset; at + 4 <= section.offset + size_t(section.size); at += 4)
        {
            if (const size_t target = locate(BUDecompress::ReadU32(bytes.data() + at, false)))
                run.push_back(target);
            else
                finish();
        }
        finish();
    }
    if (codebooks.offsets.empty())
        throw std::runtime_error("RZWwiseCodebooks: the executable has no Vorbis codebooks");
    codebooks.image = std::move(bytes);
    return codebooks;
}

std::shared_ptr<const RZWwiseCodebooks> RZWwiseCodebooks::Find(const std::filesystem::path& package)
{
    static std::mutex mutex;
    static std::map<std::filesystem::path, std::shared_ptr<const RZWwiseCodebooks>> known;
    const std::lock_guard lock(mutex);
    auto folder = package.parent_path();
    for (int depth = 0; depth < 4 && !folder.empty(); ++depth, folder = folder.parent_path())
    {
        if (const auto found = known.find(folder); found != known.end())
        {
            if (found->second)
                return found->second;
            continue;
        }
        auto& codebooks = known[folder];
        std::error_code error;
        for (const auto& entry : std::filesystem::directory_iterator(folder, error))
        {
            if (!IsExecutable(entry))
                continue;
            try
            {
                std::ifstream file(entry.path(), std::ios::binary);
                codebooks = std::make_shared<RZWwiseCodebooks>(
                    FromExecutable({std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()}));
                return codebooks;
            }
            catch (const std::exception&)
            {
            }
        }
    }
    throw std::runtime_error("RZWwiseCodebooks: Wwise Vorbis needs the executable of the game. Open the package from "
                             "the Data folder of the game.");
}
