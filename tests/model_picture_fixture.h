#pragma once

#include "../Formats/TASM/Xbox360.h"
#include "../Package/PKChunkBuilders.h"
#include "../Resource/RZGeometry.h"
#include "../Resource/RZTexture.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace ModelPictureFixture
{
    using namespace PKZFormat::TASM::Xbox360;

    inline void Put(CMChunk& chunk, size_t offset, uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
            chunk.data.at(offset + i) = uint8_t(value >> (24 - 8 * i));
    }
    inline void PutFloat(CMChunk& chunk, size_t offset, float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        Put(chunk, offset, bits);
    }

    struct Shape
    {
        const char* name;
        uint32_t vertexFormat, vertices, indices, texture;
        size_t materialSize;
        bool animated = false;
    };

    inline CMChunk Material(const Shape& shape)
    {
        auto info = CMChunk::Leaf(Geo_MaterialInfo, 13, std::vector<uint8_t>(shape.materialSize));
        std::copy_n(shape.name, std::strlen(shape.name), info.data.begin());
        Put(info, MaterialHeaderLayout::kDrawFlags, 0x1008);
        Put(info, MaterialHeaderLayout::kNameCRC, BUCRC().Generate(shape.name));
        Put(info, MaterialHeaderLayout::kRenderState, 0x03800C6C);
        Put(info, MaterialHeaderLayout::kRenderFlags, 0x802);
        Put(info, MaterialHeaderLayout::kVertexFormat, shape.vertexFormat);
        info.data[kMaterialLayout.stageCountOffset] = info.data[kMaterialLayout.samplerCountOffset] = 1;
        const size_t stage = kMaterialLayout.headerSize;
        for (size_t i = 0; i < 4; ++i)
            PutFloat(info, stage + i * 4, 1.f);
        info.data[stage + MaterialStageLayout::kMode] =
            shape.vertexFormat == kPictureVertexFormat ? MaterialStageLayout::kTextureMode : 3;
        Put(info, stage + kMaterialLayout.stageSize + kMaterialLayout.samplerCRCOffset, shape.texture);
        auto material = CMChunk::Container(Geo_Material, 2);
        material.AddChild(CMChunk::Leaf(Geo_MaterialCRC, 1, std::vector<uint8_t>(8, 0x5A)));
        material.AddChild(CMChunk::Leaf(Geo_MaterialHeader, 1, std::vector<uint8_t>(4)));
        material.AddChild(std::move(info));
        if (shape.animated)
            material.AddChild(CMChunk::Leaf(MaterialAnim, 3, std::vector<uint8_t>(4)));
        return material;
    }

    inline CMChunk PostLoad(const Shape& shape, const CMChunk& header)
    {
        auto info = CMChunk::Leaf(Geo_GeomInfo, 8, std::vector<uint8_t>(76));
        PutFloat(info, 12, 65.f);
        auto lodInfo = CMChunk::Leaf(Geo_GeomLODInfo, 6, std::vector<uint8_t>(24));
        auto mesh = CMChunk::Leaf(Geo_GeomMesh, kMeshVersion, std::vector<uint8_t>(56));
        Put(mesh, MeshLayout::kMaterialCount, 1);
        Put(mesh, MeshLayout::kStride, kPictureVertexSize);
        Put(mesh, MeshLayout::kVertexFormat, shape.vertexFormat);
        Put(mesh, MeshLayout::kVertexCount, shape.vertices);
        Put(mesh, MeshLayout::kIndexCount, shape.indices);
        auto vertices = CMChunk::Leaf(GenSub_VertexList, 2, std::vector<uint8_t>(size_t(shape.vertices) * 20));
        for (uint32_t i = 0; i < shape.vertices; ++i)
        {
            PutFloat(vertices, i * 20, i & 1 ? 4.f : -4.f);
            PutFloat(vertices, i * 20 + 4, -20.f);
            PutFloat(vertices, i * 20 + 8, i & 2 ? 2.f : -2.f);
            Put(vertices, i * 20 + 12, 0x001FF800);
        }
        auto indices = CMChunk::Leaf(GenSub_IndexList, 2, std::vector<uint8_t>(size_t(shape.indices) * 2));
        for (uint32_t i = 0; i < shape.indices; ++i)
            indices.data[i * 2 + 1] = uint8_t(i % 4);
        auto descriptors = CMChunk::Container(Geo_GeomLOD, 3), buffers = descriptors;
        descriptors.AddChild(lodInfo);
        descriptors.AddChild(std::move(mesh));
        buffers.AddChild(lodInfo);
        buffers.AddChild(std::move(indices));
        buffers.AddChild(std::move(vertices));
        auto post = CMChunk::Container(Gen_PostLoadData, 0);
        post.AddChild(header);
        post.AddChild(std::move(info));
        post.AddChild(Material(shape));
        post.AddChild(std::move(descriptors));
        post.AddChild(std::move(buffers));
        return post;
    }

    inline constexpr uint32_t kOldTexture = 0x8F7593E5;
    inline PKPackage Fixture(Shape backdrop = {"Backdrop", 0x613, 24, 40, kOldTexture, 1200})
    {
        const std::vector<uint8_t> grey(256 * 128 * 4, 128);
        const auto used = RZTexture::FromRGBA8("Used", grey.data(), 256, 128);
        const auto spare = RZTexture::FromRGBA8("Spare", grey.data(), 256, 128);
        const Shape shapes[] = {backdrop, {"Slot", kPictureVertexFormat, 4, 5, used.nameCRC, 900}};
        std::vector<uint64_t> offsets(4);
        CMChunk root;
        for (int pass = 0; pass < 2; ++pass)
        {
            root = CMChunk::Container(Root, 1);
            auto textures = CMChunk::Container(Gen_TextureLibrary, 2);
            textures.AddChild(used.BuildLibraryResource(offsets[0]));
            textures.AddChild(spare.BuildLibraryResource(offsets[1]));
            auto models = CMChunk::Container(Gen_GeometryLibrary, 3);
            std::vector<CMChunk> post = {used.BuildPostLoadData(offsets[0]), spare.BuildPostLoadData(offsets[1])};
            for (int i = 0; i < 2; ++i)
            {
                const auto& shape = shapes[i];
                const auto build = [&](uint32_t crc) {
                    return CMChunkResourceHeader::Build(BUCRC().Generate(shape.name), kCMResourceType_Geometry, 31, 0,
                                                        offsets[2 + i], crc, shape.name);
                };
                const auto header = build(PKChunkBuilders::SumPostLoadDataCRCs(PostLoad(shape, build(0))));
                auto info = CMChunk::Leaf(Geo_GeomInfo, 8, std::vector<uint8_t>(68));
                PutFloat(info, 12, 65.f);
                auto list = CMChunk::Leaf(Geo_TextureCRC, 1, std::vector<uint8_t>(8));
                Put(list, 0, 1);
                Put(list, 4, shape.texture);
                auto geometry = CMChunk::Container(Geo_Geometry, 4);
                geometry.AddChild(std::move(info));
                geometry.AddChild(std::move(list));
                auto resource = CMChunk::Container(GenSub_Resource, 2);
                resource.AddChild(header);
                resource.AddChild(std::move(geometry));
                models.AddChild(std::move(resource));
                post.push_back(PostLoad(shape, header));
            }
            root.AddChild(std::move(textures));
            root.AddChild(std::move(models));
            uint64_t offset = root.SerializedSize();
            for (size_t i = 0; i < post.size(); ++i)
            {
                offsets[i] = offset;
                offset += post[i].SerializedSize();
            }
            for (auto& chunk : post)
                root.AddChild(std::move(chunk));
        }
        PKPackage written, package;
        written.rootChunks.push_back(std::move(root));
        package.ReadFromMemory(written.Serialize());
        return package;
    }

    inline CMChunkResourceHeader Find(const PKPackage& package, const std::string& name)
    {
        const auto* chunk = package.FindChunkIf([&](const CMChunk& candidate) {
            return candidate.GetMaskedID() == GenSub_ResourceHeader && CMChunkResourceHeader(candidate).GetName() == name;
        });
        if (!chunk)
            throw std::runtime_error("fixture resource is missing");
        return CMChunkResourceHeader(*chunk);
    }
    inline BUImage::Image Quarters(uint32_t width, uint32_t height)
    {
        auto image = BUImage::New(width, height);
        for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x)
            {
                const bool right = x >= width / 2, bottom = y >= height / 2;
                uint8_t* pixel = image.rgba.data() + (size_t(y) * width + x) * 4;
                pixel[0] = right == bottom ? 255 : 0;
                pixel[1] = right ? 255 : 0;
                pixel[2] = bottom ? 255 : 0;
                pixel[3] = 255;
            }
        return image;
    }
}
