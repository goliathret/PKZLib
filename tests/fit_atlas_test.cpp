#include "../Resource/Fit/FitAtlas.h"
#include "test_helpers.h"
#include <cmath>
#include <cstdio>
#include <limits>

using namespace pkzlib::fit;
using TestHelpers::Check;
using TestHelpers::Rejects;

namespace
{
constexpr uint32_t kSize = 512;
using Pixel = std::array<int, 3>;
using Wrap = Texture::Wrap;

template <class Paint>
BUImage::Image Picture(uint32_t width, uint32_t height, Paint paint)
{
    BUImage::Image image = BUImage::New(width, height);
    for (uint32_t y = 0; y < height; ++y)
        for (uint32_t x = 0; x < width; ++x)
        {
            const std::array<int, 4> color = paint(x, y);
            for (size_t c = 0; c < 4; ++c)
                image.rgba[(size_t(y) * width + x) * 4 + c] = uint8_t(color[c]);
        }
    return image;
}

BUImage::Image Gradient()
{
    return Picture(256, 256, [](uint32_t x, uint32_t y)
                   { return std::array<int, 4>{int(x), int(y), x / 128 != y / 128 ? 200 : 60, 255}; });
}

BUImage::Image Flat(int red, int green, int blue)
{
    return Picture(16, 16, [&](uint32_t, uint32_t) { return std::array<int, 4>{red, green, blue, 255}; });
}

Mesh Grid(uint32_t cells, float x, float width, std::array<float, 4> uv, uint32_t material = 0)
{
    Mesh mesh;
    mesh.name = "Grid";
    mesh.material = material;
    for (uint32_t row = 0; row <= cells; ++row)
        for (uint32_t column = 0; column <= cells; ++column)
        {
            const float s = float(column) / float(cells), t = float(row) / float(cells);
            Vertex vertex;
            vertex.position = {x + s * width, 1 - t * width, 0};
            vertex.normal = {0, 0, 1};
            vertex.uv = {uv[0] + (uv[2] - uv[0]) * s, uv[1] + (uv[3] - uv[1]) * t};
            vertex.weights[0] = 1;
            mesh.vertices.push_back(vertex);
        }
    for (uint32_t row = 0; row < cells; ++row)
        for (uint32_t column = 0; column < cells; ++column)
        {
            const uint32_t at = row * (cells + 1) + column, below = at + cells + 1;
            for (const uint32_t index : {at, below, at + 1, at + 1, below, below + 1})
                mesh.triangles.push_back(index);
        }
    return mesh;
}

Model Textured(BUImage::Image image)
{
    Model model;
    model.images.push_back(std::move(image));
    model.materials.emplace_back();
    model.materials[0].colorMap.image = 0;
    return model;
}

Pixel PixelAt(const BUImage::Image& image, float u, float v)
{
    const auto at = [](float value, uint32_t size) { return size_t(std::min(value * float(size), float(size - 1))); };
    const uint8_t* pixel = &image.rgba[(at(v, image.height) * image.width + at(u, image.width)) * 4];
    return {pixel[0], pixel[1], pixel[2]};
}

int Difference(const Pixel& a, const Pixel& b)
{
    return std::max({std::abs(a[0] - b[0]), std::abs(a[1] - b[1]), std::abs(a[2] - b[2])});
}

template <class Expected>
double WrongShare(const Model& model, const BUImage::Image& atlas, int tolerance, Expected expected)
{
    const Mesh& mesh = model.meshes.at(0);
    size_t wrong = 0, count = 0;
    for (size_t i = 0; i < mesh.triangles.size(); i += 3)
        for (int a = 0; a < 6; ++a)
            for (int b = 0; a + b < 6; ++b)
            {
                const std::array<float, 3> part{(float(a) + .33f) / 6, (float(b) + .33f) / 6,
                                                1 - (float(a + b) + .66f) / 6};
                BUVector3 position;
                float u = 0, v = 0;
                for (size_t k = 0; k < 3; ++k)
                {
                    const Vertex& vertex = mesh.vertices.at(mesh.triangles[i + k]);
                    position += vertex.position * part[k];
                    u += vertex.uv[0] * part[k];
                    v += vertex.uv[1] * part[k];
                }
                ++count;
                wrong += Difference(PixelAt(atlas, u, v), expected(position)) > tolerance;
            }
    return double(wrong) / double(count);
}

Pixel GradientAt(float u, float v)
{
    const auto fold = [](float value) { return int((value - std::floor(value)) * 256); };
    const int x = fold(u), y = fold(v);
    return {x, y, x / 128 != y / 128 ? 200 : 60};
}

void CheckMerged(const Model& model)
{
    Check(model.meshes.size() == 1 && model.materials.size() == 1 && model.meshes[0].material == 0,
          "The meshes were not merged");
    for (const Vertex& vertex : model.meshes[0].vertices)
        for (const float value : vertex.uv)
            Check(value >= 0 && value <= 1 && std::round(value * 1024) == value * 1024 && vertex.color[0] == 1,
                  "A vertex has coordinates that the game cannot store");
}

void MergeTests()
{
    Model model = Textured(Gradient());
    model.images.push_back(Gradient());
    model.materials.resize(3);
    model.materials[1].colorMap.image = 1;
    model.materials[2].color = {.5f, 0, 0, 1};
    model.meshes = {Grid(9, 0, 1, {0, 0, 1, 1}), Grid(7, 2, 1, {1, 0, 0, 1}, 1), Grid(3, 4, 1, {0, 0, 0, 0}, 2)};
    const size_t count = model.TriangleCount();
    Model again = model;
    const Atlas atlas = BakeAtlas(model, kSize);
    CheckMerged(model);
    Check(model.TriangleCount() == count, "Triangles were lost");
    const auto expected = [](const BUVector3& p)
    {
        if (p.x > 3.5f)
            return Pixel{188, 0, 0};
        return GradientAt(p.x < 1.5f ? p.x : 3 - p.x, 1 - p.y);
    };
    Check(WrongShare(model, atlas.color, 6, expected) < .01, "The merged picture differs from the original ones");
    float low = 1, high = 0;
    for (const Vertex& vertex : model.meshes[0].vertices)
        if (vertex.position.x < 1.5f)
        {
            low = std::min(low, vertex.uv[0]);
            high = std::max(high, vertex.uv[0]);
        }
    Check(high - low > .85f, "Equal pictures were not shared");
    const Atlas second = BakeAtlas(again, kSize);
    Check(second.color.rgba == atlas.color.rgba && second.normal.rgba == atlas.normal.rgba &&
              second.specular.rgba == atlas.specular.rgba,
          "The result changes from run to run");
}

void WrapTests()
{
    for (const uint32_t cells : {20u, 1u})
    {
        Model model = Textured(Gradient());
        model.meshes = {Grid(cells, 0, 1, {-2, -1, 3, 4})};
        const Atlas atlas = BakeAtlas(model, kSize);
        CheckMerged(model);
        Check(WrongShare(model, atlas.color, 10, [](const BUVector3& p)
                         { return GradientAt(p.x * 5, (1 - p.y) * 5); }) < .01, "Repeats are wrong");
        Check(cells == 1 || model.VertexCount() > 21 * 21, "Repeats of small triangles were not shared");
    }
    for (const Wrap wrap : {Wrap::Mirror, Wrap::Clamp})
    {
        Model model = Textured(Gradient());
        model.materials[0].colorMap.wrapU = model.materials[0].colorMap.wrapV = wrap;
        model.meshes = {Grid(8, 0, 1, {-.5f, 0, 1.5f, 1})};
        const Atlas atlas = BakeAtlas(model, kSize);
        Check(WrongShare(model, atlas.color, 6, [&](const BUVector3& p)
                         {
                             const float u = p.x * 2 - .5f;
                             const float mirrored = u < 0 ? -u : u > 1 ? 2 - u : u;
                             return GradientAt(wrap == Wrap::Mirror ? mirrored : std::clamp(u, 0.f, .999f), 1 - p.y);
                         }) < .01, "A mirrored or clamped picture is wrong");
    }
}

void ColorTests()
{
    Model model = Textured(Flat(100, 100, 100));
    model.images.push_back(Flat(255, 0, 0));
    model.materials.resize(4);
    model.materials[1].color = {0, 0, 0, 1};
    model.materials[1].emissive = {1, 1, 1};
    model.materials[2].colorMap.image = model.materials[2].emissiveMap.image = 0;
    model.materials[2].emissive = {.1f, .1f, .1f};
    model.materials[3].color = {.1f, .2f, .8f, 1};
    model.meshes = {Grid(1, 0, 1, {0, 0, 1, 1}), Grid(1, 2, 1, {0, 0, 1, 1}, 1), Grid(1, 4, 1, {0, 0, 1, 1}, 2),
                    Grid(6, 6, 1, {0, 0, 0, 0}, 3)};
    for (Vertex& vertex : model.meshes[3].vertices)
        vertex.color = {vertex.position.y, 1, 1 - vertex.position.y, 1};
    const Atlas atlas = BakeAtlas(model, kSize);
    CheckMerged(model);
    const auto encode = [](float value)
    {
        const float encoded = value < .0031308f ? value * 12.92f : 1.055f * std::pow(value, 1 / 2.4f) - .055f;
        return int(std::lround(255 * encoded));
    };
    Check(WrongShare(model, atlas.color, 5, [&](const BUVector3& p)
                     {
                         if (p.x > 5.5f)
                             return Pixel{encode(.1f * p.y), encode(.2f), encode(.8f * (1 - p.y))};
                         return p.x > 1.5f && p.x < 3.5f ? Pixel{255, 255, 255} : Pixel{100, 100, 100};
                     }) < .01, "Colors, glow or vertex colors are wrong");
}

void SurfaceTests()
{
    Model model = Textured(Flat(200, 40, 40));
    model.images.push_back(Picture(64, 64, [](uint32_t x, uint32_t)
    {
        return x < 32 ? std::array<int, 4>{218, 128, 218, 255} : std::array<int, 4>{128, 218, 218, 255};
    }));
    model.materials.resize(3);
    model.materials[0].normalMap.image = 1;
    model.materials[0].metallic = 0;
    model.materials[1].metallic = 0;
    model.materials[2].roughness = .1f;
    model.materials[2].color = {1, .5f, 0, 1};
    model.meshes = {Grid(4, 0, 1, {0, 0, 1, 1}), Grid(1, 2, 1, {0, 0, 1, 1}, 1), Grid(1, 4, 1, {0, 0, 1, 1}, 2)};
    const Atlas atlas = BakeAtlas(model, kSize);
    Check(WrongShare(model, atlas.normal, 5, [](const BUVector3& p)
                     {
                         if (p.x > 1.5f)
                             return Pixel{128, 128, 255};
                         return p.x < .5f ? Pixel{218, 128, 218} : Pixel{128, 218, 218};
                     }) < .01, "The normal map is wrong");
    for (const Vertex& vertex : model.meshes[0].vertices)
    {
        const Pixel shine = PixelAt(atlas.specular, vertex.uv[0], vertex.uv[1]);
        if (vertex.position.x < 3.5f)
            Check(shine[0] > 30 && shine[0] < 40 && shine[0] == shine[2], "A rough surface shines");
        else
            Check(shine[0] > 180 && shine[0] > shine[1] && shine[2] < 20, "Metal does not shine in its color");
    }
}

void ShineTests()
{
    Model model = Textured(Flat(200, 40, 40));
    model.images.push_back(Picture(64, 64, [](uint32_t x, uint32_t)
    { return std::array<int, 4>{0, x < 32 ? 30 : 240, 255, 255}; }));
    model.materials[0].metallicRoughnessMap.image = 1;
    model.materials.resize(2, model.materials[0]);
    model.materials[0].metallic = .5f;
    model.meshes = {Grid(4, 0, 1, {0, 0, 1, 1}), Grid(4, 2, 1, {0, 0, 1, 1}, 1)};
    const Atlas atlas = BakeAtlas(model, kSize);
    Check(WrongShare(model, atlas.specular, 6, [](const BUVector3& p)
                     {
                         if (p.x < 1.5f)
                             return p.x < .5f ? Pixel{42, 42, 42} : Pixel{34, 34, 34};
                         return p.x < 2.5f ? Pixel{148, 30, 30} : Pixel{66, 13, 13};
                     }) < .01, "Painted shading shines like metal");
}

void MaskTests()
{
    Model model = Textured(Picture(64, 64, [](uint32_t x, uint32_t)
    {
        return x < 40 ? std::array<int, 4>{0, 0, 255, 0} : std::array<int, 4>{250, 120, 10, 255};
    }));
    model.materials[0].isMasked = true;
    model.meshes = {Grid(4, 0, 1, {0, 0, 1, 1})};
    const Atlas atlas = BakeAtlas(model, kSize);
    Check(model.TriangleCount() == 16 && model.notes.size() == 1, "Transparent triangles were not left out");
    for (size_t i = 0; i < atlas.color.rgba.size(); i += 4)
        Check(atlas.color.rgba[i] > 245 && atlas.color.rgba[i + 2] < 15 && atlas.color.rgba[i + 3] == 255,
              "A transparent color shows");
    Model hidden = Textured(Picture(4, 4, [](uint32_t, uint32_t) { return std::array<int, 4>{}; }));
    hidden.materials[0].isMasked = true;
    hidden.meshes = {Grid(1, 0, 1, {0, 0, 1, 1})};
    Check(Rejects([&] { BakeAtlas(hidden, kSize); }), "A model without visible triangles was accepted");
}

void GutterTests()
{
    Model model;
    for (int i = 0; i < 12; ++i)
    {
        const int tone = 20 * i;
        model.images.push_back(Picture(64, 64, [&](uint32_t x, uint32_t y)
                                       { return std::array<int, 4>{tone, int((x + y) % 2 * 20), 255 - tone, 255}; }));
        model.materials.emplace_back();
        model.materials.back().colorMap.image = uint32_t(i);
        model.meshes.push_back(Grid(3, float(i * 2), 1, {0, 0, 1, 1}, uint32_t(i)));
    }
    const Atlas atlas = BakeAtlas(model, kSize);
    for (const Vertex& vertex : model.meshes[0].vertices)
    {
        const int tone = int(vertex.position.x / 2) * 20;
        for (int y = -6; y <= 6; ++y)
            for (int x = -6; x <= 6; ++x)
            {
                const Pixel pixel = PixelAt(atlas.color, std::max(vertex.uv[0] + float(x) / kSize, 0.f),
                                            std::max(vertex.uv[1] + float(y) / kSize, 0.f));
                Check(std::abs(pixel[0] - tone) < 3, "The gutter between two pieces is too thin");
            }
    }
}

void OddInputTests()
{
    const float nan = std::numeric_limits<float>::quiet_NaN(), infinity = std::numeric_limits<float>::infinity();
    for (const float value : {nan, infinity, 1e30f, 9e4f, -5e3f})
    {
        Model model = Textured(Gradient());
        model.meshes = {Grid(5, 0, 1, {0, 0, 1, 1})};
        model.meshes[0].vertices[7].uv = {value, value};
        model.meshes[0].vertices[9].uv[0] = value;
        model.meshes[0].vertices[11].color[1] = value;
        BakeAtlas(model, kSize);
        CheckMerged(model);
    }
    Model scattered = Textured(Gradient());
    for (int i = 0; i < 4000; ++i)
    {
        const float u = float(i % 64) / 64, v = float(i / 64) / 64;
        scattered.meshes.push_back(Grid(1, float(i), .1f, {u, v, u + .015f, v + .015f}));
    }
    const Atlas atlas = BakeAtlas(scattered, kSize);
    Check(WrongShare(scattered, atlas.color, 12, [](const BUVector3& p)
                     {
                         const int i = int(p.x + .01f);
                         return GradientAt(float(i % 64) / 64 + (p.x - float(i)) * .15f,
                                           float(i / 64) / 64 + (1 - p.y) * .15f);
                     }) < .04, "Many small pieces are wrong");
    const auto rejects = [](auto change)
    {
        Model model = Textured(Gradient());
        model.meshes = {Grid(1, 0, 1, {0, 0, 1, 1})};
        change(model);
        return Rejects([&] { BakeAtlas(model, kSize); });
    };
    Check(rejects([](Model& model) { model.meshes[0].triangles[2] = 99; }) &&
              rejects([](Model& model) { model.meshes[0].triangles.pop_back(); }) &&
              rejects([](Model& model) { model.meshes.clear(); }) &&
              rejects([](Model& model) { model.images[0].rgba.pop_back(); }) &&
              rejects([&](Model& model) { model.meshes[0].vertices[0].position.y = nan; }),
          "A damaged model was accepted");
    Model model = Textured(Gradient());
    model.meshes = {Grid(1, 0, 1, {0, 0, 1, 1})};
    Check(Rejects([&] { BakeAtlas(model, 500); }) && Rejects([&] { BakeAtlas(model, 0); }),
          "A wrong size was accepted");
}
} // namespace

int main()
{
    try
    {
        MergeTests();
        WrapTests();
        ColorTests();
        SurfaceTests();
        ShineTests();
        MaskTests();
        GutterTests();
        OddInputTests();
        std::puts("fit atlas tests passed");
        return 0;
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
