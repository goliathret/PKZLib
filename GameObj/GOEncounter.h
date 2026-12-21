#pragma once

#include "GOTrigger.h"

// Xbox 360 EOT, GenSub_ParamBlock v6. All parameter offsets exclude the block ID.
namespace GOEncounter
{
    using GOTrigger::Event;
    using GOTrigger::Object;
    using GOTrigger::detail::Parameters;

    namespace detail
    {
        class Reader
        {
            const CMChunk& block;
            size_t total;

        public:
            explicit Reader(const CMChunk& chunk, uint32_t fixed, uint32_t tag)
                : block(chunk), total(chunk.data.size() >= 4 ? chunk.data.size() - 4 : 0)
            {
                if (chunk.GetMaskedID() != GenSub_ParamBlock || chunk.version != 6 ||
                    chunk.hasChildren || chunk.isLittleEndian || total < fixed ||
                    Read(0) != fixed || Read(4) != tag || Read(8) != total)
                    throw std::invalid_argument("Unexpected encounter parameter layout");
            }

            template<class T = uint32_t>
            T Read(size_t offset) const
            {
                offset += 4;
                return block.Read<T>(offset);
            }

            uint32_t Id() const
            {
                size_t start = 0;
                return block.Read<uint32_t>(start);
            }

            size_t Target(size_t offset) const
            {
                const size_t pos = offset + Read<uint16_t>(offset);
                if (pos > total || pos % 4)
                    throw std::invalid_argument("Invalid relative offset");
                return pos;
            }

            template<class F>
            void Array(size_t offset, uint32_t size, uint32_t type, F visit) const
            {
                size_t at = Target(offset);
                const auto count = Read<uint16_t>(offset + 2);
                if (count > (total - at) / size)
                    throw std::invalid_argument("Array extends beyond parameter block");
                for (size_t i = 0; i < count; ++i, at += size)
                {
                    if (type && (Read(at) != size || Read(at + 4) != type || Read(at + 8)))
                        throw std::invalid_argument("Unexpected encounter array element");
                    visit(at);
                }
            }

            std::vector<uint32_t> Words(size_t offset) const
            {
                std::vector<uint32_t> result;
                Array(offset, 4, 0, [&](size_t at) { result.push_back(Read(at)); });
                return result;
            }

            std::vector<Event> Events(size_t offset) const
            {
                std::vector<Event> result;
                Array(offset, 20, 0x4F698746, [&](size_t at) {
                    const size_t arg = Target(at + 16);
                    const uint32_t size = Read(arg);
                    if (Read<uint16_t>(at + 18) || size < 12 || size % 4 || size > total - arg || Read(arg + 8))
                        throw std::invalid_argument("Invalid action block");
                    Event event{Read(at + 12), static_cast<GOTrigger::Action>(Read(arg + 4))};
                    for (size_t i = 12; i < size; i += 4)
                        event.words.push_back(Read(arg + i));
                    if (event.action == GOTrigger::Action::RegisterCamera && size == 32 && event.words[1])
                    {
                        const size_t nested = Target(arg + 16);
                        if (Read(nested) != 20 || Read(nested + 4) != 0x95684B29 || Read(nested + 8))
                            throw std::invalid_argument("Invalid camera animation");
                        event.camera = GOTrigger::CameraAnimation{Read(nested + 12), Read(nested + 16)};
                        event.words[1] = 0;
                    }
                    result.push_back(std::move(event));
                });
                return result;
            }
        };

        inline void Words(Parameters& p, size_t offset, const std::vector<uint32_t>& words)
        {
            p.Array(offset, words.size());
            for (uint32_t value : words)
                p.leaf.Append<uint32_t>(value);
        }

        inline void Verify(const CMChunk& source, const CMChunk& rebuilt)
        {
            if (source.data != rebuilt.data)
                throw std::invalid_argument("Unsupported encounter layout, retain original bytes");
        }
    }

    // Preserve identity, placement and dependency order independently of
    // the parameter type. Some runtime classes share one parameter layout.
    struct InlineObject
    {
        Object object;
        uint32_t logicId;

        static InlineObject Load(const CMChunk& resource)
        {
            auto child = [](const CMChunk& parent, uint32_t type) -> const CMChunk& {
                const auto* found = parent.FindChild(type);
                if (!found)
                    throw std::invalid_argument("Missing inline object chunk");
                return *found;
            };
            const CMChunkResourceHeader header(child(resource, GenSub_ResourceHeader));
            const auto& go = child(resource, GO_Header);
            const auto& info = child(child(go, GO_Type), GO_Type_Info);
            const auto& logic = child(go, GO_Logic);
            const auto& refs = child(go, GenSub_RefResourceArray);
            if (resource.isLittleEndian || info.version != 18 || info.data.size() != 84 ||
                header.GetRawResourceType() != 0x101 || refs.data.size() % 8)
                throw std::invalid_argument("Unsupported inline object");
            size_t pos = 0;
            if (info.Read<uint32_t>(pos) != 0x101)
                throw std::invalid_argument("Expected a logic object");
            Object obj{header.GetCRC(), header.GetName(), header.GetLanguageMask()};
            for (auto& value : obj.transform)
                value = info.Read<float>(pos);
            obj.flags = info.Read<uint32_t>(pos);
            obj.parent = info.Read<uint32_t>(pos);
            obj.parentBone = info.Read<uint32_t>(pos);
            obj.linkedResource = info.Read<uint32_t>(pos);
            pos = 0;
            obj.blockId = child(logic, GenSub_ParamBlock).Read<uint32_t>(pos);
            pos = 0;
            const uint32_t id = child(logic, Logic_FrequencyParams).Read<uint32_t>(pos);
            bool found = false;
            pos = 0;
            while (pos < refs.data.size())
            {
                auto type = refs.Read<uint32_t>(pos);
                auto key = refs.Read<uint32_t>(pos);
                if (!found && type == kCMResourceType_LogicCode && key == id)
                {
                    obj.logicReferenceIndex = obj.references.size();
                    found = true;
                }
                else
                    obj.references.emplace_back(type, key);
            }
            if (!found)
                throw std::invalid_argument("Missing logic reference");
            return {std::move(obj), id};
        }

        void Verify(const CMChunk& source, CMChunk parameters) const
        {
            auto rebuilt = GOTrigger::detail::Resource(object, logicId, std::move(parameters));
            std::vector<uint8_t> expected, actual;
            source.Write(expected, false);
            rebuilt.Write(actual, false);
            if (expected != actual)
                throw std::invalid_argument("Unsupported inline layout for " + object.name);
        }
    };

    struct PatrolPoint
    {
        static constexpr uint32_t ClassId = 0xDCA8DFA2;
        struct Link { uint32_t point, weight; };
        struct Animation { uint32_t flag, animation; };

        float duration = 10.f;
        uint32_t mode = 0, flag = 0, lookAt = UINT32_MAX, field28 = 0;
        std::vector<Animation> animations;
        std::vector<Link> links;
        std::vector<Event> onMessage7A3B4EA9;
        std::vector<uint32_t> actionBits;

        // Xbox 0x880C6210 initializes the mask from bit indices.
        uint32_t ActionMask() const
        {
            uint32_t mask = 0;
            for (uint32_t bit : actionBits)
            {
                if (bit >= 32)
                    throw std::out_of_range("Invalid patrol action bit");
                mask |= uint32_t(1) << bit;
            }
            return mask;
        }

        uint32_t TotalWeight() const
        {
            uint64_t total = 0;
            for (const auto& link : links)
                total += link.weight;
            if (total >= INT32_MAX)
                throw std::invalid_argument("Patrol draw exceeds signed RNG range");
            return static_cast<uint32_t>(total);
        }

        // 0x880C62C0 takes a one-based draw, then resolves the chosen ID
        // through the engine. Leave RNG and live handle lookup to the host.
        uint32_t NextPoint(uint32_t draw) const
        {
            if (draw == 0)
                return UINT32_MAX;
            uint64_t sum = 0;
            for (const auto& link : links)
            {
                sum += link.weight;
                if (draw <= sum)
                    return link.point;
            }
            return UINT32_MAX;
        }

        CMChunk BuildParameters(uint32_t id = GOTrigger::PrivateBlock) const
        {
            // The Xbox point response reserves exactly three handles and flags.
            if (animations.size() > 3)
                throw std::invalid_argument("Patrol point exceeds three animation slots");
            TotalWeight();
            ActionMask();
            Parameters p(id, 48, ClassId);
            p.Set(12, GOTrigger::detail::FloatBits(duration));
            p.Set(16, mode);
            p.Array(20, animations.size());
            for (const auto& anim : animations)
            {
                p.Header(20, 0x1D1B1A68);
                p.leaf.Append<uint32_t>(anim.flag);
                p.leaf.Append<uint32_t>(anim.animation);
            }
            p.Set(24, flag);
            p.Array(28, links.size());
            for (const auto& link : links)
            {
                p.Header(20, 0x0438D058);
                p.leaf.Append<uint32_t>(link.point);
                p.leaf.Append<uint32_t>(link.weight);
            }
            // This single relative reference has a zero count even when populated.
            p.Array(32, 0);
            p.Header(16, 0x8E576D3A);
            p.leaf.Append<uint32_t>(lookAt);
            p.Events(36, onMessage7A3B4EA9);
            p.Set(40, field28);
            detail::Words(p, 44, actionBits);
            return p.Finish();
        }

        static PatrolPoint Load(const CMChunk& source)
        {
            detail::Reader r(source, 48, ClassId);
            PatrolPoint point;
            point.duration = r.Read<float>(12);
            point.mode = r.Read(16);
            point.flag = r.Read(24);
            point.field28 = r.Read(40);
            r.Array(20, 20, 0x1D1B1A68, [&](size_t at) {
                point.animations.push_back({r.Read(at + 12), r.Read(at + 16)});
            });
            r.Array(28, 20, 0x0438D058, [&](size_t at) {
                point.links.push_back({r.Read(at + 12), r.Read(at + 16)});
            });
            point.lookAt = r.Read(r.Target(32) + 12);
            point.onMessage7A3B4EA9 = r.Events(36);
            point.actionBits = r.Words(44);
            detail::Verify(source, point.BuildParameters(r.Id()));
            return point;
        }

        CMChunk BuildResource(const Object& object) const
        {
            return GOTrigger::detail::Resource(object, 0x763F132C, BuildParameters(object.blockId));
        }
    };

    struct Arena
    {
        static constexpr uint32_t ClassId = 0x0C124605;
        struct Wave
        {
            float delay = 0;
            int32_t endEnemyCount = 0;
            float nextDelay = 0;
            uint32_t field18 = UINT32_MAX, field1C = UINT32_MAX;
            std::vector<uint32_t> spawners;
            std::vector<Event> start, end;
        };

        std::vector<Wave> waves;
        uint32_t field10 = UINT32_MAX, field14 = 0, field18 = 0, field1C = 0;
        std::vector<Event> actions20, actions24;

        CMChunk BuildParameters(uint32_t id = GOTrigger::PrivateBlock) const
        {
            Parameters p(id, 40, ClassId);
            p.Array(12, waves.size());
            for (const Wave& wave : waves)
            {
                p.Header(44, 0x7539C0BC);
                p.leaf.Append<float>(wave.delay);
                p.leaf.Append<int32_t>(wave.endEnemyCount);
                p.leaf.Append<float>(wave.nextDelay);
                p.leaf.Append<uint32_t>(wave.field18);
                p.leaf.Append<uint32_t>(wave.field1C);
                p.leaf.data.resize(p.leaf.data.size() + 12);
            }
            p.Set(16, field10);
            p.Set(20, field14);
            p.Set(24, field18);
            p.Set(28, field1C);
            p.Events(32, actions20);
            p.Events(36, actions24);
            for (size_t i = 0; i < waves.size(); ++i)
            {
                const size_t base = 40 + i * 44;
                detail::Words(p, base + 32, waves[i].spawners);
                p.Events(base + 36, waves[i].start);
                p.Events(base + 40, waves[i].end);
            }
            return p.Finish();
        }

        static Arena Load(const CMChunk& source)
        {
            detail::Reader r(source, 40, ClassId);
            Arena arena;
            arena.field10 = r.Read(16);
            arena.field14 = r.Read(20);
            arena.field18 = r.Read(24);
            arena.field1C = r.Read(28);
            arena.actions20 = r.Events(32);
            arena.actions24 = r.Events(36);
            r.Array(12, 44, 0x7539C0BC, [&](size_t at) {
                arena.waves.push_back({r.Read<float>(at + 12), r.Read<int32_t>(at + 16),
                                       r.Read<float>(at + 20), r.Read(at + 24), r.Read(at + 28),
                                       r.Words(at + 32), r.Events(at + 36), r.Events(at + 40)});
            });
            detail::Verify(source, arena.BuildParameters(r.Id()));
            return arena;
        }

        CMChunk BuildResource(const Object& object) const
        {
            return GOTrigger::detail::Resource(object, 0xB847FAB0, BuildParameters(object.blockId));
        }
    };
}
