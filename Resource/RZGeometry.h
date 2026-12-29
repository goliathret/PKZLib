#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "../BaseUtils/BUAABB.h"
#include "../BaseUtils/BUCRC.h"
#include "../Formats/ChunkLayouts.h"
#include "../Geo/MaterialInfo.h"
#include "../Package/CMChunk.h"
#include "../Package/PKPackage.h"
#include "ResourceHeader.h"

class RZGeometry
{
public:
    static constexpr uint16_t kMeshVersionEOT = PKZFormat::EOT::Xbox360::kMeshVersion;
    static constexpr uint32_t kMaxMeshVertices = 1000000;
    static constexpr uint32_t kMaxMeshIndices = 6000000;

    struct Mesh
    {
        uint32_t material = 0;
        std::vector<float> positions;
        std::vector<float> normals;
        std::vector<float> texcoords;
        std::vector<uint32_t> indices;
        bool hasUV = false;
        bool integerUV = false;

        size_t VertexCount() const { return positions.size() / 3; }
        size_t TriangleCount() const { return indices.size() / 3; }

        size_t ByteSize() const
        {
            return (positions.size() + normals.size() + texcoords.size()) * sizeof(float) + indices.size() * sizeof(uint32_t);
        }
    };

    std::string name;
    std::vector<CMChunkMaterialInfo> materials;
    std::vector<Mesh> meshes;

    static RZGeometry Load(const PKPackage& pkg, const CMChunkResourceHeader& header)
    {
        if (header.GetName().empty())
            throw std::runtime_error("RZGeometry: the resource has no name, so its buffers cannot be matched");
        RZGeometry geometry;
        geometry.name = header.GetName();
        geometry.materials = LoadMaterials(pkg, header);

        const Lod lod = SelectLod(pkg, header);
        if (lod.vertices->isLittleEndian != pkg.isLittleEndian || lod.indices->isLittleEndian != pkg.isLittleEndian)
            throw std::runtime_error("RZGeometry: mesh buffers have inconsistent byte order");
        for (const CMChunk& chunk : lod.descriptors->children)
        {
            if (chunk.GetMaskedID() != Geo_GeomMesh)
                continue;
            if (chunk.isLittleEndian != pkg.isLittleEndian)
                throw std::runtime_error("RZGeometry: mesh descriptor has inconsistent byte order");
            const auto platformMeshVersion = pkg.isLittleEndian ? PKZFormat::kMeshVersionWithMaterialList
                                                                : PKZFormat::TASM2::Xbox360::kMeshVersion;
            if (!lod.inlined && chunk.version != kMeshVersionEOT && chunk.version != platformMeshVersion)
                throw std::runtime_error("RZGeometry: unsupported Geo_GeomMesh version " + std::to_string(chunk.version) +
                                         " for this platform");
            const MeshDescriptor descriptor = MeshDescriptor::Parse(chunk);
            if (!geometry.materials.empty() && descriptor.material >= geometry.materials.size())
                throw std::runtime_error("RZGeometry: mesh material index is out of range");
            Mesh mesh = DecodeMesh(*lod.vertices, *lod.indices, descriptor, geometry.materials);
            if (mesh.positions.empty())
                throw std::runtime_error("RZGeometry: a mesh has no valid vertices or its buffers are truncated");
            geometry.meshes.push_back(std::move(mesh));
        }
        if (geometry.meshes.empty())
            throw std::runtime_error("RZGeometry: no drawable mesh in " + geometry.name);
        return geometry;
    }

    BUAABB Bounds() const
    {
        BUAABB bounds;
        bounds.mMin.Set(std::numeric_limits<float>::max());
        bounds.mMax.Set(std::numeric_limits<float>::lowest());
        for (const Mesh& mesh : meshes)
            for (size_t i = 0; i + 2 < mesh.positions.size(); i += 3)
            {
                const BUVector3 position(mesh.positions[i], mesh.positions[i + 1], mesh.positions[i + 2]);
                bounds.mMin.Min(position);
                bounds.mMax.Max(position);
            }
        return bounds;
    }

    static const CMChunk* FindResource(const PKPackage& pkg, const CMChunkResourceHeader& header)
    {
        return pkg.FindChunkIf([&](const CMChunk& chunk) {
            const uint32_t id = chunk.GetMaskedID();
            return (id == GenSub_Resource || id == Gen_PostLoadData) && chunk.FindChild(Geo_Geometry) &&
                   DescribesResource(chunk, header);
        });
    }

    static std::vector<CMChunkMaterialInfo> LoadMaterials(const PKPackage& pkg, const CMChunkResourceHeader& header)
    {
        std::vector<CMChunkMaterialInfo> materials;
        const auto collect = [&](const CMChunk* resource) {
            if (!resource)
                return;
            resource->ForEachDescendant([&](const CMChunk& chunk) {
                if (chunk.GetMaskedID() == Geo_MaterialInfo)
                    materials.push_back(CMChunkMaterialInfo::Parse(chunk));
            });
        };
        collect(FindResource(pkg, header));
        if (materials.empty())
        {
            const auto* post = pkg.FindRootAtOffset(header.GetDataOffset());
            if (post && DescribesResource(*post, header))
                collect(post);
        }
        return materials;
    }

    static uint32_t BlockChecksum(const CMChunk& postLoad)
    {
        if (postLoad.GetMaskedID() == GenSub_ResourceHeader)
            return 0;
        if (!postLoad.GetHasChildren())
            return BUCRC().GenerateRaw(postLoad.data.data(), postLoad.data.size());
        uint32_t sum = 0;
        for (const CMChunk& child : postLoad.children)
            sum += BlockChecksum(child);
        return sum;
    }

    // One mesh index range as it was before HideMaterial collapsed it.
    struct IndexRange
    {
        uint32_t lodIndex = 0;
        uint32_t firstIndex = 0;
        std::vector<uint8_t> original;
    };

    struct HiddenMaterial
    {
        uint32_t material = 0;
        uint32_t postLoadCRC = 0;
        std::vector<IndexRange> ranges;
    };

    static HiddenMaterial HideMaterial(PKPackage& pkg, const CMChunkResourceHeader& header, uint32_t material)
    {
        EditTarget target = FindEditTarget(pkg, header);
        const std::vector<MeshSlot> slots = MaterialMeshes(target, material);
        if (slots.empty())
            throw std::runtime_error("RZGeometry: no mesh of " + header.GetName() + " uses material " +
                                     std::to_string(material));
        HiddenMaterial hidden;
        hidden.material = material;
        hidden.postLoadCRC = CMChunkResourceHeader(*target.libraryHeader).GetPostLoadDataCRC();
        for (const MeshSlot& slot : slots)
        {
            const auto [begin, end] = IndexBytes(*slot.indices, slot.descriptor);
            hidden.ranges.push_back({slot.lodIndex, slot.descriptor.indexOffset,
                                     std::vector<uint8_t>(slot.indices->data.begin() + std::ptrdiff_t(begin),
                                                          slot.indices->data.begin() + std::ptrdiff_t(end))});
            std::fill(slot.indices->data.begin() + std::ptrdiff_t(begin),
                      slot.indices->data.begin() + std::ptrdiff_t(end), uint8_t(0));
        }
        if (HasPostLoadCRC(target))
        {
            uint32_t crc = 0;
            for (const CMChunk* indices : target.indexLists)
                crc = BUCRC().GenerateRaw(indices->data.data(), indices->data.size()) ^ (crc << 1 | crc >> 31);
            SetPostLoadCRC(target, crc == hidden.postLoadCRC ? crc ^ 1 : crc);
        }
        return hidden;
    }

    // Puts back the index ranges and post-load CRC that HideMaterial replaced.
    static void UnhideMaterial(PKPackage& pkg, const CMChunkResourceHeader& header, const HiddenMaterial& hidden)
    {
        EditTarget target = FindEditTarget(pkg, header);
        const std::vector<MeshSlot> slots = MaterialMeshes(target, hidden.material);
        if (slots.size() != hidden.ranges.size())
            throw std::runtime_error("RZGeometry: the meshes of " + header.GetName() + " changed since they were hidden");
        for (size_t i = 0; i < slots.size(); ++i)
        {
            const MeshSlot& slot = slots[i];
            const IndexRange& range = hidden.ranges[i];
            const auto [begin, end] = IndexBytes(*slot.indices, slot.descriptor);
            if (range.lodIndex != slot.lodIndex || range.firstIndex != slot.descriptor.indexOffset ||
                range.original.size() != end - begin)
                throw std::runtime_error("RZGeometry: the meshes of " + header.GetName() + " changed since they were hidden");
        }
        for (size_t i = 0; i < slots.size(); ++i)
            std::copy(hidden.ranges[i].original.begin(), hidden.ranges[i].original.end(),
                      slots[i].indices->data.begin() + std::ptrdiff_t(IndexBytes(*slots[i].indices, slots[i].descriptor).first));
        if (HasPostLoadCRC(target))
            SetPostLoadCRC(target, hidden.postLoadCRC);
    }

    template <typename WriteFn>
    static void EditHighestDetailLod(PKPackage& pkg, const CMChunkResourceHeader& header, WriteFn&& write)
    {
        EditTarget target = FindEditTarget(pkg, header);
        CMChunk& descriptors = *target.lods.front().first;
        CMChunk& buffers = *target.lods.front().second;
        CMChunk* vertexList = buffers.FindChild(GenSub_VertexList);
        CMChunk* indexList = buffers.FindChild(GenSub_IndexList);
        if (!vertexList || !indexList)
            throw std::runtime_error("RZGeometry: LOD is missing vertex or index lists for " + header.GetName());
        std::vector<CMChunk*> meshChunks;
        for (CMChunk& child : descriptors.children)
            if (child.GetMaskedID() == Geo_GeomMesh)
                meshChunks.push_back(&child);
        if (meshChunks.empty())
            throw std::runtime_error("RZGeometry: LOD has no mesh descriptors for " + header.GetName());
        write(descriptors, *vertexList, *indexList, meshChunks);
        for (size_t lod = 1; lod < target.lods.size(); ++lod)
        {
            auto* indices = target.lods[lod].second->FindChild(GenSub_IndexList);
            if (indices)
                std::fill(indices->data.begin(), indices->data.end(), uint8_t(0));
        }
        if (HasPostLoadCRC(target))
        {
            uint32_t crc = 0;
            for (const CMChunk* indices : target.indexLists)
                if (indices)
                    crc = BUCRC().GenerateRaw(indices->data.data(), indices->data.size()) ^ (crc << 1 | crc >> 31);
            SetPostLoadCRC(target, crc);
        }
    }

private:
    friend class RZEnvironment;
    friend class RZGeometrySkin;
    using VertexElement = CMChunkMaterialInfo::VertexElement;

    struct MeshDescriptor
    {
        uint32_t material = 0;
        uint32_t vertexOffset = 0;
        uint32_t stride = 0;
        uint32_t vertexFormat = 0;
        uint32_t vertexCount = 0;
        uint32_t indexOffset = 0;
        uint32_t indexCount = 0;

        static MeshDescriptor Parse(const CMChunk& chunk)
        {
            if (chunk.data.size() < PKZFormat::kMeshDescriptorSize)
                throw std::runtime_error("RZGeometry: invalid mesh descriptor");
            size_t fieldOffset = 0;
            MeshDescriptor descriptor;
            descriptor.material = chunk.Read<uint32_t>(fieldOffset);
            descriptor.vertexOffset = chunk.Read<uint32_t>(fieldOffset);
            descriptor.stride = chunk.Read<uint32_t>(fieldOffset);
            descriptor.vertexFormat = chunk.Read<uint32_t>(fieldOffset);
            descriptor.vertexCount = chunk.Read<uint32_t>(fieldOffset);
            descriptor.indexOffset = chunk.Read<uint32_t>(fieldOffset);
            descriptor.indexCount = chunk.Read<uint32_t>(fieldOffset);
            if (PKZFormat::HasMeshMaterialList(chunk.version, chunk.isLittleEndian))
            {
                const uint32_t materialCount = descriptor.material;
                if (!materialCount || materialCount > chunk.data.size() - PKZFormat::kMeshDescriptorSize)
                    throw std::runtime_error("RZGeometry: invalid mesh material list");
                descriptor.material = chunk.data[PKZFormat::kMeshDescriptorSize];
            }
            if (!descriptor.vertexCount || !descriptor.indexCount || !descriptor.stride)
                throw std::runtime_error("RZGeometry: invalid mesh descriptor");
            return descriptor;
        }
    };

    struct Lod
    {
        const CMChunk* descriptors = nullptr;
        const CMChunk* vertices = nullptr;
        const CMChunk* indices = nullptr;
        const CMChunk* morphs = nullptr;
        bool inlined = false;
    };

    struct EditTarget
    {
        CMChunk* libraryHeader = nullptr;
        CMChunk* postHeader = nullptr;
        std::vector<std::pair<CMChunk*, CMChunk*>> lods; // descriptors, buffers
        std::vector<CMChunk*> indexLists;
    };

    struct MeshSlot
    {
        CMChunk* indices = nullptr;
        uint32_t lodIndex = 0;
        MeshDescriptor descriptor;
    };

    static EditTarget FindEditTarget(PKPackage& pkg, const CMChunkResourceHeader& header)
    {
        EditTarget target;
        CMChunk* resource = const_cast<CMChunk*>(FindResource(pkg, header));
        CMChunk* geometry = resource ? resource->FindChild(Geo_Geometry) : nullptr;
        if (geometry && geometry->FindChild(Geo_GeomLOD))
        {
            CMChunk* post = pkg.FindRootAtOffset(header.GetDataOffset());
            if (!post || post->GetMaskedID() != Gen_PostLoadData)
                throw std::runtime_error("RZGeometry: no Gen_PostLoadData at the data offset of " + header.GetName());
            target.postHeader = post->FindChild(GenSub_ResourceHeader);
            if (!target.postHeader || !MatchesBuffers(CMChunkResourceHeader(*target.postHeader), header))
                throw std::runtime_error("RZGeometry: the post-load header does not match " + header.GetName());
            target.libraryHeader = resource->FindChild(GenSub_ResourceHeader);
            for (CMChunk& descriptors : geometry->children)
            {
                if (descriptors.GetMaskedID() != Geo_GeomLOD || !descriptors.FindChild(Geo_GeomMesh))
                    continue;
                CMChunk* buffers = nullptr;
                for (CMChunk& candidate : post->children)
                    if (candidate.GetMaskedID() == Geo_GeomLOD && candidate.FindChild(GenSub_IndexList) &&
                        LodIndex(candidate) == LodIndex(descriptors))
                    {
                        if (buffers)
                            throw std::runtime_error("RZGeometry: duplicate LOD buffers in " + header.GetName());
                        buffers = &candidate;
                    }
                if (!buffers)
                    throw std::runtime_error("RZGeometry: index buffers are missing for LOD " +
                                             std::to_string(LodIndex(descriptors)));
                target.lods.push_back({&descriptors, buffers});
            }
        }
        else
        {
            CMChunk* source = const_cast<CMChunk*>(pkg.FindChunkIf(
                [&](const CMChunk& chunk) { return HasInlineBuffers(chunk) && DescribesResource(chunk, header); }));
            if (!source)
                throw std::runtime_error("RZGeometry: the geometry resource or its buffers are missing for " +
                                         header.GetName());
            target.libraryHeader = source->FindChild(GenSub_ResourceHeader);
            for (CMChunk& lod : source->children)
                if (lod.GetMaskedID() == Geo_GeomLOD && lod.FindChild(Geo_GeomMesh) && lod.FindChild(GenSub_IndexList))
                    target.lods.push_back({&lod, &lod});
        }
        if (!target.libraryHeader || target.lods.empty())
            throw std::runtime_error("RZGeometry: no editable mesh descriptors in " + header.GetName());
        for (const auto& lod : target.lods)
            target.indexLists.push_back(lod.second->FindChild(GenSub_IndexList));
        return target;
    }

    static std::vector<MeshSlot> MaterialMeshes(const EditTarget& target, uint32_t material)
    {
        std::vector<MeshSlot> slots;
        for (size_t i = 0; i < target.lods.size(); ++i)
        {
            CMChunk& descriptors = *target.lods[i].first;
            const uint32_t lodIndex = target.lods[i].first == target.lods[i].second ? 0 : LodIndex(descriptors);
            for (const CMChunk& chunk : descriptors.children)
            {
                if (chunk.GetMaskedID() != Geo_GeomMesh)
                    continue;
                const MeshDescriptor descriptor = MeshDescriptor::Parse(chunk);
                if (descriptor.material == material)
                {
                    IndexBytes(*target.indexLists[i], descriptor);
                    slots.push_back({target.indexLists[i], lodIndex, descriptor});
                }
            }
        }
        return slots;
    }

    static std::pair<size_t, size_t> IndexBytes(const CMChunk& indices, const MeshDescriptor& descriptor)
    {
        const size_t begin = size_t(descriptor.indexOffset) * 2;
        const size_t end = begin + size_t(descriptor.indexCount) * 2;
        if (end > indices.data.size())
            throw std::runtime_error("RZGeometry: a mesh index range runs past its index buffer");
        return {begin, end};
    }

    // SD PC v3 headers without a post-load CRC keep 0, as textures do.
    static bool HasPostLoadCRC(const EditTarget& target)
    {
        const CMChunkResourceHeader header(*target.libraryHeader);
        return !(header.isLittleEndian && header.version <= 3 && header.GetPostLoadDataCRC() == 0);
    }

    static void SetPostLoadCRC(const EditTarget& target, uint32_t crc)
    {
        CMChunkResourceHeader::SetPostLoadDataCRC(*target.libraryHeader, crc);
        if (target.postHeader && target.postHeader != target.libraryHeader)
            CMChunkResourceHeader::SetPostLoadDataCRC(*target.postHeader, crc);
    }

    struct Layout
    {
        int position = 0;
        int normal = -1;
        int uv = -1;
        uint32_t normalType = VertexElement::kFormat_10_11_11;
        uint32_t uvType = VertexElement::kFormat_16_16 | VertexElement::kSigned | VertexElement::kInteger;
    };

    static bool DescribesResource(const CMChunk& chunk, const CMChunkResourceHeader& header)
    {
        const CMChunk* h = chunk.FindChild(GenSub_ResourceHeader);
        if (!h)
            return false;
        const CMChunkResourceHeader candidate(*h);
        return candidate.GetResourceType() == kCMResourceType_Geometry && candidate.IsSameResource(header);
    }

    static bool MatchesBuffers(const CMChunkResourceHeader& candidate, const CMChunkResourceHeader& header)
    {
        if (candidate.GetResourceType() != kCMResourceType_Geometry)
            return false;
        if (candidate.GetCRC() == header.GetCRC())
            return true;
        // Some SD packs keep an older buffer CRC.
        return candidate.isLittleEndian && candidate.version == 3 && header.version == 3 &&
               candidate.GetName() == header.GetName() && candidate.GetLanguageMask() == header.GetLanguageMask() &&
               candidate.GetQualityLevel() == header.GetQualityLevel();
    }

    static bool HasInlineBuffers(const CMChunk& chunk)
    {
        for (const CMChunk& lod : chunk.children)
            if (lod.GetMaskedID() == Geo_GeomLOD && lod.FindChild(GenSub_VertexList) && lod.FindChild(GenSub_IndexList) &&
                lod.FindChild(Geo_GeomMesh))
                return true;
        return false;
    }

    static uint32_t LodIndex(const CMChunk& lod)
    {
        const CMChunk* info = lod.FindChild(Geo_GeomLODInfo);
        if (!info || info->data.size() < 16)
            throw std::runtime_error("RZGeometry: missing Geo_GeomLODInfo");
        size_t at = 12;
        return info->Read<uint32_t>(at);
    }

    static Lod SelectLod(const PKPackage& pkg, const CMChunkResourceHeader& header, bool requireIndices = true)
    {
        const CMChunk* source = nullptr;
        const CMChunk* post = nullptr;
        const CMChunk* resource = FindResource(pkg, header);
        const CMChunk* geometry = resource ? resource->FindChild(Geo_Geometry) : nullptr;
        if (geometry && geometry->FindChild(Geo_GeomLOD))
        {
            source = geometry;
            post = pkg.FindRootAtOffset(header.GetDataOffset());
            if (!post || post->GetMaskedID() != Gen_PostLoadData)
                throw std::runtime_error("RZGeometry: no Gen_PostLoadData at the data offset of " + header.GetName());
            const CMChunk* postHeader = post->FindChild(GenSub_ResourceHeader);
            if (!postHeader || !MatchesBuffers(CMChunkResourceHeader(*postHeader), header))
                throw std::runtime_error("RZGeometry: the post-load header does not match " + header.GetName());
        }
        else
        {
            source = post = pkg.FindChunkIf(
                [&](const CMChunk& chunk) { return HasInlineBuffers(chunk) && DescribesResource(chunk, header); });
            if (!source)
            {
                post = pkg.FindRootAtOffset(header.GetDataOffset());
                if (post && DescribesResource(*post, header))
                    source = post;
            }
        }
        if (!source)
            throw std::runtime_error("RZGeometry: the geometry resource or its buffers are missing for " + header.GetName());

        Lod lod;
        lod.inlined = source == post && HasInlineBuffers(*source);
        uint32_t level = std::numeric_limits<uint32_t>::max();
        for (const CMChunk& candidate : source->children)
        {
            if (candidate.GetMaskedID() != Geo_GeomLOD || !candidate.FindChild(Geo_GeomMesh))
                continue;
            const uint32_t index = lod.inlined ? 0 : LodIndex(candidate);
            if (index < level)
            {
                level = index;
                lod.descriptors = &candidate;
            }
        }
        if (!lod.descriptors)
            throw std::runtime_error("RZGeometry: no Geo_GeomMesh descriptors in " + header.GetName());

        const CMChunk* buffers = nullptr;
        for (const CMChunk& candidate : post->children)
        {
            if (candidate.GetMaskedID() != Geo_GeomLOD || !candidate.FindChild(GenSub_VertexList) ||
                (!lod.inlined && LodIndex(candidate) != level))
                continue;
            if (buffers)
                throw std::runtime_error("RZGeometry: duplicate LOD buffers in " + header.GetName());
            buffers = &candidate;
        }
        lod.vertices = buffers ? buffers->FindChild(GenSub_VertexList) : nullptr;
        lod.indices = buffers ? buffers->FindChild(GenSub_IndexList) : nullptr;
        lod.morphs = buffers ? buffers->FindChild(Geo_Morph) : nullptr;
        if (!lod.vertices || (requireIndices && !lod.indices))
            throw std::runtime_error("RZGeometry: vertex or index buffers are missing for LOD " + std::to_string(level));
        return lod;
    }

    static Layout LegacyLayout(uint32_t vertexFormat)
    {
        Layout layout;
        int offset = 12;
        if (vertexFormat & 0x0002)
        {
            layout.normal = offset;
            offset += 4;
        }
        for (uint32_t flag : { 0x0004u, 0x0008u, 0x0010u })
            if (vertexFormat & flag)
                offset += 4;
        if ((vertexFormat >> 5) & 15)
            layout.uv = offset;
        return layout;
    }

    static Layout DeclaredLayout(const CMChunkMaterialInfo& material, const MeshDescriptor& descriptor)
    {
        if (material.source && !material.source->isLittleEndian &&
            (material.source->version == PKZFormat::TASM::Xbox360::kMaterialLayout.chunkVersion ||
             material.source->version == PKZFormat::TASM2::Xbox360::kMaterialLayout.chunkVersion))
        {
            auto layout = LegacyLayout(descriptor.vertexFormat);
            if (material.source->version == PKZFormat::TASM2::Xbox360::kMaterialLayout.chunkVersion &&
                (descriptor.vertexFormat & PKZFormat::TASM2::Xbox360::kPackedVertexUVs))
                layout.uvType = VertexElement::kFormat_16_16_FLOAT;
            return layout;
        }
        const auto pc = material.source && material.source->isLittleEndian
                            ? CMChunkMaterialInfo::PCDeclaration(descriptor.vertexFormat, material.source->version != 41)
                            : CMChunkMaterialInfo::VertexDeclaration{};
        const CMChunkMaterialInfo::VertexDeclaration* declaration =
            pc.elements.empty() ? material.FindDeclaration(descriptor.vertexFormat) : &pc;
        if (!declaration)
            throw std::runtime_error("RZGeometry: no matching vertex declaration for " + material.name);

        Layout layout;
        bool hasPosition = false;
        for (const VertexElement& element : declaration->elements)
        {
            if (element.stream != 0)
                continue;
            if (element.offset > descriptor.stride || element.Size() > descriptor.stride - element.offset)
                throw std::runtime_error("RZGeometry: a vertex declaration exceeds the mesh stride");
            if (element.usage == VertexElement::kUsagePosition && element.index == 0)
            {
                if (element.GetFormat() != VertexElement::kFormat_32_32_32_FLOAT)
                    throw std::runtime_error("RZGeometry: unsupported packed position format");
                layout.position = element.offset;
                hasPosition = true;
            }
            if (element.usage == VertexElement::kUsageNormal && element.index == 0)
            {
                layout.normal = element.offset;
                layout.normalType = element.type;
            }
            if (element.usage == VertexElement::kUsageTexCoord && element.index == material.uvSet)
            {
                layout.uv = element.offset;
                layout.uvType = element.type;
            }
        }
        if (!hasPosition)
            throw std::runtime_error("RZGeometry: the vertex declaration has no base position");
        return layout;
    }

    static float UnpackSigned(uint32_t bits, int width, float scale)
    {
        const int value = static_cast<int>(bits);
        const int half = 1 << (width - 1);
        return float(value >= half ? value - (half << 1) : value) / scale;
    }

    static Mesh DecodeMesh(const CMChunk& vertexList, const CMChunk& indexList, const MeshDescriptor& descriptor,
                           const std::vector<CMChunkMaterialInfo>& materials)
    {
        Mesh mesh;
        mesh.material = descriptor.material;
        const uint32_t stride = descriptor.stride;
        if (stride < 12 || descriptor.vertexCount < 3 || descriptor.indexCount < 3)
            return mesh;
        if (descriptor.vertexCount > kMaxMeshVertices || descriptor.indexCount > kMaxMeshIndices)
            throw std::runtime_error("RZGeometry: a mesh exceeds 1M vertices or 6M indices");
        if (descriptor.vertexOffset + size_t(descriptor.vertexCount) * stride > vertexList.data.size())
            return mesh;
        if ((size_t(descriptor.indexOffset) + descriptor.indexCount) * 2 > indexList.data.size())
            return mesh;

        const Layout layout = descriptor.material < materials.size()
                                  ? DeclaredLayout(materials[descriptor.material], descriptor)
                                  : LegacyLayout(descriptor.vertexFormat);
        if (!DecodeVertices(vertexList, descriptor, layout, mesh))
            return mesh;
        mesh.indices = DecodeIndices(indexList, descriptor);
        return mesh;
    }

    static bool DecodeVertices(const CMChunk& vertexList, const MeshDescriptor& descriptor, const Layout& layout, Mesh& mesh)
    {
        const auto readFloat = [&](size_t at) { return vertexList.Read<float>(at); };
        const auto readU16 = [&](size_t at) { return vertexList.Read<uint16_t>(at); };
        const auto readU32 = [&](size_t at) { return vertexList.Read<uint32_t>(at); };

        const uint32_t uvFormat = layout.uvType & VertexElement::kFormatMask;
        const uint32_t normalFormat = layout.normalType & VertexElement::kFormatMask;
        const bool uvSigned = (layout.uvType & VertexElement::kSigned) != 0;
        const bool uvInteger = (layout.uvType & VertexElement::kInteger) != 0;
        mesh.hasUV = layout.uv >= 0;
        mesh.integerUV = uvFormat == VertexElement::kFormat_16_16 && uvInteger;
        mesh.positions.reserve(size_t(descriptor.vertexCount) * 3);
        mesh.normals.reserve(size_t(descriptor.vertexCount) * 3);
        mesh.texcoords.reserve(size_t(descriptor.vertexCount) * 2);

        bool finite = true;
        for (uint32_t v = 0; v < descriptor.vertexCount; ++v)
        {
            const size_t vertex = descriptor.vertexOffset + size_t(v) * descriptor.stride;
            const size_t position = vertex + size_t(layout.position);
            const float x = readFloat(position), y = readFloat(position + 4), z = readFloat(position + 8);
            finite = finite && IsPlausiblePosition(x, y, z);
            mesh.positions.insert(mesh.positions.end(), { x, y, z });

            float u = 0.0f, t = 0.0f;
            if (mesh.hasUV)
            {
                const size_t uv = vertex + size_t(layout.uv);
                if (uvFormat == VertexElement::kFormat_16_16)
                {
                    u = uvSigned ? float(int16_t(readU16(uv))) : float(readU16(uv));
                    t = uvSigned ? float(int16_t(readU16(uv + 2))) : float(readU16(uv + 2));
                    if (!uvInteger)
                    {
                        const float divisor = uvSigned ? 32767.0f : 65535.0f;
                        u = std::max(-1.0f, u / divisor);
                        t = std::max(-1.0f, t / divisor);
                    }
                }
                else if (uvFormat == VertexElement::kFormat_32_32_FLOAT)
                {
                    u = readFloat(uv);
                    t = readFloat(uv + 4);
                }
                else if (uvFormat == VertexElement::kFormat_16_16_FLOAT)
                {
                    u = HalfFloat(readU16(uv));
                    t = HalfFloat(readU16(uv + 2));
                }
                else
                    throw std::runtime_error("RZGeometry: unsupported UV vertex format");
                if (!std::isfinite(u) || !std::isfinite(t))
                    throw std::runtime_error("RZGeometry: non-finite UV");
            }
            mesh.texcoords.insert(mesh.texcoords.end(), { u, t });

            float nx = 0.0f, ny = 1.0f, nz = 0.0f;
            if (layout.normal >= 0)
            {
                const size_t normal = vertex + size_t(layout.normal);
                if (normalFormat == VertexElement::kFormat_10_11_11)
                {
                    const uint32_t packed = readU32(normal);
                    nx = UnpackSigned(packed & 0x7FF, 11, 1024.0f);
                    ny = UnpackSigned((packed >> 11) & 0x7FF, 11, 1024.0f);
                    nz = UnpackSigned((packed >> 22) & 0x3FF, 10, 512.0f);
                }
                else if (normalFormat == VertexElement::kFormat_32_32_32_FLOAT)
                {
                    nx = readFloat(normal);
                    ny = readFloat(normal + 4);
                    nz = readFloat(normal + 8);
                }
                else
                    throw std::runtime_error("RZGeometry: unsupported normal vertex format");
                if (!std::isfinite(nx) || !std::isfinite(ny) || !std::isfinite(nz))
                    throw std::runtime_error("RZGeometry: non-finite normal");
            }
            mesh.normals.insert(mesh.normals.end(), { nx, ny, nz });
        }

        if (finite)
            return true;
        mesh.positions.clear();
        mesh.normals.clear();
        return false;
    }

    static bool IsPlausiblePosition(float x, float y, float z)
    {
        constexpr float kLimit = 1.0e5f;
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z) && std::fabs(x) < kLimit && std::fabs(y) < kLimit &&
               std::fabs(z) < kLimit;
    }

    static float HalfFloat(uint16_t value)
    {
        const int exponent = (value >> 10) & 31;
        const float mantissa = float(value & 1023);
        const float sign = (value & 0x8000) ? -1.f : 1.f;
        if (exponent == 0)
            return sign * std::ldexp(mantissa, -24);
        if (exponent == 31)
            return mantissa ? std::numeric_limits<float>::quiet_NaN() : sign * std::numeric_limits<float>::infinity();
        return sign * std::ldexp(mantissa + 1024, exponent - 25);
    }

    static std::vector<uint32_t> DecodeIndices(const CMChunk& indexList, const MeshDescriptor& descriptor)
    {
        constexpr uint16_t kRestart = 0xFFFF;
        constexpr uint16_t kPadding = 0xAAAA;
        const auto readIndex = [&](uint32_t i) {
            size_t at = (size_t(descriptor.indexOffset) + i) * 2;
            return indexList.Read<uint16_t>(at);
        };

        uint32_t count = descriptor.indexCount;
        while (count > 0 && descriptor.vertexCount <= kPadding && readIndex(count - 1) == kPadding)
            --count;
        if (count < 3)
            return {};

        std::vector<uint32_t> triangles;
        std::vector<uint16_t> strip;
        const auto flush = [&]() {
            for (size_t i = 0; i + 2 < strip.size(); ++i)
            {
                const uint16_t a = strip[i], b = strip[i + 1], c = strip[i + 2];
                if (a == b || b == c || a == c)
                    continue;
                if (i % 2 == 0)
                    triangles.insert(triangles.end(), { b, a, c });
                else
                    triangles.insert(triangles.end(), { a, b, c });
            }
            strip.clear();
        };
        for (uint32_t i = 0; i < count; ++i)
        {
            const uint16_t index = readIndex(i);
            if (index == kRestart)
            {
                flush();
                continue;
            }
            if (index >= descriptor.vertexCount)
                throw std::runtime_error("RZGeometry: a mesh index exceeds the vertex count");
            strip.push_back(index);
        }
        flush();
        return triangles;
    }
};
