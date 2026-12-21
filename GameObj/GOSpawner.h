#pragma once

#include "GOArenaRuntime.h"

namespace GOEncounter
{
    // EOT Spawner v6 has five independently addressed EventBlock arrays.
    struct Spawner
    {
        static constexpr uint32_t ClassId = 0x32018E95;
        static constexpr uint32_t LogicId = 0xA168726B;
        static constexpr uint32_t VersatileLogicId = 0xCE03C4D2;

        uint32_t field0C = 0, animation = UINT32_MAX, target = UINT32_MAX;
        uint32_t object18 = UINT32_MAX, preAnimation = UINT32_MAX, preAnimationMode = 0, templateObject = UINT32_MAX;
        std::vector<Event> onRemoved, onSpawn;
        uint32_t enemyClass = 0, object34 = UINT32_MAX, object38 = UINT32_MAX;
        std::vector<Event> onPreSpawn;
        uint32_t field40 = 1, field44 = 1, field48 = 0, animationMode = 0, replaceActive = 0;
        std::vector<Event> onMessage4986C308, onMessage6AD3BAEC;

        // Xbox 0x880C4910 calls 0x880C3310, 0x880C37C8 and 0x880C3CF0.
        // The first ID uses object type 0x102. Both other IDs use type 21.
        struct ChildResources
        {
            uint32_t prototype, resourceA, resourceB;
        };

        static std::optional<ChildResources> LookupChild(uint32_t type)
        {
            switch (type)
            {
            case 1: return ChildResources{0x622A4AD2, 0xEA44E570, 0x7FA5D8AF};
            case 2: return ChildResources{0x622A4AD2, 0x3F44B6B2, 0x740BB82D};
            case 3: return ChildResources{0x622A4AD2, 0x4E6D2AED, 0xB09157F0};
            case 4: return ChildResources{0x622A4AD2, 0xB91FFBE7, 0x84ADE1A8};
            case 5: return ChildResources{0x299DFE02, 0x2C17F190, 0x3B01396D};
            case 7: return ChildResources{0x622A4AD2, 0xDCBD5F87, 0x0FECC3BE};
            case 8: return ChildResources{0x622A4AD2, 0x9347CE33, 0xF37FB892};
            case 9: return ChildResources{0x622A4AD2, 0x01A62C53, 0x23B43E38};
            case 10: return ChildResources{0x622A4AD2, 0x4CCC5FFF, 0xA018F297};
            case 11: return ChildResources{0x622A4AD2, 0x5261F44B, 0x5074D45A};
            case 12: return ChildResources{0x04169A50, 0xAD4F3650, 0xF5FB3868};
            case 13: return ChildResources{0x622A4AD2, 0xC26E8191, 0x721F9769};
            case 14: return ChildResources{0xCBABC967, 0xF8928273, 0x2D7F6639};
            case 15: return ChildResources{0x299DFE02, 0x3C7F434F, 0x18CE2275};
            case 16: return ChildResources{0xCBABC967, 0x05A875FE, 0x2D7F6639};
            case 17: return ChildResources{0x0BF3EB86, 0xC071DCA5, 0xDCEF4BC8};
            case 20: return ChildResources{0x8B70EC8D, 0x022B1534, 0x560D48DD};
            case 21: return ChildResources{0x8B70EC8D, 0x3F8A4BF4, 0x1124DEC1};
            case 23: return ChildResources{0xF892A80E, 0xF9006A89, 0xC7DC0FAE};
            case 24: return ChildResources{0x622A4AD2, 0xBAD1DB6C, 0x58B3C8CC};
            case 25: return ChildResources{0x622A4AD2, 0xC78D14BB, 0x9D113969};
            case 26: return ChildResources{0x622A4AD2, 0xE9CE5908, 0x5A94D77C};
            case 27: return ChildResources{0x622A4AD2, 0x3BE2279A, 0xAE5EB1F3};
            case 28: return ChildResources{0x622A4AD2, 0x2DED3AF5, 0x2F3DBC4D};
            case 29: return ChildResources{0x0BF3EB86, 0x9B0067CB, 0x7B223C94};
            case 30: return ChildResources{0x622A4AD2, 0x20F1B48E, 0xE9F6BF4B};
            case 31: return ChildResources{0x622A4AD2, 0xE4D91CC3, 0xF37FB892};
            case 32: return ChildResources{0x622A4AD2, 0x7F7C50AC, 0xF37FB892};
            case 33: return ChildResources{0x622A4AD2, 0xCE812917, 0x84ADE1A8};
            case 34: return ChildResources{0x622A4AD2, 0x55246578, 0x84ADE1A8};
            case 35: return ChildResources{0x622A4AD2, 0x3B528D0F, 0xA018F297};
            case 36: return ChildResources{0x622A4AD2, 0xA0F7C160, 0xA018F297};
            case 37: return ChildResources{0x622A4AD2, 0x25FF26BB, 0x5074D45A};
            case 38: return ChildResources{0x622A4AD2, 0xBE5A6AD4, 0x5074D45A};
            case 39: return ChildResources{0x8B70EC8D, 0x4DF196BF, 0x560D48DD};
            default: return std::nullopt;
            }
        }

        struct SpawnObjects
        {
            uint32_t target, object18, object34, object38;
        };

        // Xbox 0x880C4A70. Keep resource IDs until the host resolves handles.
        SpawnObjects Resolve(const ArenaRuntime::Spawn& request) const
        {
            return {target == UINT32_MAX ? request.arena10 : target, object18,
                    request.wave1C == UINT32_MAX ? object34 : request.wave1C,
                    request.wave18 == UINT32_MAX ? object38 : request.wave18};
        }

        CMChunk BuildParameters(uint32_t id = GOTrigger::PrivateBlock) const
        {
            Parameters p(id, 92, ClassId);
            p.Set(12, field0C);
            p.Set(16, animation);
            p.Set(20, target);
            p.Set(24, object18);
            p.Set(28, preAnimation);
            p.Set(32, preAnimationMode);
            p.Set(36, templateObject);
            p.Events(40, onRemoved);
            p.Events(44, onSpawn);
            p.Set(48, enemyClass);
            p.Set(52, object34);
            p.Set(56, object38);
            p.Events(60, onPreSpawn);
            p.Set(64, field40);
            p.Set(68, field44);
            p.Set(72, field48);
            p.Set(76, animationMode);
            p.Set(80, replaceActive);
            p.Events(84, onMessage4986C308);
            p.Events(88, onMessage6AD3BAEC);
            return p.Finish();
        }

        static Spawner Load(const CMChunk& block)
        {
            detail::Reader r(block, 92, ClassId);
            Spawner s;
            s.field0C = r.Read(12);
            s.animation = r.Read(16);
            s.target = r.Read(20);
            s.object18 = r.Read(24);
            s.preAnimation = r.Read(28);
            s.preAnimationMode = r.Read(32);
            s.templateObject = r.Read(36);
            s.onRemoved = r.Events(40);
            s.onSpawn = r.Events(44);
            s.enemyClass = r.Read(48);
            s.object34 = r.Read(52);
            s.object38 = r.Read(56);
            s.onPreSpawn = r.Events(60);
            s.field40 = r.Read(64);
            s.field44 = r.Read(68);
            s.field48 = r.Read(72);
            s.animationMode = r.Read(76);
            s.replaceActive = r.Read(80);
            s.onMessage4986C308 = r.Events(84);
            s.onMessage6AD3BAEC = r.Events(88);
            detail::Verify(block, s.BuildParameters(r.Id()));
            return s;
        }

        CMChunk BuildResource(const Object& object, uint32_t logicId = LogicId) const
        {
            return GOTrigger::detail::Resource(object, logicId, BuildParameters(object.blockId));
        }
    };

    // Xbox 0x880C5AC0. The host owns child handles and the posted message queue.
    class SpawnerRuntime
    {
    public:
        struct Host
        {
            virtual ~Host() = default;
            virtual uint32_t CreateChild(uint32_t enemyClass) = 0;
            virtual void ActivateChild(uint32_t child, const Spawner&, const ArenaRuntime::Spawn&,
                                       bool prepared) = 0;
            virtual void SendAction(const Event&) = 0;
            virtual void Notify(uint32_t target, uint32_t message, bool posted) = 0;
            virtual bool IsKilled(uint32_t child) const = 0;
            virtual bool ChildAllowsRespawn(uint32_t child) const = 0;
        };

        explicit SpawnerRuntime(Spawner params) : data(std::move(params)) {}

        uint32_t Child() const { return child; }
        bool Active() const { return active; }
        bool Prepared() const { return prepared; }

        // Query 0x61A7752F. The child query 0x1CD23490 defaults to true.
        bool CanRespawn(const Host& host) const
        {
            return child != UINT32_MAX && active && (host.IsKilled(child) || host.ChildAllowsRespawn(child));
        }

        void Activate(const ArenaRuntime::Spawn& request, Host& host)
        {
            if (data.replaceActive && active)
                ClearChild();
            owner = request.owner;
            SpawnChild(request, host);
        }

        // The host delivers posted self messages later through DeliverSelf.
        // Share one FrameQueue among all spawners on the same game clock.
        struct FrameQueue
        {
            uint64_t last = 0;
            uint64_t Reserve(uint64_t frame)
            {
                if (last == UINT64_MAX)
                    throw std::overflow_error("Spawner frame queue exhausted");
                return last = frame > last ? frame : last + 1;
            }
        };

        struct ActionHost : Host
        {
            virtual float RandomDelay() = 0;
            // 0x880C53B8 and deeot Spawner::IsOffCamera. True when a unit
            // sphere at this spawner is outside the controlled camera frustum.
            virtual bool PositionAllowsSpawn() const = 0;
            virtual uint32_t DefaultTarget() const = 0;
            virtual void PostSelf(uint32_t message) = 0;
            virtual void PostChild(uint32_t child, uint32_t message, unsigned delay) = 0;
            virtual bool ForwardAction(uint32_t child, const Event&) = 0;
        };

        enum class State : uint16_t
        {
            DelaySpawn = 0, WaitSpawn = 1, DelayPrepare = 2, CheckPosition = 3,
            WaitPrepare = 4, Idle = 0xFFFF
        };
        static constexpr uint32_t SpawnSelf = 0x7E28C709;
        static constexpr uint32_t PrepareSelf = 0x0D1B272A;
        State CurrentState() const { return state; }

        // Xbox 0x880C5488. Invoke at the state transition boundary.
        bool HandleAction(const Event& event, uint64_t frame, FrameQueue& queue, ActionHost& host)
        {
            using GOTrigger::Action;
            switch (event.action)
            {
            case Action::StartSpawner:
            case Action::PreSpawnSpawner:
            {
                const bool prepare = event.action == Action::PreSpawnSpawner;
                if (!prepare && state == State::WaitSpawn)
                    return false;
                if (prepare && (state == State::DelayPrepare || state == State::CheckPosition ||
                                state == State::WaitPrepare))
                    return true;
                if (data.replaceActive && active)
                    ClearChild();
                // +0C takes precedence over the random delay for normal starts.
                if (prepare)
                    next = data.field48 ? State::DelayPrepare : State::WaitPrepare;
                else
                    next = data.field48 && !data.field0C ? State::DelaySpawn : State::WaitSpawn;
                Enter(data.field0C ? State::CheckPosition : next, frame, queue, host);
                return true;
            }
            case Action::KillEnemy:
            case Action::DespawnEnemy:
                if (child != UINT32_MAX && !host.IsKilled(child))
                    host.PostChild(child, event.action == Action::KillEnemy ? 0x51DBDB79 : 0x31BCBBDD, 2);
                return true;
            case Action::RegisterSpiderSenseSpawner:
            case Action::UnregisterSpiderSenseSpawner:
                host.Notify(child, event.action == Action::RegisterSpiderSenseSpawner ?
                            0x525F1BDC : 0x018E0734, false);
                return true;
            case Action::AttackPatrolPoint:
            case Action::ForceHideAllCorpses:
            case Action::BeInvincible:
            case Action::ToggleHoldPosition:
            case Action::TryPlayGrunt:
            case Action::GoAggressive:
            case Action::PlayEnemyMatAnimFX:
            case Action::StopEnemyMatAnimFX:
            case Action::GoToPatrolPoint:
                // 0x3786C39D passes the original event and returns the child's result.
                return child != UINT32_MAX && !host.IsKilled(child) && host.ForwardAction(child, event);
            default: return false;
            }
        }

        void Tick(float seconds, uint64_t frame, FrameQueue& queue, ActionHost& host)
        {
            if (!std::isfinite(seconds) || seconds < 0)
                throw std::invalid_argument("Invalid spawner delta");
            switch (state)
            {
            case State::DelaySpawn:
            case State::DelayPrepare:
                remaining -= seconds;
                if (remaining < 0)
                    Enter(state == State::DelaySpawn ? State::WaitSpawn : State::WaitPrepare, frame, queue, host);
                break;
            case State::CheckPosition:
                remaining -= seconds;
                if (remaining < 0)
                {
                    remaining = 0.5f;
                    if (host.PositionAllowsSpawn())
                        Enter(next, frame, queue, host);
                }
                break;
            case State::WaitSpawn:
                if (frame > reserved)
                {
                    host.PostSelf(SpawnSelf);
                    state = State::Idle;
                }
                break;
            case State::WaitPrepare:
                // Unlike state 1, callback 0x880C4848 does not request an exit.
                if (frame > reserved)
                    host.PostSelf(PrepareSelf);
                break;
            case State::Idle: break;
            }
        }

        bool DeliverSelf(uint32_t message, ActionHost& host)
        {
            if (message != SpawnSelf && message != PrepareSelf)
                return Message(message, host);
            const bool prepare = message == PrepareSelf;
            if (active || (prepare && prepared))
                return true;
            if (data.target == UINT32_MAX)
                data.target = host.DefaultTarget();
            ArenaRuntime::Spawn request{UINT32_MAX, owner, data.target, UINT32_MAX, UINT32_MAX};
            request.field14 = prepare ? 1 : 0;
            SpawnChild(request, host);
            return true;
        }

        bool Message(uint32_t message, Host& host)
        {
            switch (message)
            {
            case ArenaRuntime::ResetSpawner:
                ClearChild();
                owner = UINT32_MAX;
                // 0x880C4428 resets the frame and destination, not the current state.
                reserved = 0;
                next = State::WaitSpawn;
                break;
            case 0x0C8862C2:
                if (active)
                {
                    host.Notify(child, ArenaRuntime::ResetSpawner, false);
                    child = UINT32_MAX;
                    active = false;
                }
                break;
            case 0x00F0810B:
                Dispatch(host, data.onRemoved);
                if (owner != UINT32_MAX)
                    host.Notify(owner, ArenaRuntime::RemovedMessage, false);
                break;
            case 0x4986C308: Dispatch(host, data.onMessage4986C308); break;
            case 0x6AD3BAEC: Dispatch(host, data.onMessage6AD3BAEC); break;
            default: return false;
            }
            return true;
        }

    private:
        Spawner data;
        uint32_t child = UINT32_MAX, owner = UINT32_MAX;
        bool active = false, prepared = false;

        State state = State::Idle, next = State::WaitSpawn;
        uint64_t reserved = 0;
        float remaining = 0;

        void Enter(State target, uint64_t frame, FrameQueue& queue, ActionHost& host)
        {
            if (target == State::WaitSpawn || target == State::WaitPrepare)
                reserved = queue.Reserve(frame);
            else if (target == State::CheckPosition)
                remaining = 0.5f;
            else
            {
                const float delay = host.RandomDelay();
                if (!std::isfinite(delay) || delay < 0 || delay > 2)
                    throw std::invalid_argument("Expected spawner delay in [0,2]");
                remaining = delay;
            }
            state = target;
        }

        void SpawnChild(const ArenaRuntime::Spawn& request, Host& host)
        {
            const bool prepare = request.field14 == 1;
            if (request.field14 > 1 || active || (prepare && prepared))
                return;
            if (child == UINT32_MAX)
                child = host.CreateChild(data.enemyClass);
            if (child == UINT32_MAX)
                throw std::runtime_error("Spawner host could not create a child");
            const bool useTemplate = data.templateObject != UINT32_MAX;
            if (prepare && !useTemplate && data.preAnimation == UINT32_MAX)
                return;

            const bool alreadyCounted = prepared;
            host.ActivateChild(child, data, request, prepared);
            if (prepare)
            {
                prepared = true;
                Dispatch(host, data.onPreSpawn);
            }
            else
            {
                if (!useTemplate)
                    Dispatch(host, data.onSpawn);
                active = true;
            }
            if (!alreadyCounted && owner != UINT32_MAX)
                host.Notify(owner, ArenaRuntime::AddedMessage, true);
        }

        void ClearChild()
        {
            child = UINT32_MAX;
            active = prepared = false;
        }

        static void Dispatch(Host& host, const std::vector<Event>& events)
        {
            for (const auto& event : events)
                if (event.target != UINT32_MAX)
                    host.SendAction(event);
        }
    };
}
