#include "../Resource/RZModelPicture.h"
#include "model_picture_fixture.h"
#include <cmath>
#include <cstdio>

namespace
{
    using namespace ModelPictureFixture;

    void Check(bool ok, const char* message)
    {
        if (!ok)
            throw std::runtime_error(message);
    }
    template <class Function> bool Rejects(Function function)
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
    bool Shows(const RZModelPicture::Layout& layout, float x, float y, int red, int green, int blue)
    {
        for (const auto& panel : layout.panels)
        {
            const auto& a = panel.corners[0];
            const auto& right = panel.corners[1];
            const auto& down = panel.corners[2];
            const float s = (x - a.x) / (right.x - a.x), t = (y - a.y) / (down.y - a.y);
            if (s < 0 || s > 1 || t < 0 || t > 1)
                continue;
            const float u = a.u + (right.u - a.u) * s + (down.u - a.u) * t;
            const float v = a.v + (right.v - a.v) * s + (down.v - a.v) * t;
            const auto& texture = layout.texture;
            const uint8_t* pixel = texture.rgba.data() + (size_t(v * texture.height) * texture.width + size_t(u * texture.width)) * 4;
            return std::abs(pixel[0] - red) < 40 && std::abs(pixel[1] - green) < 40 && std::abs(pixel[2] - blue) < 40;
        }
        return false;
    }

    bool ShowsQuarters(const RZModelPicture::Layout& layout, float x, float y)
    {
        return Shows(layout, -x, y, 255, 0, 0) && Shows(layout, x, y, 0, 255, 0) && Shows(layout, -x, -y, 0, 0, 255) &&
               Shows(layout, x, -y, 255, 255, 255);
    }

    void LayoutTests()
    {
        using Fit = RZModelPicture::Fit;
        RZModelPicture::View view;
        const auto tall = Quarters(200, 400), wide = Quarters(900, 200);
        for (const auto& size : {std::pair<uint32_t, uint32_t>{256, 128}, {128, 256}, {128, 128}})
        {
            const auto fill = RZModelPicture::BuildLayout(tall, size.first, size.second, view, Fit::Fill);
            Check(fill.panels.size() == 1 && fill.texture.width == size.first && fill.texture.height == size.second &&
                      ShowsQuarters(fill, 0.9f, 0.9f) && ShowsQuarters(fill, 0.1f, 0.1f),
                  "Fill turned, mirrored or misplaced the picture");
            const auto whole = RZModelPicture::BuildLayout(tall, size.first, size.second, view, Fit::Whole);
            Check(whole.panels.size() == 3 && ShowsQuarters(whole, 0.25f, 0.95f) && !ShowsQuarters(whole, 0.4f, 0.95f),
                  "Whole cut the tall picture or put it in the wrong place");
            const auto letterbox = RZModelPicture::BuildLayout(wide, size.first, size.second, view, Fit::Whole);
            Check(letterbox.panels.size() == 3 && ShowsQuarters(letterbox, 0.95f, 0.35f) &&
                      !ShowsQuarters(letterbox, 0.95f, 0.6f),
                  "Whole cut the wide picture or put it in the wrong place");
        }
        Check(Shows(RZModelPicture::BuildLayout(tall, 256, 128, view, Fit::Fill, 0.f), -0.5f, -0.9f, 255, 0, 0) &&
                  Shows(RZModelPicture::BuildLayout(tall, 256, 128, view, Fit::Fill, 1.f), -0.5f, 0.9f, 0, 0, 255),
              "Focus did not choose the part to keep");
        Check(Rejects([&] { RZModelPicture::BuildLayout(tall, 16, 16, view, Fit::Fill); }) &&
                  Rejects([&] { RZModelPicture::BuildLayout({}, 256, 128, view, Fit::Fill); }),
              "A useless texture or picture was accepted");
        std::puts("PASS: fill and whole layouts, orientation, focus and limits");
    }

    void ApplyTests()
    {
        for (const auto fit : {RZModelPicture::Fit::Fill, RZModelPicture::Fit::Whole})
        {
            auto package = Fixture();
            const auto before = package.Serialize();
            const auto model = Find(package, "Backdrop"), spare = Find(package, "Spare");
            const auto donors = RZModelPicture::FindDonors(package, model);
            Check(donors.size() == 1 && donors[0].modelName == "Slot", "The picture material was not found");
            const auto unused = RZModelPicture::FindUnusedTextures(package);
            Check(unused.size() == 1 && unused[0].GetName() == "Spare", "A used texture was offered or a free one missed");

            RZModelPicture::Options options;
            options.view = RZModelPicture::PhoneMenu();
            options.fit = fit;
            const auto* chunk = package.FindRootAtOffset(model.GetDataOffset())->FindChild(Geo_Material);
            RZModelPicture::Apply(package, model, spare, Quarters(200, 400), options);
            Check(chunk == package.FindRootAtOffset(model.GetDataOffset())->FindChild(Geo_Material), "The edit moved chunks in memory");
            const auto after = package.Serialize();
            Check(after.size() == before.size(), "The package changed its size");

            PKPackage reloaded;
            reloaded.ReadFromMemory(after);
            const auto edited = Find(reloaded, "Backdrop");
            const auto* post = reloaded.FindRootAtOffset(edited.GetDataOffset());
            Check(post && PKChunkBuilders::SumPostLoadDataCRCs(*post) == edited.GetPostLoadDataCRC() &&
                      CMChunkResourceHeader(*post->FindChild(GenSub_ResourceHeader)).GetPostLoadDataCRC() ==
                          edited.GetPostLoadDataCRC(),
                  "The model's checksum is stale");
            const auto geometry = RZGeometry::Load(reloaded, edited);
            const size_t panels = fit == RZModelPicture::Fit::Fill ? 1 : 3;
            Check(geometry.materials.size() == 1 && geometry.materials[0].name == "Backdrop" &&
                      geometry.materials[0].textureCRC == spare.GetCRC() && geometry.meshes.size() == 1 &&
                      geometry.meshes[0].hasUV && geometry.meshes[0].TriangleCount() == panels * 2,
                  "The model does not show the new texture on its panels");
            const auto& mesh = geometry.meshes[0];
            const float half = std::tan(0.7854f / 2);
            float left = 9, right = -9, low = 9, high = -9;
            for (size_t i = 0; i < mesh.indices.size(); i += 3)
            {
                float x[3], y[3];
                for (int k = 0; k < 3; ++k)
                {
                    const float* p = mesh.positions.data() + size_t(mesh.indices[i + k]) * 3;
                    x[k] = p[0] / (8.702f - p[1]) / (half * 1120 / 632);
                    y[k] = p[2] / (8.702f - p[1]) / half;
                    left = std::min(left, x[k]), right = std::max(right, x[k]);
                    low = std::min(low, y[k]), high = std::max(high, y[k]);
                }
                Check((x[1] - x[0]) * (y[2] - y[0]) - (x[2] - x[0]) * (y[1] - y[0]) < 0, "A panel faces away from the viewer");
            }
            Check(left < -1 && right > 1 && low < -1 && high > 1, "The panels do not cover the view");

            for (const char* name : {"Used", "Slot"})
            {
                const auto header = Find(reloaded, name);
                PKPackage original;
                original.ReadFromMemory(before);
                Check(reloaded.FindRootAtOffset(header.GetDataOffset())->SerializedSize() &&
                          PKChunkBuilders::SumPostLoadDataCRCs(*reloaded.FindRootAtOffset(header.GetDataOffset())) ==
                              PKChunkBuilders::SumPostLoadDataCRCs(*original.FindRootAtOffset(header.GetDataOffset())),
                      "Another resource changed");
            }
            RZModelPicture::Apply(reloaded, edited, Find(reloaded, "Spare"), Quarters(400, 200), options);
        }
        std::puts("PASS: donor, free texture, material, panels, checksum and repeated edits");
    }

    void RejectionTests()
    {
        const auto refuses = [](const Shape& shape) {
            auto package = Fixture(shape);
            const auto before = package.Serialize();
            RZModelPicture::Options options;
            options.view = RZModelPicture::PhoneMenu();
            options.fit = RZModelPicture::Fit::Whole;
            return Rejects([&] {
                       RZModelPicture::Apply(package, Find(package, "Backdrop"), Find(package, "Spare"), Quarters(200, 400), options);
                   }) && package.Serialize() == before;
        };
        Check(refuses({"Backdrop", 0x613, 24, 40, kOldTexture, 600}), "A material that does not fit was accepted");
        Check(refuses({"Backdrop", 0x613, 8, 40, kOldTexture, 1200}), "Too few points were accepted");
        Check(refuses({"Backdrop", 0x613, 24, 10, kOldTexture, 1200}), "Too few indices were accepted");
        Check(refuses({"Backdrop", 0x1613, 24, 40, kOldTexture, 1200}), "A skinned mesh was accepted");
        Check(refuses({"Backdrop", 0x613, 24, 40, kOldTexture, 1200, true}), "An animated material was accepted");
        std::puts("PASS: models that do not fit are refused and left alone");
    }
}

int main()
{
    try
    {
        LayoutTests();
        ApplyTests();
        RejectionTests();
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
