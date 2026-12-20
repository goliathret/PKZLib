#pragma once

#include "GOEncounter.h"
#include <array>
#include <optional>

namespace GOEncounter
{
    // Host-side model of the EOT Xbox arena callbacks. IDs remain resource
    // IDs here. The host resolves live handles and delivers posted messages.
    class ArenaRuntime
    {
    public:
        enum class State { Idle, Pending, Running, Intermission, Finished };
        static constexpr uint32_t DrainMessage = 0x3F341F60;
        static constexpr uint32_t SpawnMessage = 0x0DD790B9;
        static constexpr uint32_t AddedMessage = 0xE14DD703;
        static constexpr uint32_t RemovedMessage = 0xB0385454;
        static constexpr uint32_t ResetSpawner = 0xA7C97DFD;
        static constexpr uint32_t Broadcast = 0xB03A44A9;
        static constexpr size_t Capacity = 16;

        struct Spawn
        {
            uint32_t target, owner, arena10, wave1C, wave18;
            uint8_t flag10 = 0;
            uint32_t field14 = 0, field18 = UINT32_MAX;
        };

        // PostDrain schedules a later Message(DrainMessage). Do not re-enter
        // the controller from callbacks. The posted activation path is used
        // when the wave was prepared via PreSpawn.
        struct Host
        {
            virtual ~Host() = default;
            virtual void SendAction(const Event&) = 0;
            virtual void PostDrain() = 0;
            virtual void Activate(Spawn request, bool posted) = 0;
            virtual bool IsKilled(uint32_t target) const = 0;
            virtual bool CanRespawn(uint32_t target) const = 0;
            virtual void SendMessage(uint32_t target, uint32_t message) = 0;
        };

        explicit ArenaRuntime(Arena arena, uint32_t owner)
            : data(std::move(arena)), ownerId(owner)
        {
            for (const auto& wave : data.waves)
                if (!std::isfinite(wave.delay) || !std::isfinite(wave.nextDelay))
                    throw std::invalid_argument("Non-finite wave time");
        }

        State CurrentState() const { return state; }
        size_t Started() const { return started; }
        size_t Queued() const { return queued; }
        size_t Dropped() const { return dropped; }
        int32_t Live() const { return live; }
        int32_t Removals() const { return removals; }
        float Remaining() const { return remaining; }

        void Reset(Host& host)
        {
            ForSpawners(host, ResetSpawner);
            started = head = queued = dropped = 0;
            live = removals = 0;
            remaining = 0;
            state = State::Idle;
        }

        void PreSpawn()
        {
            if (state != State::Idle || data.waves.empty())
                return;
            state = State::Pending;
            for (auto target : data.waves.front().spawners)
                Enqueue(target, data.waves.front());
        }

        void Start(Host& host)
        {
            if (state != State::Idle && state != State::Pending)
                return;
            if (data.waves.empty())
                return Stop(host);
            Dispatch(host, data.actions24);
            BeginWave(host);
        }

        void Stop(Host& host)
        {
            if (state == State::Finished)
                return;
            state = State::Finished;
            Dispatch(host, data.actions20);
        }

        // 0x880BCEE0. The game refreshes the activation gate on 0x5D3D2690.
        bool HandleAction(GOTrigger::Action action, Host& host)
        {
            using Action = GOTrigger::Action;
            switch (action)
            {
            case Action::PreSpawnArena:
                if (!activationEnabled) return false;
                PreSpawn();
                break;
            case Action::StartArena:
                if (!activationEnabled) return false;
                Start(host);
                break;
            case Action::StopArena:
                Stop(host);
                break;
            case Action::DeactivateArena:
                if (state == State::Running || state == State::Intermission)
                    Stop(host);
                Reset(host);
                break;
            case Action::ResetArena:
                Reset(host);
                break;
            default: return false;
            }
            return true;
        }

        // 0x880BD120. Enemy notifications are independent of spawner
        // activations. A spawn request alone never increments the live count.
        bool Message(uint32_t id, Host& host)
        {
            switch (id)
            {
            case DrainMessage:
                if (queued)
                {
                    const Spawn request = queue[head];
                    head = (head + 1) % Capacity;
                    --queued;
                    if (!host.IsKilled(request.target))
                        host.Activate(request, false);
                }
                break;
            case AddedMessage:
                if (live == INT32_MAX)
                    throw std::overflow_error("Arena live count overflow");
                ++live;
                break;
            case RemovedMessage:
                if (live == INT32_MIN || removals == INT32_MAX)
                    throw std::overflow_error("Arena removal count overflow");
                --live;
                ++removals;
                break;
            case 0x5D3D2690: activationEnabled = state != State::Finished; break;
            case 0x2DE0D24C: Reset(host); break;
            case 0xB22796AE: ForSpawners(host, Broadcast); break;
            default: return false;
            }
            return true;
        }

        // 0x880BD448 and 0x880BDBC8. At most one transition per update.
        void Update(uint32_t frame, float dt, Host& host)
        {
            if (!std::isfinite(dt) || dt < 0)
                throw std::invalid_argument("Invalid arena time step");
            if (state == State::Idle || state == State::Finished)
                return;
            if (queued && postedFrame != frame)
            {
                postedFrame = frame;
                host.PostDrain();
            }
            if (state == State::Pending)
                return;
            if (state == State::Intermission)
            {
                if (remaining > 0)
                    remaining -= dt;
                if (remaining > 0 || queued)
                    return;
                if (started < data.waves.size())
                    BeginWave(host);
                else if (!live)
                    Stop(host);
                return;
            }
            if (queued)
                return;
            const auto& wave = data.waves[started - 1];
            if (remaining > 0)
                remaining -= dt;
            if (data.field1C)
            {
                // The guest tests the removal count once before the loop.
                if (removals > 0)
                    for (auto target : wave.spawners)
                        if (!host.IsKilled(target) && host.CanRespawn(target))
                        {
                            --removals;
                            Enqueue(target, wave);
                            host.SendMessage(target, ResetSpawner);
                        }
                return;
            }
            const int32_t threshold = wave.endEnemyCount;
            const bool timeout = wave.delay > 0 && remaining <= 0;
            const bool reached = threshold > 0 ? removals >= threshold : threshold == 0 && live == 0;
            if (!timeout && !reached)
                return;
            Dispatch(host, wave.end);
            if (!timeout)
                removals = threshold > 0 ? removals - threshold : 0;
            remaining = wave.nextDelay;
            state = State::Intermission;
        }

    private:
        Arena data;
        uint32_t ownerId;
        State state = State::Idle;
        bool activationEnabled = true;
        std::array<Spawn, Capacity> queue{};
        size_t started = 0, head = 0, queued = 0, dropped = 0;
        int32_t live = 0, removals = 0;
        float remaining = 0;
        std::optional<uint32_t> postedFrame;

        static void Dispatch(Host& host, const std::vector<Event>& events)
        {
            for (const auto& event : events)
                if (event.target != UINT32_MAX)
                    host.SendAction(event);
        }

        Spawn Request(uint32_t target, const Arena::Wave& wave) const
        {
            return {target, ownerId, data.field10, wave.field1C, wave.field18};
        }

        void Enqueue(uint32_t target, const Arena::Wave& wave)
        {
            if (queued == Capacity)
            {
                ++dropped;
                return;
            }
            queue[(head + queued) % Capacity] = Request(target, wave);
            ++queued;
        }

        void BeginWave(Host& host)
        {
            const bool prepared = state == State::Pending;
            const auto& wave = data.waves.at(started);
            Dispatch(host, wave.start);
            for (auto target : wave.spawners)
            {
                if (!prepared)
                    Enqueue(target, wave);
                else if (!host.IsKilled(target))
                    host.Activate(Request(target, wave), true);
            }
            ++started;
            remaining = wave.delay;
            state = State::Running;
        }

        void ForSpawners(Host& host, uint32_t message) const
        {
            for (const auto& wave : data.waves)
                for (auto target : wave.spawners)
                    if (!host.IsKilled(target))
                        host.SendMessage(target, message);
        }
    };
}
