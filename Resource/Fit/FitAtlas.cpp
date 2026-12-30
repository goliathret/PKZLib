#include "FitAtlas.h"
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <tuple>

namespace pkzlib::fit
{
namespace
{
using Color = std::array<float, 4>;
using Bytes = std::array<uint8_t, 4>;

constexpr uint32_t kNone = Texture::kNone;
constexpr uint32_t kMinSize = 64, kMaxSize = 8192, kUVSteps = 1024, kGutter = 6;
constexpr double kMaxUV = 1e5, kInfinity = std::numeric_limits<double>::infinity();
constexpr double kMaxScale = 4, kFoldedRepeats = 2, kNominalDensity = 700;
constexpr double kProjectedDensity = 2048, kMinTexels = 64, kHeadWeight = 1.5;
constexpr uint32_t kOverlapCells = 1024, kSamples = 2;
constexpr float kClothShine = .13f, kClothGloss = .04f, kMetalShine = .3f, kMetalGloss = .5f;
constexpr int kFlatTolerance = 3;
constexpr size_t kMaxSwatches = 512;

enum Map : size_t
{
    kColorMap,
    kNormalMap,
    kRoughnessMap,
    kEmissiveMap,
    kMapCount,
};

struct Point
{
    double x = 0, y = 0;

    Point operator+(const Point& other) const { return {x + other.x, y + other.y}; }
    Point operator-(const Point& other) const { return {x - other.x, y - other.y}; }
    Point operator*(double scale) const { return {x * scale, y * scale}; }
};

using Corners = std::array<Point, 3>;

double Cross(const Point& a, const Point& b) { return a.x * b.y - a.y * b.x; }
double Area(const Corners& p) { return std::abs(Cross(p[1] - p[0], p[2] - p[0])) / 2; }
Point Mix(const Corners& p, const std::array<double, 3>& part)
{
    return p[0] * part[0] + p[1] * part[1] + p[2] * part[2];
}

struct Box
{
    Point low{kInfinity, kInfinity}, high{-kInfinity, -kInfinity};

    void Add(const Point& p)
    {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
    double Width() const { return high.x - low.x; }
    double Height() const { return high.y - low.y; }
};

struct Sheet
{
    const Material* material = nullptr;
    std::array<const Texture*, kMapCount> maps{};
    std::array<const BUImage::Image*, kMapCount> images{};
    Color tint{1, 1, 1, 1};
    double width = 1, height = 1;
    std::array<double, 2> period{};
};

struct Triangle
{
    uint32_t mesh = 0, sheet = 0;
    std::array<uint32_t, 3> vertices{}, welded{};
    Corners uv, place;
    double area = 0;
};

struct Chart
{
    uint32_t sheet = 0;
    std::vector<uint32_t> triangles;
    bool isTinted = false, isProjected = false;
    double surface = 0, texels = 0, scale = 0;
};

struct Pixel
{
    Bytes color, normal, specular;
};

struct Piece
{
    uint32_t sheet = 0;
    std::vector<uint32_t> triangles;
    bool isTinted = false, isProjected = false;
    std::optional<Pixel> flat;
    double texels = 0, scale = 0;
    Box box;
};

struct Placement
{
    uint32_t x = 0, y = 0;
    double scale = 0;
};

struct Layout
{
    std::vector<Piece> pieces;
    std::vector<Placement> places;
    double density = 0;
};

template <class Visit>
bool Cover(const Corners& p, Visit visit)
{
    const auto [least, most] = std::minmax({p[0].y, p[1].y, p[2].y});
    for (int64_t y = int64_t(std::floor(least)); y <= int64_t(std::floor(most)); ++y)
    {
        double low = kInfinity, high = -kInfinity;
        const auto add = [&](double x) { low = std::min(low, x), high = std::max(high, x); };
        for (size_t i = 0; i < 3; ++i)
        {
            const Point &a = p[i], &b = p[(i + 1) % 3];
            if (a.y >= y && a.y <= y + 1)
                add(a.x);
            for (const double edge : {double(y), double(y + 1)})
                if ((a.y < edge) != (b.y < edge))
                    add(a.x + (b.x - a.x) * std::clamp((edge - a.y) / (b.y - a.y), 0., 1.));
        }
        for (int64_t x = int64_t(std::floor(low)); low <= high && x <= int64_t(std::floor(high)); ++x)
            if (!visit(x, y))
                return false;
    }
    return true;
}

bool Locate(const Corners& p, const Point& at, bool isNearest, std::array<double, 3>& part)
{
    const double area = Cross(p[1] - p[0], p[2] - p[0]);
    if (std::abs(area) > 1e-9)
    {
        part = {Cross(p[1] - at, p[2] - at) / area, Cross(p[2] - at, p[0] - at) / area, 0};
        part[2] = 1 - part[0] - part[1];
        if (part[0] >= 0 && part[1] >= 0 && part[2] >= 0)
            return true;
    }
    if (!isNearest)
        return false;
    double best = kInfinity;
    for (size_t i = 0; i < 3; ++i)
    {
        const size_t next = (i + 1) % 3;
        const Point edge = p[next] - p[i], to = at - p[i];
        const double length = edge.x * edge.x + edge.y * edge.y;
        const double t = length > 0 ? std::clamp((to.x * edge.x + to.y * edge.y) / length, 0., 1.) : 0;
        const Point off = to - edge * t;
        const double distance = off.x * off.x + off.y * off.y;
        if (distance >= best)
            continue;
        best = distance;
        part = {};
        part[i] = 1 - t;
        part[next] = t;
    }
    return true;
}

float ToLinear(float value)
{
    return value <= .04045f ? value / 12.92f : std::pow((value + .055f) / 1.055f, 2.4f);
}
float ToSRGB(float value)
{
    return value <= .0031308f ? value * 12.92f : 1.055f * std::pow(value, 1 / 2.4f) - .055f;
}
uint8_t ToByte(float value) { return uint8_t(std::lround(std::clamp(value, 0.f, 1.f) * 255)); }

int64_t Wrap(int64_t at, int64_t size, Texture::Wrap wrap)
{
    if (wrap == Texture::Wrap::Clamp)
        return std::clamp<int64_t>(at, 0, size - 1);
    const int64_t period = wrap == Texture::Wrap::Mirror ? size * 2 : size;
    at %= period;
    at += at < 0 ? period : 0;
    return at < size ? at : period - 1 - at;
}

const uint8_t* Texel(const BUImage::Image& image, const Texture& map, const Point& uv)
{
    const int64_t x = Wrap(int64_t(std::floor(uv.x * image.width)), image.width, map.wrapU);
    const int64_t y = Wrap(int64_t(std::floor(uv.y * image.height)), image.height, map.wrapV);
    return image.rgba.data() + (size_t(y) * image.width + size_t(x)) * 4;
}

class Pyramid
{
public:
    Pyramid(const BUImage::Image& image, bool isSRGB, bool isMasked, uint32_t firstLevel) : first(firstLevel)
    {
        std::array<float, 256> decoded;
        for (size_t i = 0; i < decoded.size(); ++i)
            decoded[i] = isSRGB ? ToLinear(float(i) / 255) : float(i) / 255;
        Level level{image.width, image.height, std::vector<uint16_t>(image.rgba.size())};
        for (size_t i = 0; i < image.rgba.size(); i += 4)
        {
            const float alpha = isMasked ? float(image.rgba[i + 3]) / 255 : 1.f;
            for (size_t c = 0; c < 3; ++c)
                level.values[i + c] = uint16_t(decoded[image.rgba[i + c]] * alpha * 65535 + .5f);
            level.values[i + 3] = uint16_t(alpha * 65535 + .5f);
        }
        for (uint32_t i = 0;; ++i)
        {
            const bool isLast = level.width == 1 && level.height == 1;
            Level next = isLast ? Level{} : Halve(level);
            if (i >= first || isLast)
                levels.push_back(std::move(level));
            if (isLast)
                break;
            level = std::move(next);
        }
    }

    Color Sample(const Point& uv, const Texture& map, uint32_t number) const
    {
        const Level& level = levels[std::min<size_t>(number > first ? number - first : 0, levels.size() - 1)];
        const double x = uv.x * level.width - .5, y = uv.y * level.height - .5;
        const double left = std::floor(x), top = std::floor(y);
        const float s = float(x - left), t = float(y - top);
        const std::array<int64_t, 2> columns{Wrap(int64_t(left), level.width, map.wrapU),
                                             Wrap(int64_t(left) + 1, level.width, map.wrapU)};
        const std::array<int64_t, 2> rows{Wrap(int64_t(top), level.height, map.wrapV),
                                          Wrap(int64_t(top) + 1, level.height, map.wrapV)};
        Color out{};
        for (size_t i = 0; i < 4; ++i)
        {
            const uint16_t* value = &level.values[(size_t(rows[i / 2]) * level.width + size_t(columns[i % 2])) * 4];
            const float share = (i % 2 ? s : 1 - s) * (i / 2 ? t : 1 - t) / 65535;
            for (size_t c = 0; c < 4; ++c)
                out[c] += value[c] * share;
        }
        return out;
    }

private:
    struct Level
    {
        uint32_t width = 0, height = 0;
        std::vector<uint16_t> values;
    };

    struct Taps
    {
        uint32_t from = 0, count = 0;
        std::array<float, 3> shares{};
    };

    static std::vector<Taps> Shares(uint32_t from, uint32_t to)
    {
        std::vector<Taps> out(to);
        const double step = double(from) / to;
        for (uint32_t i = 0; i < to; ++i)
        {
            const double low = i * step, high = (i + 1) * step;
            out[i].from = uint32_t(low);
            for (uint32_t at = out[i].from; at < from && at < high - 1e-9 && out[i].count < 3; ++at)
                out[i].shares[out[i].count++] = float((std::min(high, at + 1.) - std::max(low, double(at))) / step);
        }
        return out;
    }

    static Level Halve(const Level& source)
    {
        Level out{std::max(1u, source.width / 2), std::max(1u, source.height / 2), {}};
        out.values.resize(size_t(out.width) * out.height * 4);
        const std::vector<Taps> columns = Shares(source.width, out.width), rows = Shares(source.height, out.height);
        uint16_t* target = out.values.data();
        for (const Taps& row : rows)
            for (const Taps& column : columns)
            {
                Color sum{};
                for (uint32_t y = 0; y < row.count; ++y)
                    for (uint32_t x = 0; x < column.count; ++x)
                    {
                        const size_t at = (size_t(row.from + y) * source.width + column.from + x) * 4;
                        const float share = row.shares[y] * column.shares[x];
                        for (size_t c = 0; c < 4; ++c)
                            sum[c] += source.values[at + c] * share;
                    }
                for (size_t c = 0; c < 4; ++c)
                    *target++ = uint16_t(std::min(sum[c] + .5f, 65535.f));
            }
        return out;
    }

    uint32_t first;
    std::vector<Level> levels;
};

using PictureKey = std::tuple<const BUImage::Image*, bool, bool>;

struct SharedPicture
{
    uint32_t firstLevel = 16, lastSheet = 0;
    std::optional<Pyramid> pyramid;
};

using Pictures = std::map<PictureKey, SharedPicture>;

struct Surface
{
    Color color{}, normal{}, roughness{}, emissive{};
    float weight = 0;

    Pixel Shade(const Sheet& sheet) const
    {
        const Material& material = *sheet.material;
        std::array<float, 3> base, glow, direction;
        for (size_t c = 0; c < 3; ++c)
        {
            base[c] = std::clamp(color[c] / color[3] * material.color[c] * sheet.tint[c], 0.f, 1.f);
            glow[c] = std::clamp(emissive[c] / weight * material.emissive[c], 0.f, 1.f);
            direction[c] = normal[c] / weight * 2 - 1;
        }
        const float metal = std::clamp(roughness[2] / weight * material.metallic, 0.f, 1.f);
        const float smooth = 1 - std::clamp(roughness[1] / weight * material.roughness, 0.f, 1.f);
        const float half = std::clamp(metal * 2 - 1, 0.f, 1.f);
        const float share = half * half * (3 - 2 * half);
        const float cloth = kClothShine + kClothGloss * smooth, shine = kMetalShine + kMetalGloss * smooth;
        const float bump = material.normalMap.scale;
        const float length = std::sqrt((direction[0] * direction[0] + direction[1] * direction[1]) * bump * bump +
                                       direction[2] * direction[2]);
        Pixel out{{0, 0, 0, 255}, {128, 128, 255, 255}, {0, 0, 0, 255}};
        for (size_t c = 0; c < 3; ++c)
        {
            out.color[c] = ToByte(ToSRGB(std::max(base[c], glow[c])));
            out.specular[c] = ToByte(cloth + (ToSRGB(base[c]) * shine - cloth) * share);
            if (sheet.images[kNormalMap] && length > 1e-4f)
                out.normal[c] = uint8_t(
                    std::clamp(128 + std::lround(direction[c] * (c < 2 ? bump : 1) / length * 127), 0l, 255l));
        }
        return out;
    }
};

class Baker
{
public:
    Baker(Model& source, uint32_t atlasSize)
        : model(source), size(atlasSize), cell(std::max(4u, size / kUVSteps)), grid(size / cell)
    {
        FindImages();
        ReadTriangles();
        BuildCharts();
    }

    Atlas Run()
    {
        Layout layout = Arrange();
        Atlas atlas{BUImage::New(size, size), BUImage::New(size, size), BUImage::New(size, size)};
        std::vector<uint8_t> isCovered(size_t(size) * size);
        Pictures pictures = FindPictures(layout);
        for (uint32_t sheet = 0; sheet < sheets.size(); ++sheet)
        {
            BakeSheet(layout, sheet, pictures, atlas, isCovered);
            for (auto& [key, picture] : pictures)
                if (picture.lastSheet == sheet)
                    picture.pyramid.reset();
        }
        Spread(atlas, isCovered);
        Rewrite(layout);
        return atlas;
    }

private:
    void FindImages()
    {
        std::map<std::tuple<uint32_t, uint32_t, size_t>, std::vector<uint32_t>> known;
        for (uint32_t i = 0; i < model.images.size(); ++i)
        {
            const BUImage::Image& image = model.images[i];
            if (!image.width || !image.height || image.rgba.size() != size_t(image.width) * image.height * 4)
                throw std::runtime_error("A picture of the model is empty or damaged.");
            size_t sum = 0;
            for (const uint8_t value : image.rgba)
                sum = sum * 31 + value;
            std::vector<uint32_t>& same = known[{image.width, image.height, sum}];
            const auto twin = std::find_if(same.begin(), same.end(),
                                           [&](uint32_t other) { return model.images[other].rgba == image.rgba; });
            images.push_back(twin == same.end() ? i : *twin);
            if (twin == same.end())
                same.push_back(i);
        }
    }

    const BUImage::Image* Picture(const Texture& map) const
    {
        return map.image < images.size() ? &model.images[images[map.image]] : nullptr;
    }

    uint32_t FindSheet(const Material& material, const Color& tint)
    {
        Sheet sheet;
        sheet.material = &material;
        sheet.maps = {&material.colorMap, &material.normalMap, &material.metallicRoughnessMap, &material.emissiveMap};
        sheet.tint = tint;
        std::array<bool, 2> isClamped{}, isMirrored{};
        for (size_t i = 0; i < kMapCount; ++i)
        {
            const Texture& map = *sheet.maps[i];
            sheet.images[i] = Picture(map);
            if (i == kEmissiveMap && *std::max_element(material.emissive.begin(), material.emissive.end()) <= 0)
                sheet.images[i] = nullptr;
            if (!sheet.images[i])
                continue;
            sheet.width = std::max(sheet.width, double(sheet.images[i]->width));
            sheet.height = std::max(sheet.height, double(sheet.images[i]->height));
            for (size_t axis = 0; axis < 2; ++axis)
            {
                const Texture::Wrap wrap = axis ? map.wrapV : map.wrapU;
                isClamped[axis] |= wrap == Texture::Wrap::Clamp;
                isMirrored[axis] |= wrap == Texture::Wrap::Mirror;
            }
        }
        for (size_t axis = 0; axis < 2; ++axis)
            sheet.period[axis] = isClamped[axis] ? 0 : isMirrored[axis] ? 2 : 1;
        const auto isSame = [&](const Sheet& other)
        {
            const Material &a = *other.material, &b = material;
            for (size_t i = 0; i < kMapCount; ++i)
                if (sheet.images[i] != other.images[i] ||
                    (sheet.images[i] && (sheet.maps[i]->wrapU != other.maps[i]->wrapU ||
                                         sheet.maps[i]->wrapV != other.maps[i]->wrapV ||
                                         sheet.maps[i]->scale != other.maps[i]->scale)))
                    return false;
            return a.color == b.color && a.emissive == b.emissive && a.metallic == b.metallic &&
                   a.roughness == b.roughness && a.isMasked == b.isMasked && other.tint == tint;
        };
        const size_t number = size_t(std::find_if(sheets.begin(), sheets.end(), isSame) - sheets.begin());
        if (number == sheets.size())
            sheets.push_back(sheet);
        return uint32_t(number);
    }

    bool HasPicture(uint32_t sheet) const
    {
        const auto& pictures = sheets[sheet].images;
        return std::any_of(pictures.begin(), pictures.end(), [](const auto* image) { return image != nullptr; });
    }

    const Vertex& At(const Triangle& triangle, size_t corner) const
    {
        return model.meshes[triangle.mesh].vertices[triangle.vertices[corner]];
    }

    static Color Tint(const Vertex& vertex)
    {
        Color out;
        for (size_t c = 0; c < 4; ++c)
            out[c] = std::isfinite(vertex.color[c]) ? std::clamp(vertex.color[c], 0.f, 1.f) : 1;
        out[3] = 1;
        return out;
    }

    static double SafeScale(const Corners& p)
    {
        Box box;
        for (const Point& point : p)
            box.Add(point);
        return std::min(1., 4096 / std::max({box.Width(), box.Height(), 1.}));
    }

    template <class Visit>
    bool VisitTexels(const Corners& uv, double width, double height, Visit visit) const
    {
        Corners scaled;
        for (size_t i = 0; i < 3; ++i)
            scaled[i] = {uv[i].x * width, uv[i].y * height};
        const double scale = SafeScale(scaled);
        for (Point& p : scaled)
            p = p * scale;
        return Cover(scaled, [&](int64_t x, int64_t y)
                     { return visit(Point{(double(x) + .5) / scale / width, (double(y) + .5) / scale / height}); });
    }

    bool IsHidden(const Triangle& triangle, const Material& material)
    {
        float most = 0;
        for (size_t i = 0; i < 3; ++i)
        {
            const float alpha = At(triangle, i).color[3];
            most = std::max(most, std::isfinite(alpha) ? alpha : 1.f);
        }
        most *= material.color[3];
        const BUImage::Image* image = Picture(material.colorMap);
        if (!image)
            return most < material.alphaCutoff;
        return VisitTexels(triangle.uv, image->width, image->height, [&](const Point& uv)
        {
            return budget-- > 0 && most * float(Texel(*image, material.colorMap, uv)[3]) / 255 < material.alphaCutoff;
        });
    }

    void ReadTriangles()
    {
        for (uint32_t number = 0; number < model.meshes.size(); ++number)
        {
            const Mesh& mesh = model.meshes[number];
            const Material& material = mesh.material < model.materials.size() ? model.materials[mesh.material] : plain;
            if (mesh.triangles.size() % 3)
                throw std::runtime_error("A mesh of the model has an incomplete triangle.");
            std::map<std::array<float, 5>, uint32_t> known;
            std::vector<uint32_t> welded;
            std::vector<Point> uvs;
            const bool hasPictures = Picture(material.colorMap) || Picture(material.normalMap) ||
                                     Picture(material.metallicRoughnessMap) || Picture(material.emissiveMap);
            for (const Vertex& vertex : mesh.vertices)
            {
                const BUVector3& p = vertex.position;
                if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z))
                    throw std::runtime_error("A vertex of the model has no valid position.");
                std::array<float, 2> uv = hasPictures ? vertex.uv : std::array<float, 2>{};
                for (float& value : uv)
                    value = std::abs(value) < kMaxUV ? value : 0;
                const std::array<float, 5> key{p.x, p.y, p.z, uv[0], uv[1]};
                welded.push_back(weldedCount + known.emplace(key, uint32_t(known.size())).first->second);
                uvs.push_back({uv[0], uv[1]});
            }
            weldedCount += uint32_t(known.size());
            for (size_t i = 0; i < mesh.triangles.size(); i += 3)
            {
                Triangle triangle;
                triangle.mesh = number;
                for (size_t k = 0; k < 3; ++k)
                {
                    const uint32_t vertex = mesh.triangles[i + k];
                    if (vertex >= mesh.vertices.size())
                        throw std::runtime_error("A triangle of the model uses a vertex that does not exist.");
                    triangle.vertices[k] = vertex;
                    triangle.welded[k] = welded[vertex];
                    triangle.uv[k] = uvs[vertex];
                }
                const BUVector3 &a = At(triangle, 0).position, &b = At(triangle, 1).position,
                                &c = At(triangle, 2).position;
                triangle.area = ((b - a) ^ (c - a)).Length() / 2;
                if (!std::isfinite(triangle.area))
                    throw std::runtime_error("The model is too large to be fitted.");
                if (material.isMasked && IsHidden(triangle, material))
                    ++hiddenCount;
                else
                    triangles.push_back(triangle);
            }
        }
        if (triangles.empty())
            throw std::runtime_error("The model has no visible triangles.");
    }

    template <class Label>
    std::vector<std::vector<uint32_t>> Connect(const std::vector<uint32_t>& list, Label label) const
    {
        std::vector<uint32_t> parents(list.size());
        std::iota(parents.begin(), parents.end(), 0);
        const auto root = [&](uint32_t at)
        {
            while (parents[at] != at)
                at = parents[at] = parents[parents[at]];
            return at;
        };
        std::map<std::tuple<uint32_t, int64_t, int64_t>, uint32_t> owners;
        for (uint32_t i = 0; i < list.size(); ++i)
        {
            const std::pair<int64_t, int64_t> key = label(list[i]);
            for (const uint32_t vertex : triangles[list[i]].welded)
            {
                const uint32_t a = root(owners.emplace(std::tuple(vertex, key.first, key.second), i).first->second);
                const uint32_t b = root(i);
                parents[std::max(a, b)] = std::min(a, b);
            }
        }
        std::vector<std::vector<uint32_t>> out;
        std::vector<uint32_t> numbers(list.size(), kNone);
        for (uint32_t i = 0; i < list.size(); ++i)
        {
            uint32_t& number = numbers[root(i)];
            if (number == kNone)
            {
                number = uint32_t(out.size());
                out.emplace_back();
            }
            out[number].push_back(list[i]);
        }
        return out;
    }

    bool IsFlat(const std::vector<uint32_t>& list, const Sheet& sheet, Pixel& out)
    {
        std::array<Bytes, kMapCount> first{};
        bool isFirst = true;
        const auto check = [&](const Point& uv)
        {
            for (size_t i = 0; i < kMapCount; ++i)
            {
                if (!sheet.images[i])
                    continue;
                const uint8_t* texel = Texel(*sheet.images[i], *sheet.maps[i], uv);
                if (isFirst)
                    std::copy_n(texel, 4, first[i].begin());
                for (size_t c = 0; c < 3; ++c)
                    if (std::abs(int(texel[c]) - int(first[i][c])) > kFlatTolerance)
                        return false;
            }
            isFirst = false;
            return budget-- > 0;
        };
        if (std::any_of(sheet.images.begin(), sheet.images.end(), [](const auto* image) { return image != nullptr; }))
            for (const uint32_t number : list)
                if (!VisitTexels(triangles[number].uv, sheet.width, sheet.height, check))
                    return false;
        Surface surface;
        surface.weight = 1;
        const std::array<Color*, kMapCount> values{&surface.color, &surface.normal, &surface.roughness,
                                                   &surface.emissive};
        for (size_t i = 0; i < kMapCount; ++i)
            for (size_t c = 0; c < 4; ++c)
            {
                const float value = float(first[i][c]) / 255;
                const bool isSRGB = i == kColorMap || i == kEmissiveMap;
                (*values[i])[c] = !sheet.images[i] || c == 3 ? 1 : isSRGB ? ToLinear(value) : value;
            }
        out = surface.Shade(sheet);
        return true;
    }

    std::vector<uint32_t> ProjectionAxes(const std::vector<uint32_t>& list) const
    {
        std::vector<std::array<double, 6>> facing;
        for (const uint32_t number : list)
        {
            const Triangle& triangle = triangles[number];
            const BUVector3 a = At(triangle, 0).position;
            const BUVector3 n = (At(triangle, 1).position - a) ^ (At(triangle, 2).position - a);
            facing.push_back({n.x, -n.x, n.y, -n.y, n.z, -n.z});
        }
        std::vector<uint32_t> axes(list.size());
        const auto best = [](const std::array<double, 6>& values)
        { return uint32_t(std::max_element(values.begin(), values.end()) - values.begin()); };
        std::transform(facing.begin(), facing.end(), axes.begin(), best);
        for (int round = 0; round < 6; ++round)
        {
            std::map<uint32_t, std::array<double, 6>> votes;
            for (size_t i = 0; i < list.size(); ++i)
                for (const uint32_t vertex : triangles[list[i]].welded)
                    votes[vertex][axes[i]] += triangles[list[i]].area;
            for (size_t i = 0; i < list.size(); ++i)
            {
                std::array<double, 6> sums{};
                for (size_t axis = 0; axis < 6; ++axis)
                    for (const uint32_t vertex : triangles[list[i]].welded)
                        if (facing[i][axis] > .3 * facing[i][best(facing[i])])
                            sums[axis] += votes[vertex][axis];
                if (sums[best(sums)] > 0)
                    axes[i] = best(sums);
            }
        }
        return axes;
    }

    void AddProjected(const std::vector<uint32_t>& list, uint32_t sheet)
    {
        const std::vector<uint32_t> axes = ProjectionAxes(list);
        std::map<uint32_t, uint32_t> axisOf;
        for (size_t i = 0; i < list.size(); ++i)
        {
            axisOf[list[i]] = axes[i];
            for (size_t k = 0; k < 3; ++k)
            {
                const BUVector3& p = At(triangles[list[i]], k).position;
                const Point flat = axes[i] < 2 ? Point{p.z, p.y} : axes[i] < 4 ? Point{p.x, p.z} : Point{p.x, p.y};
                triangles[list[i]].place[k] = flat * kProjectedDensity;
            }
        }
        for (auto& part : Connect(list, [&](uint32_t i) { return std::pair<int64_t, int64_t>(axisOf.at(i), 0); }))
        {
            Chart chart;
            chart.sheet = sheet;
            chart.triangles = std::move(part);
            chart.isTinted = chart.isProjected = true;
            charts.push_back(std::move(chart));
        }
    }

    void AddTextured(const std::vector<uint32_t>& list, uint32_t number, bool isTinted)
    {
        const Sheet& sheet = sheets[number];
        const auto tile = [&](const Point& at)
        {
            const auto one = [](double value, double period)
            { return period > 0 ? int64_t(std::floor(value / period + 1e-3)) : int64_t(0); };
            return std::pair(one(at.x, sheet.period[0]), one(at.y, sheet.period[1]));
        };
        Box box;
        for (const uint32_t i : list)
            for (const Point& p : triangles[i].uv)
                box.Add(p);
        const bool isFolded = !isTinted && ((sheet.period[0] > 0 && box.Width() > kFoldedRepeats * sheet.period[0]) ||
                                            (sheet.period[1] > 0 && box.Height() > kFoldedRepeats * sheet.period[1]));
        const auto center = [&](uint32_t i)
        { return tile((triangles[i].uv[0] + triangles[i].uv[1] + triangles[i].uv[2]) * (1. / 3)); };
        std::vector<std::vector<uint32_t>> parts{list};
        if (isFolded)
            parts = Connect(list, center);
        for (std::vector<uint32_t>& part : parts)
        {
            const auto [column, row] = isFolded ? center(part[0]) : tile(box.low);
            for (const uint32_t i : part)
                for (size_t k = 0; k < 3; ++k)
                {
                    const Point& uv = triangles[i].uv[k];
                    triangles[i].place[k] = {(uv.x - double(column) * sheet.period[0]) * sheet.width,
                                             (uv.y - double(row) * sheet.period[1]) * sheet.height};
                }
            Chart chart;
            chart.sheet = number;
            chart.triangles = std::move(part);
            chart.isTinted = isTinted;
            charts.push_back(std::move(chart));
        }
    }

    void BuildCharts()
    {
        std::vector<uint32_t> all(triangles.size());
        std::iota(all.begin(), all.end(), 0);
        std::map<std::pair<bool, std::array<uint8_t, 9>>, uint32_t> swatches;
        std::vector<std::pair<uint32_t, std::vector<uint32_t>>> flatLists;
        for (const std::vector<uint32_t>& list :
             Connect(all, [&](uint32_t i) { return std::pair<int64_t, int64_t>(triangles[i].mesh, 0); }))
        {
            const Mesh& mesh = model.meshes[triangles[list[0]].mesh];
            const Material& material = mesh.material < model.materials.size() ? model.materials[mesh.material] : plain;
            const Color tint = Tint(At(triangles[list[0]], 0));
            bool isTinted = false;
            double texels = 0;
            for (const uint32_t i : list)
                for (size_t k = 0; k < 3; ++k)
                    for (size_t c = 0; c < 3; ++c)
                        isTinted |= std::abs(Tint(At(triangles[i], k))[c] - tint[c]) > .01f;
            const uint32_t sheet = FindSheet(material, isTinted ? Color{1, 1, 1, 1} : tint);
            for (const uint32_t i : list)
            {
                triangles[i].sheet = sheet;
                texels += Area(triangles[i].uv) * sheets[sheet].width * sheets[sheet].height;
            }
            Pixel flat;
            if (isTinted && texels < kMinTexels)
                AddProjected(list, sheet);
            else if (isTinted || !IsFlat(list, sheets[sheet], flat))
                AddTextured(list, sheet, isTinted);
            else
            {
                std::array<uint8_t, 9> key;
                for (size_t c = 0; c < 3; ++c)
                {
                    key[c] = flat.color[c] / 4;
                    key[c + 3] = flat.normal[c] / 4;
                    key[c + 6] = flat.specular[c] / 4;
                }
                const auto [found, isNew] = swatches.emplace(std::pair(HasPicture(sheet), key), uint32_t(flats.size()));
                if (isNew)
                {
                    Piece piece;
                    piece.sheet = sheet;
                    piece.flat = flat;
                    piece.box.Add({});
                    flats.push_back(std::move(piece));
                }
                std::vector<uint32_t>& target = flats[found->second].triangles;
                target.insert(target.end(), list.begin(), list.end());
                flatLists.emplace_back(sheet, list);
            }
        }
        if (flats.size() > kMaxSwatches)
        {
            flats.erase(std::remove_if(flats.begin(), flats.end(),
                                       [&](const Piece& piece) { return HasPicture(piece.sheet); }),
                        flats.end());
            for (const auto& [sheet, list] : flatLists)
                if (HasPicture(sheet))
                    AddTextured(list, sheet, false);
        }
        std::vector<bool> isHead;
        for (const Joint& joint : model.joints)
        {
            std::string name = joint.name;
            std::transform(name.begin(), name.end(), name.begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? char(c + 32) : c; });
            isHead.push_back(name.find("head") != std::string::npos);
        }
        for (Chart& chart : charts)
            Measure(chart, isHead);
    }

    void Measure(Chart& chart, const std::vector<bool>& isHead) const
    {
        double onHead = 0, flatLength = 0, length = 0;
        for (const uint32_t number : chart.triangles)
        {
            const Triangle& triangle = triangles[number];
            chart.surface += triangle.area;
            chart.texels += Area(triangle.place);
            for (size_t i = 0; i < 3; ++i)
            {
                const Vertex& vertex = At(triangle, i);
                const Point edge = triangle.place[(i + 1) % 3] - triangle.place[i];
                flatLength += std::hypot(edge.x, edge.y);
                length += (At(triangle, (i + 1) % 3).position - vertex.position).Length();
                for (size_t k = 0; k < Vertex::kMaxInfluences; ++k)
                    if (vertex.joints[k] < isHead.size() && isHead[vertex.joints[k]] && vertex.weights[k] > 0)
                        onHead += triangle.area * std::min(vertex.weights[k], 1.f) / 3;
            }
        }
        const double fromArea = std::sqrt(chart.texels / std::max(chart.surface, 1e-12));
        const double density = std::max({fromArea, .5 * flatLength / std::max(length, 1e-9), 1e-3});
        const double headShare = std::min(onHead / std::max(chart.surface, 1e-12), 1.);
        const double weight = (1 + (kHeadWeight - 1) * headShare) *
                              (chart.isProjected ? 1. : Detail(chart, density / kNominalDensity));
        chart.texels = std::max(chart.texels, 1.);
        chart.scale = weight / density;
    }

    double Detail(const Chart& chart, double step) const
    {
        const Sheet& sheet = sheets[chart.sheet];
        const size_t stride = std::max<size_t>(1, chart.triangles.size() / 256);
        double most = 0;
        for (const size_t map : {kColorMap, kNormalMap})
        {
            if (!sheet.images[map])
                continue;
            double sum = 0;
            size_t count = 0;
            for (size_t i = 0; i < chart.triangles.size(); i += stride)
            {
                const Corners& uv = triangles[chart.triangles[i]].uv;
                const Point at = (uv[0] + uv[1] + uv[2]) * (1. / 3);
                const uint8_t* here = Texel(*sheet.images[map], *sheet.maps[map], at);
                for (const Point& side : {Point{step / sheet.width, 0}, Point{0, step / sheet.height}})
                {
                    const uint8_t* there = Texel(*sheet.images[map], *sheet.maps[map], at + side);
                    for (size_t c = 0; c < 3; ++c, ++count)
                        sum += std::abs(int(here[c]) - int(there[c])) / 255.;
                }
            }
            most = std::max(most, sum / double(count) * (map == kNormalMap ? .5 : 1));
        }
        return std::clamp(.7 + 8 * most, .7, 1.1);
    }

    std::vector<Piece> BuildPieces(bool isWhole) const
    {
        std::vector<Piece> pieces;
        for (uint32_t sheet = 0; sheet < sheets.size(); ++sheet)
        {
            std::vector<const Chart*> list;
            Box box;
            for (const Chart& chart : charts)
                if (chart.sheet == sheet)
                {
                    list.push_back(&chart);
                    for (const uint32_t i : chart.triangles)
                        for (const Point& p : triangles[i].place)
                            if (!chart.isProjected)
                                box.Add(p);
                }
            if (list.empty())
                continue;
            std::stable_sort(list.begin(), list.end(),
                             [](const Chart* a, const Chart* b) { return a->texels > b->texels; });
            const double unit = std::max({box.Width(), box.Height(), 1.}) / kOverlapCells;
            constexpr size_t kRow = kOverlapCells + 2;
            std::vector<uint32_t> owners(kRow * kRow, kNone), stamps(owners);
            const size_t first = pieces.size();
            for (uint32_t number = 0; number < list.size(); ++number)
            {
                const Chart& chart = *list[number];
                std::vector<size_t> cells;
                std::map<uint32_t, size_t> hits;
                for (const uint32_t i : chart.triangles)
                {
                    if (chart.isProjected)
                        break;
                    Corners p = triangles[i].place;
                    for (Point& point : p)
                        point = (point - box.low) * (1 / unit);
                    Cover(p, [&](int64_t x, int64_t y)
                    {
                        const size_t at = size_t(y) * kRow + size_t(x);
                        if (stamps[at] != number)
                        {
                            stamps[at] = number;
                            cells.push_back(at);
                            if (owners[at] != kNone)
                                ++hits[owners[at]];
                        }
                        return true;
                    });
                }
                const double texels = chart.isProjected ? chart.texels
                                                        : std::max(double(cells.size()) * unit * unit, chart.texels);
                uint32_t target = kNone;
                double shared = 0;
                if (isWhole && !chart.isProjected && pieces.size() > first && !pieces[first].isProjected)
                {
                    size_t count = 0;
                    for (const auto& hit : hits)
                        count += hit.second;
                    if ((!chart.isTinted && !pieces[first].isTinted) || double(count) < .02 * double(cells.size()))
                        target = uint32_t(first);
                    shared = double(count) * unit * unit;
                }
                else if (!chart.isTinted && !hits.empty())
                {
                    const auto best = std::max_element(hits.begin(), hits.end(), [](const auto& a, const auto& b)
                                                       { return a.second < b.second; });
                    const Piece& other = pieces[best->first];
                    shared = double(best->second) * unit * unit;
                    const double joined = std::max(other.scale, chart.scale), whole = other.texels + texels - shared;
                    if (!other.isTinted && whole * joined * joined <
                        other.texels * other.scale * other.scale + texels * chart.scale * chart.scale)
                        target = best->first;
                }
                if (target == kNone)
                {
                    target = uint32_t(pieces.size());
                    pieces.emplace_back();
                    pieces.back().sheet = sheet;
                    pieces.back().isProjected = chart.isProjected;
                    shared = 0;
                }
                Piece& piece = pieces[target];
                piece.isTinted |= chart.isTinted;
                const double needed = piece.texels * piece.scale * piece.scale + texels * chart.scale * chart.scale;
                piece.scale = isWhole ? std::sqrt(needed / (piece.texels + texels))
                                      : std::max(piece.scale, chart.scale);
                piece.texels += texels - (isWhole ? 0 : shared);
                piece.triangles.insert(piece.triangles.end(), chart.triangles.begin(), chart.triangles.end());
                for (const uint32_t i : chart.triangles)
                    for (const Point& p : triangles[i].place)
                        piece.box.Add(p);
                for (const size_t at : cells)
                    if (owners[at] == kNone)
                        owners[at] = target;
            }
        }
        pieces.insert(pieces.end(), flats.begin(), flats.end());
        return pieces;
    }

    struct Mask
    {
        uint32_t piece = 0, width = 0, height = 0, words = 0;
        size_t count = 0;
        std::vector<uint64_t> bits;
    };

    std::optional<Mask> BuildMask(const Piece& piece, double scale, uint32_t gutter) const
    {
        const double width = piece.box.Width() * scale / cell, height = piece.box.Height() * scale / cell;
        if (width + 2 * gutter + 1 > grid || height + 2 * gutter + 1 > grid)
            return {};
        Mask mask;
        mask.width = uint32_t(width) + 2 * gutter + 1;
        mask.height = uint32_t(height) + 2 * gutter + 1;
        mask.words = mask.width / 64 + 1;
        std::vector<uint8_t> isSet(size_t(mask.width) * mask.height), isWide(isSet.size());
        const auto set = [&](int64_t x, int64_t y)
        {
            isSet[size_t(y + gutter) * mask.width + size_t(x + gutter)] = 1;
            return true;
        };
        if (piece.flat)
            set(0, 0);
        else
            for (const uint32_t i : piece.triangles)
                Cover(Placed(triangles[i].place, piece, scale / cell), set);
        for (uint32_t y = 0; y < mask.height; ++y)
            for (uint32_t x = 0; x < mask.width; ++x)
                if (isSet[size_t(y) * mask.width + x])
                    std::fill_n(&isWide[size_t(y) * mask.width + x - gutter], 2 * gutter + 1, uint8_t(1));
        mask.bits.resize(size_t(mask.words) * mask.height);
        for (uint32_t y = 0; y < mask.height; ++y)
            for (uint32_t x = 0; x < mask.width; ++x)
                if (isWide[size_t(y) * mask.width + x])
                    for (uint32_t row = y - std::min(y, gutter); row <= std::min(y + gutter, mask.height - 1); ++row)
                        mask.bits[size_t(row) * mask.words + x / 64] |= uint64_t(1) << x % 64;
        for (uint64_t word : mask.bits)
            for (; word; word &= word - 1)
                ++mask.count;
        return mask;
    }

    static Corners Placed(Corners p, const Piece& piece, double scale)
    {
        for (Point& point : p)
            point = (point - piece.box.low) * scale;
        return p;
    }

    Corners Snapped(const Triangle& triangle, const Piece& piece, double scale) const
    {
        const double step = double(size) / kUVSteps;
        Corners p = Placed(triangle.place, piece, scale);
        for (Point& point : p)
            point = {std::round(point.x / step) * step, std::round(point.y / step) * step};
        return p;
    }

    std::optional<std::vector<Placement>> Pack(const std::vector<Piece>& pieces, double density, uint32_t gutter) const
    {
        std::vector<Placement> out(pieces.size());
        std::vector<Mask> masks;
        size_t count = 0;
        for (uint32_t i = 0; i < pieces.size(); ++i)
        {
            out[i].scale = std::min(kMaxScale, density * pieces[i].scale);
            std::optional<Mask> mask = BuildMask(pieces[i], out[i].scale, gutter);
            if (!mask || (count += mask->count) > size_t(grid) * grid)
                return {};
            mask->piece = i;
            masks.push_back(std::move(*mask));
        }
        const std::array<std::function<size_t(const Mask&)>, 3> orders{
            [](const Mask& mask) { return mask.count; },
            [](const Mask& mask) { return size_t(mask.height); },
            [](const Mask& mask) { return size_t(std::max(mask.width, mask.height)); },
        };
        for (const auto& order : orders)
        {
            std::stable_sort(masks.begin(), masks.end(),
                             [&](const Mask& a, const Mask& b) { return order(a) > order(b); });
            if (Place(masks, gutter, out))
                return out;
        }
        return {};
    }

    bool Place(const std::vector<Mask>& masks, uint32_t gutter, std::vector<Placement>& out) const
    {
        const uint32_t words = grid / 64 + 2;
        std::vector<uint64_t> taken(size_t(words) * grid);
        std::map<std::pair<uint32_t, uint32_t>, uint32_t> starts;
        for (const Mask& mask : masks)
        {
            uint32_t& start = starts[{mask.width, mask.height}];
            const auto isFree = [&](uint32_t x, uint32_t y)
            {
                const uint32_t word = x / 64, shift = x % 64;
                for (uint32_t row = 0; row < mask.height; ++row)
                {
                    const uint64_t* target = &taken[size_t(y + row) * words + word];
                    const uint64_t* source = &mask.bits[size_t(row) * mask.words];
                    for (uint32_t i = 0; i < mask.words; ++i)
                        if ((target[i] & source[i] << shift) ||
                            (shift && source[i] >> (64 - shift) && (target[i + 1] & source[i] >> (64 - shift))))
                            return false;
                }
                return true;
            };
            bool isPlaced = false;
            for (uint32_t y = mask.count == size_t(mask.width) * mask.height ? start : 0;
                 !isPlaced && y + mask.height <= grid; ++y)
                for (uint32_t x = 0; !isPlaced && x + mask.width <= grid; ++x)
                {
                    if (!isFree(x, y))
                        continue;
                    isPlaced = true;
                    if (mask.count == size_t(mask.width) * mask.height)
                        start = y;
                    out[mask.piece].x = (x + gutter) * cell;
                    out[mask.piece].y = (y + gutter) * cell;
                    for (uint32_t row = 0; row < mask.height; ++row)
                        for (uint32_t i = 0; i < mask.words; ++i)
                        {
                            const uint64_t bits = mask.bits[size_t(row) * mask.words + i];
                            uint64_t* target = &taken[size_t(y + row) * words + x / 64 + i];
                            target[0] |= bits << x % 64;
                            if (x % 64 && bits >> (64 - x % 64))
                                target[1] |= bits >> (64 - x % 64);
                        }
                }
            if (!isPlaced)
                return false;
        }
        return true;
    }

    std::optional<Layout> Search(std::vector<Piece> pieces, uint32_t gutter) const
    {
        double most = 1, area = 0;
        for (const Piece& piece : pieces)
        {
            if (piece.flat)
                continue;
            most = std::max(most, kMaxScale / piece.scale);
            area += piece.texels * piece.scale * piece.scale;
        }
        Layout best;
        const auto test = [&](double density)
        {
            auto places = Pack(pieces, density, gutter);
            if (!places)
                return false;
            best.places = std::move(*places);
            best.density = density;
            return true;
        };
        if (!test(most))
        {
            double low = std::min(most, size / std::sqrt(std::max(area, 1e-9))), high = most;
            for (int i = 0; !test(low); ++i)
            {
                if (i == 40)
                    return {};
                high = low;
                low *= .85;
            }
            for (int i = 0; i < 7 && high > low * 1.01; ++i)
            {
                const double middle = std::min(std::sqrt(low * high), low * 1.15);
                (test(middle) ? low : high) = middle;
            }
        }
        best.pieces = std::move(pieces);
        return best;
    }

    Layout Arrange() const
    {
        for (uint32_t gutter = (kGutter + size / kUVSteps / 2 + cell - 1) / cell;; --gutter)
        {
            std::optional<Layout> best;
            for (const bool isWhole : {false, true})
            {
                std::optional<Layout> layout = Search(BuildPieces(isWhole), gutter);
                if (layout && (!best || layout->density > best->density))
                    best = std::move(layout);
            }
            if (best)
                return std::move(*best);
            if (!gutter)
                throw std::runtime_error("The model has too many separate pieces for one texture.");
        }
    }

    static PictureKey KeyOf(const Sheet& sheet, size_t map)
    {
        return {sheet.images[map], map == kColorMap || map == kEmissiveMap,
                map == kColorMap && sheet.material->isMasked};
    }

    uint32_t Footprint(const Layout& layout, size_t piece, size_t map) const
    {
        if (layout.pieces[piece].isProjected)
            return 0;
        const Sheet& sheet = sheets[layout.pieces[piece].sheet];
        const BUImage::Image& image = *sheet.images[map];
        const double ratio = std::max(image.width / sheet.width, image.height / sheet.height);
        return uint32_t(std::clamp(std::log2(ratio / layout.places[piece].scale / kSamples), 0., 16.));
    }

    Pictures FindPictures(const Layout& layout) const
    {
        Pictures out;
        for (size_t i = 0; i < layout.pieces.size(); ++i)
        {
            const Piece& piece = layout.pieces[i];
            for (size_t map = 0; map < kMapCount && !piece.flat; ++map)
            {
                if (!sheets[piece.sheet].images[map])
                    continue;
                SharedPicture& picture = out[KeyOf(sheets[piece.sheet], map)];
                picture.firstLevel = std::min(picture.firstLevel, Footprint(layout, i, map));
                picture.lastSheet = std::max(picture.lastSheet, piece.sheet);
            }
        }
        return out;
    }

    void BakeSheet(const Layout& layout, uint32_t number, Pictures& pictures, Atlas& atlas,
                   std::vector<uint8_t>& isCovered) const
    {
        const Sheet& sheet = sheets[number];
        std::vector<uint32_t> own;
        for (uint32_t i = 0; i < layout.pieces.size(); ++i)
            if (layout.pieces[i].sheet == number)
                own.push_back(i);
        for (const uint32_t i : own)
        {
            const Piece& piece = layout.pieces[i];
            const Placement& place = layout.places[i];
            if (piece.flat)
            {
                for (uint32_t y = 0; y < cell; ++y)
                    for (uint32_t x = 0; x < cell; ++x)
                        Write(atlas, isCovered, place.x + x, place.y + y, *piece.flat);
                continue;
            }
            std::array<uint32_t, kMapCount> levels{};
            std::array<const Pyramid*, kMapCount> pyramids{};
            for (size_t map = 0; map < kMapCount; ++map)
            {
                if (!sheet.images[map])
                    continue;
                const PictureKey key = KeyOf(sheet, map);
                SharedPicture& picture = pictures.at(key);
                if (!picture.pyramid)
                    picture.pyramid.emplace(*sheet.images[map], std::get<1>(key), std::get<2>(key), picture.firstLevel);
                pyramids[map] = &*picture.pyramid;
                levels[map] = Footprint(layout, i, map);
            }
            const uint32_t width = uint32_t(piece.box.Width() * place.scale) + cell + 1;
            const uint32_t height = uint32_t(piece.box.Height() * place.scale) + cell + 1;
            std::vector<Surface> surfaces(size_t(width) * height);
            std::vector<uint8_t> done(surfaces.size());
            for (const bool isNearest : {false, true})
                for (const uint32_t t : piece.triangles)
                {
                    const Triangle& triangle = triangles[t];
                    Corners p = Snapped(triangle, piece, place.scale);
                    for (Point& point : p)
                        point = point * kSamples;
                    std::array<Color, 3> tints;
                    for (size_t k = 0; k < 3; ++k)
                        tints[k] = Tint(At(triangle, k));
                    Cover(p, [&](int64_t x, int64_t y)
                    {
                        const size_t at = size_t(y / kSamples) * width + size_t(x / kSamples);
                        const uint8_t bit = uint8_t(1 << (y % kSamples * kSamples + x % kSamples));
                        std::array<double, 3> part;
                        if ((done[at] & bit) || !Locate(p, {double(x) + .5, double(y) + .5}, isNearest, part))
                            return true;
                        done[at] |= bit;
                        const Point uv = Mix(triangle.uv, part);
                        Surface& surface = surfaces[at];
                        const std::array<Color*, kMapCount> sums{&surface.color, &surface.normal, &surface.roughness,
                                                                 &surface.emissive};
                        for (size_t map = 0; map < kMapCount; ++map)
                        {
                            Color value{1, 1, 1, 1};
                            if (sheet.images[map])
                                value = pyramids[map]->Sample(uv, *sheet.maps[map], levels[map]);
                            for (size_t c = 0; c < 4; ++c)
                            {
                                float tint = 1;
                                if (map == kColorMap && piece.isTinted)
                                    tint = float(tints[0][c] * part[0] + tints[1][c] * part[1] + tints[2][c] * part[2]);
                                (*sums[map])[c] += value[c] * tint;
                            }
                        }
                        surface.weight += 1;
                        return true;
                    });
                }
            for (uint32_t y = 0; y < height; ++y)
                for (uint32_t x = 0; x < width; ++x)
                {
                    const Surface& surface = surfaces[size_t(y) * width + x];
                    if (surface.weight > 0 && surface.color[3] > 1e-3f)
                        Write(atlas, isCovered, place.x + x, place.y + y, surface.Shade(sheet));
                }
        }
    }

    void Write(Atlas& atlas, std::vector<uint8_t>& isCovered, uint32_t x, uint32_t y, const Pixel& pixel) const
    {
        if (x >= size || y >= size)
            return;
        const size_t at = size_t(y) * size + x;
        isCovered[at] = 1;
        std::copy(pixel.color.begin(), pixel.color.end(), &atlas.color.rgba[at * 4]);
        std::copy(pixel.normal.begin(), pixel.normal.end(), &atlas.normal.rgba[at * 4]);
        std::copy(pixel.specular.begin(), pixel.specular.end(), &atlas.specular.rgba[at * 4]);
    }

    void Spread(Atlas& atlas, std::vector<uint8_t>& isCovered) const
    {
        const std::array<BUImage::Image*, 3> targets{&atlas.color, &atlas.normal, &atlas.specular};
        const auto visitAround = [&](size_t at, const auto& visit)
        {
            const uint32_t x = uint32_t(at % size), y = uint32_t(at / size);
            for (uint32_t row = y - (y > 0); row <= std::min(y + 1, size - 1); ++row)
                for (uint32_t column = x - (x > 0); column <= std::min(x + 1, size - 1); ++column)
                    visit(size_t(row) * size + column);
        };
        constexpr uint8_t kQueued = 2;
        std::vector<size_t> edge, next;
        for (size_t at = 0; at < isCovered.size(); ++at)
            if (!isCovered[at])
            {
                bool isEdge = false;
                visitAround(at, [&](size_t other) { isEdge |= isCovered[other] == 1; });
                if (isEdge)
                    edge.push_back(at);
            }
        for (const size_t at : edge)
            isCovered[at] = kQueued;
        for (; !edge.empty(); edge.swap(next))
        {
            next.clear();
            for (const size_t at : edge)
                for (BUImage::Image* image : targets)
                {
                    std::array<uint32_t, 4> sum{};
                    uint32_t count = 0;
                    visitAround(at, [&](size_t other)
                    {
                        if (isCovered[other] != 1)
                            return;
                        ++count;
                        for (size_t c = 0; c < 4; ++c)
                            sum[c] += image->rgba[other * 4 + c];
                    });
                    for (size_t c = 0; c < 4; ++c)
                        image->rgba[at * 4 + c] = uint8_t((sum[c] + count / 2) / count);
                }
            for (const size_t at : edge)
                isCovered[at] = 1;
            for (const size_t at : edge)
                visitAround(at, [&](size_t other)
                {
                    if (!isCovered[other])
                    {
                        isCovered[other] = kQueued;
                        next.push_back(other);
                    }
                });
        }
    }

    void Rewrite(const Layout& layout)
    {
        Mesh out;
        out.name = model.meshes[triangles[0].mesh].name;
        std::vector<uint32_t> pieceOf(triangles.size());
        for (uint32_t i = 0; i < layout.pieces.size(); ++i)
            for (const uint32_t triangle : layout.pieces[i].triangles)
                pieceOf[triangle] = i;
        std::map<std::tuple<uint32_t, uint32_t, double, double>, uint32_t> known;
        for (size_t t = 0; t < triangles.size(); ++t)
        {
            const Triangle& triangle = triangles[t];
            const Piece& piece = layout.pieces[pieceOf[t]];
            const Placement& place = layout.places[pieceOf[t]];
            Corners corners;
            corners.fill({cell / 2., cell / 2.});
            if (!piece.flat)
                corners = Snapped(triangle, piece, place.scale);
            for (size_t k = 0; k < 3; ++k)
            {
                const Point uv = (corners[k] + Point{double(place.x), double(place.y)}) * (1. / size);
                const auto [found, isNew] = known.emplace(
                    std::tuple(triangle.mesh, triangle.vertices[k], uv.x, uv.y), uint32_t(out.vertices.size()));
                if (isNew)
                {
                    Vertex vertex = At(triangle, k);
                    vertex.uv = {float(uv.x), float(uv.y)};
                    vertex.color = {1, 1, 1, 1};
                    out.vertices.push_back(vertex);
                }
                out.triangles.push_back(found->second);
            }
        }
        Material material;
        material.name = "Atlas";
        if (hiddenCount)
            model.notes.push_back(std::to_string(hiddenCount) + " transparent triangles were left out.");
        model.images.clear();
        model.materials.assign(1, material);
        model.meshes.assign(1, std::move(out));
    }

    Model& model;
    const uint32_t size, cell, grid;
    const Material plain;
    std::vector<uint32_t> images;
    std::vector<Sheet> sheets;
    std::vector<Triangle> triangles;
    std::vector<Chart> charts;
    std::vector<Piece> flats;
    uint32_t weldedCount = 0;
    size_t hiddenCount = 0;
    int64_t budget = 200000000;
};
} // namespace

Atlas BakeAtlas(Model& model, uint32_t size)
{
    if (size < kMinSize || size > kMaxSize || size & (size - 1))
        throw std::runtime_error("The size of the texture must be a power of two from 64 to 8192.");
    return Baker(model, size).Run();
}
} // namespace pkzlib::fit
