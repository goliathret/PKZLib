#include "RZModelPicture.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <functional>
#include <limits>
#include <stdexcept>

#include "../Formats/TASM/Xbox360.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/PKChunkBuilders.h"
#include "RZGeometry.h"
#include "RZTexture.h"

namespace
{
    using namespace PKZFormat::TASM::Xbox360;
    using BUImage::Image;

    constexpr size_t kStageStart = kMaterialLayout.headerSize;
    constexpr size_t kSamplerStart = kStageStart + kMaterialLayout.stageSize;
    constexpr size_t kSamplerPathSize = 128;
    constexpr size_t kBoundsSize = 16;
    constexpr size_t kIndicesPerPanel = 5;
    constexpr uint16_t kStripRestart = 0xFFFF;
    constexpr float kTextureCoordinateScale = 1024.f;

    void Require(bool ok, const std::string& message)
    {
        if (!ok)
            throw std::runtime_error("RZModelPicture: " + message);
    }

    uint32_t Word(const CMChunk& chunk, size_t offset) { return chunk.Read<uint32_t>(offset); }
    float Float(const CMChunk& chunk, size_t offset) { return chunk.Read<float>(offset); }

    void PutHalf(CMChunk& chunk, size_t offset, uint16_t value)
    {
        chunk.data.at(offset) = uint8_t(value >> 8);
        chunk.data.at(offset + 1) = uint8_t(value);
    }

    void PutWord(CMChunk& chunk, size_t offset, uint32_t value)
    {
        PutHalf(chunk, offset, uint16_t(value >> 16));
        PutHalf(chunk, offset + 2, uint16_t(value));
    }

    void PutFloat(CMChunk& chunk, size_t offset, float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, sizeof(bits));
        PutWord(chunk, offset, bits);
    }

    const CMChunk& FindModel(const PKPackage& package, const CMChunkResourceHeader& header)
    {
        Require(!header.isLittleEndian && header.GetResourceType() == kCMResourceType_Geometry,
             "select an Xbox 360 model first");
        const CMChunk* resource = package.FindChunkIf([&](const CMChunk& chunk) {
            if (chunk.GetMaskedID() != GenSub_Resource || !chunk.FindChild(Geo_Geometry))
                return false;
            const CMChunk* own = chunk.FindChild(GenSub_ResourceHeader);
            return own && CMChunkResourceHeader(*own).IsSameResource(header);
        });
        Require(resource != nullptr, "the package has no model " + header.GetName());
        return *resource;
    }

    const CMChunk& FindPostLoad(const PKPackage& package, const CMChunkResourceHeader& header)
    {
        const CMChunk* postLoad = package.FindRootAtOffset(header.GetDataOffset());
        const CMChunk* own = postLoad && postLoad->GetMaskedID() == Gen_PostLoadData
                                 ? postLoad->FindChild(GenSub_ResourceHeader)
                                 : nullptr;
        Require(own && CMChunkResourceHeader(*own).GetCRC() == header.GetCRC(), "no data for " + header.GetName());
        return *postLoad;
    }

    bool IsSupportedMaterial(const CMChunk* info)
    {
        return info && !info->isLittleEndian && info->version == kMaterialLayout.chunkVersion &&
               info->data.size() > kMaterialLayout.headerSize;
    }

    bool ShowsOnePicture(const CMChunk& material, const CMChunk& info)
    {
        if (material.FindChild(MaterialAnim) || info.data.size() < kSamplerStart + kMaterialLayout.samplerSize ||
            info.data[kMaterialLayout.stageCountOffset] != 1 || info.data[kMaterialLayout.samplerCountOffset] != 1 ||
            Word(info, MaterialHeaderLayout::kVertexFormat) != kPictureVertexFormat ||
            Word(info, kStageStart + MaterialStageLayout::kMapping) != 0 ||
            info.data[kStageStart + MaterialStageLayout::kMode] != MaterialStageLayout::kTextureMode)
            return false;
        for (size_t channel = 0; channel < 4; ++channel)
            if (std::fabs(Float(info, kStageStart + channel * sizeof(float)) - 1.f) > 0.01f)
                return false;
        return true;
    }

    bool IsDrawnAlike(const CMChunk& a, const CMChunk& b)
    {
        for (const size_t offset :
             {MaterialHeaderLayout::kDrawFlags, MaterialHeaderLayout::kRenderState, MaterialHeaderLayout::kRenderFlags})
            if (Word(a, offset) != Word(b, offset))
                return false;
        return true;
    }

    std::unordered_set<uint32_t> SampledTextures(const CMChunk& material)
    {
        std::unordered_set<uint32_t> crcs;
        for (const auto& sampler : CMChunkMaterialInfo::Parse(*material.FindChild(Geo_MaterialInfo)).samplers)
            crcs.insert(sampler.crc);
        return crcs;
    }

    class ModelEdit
    {
    public:
        ModelEdit(CMChunk& liveResource, CMChunk& livePostLoad)
            : liveResource(liveResource), livePostLoad(livePostLoad), resource(liveResource), postLoad(livePostLoad)
        {
            size_t detailLevels = 0;
            for (CMChunk& child : postLoad.children)
            {
                if (child.GetMaskedID() == Geo_Material)
                    materials.push_back(&child);
                if (child.GetMaskedID() != Geo_GeomLOD)
                    continue;
                for (CMChunk* mesh : child.FindChildren(Geo_GeomMesh))
                    meshes.push_back(mesh);
                detailLevels += child.FindChild(Geo_GeomMesh) != nullptr;
                if (CMChunk* list = child.FindChild(GenSub_VertexList))
                    vertices = list;
                if (CMChunk* list = child.FindChild(GenSub_IndexList))
                    indices = list;
            }
            Require(detailLevels == 1 && vertices && indices, "the model needs exactly one level of detail");
            Require(PKChunkBuilders::SumPostLoadDataCRCs(postLoad) ==
                     CMChunkResourceHeader(*resource.FindChild(GenSub_ResourceHeader)).GetPostLoadDataCRC(),
                 "the model's checksum is not one this library can update");
        }

        void ShowTexture(size_t materialIndex, const CMChunk& donor, const CMChunkResourceHeader& texture)
        {
            CMChunk& material = *materials.at(materialIndex);
            Require(!material.FindChild(MaterialAnim), "the material is animated");
            const auto replaced = SampledTextures(material);
            ReplaceMaterial(*material.FindChild(Geo_MaterialInfo), donor, texture);
            ListTexture(texture.GetCRC(), replaced);
        }

        void ReplaceMesh(size_t materialIndex, const RZModelPicture::Layout& layout, const RZModelPicture::View& view)
        {
            CMChunk& mesh = FindMesh(materialIndex);
            const size_t firstVertex = Word(mesh, MeshLayout::kVertexOffset), stride = Word(mesh, MeshLayout::kStride);
            const size_t vertexCount = Word(mesh, MeshLayout::kVertexCount);
            const size_t firstIndex = Word(mesh, MeshLayout::kIndexOffset);
            const size_t indexCount = Word(mesh, MeshLayout::kIndexCount);
            Require(stride == kPictureVertexSize && !(Word(mesh, MeshLayout::kVertexFormat) & kSkinnedVertex),
                 "the model's vertices have another layout");
            Require(firstVertex + vertexCount * stride <= vertices->data.size() &&
                     (firstIndex + indexCount) * sizeof(uint16_t) <= indices->data.size(),
                 "the model's buffers are truncated");
            Require(vertexCount >= layout.panels.size() * 4 && indexCount >= layout.panels.size() * kIndicesPerPanel,
                 "the model has too few points for the picture");

            PutWord(mesh, MeshLayout::kVertexFormat, kPictureVertexFormat);
            WriteVertices(firstVertex, vertexCount, layout, view);
            WriteIndices(firstIndex, indexCount, layout.panels.size());
        }

        void Finish()
        {
            const uint32_t checksum = PKChunkBuilders::SumPostLoadDataCRCs(postLoad);
            for (CMChunk* chunk : {&resource, &postLoad})
                CMChunkResourceHeader::SetPostLoadDataCRC(*chunk->FindChild(GenSub_ResourceHeader), checksum);
            Require(resource.SerializedSize() == liveResource.SerializedSize() &&
                     postLoad.SerializedSize() == livePostLoad.SerializedSize(),
                 "the edit would move other resources");
        }

        void Commit()
        {
            MoveData(liveResource, resource);
            MoveData(livePostLoad, postLoad);
        }

    private:
        static void MoveData(CMChunk& to, CMChunk& from)
        {
            to.data = std::move(from.data);
            for (size_t i = 0; i < to.children.size(); ++i)
                MoveData(to.children[i], from.children[i]);
        }

        static void ReplaceMaterial(CMChunk& info, const CMChunk& donor, const CMChunkResourceHeader& texture)
        {
            std::vector<uint8_t> body = donor.data;
            std::copy_n(info.data.begin(), kMaterialLayout.nameSize, body.begin());
            std::copy_n(info.data.begin() + MaterialHeaderLayout::kNameCRC, sizeof(uint32_t),
                        body.begin() + MaterialHeaderLayout::kNameCRC);
            body.resize(info.data.size(), 0);
            info.data = std::move(body);

            std::string path = texture.GetName();
            path.resize(kSamplerPathSize, '\0');
            path.back() = '\0';
            std::copy(path.begin(), path.end(),
                      info.data.begin() + std::ptrdiff_t(kSamplerStart + kMaterialLayout.samplerPathOffset));
            PutWord(info, kSamplerStart + kMaterialLayout.samplerCRCOffset, texture.GetCRC());
        }

        void ListTexture(uint32_t crc, const std::unordered_set<uint32_t>& replaced)
        {
            std::unordered_set<uint32_t> used;
            for (const CMChunk* material : materials)
                used.merge(SampledTextures(*material));

            CMChunk* list = resource.FindChild(Geo_Geometry)->FindChild(Geo_TextureCRC);
            Require(list && list->data.size() >= 4 && list->data.size() == 4 + size_t(Word(*list, 0)) * 4,
                 "invalid texture list");
            size_t free = 0;
            for (size_t entry = 4; entry < list->data.size(); entry += 4)
            {
                const uint32_t listed = Word(*list, entry);
                if (listed == crc)
                    return;
                if (!free && replaced.count(listed) && !used.count(listed))
                    free = entry;
            }
            Require(free != 0, "the model's texture list has no room for the picture");
            PutWord(*list, free, crc);
        }

        CMChunk& FindMesh(size_t materialIndex) const
        {
            CMChunk* found = nullptr;
            for (CMChunk* mesh : meshes)
            {
                Require(mesh->version == kMeshVersion && mesh->data.size() > PKZFormat::kMeshDescriptorSize,
                     "unsupported mesh version");
                if (mesh->data[PKZFormat::kMeshDescriptorSize] != materialIndex)
                    continue;
                Require(!found && Word(*mesh, MeshLayout::kMaterialCount) == 1, "the material is not on exactly one mesh");
                found = mesh;
            }
            Require(found != nullptr, "no mesh uses the material");
            return *found;
        }

        void WriteVertices(size_t first, size_t count, const RZModelPicture::Layout& layout,
                           const RZModelPicture::View& view)
        {
            const float halfHeight = std::tan(view.verticalFieldOfView / 2) * view.distance;
            const float halfWidth = halfHeight * view.aspect;
            Require(view.distance > 0 && halfHeight > 0 && std::isfinite(halfWidth), "the view is invalid");
            const auto packed = [](float value) {
                return uint16_t(int16_t(std::lround(value * kTextureCoordinateScale)));
            };

            size_t offset = first;
            for (const auto& panel : layout.panels)
                for (const auto& corner : panel.corners)
                {
                    const float position[3] = {view.position[0] + corner.x * halfWidth,
                                               view.position[1] - view.distance,
                                               view.position[2] + corner.y * halfHeight};
                    for (size_t axis = 0; axis < 3; ++axis)
                        PutFloat(*vertices, offset + axis * sizeof(float), position[axis]);
                    PutHalf(*vertices, offset + 16, packed(corner.u));
                    PutHalf(*vertices, offset + 18, packed(corner.v));
                    Enclose(position);
                    offset += kPictureVertexSize;
                }

            const auto start = vertices->data.begin() + std::ptrdiff_t(first);
            for (; offset < first + count * kPictureVertexSize; offset += kPictureVertexSize)
                std::copy_n(start, kPictureVertexSize, vertices->data.begin() + std::ptrdiff_t(offset));
        }

        void WriteIndices(size_t first, size_t count, size_t panels)
        {
            std::vector<uint16_t> order;
            for (size_t panel = 0; panel < panels; ++panel)
            {
                for (const size_t clockwiseCorner : {1, 0, 3, 2})
                    order.push_back(uint16_t(panel * 4 + clockwiseCorner));
                order.push_back(kStripRestart);
            }
            order.resize(count, 0);
            for (size_t i = 0; i < count; ++i)
                PutHalf(*indices, (first + i) * sizeof(uint16_t), order[i]);
        }

        void Enclose(const float (&point)[3])
        {
            for (CMChunk* bounds : {resource.FindChild(Geo_Geometry)->FindChild(Geo_GeomInfo), postLoad.FindChild(Geo_GeomInfo)})
            {
                Require(bounds && bounds->data.size() >= kBoundsSize, "the model has no bounds");
                const float x = point[0] - Float(*bounds, 0), y = point[1] - Float(*bounds, 4);
                const float radius = std::hypot(std::hypot(x, y), point[2] - Float(*bounds, 8));
                if (radius > Float(*bounds, 12))
                    PutFloat(*bounds, 12, radius);
            }
        }

        CMChunk& liveResource;
        CMChunk& livePostLoad;
        CMChunk resource;
        CMChunk postLoad;
        std::vector<CMChunk*> materials;
        std::vector<CMChunk*> meshes;
        CMChunk* vertices = nullptr;
        CMChunk* indices = nullptr;
    };

    Image ResizeWithBorder(const Image& picture, uint32_t width, uint32_t height, uint32_t borderX, uint32_t borderY)
    {
        const Image body = BUImage::Resize(picture, width - 2 * borderX, height - 2 * borderY, BUImage::Alpha::Data);
        Image out = BUImage::New(width, height);
        const auto inside = [](uint32_t at, uint32_t border, uint32_t size) {
            return std::min(at < border ? 0u : at - border, size - 1);
        };
        for (uint32_t y = 0; y < height; ++y)
        {
            const size_t row = size_t(inside(y, borderY, body.height)) * body.width;
            for (uint32_t x = 0; x < width; ++x)
                std::copy_n(body.rgba.data() + (row + inside(x, borderX, body.width)) * 4, 4,
                            out.rgba.data() + (size_t(y) * width + x) * 4);
        }
        return out;
    }

    Image CropToAspect(const Image& picture, double aspect, float focus)
    {
        uint32_t width = picture.width, height = picture.height;
        if (double(width) / height > aspect)
            width = std::clamp(uint32_t(std::lround(height * aspect)), 1u, width);
        else
            height = std::clamp(uint32_t(std::lround(width / aspect)), 1u, height);
        focus = std::clamp(focus, 0.f, 1.f);
        return BUImage::Crop(picture, uint32_t((picture.width - width) * focus),
                             uint32_t((picture.height - height) * focus), width, height);
    }

    struct Strip
    {
        double viewStart, viewEnd;
        double textureStart, textureEnd;
    };

    struct Sheet
    {
        Image image;
        std::vector<Strip> strips;
    };

    uint32_t OverscanBorder(uint32_t size, float overscan)
    {
        return uint32_t(std::lround(size * (1 - 1 / overscan) / 2));
    }

    Sheet FillSheet(const Image& picture, uint32_t width, uint32_t height, double aspect, float overscan, float focus)
    {
        return {ResizeWithBorder(CropToAspect(picture, aspect, focus), width, height, OverscanBorder(width, overscan),
                                 OverscanBorder(height, overscan)),
                {{-overscan, overscan, 0.5, width - 0.5}}};
    }

    Sheet BarSheet(const Image& picture, uint32_t width, uint32_t height, double aspect, float overscan, float focus)
    {
        const uint32_t bar = std::max(8u, uint32_t(std::lround(width * 0.02)) * 4);
        const uint32_t middle = width - 2 * bar;
        const uint32_t border = OverscanBorder(height, overscan);
        const double pictureEdge = double(picture.width) / picture.height / aspect;
        const double viewEdge = 1 + (overscan - 1) * 3;

        const uint32_t blurHeight = 256;
        const uint32_t blurWidth = std::max(16u, uint32_t(std::lround(blurHeight * aspect)));
        const Image backdrop = BUImage::Darken(
            BUImage::Blur(BUImage::Resize(CropToAspect(picture, aspect, focus), blurWidth, blurHeight, BUImage::Alpha::Data),
                          blurHeight / 22),
            0.55f);
        const uint32_t cut = std::clamp(uint32_t(std::lround(blurWidth * (1 - pictureEdge) / 2)), 1u, blurWidth);

        Sheet sheet{BUImage::New(width, height), {}};
        BUImage::Paste(sheet.image, ResizeWithBorder(picture, middle, height, 1, border), 0, 0);
        BUImage::Paste(sheet.image,
                       ResizeWithBorder(BUImage::Crop(backdrop, 0, 0, cut, blurHeight), bar, height, 2, border), middle, 0);
        BUImage::Paste(sheet.image,
                       ResizeWithBorder(BUImage::Crop(backdrop, blurWidth - cut, 0, cut, blurHeight), bar, height, 2, border),
                       middle + bar, 0);
        sheet.strips = {{-pictureEdge, pictureEdge, 1, middle - 1.0},
                        {-viewEdge, -pictureEdge, middle + 2.0, middle + bar - 2.0},
                        {pictureEdge, viewEdge, middle + bar + 2.0, width - 2.0}};
        return sheet;
    }

    uint32_t ReadWord(const uint8_t* bytes, bool littleEndian)
    {
        return littleEndian ? uint32_t(bytes[3]) << 24 | bytes[2] << 16 | bytes[1] << 8 | bytes[0]
                            : uint32_t(bytes[0]) << 24 | bytes[1] << 16 | bytes[2] << 8 | bytes[3];
    }

    bool HoldsTextureOrBuffers(const CMChunk& chunk)
    {
        switch (chunk.GetMaskedID())
        {
        case Gen_TextureHiMips:
        case GenSub_VertexList:
        case GenSub_IndexList:
            return true;
        case GenSub_Resource:
            return chunk.FindChild(Texture) != nullptr;
        case Gen_PostLoadData:
            return chunk.FindChild(Texture_Data) != nullptr;
        default:
            return false;
        }
    }
}

RZModelPicture::View RZModelPicture::PhoneMenu()
{
    View view;
    view.position[1] = 8.702f;
    view.aspect = 1120.f / 632.f;
    return view;
}

RZModelPicture::View RZModelPicture::FlatBoard(const PKPackage& package, const CMChunkResourceHeader& model)
{
    float low[3], high[3];
    std::fill_n(low, 3, std::numeric_limits<float>::max());
    std::fill_n(high, 3, std::numeric_limits<float>::lowest());
    for (const auto& mesh : RZGeometry::Load(package, model).meshes)
        for (size_t i = 0; i < mesh.positions.size(); ++i)
        {
            low[i % 3] = std::min(low[i % 3], mesh.positions[i]);
            high[i % 3] = std::max(high[i % 3], mesh.positions[i]);
        }
    const float width = high[0] - low[0], height = high[2] - low[2];
    Require(width > 0 && height > 0, "the model has no width or height to put a picture on");

    View view;
    view.aspect = width / height;
    view.distance = height / 2 / std::tan(view.verticalFieldOfView / 2);
    view.overscan = 1.f;
    for (int axis = 0; axis < 3; ++axis)
        view.position[axis] = (low[axis] + high[axis]) / 2;
    view.position[1] += view.distance;
    return view;
}

RZModelPicture::View RZModelPicture::DefaultView(const PKPackage& package, const CMChunkResourceHeader& model)
{
    return model.GetName().rfind("PhoneMenu_Dome", 0) == 0 ? PhoneMenu() : FlatBoard(package, model);
}

RZModelPicture::Layout RZModelPicture::BuildLayout(const Image& picture, uint32_t width, uint32_t height, const View& view,
                                              Fit fit, float focus)
{
    Require(picture.width && picture.height && picture.rgba.size() == size_t(picture.width) * picture.height * 4,
         "the picture is empty");
    Require(width >= 32 && height >= 32 && width % 4 == 0 && height % 4 == 0, "the texture is too small for a picture");
    Require(view.aspect > 0 && view.overscan >= 1.f, "the view is invalid");

    const double pictureAspect = double(picture.width) / picture.height;
    if (std::fabs(pictureAspect / view.aspect - 1) < 0.01)
        fit = Fit::Fill;
    const bool upright = fit == Fit::Whole ? pictureAspect < view.aspect : view.aspect < 1;
    const uint32_t longSide = std::max(width, height), shortSide = std::min(width, height);
    const auto makeSheet = fit == Fit::Fill ? FillSheet : BarSheet;
    Sheet sheet = makeSheet(upright ? picture : BUImage::Transpose(picture), shortSide, longSide,
                            upright ? view.aspect : 1.0 / view.aspect, view.overscan, focus);

    Layout layout;
    const bool sideways = width >= height;
    layout.texture = sideways ? BUImage::Transpose(sheet.image) : std::move(sheet.image);
    for (const Strip& strip : sheet.strips)
    {
        Panel panel;
        for (int i = 0; i < 4; ++i)
        {
            const bool right = i & 1, bottom = i & 2;
            const bool lengthEnd = upright ? bottom : right, stripEnd = upright ? right : bottom;
            const float alongView = lengthEnd ? view.overscan : -view.overscan;
            const float acrossView = float(stripEnd ? strip.viewEnd : strip.viewStart);
            const float alongTexture = float((lengthEnd ? longSide - 0.5 : 0.5) / longSide);
            const float acrossTexture = float((stripEnd ? strip.textureEnd : strip.textureStart) / shortSide);
            panel.corners[i] = {upright ? acrossView : alongView, upright ? -alongView : -acrossView,
                                sideways ? alongTexture : acrossTexture, sideways ? acrossTexture : alongTexture};
        }
        layout.panels.push_back(panel);
    }
    return layout;
}

std::vector<RZModelPicture::Donor> RZModelPicture::FindDonors(const PKPackage& package, const CMChunkResourceHeader& model,
                                                          size_t material)
{
    FindModel(package, model);
    const auto materials = FindPostLoad(package, model).FindChildren(Geo_Material);
    Require(material < materials.size(), "the model has no material " + std::to_string(material));
    const CMChunk* target = materials[material]->FindChild(Geo_MaterialInfo);
    Require(IsSupportedMaterial(target), "only materials of The Amazing Spider-Man on Xbox 360 are supported");

    std::vector<Donor> donors;
    package.ForEachChunk([&](const CMChunk& chunk) {
        const CMChunk* header =
            chunk.GetMaskedID() == Gen_PostLoadData ? chunk.FindChild(GenSub_ResourceHeader) : nullptr;
        if (!header)
            return;
        for (const CMChunk* candidate : chunk.FindChildren(Geo_Material))
        {
            const CMChunk* info = candidate->FindChild(Geo_MaterialInfo);
            if (IsSupportedMaterial(info) && info->data.size() <= target->data.size() && IsDrawnAlike(*info, *target) &&
                ShowsOnePicture(*candidate, *info))
                donors.push_back({candidate, CMChunkResourceHeader(*header).GetName()});
        }
    });
    return donors;
}

std::unordered_set<uint32_t> RZModelPicture::FindReferences(const PKPackage& package,
                                                            const std::unordered_set<uint32_t>& crcs)
{
    std::vector<bool> prefixes(65536);
    for (const uint32_t crc : crcs)
        prefixes[crc >> 16] = true;

    std::unordered_set<uint32_t> found;
    const std::function<void(const CMChunk&)> visit = [&](const CMChunk& chunk) {
        if (HoldsTextureOrBuffers(chunk))
            return;
        for (const CMChunk& child : chunk.children)
            visit(child);
        for (size_t i = 0; i + 4 <= chunk.data.size(); ++i)
        {
            const uint32_t word = ReadWord(chunk.data.data() + i, chunk.isLittleEndian);
            if (prefixes[word >> 16] && crcs.count(word))
                found.insert(word);
        }
    };
    for (const CMChunk& root : package.rootChunks)
        visit(root);
    return found;
}

std::vector<CMChunkResourceHeader> RZModelPicture::FindUnusedTextures(const PKPackage& package)
{
    constexpr uint32_t kSmallestSide = 128;
    std::vector<std::pair<size_t, CMChunkResourceHeader>> candidates;
    std::unordered_set<uint32_t> crcs;
    for (const CMChunkResourceHeader& header : RZTexture::Headers(package))
    {
        const CMChunk* postLoad = package.FindRootAtOffset(header.GetDataOffset());
        const CMChunk* data = postLoad ? postLoad->FindChild(Texture_Data) : nullptr;
        if (!data)
            continue;
        try
        {
            const auto descriptor = RZTexture::Descriptor::Parse(*data);
            if (!descriptor.Is2D() || std::min(descriptor.width, descriptor.height) < kSmallestSide)
                continue;
            candidates.push_back({size_t(descriptor.width) * descriptor.height, header});
            crcs.insert(header.GetCRC());
        }
        catch (const std::exception&)
        {
            continue;
        }
    }

    const auto used = FindReferences(package, crcs);
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    std::vector<CMChunkResourceHeader> unused;
    for (const auto& [size, header] : candidates)
        if (!used.count(header.GetCRC()))
            unused.push_back(header);
    return unused;
}

void RZModelPicture::Apply(PKPackage& package, const CMChunkResourceHeader& model,
                           const CMChunkResourceHeader& textureHeader, const Image& picture, const Options& options)
{
    const auto donors = FindDonors(package, model, options.material);
    Require(!donors.empty(), "no picture material in this package fits " + model.GetName());

    RZTexture texture = RZTexture::Load(package, textureHeader);
    Require(texture.desc.Is2D(), "the texture is not a flat picture");
    const Layout layout =
        BuildLayout(picture, texture.desc.width, texture.desc.height, options.view, options.fit, options.focus);
    texture.Reencode(layout.texture.rgba.data(), texture.desc.width, texture.desc.height);

    ModelEdit edit(const_cast<CMChunk&>(FindModel(package, model)), const_cast<CMChunk&>(FindPostLoad(package, model)));
    edit.ShowTexture(options.material, *donors.front().material->FindChild(Geo_MaterialInfo), textureHeader);
    edit.ReplaceMesh(options.material, layout, options.view);
    edit.Finish();
    texture.Store(package);
    edit.Commit();
}
