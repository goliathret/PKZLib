#include "RZEnvironment.h"
#include "../Formats/TASM/PC.h"
#include <unordered_map>

namespace
{
    using PCWorld = PKZFormat::TASM::PC::WorldLayout;

    uint32_t Word(const CMChunk& chunk, size_t offset)
    {
        return chunk.Read<uint32_t>(offset);
    }

    uint16_t Short(const CMChunk& chunk, size_t offset)
    {
        return chunk.Read<uint16_t>(offset);
    }

    std::vector<const CMChunk*> Buffers(const CMChunk& render, CMChunkTypes arrayID, CMChunkTypes dataID)
    {
        const auto* array = render.FindChild(arrayID);
        return array ? array->FindChildren(dataID) : std::vector<const CMChunk*>{};
    }

    RZEnvironment::Primitive ReadPCPrimitive(const CMChunk& chunk, size_t offset, size_t buffers)
    {
        RZEnvironment::Primitive primitive;
        primitive.indexCount = Word(chunk, offset);
        primitive.vertexCount = Word(chunk, offset + 4);
        primitive.material = Short(chunk, offset + 8);
        primitive.stride = chunk.data[offset + 10];
        primitive.vertexFormat = Word(chunk, offset + 12);
        primitive.vertexOffset = Word(chunk, offset + 16);
        primitive.indexOffset = Word(chunk, offset + 20);
        primitive.vertexBuffer = Short(chunk, offset + buffers);
        primitive.indexBuffer = Short(chunk, offset + buffers + 2);
        return primitive;
    }
} // namespace

RZEnvironment RZEnvironment::Load(const PKPackage& package, const CMChunkResourceHeader& header)
{
    if (!IsEnvironment(header))
        throw std::runtime_error("RZEnvironment: expected an environment");
    const auto* resource = package.FindChunkIf([&](const CMChunk& chunk) {
        if (chunk.GetMaskedID() != GenSub_Resource || !chunk.FindChild(Env_Render))
            return false;
        const auto* candidate = chunk.FindChild(GenSub_ResourceHeader);
        return candidate && CMChunkResourceHeader(*candidate).IsSameResource(header);
    });
    const auto* render = resource ? resource->FindChild(Env_Render) : nullptr;
    if (!render)
        throw std::runtime_error("RZEnvironment: render data is missing for " + header.GetName());

    RZEnvironment environment;
    environment.name = header.GetName();
    environment.vertexBuffers = Buffers(*render, GenSub_VertexBufferArray, GenSub_VertexList);
    environment.indexBuffers = Buffers(*render, GenSub_IndexBufferArray, GenSub_IndexList);
    if (const auto* list = render->FindChild(RenderOctree_MaterialList))
        list->ForEachDescendant([&](const CMChunk& chunk) {
            if (chunk.GetMaskedID() == Geo_MaterialInfo)
                environment.materials.push_back(CMChunkMaterialInfo::Parse(chunk));
        });
    environment.parts.push_back({"World geometry", {}});
    if (const auto* world = render->FindChild(RenderOctree_Prims))
        environment.ReadWorld(*world);
    if (const auto* objects = render->FindChild(RenderOctree_Obj))
        environment.ReadObjects(*objects);
    if (const auto* instances = render->FindChild(RenderOctree_Instances))
        if (instances->version == (instances->isLittleEndian ? PCWorld::kInstanceVersion : 6) && instances->data.size() % 140 == 0)
            environment.instanceCount = instances->data.size() / 140;
    return environment;
}

void RZEnvironment::ReadWorld(const CMChunk& chunk)
{
    using namespace PKZFormat;
    const bool usesExtendedPrimitives = chunk.version == TASM2::Xbox360::kWorldPrimitiveVersion;
    const bool little = chunk.isLittleEndian;
    const size_t recordSize = little                   ? PCWorld::kPrimitiveSize
                              : usesExtendedPrimitives ? TASM2::Xbox360::kWorldPrimitiveSize
                                                       : EOT::Xbox360::kWorldPrimitiveSize;
    if ((little ? chunk.version != PCWorld::kPrimitiveVersion
                : !usesExtendedPrimitives && chunk.version != EOT::Xbox360::kWorldPrimitiveVersion) ||
        chunk.data.size() % recordSize)
        throw std::runtime_error("RZEnvironment: unsupported world primitive table version/layout");
    std::unordered_map<uint64_t, size_t> groups;
    for (size_t offset = 0; offset < chunk.data.size(); offset += recordSize)
    {
        if (!Word(chunk, offset + (little ? 24 : 28)))
            continue;
        Primitive primitive;
        if (little)
            primitive = ReadPCPrimitive(chunk, offset + 24, 32);
        else
        {
            primitive.material = Word(chunk, offset + 24);
            primitive.indexCount = Word(chunk, offset + 28);
            primitive.stride = chunk.data[offset + 32];
            primitive.vertexCount = Short(chunk, offset + 34);
            primitive.vertexFormat = Word(chunk, offset + 36);
            primitive.vertexOffset = Word(chunk, offset + 40);
            primitive.indexOffset = Word(chunk, offset + 44);
            primitive.vertexBuffer = Word(chunk, offset + 56);
            primitive.indexBuffer = Word(chunk, offset + 60);
        }
        Validate(primitive);
        parts[0].primitives.push_back(primitive);
        const auto& material = materials[primitive.material];
        const uint64_t key =
            material.textureCRC ? material.textureCRC : (uint64_t(1) << 32) + primitive.material;
        auto group = groups.find(key);
        if (group == groups.end())
        {
            group = groups.emplace(key, parts.size()).first;
            parts.push_back({"Baked - " + material.name, {}});
        }
        parts[group->second].primitives.push_back(primitive);
    }
}

void RZEnvironment::ReadObjects(const CMChunk& chunk)
{
    constexpr size_t kObjectHeaderSize = 44;
    const bool little = chunk.isLittleEndian;
    const size_t lodHeaderSize = little ? PCWorld::kObjectLodSize : 16;
    constexpr size_t kLodCountOffset = 20;
    constexpr size_t kMeshCountOffset = 4;
    const size_t meshRecordSize = little ? PCWorld::kObjectMeshSize : 44;
    if (chunk.version != (little ? PCWorld::kObjectVersion : 13))
        throw std::runtime_error("RZEnvironment: unsupported object table version " +
                                 std::to_string(chunk.version));
    size_t objectOffset = 0;
    size_t objectIndex = 0;
    while (objectOffset < chunk.data.size())
    {
        const size_t remaining = chunk.data.size() - objectOffset;
        if (remaining < kObjectHeaderSize || objectOffset > UINT32_MAX)
            throw std::runtime_error("RZEnvironment: truncated object header");
        const uint16_t lodCount = Short(chunk, objectOffset + kLodCountOffset);
        const size_t headerSize = kObjectHeaderSize + lodCount * lodHeaderSize;
        if (!lodCount || headerSize > remaining)
            throw std::runtime_error("RZEnvironment: truncated object LOD headers");
        const size_t firstMeshCountOffset = objectOffset + kObjectHeaderSize + kMeshCountOffset;
        const uint16_t primaryMeshCount = Short(chunk, firstMeshCountOffset);
        size_t totalMeshCount = primaryMeshCount;
        for (uint16_t lodIndex = 1; lodIndex < lodCount; ++lodIndex)
            totalMeshCount += Short(chunk, firstMeshCountOffset + lodIndex * lodHeaderSize);
        if (totalMeshCount > (remaining - headerSize) / meshRecordSize)
            throw std::runtime_error("RZEnvironment: truncated object meshes");
        Part part;
        part.name = "Object " + std::to_string(objectIndex++);
        part.localSpace = true;
        part.objectOffset = static_cast<uint32_t>(objectOffset);
        for (uint16_t meshIndex = 0; meshIndex < primaryMeshCount; ++meshIndex)
        {
            const size_t offset = objectOffset + headerSize + meshIndex * meshRecordSize;
            Primitive primitive;
            if (little)
                primitive = ReadPCPrimitive(chunk, offset, 24);
            else
            {
                primitive.indexCount = Word(chunk, offset);
                primitive.vertexCount = Short(chunk, offset + 4);
                primitive.stride = chunk.data[offset + 6];
                primitive.vertexFormat = Word(chunk, offset + 8);
                primitive.vertexOffset = Word(chunk, offset + 12);
                primitive.indexOffset = Word(chunk, offset + 16);
                primitive.material = Word(chunk, offset + 20);
                primitive.vertexBuffer = Word(chunk, offset + 28);
                primitive.indexBuffer = Word(chunk, offset + 32);
            }
            Validate(primitive);
            part.primitives.push_back(primitive);
        }
        if (!part.primitives.empty())
            part.name += " - " + materials[part.primitives[0].material].name;
        parts.push_back(std::move(part));
        objectOffset += headerSize + totalMeshCount * meshRecordSize;
    }
}

void RZEnvironment::Validate(const Primitive& primitive) const
{
    if (primitive.material >= materials.size() || primitive.vertexBuffer >= vertexBuffers.size() ||
        primitive.indexBuffer >= indexBuffers.size())
        throw std::runtime_error("RZEnvironment: material or buffer index is out of range");
    if (primitive.stride < 12 || primitive.vertexCount < 3 || primitive.indexCount < 3 ||
        primitive.indexCount > RZGeometry::kMaxMeshIndices)
        throw std::runtime_error("RZEnvironment: invalid mesh dimensions");
    const auto& vertices = vertexBuffers[primitive.vertexBuffer]->data;
    const auto& indices = indexBuffers[primitive.indexBuffer]->data;
    if (primitive.vertexOffset + size_t(primitive.vertexCount) * primitive.stride > vertices.size() ||
        (size_t(primitive.indexOffset) + primitive.indexCount) * 2 > indices.size())
        throw std::runtime_error("RZEnvironment: mesh exceeds its vertex or index buffer");
}

RZGeometry RZEnvironment::Geometry(size_t partIndex) const
{
    RZGeometry geometry;
    const auto& part = parts.at(partIndex);
    geometry.name = name + " / " + part.name;
    geometry.materials = materials;
    size_t bytes = 0;
    for (const auto& primitive : part.primitives)
    {
        RZGeometry::MeshDescriptor descriptor;
        descriptor.material = primitive.material;
        descriptor.vertexCount = primitive.vertexCount;
        descriptor.indexCount = primitive.indexCount;
        descriptor.stride = primitive.stride;
        descriptor.vertexFormat = primitive.vertexFormat;
        descriptor.vertexOffset = primitive.vertexOffset;
        descriptor.indexOffset = primitive.indexOffset;
        auto mesh = RZGeometry::DecodeMesh(*vertexBuffers[primitive.vertexBuffer],
                                           *indexBuffers[primitive.indexBuffer], descriptor, materials);
        if (mesh.positions.empty())
            throw std::runtime_error("RZEnvironment: invalid positions in " + part.name);
        bytes += mesh.ByteSize();
        if (bytes > 128 * 1024 * 1024)
            throw std::runtime_error("RZEnvironment: part exceeds the 128 MiB preview budget");
        if (!mesh.indices.empty())
            geometry.meshes.push_back(std::move(mesh));
    }
    if (geometry.meshes.empty())
        throw std::runtime_error("RZEnvironment: no drawable meshes in " + part.name);
    return geometry;
}
