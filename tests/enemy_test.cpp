#include "GameObj/GOEnemy.h"
#include "GameObj/GOSpawner.h"

using namespace GOEncounter;
using A = GOTrigger::Action;
using R = EnemyRuntime;

static void Check(bool ok)
{
    if (!ok)
        throw std::runtime_error("Enemy replay mismatch");
}

struct Host : R::Host
{
    uint32_t target = 0, state = 0, refreshed = 0, signal = 0, grunt = 0, material = 0;
    uint32_t ResolveObject(uint32_t id) override { return id + 100; }
    uint32_t DefaultAttackTarget() const override { return 55; }
    void SetAttackTarget(uint32_t handle) override { target = handle; }
    uint32_t ReadPatrolPoint(uint32_t handle) override { return handle & 1; }
    uint32_t CurrentState(uint32_t layer) const override { Check(layer == 2); return state; }
    void RefreshPatrol() override { ++refreshed; }
    void ChangeState(uint32_t value, uint32_t layer) override { Check(layer == 2); state = value; }
    void Signal(uint32_t message) override { signal = message; }
    void PlayGrunt(uint32_t index, bool forced) override { Check(forced); grunt = index; }
    void PlayMaterial(uint32_t id, uint32_t animation, bool flag) override
    {
        Check(flag && animation == 8);
        material = id;
    }
    void StopMaterial(uint32_t id) override { Check(id == material); material = 0; }
};

int main()
{
    EnemyExtraData data;
    data.enemyClass = 12;
    data.grunts = {{1, 2, 3, 70, 10, 20, 4, 5, 6, 7}};
    auto block = data.BuildParameters(15);
    auto decoded = EnemyExtraData::Load(block);
    const auto& g = decoded.grunts.at(0);
    Check(g.Select(0, 69, false)->variant == 1 && g.Select(1, 70, false)->variant == 6);
    Check(!g.Select(2, 80, false) && g.Select(2, 99, true)->variant == 5);
    Check(g.Select(3, 1, false)->variant == UINT32_MAX && g.Select(3, 1, false)->common == 2);
    block.data[19] = 2;
    bool rejected = false;
    try { EnemyExtraData::Load(block); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected);

    Host host;
    R::Shared shared;
    R enemy(12);
    Spawner s;
    s.onSpawn = {{1, A::GoToPatrolPoint, {1}}, {1, A::GoToPatrolPoint, {2}},
                 {1, A::GoAggressive}, {1, A::GoAggressive}, {1, A::GoAggressive}, {1, A::GoAggressive}};
    auto actions = Spawner::Load(s.BuildParameters()).onSpawn;
    for (const auto& e : actions)
        Check(enemy.HandleAction(e, shared, host));
    Check(enemy.Queued() == 5 && enemy.Dropped() == 1 && host.signal == 0xBF46CE3B);
    Check(enemy.DrainOne(host) && enemy.patrolHandle == 101 && enemy.patrolFlag && host.state == 34);
    Check(enemy.DrainOne(host) && !enemy.patrolFlag && host.refreshed == 1);
    Check(enemy.HandleAction({1, A::PatrolPointEventGoAggressive, {7}}, shared, host));
    for (int i = 0; i < 4; ++i)
        Check(enemy.DrainOne(host) && host.state == 7);
    Check(!enemy.DrainOne(host));

    for (uint32_t mode = 1; mode <= 3; ++mode)
    {
        R attack(mode + 2, mode == 3 ? R::Handler::Attack3 : R::Handler::Attack12);
        Check(attack.HandleAction({1, A::AttackPatrolPoint, {mode, mode == 1 ? UINT32_MAX : 4u}}, shared, host));
        Check(attack.DrainOne(host) && host.target == (mode == 1 ? 55u : 104u));
        Check(host.state == (mode == 1 ? 98u : mode == 2 ? 101u : 95u));
    }
    Check(enemy.HandleAction({1, A::BeInvincible}, shared, host) && enemy.Invincible());
    Check(enemy.HandleAction({1, A::ToggleHoldPosition, {0}}, shared, host) && enemy.HoldFlag());
    enemy.flags110 = 0x200000;
    enemy.field94 = 1;
    Check(enemy.HandleAction({1, A::ToggleHoldPosition, {1}}, shared, host) && !enemy.HoldFlag() && host.state == 7);
    Check(enemy.HandleAction({1, A::ForceHideAllCorpses}, shared, host) && shared.corpseCounter == 11);
    Check(enemy.HandleAction({1, A::TryPlayGrunt, {5}}, shared, host) && host.grunt == 5);
    Check(enemy.HandleAction({1, A::PlayEnemyMatAnimFX, {7, 8, 1}}, shared, host) && host.material == 7);
    Check(enemy.HandleAction({1, A::StopEnemyMatAnimFX, {7}}, shared, host) && !host.material);
    rejected = false;
    try { enemy.HandleAction({1, A::AttackPatrolPoint, {1}}, shared, host); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected && !enemy.Queued());
}
