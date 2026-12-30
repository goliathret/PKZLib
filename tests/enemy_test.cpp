#include "GameObj/GOPatrolRuntime.h"
#include <iostream>
#include "GameObj/GOSpawner.h"

using namespace GOEncounter;
using A = GOTrigger::Action;
using R = EnemyRuntime;

static void Check(bool ok)
{
    if (!ok)
        throw std::runtime_error("Enemy replay mismatch");
}

struct Host : PatrolRuntime::Host
{
    uint32_t target = 0, state = 0, refreshed = 0, signal = 0, grunt = 0, material = 0;
    uint32_t ResolveObject(uint32_t id) override { return id + 100; }
    uint32_t DefaultAttackTarget() const override { return 55; }
    void SetAttackTarget(uint32_t handle) override { target = handle; }
    PatrolPoint point, destination;
    std::vector<uint32_t> sent, clips, flags;
    uint32_t draw = 1, path = 0, looks = 0, idle = 0;
    bool complete = false;
    const PatrolPoint& Point(uint32_t handle) const override { return handle == 100 ? point : destination; }
    uint32_t ResolveWorldObject(uint32_t id) override { return id; }
    uint32_t ResolveAnimation(uint32_t id) override { return id; }
    uint32_t Draw(uint32_t total) override { Check(draw <= total); return draw; }
    void SendAction(const Event& e) override { sent.push_back(e.target); }
    void RequestPath(uint32_t id) override { path = id; }
    void BeginLook(uint32_t) override { ++looks; }
    void UpdateLook(float) override { ++looks; }
    void PlayIdle(float) override { ++idle; }
    void PlayAnimation(uint32_t id, uint32_t flag, float blend) override
    {
        Check(blend == 0.15f);
        clips.push_back(id);
        flags.push_back(flag);
    }
    bool Completed(uint32_t) const override { return complete; }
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

static void Replay(const PatrolPoint& point)
{
    Host host;
    host.point = point;
    R enemy(3);
    enemy.patrolHandle = 100;
    PatrolRuntime patrol(enemy);
    patrol.Reached(host);
    size_t sent = 0;
    for (const auto& action : point.onMessage7A3B4EA9)
        if (action.target != UINT32_MAX)
            Check(host.sent.at(sent++) == action.target);
    Check(host.sent.size() == sent);
    if (!point.mode)
    {
        if (!point.TotalWeight())
            Check(host.state == PatrolRuntime::Idle);
        else
            Check(host.path == point.NextPoint(1));
        return;
    }
    Check(host.state == PatrolRuntime::AtPoint);
    patrol.EnterEvent(host);
    if (point.mode == 3)
        Check(host.state == PatrolRuntime::Aggressive);
    else if (point.duration > 0.000001f)
    {
        patrol.UpdateEvent(point.duration, host);
        Check(host.state == (point.TotalWeight() ? PatrolRuntime::Move : PatrolRuntime::Aggressive));
    }
}

static void CheckPatrol()
{
    Host h;
    R enemy(3);
    R::Shared shared;
    PatrolRuntime patrol(enemy);
    enemy.patrolHandle = 100;
    h.point.links = {{20, 1}, {21, 2}};
    h.point.onMessage7A3B4EA9 = {{5, A::StartTimer}};
    h.destination.actionBits = {0};
    h.draw = 2;
    enemy.HandleAction({1, A::GoAggressive}, shared, h);
    patrol.Reached(h);
    Check(h.sent.at(0) == 5 && h.state == 7 && enemy.patrolHandle == 100);
    patrol.Reached(h);
    Check(h.path == 21 && enemy.patrolFlag);
    enemy.patrolHandle = 100;
    h.point.mode = 2;
    h.point.flag = 1;
    h.point.duration = 2;
    h.point.animations = {{0, 41}, {1, 42}, {0, 43}};
    patrol.Reached(h);
    patrol.EnterEvent(h);
    h.complete = true;
    for (int i = 0; i < 3; ++i)
        patrol.UpdateEvent(0.5f, h);
    Check(h.clips == std::vector<uint32_t>({41, 42, 43}));
    Check(h.flags == std::vector<uint32_t>({24, 1, 24}) && h.idle == 1 && h.looks == 4);
    patrol.UpdateEvent(0.5f, h);
    Check(h.state == 34 && enemy.patrolHandle == 21);
    enemy.patrolHandle = 100;
    h.point.mode = 3;
    h.point.lookAt = 70;
    patrol.EnterEvent(h);
    Check(h.state == 7 && h.target == 70);
    h.point.animations.push_back({1, 44});
    bool rejected = false;
    try { h.point.BuildParameters(); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected);
    h.point.animations.clear();
    h.point.links = {{1, UINT32_MAX}};
    rejected = false;
    try { h.point.BuildParameters(); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected);
}

int main(int argc, char** argv)
{
    CheckPatrol();
    size_t count = 0;
    for (int i = 1; i < argc; ++i)
    {
        PKPackage pkg;
        pkg.ReadFromFile(argv[i]);
        for (const auto& root : pkg.rootChunks)
            root.ForEachDescendant([&](const CMChunk& c) {
                size_t offset = 8;
                if (c.GetMaskedID() == GenSub_ParamBlock && c.data.size() >= 16 &&
                    c.Read<uint32_t>(offset) == PatrolPoint::kClassId)
                {
                    Replay(PatrolPoint::Load(c));
                    ++count;
                }
            });
    }
    if (argc > 1)
        std::cout << "Replayed " << count << " patrol points\n";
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
    host.destination.actionBits = {0};
    Check(enemy.DrainOne(host) && enemy.patrolHandle == 101 && enemy.patrolFlag && host.state == 34);
    host.destination.actionBits.clear();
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
