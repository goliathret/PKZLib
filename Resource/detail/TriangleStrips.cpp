#include "TriangleStrips.h"
#include <algorithm>
#include <tuple>
#include <utility>

namespace pkzlib::geometry_detail
{
namespace
{
// A graphics card keeps some of the last vertices, at least about this many. One that is still there costs nothing.
constexpr uint32_t kKeptVertices = 16;
constexpr size_t kMostTriangles = 12; // longer strips leave less for the next one
constexpr size_t kMostStarts = 8;
constexpr float kRestartCost = 1; // what a new strip costs, in vertices

class StripMaker
{
public:
    explicit StripMaker(const std::vector<uint32_t>& triangles)
        : triangles(triangles), used(triangles.size() / 3), tried(used.size(), UINT32_MAX)
    {
        loaded.resize(triangles.empty() ? 0 : *std::max_element(triangles.begin(), triangles.end()) + 1);
        edges.reserve(used.size() * 3);
        for (uint32_t t = 0; t < used.size(); ++t)
            for (uint32_t i = 0; i < 3; ++i)
                edges.push_back({Corner(t, i), Corner(t, i + 1), t, Corner(t, i + 2)});
        std::sort(edges.begin(), edges.end(), [](const Edge& a, const Edge& b)
                  { return std::tie(a.from, a.to, a.triangle) < std::tie(b.from, b.to, b.triangle); });
    }

    std::vector<uint16_t> Make()
    {
        std::vector<uint16_t> out;
        out.reserve(triangles.size());
        for (std::vector<uint32_t> starts = FindUnused(); !starts.empty();)
        {
            Strip best;
            for (const uint32_t start : starts)
            {
                for (uint32_t turn = 0; turn < 3; ++turn)
                {
                    Strip strip = Follow(start, turn);
                    if (best.triangles.empty() || strip.cost < best.cost)
                        best = std::move(strip);
                }
            }
            if (!out.empty())
                out.push_back(kRestart);
            for (const uint16_t vertex : best.vertices)
            {
                out.push_back(vertex);
                if (!IsKept(vertex, loads))
                    loaded[vertex] = ++loads;
            }
            for (const uint32_t triangle : best.triangles)
                used[triangle] = true;
            starts = FindBeside(best);
            if (starts.empty())
                starts = FindUnused();
        }
        return out;
    }

private:
    struct Edge
    {
        uint32_t from, to, triangle;
        uint32_t corner; // the third one
    };
    struct Strip
    {
        std::vector<uint16_t> vertices;
        std::vector<uint32_t> triangles;
        float cost = 0; // for each triangle
    };

    bool IsKept(uint32_t vertex, uint32_t now) const
    {
        return loaded[vertex] != 0 && now - loaded[vertex] < kKeptVertices;
    }
    uint32_t Corner(uint32_t triangle, uint32_t corner) const { return triangles[size_t(triangle) * 3 + corner % 3]; }

    // A triangle with this edge that no strip has, and not one that is tried now.
    const Edge* Find(uint32_t from, uint32_t to) const
    {
        auto edge = std::lower_bound(edges.begin(), edges.end(), std::pair(from, to),
                                     [](const Edge& other, const std::pair<uint32_t, uint32_t>& wanted)
                                     { return std::pair(other.from, other.to) < wanted; });
        for (; edge != edges.end() && edge->from == from && edge->to == to; ++edge)
            if (!used[edge->triangle] && tried[edge->triangle] != trial)
                return &*edge;
        return nullptr;
    }

    Strip Follow(uint32_t triangle, uint32_t turn)
    {
        tried[triangle] = ++trial;
        Strip strip;
        strip.vertices = {uint16_t(Corner(triangle, turn + 1)), uint16_t(Corner(triangle, turn)),
                          uint16_t(Corner(triangle, turn + 2))};
        strip.triangles = {triangle};
        while (strip.triangles.size() < kMostTriangles)
        {
            const uint32_t before = strip.vertices[strip.vertices.size() - 2], last = strip.vertices.back();
            const Edge* next = strip.triangles.size() % 2 ? Find(before, last) : Find(last, before);
            if (!next)
                break;
            tried[next->triangle] = trial;
            strip.vertices.push_back(uint16_t(next->corner));
            strip.triangles.push_back(next->triangle);
        }
        uint32_t count = 0;
        for (const uint16_t vertex : strip.vertices)
            count += !IsKept(vertex, loads + count);
        strip.cost = (float(count) + kRestartCost) / float(strip.triangles.size());
        return strip;
    }

    // Triangles along the last strip, whose vertices are still there.
    std::vector<uint32_t> FindBeside(const Strip& strip)
    {
        ++trial;
        std::vector<uint32_t> found;
        for (const uint32_t triangle : strip.triangles)
        {
            for (uint32_t i = 0; i < 3 && found.size() < kMostStarts; ++i)
            {
                if (const Edge* edge = Find(Corner(triangle, i + 1), Corner(triangle, i)))
                {
                    tried[edge->triangle] = trial;
                    found.push_back(edge->triangle);
                }
            }
        }
        return found;
    }

    std::vector<uint32_t> FindUnused()
    {
        while (next < used.size() && used[next])
            ++next;
        return next < used.size() ? std::vector<uint32_t>{next} : std::vector<uint32_t>();
    }

    const std::vector<uint32_t>& triangles;
    std::vector<Edge> edges; // sorted
    std::vector<bool> used;
    std::vector<uint32_t> tried; // the last trial that took the triangle
    uint32_t trial = 0;
    std::vector<uint32_t> loaded; // when the graphics card got the vertex, 0 for never
    uint32_t loads = 0, next = 0;
};
} // namespace

std::vector<uint16_t> MakeStrips(const std::vector<uint32_t>& triangles)
{
    return StripMaker(triangles).Make();
}
} // namespace pkzlib::geometry_detail
