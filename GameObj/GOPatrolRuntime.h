#pragma once

#include "GOEnemy.h"

namespace GOEncounter
{
    // Xbox BaseEnemy patrol callbacks. The engine schedules state entry after
    // ChangeState. Point lookup uses live handles, link IDs use type 0x108.
    class PatrolRuntime
    {
    public:
        enum State : uint32_t { Aggressive = 7, Idle = 33, Move = 34, AtPoint = 35 };
        struct Host : EnemyRuntime::Host
        {
            virtual const PatrolPoint& Point(uint32_t handle) const = 0;
            virtual uint32_t ResolveWorldObject(uint32_t id) = 0;
            virtual uint32_t ResolveAnimation(uint32_t id) = 0;
            virtual uint32_t Draw(uint32_t total) = 0;
            virtual void SendAction(const Event&) = 0;
            virtual void RequestPath(uint32_t handle) = 0;
            virtual void BeginLook(uint32_t handle) = 0;
            virtual void UpdateLook(float dt) = 0;
            virtual void PlayIdle(float blend) = 0;
            virtual void PlayAnimation(uint32_t handle, uint32_t flags, float blend) = 0;
            virtual bool Completed(uint32_t animation) const = 0;

            uint32_t ReadPatrolPoint(uint32_t handle) override
            {
                return handle == UINT32_MAX ? 0 : Point(handle).ActionMask();
            }
        };

        explicit PatrolRuntime(EnemyRuntime& enemy) : enemy(enemy) {}

        // 0x880DFD38 dispatches response +0x20 to walk or teleport.
        static bool UsesTeleport(const PatrolPoint& point) { return point.field28 == 0; }

        // 0x880DF7E0. A nonzero mode takes precedence over queued commands.
        void Reached(Host& host)
        {
            const auto& point = host.Point(enemy.patrolHandle);
            for (const auto& action : point.onMessage7A3B4EA9)
                if (action.target != UINT32_MAX)
                    host.SendAction(action);
            if (point.mode)
                host.ChangeState(AtPoint, 2);
            else if (!enemy.DrainOne(host))
            {
                if (Advance(host))
                    host.RequestPath(enemy.patrolHandle);
                else
                    host.ChangeState(Idle, 2);
            }
        }

        // 0x880E0440. Load the three animation slots from message 0x74B77961.
        void EnterEvent(Host& host)
        {
            const auto& point = host.Point(enemy.patrolHandle);
            elapsed = 0;
            active = UINT32_MAX;
            next = 0;
            const auto target = ReadInfo(point, host);
            switch (point.mode)
            {
            case 1: host.PlayIdle(0.2f); break;
            case 2:
                if (clips[0].animation == UINT32_MAX)
                    host.PlayIdle(0.2f);
                else
                    PlayNext(host);
                break;
            case 3:
                if (target != UINT32_MAX)
                    host.SetAttackTarget(target);
                host.ChangeState(Aggressive, 2);
                break;
            }
            if (looking)
                host.BeginLook(enemy.patrolHandle);
        }

        // 0x880E0620. The Xbox non-mode-1 branch tests the address of the
        // flags array (addic. r11,r31,0x994), so live instances test time too.
        void UpdateEvent(float dt, Host& host)
        {
            if (!std::isfinite(dt) || dt < 0)
                throw std::invalid_argument("Invalid patrol time step");
            elapsed += dt;
            if (looking)
                host.UpdateLook(dt);
            if (duration > 0.000001f && elapsed >= duration)
            {
                if (!Advance(host))
                {
                    host.ChangeState(Aggressive, 2);
                    return;
                }
                host.ChangeState(Move, 2);
            }
            if (active != UINT32_MAX && host.Completed(active))
            {
                if (next < clips.size() && clips[next].animation && clips[next].animation != UINT32_MAX)
                    PlayNext(host);
                else if (elapsed < duration)
                {
                    active = UINT32_MAX;
                    host.PlayIdle(0);
                }
                else
                {
                    Advance(host);
                    host.ChangeState(Move, 2);
                }
            }
            enemy.DrainOne(host);
        }

    private:
        EnemyRuntime& enemy;
        std::array<PatrolPoint::Animation, 3> clips{};
        size_t next = 0;
        uint32_t active = UINT32_MAX;
        float duration = 0, elapsed = 0;
        bool looking = false;

        uint32_t ReadInfo(const PatrolPoint& point, Host& host)
        {
            if (point.animations.size() > clips.size() || !std::isfinite(point.duration))
                throw std::invalid_argument("Invalid patrol event");
            duration = point.duration;
            looking = point.flag != 0;
            clips.fill({0, UINT32_MAX});
            const auto target = point.lookAt == UINT32_MAX ? UINT32_MAX : host.ResolveWorldObject(point.lookAt);
            for (size_t i = point.animations.size(); i-- > 0;)
                clips[i] = {point.animations[i].flag, host.ResolveAnimation(point.animations[i].animation)};
            return target;
        }

        void PlayNext(Host& host)
        {
            const auto& clip = clips[next++];
            active = clip.animation;
            host.PlayAnimation(active, clip.flag ? 1 : 24, 0.15f);
        }

        bool Advance(Host& host)
        {
            const auto& point = host.Point(enemy.patrolHandle);
            const auto total = point.TotalWeight();
            const auto draw = total ? host.Draw(total) : 0;
            if (total && (!draw || draw > total))
                throw std::invalid_argument("Patrol draw outside [1,total]");
            const auto id = point.NextPoint(draw);
            enemy.patrolHandle = id == UINT32_MAX ? UINT32_MAX : host.ResolveWorldObject(id);
            if (enemy.patrolHandle == UINT32_MAX)
                return false;
            // The new response is already visible to same-frame animation completion.
            ReadInfo(host.Point(enemy.patrolHandle), host);
            enemy.patrolFlag = (host.ReadPatrolPoint(enemy.patrolHandle) & 1) != 0;
            return true;
        }
    };
}
