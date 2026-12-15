#include "RZParamGraph.h"
#include "../Formats/TASM2/Xbox360.h"
#include <algorithm>
#include <cmath>

using PKZFormat::TASM2::Xbox360::ParamGraphLayout;

namespace
{
struct Tables
{
    uint32_t nodes, edges, parameters, count, names;
};

constexpr Tables kParameters{ParamGraph_Nodes, ParamGraph_Edges, ParamGraph_Params, ParamGraph_ParamsInfo, ParamGraph_Names};
constexpr Tables kSpatial{Graph3D_Nodes, Graph3D_Edges, Graph3D_Params, Graph3D_ParamsInfo, Graph3D_Names};
constexpr Tables kTree{ParamTree_NodesDesc, 0, ParamTree_NodesData, ParamTree_NodesDataInfo, ParamTree_Names};

std::string ReadName(const CMChunk& names, uint32_t offset)
{
    if (offset == RZParamGraph::kNone)
        return {};
    if (offset >= names.data.size())
        throw std::runtime_error("Graph name offset is out of range.");
    const auto begin = names.data.begin() + offset;
    const auto end = std::find(begin, names.data.end(), uint8_t(0));
    if (end == names.data.end())
        throw std::runtime_error("Graph name is unterminated.");
    return {begin, end};
}

size_t NodeSize(const CMChunk& graph, const CMChunk& nodes)
{
    switch (graph.GetMaskedID())
    {
    case Graph3D: return graph.version == 1 && nodes.version == 1 ? 68 : 0;
    case ParamTree: return graph.version == 3 && nodes.version == 3 ? 28 : 0;
    default:
        if (graph.version != 1 && graph.version != 2)
            return 0;
        if (nodes.version == 2)
            return 20;
        return nodes.version == ParamGraphLayout::kNodeVersion && !graph.isLittleEndian && graph.HasWideLength()
            ? ParamGraphLayout::kNodeSize : 0;
    }
}

float ReadCoordinate(const CMChunk& chunk, size_t& at)
{
    const float value = chunk.Read<float>(at);
    if (!std::isfinite(value))
        throw std::runtime_error("Graph contains a non-finite coordinate.");
    return value;
}
}

bool RZParamGraph::IsLayout(const CMChunk& chunk)
{
    const auto id = chunk.GetMaskedID();
    return id == ParamGraph || id == Graph3D || id == ParamTree;
}

RZParamGraph RZParamGraph::Load(const CMChunk& graph)
{
    if (!IsLayout(graph))
        throw std::runtime_error("Unsupported graph chunk.");
    const bool spatial = graph.GetMaskedID() == Graph3D;
    const bool tree = graph.GetMaskedID() == ParamTree;
    const Tables& ids = tree ? kTree : spatial ? kSpatial : kParameters;
    const auto* nodes = graph.FindChild(ids.nodes);
    const auto* edges = tree ? nullptr : graph.FindChild(ids.edges);
    const auto* params = graph.FindChild(ids.parameters);
    const auto* names = graph.FindChild(ids.names);
    if (!nodes || (!tree && !edges) || !params || !names)
        throw std::runtime_error("Graph is missing a table.");
    const size_t nodeSize = NodeSize(graph, *nodes);
    constexpr size_t edgeSize = 16;
    if (!nodeSize || (edges && edges->version != (spatial ? 1 : 2)) || params->version != 1 || names->version != 1)
        throw std::runtime_error("Unsupported graph table version.");
    if (nodes->data.size() % nodeSize || (edges && edges->data.size() % edgeSize))
        throw std::runtime_error("Graph table ends in a partial entry.");
    if (params->children.empty() || params->children.front().GetMaskedID() != ids.count ||
        params->children.front().version != 1 || params->children.front().data.size() != sizeof(uint32_t))
        throw std::runtime_error("Graph is missing its parameter count.");
    size_t countOffset = 0;
    const uint32_t paramCount = params->children.front().Read<uint32_t>(countOffset);
    if (paramCount != params->children.size() - 1)
        throw std::runtime_error("Graph parameter count does not match its table.");

    RZParamGraph result;
    result.kind = tree ? Kind::Tree : spatial ? Kind::Spatial : Kind::Parameters;
    result.parameters.reserve(paramCount);
    for (size_t i = 1; i < params->children.size(); ++i)
        result.parameters.push_back(&params->children[i]);
    const auto validParameter = [&](uint32_t index) { return index == kNone || result.Parameter(index); };
    const size_t nodeCount = nodes->data.size() / nodeSize;
    if (edges)
    {
        result.edges.reserve(edges->data.size() / edgeSize);
        for (size_t at = 0; at < edges->data.size();)
        {
            const auto first = edges->Read<uint32_t>(at);
            const auto target = edges->Read<uint32_t>(at);
            const auto third = edges->Read<uint32_t>(at);
            Edge edge{spatial ? third : first, target, spatial ? first : third,
                      ReadName(*names, edges->Read<uint32_t>(at))};
            if (!validParameter(edge.parameter) || edge.source >= nodeCount || edge.target >= nodeCount)
                throw std::runtime_error("Graph edge index is out of range.");
            result.edges.push_back(std::move(edge));
        }
    }
    result.nodes.reserve(nodeCount);
    for (size_t at = 0; at < nodes->data.size();)
    {
        Node node;
        if (tree)
        {
            for (auto& relative : node.relatives)
            {
                relative = nodes->Read<uint32_t>(at);
                if (relative != kNone && relative >= nodeCount)
                    throw std::runtime_error("Parameter tree link is out of range.");
            }
            node.parameter = nodes->Read<uint32_t>(at);
            node.name = ReadName(*names, nodes->Read<uint32_t>(at));
            node.crc = nodes->Read<uint32_t>(at);
        }
        else
        {
            node.crc = nodes->Read<uint32_t>(at);
            node.parameter = nodes->Read<uint32_t>(at);
            if (!spatial && nodes->version == ParamGraphLayout::kNodeVersion)
                at += sizeof(uint32_t);
            node.edgeCount = nodes->Read<uint32_t>(at);
            node.firstEdge = nodes->Read<uint32_t>(at);
            node.name = ReadName(*names, nodes->Read<uint32_t>(at));
            if (spatial)
            {
                for (auto& value : node.position)
                    value = ReadCoordinate(*nodes, at);
                for (auto& value : node.rotation)
                    value = ReadCoordinate(*nodes, at);
            }
        }
        if (!validParameter(node.parameter) ||
            (node.edgeCount && (node.firstEdge >= result.edges.size() ||
                                node.edgeCount > result.edges.size() - node.firstEdge)))
            throw std::runtime_error("Graph node index is out of range.");
        for (size_t i = 0; i < node.edgeCount; ++i)
            if (result.edges[node.firstEdge + i].source != result.nodes.size())
                throw std::runtime_error("Graph edge belongs to a different node.");
        result.nodes.push_back(std::move(node));
    }
    return result;
}

const CMChunk* RZParamGraph::Parameter(uint32_t index) const
{
    return index < parameters.size() ? parameters[index] : nullptr;
}
