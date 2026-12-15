#pragma once

#include "../Package/CMChunk.h"
#include <array>

struct RZParamGraph
{
    static constexpr uint32_t kNone = UINT32_MAX;

    enum class Kind { Parameters, Spatial, Tree };

    struct Node
    {
        uint32_t crc = 0, parameter = kNone, edgeCount = 0, firstEdge = kNone;
        std::string name;
        std::array<float, 3> position{};
        std::array<float, 9> rotation{};
        std::array<uint32_t, 4> relatives{kNone, kNone, kNone, kNone};
    };

    struct Edge
    {
        uint32_t parameter, target, source;
        std::string name;
    };

    Kind kind = Kind::Parameters;
    std::vector<Node> nodes;
    std::vector<Edge> edges;
    std::vector<const CMChunk*> parameters;

    static bool IsLayout(const CMChunk& chunk);
    static RZParamGraph Load(const CMChunk& graph);
    const CMChunk* Parameter(uint32_t index) const;
};
