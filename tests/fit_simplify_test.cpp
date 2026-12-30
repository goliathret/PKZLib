#include "../Resource/Fit/FitSimplify.h"
#include "test_helpers.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>

using namespace pkzlib::fit;
using TestHelpers::Check;
using TestHelpers::Rejects;

namespace
{
constexpr float kTurn = 6.2831853f, kRadius = .1f, kLength = 1;

using Place = std::tuple<float, float, float>;
Place PlaceOf(const Vertex& vertex) { return {vertex.position.x, vertex.position.y, vertex.position.z}; }

BUVector3 Cross(const Mesh& mesh, size_t at)
{
    const BUVector3& a = mesh.vertices[mesh.triangles[at]].position;
    return (mesh.vertices[mesh.triangles[at + 1]].position - a) ^ (mesh.vertices[mesh.triangles[at + 2]].position - a);
}

// An upright arm that bends in the middle: two meshes that meet there, each with a texture seam down its side.
Model Arm(uint32_t sides, uint32_t rings)
{
    Model model;
    model.materials.resize(2);
    model.materials[0].colorMap.image = model.materials[1].colorMap.image = 0;
    model.joints = {{"Upper", UINT32_MAX, {0, 0, 0}}, {"Lower", 0, {0, kLength / 2, 0}}};
    for (uint32_t half = 0; half < 2; ++half)
    {
        Mesh mesh;
        mesh.material = half;
        for (uint32_t ring = 0; ring <= rings; ++ring)
        {
            for (uint32_t side = 0; side <= sides; ++side)
            {
                const float angle = kTurn * float(side % sides) / float(sides), height = (float(half) + float(ring) / float(rings)) / 2;
                const float lower = std::min(std::max((height - .4f) / .2f, 0.f), 1.f);
                Vertex vertex;
                vertex.normal = {std::sin(angle), 0, std::cos(angle)};
                vertex.position = vertex.normal * kRadius + BUVector3(0, height * kLength, 0);
                vertex.uv = {float(side) / float(sides), float(ring) / float(rings)};
                vertex.joints = {0, 1};
                vertex.weights = {1 - lower, lower};
                mesh.vertices.push_back(vertex);
                if (ring == rings || side == sides)
                    continue;
                const uint32_t a = ring * (sides + 1) + side, b = a + 1, c = a + sides + 1, d = c + 1;
                mesh.triangles.insert(mesh.triangles.end(), {a, b, d, a, d, c});
            }
        }
        model.meshes.push_back(std::move(mesh));
    }
    return model;
}

void CheckValid(const Model& model, size_t limit)
{
    Check(model.VertexCount() <= limit, "A model has too many vertices");
    for (const Mesh& mesh : model.meshes)
    {
        std::set<uint32_t> used(mesh.triangles.begin(), mesh.triangles.end());
        Check(used.size() == mesh.vertices.size() && *used.rbegin() + 1 == used.size(), "A mesh has a vertex that nothing uses");
        for (size_t i = 0; i < mesh.triangles.size(); i += 3)
            Check(Cross(mesh, i).Length() > 1e-9f, "A triangle has no area");
        for (const Vertex& vertex : mesh.vertices)
        {
            const auto isUsed = [](float weight) { return weight != 0; };
            float sum = 0;
            for (const float weight : vertex.weights)
                sum += weight;
            Check(std::abs(sum - 1) < 1e-5f && std::count_if(vertex.weights.begin(), vertex.weights.end(), isUsed) <= 4,
                  "The weights of a vertex are wrong");
        }
    }
}

size_t OpenEdges(const Model& model)
{
    std::map<std::pair<Place, Place>, int> edges;
    for (const Mesh& mesh : model.meshes)
    {
        for (size_t i = 0; i < mesh.triangles.size(); ++i)
        {
            const size_t next = i % 3 == 2 ? i - 2 : i + 1;
            const Place a = PlaceOf(mesh.vertices[mesh.triangles[i]]), b = PlaceOf(mesh.vertices[mesh.triangles[next]]);
            ++edges[std::minmax(a, b)];
        }
    }
    return size_t(std::count_if(edges.begin(), edges.end(), [](const auto& edge) { return edge.second == 1; }));
}

void Weld()
{
    Model model = Arm(12, 4);
    const Model before = model;
    Mesh& mesh = model.meshes[0];
    std::vector<Vertex> loose;
    for (const uint32_t index : mesh.triangles)
        loose.push_back(mesh.vertices[index]);
    mesh.vertices = loose;
    for (uint32_t i = 0; i < mesh.triangles.size(); ++i)
        mesh.triangles[i] = i;
    mesh.triangles.insert(mesh.triangles.end(), {0, 0, 1, 1, 2, 1});
    Simplify(model, before.VertexCount());
    Check(model.VertexCount() == before.VertexCount() && model.TriangleCount() == before.TriangleCount() && model.notes.empty(),
          "Equal vertices were not joined");
    std::set<Place> places;
    for (const Mesh& part : before.meshes)
        for (const Vertex& vertex : part.vertices)
            places.insert(PlaceOf(vertex));
    for (const Mesh& part : model.meshes)
        for (const Vertex& vertex : part.vertices)
            Check(places.count(PlaceOf(vertex)), "A model under the limit was moved");
}

void Reduce()
{
    const Model source = Arm(32, 60);
    for (const size_t limit : {2000u, 600u, 250u})
    {
        Model model = source;
        Simplify(model, limit);
        CheckValid(model, limit);
        Check(model.VertexCount() + 4 > limit && model.meshes.size() == 2, "A model lost more than it had to");
        size_t middle = 0, ends = 0;
        std::set<Place> borders[2];
        for (size_t m = 0; m < 2; ++m)
        {
            const Mesh& mesh = model.meshes[m];
            for (size_t i = 0; i < mesh.triangles.size(); i += 3)
            {
                BUVector3 out;
                float least = 1, most = 0;
                for (size_t k = 0; k < 3; ++k)
                {
                    const Vertex& vertex = mesh.vertices[mesh.triangles[i + k]];
                    out += BUVector3(vertex.position.x, 0, vertex.position.z);
                    least = std::min(least, vertex.uv[0]);
                    most = std::max(most, vertex.uv[0]);
                }
                Check(Cross(mesh, i).Dot(out) > 0, "A triangle is turned over");
                Check(most - least < .5f, "A triangle crosses the texture seam");
            }
            for (const Vertex& vertex : mesh.vertices)
            {
                const BUVector3& p = vertex.position;
                Check(std::abs(std::hypot(p.x, p.z) - kRadius) < .006f, "The surface moved away");
                const float angle = std::atan2(p.x, p.z) / kTurn, u = vertex.uv[0] - std::floor(angle);
                Check(std::abs(u - std::round(u)) < .02f || std::abs(vertex.uv[0] - (angle < 0 ? angle + 1 : angle)) < .02f,
                      "The texture slid around");
                Check(std::abs(vertex.uv[1] - (p.y * 2 - float(m))) < .02f, "The texture slid along");
                middle += std::abs(p.y - .5f) <= .1501f;
                ends += p.y < .3f - 1e-3f;
                if (std::abs(p.y - .5f) < 1e-4f)
                    borders[m].insert(PlaceOf(vertex));
            }
        }
        Check(borders[0] == borders[1] && borders[0].size() > 5, "The meshes came apart");
        Check(middle > ends, "The joint lost its rings");
        std::set<Place> rims;
        for (const Mesh& mesh : model.meshes)
            for (const Vertex& vertex : mesh.vertices)
                if (vertex.position.y < 1e-4f || vertex.position.y > kLength - 1e-4f)
                    rims.insert(PlaceOf(vertex));
        Check(OpenEdges(model) == rims.size(), "The surface has holes");

        Model again = source;
        Simplify(again, limit);
        for (size_t m = 0; m < 2; ++m)
            Check(again.meshes[m].triangles == model.meshes[m].triangles &&
                      std::equal(again.meshes[m].vertices.begin(), again.meshes[m].vertices.end(),
                                 model.meshes[m].vertices.begin(), model.meshes[m].vertices.end(),
                                 [](const Vertex& a, const Vertex& b) { return PlaceOf(a) == PlaceOf(b) && a.uv == b.uv; }),
                  "Two runs gave different models");
    }
}

// Border vertices that follow different joints still belong together.
void DifferentWeights()
{
    Model model = Arm(24, 30);
    for (Vertex& vertex : model.meshes[1].vertices)
        vertex.weights = {0, 1};
    Simplify(model, 300);
    CheckValid(model, 300);
    std::set<Place> borders[2];
    for (size_t m = 0; m < 2; ++m)
        for (const Vertex& vertex : model.meshes[m].vertices)
            if (std::abs(vertex.position.y - .5f) < 1e-4f)
                borders[m].insert(PlaceOf(vertex));
    Check(borders[0] == borders[1] && !borders[0].empty(), "A border with different weights came apart");
}

void FlatShading()
{
    Model model = Arm(24, 30);
    for (Mesh& mesh : model.meshes)
    {
        std::vector<Vertex> loose;
        for (size_t i = 0; i < mesh.triangles.size(); ++i)
        {
            Vertex vertex = mesh.vertices[mesh.triangles[i]];
            vertex.normal = Cross(mesh, i - i % 3);
            vertex.normal.Normalize();
            loose.push_back(vertex);
        }
        mesh.vertices = loose;
        for (uint32_t i = 0; i < mesh.triangles.size(); ++i)
            mesh.triangles[i] = i;
    }
    Simplify(model, 500);
    CheckValid(model, 500);
    Check(model.notes.empty(), "Hard edges kept a model large");
}

void Loose()
{
    Model model;
    model.joints = {{"Root", UINT32_MAX, {}}};
    Mesh mesh;
    const auto add = [&](float x, float size)
    {
        for (const BUVector3& corner : {BUVector3(0, 0, 0), BUVector3(1, 0, 0), BUVector3(0, 1, 0)})
        {
            Vertex vertex;
            vertex.position = corner * size + BUVector3(x, 0, 0);
            vertex.normal = {0, 0, 1};
            vertex.weights = {1};
            mesh.triangles.push_back(uint32_t(mesh.vertices.size()));
            mesh.vertices.push_back(vertex);
        }
    };
    add(0, 1);
    for (int i = 0; i < 50; ++i)
        add(2 + float(i) * .1f, .001f);
    add(8, 1);
    model.meshes = {mesh};
    Model small = model;
    Simplify(model, 60);
    CheckValid(model, 60);
    Check(model.notes.size() == 1, "Parts were left out without a note");
    Simplify(small, 2);
    Check(small.VertexCount() == 6 && small.notes.size() == 2, "The largest parts were not kept");
}

void Odd()
{
    Model empty;
    Simplify(empty, 0);
    Check(empty.meshes.empty() && empty.notes.empty(), "An empty model changed");

    Model point = Arm(6, 2);
    for (Mesh& mesh : point.meshes)
        for (Vertex& vertex : mesh.vertices)
            vertex.position = {1, 1, 1};
    Simplify(point, 3);
    Check(point.meshes.empty(), "A model without area was kept");

    Model none = Arm(16, 8);
    Simplify(none, 0);
    Check(!none.notes.empty() && none.TriangleCount(), "A limit that can not be reached has no note");

    const auto isRejected = [](auto change)
    {
        Model model = Arm(6, 2);
        change(model);
        return Rejects([&] { Simplify(model, 10); });
    };
    Check(isRejected([](Model& m) { m.meshes[0].triangles[4] = 9999; }) &&
              isRejected([](Model& m) { m.meshes[0].triangles.pop_back(); }) &&
              isRejected([](Model& m) { m.meshes[1].vertices[3].position.y = NAN; }) &&
              isRejected([](Model& m) { m.meshes[1].vertices[3].uv[1] = INFINITY; }) &&
              isRejected([](Model& m) { m.meshes[1].vertices[3].joints[1] = 7, m.meshes[1].vertices[3].weights[1] = 1; }),
          "A damaged model was accepted");

    Model random = Arm(24, 20);
    uint32_t state = 1;
    for (Mesh& mesh : random.meshes)
    {
        for (uint32_t& index : mesh.triangles)
        {
            state = state * 1664525 + 1013904223;
            index = (state >> 8) % uint32_t(mesh.vertices.size());
        }
    }
    Simplify(random, 100);
    for (const Mesh& mesh : random.meshes)
        for (const uint32_t index : mesh.triangles)
            Check(index < mesh.vertices.size(), "A tangled model has a wrong triangle");
}
} // namespace

int main()
{
    try
    {
        Weld();
        Reduce();
        DifferentWeights();
        FlatShading();
        Loose();
        Odd();
        std::puts("Simplify tests passed");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
