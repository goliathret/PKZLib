#pragma once

#include <array>
#include <optional>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <utility>
#include <stdexcept>
#include <string>
#include <vector>

#include "../Resource/ResourceHeader.h"

// EOT Xbox 360 inline logic objects. Resource IDs, runtime logic IDs and
// parameter class IDs are distinct namespaces.
namespace GOTrigger
{
    constexpr uint32_t Self = 0x80000001;
    constexpr uint32_t PrivateBlock = UINT32_MAX;

    enum class Action : uint32_t
    {
        PreSpawnSpawner = 0x6A1F9C7A,
        KillEnemy = 0xE53FA131,
        DespawnEnemy = 0x0BC8E86B,
        RegisterSpiderSenseSpawner = 0x8D4B1095,
        UnregisterSpiderSenseSpawner = 0x89847E9D,
        PatrolPointEventGoAggressive = 0x8E576D3A,
        AttackPatrolPoint = 0x23BD70A1,
        ForceHideAllCorpses = 0x5CFED6A2,
        BeInvincible = 0x60D0D5DD,
        ToggleHoldPosition = 0x7270E010,
        TryPlayGrunt = 0x9320242D,
        GoAggressive = 0x9BD2E5FA,
        PlayEnemyMatAnimFX = 0xC1EEBBFA,
        StopEnemyMatAnimFX = 0xE9A121D0,
        GoToPatrolPoint = 0xF3BDE52C,
        StartSpawner = 0x57058C20,
        RegisterCamera = 0x2F91EE94,
        StartTimer = 0x2BF9B5EB,
        StopTimer = 0x17531F2E,
        IncrementCounter = 0xCD20458C,
        DecrementCounter = 0x58E4D414,
        ResetCounter = 0x062C6F19,
        EnableRelay = 0xF8D0A74E,
        PreSpawnArena = 0xB32DA68E,
        StartArena = 0xEBE98884,
        StopArena = 0x1E66C286,
        ResetArena = 0x20F334A3,
        DeactivateArena = 0x30D13289
    };

    struct CameraAnimation
    {
        uint32_t field0C = 0;
        uint32_t field10 = UINT32_MAX;
    };

    struct Event
    {
        uint32_t target;
        Action action;
        // A camera reference is patched after all sibling actions are placed.
        std::vector<uint32_t> words{};
        std::optional<CameraAnimation> camera{};
    };

    struct Object
    {
        uint32_t id;
        std::string name;
        uint32_t languageMask = 31;
        uint32_t flags = 1;
        uint32_t blockId = PrivateBlock;
        // Extra (resource type, resource ID) pairs for external dependencies.
        std::vector<std::pair<uint32_t, uint32_t>> references{};
        std::array<float, 16> transform{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1};
        uint32_t parent = UINT32_MAX, parentBone = UINT32_MAX, linkedResource = UINT32_MAX;
        size_t logicReferenceIndex = 0;
    };

    struct CounterStep
    {
        uint32_t threshold;
        std::vector<Event> actions;
    };

    struct TimedStep
    {
        float time;
        std::vector<Event> actions;
        bool frames = false;
    };

    namespace detail
    {
        // All descriptor offsets are relative to the descriptor itself.
        // Parameter offsets exclude the leading block ID.
        struct Parameters
        {
            CMChunk leaf = CMChunk::Leaf(GenSub_ParamBlock, 6, {});
            std::vector<std::pair<size_t, Event>> arguments;

            Parameters(uint32_t blockId, uint32_t size, uint32_t type)
            {
                leaf.Append<uint32_t>(blockId);
                leaf.Append<uint32_t>(size);
                leaf.Append<uint32_t>(type);
                leaf.data.resize(4 + size);
            }

            void Set(size_t offset, uint32_t value)
            {
                for (size_t i = 0; i < 4; ++i)
                    leaf.data.at(4 + offset + i) = static_cast<uint8_t>(value >> (24 - 8 * i));
            }

            size_t Size() const { return leaf.data.size() - 4; }

            void Array(size_t offset, size_t count)
            {
                if (offset > Size() || Size() - offset > UINT16_MAX || count > UINT16_MAX)
                    throw std::length_error("GameLogic array exceeds 16-bit range");
                Set(offset, static_cast<uint32_t>(((Size() - offset) << 16) | count));
            }

            void Header(uint32_t size, uint32_t type)
            {
                leaf.Append<uint32_t>(size);
                leaf.Append<uint32_t>(type);
                leaf.Append<uint32_t>(0);
            }

            void Events(size_t offset, const std::vector<Event>& events)
            {
                Array(offset, events.size());
                for (const Event& event : events)
                {
                    Header(20, 0x4F698746); // EventBlock
                    leaf.Append<uint32_t>(event.target);
                    arguments.emplace_back(Size(), event);
                    leaf.Append<uint32_t>(0);
                }
            }

            CMChunk Finish()
            {
                std::vector<std::pair<size_t, CameraAnimation>> cameras;
                for (const auto& arg : arguments)
                {
                    Array(arg.first, 0);
                    const Event& event = arg.second;
                    if (event.action == Action::RegisterCamera && event.words.size() == 5 && event.words[1])
                        throw std::invalid_argument("Use Event::camera for the nested animation");
                    if (event.camera)
                    {
                        if (event.action != Action::RegisterCamera || event.words.size() != 5)
                            throw std::invalid_argument("Unexpected camera action layout");
                        cameras.emplace_back(Size() + 16, *event.camera);
                    }
                    if (event.words.size() > (UINT32_MAX - 12 - Size()) / 4)
                        throw std::length_error("Action exceeds parameter block size");
                    Header(12 + 4 * static_cast<uint32_t>(event.words.size()), static_cast<uint32_t>(event.action));
                    for (uint32_t value : event.words)
                        leaf.Append<uint32_t>(value);
                }
                for (const auto& camera : cameras)
                {
                    Array(camera.first, 0);
                    Header(20, 0x95684B29);
                    leaf.Append<uint32_t>(camera.second.field0C);
                    leaf.Append<uint32_t>(camera.second.field10);
                }
                Set(8, static_cast<uint32_t>(Size()));
                leaf.length = leaf.data.size();
                return std::move(leaf);
            }
        };

        inline CMChunk Resource(const Object& object, uint32_t logicId, CMChunk parameters)
        {
            if (object.id == 0 || object.id == Self || object.id == UINT32_MAX ||
                object.name.empty() || object.name.size() >= 64 || object.name.find('\0') != std::string::npos)
                throw std::invalid_argument("Invalid GameLogic object identity");
            CMChunk resource = CMChunk::Container(GenSub_Resource, 1);
            resource.insert(CMChunkResourceHeader::Build(object.id, 0x101, object.languageMask, 0, 0,
                                                         UINT32_MAX, object.name));
            auto& go = resource.insert(CMChunk::Container(GO_Header, 2));
            auto& info = go.insert(CMChunk::Container(GO_Type, 1)).insert(CMChunk::Leaf(GO_Type_Info, 18, {}));
            info.Append<uint32_t>(0x101);
            for (float value : object.transform)
                info.Append<float>(value);
            info.Append<uint32_t>(object.flags);
            info.Append<uint32_t>(object.parent);
            info.Append<uint32_t>(object.parentBone);
            info.Append<uint32_t>(object.linkedResource);

            auto& logic = go.insert(CMChunk::Container(GO_Logic, 3));
            auto& freq = logic.insert(CMChunk::Leaf(Logic_FrequencyParams, 2, {}));
            freq.Append<uint32_t>(logicId);
            for (unsigned i = 0; i < 2; ++i)
            {
                freq.Append<uint32_t>(0);
                freq.Append<uint32_t>(36);
                for (float value : {0.f, 0.f, 50.f, 0.f, 100.f, 0.f, 0.f})
                    freq.Append<float>(value);
            }
            freq.Append<float>(0);
            logic.insert(std::move(parameters));
            auto& refs = go.insert(CMChunk::Leaf(GenSub_RefResourceArray, 1, {}));
            if (object.logicReferenceIndex > object.references.size())
                throw std::invalid_argument("Invalid logic reference position");
            for (size_t i = 0; i <= object.references.size(); ++i)
            {
                if (i == object.logicReferenceIndex)
                {
                    refs.Append<uint32_t>(kCMResourceType_LogicCode);
                    refs.Append<uint32_t>(logicId);
                }
                if (i < object.references.size())
                {
                    refs.Append<uint32_t>(object.references[i].first);
                    refs.Append<uint32_t>(object.references[i].second);
                }
            }
            return resource;
        }

        inline uint32_t FloatBits(float value)
        {
            uint32_t bits;
            std::memcpy(&bits, &value, sizeof(bits));
            return bits;
        }
    }

    inline CMChunk Timer(const Object& object, float seconds, const std::vector<Event>& expired,
                         const std::vector<Event>& stopped = {}, bool showHud = false, bool alternateClock = false)
    {
        if (!std::isfinite(seconds) || seconds <= 0)
            throw std::invalid_argument("Timer requires a positive duration");
        detail::Parameters params(object.blockId, 36, 0xFB133BD8);
        params.Set(12, showHud);
        params.Set(16, detail::FloatBits(seconds));
        params.Events(20, expired);
        params.Events(24, stopped);
        params.Set(28, alternateClock);
        params.Array(32, 0);
        return detail::Resource(object, 0xCFDD3DEC, params.Finish());
    }

    inline CMChunk Counter(const Object& object, const std::vector<CounterStep>& steps,
                           const std::vector<Event>& increment = {}, const std::vector<Event>& decrement = {},
                           bool clamp = false, bool randomStart = false, uint32_t group = 1)
    {
        if (steps.empty())
            throw std::invalid_argument("Counter requires steps");
        detail::Parameters params(object.blockId, 36, 0x34327107);
        params.Events(12, increment);
        params.Events(16, decrement);
        params.Array(20, steps.size());
        params.Set(24, clamp);
        params.Set(28, randomStart);
        params.Set(32, group);
        const size_t start = params.Size();
        uint32_t previous = 0;
        for (const auto& step : steps)
        {
            if (step.threshold <= previous || step.threshold > INT32_MAX)
                throw std::invalid_argument("Counter requires increasing positive thresholds");
            previous = step.threshold;
            params.Header(20, 0x43978E3B); // IndexEvent
            params.leaf.Append<uint32_t>(step.threshold);
            params.leaf.Append<uint32_t>(0);
        }
        for (size_t i = 0; i < steps.size(); ++i)
            params.Events(start + 20 * i + 16, steps[i].actions);
        return detail::Resource(object, 0x36D900A1, params.Finish());
    }

    inline CMChunk MultiTimer(const Object& object, const std::vector<TimedStep>& steps,
                              float startSeconds = 0, bool countUp = true)
    {
        if (steps.empty() || !std::isfinite(startSeconds) || startSeconds < 0)
            throw std::invalid_argument("MultiTimer requires steps and a nonnegative start time");
        detail::Parameters params(object.blockId, 28, 0xDE80A40C);
        params.Set(12, detail::FloatBits(startSeconds));
        params.Set(16, countUp);
        params.Array(20, steps.size());
        for (const auto& step : steps)
        {
            if (!std::isfinite(step.time) || step.time < 0)
                throw std::invalid_argument("Invalid MultiTimer step time");
            params.Header(24, 0x9EFD3061); // TimedEvent
            params.leaf.Append<float>(step.time);
            params.leaf.Append<uint32_t>(0);
            params.leaf.Append<uint32_t>(step.frames);
        }
        for (size_t i = 0; i < steps.size(); ++i)
            params.Events(28 + 24 * i + 16, steps[i].actions);
        return detail::Resource(object, 0xB7DB783E, params.Finish());
    }
}
