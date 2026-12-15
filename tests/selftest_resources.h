#pragma once

#include <cstring>
#include <string>
#include <vector>

#include "../Geo/MaterialInfo.h"
#include "../Package/PKPackage.h"
#include "../Resource/RZAudioSample.h"
#include "../Resource/RZCutscene.h"
#include "../Resource/RZEffects.h"
#include "../Resource/RZGeometry.h"
#include "../Resource/RZParamGraph.h"
#include "../Resource/ResourceLookup.h"
#include "../Resource/RZTexture.h"
#include "../Resource/ResourceHeader.h"

namespace selftest
{
    template<typename Function>
    inline bool Throws(Function&& function)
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

    inline void PutBE32(std::vector<uint8_t>& bytes, size_t at, uint32_t value)
    {
        for (int i = 0; i < 4; ++i)
            bytes[at + size_t(i)] = uint8_t(value >> (24 - 8 * i));
    }

    inline void TestPackageQueries(void (*Check)(bool, const char*))
    {
        for (bool littleEndian : { false, true })
        {
            PKPackage source;
            source.isLittleEndian = littleEndian;
            CMChunk root = CMChunk::Container(Root, 1);
            root.AddChild(CMChunk::Leaf(Gen_LevelHeader, 1, { 1, 2, 3, 4 }));
            source.rootChunks.push_back(std::move(root));

            PKPackage read;
            read.ReadFromMemoryAutoEndian(source.Serialize());
            Check(read.isLittleEndian == littleEndian && read.FindChunk(Gen_LevelHeader),
                  littleEndian ? "auto-endian read detects little-endian" : "auto-endian read keeps big-endian");
        }

        PKPackage pkg;
        CMChunk root = CMChunk::Container(Root, 1);
        CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
        resource.AddChild(CMChunkResourceHeader::Build(0x1234, kCMResourceType_Texture, 1, 0, 0x40, 0, "owned"));
        CMChunk payload = CMChunk::Container(Texture, 6);
        payload.AddChild(CMChunk::Leaf(Texture_Data, 7, {}));
        resource.AddChild(std::move(payload));
        root.AddChild(std::move(resource));
        CMChunk post = CMChunk::Container(Gen_PostLoadData, 1);
        post.offset = 0x40;
        root.AddChild(std::move(post));
        pkg.rootChunks.push_back(std::move(root));

        const CMChunk& leaf = pkg.rootChunks[0].children[0].children[1].children[0];
        const auto owner = CMChunkResourceHeader::FindOwner(pkg, leaf);
        Check(owner && owner->GetName() == "owned", "FindOwner resolves a nested chunk's resource header");
        Check(!CMChunkResourceHeader::FindOwner(pkg, pkg.rootChunks[0]), "FindOwner finds no resource above the root");
        Check(pkg.FindRootAtOffset(0x40) == &pkg.rootChunks[0].children[1], "FindRootAtOffset reaches a Root child");
        Check(pkg.FindChunk(Texture_Data) == &leaf, "FindChunk searches the whole tree");

        const auto texture = RZTexture::FindHeader(pkg, 0x1234, 0, 0);
        Check(texture && owner->IsSameResource(*texture), "RZTexture::FindHeader matches by CRC");
        Check(!RZTexture::FindHeader(pkg, 0x9999, 0, 0), "RZTexture::FindHeader rejects an unknown CRC");
    }

    inline void TestAudioSample(void (*Check)(bool, const char*))
    {
        std::vector<uint8_t> payload(87, 0);
        PutBE32(payload, 4, 4);
        PutBE32(payload, 24, 3);
        PutBE32(payload, 28, 0x01660002);
        PutBE32(payload, 32, 48000);
        payload[84] = 1;
        payload[85] = 2;
        payload[86] = 3;

        PKPackage pkg;
        pkg.rootChunks.push_back(CMChunk::Leaf(Audio_SampleData, 1, payload));
        const RZAudioSample sample = RZAudioSample::FromChunk(pkg, pkg.rootChunks[0]);
        Check(sample.format.channels == 2 && sample.format.samplesPerSec == 48000 &&
                  sample.data == std::vector<uint8_t>({ 1, 2, 3 }),
              "Audio_SampleData yields its XMA2 format and payload");

        const std::vector<uint8_t> wave = sample.BuildWave();
        Check(wave.size() == 83 && std::memcmp(wave.data(), "RIFF", 4) == 0 && wave[4] == 75 && wave[20] == 0x66 &&
                  wave[21] == 0x01 && wave[36] == 34 && wave[80] == 1,
              "BuildWave writes a little-endian XMA2 RIFF");

        pkg.rootChunks[0].data.pop_back();
        Check(Throws([&] { RZAudioSample::FromChunk(pkg, pkg.rootChunks[0]); }), "a truncated sample is rejected");

        std::vector<uint8_t> cutsceneHeader(76, 0), cutsceneData(23, 0);
        std::copy(payload.begin() + 28, payload.begin() + 80, cutsceneHeader.begin() + 24);
        PutBE32(cutsceneData, 16, 3);
        cutsceneData[20] = 1;
        cutsceneData[21] = 2;
        cutsceneData[22] = 3;
        pkg.rootChunks.clear();
        pkg.rootChunks.push_back(CMChunk::Leaf(CutScene_Audio_SampleHeader, 1, cutsceneHeader));
        pkg.rootChunks.push_back(CMChunk::Leaf(CutScene_Audio_SampleData, 1, cutsceneData));
        Check(RZAudioSample::FromChunk(pkg, pkg.rootChunks[1]).data == sample.data,
              "a cutscene sample takes its format from CutScene_Audio_SampleHeader");

        pkg.rootChunks.clear();
        auto embedded = CMChunk::Leaf(CutScene_Audio_SampleData, 0, std::vector<uint8_t>(20));
        Check(!RZAudioSample::IsSampleChunk(embedded), "empty cutscene audio markers are not playable");
        embedded.AppendBytes("RIFX", 4);
        embedded.Append<uint32_t>(wave.size() - 8);
        embedded.AppendBytes("WAVEfmt ", 8);
        embedded.Append<uint32_t>(RZAudioSample::Xma2Format::kSize);
        embedded.AppendBytes(payload.data() + 28, RZAudioSample::Xma2Format::kSize);
        embedded.AppendBytes("data", 4);
        embedded.Append<uint32_t>(sample.data.size());
        embedded.AppendBytes(sample.data.data(), sample.data.size());
        PutBE32(embedded.data, 16, embedded.data.size() - 20);
        Check(RZAudioSample::IsSampleChunk(embedded) && RZAudioSample::FromChunk(pkg, embedded).BuildWave() == wave,
              "a cutscene sample reads XMA2 from its embedded RIFX");

        PutBE32(embedded.data, 16, embedded.data.size() - 21);
        Check(Throws([&] { RZAudioSample::FromChunk(pkg, embedded); }),
              "an embedded RIFX sample stays within the declared cutscene payload");
    }

    inline CMChunk BuildMaterialInfo(uint32_t textureCRC)
    {
        CMChunk chunk = CMChunk::Leaf(Geo_MaterialInfo, CMChunkMaterialInfo::kVersionEOT, std::vector<uint8_t>(244));
        std::memcpy(chunk.data.data(), "fixture", 7);
        for (size_t offset : { 100, 104, 108, 112 })
            PutBE32(chunk.data, offset, 1);
        chunk.Append<uint32_t>(textureCRC);
        chunk.Append<uint32_t>(0x01000000);
        chunk.Append<uint32_t>(0);
        chunk.AppendBytes(std::string(128, 'x').data(), 128);
        for (int i = 0; i < 4; ++i)
            chunk.Append(1.0f);
        chunk.Append(0.0f);
        chunk.Append<uint32_t>(0x00000000);
        chunk.Append<uint32_t>(0x01000000);
        chunk.Append<uint32_t>(0);

        const size_t pass = chunk.data.size();
        chunk.data.resize(pass + 188);
        PutBE32(chunk.data, pass, 0x42);
        PutBE32(chunk.data, pass + 176, CMChunkMaterialInfo::kPassMarker);
        PutBE32(chunk.data, pass + 180, CMChunkMaterialInfo::kTechniqueDepth);
        PutBE32(chunk.data, pass + 184, CMChunkMaterialInfo::kVariantSkinned);
        chunk.Append<uint32_t>(88);
        const size_t declaration = chunk.data.size();
        chunk.data.resize(declaration + 88);
        PutBE32(chunk.data, declaration + 24, 3);
        const uint32_t offsets[] = { 4, 16, 24 };
        const uint32_t types[] = { 0x2a23b9, 0x2a2190, 0x2c2359 };
        const uint8_t usages[] = { 0, 3, 5 };
        for (size_t i = 0; i < 3; ++i)
        {
            const size_t at = declaration + 52 + i * 12;
            PutBE32(chunk.data, at, offsets[i]);
            PutBE32(chunk.data, at + 4, types[i]);
            chunk.data[at + 9] = usages[i];
            chunk.data[at + 10] = i == 2 ? 1 : 0;
        }
        for (int shader = 0; shader < 2; ++shader)
        {
            chunk.Append<uint32_t>(1);
            chunk.Append<uint32_t>(0);
            chunk.Append<uint32_t>(0);
        }
        chunk.length = chunk.data.size();
        return chunk;
    }

    inline void TestCutsceneAndEffects(void (*Check)(bool, const char*))
    {
        auto camera = CMChunk::Leaf(BinaryData_Data, 2, {}, true);
        for (const uint32_t value : {3u, 2u, 30u, 2u, 0x231b5d4bu, 64u, 40u, 0x85e44fb8u, 12u, 168u})
            camera.Append(value);
        for (float x : {1.f, 2.f})
        {
            BUMatrix transform;
            transform.m[3][0] = x;
            for (const auto& row : transform.m)
                for (float value : row)
                    camera.Append(value);
        }
        for (float value : {1.f, 3.f, 2.f, 4.f, 6.f, 5.f})
            camera.Append(value);
        const auto path = RZCameraTrack::Load(camera);
        Check(path.Duration() == 1.f / 30 && path.transforms[1].m[3][0] == 2 && path.points[1].y == 5,
              "camera tracks decode both channels at their stored offsets");
        PutBE32(camera.data, 36, 120);
        Check(Throws([&] { RZCameraTrack::Load(camera); }), "overlapping camera channels are rejected");

        auto keys = CMChunk::Leaf(HAnim_Resource, 3, {});
        keys.Append(0.f);
        keys.Append<uint16_t>(1);
        keys.Append<uint8_t>(2);
        keys.Append<uint8_t>(0);
        keys.Append<uint32_t>(32);
        keys.Append<uint32_t>(0x880);
        keys.Append<uint32_t>(0);
        for (int i = 0; i < 3; ++i)
            keys.Append(1.f);
        keys.Append<uint16_t>(0);
        keys.Append<uint16_t>(512);
        for (const int16_t component : {0, 0, 0, 32767})
            keys.Append(component);
        RZHAnim clip;
        clip.tracks.resize(1);
        clip.AppendKeyframes(keys, false, .05f);
        Check(clip.tracks.front().rotation.size() == 1, "cutscene root-motion words preserve keyframe alignment");

        auto morph = CMChunk::Leaf(HAnim_Resource, 3, {}, true);
        morph.Append(0.f);
        morph.Append<uint16_t>(0);
        morph.Append<uint8_t>(0);
        morph.Append<uint8_t>(1);
        morph.Append<uint32_t>(4);
        for (const uint8_t field : {0, 2, 100, 150})
            morph.Append(field);
        clip.info.duration = 1;
        clip.info.interval = .25f;
        clip.morphTracks.push_back({0x1234, {}});
        clip.AppendKeyframes(morph, false, .05f);
        Check(clip.SampleMorphs(.25f) == RZMorphWeights{{0x1234, .25f}}, "cutscene morph keys blend by CRC and time");

        auto particle = CMChunk::Leaf(Particle_Resource, 19, std::vector<uint8_t>(280), true);
        PutBE32(particle.data, 144, 4u << 16);
        particle.Append<uint32_t>(2);
        for (const uint32_t frame : {0u, 2u})
        {
            particle.Append(frame);
            for (float value : {0.f, 0.f, 1.f, 0.f, 1.f, 1.f, 0.f, 1.f})
                particle.Append(value);
        }
        const auto effect = RZParticle::Load(particle);
        Check(effect.frameCount == 4 && effect.frames.size() == 2 && effect.frames.back().index == 2,
              "particle atlas playback preserves sparse stored frames");
        particle.data.pop_back();
        Check(Throws([&] { RZParticle::Load(particle); }), "truncated particle atlas frames are rejected");

        auto trailChunk = CMChunk::Leaf(MotionTrail, 6, std::vector<uint8_t>(316));
        PutBE32(trailChunk.data, 20, 0x3e800000);
        PutBE32(trailChunk.data, 32 + 16 + 12, 0x3f800000);
        const auto trail = RZMotionTrail::Load(trailChunk);
        Check(trail.Sample(0, .125f)[3] == .5f, "trail channels interpolate across the stored key times");
    }

    inline void TestMaterialInfo(void (*Check)(bool, const char*))
    {
        const CMChunk chunk = BuildMaterialInfo(0xABCD);
        const CMChunkMaterialInfo material = CMChunkMaterialInfo::Parse(chunk);
        Check(material.name == "fixture" && material.textureCRC == 0xABCD && material.uvSet == 1,
              "Geo_MaterialInfo yields its name, base texture and UV set");
        const CMChunkMaterialInfo::VertexDeclaration* declaration = material.FindDeclaration(0x42);
        Check(declaration && declaration->elements.size() == 3 && declaration->elements[0].offset == 4 &&
                  declaration->elements[2].GetFormat() == CMChunkMaterialInfo::VertexElement::kFormat_16_16 &&
                  declaration->elements[2].IsSigned() && declaration->elements[2].IsInteger(),
              "vertex declarations decode stream offsets and fetch formats");
        Check(material.passes.size() == 1 && material.ShaderContainer(material.passes[0].vertex).empty(),
              "an empty vertex shader record exports no container");
        Check(material.clamp == 1 && material.samplers[0].clamp == 1 && material.stages.size() == 1 &&
                  material.stages[0].sampler == 0 && material.stages[0].uvSet == 1,
              "samplers and stages decode their clamp flag, sampler and UV set");
        Check(material.passes[0].marker == CMChunkMaterialInfo::kPassMarker &&
                  material.passes[0].technique == CMChunkMaterialInfo::kTechniqueDepth &&
                  material.passes[0].variant == CMChunkMaterialInfo::kVariantSkinned &&
                  declaration->technique == CMChunkMaterialInfo::kTechniqueDepth && material.passes[0].vertex.key == 1 &&
                  material.passes[0].vertex.objectSize == CMChunkMaterialInfo::kVertexShaderObjectSize,
              "passes decode their marker, technique, vertex variant and shader key");

        CMChunk truncated = chunk;
        truncated.data.pop_back();
        Check(Throws([&] { CMChunkMaterialInfo::Parse(truncated); }), "a truncated material is rejected");
    }

    inline CMChunk BuildInlineGeometry(const std::string& name)
    {
        CMChunk resource = CMChunk::Container(Gen_PostLoadData, 1);
        resource.AddChild(CMChunkResourceHeader::Build(0, kCMResourceType_Geometry, 0, 0, 0, 0, name));
        CMChunk lod = CMChunk::Container(Geo_GeomLOD, 1);
        CMChunk descriptor = CMChunk::Leaf(Geo_GeomMesh, 1, {});
        for (uint32_t value : { 0u, 0u, 20u, 0u, 3u, 0u, 3u, 0u, 0u, 0u, 0u, 0u })
            descriptor.Append(value);
        CMChunk vertices = CMChunk::Leaf(GenSub_VertexList, 1, {});
        const float positions[3][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
        for (const auto& position : positions)
        {
            for (float component : position)
                vertices.Append(component);
            vertices.Append<uint32_t>(0x7FC00000);
            vertices.Append<uint32_t>(0x7FC00000);
        }
        CMChunk indices = CMChunk::Leaf(GenSub_IndexList, 1, {});
        for (uint16_t index : { 0, 2, 1 })
            indices.Append(index);
        lod.AddChild(std::move(descriptor));
        lod.AddChild(std::move(vertices));
        lod.AddChild(std::move(indices));
        resource.AddChild(std::move(lod));
        return resource;
    }

    inline void TestGeometry(void (*Check)(bool, const char*))
    {
        PKPackage pkg;
        pkg.rootChunks.push_back(BuildInlineGeometry("model"));
        const CMChunkResourceHeader header(pkg.rootChunks[0].children[0]);
        const RZGeometry geometry = RZGeometry::Load(pkg, header);
        Check(geometry.meshes.size() == 1 && geometry.meshes[0].VertexCount() == 3 && geometry.meshes[0].TriangleCount() == 1,
              "inline geometry decodes a padded-stride triangle strip");
        Check(geometry.meshes[0].positions[3] == 1.0f && geometry.meshes[0].normals[1] == 1.0f,
              "positions decode and a missing normal defaults to +Y");
        const BUAABB bounds = geometry.Bounds();
        Check(bounds.mMin.x == -1.0f && bounds.mMax.x == 1.0f && bounds.mMax.y == 1.0f, "Bounds spans every decoded vertex");

        pkg.isLittleEndian = true;
        Check(Throws([&] { RZGeometry::Load(pkg, header); }), "mixed-endian geometry is refused");
        pkg.isLittleEndian = false;

        const CMChunkResourceHeader missing(CMChunkResourceHeader::Build(0, kCMResourceType_Geometry, 0, 0, 0, 0, "other"));
        Check(Throws([&] { RZGeometry::Load(pkg, missing); }), "a missing resource does not decode unrelated geometry");
    }

    inline CMChunk HideTestMesh(uint32_t material, uint32_t vertexOffset, uint32_t firstIndex, uint32_t indexCount)
    {
        CMChunk mesh = CMChunk::Leaf(Geo_GeomMesh, RZGeometry::kMeshVersionEOT, {});
        for (uint32_t value : { material, vertexOffset, 12u, 1u, 3u, firstIndex, indexCount, 0u, 0xFFFFFFFFu, 1u, 4u, 0u })
            mesh.Append(value);
        return mesh;
    }

    inline CMChunk HideTestLodInfo(uint32_t lodIndex, uint32_t meshes)
    {
        CMChunk info = CMChunk::Leaf(Geo_GeomLODInfo, 6, {});
        for (uint32_t value : { meshes, 0u, 0u, lodIndex, 0x20000u, 0u })
            info.Append(value);
        return info;
    }

    // Retail layout: mesh descriptors in the library tree, buffers in Gen_PostLoadData at the header's data offset.
    // LOD 0 draws material 0 then material 1; LOD 1 draws material 1 only.
    inline PKPackage BuildPostLoadGeometry()
    {
        constexpr uint64_t kDataOffset = 0x4000;
        const CMChunk header = CMChunkResourceHeader::Build(0x1234, kCMResourceType_Geometry, 31, 0, kDataOffset,
                                                            0x11223344, "suit");
        CMChunk geometry = CMChunk::Container(Geo_Geometry, 3);
        CMChunk lod0 = CMChunk::Container(Geo_GeomLOD, 3);
        lod0.AddChild(HideTestLodInfo(0, 2));
        lod0.AddChild(HideTestMesh(0, 0, 0, 3));
        lod0.AddChild(HideTestMesh(1, 64, 4, 4));
        CMChunk lod1 = CMChunk::Container(Geo_GeomLOD, 3);
        lod1.AddChild(HideTestLodInfo(1, 1));
        lod1.AddChild(HideTestMesh(1, 0, 0, 3));
        geometry.AddChild(std::move(lod0));
        geometry.AddChild(std::move(lod1));
        CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
        resource.AddChild(header);
        resource.AddChild(std::move(geometry));
        CMChunk library = CMChunk::Container(Gen_GeometryLibrary, 3);
        library.AddChild(std::move(resource));

        const auto buffers = [](uint32_t lodIndex, std::vector<uint16_t> indexValues, size_t vertexBytes) {
            CMChunk lod = CMChunk::Container(Geo_GeomLOD, 3);
            lod.AddChild(HideTestLodInfo(lodIndex, lodIndex ? 1 : 2));
            CMChunk indices = CMChunk::Leaf(GenSub_IndexList, 2, {});
            for (uint16_t index : indexValues)
                indices.Append(index);
            CMChunk vertices = CMChunk::Leaf(GenSub_VertexList, 2, {});
            const float positions[3][3] = { { -1, 0, 0 }, { 1, 0, 0 }, { 0, 1, 0 } };
            while (vertices.data.size() < vertexBytes)
                for (const auto& position : positions)
                    for (float component : position)
                        vertices.Append(component);
            vertices.data.resize(vertexBytes);
            lod.AddChild(std::move(indices));
            lod.AddChild(std::move(vertices));
            return lod;
        };
        CMChunk post = CMChunk::Container(Gen_PostLoadData, 0);
        post.offset = kDataOffset;
        post.AddChild(header);
        post.AddChild(buffers(0, { 0, 2, 1, 0xAAAA, 0, 1, 2, 0xFFFF }, 100));
        post.AddChild(buffers(1, { 1, 0, 2, 0xAAAA }, 36));

        CMChunk root = CMChunk::Container(Root, 1);
        root.AddChild(std::move(library));
        root.AddChild(std::move(post));
        PKPackage pkg;
        pkg.rootChunks.push_back(std::move(root));
        return pkg;
    }

    inline void TestHideMaterial(void (*Check)(bool, const char*))
    {
        PKPackage pkg = BuildPostLoadGeometry();
        const PKPackage original = pkg;
        CMChunk& libraryHeader = pkg.rootChunks[0].children[0].children[0].children[0];
        CMChunk& postHeader = pkg.rootChunks[0].children[1].children[0];
        const CMChunkResourceHeader header(libraryHeader);
        Check(RZGeometry::Load(pkg, header).meshes.at(1).TriangleCount() == 1, "fixture mesh of material 1 draws");

        const RZGeometry::HiddenMaterial hidden = RZGeometry::HideMaterial(pkg, header, 1);
        Check(hidden.ranges.size() == 2 && hidden.postLoadCRC == 0x11223344, "every LOD's mesh of the material is hidden");
        const auto& lod0 = pkg.rootChunks[0].children[1].children[1].children[1].data;
        const auto& lod1 = pkg.rootChunks[0].children[1].children[2].children[1].data;
        const auto& originalLod0 = original.rootChunks[0].children[1].children[1].children[1].data;
        Check(std::equal(lod0.begin(), lod0.begin() + 8, originalLod0.begin()) &&
                  std::all_of(lod0.begin() + 8, lod0.end(), [](uint8_t b) { return b == 0; }) &&
                  std::all_of(lod1.begin(), lod1.begin() + 6, [](uint8_t b) { return b == 0; }) &&
                  lod1[6] == 0xAA && lod1[7] == 0xAA,
              "only the material's index ranges are collapsed, padding and other meshes stay");
        Check(pkg.rootChunks[0].children[0].children[0].children[1].SerializedSize() ==
                      original.rootChunks[0].children[0].children[0].children[1].SerializedSize() &&
                  lod0.size() == originalLod0.size(),
              "descriptors and buffer sizes are unchanged");
        const uint32_t crc = CMChunkResourceHeader(libraryHeader).GetPostLoadDataCRC();
        Check(crc != 0x11223344 && CMChunkResourceHeader(postHeader).GetPostLoadDataCRC() == crc,
              "the post-load CRC is renewed in the library header and its post-load copy");

        const RZGeometry geometry = RZGeometry::Load(pkg, header);
        Check(geometry.meshes.size() == 2 && geometry.meshes[0].TriangleCount() == 1 &&
                  geometry.meshes[1].TriangleCount() == 0 && geometry.meshes[1].VertexCount() == 3,
              "a hidden mesh loads with its vertices and no triangles");

        RZGeometry::UnhideMaterial(pkg, header, hidden);
        pkg.ComputeLengths();
        Check(pkg.Serialize() == original.Serialize(), "unhiding restores the original bytes and CRC");

        Check(Throws([&] { RZGeometry::HideMaterial(pkg, header, 7); }), "a material no mesh uses is refused");
        pkg.rootChunks[0].children[1].children[2].children[1].data.resize(4);
        Check(Throws([&] { RZGeometry::HideMaterial(pkg, header, 1); }) && pkg.Serialize().size() > 0 &&
                  pkg.rootChunks[0].children[1].children[1].children[1].data == originalLod0,
              "an index range past its buffer is refused before anything is written");
    }

    inline void TestAssetLayout(void (*Check)(bool, const char*))
    {
        constexpr uint32_t none = RZParamGraph::kNone;
        const auto words = [](uint32_t id, uint16_t version, bool little, std::initializer_list<uint32_t> values) {
            auto chunk = CMChunk::Leaf(id, version, {}, !little);
            chunk.isLittleEndian = little;
            for (uint32_t value : values)
                chunk.Append<uint32_t>(value);
            return chunk;
        };
        for (bool little : {false, true})
        {
            auto graph = CMChunk::Container(ParamGraph, 2, !little);
            graph.isLittleEndian = little;
            auto nodes = little ? words(ParamGraph_Nodes, 2, little, {1, 0, 1, 0, 0, 2, none, 0, none, 2}) :
                words(ParamGraph_Nodes, 3, little, {1, 0, none, 1, 0, 0, 2, none, none, 0, none, 2});
            graph.AddChild(std::move(nodes));
            graph.AddChild(words(ParamGraph_Edges, 2, little, {none, 1, 0, 4}));
            auto params = CMChunk::Container(ParamGraph_Params, 1, !little);
            params.AddChild(words(ParamGraph_ParamsInfo, 1, little, {1}));
            params.AddChild(CMChunk::Leaf(GenSub_ParamBlock, little ? 6 : 8, {}, !little));
            graph.AddChild(std::move(params));
            graph.AddChild(CMChunk::Leaf(ParamGraph_Names, 1, {'A', 0, 'B', 0, 'C', 0}, !little));
            const auto result = RZParamGraph::Load(graph);
            Check(result.nodes.size() == 2 && result.nodes[1].name == "B" && result.edges[0].source == 0 &&
                  result.edges[0].target == 1 && result.edges[0].name == "C" && result.Parameter(0) &&
                  !result.Parameter(none), "ParamGraph resolves nodes, edges and parameter indices");
            graph.children[1].data.pop_back();
            Check(Throws([&] { RZParamGraph::Load(graph); }), "ParamGraph rejects truncated edges");

            auto refs = words(GenSub_RefResourceArray, 1, little, {kCMResourceType_Hierarchy, 15,
                                                                 kCMResourceType_Texture, 15});
            const auto references = ReadResourceReferences(refs);
            Check(references.size() == 2 && references[0].crc == 15 && references[0].Key() != references[1].Key(),
                  "Typed reference decoding keeps resources with the same CRC distinct");
            refs.data.push_back(0);
            Check(Throws([&] { ReadResourceReferences(refs); }), "Reference decoder rejects partial entries");
        }

        PKPackage primary, dependency;
        primary.rootChunks.push_back(CMChunk::Container(Root, 1));
        dependency.rootChunks.push_back(CMChunk::Container(Root, 1));
        const auto add = [](PKPackage& package, uint32_t type, uint32_t language, const char* name) {
            auto resource = CMChunk::Container(GenSub_Resource, 1);
            resource.AddChild(CMChunkResourceHeader::Build(15, type, language, 1, 0, 0, name));
            package.rootChunks.front().AddChild(std::move(resource));
        };
        add(primary, kCMResourceType_Hierarchy, 0, "local rig");
        add(dependency, kCMResourceType_Hierarchy, 1, "shared rig");
        add(dependency, kCMResourceType_Texture, 3, "shared texture");
        add(dependency, kCMResourceType_Texture, 1, "exact texture");
        const ResourceReference rig{kCMResourceType_Hierarchy, 15}, texture{kCMResourceType_Texture, 15};
        const CMChunkResourceHeader variant(CMChunkResourceHeader::Build(1, 3, 1, 1, 0, 0, "source"));
        const auto locations = ResolveResources(primary, {&dependency}, {rig, texture}, &variant);
        Check(locations.at(rig.Key()).package == &primary && locations.at(texture.Key()).package == &dependency &&
              CMChunkResourceHeader(*locations.at(texture.Key()).header).GetName() == "exact texture",
              "Resource lookup prefers the owning pack and resolves typed variants in other packs");
        dependency.isLittleEndian = true;
        Check(!ResolveResources(primary, {&dependency}, {texture}, nullptr).at(texture.Key()),
              "Resource lookup skips incompatible packages");
    }

    inline void TestResources(void (*Check)(bool, const char*))
    {
        TestPackageQueries(Check);
        TestAssetLayout(Check);
        TestAudioSample(Check);
        TestCutsceneAndEffects(Check);
        TestMaterialInfo(Check);
        TestGeometry(Check);
        TestHideMaterial(Check);
    }
}
