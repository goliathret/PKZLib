#include "FitSimplify.h"
#include "FitMath.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <queue>
#include <stdexcept>
#include <tuple>
#include <unordered_map>

namespace pkzlib::fit
{
namespace
{
constexpr uint32_t kNone = UINT32_MAX;
constexpr double kNever = std::numeric_limits<double>::infinity();
constexpr size_t kMaxWeights = 4, kChannels = 5, kMaxFan = 256;

constexpr float kWeldDistance = 1e-5f, kMinHeight = 1e-6f, kPartSize = .01f;
constexpr float kNormalScale = .004f, kMaxLever = .15f;
constexpr float kUVScale = .5f, kBend = .25f, kMaxSharedShift = .5f, kMinQuality = .03f, kMinTurn = .3f;
constexpr double kBorderWeight = 4, kSeamWeight = 1, kSpacing = 1e-4, kDetail = 3;

struct Stage
{
    float creaseAngle, maxError;
    bool canSlideSeams;
};
constexpr Stage kStages[] = {
    {1, .002f, false}, {30, .002f, false},  {60, .004f, false},
    {180, .006f, false}, {180, .01f, true}, {180, std::numeric_limits<float>::infinity(), true},
};

struct Skin
{
    std::array<uint32_t, kMaxWeights> joints{};
    std::array<float, kMaxWeights> weights{};
    size_t count = 0;
};

Skin MakeSkin(std::vector<std::pair<uint32_t, float>>& influences)
{
    std::sort(influences.begin(), influences.end());
    size_t used = 0;
    for (const auto& [joint, weight] : influences)
    {
        if (!(weight > 0))
            continue;
        if (used && influences[used - 1].first == joint)
            influences[used - 1].second += weight;
        else
            influences[used++] = {joint, weight};
    }
    influences.resize(used);
    std::stable_sort(influences.begin(), influences.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    influences.resize(std::min(used, kMaxWeights));
    while (!influences.empty() && influences.back().second < influences.front().second * 1e-4f)
        influences.pop_back();
    std::sort(influences.begin(), influences.end());

    Skin skin;
    float sum = 0;
    for (const auto& influence : influences)
        sum += influence.second;
    for (const auto& [joint, weight] : influences)
    {
        skin.joints[skin.count] = joint;
        skin.weights[skin.count++] = weight / sum;
    }
    return skin;
}

Skin Blend(const Skin& a, const Skin& b, float t)
{
    if (t <= 0)
        return a;
    if (t >= 1)
        return b;
    std::vector<std::pair<uint32_t, float>> influences;
    for (size_t i = 0; i < a.count; ++i)
        influences.push_back({a.joints[i], a.weights[i] * (1 - t)});
    for (size_t i = 0; i < b.count; ++i)
        influences.push_back({b.joints[i], b.weights[i] * t});
    return MakeSkin(influences);
}

float Shift(const Skin& a, const Skin& b)
{
    float sum = 0;
    size_t i = 0, k = 0;
    while (i < a.count || k < b.count)
    {
        if (k == b.count || (i < a.count && a.joints[i] < b.joints[k]))
            sum += a.weights[i++];
        else if (i == a.count || b.joints[k] < a.joints[i])
            sum += b.weights[k++];
        else
            sum += std::abs(a.weights[i++] - b.weights[k++]);
    }
    return sum / 2;
}

struct Quadric
{
    double xx = 0, xy = 0, xz = 0, yy = 0, yz = 0, zz = 0, x = 0, y = 0, z = 0, constant = 0;

    void AddPlane(const BUVector3& n, double d, double weight)
    {
        const double a = n.x, b = n.y, c = n.z;
        xx += weight * a * a;
        xy += weight * a * b;
        xz += weight * a * c;
        yy += weight * b * b;
        yz += weight * b * c;
        zz += weight * c * c;
        x += weight * a * d;
        y += weight * b * d;
        z += weight * c * d;
        constant += weight * d * d;
    }
    Quadric& operator+=(const Quadric& other)
    {
        xx += other.xx;
        xy += other.xy;
        xz += other.xz;
        yy += other.yy;
        yz += other.yz;
        zz += other.zz;
        x += other.x;
        y += other.y;
        z += other.z;
        constant += other.constant;
        return *this;
    }
    double At(const BUVector3& p) const
    {
        const double a = p.x, b = p.y, c = p.z;
        return a * (xx * a + 2 * (xy * b + xz * c + x)) + b * (yy * b + 2 * (yz * c + y)) + c * (zz * c + 2 * z) + constant;
    }
    bool Best(const BUVector3& guess, BUVector3& best) const
    {
        const double hold = (xx + yy + zz) * 1e-3;
        const double a = xx + hold, d = yy + hold, f = zz + hold;
        const double u = hold * guess.x - x, v = hold * guess.y - y, w = hold * guess.z - z;
        const double ca = d * f - yz * yz, cb = xz * yz - xy * f, cc = xy * yz - xz * d;
        const double determinant = a * ca + xy * cb + xz * cc;
        if (!(determinant > 0))
            return false;
        best.x = float((ca * u + cb * v + cc * w) / determinant);
        best.y = float((cb * u + (a * f - xz * xz) * v + (xy * xz - a * yz) * w) / determinant);
        best.z = float((cc * u + (xy * xz - a * yz) * v + (a * d - xy * xy) * w) / determinant);
        return std::isfinite(best.x) && std::isfinite(best.y) && std::isfinite(best.z);
    }
};

using Values = std::array<double, kChannels>;

struct Field
{
    Quadric shape;
    std::array<std::array<double, 4>, kChannels> slopes{};
    double weight = 0;

    void Add(const std::array<BUVector3, 3>& p, const std::array<Values, 3>& values, const BUVector3& cross, double amount)
    {
        const double area = cross.Length();
        const BUVector3 normal = cross / float(area), first = p[1] - p[0], second = p[2] - p[0];
        const BUVector3 along = second ^ normal, across = normal ^ first;
        for (size_t i = 0; i < kChannels; ++i)
        {
            const double u = (values[1][i] - values[0][i]) / area, v = (values[2][i] - values[0][i]) / area;
            const BUVector3 slope(float(along.x * u + across.x * v), float(along.y * u + across.y * v),
                                  float(along.z * u + across.z * v));
            const double start = values[0][i] - (double(slope.x) * p[0].x + double(slope.y) * p[0].y + double(slope.z) * p[0].z);
            shape.AddPlane(slope, start, amount);
            slopes[i][0] += amount * slope.x;
            slopes[i][1] += amount * slope.y;
            slopes[i][2] += amount * slope.z;
            slopes[i][3] += amount * start;
        }
        weight += amount;
    }
    Field& operator+=(const Field& other)
    {
        shape += other.shape;
        for (size_t i = 0; i < kChannels; ++i)
            for (size_t k = 0; k < 4; ++k)
                slopes[i][k] += other.slopes[i][k];
        weight += other.weight;
        return *this;
    }
    double At(const BUVector3& p, const Values& values) const
    {
        double error = shape.At(p);
        for (size_t i = 0; i < kChannels; ++i)
        {
            const auto& slope = slopes[i];
            error += values[i] * (weight * values[i] - 2 * (slope[0] * p.x + slope[1] * p.y + slope[2] * p.z + slope[3]));
        }
        return std::max(error, 0.);
    }
};

struct Surface
{
    BUVector3 normal;
    std::array<float, 2> uv{};
    std::array<float, 4> color{};
};

Surface Blend(const Surface& a, const Surface& b, float t)
{
    if (t <= 0)
        return a;
    if (t >= 1)
        return b;
    Surface result;
    result.normal = a.normal * (1 - t) + b.normal * t;
    result.normal.Normalize();
    if (result.normal.LengthSquared() < .5f)
        result.normal = t < .5f ? a.normal : b.normal;
    for (size_t i = 0; i < 2; ++i)
        result.uv[i] = a.uv[i] * (1 - t) + b.uv[i] * t;
    for (size_t i = 0; i < 4; ++i)
        result.color[i] = a.color[i] * (1 - t) + b.color[i] * t;
    return result;
}

struct Corner
{
    uint32_t mesh, point;
    Surface surface;
    Skin skin;
    BUVector3 position;
    Field field;
    uint32_t uses = 0;
};

struct Point
{
    BUVector3 position;
    Skin skin;
    Quadric shape;
    double weight = 0;
    float detail = 1, skinError = 0;
    std::vector<uint32_t> triangles;
    uint32_t stamp = 0;
    bool isBorder = false;
};

struct Triangle
{
    uint32_t mesh;
    std::array<uint32_t, 3> corners;
    bool isUsed = true;
};

struct Placed
{
    uint32_t corner, target;
    Surface surface;
};

struct Move
{
    double cost = kNever, error = kNever;
    uint32_t from = kNone, to = kNone;
    BUVector3 position;
    float along = 1, skinError = 0;
    std::vector<Placed> placed;
};

struct Candidate
{
    double cost;
    uint32_t a, b, stampA, stampB;

    bool operator<(const Candidate& other) const
    {
        return std::tie(cost, a, b) > std::tie(other.cost, other.a, other.b);
    }
};

std::array<float, 3> Barycentric(const BUVector3& p, const std::array<BUVector3, 3>& corners)
{
    const BUVector3 a = corners[1] - corners[0], b = corners[2] - corners[0], offset = p - corners[0], n = a ^ b;
    const float scale = n.LengthSquared();
    if (!(scale > 0))
        return {-1e6f, -1e6f, -1e6f};
    const float u = (offset ^ b).Dot(n) / scale, v = (a ^ offset).Dot(n) / scale;
    return {1 - u - v, u, v};
}

float Quality(const std::array<BUVector3, 3>& p, float area)
{
    const float longest = std::max({(p[1] - p[0]).LengthSquared(), (p[2] - p[1]).LengthSquared(), (p[0] - p[2]).LengthSquared()});
    return longest > 0 ? area / longest : 0;
}

class Simplifier
{
public:
    explicit Simplifier(Model& model) : model(model)
    {
        Measure();
        ReadPoints();
        ReadTriangles();
    }

    void Run(size_t maxVertices)
    {
        limit = maxVertices;
        if (vertexCount > limit)
        {
            isSimplified = true;
            Prepare();
            for (const Stage& stage : kStages)
            {
                MergeCreases(stage.creaseAngle);
                while (vertexCount > limit && Collapse(stage)) {}
            }
            DropParts();
        }
        Write();
        if (vertexCount > limit)
            model.notes.push_back("The model still has " + std::to_string(vertexCount) + " vertices and not " +
                                  std::to_string(limit) + ": its shape can not be reduced further.");
    }

private:
    void Measure()
    {
        BUVector3 least(INFINITY, INFINITY, INFINITY), most = -least;
        double area = 0;
        for (const Mesh& mesh : model.meshes)
        {
            if (mesh.triangles.size() % 3)
                throw std::runtime_error("The mesh \"" + mesh.name + "\" has an incomplete triangle.");
            for (const uint32_t index : mesh.triangles)
            {
                if (index >= mesh.vertices.size())
                    throw std::runtime_error("The mesh \"" + mesh.name + "\" has a triangle without a vertex.");
            }
            for (const Vertex& vertex : mesh.vertices)
            {
                const BUVector3 &p = vertex.position, &n = vertex.normal;
                bool isFinite = std::isfinite(p.LengthSquared()) && std::isfinite(n.LengthSquared());
                for (const float value : vertex.uv)
                    isFinite = isFinite && std::abs(value) < 1e9f;
                for (const float value : vertex.color)
                    isFinite = isFinite && std::abs(value) < 1e9f;
                for (size_t i = 0; i < Vertex::kMaxInfluences; ++i)
                {
                    isFinite = isFinite && std::abs(vertex.weights[i]) < 1e9f;
                    if (vertex.weights[i] > 0 && vertex.joints[i] >= model.joints.size())
                        throw std::runtime_error("The mesh \"" + mesh.name + "\" follows a joint that does not exist.");
                }
                if (!isFinite)
                    throw std::runtime_error("The mesh \"" + mesh.name + "\" has a vertex with an impossible number.");
                least.Min(p);
                most.Max(p);
            }
            for (size_t i = 0; i < mesh.triangles.size(); i += 3)
            {
                const BUVector3& corner = mesh.vertices[mesh.triangles[i]].position;
                area += (mesh.vertices[mesh.triangles[i + 1]].position - corner)
                            .Cross(mesh.vertices[mesh.triangles[i + 2]].position - corner).Length() / 2;
            }
        }
        size = std::min((most - least).Length(), 4 * float(std::sqrt(area)));
        if (!(size > 0) || !std::isfinite(size))
            size = 1;
        for (const Joint& joint : model.joints)
        {
            std::string name = joint.name;
            std::transform(name.begin(), name.end(), name.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            bool isDetailed = false;
            for (const char* part : {"head", "face", "jaw", "eye", "hand", "finger", "thumb"})
                isDetailed = isDetailed || name.find(part) != std::string::npos;
            details.push_back(isDetailed ? float(kDetail) : 1);
        }
    }

    uint32_t FindPoint(const BUVector3& position, const Skin& skin)
    {
        const float reach = size * kWeldDistance, cell = reach * 4;
        const auto key = [&](float x, float y, float z)
        {
            const auto part = [&](float value) { return uint64_t(int64_t(std::floor(double(value) / cell))) & 0x1FFFFF; };
            return part(x) | part(y) << 21 | part(z) << 42;
        };
        uint32_t found = kNone;
        std::vector<uint32_t> twins;
        uint64_t seen[8];
        size_t seenCount = 0;
        for (int side = 0; side < 8; ++side)
        {
            const uint64_t near = key(position.x + (side & 1 ? reach : -reach), position.y + (side & 2 ? reach : -reach),
                                      position.z + (side & 4 ? reach : -reach));
            if (std::find(seen, seen + seenCount, near) != seen + seenCount)
                continue;
            seen[seenCount++] = near;
            const auto bucket = grid.find(near);
            if (bucket == grid.end())
                continue;
            for (const uint32_t point : bucket->second)
            {
                if ((points[point].position - position).Length() > reach)
                    continue;
                if (Shift(points[point].skin, skin) >= kMaxSharedShift)
                    twins.push_back(point);
                else if (point < found)
                    found = point;
            }
        }
        if (found != kNone)
            return found;
        points.emplace_back();
        points.back().position = position;
        points.back().skin = skin;
        grid[key(position.x, position.y, position.z)].push_back(uint32_t(points.size() - 1));
        for (const uint32_t twin : twins)
            splits.push_back({twin, uint32_t(points.size() - 1)});
        return uint32_t(points.size() - 1);
    }

    void ReadPoints()
    {
        std::map<std::array<int64_t, 19>, uint32_t> known;
        std::vector<std::pair<uint32_t, float>> influences;
        std::vector<uint32_t> cornerCounts;
        for (uint32_t m = 0; m < model.meshes.size(); ++m)
        {
            std::vector<uint32_t> indices;
            for (const Vertex& vertex : model.meshes[m].vertices)
            {
                influences.clear();
                for (size_t i = 0; i < Vertex::kMaxInfluences; ++i)
                    influences.push_back({vertex.joints[i], vertex.weights[i]});
                Corner corner{};
                corner.mesh = m;
                corner.skin = MakeSkin(influences);
                corner.position = vertex.position;
                corner.point = FindPoint(vertex.position, corner.skin);
                corner.surface = {vertex.normal, vertex.uv, vertex.color};

                std::array<int64_t, 19> key{m, corner.point};
                size_t at = 2;
                const auto add = [&](float value, float scale) { key[at++] = std::llround(double(value) * scale); };
                add(vertex.normal.x, 512);
                add(vertex.normal.y, 512);
                add(vertex.normal.z, 512);
                for (const float value : vertex.uv)
                    add(value, 65536);
                for (const float value : vertex.color)
                    add(value, 255);
                for (size_t i = 0; i < kMaxWeights; ++i)
                {
                    key[at++] = corner.skin.joints[i];
                    add(corner.skin.weights[i], 255);
                }
                const auto [place, isNew] = known.emplace(key, uint32_t(corners.size()));
                if (isNew)
                {
                    cornerCounts.resize(points.size());
                    Point& point = points[corner.point];
                    point.skin = Blend(point.skin, corner.skin, 1.f / ++cornerCounts[corner.point]);
                    corners.push_back(std::move(corner));
                }
                indices.push_back(place->second);
            }
            cornerOf.push_back(std::move(indices));
        }
        grid.clear();
    }

    void ReadTriangles()
    {
        std::map<std::array<uint32_t, 3>, bool> known;
        for (uint32_t m = 0; m < model.meshes.size(); ++m)
        {
            const std::vector<uint32_t>& indices = model.meshes[m].triangles;
            for (size_t i = 0; i < indices.size(); i += 3)
            {
                Triangle triangle{m, {cornerOf[m][indices[i]], cornerOf[m][indices[i + 1]], cornerOf[m][indices[i + 2]]}};
                const auto p = Positions(triangle);
                const float longest = std::sqrt(std::max({(p[1] - p[0]).LengthSquared(), (p[2] - p[1]).LengthSquared(),
                                                          (p[0] - p[2]).LengthSquared()}));
                const auto at = PointsOf(triangle);
                if (at[0] == at[1] || at[1] == at[2] || at[2] == at[0] ||
                    !(((p[1] - p[0]) ^ (p[2] - p[0])).Length() > longest * size * kMinHeight))
                    continue;
                auto key = triangle.corners;
                std::rotate(key.begin(), std::min_element(key.begin(), key.end()), key.end());
                if (!known.emplace(key, true).second)
                    continue;
                for (const uint32_t corner : triangle.corners)
                    Use(corner);
                triangles.push_back(triangle);
            }
        }
    }

    void Use(uint32_t corner)
    {
        if (!corners[corner].uses++)
            ++vertexCount;
    }
    void Release(uint32_t corner)
    {
        if (!--corners[corner].uses)
            --vertexCount;
    }

    std::array<uint32_t, 3> PointsOf(const Triangle& t) const
    {
        return {corners[t.corners[0]].point, corners[t.corners[1]].point, corners[t.corners[2]].point};
    }
    std::array<BUVector3, 3> Positions(const Triangle& t) const
    {
        const auto at = PointsOf(t);
        return {points[at[0]].position, points[at[1]].position, points[at[2]].position};
    }
    static uint32_t Find(const std::array<uint32_t, 3>& list, uint32_t value)
    {
        return uint32_t(std::find(list.begin(), list.end(), value) - list.begin());
    }
    static void AddOnce(std::vector<uint32_t>& list, uint32_t value)
    {
        if (std::find(list.begin(), list.end(), value) == list.end())
            list.push_back(value);
    }

    Values ValuesOf(uint32_t mesh, const Surface& surface) const
    {
        const float scale = size * kNormalScale;
        return {double(surface.uv[0]) * uvScales[mesh], double(surface.uv[1]) * uvScales[mesh], double(surface.normal.x) * scale,
                double(surface.normal.y) * scale, double(surface.normal.z) * scale};
    }

    static float UVArea(const std::array<const Surface*, 3>& s)
    {
        return (s[1]->uv[0] - s[0]->uv[0]) * (s[2]->uv[1] - s[0]->uv[1]) -
               (s[2]->uv[0] - s[0]->uv[0]) * (s[1]->uv[1] - s[0]->uv[1]);
    }

    bool IsTextured(uint32_t mesh) const
    {
        const uint32_t index = model.meshes[mesh].material;
        if (index >= model.materials.size())
            return true;
        const Material& material = model.materials[index];
        for (const Texture* map :
             {&material.colorMap, &material.normalMap, &material.metallicRoughnessMap, &material.emissiveMap})
        {
            if (map->image != Texture::kNone)
                return true;
        }
        return false;
    }

    void Prepare()
    {
        std::vector<double> areas(model.meshes.size()), uvAreas(model.meshes.size());
        for (const Triangle& triangle : triangles)
        {
            const auto p = Positions(triangle);
            areas[triangle.mesh] += ((p[1] - p[0]) ^ (p[2] - p[0])).Length();
            uvAreas[triangle.mesh] += std::abs(UVArea(Surfaces(triangle)));
        }
        for (uint32_t m = 0; m < model.meshes.size(); ++m)
        {
            isTextured.push_back(IsTextured(m));
            uvScales.push_back(isTextured[m] && uvAreas[m] > 1e-12 ? kUVScale * std::sqrt(areas[m] / uvAreas[m]) : 0);
        }
        for (uint32_t t = 0; t < triangles.size(); ++t)
        {
            for (const uint32_t point : PointsOf(triangles[t]))
                points[point].triangles.push_back(t);
        }
        CloseBorders();
        for (Point& point : points)
        {
            point.detail = point.skin.count ? 0.f : 1.f;
            for (size_t i = 0; i < point.skin.count; ++i)
                point.detail += point.skin.weights[i] * details[point.skin.joints[i]];
        }
        for (const Triangle& triangle : triangles)
        {
            const auto p = Positions(triangle);
            const auto at = PointsOf(triangle);
            const auto surfaces = Surfaces(triangle);
            const BUVector3 cross = (p[1] - p[0]) ^ (p[2] - p[0]);
            const float area = cross.Length();
            const BUVector3 normal = cross / area;
            const double weight = area / 2 * (points[at[0]].detail + points[at[1]].detail + points[at[2]].detail) / 3;
            Field field;
            if (Quality(p, area) > 1e-3f)
                field.Add(p, {ValuesOf(triangle.mesh, *surfaces[0]), ValuesOf(triangle.mesh, *surfaces[1]),
                              ValuesOf(triangle.mesh, *surfaces[2])}, cross, weight);
            for (size_t i = 0; i < 3; ++i)
            {
                Point& point = points[at[i]];
                point.weight += weight;
                point.shape.AddPlane(normal, -double(normal.Dot(p[0])), weight);
                corners[triangle.corners[i]].field += field;
            }
        }
        for (uint32_t a = 0; a < points.size(); ++a)
        {
            for (const uint32_t b : Neighbors(a))
            {
                if (a < b)
                    HoldEdge(a, b);
            }
        }
    }

    bool IsOpen(uint32_t point) const
    {
        std::map<uint32_t, uint32_t> tips;
        for (const uint32_t t : points[point].triangles)
        {
            const auto at = PointsOf(triangles[t]);
            const uint32_t i = Find(at, point), x = at[(i + 1) % 3], y = at[(i + 2) % 3];
            for (const auto& [side, tip] : {std::pair(x, y), std::pair(y, x)})
            {
                const auto [known, isNew] = tips.emplace(side, tip);
                if (!isNew && known->second != tip)
                    known->second = kNone;
            }
        }
        return std::any_of(tips.begin(), tips.end(), [](const auto& tip) { return tip.second != kNone; });
    }

    void CloseBorders()
    {
        for (const auto& [a, b] : splits)
        {
            if (points[a].triangles.empty() || points[b].triangles.empty() || !IsOpen(a) || !IsOpen(b))
                continue;
            for (const uint32_t t : points[b].triangles)
            {
                for (const uint32_t corner : triangles[t].corners)
                {
                    if (corners[corner].point == b)
                        corners[corner].point = a;
                }
                points[a].triangles.push_back(t);
            }
            points[a].skin = Blend(points[a].skin, points[b].skin, .5f);
            points[b].triangles.clear();
        }
    }

    std::array<const Surface*, 3> Surfaces(const Triangle& t) const
    {
        return {&corners[t.corners[0]].surface, &corners[t.corners[1]].surface, &corners[t.corners[2]].surface};
    }

    std::vector<uint32_t> Neighbors(uint32_t point) const
    {
        std::vector<uint32_t> neighbors;
        for (const uint32_t t : points[point].triangles)
        {
            for (const uint32_t other : PointsOf(triangles[t]))
            {
                if (other != point)
                    neighbors.push_back(other);
            }
        }
        std::sort(neighbors.begin(), neighbors.end());
        neighbors.erase(std::unique(neighbors.begin(), neighbors.end()), neighbors.end());
        return neighbors;
    }

    void HoldEdge(uint32_t a, uint32_t b)
    {
        if (points[a].triangles.size() > points[b].triangles.size())
            std::swap(a, b);
        std::vector<uint32_t> tips, left, right;
        std::vector<BUVector3> normals;
        for (const uint32_t t : points[a].triangles)
        {
            const auto at = PointsOf(triangles[t]);
            const uint32_t i = Find(at, a), k = Find(at, b);
            if (k == 3)
                continue;
            AddOnce(tips, at[3 - i - k]);
            AddOnce(left, triangles[t].corners[i]);
            AddOnce(right, triangles[t].corners[k]);
            const auto p = Positions(triangles[t]);
            normals.push_back((p[1] - p[0]) ^ (p[2] - p[0]));
        }
        const bool isBorder = tips.size() != 2;
        if (isBorder)
            points[a].isBorder = points[b].isBorder = true;
        else if (left.size() < 2 && right.size() < 2)
            return;
        const BUVector3 edge = points[b].position - points[a].position;
        const double weight = double(edge.LengthSquared()) * (isBorder ? kBorderWeight : kSeamWeight) *
                              (points[a].detail + points[b].detail) / 2 / double(normals.size());
        for (const BUVector3& normal : normals)
        {
            BUVector3 side = edge ^ normal;
            side.Normalize();
            const double distance = -double(side.Dot(points[a].position));
            points[a].shape.AddPlane(side, distance, weight);
            points[b].shape.AddPlane(side, distance, weight);
        }
    }

    void MergeCreases(float angle)
    {
        struct Crease
        {
            float cosine;
            uint32_t a, b;
        };
        const float least = std::cos(angle * kPi / 180) - 1e-6f;
        const auto cosine = [&](uint32_t a, uint32_t b)
        {
            const BUVector3 &n = corners[a].surface.normal, &o = corners[b].surface.normal;
            const float scale = std::sqrt(n.LengthSquared() * o.LengthSquared());
            return scale > 0 ? n.Dot(o) / scale : 1;
        };
        std::vector<Crease> creases;
        for (const Point& point : points)
        {
            std::vector<uint32_t> own;
            if (point.triangles.size() <= kMaxFan)
            {
                for (const uint32_t t : point.triangles)
                {
                    const auto at = PointsOf(triangles[t]);
                    AddOnce(own, triangles[t].corners[Find(at, uint32_t(&point - points.data()))]);
                }
            }
            for (size_t i = 0; i < own.size(); ++i)
            {
                for (size_t k = 0; k < i; ++k)
                {
                    const Corner &a = corners[own[k]], &b = corners[own[i]];
                    if (a.mesh == b.mesh && cosine(own[k], own[i]) >= least &&
                        (!isTextured[a.mesh] || (std::abs(a.surface.uv[0] - b.surface.uv[0]) < 2e-5f &&
                                                std::abs(a.surface.uv[1] - b.surface.uv[1]) < 2e-5f)))
                        creases.push_back({cosine(own[k], own[i]), own[k], own[i]});
                }
            }
        }
        std::stable_sort(creases.begin(), creases.end(), [](const Crease& a, const Crease& b) { return a.cosine > b.cosine; });
        std::unordered_map<uint32_t, uint32_t> merged;
        const auto current = [&](uint32_t corner)
        {
            for (auto found = merged.find(corner); found != merged.end(); found = merged.find(corner))
                corner = found->second;
            return corner;
        };
        for (const Crease& crease : creases)
        {
            if (vertexCount <= limit)
                return;
            const uint32_t a = current(crease.a), b = current(crease.b);
            if (a == b || cosine(a, b) < least)
                continue;
            const double sum = corners[a].field.weight + corners[b].field.weight;
            corners[a].surface =
                Blend(corners[a].surface, corners[b].surface, sum > 0 ? float(corners[b].field.weight / sum) : .5f);
            corners[a].field += corners[b].field;
            for (const uint32_t t : points[corners[a].point].triangles)
                Replace(t, b, a);
            merged[b] = a;
        }
    }

    void Replace(uint32_t t, uint32_t from, uint32_t to)
    {
        for (uint32_t& corner : triangles[t].corners)
        {
            if (corner == from && from != to)
            {
                Use(to);
                Release(from);
                corner = to;
            }
        }
    }

    bool HasPoint(uint32_t t, uint32_t point) const { return Find(PointsOf(triangles[t]), point) < 3; }

    bool Pair(uint32_t from, uint32_t to, bool canSlide, std::vector<Placed>& placed) const
    {
        placed.clear();
        for (const uint32_t t : points[from].triangles)
        {
            const auto at = PointsOf(triangles[t]);
            const uint32_t k = Find(at, to);
            if (k == 3)
                continue;
            const uint32_t corner = triangles[t].corners[Find(at, from)], target = triangles[t].corners[k];
            const auto known = std::find_if(placed.begin(), placed.end(), [&](const Placed& p) { return p.corner == corner; });
            if (known == placed.end())
                placed.push_back({corner, target, {}});
            else if (known->target != target)
                return false;
        }
        for (const uint32_t t : points[from].triangles)
        {
            const uint32_t corner = triangles[t].corners[Find(PointsOf(triangles[t]), from)];
            if (std::any_of(placed.begin(), placed.end(), [&](const Placed& p) { return p.corner == corner; }))
                continue;
            if (!canSlide)
                return false;
            placed.push_back({corner, corner, {}});
        }
        return true;
    }

    bool Slide(uint32_t corner, const BUVector3& position, Surface& surface) const
    {
        float best = -1;
        for (const uint32_t t : points[corners[corner].point].triangles)
        {
            const Triangle& triangle = triangles[t];
            if (Find(triangle.corners, corner) == 3)
                continue;
            const auto parts = Barycentric(position, Positions(triangle));
            const float least = std::min({parts[0], parts[1], parts[2]});
            if (least <= best)
                continue;
            best = least;
            const auto s = Surfaces(triangle);
            surface = corners[corner].surface;
            for (size_t i = 0; i < 2; ++i)
                surface.uv[i] = parts[0] * s[0]->uv[i] + parts[1] * s[1]->uv[i] + parts[2] * s[2]->uv[i];
        }
        return best > -1;
    }

    bool IsPossible(uint32_t a, uint32_t b, bool& isBorder) const
    {
        const Point &pointA = points[a], &pointB = points[b];
        if (pointA.triangles.size() + pointB.triangles.size() > kMaxFan)
            return false;
        std::vector<uint32_t> tips;
        std::vector<std::array<uint32_t, 2>> sidesA;
        const auto side = [&](uint32_t t, uint32_t point)
        {
            const auto at = PointsOf(triangles[t]);
            const uint32_t i = Find(at, point);
            const uint32_t x = at[(i + 1) % 3], y = at[(i + 2) % 3];
            return std::array<uint32_t, 2>{std::min(x, y), std::max(x, y)};
        };
        for (const uint32_t t : pointA.triangles)
        {
            const auto ends = side(t, a);
            if (ends[0] == b || ends[1] == b)
                AddOnce(tips, ends[0] == b ? ends[1] : ends[0]);
            else
                sidesA.push_back(ends);
        }
        isBorder = tips.size() != 2;
        size_t shared = 0, rest = 0;
        const std::vector<uint32_t> nearA = Neighbors(a), nearB = Neighbors(b);
        for (const uint32_t point : nearA)
            shared += std::binary_search(nearB.begin(), nearB.end(), point);
        for (const uint32_t t : pointB.triangles)
        {
            const auto ends = side(t, b);
            if (ends[0] == a || ends[1] == a)
                continue;
            ++rest;
            if (std::find(sidesA.begin(), sidesA.end(), ends) != sidesA.end())
                return false;
        }
        return shared == tips.size() && rest + sidesA.size();
    }

    float SkinError(uint32_t removed, const Skin& skin, const std::vector<std::array<uint32_t, 2>>& ring,
                    const BUVector3& position) const
    {
        const Point& old = points[removed];
        if (!old.skin.count)
            return 0;
        float best = -INFINITY;
        std::array<float, 3> parts{};
        std::array<uint32_t, 2> ends{};
        for (const auto& side : ring)
        {
            const auto found =
                Barycentric(old.position, {position, points[side[0]].position, points[side[1]].position});
            const float least = std::min({found[0], found[1], found[2]});
            if (least > best)
            {
                best = least;
                parts = found;
                ends = side;
            }
        }
        if (best == -INFINITY)
            return 0;
        float sum = 0;
        for (float& part : parts)
            sum += part = std::max(part, 0.f);
        const Skin* skins[] = {&skin, &points[ends[0]].skin, &points[ends[1]].skin};
        float shift = 0;
        for (size_t i = 0; i < old.skin.count; ++i)
        {
            float weight = 0;
            for (size_t k = 0; k < 3; ++k)
            {
                for (size_t n = 0; n < skins[k]->count; ++n)
                {
                    if (skins[k]->joints[n] == old.skin.joints[i])
                        weight += skins[k]->weights[n] * parts[k] / sum;
                }
            }
            shift += std::max(old.skin.weights[i] - weight, 0.f);
        }
        const size_t main = size_t(std::max_element(old.skin.weights.begin(), old.skin.weights.end()) - old.skin.weights.begin());
        const float lever = (model.joints[old.skin.joints[main]].position - old.position).Length();
        return shift * std::min(lever, kMaxLever * size) + old.skinError;
    }

    float Bend(const BUVector3& position, const Skin& skin, uint32_t other) const
    {
        const float shift = kBend * Shift(skin, points[other].skin);
        return shift * shift * (position - points[other].position).LengthSquared();
    }

    void Weigh(Move& move, bool isBetween) const
    {
        const Point &from = points[move.from], &to = points[move.to];
        const Skin skin = Blend(from.skin, to.skin, move.along);
        const float detail = std::max(from.detail, to.detail);
        std::vector<std::array<uint32_t, 2>> ring;
        double bend = 0, area = 0;
        for (const uint32_t moved : {move.from, move.to})
        {
            if (moved == move.to && !isBetween)
                break;
            const Point& point = points[moved];
            for (const uint32_t t : point.triangles)
            {
                const Triangle& triangle = triangles[t];
                const auto at = PointsOf(triangle);
                const uint32_t i = Find(at, moved), x = at[(i + 1) % 3], y = at[(i + 2) % 3];
                auto p = Positions(triangle);
                const BUVector3 before = (p[1] - p[0]) ^ (p[2] - p[0]);
                const float areaBefore = before.Length();
                const bool isShared = x == move.from || x == move.to || y == move.from || y == move.to;
                if (!isShared || moved == move.from)
                {
                    bend -= areaBefore * std::max(Bend(point.position, point.skin, x), Bend(point.position, point.skin, y));
                    area += areaBefore;
                }
                if (isShared)
                    continue;
                const float qualityBefore = Quality(p, areaBefore);
                p[i] = move.position;
                const BUVector3 after = (p[1] - p[0]) ^ (p[2] - p[0]);
                const float areaAfter = after.Length(), quality = Quality(p, areaAfter);
                if (!(after.Dot(before) > kMinTurn * areaBefore * areaAfter) ||
                    (quality < kMinQuality && quality < qualityBefore))
                    return;
                auto surfaces = Surfaces(triangle);
                const float uvBefore = UVArea(surfaces);
                const bool wasOutward = surfaces[i]->normal.Dot(before) > 0;
                for (const Placed& placed : move.placed)
                {
                    if (placed.corner == triangle.corners[i] || placed.target == triangle.corners[i])
                        surfaces[i] = &placed.surface;
                }
                if (isTextured[triangle.mesh] && uvBefore * UVArea(surfaces) < 0)
                    return;
                if (wasOutward && surfaces[i]->normal.Dot(after) < 0)
                    return;
                bend += areaAfter * std::max(Bend(move.position, skin, x), Bend(move.position, skin, y));
                ring.push_back({x, y});
            }
        }

        double cost = std::max(from.shape.At(move.position) + to.shape.At(move.position), 0.);
        size_t saved = 0;
        for (const Placed& placed : move.placed)
        {
            const Values values = ValuesOf(corners[placed.corner].mesh, placed.surface);
            const bool isMerged = placed.corner != placed.target;
            saved += isMerged;
            cost += corners[placed.corner].field.At(move.position, values) * (isMerged ? 1 : 10);
            if (isMerged)
                cost += corners[placed.target].field.At(move.position, values);
        }
        move.skinError = SkinError(move.from, skin, ring, move.position);
        if (isBetween)
            move.skinError = std::max(move.skinError, SkinError(move.to, skin, ring, move.position));
        cost += detail * (std::max(bend, 0.) / 2 + area / 6 * move.skinError * move.skinError);
        cost += kSpacing * area * (from.position - to.position).LengthSquared();
        if (!std::isfinite(cost) || !saved)
            return;
        move.error = std::sqrt(cost / std::max(from.weight + to.weight, 1e-30));
        move.cost = cost / double(saved);
    }

    Move Best(uint32_t a, uint32_t b, bool canSlide) const
    {
        Move best;
        bool isBorder = false;
        if (!IsPossible(a, b, isBorder))
            return best;
        const auto consider = [&](Move& move, bool isBetween)
        {
            Weigh(move, isBetween);
            if (move.cost < best.cost)
                best = move;
        };
        bool canMerge = true;
        Move between;
        for (const bool isTurned : {true, false})
        {
            Move move;
            move.from = isTurned ? b : a;
            move.to = isTurned ? a : b;
            move.position = points[move.to].position;
            if ((points[move.from].isBorder && !isBorder) || !Pair(move.from, move.to, canSlide, move.placed))
            {
                canMerge = false;
                continue;
            }
            bool isWhole = true;
            for (Placed& placed : move.placed)
            {
                if (placed.corner != placed.target)
                    placed.surface = corners[placed.target].surface;
                else
                {
                    canMerge = false;
                    isWhole = isWhole && Slide(placed.corner, move.position, placed.surface);
                }
            }
            if (isWhole)
                consider(move, false);
            between = std::move(move);
        }
        if (!canMerge)
            return best;

        const BUVector3 start = points[a].position, edge = points[b].position - start;
        Quadric shape = points[a].shape;
        shape += points[b].shape;
        BUVector3 position;
        between.position = start + edge * .5f;
        between.along = .5f;
        if (shape.Best(between.position, position))
        {
            const float along = std::min(std::max((position - start).Dot(edge) / edge.LengthSquared(), 0.f), 1.f);
            if ((position - start - edge * along).LengthSquared() < edge.LengthSquared() / 4)
            {
                between.position = position;
                between.along = along;
            }
        }
        for (Placed& placed : between.placed)
            placed.surface = Blend(corners[placed.corner].surface, corners[placed.target].surface, between.along);
        consider(between, true);
        return best;
    }

    void Apply(const Move& move)
    {
        Point &from = points[move.from], &to = points[move.to];
        const std::vector<uint32_t> fan = std::move(from.triangles);
        from.triangles.clear();
        for (const uint32_t t : fan)
        {
            if (!HasPoint(t, move.to))
                continue;
            for (const uint32_t corner : triangles[t].corners)
                Release(corner);
            triangles[t].isUsed = false;
            for (const uint32_t point : PointsOf(triangles[t]))
            {
                std::vector<uint32_t>& list = points[point].triangles;
                list.erase(std::remove(list.begin(), list.end(), t), list.end());
            }
        }
        for (const uint32_t t : fan)
        {
            if (triangles[t].isUsed)
                to.triangles.push_back(t);
        }
        for (const Placed& placed : move.placed)
        {
            if (placed.corner == placed.target)
            {
                corners[placed.corner].surface = placed.surface;
                corners[placed.corner].point = move.to;
                continue;
            }
            for (const uint32_t t : fan)
            {
                if (triangles[t].isUsed)
                    Replace(t, placed.corner, placed.target);
            }
            corners[placed.target].field += corners[placed.corner].field;
            corners[placed.target].surface = placed.surface;
        }
        to.skin = Blend(from.skin, to.skin, move.along);
        to.position = move.position;
        to.shape += from.shape;
        to.weight += from.weight;
        to.detail = std::max(from.detail, to.detail);
        to.skinError = std::max(move.skinError, to.skinError);
        to.isBorder = to.isBorder || from.isBorder;
        ++to.stamp;
        ++from.stamp;
    }

    size_t Collapse(const Stage& stage)
    {
        std::priority_queue<Candidate> queue;
        const auto push = [&](uint32_t a, uint32_t b)
        {
            const Move move = Best(std::min(a, b), std::max(a, b), stage.canSlideSeams);
            if (move.error <= stage.maxError * size && move.cost < kNever)
                queue.push({move.cost, std::min(a, b), std::max(a, b), points[std::min(a, b)].stamp, points[std::max(a, b)].stamp});
        };
        for (uint32_t a = 0; a < points.size(); ++a)
        {
            for (const uint32_t b : Neighbors(a))
            {
                if (a < b)
                    push(a, b);
            }
        }
        size_t count = 0;
        while (vertexCount > limit && !queue.empty())
        {
            const Candidate next = queue.top();
            queue.pop();
            if (points[next.a].stamp != next.stampA || points[next.b].stamp != next.stampB)
                continue;
            const Move move = Best(next.a, next.b, stage.canSlideSeams);
            if (!(move.error <= stage.maxError * size) || move.cost == kNever)
                continue;
            if (move.cost > next.cost * 1.001 && !queue.empty() && move.cost > queue.top().cost)
            {
                queue.push({move.cost, next.a, next.b, next.stampA, next.stampB});
                continue;
            }
            Apply(move);
            ++count;
            for (const uint32_t other : Neighbors(move.to))
                push(move.to, other);
        }
        return count;
    }

    void DropParts()
    {
        if (vertexCount <= limit)
            return;
        std::vector<uint32_t> parents(points.size());
        std::iota(parents.begin(), parents.end(), 0);
        const auto root = [&](uint32_t point)
        {
            while (parents[point] != point)
                point = parents[point] = parents[parents[point]];
            return point;
        };
        for (const Triangle& triangle : triangles)
        {
            if (!triangle.isUsed)
                continue;
            const auto at = PointsOf(triangle);
            for (size_t i = 1; i < 3; ++i)
                parents[std::max(root(at[0]), root(at[i]))] = std::min(root(at[0]), root(at[i]));
        }
        struct Part
        {
            BUVector3 least{INFINITY, INFINITY, INFINITY}, most{-INFINITY, -INFINITY, -INFINITY};
            std::vector<uint32_t> triangles;
        };
        std::map<uint32_t, Part> found;
        for (uint32_t t = 0; t < triangles.size(); ++t)
        {
            if (!triangles[t].isUsed)
                continue;
            Part& part = found[root(PointsOf(triangles[t])[0])];
            part.triangles.push_back(t);
            for (const BUVector3& position : Positions(triangles[t]))
            {
                part.least.Min(position);
                part.most.Max(position);
            }
        }
        std::vector<Part> parts;
        for (auto& entry : found)
        {
            if ((entry.second.most - entry.second.least).Length() < size * kPartSize)
                parts.push_back(std::move(entry.second));
        }
        std::stable_sort(parts.begin(), parts.end(), [](const Part& a, const Part& b)
                         { return (a.most - a.least).LengthSquared() < (b.most - b.least).LengthSquared(); });
        size_t count = 0;
        for (; count < parts.size() && vertexCount > limit; ++count)
        {
            for (const uint32_t t : parts[count].triangles)
            {
                triangles[t].isUsed = false;
                for (const uint32_t corner : triangles[t].corners)
                    Release(corner);
            }
        }
        if (count)
            model.notes.push_back("Left out " + std::to_string(count) + " tiny loose parts to reach the vertex limit.");
    }

    void Write()
    {
        std::vector<uint32_t> places(corners.size());
        std::vector<Mesh> meshes = std::move(model.meshes);
        for (Mesh& mesh : meshes)
        {
            mesh.vertices.clear();
            mesh.triangles.clear();
        }
        for (uint32_t i = 0; i < corners.size(); ++i)
        {
            const Corner& corner = corners[i];
            if (!corner.uses)
                continue;
            const Point& point = points[corner.point];
            const Skin& skin = isSimplified ? point.skin : corner.skin;
            Vertex vertex;
            vertex.position = isSimplified ? point.position : corner.position;
            vertex.normal = corner.surface.normal;
            vertex.uv = corner.surface.uv;
            vertex.color = corner.surface.color;
            std::copy(skin.joints.begin(), skin.joints.begin() + skin.count, vertex.joints.begin());
            std::copy(skin.weights.begin(), skin.weights.begin() + skin.count, vertex.weights.begin());
            places[i] = uint32_t(meshes[corner.mesh].vertices.size());
            meshes[corner.mesh].vertices.push_back(vertex);
        }
        for (const Triangle& triangle : triangles)
        {
            if (!triangle.isUsed)
                continue;
            for (const uint32_t corner : triangle.corners)
                meshes[triangle.mesh].triangles.push_back(places[corner]);
        }
        meshes.erase(std::remove_if(meshes.begin(), meshes.end(), [](const Mesh& mesh) { return mesh.triangles.empty(); }),
                     meshes.end());
        model.meshes = std::move(meshes);
    }

    Model& model;
    float size = 1;
    size_t limit = 0, vertexCount = 0;
    bool isSimplified = false;
    std::vector<float> details;
    std::vector<double> uvScales;
    std::vector<bool> isTextured;
    std::vector<Point> points;
    std::vector<Corner> corners;
    std::vector<Triangle> triangles;
    std::vector<std::vector<uint32_t>> cornerOf;
    std::vector<std::pair<uint32_t, uint32_t>> splits;
    std::unordered_map<uint64_t, std::vector<uint32_t>> grid;
};
} // namespace

void Simplify(Model& model, size_t maxVertices)
{
    Simplifier(model).Run(maxVertices);
}
} // namespace pkzlib::fit
