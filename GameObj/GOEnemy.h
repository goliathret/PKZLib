#pragma once

#include "GOEncounter.h"

namespace GOEncounter
{
    struct EnemyExtraData
    {
        static constexpr uint32_t kClassId = 0x865EDC44;
        static constexpr uint32_t kGruntClassId = 0x28F8F2D4;
        struct Grunt
        {
            uint32_t primary = UINT32_MAX, common = UINT32_MAX, secondary = UINT32_MAX;
            uint32_t primaryWeight = 0, secondaryWeight = 0, silentWeight = 0;
            uint32_t primary1 = UINT32_MAX, primary2 = UINT32_MAX;
            uint32_t secondary1 = UINT32_MAX, secondary2 = UINT32_MAX;

            uint32_t Total() const
            {
                const uint64_t sum = uint64_t(primaryWeight) + secondaryWeight + silentWeight;
                if (sum > INT32_MAX)
                    throw std::invalid_argument("Invalid grunt weights");
                return static_cast<uint32_t>(sum);
            }

            struct Playback { uint32_t variant, common; };
            std::optional<Playback> Select(uint32_t index, uint32_t draw, bool forced) const
            {
                const auto total = Total();
                if (draw && draw >= total)
                    throw std::invalid_argument("Grunt draw outside weight range");
                const bool first = forced || draw < primaryWeight;
                if (!first && draw >= primaryWeight + secondaryWeight)
                    return std::nullopt;
                const uint32_t variants[] = {first ? primary : secondary, first ? primary1 : secondary1,
                                             first ? primary2 : secondary2};
                return Playback{index < 3 ? variants[index] : UINT32_MAX, common};
            }
        };

        uint32_t enemyClass = 0;
        std::vector<Grunt> grunts;

        CMChunk BuildParameters(uint32_t id = GOTrigger::kPrivateBlock) const
        {
            Parameters p(id, 20, kClassId);
            p.Array(12, grunts.size());
            p.Set(16, enemyClass);
            for (const auto& g : grunts)
            {
                p.Header(52, kGruntClassId);
                for (auto value : {g.primary, g.common, g.secondary, g.primaryWeight, g.secondaryWeight,
                                   g.silentWeight, g.primary1, g.primary2, g.secondary1, g.secondary2})
                    p.leaf.Append<uint32_t>(value);
            }
            return p.Finish();
        }

        static EnemyExtraData Load(const CMChunk& block)
        {
            detail::Reader r(block, 20, kClassId);
            EnemyExtraData result;
            result.enemyClass = r.Read(16);
            r.Array(12, 52, kGruntClassId, [&](size_t at) {
                result.grunts.push_back({r.Read(at+12), r.Read(at+16), r.Read(at+20), r.Read(at+24),
                    r.Read(at+28), r.Read(at+32), r.Read(at+36), r.Read(at+40), r.Read(at+44), r.Read(at+48)});
            });
            detail::Verify(block, result.BuildParameters(r.Id()));
            return result;
        }
    };

    class EnemyRuntime
    {
    public:
        enum State : uint32_t
        {
            Aggressive = 7, Idle = 33, Move = 34, AtPoint = 35,
            Attack3State = 95, Attack1State = 98, Attack2State = 101
        };
        static constexpr uint32_t kActionLayer = 2;
        enum class Handler { Base, Attack12, Attack3 };
        struct Host
        {
            virtual ~Host() = default;
            virtual uint32_t ResolveObject(uint32_t id) = 0;
            virtual uint32_t DefaultAttackTarget() const = 0;
            virtual void SetAttackTarget(uint32_t handle) = 0;
            virtual uint32_t ReadPatrolPoint(uint32_t handle) = 0;
            virtual uint32_t CurrentState(uint32_t layer) const = 0;
            virtual void RefreshPatrol() = 0;
            virtual void ChangeState(uint32_t state, uint32_t layer) = 0;
            virtual void Signal(uint32_t message) = 0;
            virtual void PlayGrunt(uint32_t index, bool forced) = 0;
            virtual void PlayMaterial(uint32_t material, uint32_t animation, bool flag) = 0;
            virtual void StopMaterial(uint32_t material) = 0;
        };
        struct Shared { uint32_t corpseCounter = 0; };
        static constexpr size_t kQueueCapacity = 5;

        explicit EnemyRuntime(uint32_t type, Handler handler = Handler::Base)
            : enemyClass(type), handler(handler) {}

        static uint32_t Group(uint32_t type)
        {
            static constexpr uint8_t groups[40] = {
                18,0,1,2,3,4,18,5,3,6, 7,7,8,9,11,4,11,12,16,16,
                13,14,16,15,17,17,9,5,6,12, 17,3,3,3,3,7,7,7,7,13
            };
            return type < 40 ? groups[type] : 18;
        }

        size_t Queued() const { return count; }
        size_t Dropped() const { return dropped; }
        bool Invincible() const { return invincible; }
        bool HoldFlag() const { return holdFlag; }
        uint32_t patrolHandle = UINT32_MAX;
        bool patrolFlag = false;
        uint32_t fieldAD8 = 0;
        uint32_t flags110 = 0;
        uint8_t field94 = 0;

        bool HandleAction(const Event& event, Shared& shared, Host& host)
        {
            using GOTrigger::Action;
            const auto& w = event.words;
            auto require = [&](size_t n) {
                if (w.size() != n || event.camera)
                    throw std::invalid_argument("Invalid enemy action arguments");
            };
            switch (event.action)
            {
            case Action::AttackPatrolPoint:
                require(2);
                if (w[0] >= 1 && w[0] <= 3)
                    Push(static_cast<Kind>(w[0]), w[1] == UINT32_MAX ? host.DefaultAttackTarget() : host.ResolveObject(w[1]));
                break;
            case Action::GoToPatrolPoint:
            case Action::PatrolPointEventGoAggressive:
                require(1);
                Push(event.action == Action::GoToPatrolPoint ? Kind::Patrol : Kind::Aggressive, host.ResolveObject(w[0]));
                break;
            case Action::GoAggressive:
                require(0);
                Push(Kind::Aggressive, UINT32_MAX);
                if (Group(enemyClass) == 8)
                    host.Signal(0xBF46CE3B);
                break;
            case Action::BeInvincible:
                require(0);
                invincible = true;
                break;
            case Action::ToggleHoldPosition:
                require(1);
                holdFlag = w[0] == 0;
                if (!holdFlag && (flags110 & 0x200000) && field94)
                    host.ChangeState(Aggressive, kActionLayer);
                break;
            case Action::ForceHideAllCorpses:
                require(0);
                fieldAD8 = 0;
                if (shared.corpseCounter < 10)
                    shared.corpseCounter = 11;
                break;
            case Action::TryPlayGrunt:
                require(1);
                host.PlayGrunt(w[0], true);
                break;
            case Action::PlayEnemyMatAnimFX:
                require(3);
                host.PlayMaterial(w[0], w[1], w[2] != 0);
                break;
            case Action::StopEnemyMatAnimFX:
                require(1);
                host.StopMaterial(w[0]);
                break;
            default: return false;
            }
            return true;
        }

        bool DrainOne(Host& host)
        {
            if (!count)
                return false;
            const auto cmd = queue[head];
            head = (head + 1) % kQueueCapacity;
            --count;
            if (cmd.kind == Kind::Patrol)
            {
                patrolHandle = cmd.target;
                patrolFlag = (host.ReadPatrolPoint(cmd.target) & 1) != 0;
                if (host.CurrentState(kActionLayer) == Move)
                    host.RefreshPatrol();
                host.ChangeState(Move, kActionLayer);
            }
            else if (cmd.kind == Kind::Aggressive)
                host.ChangeState(Aggressive, kActionLayer);
            else if (handler == Handler::Attack12 && cmd.kind == Kind::Attack1 && enemyClass == 3)
                Attack(host, cmd.target, Attack1State);
            else if (handler == Handler::Attack12 && cmd.kind == Kind::Attack2 && Group(enemyClass) == 3)
                Attack(host, cmd.target, Attack2State);
            else if (handler == Handler::Attack3 && cmd.kind == Kind::Attack3 && Group(enemyClass) == 4)
                Attack(host, cmd.target, Attack3State);
            return true;
        }

    private:
        enum class Kind { Attack1 = 1, Attack2, Attack3, Patrol, Aggressive };
        struct Command
        {
            Kind kind;
            uint32_t target;
        };
        uint32_t enemyClass;
        Handler handler;
        bool invincible = false, holdFlag = false;
        std::array<Command, kQueueCapacity> queue{};
        size_t head = 0, count = 0, dropped = 0;

        void Push(Kind kind, uint32_t target)
        {
            if (count == kQueueCapacity)
            {
                ++dropped;
                return;
            }
            queue[(head + count) % kQueueCapacity] = {kind, target};
            ++count;
        }

        static void Attack(Host& host, uint32_t target, State state)
        {
            host.SetAttackTarget(target);
            host.ChangeState(state, kActionLayer);
        }
    };
}
