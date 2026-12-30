#include "RZGeometrySkin.h"
#include "detail/AnimationReader.h"
#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
uint32_t U32(const CMChunk& c, size_t at)
{
    return c.Read<uint32_t>(at);
}

BUVector3 TransformDirection(const BUMatrix& m, const BUVector3& v)
{
    return BUVector3(m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z,
                     m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z,
                     m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z);
}

BUVector3 TransformPoint(const BUMatrix& m, const BUVector3& v)
{
    return TransformDirection(m, v) + BUVector3(m.m[3][0], m.m[3][1], m.m[3][2]);
}

BUMatrix NormalMatrix(const BUMatrix& m)
{
    const BUVector3 x(m.m[0][0], m.m[0][1], m.m[0][2]), y(m.m[1][0], m.m[1][1], m.m[1][2]),
        z(m.m[2][0], m.m[2][1], m.m[2][2]);
    const float determinant = x.Dot(y.Cross(z));
    if (std::abs(determinant) < 1e-10f)
        return m;
    const BUVector3 columns[] = {y.Cross(z) * (1 / determinant), z.Cross(x) * (1 / determinant),
                                 x.Cross(y) * (1 / determinant)};
    BUMatrix result;
    for (size_t i = 0; i < 3; ++i)
    {
        result.m[i][0] = columns[i].x;
        result.m[i][1] = columns[i].y;
        result.m[i][2] = columns[i].z;
    }
    return result;
}
} // namespace
RZGeometrySkin RZGeometrySkin::Load(const PKPackage& package, const CMChunkResourceHeader& header,
                                    const RZGeometry& geometry, bool loadMorphs)
{
    const auto lod = RZGeometry::SelectLod(package, header, false);
    const auto* descriptors = lod.descriptors;
    const auto* vertices = lod.vertices;
    const auto* post = package.FindRootAtOffset(header.GetDataOffset());
    const auto* boneTable = post ? post->FindChild(Geo_BoneToSkinningBoneTable) : nullptr;
    std::vector<uint32_t> morphCRCs;
    if (loadMorphs && lod.morphs && lod.morphs->HasWideLength() && !lod.morphs->isLittleEndian)
    {
        const auto* table = post ? post->FindChild(Geo_MorphCRC) : nullptr;
        if (!table || table->version != 1 || table->data.size() % 8 || table->data.size() / 8 > 255)
            throw std::runtime_error("Invalid geometry morph CRC table.");
        morphCRCs.resize(table->data.size() / 8);
        std::vector<bool> assigned(morphCRCs.size());
        pkzlib::animation_detail::Reader reader(table->data, false);
        for (size_t i = 0; i < morphCRCs.size(); ++i)
        {
            const uint32_t crc = reader.U32(), index = reader.U32();
            if (index >= morphCRCs.size() || assigned[index])
                throw std::runtime_error("Invalid geometry morph CRC mapping.");
            morphCRCs[index] = crc;
            assigned[index] = true;
        }
    }
    std::vector<uint32_t> skinToBone;
    if (boneTable)
    {
        if (boneTable->version != 1 || boneTable->data.size() < 2)
            throw std::runtime_error("Invalid skin bone table.");
        const auto& table = boneTable->data;
        if (table[0] > table.size() - 2)
            throw std::runtime_error("Truncated skin bone table.");
        skinToBone.resize(table[1], UINT32_MAX);
        for (uint32_t bone = 0; bone < table[0]; ++bone)
        {
            const uint8_t index = table[bone + 2];
            if (index == 255)
                continue;
            if (index >= skinToBone.size() || skinToBone[index] != UINT32_MAX)
                throw std::runtime_error("Invalid or duplicate skin bone mapping.");
            skinToBone[index] = bone;
        }
    }
    RZGeometrySkin result;
    size_t meshIndex = 0;
    for (const auto& meshChunk : descriptors->children)
    {
        if (meshChunk.GetMaskedID() != Geo_GeomMesh)
            continue;
        const bool xboxMeshWithMaterialList =
            PKZFormat::IsXboxMeshWithMaterialList(meshChunk.version, meshChunk.isLittleEndian);
        if ((meshChunk.version != PKZFormat::EOT::Xbox360::kMeshVersion &&
             meshChunk.version != PKZFormat::kMeshVersionWithMaterialList && !xboxMeshWithMaterialList) ||
            meshChunk.data.size() < PKZFormat::kMeshDescriptorSize || meshIndex >= geometry.meshes.size())
            throw std::runtime_error("Unsupported skin mesh descriptor.");
        const uint32_t materialIndex = geometry.meshes[meshIndex].material;
        const uint32_t vertexOffset = U32(meshChunk, 4);
        const uint32_t stride = U32(meshChunk, 8);
        const uint32_t vertexFormat = U32(meshChunk, 12);
        const uint32_t vertexCount = U32(meshChunk, 16);
        const uint32_t paletteSize = U32(meshChunk, 28);
        size_t paletteOffset = PKZFormat::kMeshDescriptorSize;
        if (PKZFormat::HasMeshMaterialList(meshChunk.version, meshChunk.isLittleEndian))
            paletteOffset += (size_t(U32(meshChunk, 0)) + 3) & ~size_t(3);
        if (paletteOffset > meshChunk.data.size())
            throw std::runtime_error("Truncated skin material list.");
        if (vertexCount != geometry.meshes[meshIndex].VertexCount() || materialIndex >= geometry.materials.size() ||
            !paletteSize || paletteSize > 256 || paletteSize > (meshChunk.data.size() - paletteOffset) / 4 || !stride ||
            vertexOffset > vertices->data.size() || vertexCount > (vertices->data.size() - vertexOffset) / stride)
            throw std::runtime_error("Skin vertex or palette data is invalid.");
        const auto* materialSource = geometry.materials[materialIndex].source;
        const bool pcVertices = materialSource && materialSource->isLittleEndian;
        const bool packedPCSkin = meshChunk.version == PKZFormat::kMeshVersionWithMaterialList;
        const auto pcDeclaration = pcVertices ? CMChunkMaterialInfo::BuildPCDeclaration(vertexFormat, packedPCSkin)
                                              : CMChunkMaterialInfo::VertexDeclaration{};
        const auto* declaration = pcVertices ? &pcDeclaration
                                             : geometry.materials[materialIndex].FindDeclaration(vertexFormat);
        const CMChunkMaterialInfo::VertexElement* indices = nullptr;
        const CMChunkMaterialInfo::VertexElement* weights = nullptr;
        if (declaration)
            for (const auto& element : declaration->elements)
                if (element.stream == 0 && element.index == 0)
                {
                    if (element.usage == CMChunkMaterialInfo::VertexElement::kUsageBlendIndices)
                        indices = &element;
                    if (element.usage == CMChunkMaterialInfo::VertexElement::kUsageBlendWeight)
                        weights = &element;
                }
        CMChunkMaterialInfo::VertexElement packedIndices, packedWeights;
        const uint32_t baseFormat = vertexFormat & 0xFFF;
        if (!indices && !weights && (vertexFormat & 0x1000) &&
            ((xboxMeshWithMaterialList && stride >= 20) ||
             (baseFormat == 0x603 && stride == 24) || (baseFormat == 0x627 && stride == 32)))
        {
            packedIndices.offset = uint16_t(stride - 8);
            packedWeights.offset = uint16_t(stride - 4);
            packedIndices.type = packedWeights.type = 6;
            indices = &packedIndices;
            weights = &packedWeights;
        }
        const bool rigid = (pcVertices || xboxMeshWithMaterialList) && !(vertexFormat & 0x1000) && paletteSize == 1;
        const bool floatWeights = weights &&
            weights->GetFormat() == CMChunkMaterialInfo::VertexElement::kFormat_32_32_32_32_FLOAT;
        if (!rigid && (!indices || !weights || indices->GetFormat() != 6 || (!floatWeights && weights->GetFormat() != 6) ||
            indices->offset > stride || 4 > stride - indices->offset || weights->offset > stride ||
            weights->Size() > stride - weights->offset))
            throw std::runtime_error("This mesh does not have supported skin indices and weights.");
        std::vector<uint32_t> palette;
        for (uint32_t paletteIndex = 0; paletteIndex < paletteSize; ++paletteIndex)
        {
            uint32_t bone = U32(meshChunk, paletteOffset + paletteIndex * sizeof(uint32_t));
            if (boneTable)
            {
                if (bone >= skinToBone.size() || skinToBone[bone] == UINT32_MAX)
                    throw std::runtime_error("Skin palette has no hierarchy bone mapping.");
                bone = skinToBone[bone];
            }
            if (bone >= RZHierarchy::kMaxBones)
                throw std::runtime_error("Skin palette bone exceeds the supported hierarchy size.");
            result.requiredBoneCount = std::max(result.requiredBoneCount, bone + 1);
            palette.push_back(bone);
        }
        std::vector<Influence> skin(vertexCount);
        for (uint32_t vertexIndex = 0; vertexIndex < vertexCount; ++vertexIndex)
        {
            if (rigid)
            {
                skin[vertexIndex].bones[0] = palette[0];
                skin[vertexIndex].weights[0] = 1;
                continue;
            }
            const size_t vertexStart = vertexOffset + size_t(vertexIndex) * stride;
            const uint32_t packedIndices = U32(*vertices, vertexStart + indices->offset);
            const uint32_t packedWeights = floatWeights ? 0 : U32(*vertices, vertexStart + weights->offset);
            float weightSum = 0;
            for (size_t influenceIndex = 0; influenceIndex < 4; ++influenceIndex)
            {
                const uint32_t index = (packedIndices >> (8 * influenceIndex)) & 255;
                size_t weightOffset = vertexStart + weights->offset + influenceIndex * 4;
                const float weight = floatWeights ? vertices->Read<float>(weightOffset)
                                                   : float((packedWeights >> (8 * influenceIndex)) & 255) / 255;
                if (!std::isfinite(weight) || weight < 0 || weight > 1.001f)
                    throw std::runtime_error("Invalid vertex skin weight.");
                if (!weight)
                    continue;
                if (index >= palette.size())
                    throw std::runtime_error("Vertex skin index is outside the bone palette.");
                skin[vertexIndex].bones[influenceIndex] = palette[index];
                skin[vertexIndex].weights[influenceIndex] = weight;
                weightSum += skin[vertexIndex].weights[influenceIndex];
            }
            if (weightSum < .001f)
                throw std::runtime_error("Skinned vertex has no bone weights.");
            for (float& w : skin[vertexIndex].weights)
                w /= weightSum;
        }
        if (!morphCRCs.empty())
        {
            const auto offset = U32(meshChunk, PKZFormat::TASM2::Xbox360::kMeshMorphTableOffset);
            result.morphTargets.push_back(LoadMorphs(*lod.morphs, offset, vertexCount, morphCRCs));
        }
        result.meshes.push_back(std::move(skin));
        ++meshIndex;
    }
    if (result.meshes.size() != geometry.meshes.size())
        throw std::runtime_error("Skin mesh count mismatch.");
    return result;
}

std::vector<RZGeometrySkin::MorphTarget> RZGeometrySkin::LoadMorphs(const CMChunk& chunk, size_t tableOffset,
                                                                 size_t vertexCount, const std::vector<uint32_t>& crcs)
{
    std::vector<MorphTarget> result;
    if (tableOffset == UINT32_MAX)
        return result;
    if (chunk.version != 4)
        throw std::runtime_error("Unsupported geometry morph data.");
    pkzlib::animation_detail::Reader table(chunk.data, false);
    table.at = tableOffset;
    table.Require(crcs.size() * 4);
    for (uint32_t crc : crcs)
    {
        const uint32_t offset = table.U32();
        if (offset == UINT32_MAX)
            continue;
        pkzlib::animation_detail::Reader data(chunk.data, false);
        data.at = offset;
        MorphTarget target{crc, {}};
        for (uint32_t start = data.U32(); start != UINT32_MAX; start = data.U32())
        {
            const uint32_t count = data.U32();
            if (start > vertexCount || !count || count > vertexCount - start || count > (data.limit - data.at) / 12)
                throw std::runtime_error("Geometry morph run exceeds its mesh.");
            MorphRun run{start, {}};
            run.deltas.reserve(count);
            for (uint32_t i = 0; i < count; ++i)
                run.deltas.push_back({data.F32(), data.F32(), data.F32()});
            target.runs.push_back(std::move(run));
        }
        result.push_back(std::move(target));
    }
    return result;
}

void RZGeometrySkin::Validate(const RZHierarchy& skeleton) const
{
    if (requiredBoneCount > skeleton.bones.size())
        throw std::runtime_error("Skin palette references a missing skeleton bone.");
}

void RZGeometrySkin::Apply(const RZHierarchy& skeleton, const std::vector<BUMatrix>& world,
                           const RZGeometry& original, RZGeometry& output, const RZMorphWeights& morphWeights) const
{
    if (world.size() != skeleton.bones.size() || meshes.size() != original.meshes.size() ||
        meshes.size() != output.meshes.size())
        throw std::runtime_error("Skin pose does not match the mesh.");
    std::vector<BUMatrix> matrices, normals;
    for (size_t i = 0; i < world.size(); ++i)
    {
        matrices.push_back(world[i] * skeleton.bones[i].inverseBind);
        normals.push_back(NormalMatrix(matrices.back()));
    }
    for (size_t m = 0; m < meshes.size(); ++m)
    {
        const auto& source = original.meshes[m];
        auto& target = output.meshes[m];
        if (meshes[m].size() != source.VertexCount() || source.normals.size() != source.positions.size() ||
            target.positions.size() != source.positions.size() ||
            target.normals.size() != source.normals.size())
            throw std::runtime_error("Skin vertex count mismatch.");
        std::vector<BUVector3> offsets;
        if (!morphWeights.empty() && !morphTargets.empty())
            for (const auto& morph : morphTargets[m])
            {
                const auto weight = std::find_if(morphWeights.begin(), morphWeights.end(),
                    [&](const auto& entry) { return entry.first == morph.crc; });
                if (weight == morphWeights.end())
                    continue;
                if (offsets.empty())
                    offsets.resize(source.VertexCount(), {0, 0, 0});
                for (const auto& run : morph.runs)
                    for (size_t i = 0; i < run.deltas.size(); ++i)
                        offsets[run.start + i] += run.deltas[i] * weight->second;
            }
        for (size_t v = 0; v < meshes[m].size(); ++v)
        {
            BUVector3 point(source.positions[v * 3], source.positions[v * 3 + 1], source.positions[v * 3 + 2]);
            if (!offsets.empty())
                point += offsets[v];
            const BUVector3 normal(source.normals[v * 3], source.normals[v * 3 + 1],
                                   source.normals[v * 3 + 2]);
            BUVector3 p(0, 0, 0), n(0, 0, 0);
            for (size_t i = 0; i < 4; ++i)
                if (meshes[m][v].weights[i] > 0)
                {
                    const auto& matrix = matrices.at(meshes[m][v].bones[i]);
                    p = p + TransformPoint(matrix, point) * meshes[m][v].weights[i];
                    n = n + TransformDirection(normals.at(meshes[m][v].bones[i]), normal) *
                                meshes[m][v].weights[i];
                }
            if (n.Length() > 1e-8f)
                n.Normalize();
            target.positions[v * 3] = p.x;
            target.positions[v * 3 + 1] = p.y;
            target.positions[v * 3 + 2] = p.z;
            target.normals[v * 3] = n.x;
            target.normals[v * 3 + 1] = n.y;
            target.normals[v * 3 + 2] = n.z;
        }
    }
}
