#pragma once

#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "../Package/CMChunk.h"

namespace TestHelpers
{
    inline void Check(bool ok, const std::string& message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }

    template<class Function>
    bool Rejects(Function function)
    {
        try
        {
            function();
        }
        catch (const std::exception&)
        {
            return true;
        }
        return false;
    }

    inline std::vector<uint8_t> Written(const CMChunk& chunk)
    {
        std::vector<uint8_t> bytes;
        chunk.Write(bytes, false);
        return bytes;
    }
}
