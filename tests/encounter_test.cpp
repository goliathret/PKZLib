#include "GameObj/GOSpawner.h"
#include "Package/PKPackageBuilder.h"

using namespace GOEncounter;

static void Check(bool ok)
{
    if (!ok)
        throw std::runtime_error("Encounter check failed");
}

struct SpawnHost : SpawnerRuntime::ActionHost
{
    bool killed = false;
    mutable unsigned probes = 0;
    float RandomDelay() override { return 0.25f; }
    bool PositionAllowsSpawn() const override { return ++probes >= 2; }
    uint32_t DefaultTarget() const override { return 12; }
    void PostSelf(uint32_t message) override { trace.push_back(message); }
    void PostChild(uint32_t child, uint32_t message, unsigned delay) override
    {
        Check(child == created && delay == 2);
        trace.push_back(message);
    }
    bool ForwardAction(uint32_t child, const Event& event) override
    {
        Check(child == created);
        trace.push_back(event.words.at(0));
        return true;
    }
    uint32_t created = 0;
    std::vector<uint32_t> trace;
    uint32_t CreateChild(uint32_t type) override { Check(type == 7); return ++created; }
    void ActivateChild(uint32_t child, const Spawner&, const ArenaRuntime::Spawn&, bool prepared) override
    {
        Check(child == created);
        trace.push_back(prepared ? 101 : 100);
    }
    void SendAction(const Event& e) override { trace.push_back(e.target); }
    void Notify(uint32_t id, uint32_t message, bool posted) override
    {
        Check(id == 55 && posted == (message == ArenaRuntime::kAddedMessage));
        trace.push_back(message);
    }
    bool IsKilled(uint32_t) const override { return killed; }
    bool ChildAllowsRespawn(uint32_t) const override { return true; }
};

static void CheckActions()
{
    using R = SpawnerRuntime;
    using A = GOTrigger::Action;
    R::FrameQueue queue;
    SpawnHost host;
    Spawner s;
    s.enemyClass = 7;
    s.preAnimation = 11;
    R first(s), second(s);
    Event start{1, A::StartSpawner}, prepare{1, A::PreSpawnSpawner};
    Check(first.HandleAction(start, 10, queue, host));
    Check(!first.HandleAction(start, 10, queue, host));
    Check(second.HandleAction(prepare, 10, queue, host));
    Check(second.HandleAction(prepare, 10, queue, host));
    Check(queue.last == 11);
    first.Tick(0, 10, queue, host);
    Check(host.trace.empty());
    first.Tick(0, 11, queue, host);
    second.Tick(0, 11, queue, host);
    Check(host.trace == std::vector<uint32_t>{R::kSpawnSelfMessage} && !first.Active());
    Check(first.DeliverSelf(R::kSpawnSelfMessage, host) && first.Active());
    second.Tick(0, 12, queue, host);
    Check(host.trace.back() == R::kPrepareSelfMessage);
    Check(second.DeliverSelf(R::kPrepareSelfMessage, host) && second.Prepared());
    Check(second.HandleAction(start, 12, queue, host));
    second.Tick(0, 13, queue, host);
    Check(second.DeliverSelf(host.trace.back(), host) && second.Active() && host.created == 2);
    Check(host.trace.back() == 101);

    host.trace.clear();
    Check(second.HandleAction({2, A::KillEnemy}, 14, queue, host));
    Check(second.HandleAction({2, A::DespawnEnemy}, 14, queue, host));
    Check(second.HandleAction({2, A::GoToPatrolPoint, {42}}, 14, queue, host));
    host.killed = true;
    Check(second.HandleAction({2, A::KillEnemy}, 14, queue, host));
    Check(!second.HandleAction({2, A::GoToPatrolPoint, {42}}, 14, queue, host));
    Check(host.trace == std::vector<uint32_t>({0x51DBDB79, 0x31BCBBDD, 42}));

    s.randomDelay = 1;
    R delayed(s);
    Check(delayed.HandleAction(start, 14, queue, host));
    delayed.Tick(0.25f, 15, queue, host);
    Check(delayed.CurrentState() == R::State::DelaySpawn);
    delayed.Tick(0.01f, 16, queue, host);
    Check(delayed.CurrentState() == R::State::WaitSpawn);
    s.checkPosition = 1;
    R gated(s);
    Check(gated.HandleAction(prepare, 17, queue, host));
    gated.Tick(0.5f, 18, queue, host);
    Check(host.probes == 0);
    gated.Tick(0.01f, 19, queue, host);
    Check(host.probes == 1 && gated.CurrentState() == R::State::CheckPosition);
    gated.Tick(0.51f, 20, queue, host);
    Check(host.probes == 2 && gated.CurrentState() == R::State::DelayPrepare);
    gated.Tick(0.3f, 21, queue, host);
    Check(gated.CurrentState() == R::State::WaitPrepare);
    Check(gated.HandleAction(start, 22, queue, host));
    gated.Tick(0.51f, 23, queue, host);
    Check(gated.CurrentState() == R::State::WaitSpawn);
}

static void CheckSpawner()
{
    using GOTrigger::Action;
    const auto ids1 = Spawner::LookupChild(1).value();
    Check(ids1.prototype == 0x622A4AD2 && ids1.resourceA == 0xEA44E570 && ids1.resourceB == 0x7FA5D8AF);
    Check(!Spawner::LookupChild(6) && !Spawner::LookupChild(UINT32_MAX));
    Spawner s;
    s.enemyClass = 7;
    s.preAnimation = 12;
    s.object34 = 22;
    s.object38 = 23;
    s.onRemoved = {{1, Action::RegisterCamera, {12, 0, 2, 3, 4}, GOTrigger::CameraAnimation{8, 9}}};
    s.onSpawn = {{2, Action::StartTimer}};
    s.onPreSpawn = {{3, Action::StartSpawner}};
    s.onMessage4986C308 = {{4, Action::EnableRelay}};
    s = Spawner::Load(s.BuildParameters());
    s.onMessage6AD3BAEC = {{5, Action::StartTimer}};
    auto block = s.BuildParameters();
    auto decoded = Spawner::Load(block);
    Check(decoded.onRemoved.at(0).camera.value().field10 == 9);
    block.data[block.data.size() - 16] ^= 1;
    bool rejected = false;
    try { Spawner::Load(block); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected);

    Object object{77, "TestSpawner"};
    object.transform[12] = -4.5f;
    object.parent = 17;
    object.references = {{23, 12}};
    object.logicReferenceIndex = 1;
    auto resource = s.BuildResource(object, Spawner::kVersatileLogicId);
    auto original = InlineObject::Load(resource);
    Check(original.logicId == Spawner::kVersatileLogicId && original.object.parent == 17);
    original.Verify(resource, decoded.BuildParameters(original.object.blockId));

    ArenaRuntime::Spawn request{77, 55, 31, UINT32_MAX, 33};
    auto ids = s.Resolve(request);
    Check(ids.target == 31 && ids.object34 == 22 && ids.object38 == 33);
    s.target = 90;
    Check(s.Resolve(request).target == 90);
    SpawnHost host;
    SpawnerRuntime runtime(s);
    request.field14 = 1;
    runtime.Activate(request, host);
    runtime.Activate(request, host);
    Check(runtime.Prepared() && !runtime.CanRespawn(host));
    request.field14 = 0;
    runtime.Activate(request, host);
    runtime.Activate(request, host);
    Check(runtime.Active() && runtime.CanRespawn(host) && host.created == 1);
    Check(runtime.HandleMessage(0x4986C308, host) && runtime.HandleMessage(0x6AD3BAEC, host));
    Check(runtime.HandleMessage(0x00F0810B, host));
    Check(host.trace == std::vector<uint32_t>({100, 3, ArenaRuntime::kAddedMessage, 101, 2, 4, 5,
                                               1, ArenaRuntime::kRemovedMessage}));
    Check(runtime.HandleMessage(ArenaRuntime::kResetSpawnerMessage, host) && runtime.Child() == UINT32_MAX);
    s.templateObject = 71;
    s.replaceActive = 1;
    SpawnerRuntime replacement(s);
    host.trace.clear();
    replacement.Activate(request, host);
    replacement.Activate(request, host);
    Check(host.created == 3 && host.trace == std::vector<uint32_t>({100, ArenaRuntime::kAddedMessage,
                                                                  100, ArenaRuntime::kAddedMessage}));
}

int main()
{
    CheckSpawner();
    CheckActions();
    PatrolPoint point;
    point.links = {{10, 0}, {11, 2}, {12, 3}};
    point.animations = {{1, 42}};
    point.actionBits = {0, 4, 31};
    point.onMessage7A3B4EA9 = {{11, GOTrigger::Action::EnableRelay}};
    const auto decoded = PatrolPoint::Load(point.BuildParameters());
    Check(decoded.ActionMask() == 0x80000011);
    Check(decoded.NextPoint(0) == UINT32_MAX && decoded.NextPoint(1) == 11 && decoded.NextPoint(2) == 11);
    Check(decoded.NextPoint(3) == 12 && decoded.NextPoint(5) == 12 && decoded.NextPoint(6) == UINT32_MAX);
    Check(decoded.animations.front().animation == 42 && decoded.onMessage7A3B4EA9.front().target == 11);

    Arena arena;
    Arena::Wave wave;
    wave.delay = 2.5f;
    wave.spawners = {6, 7};
    wave.start = {{2, GOTrigger::Action::StartTimer}};
    wave.end = {{3, static_cast<GOTrigger::Action>(0x38B7E9F5), {0x1234}}};
    arena.waves = {wave, wave};
    arena.onFinish = {{9, GOTrigger::Action::IncrementCounter}};
    auto block = arena.BuildParameters();
    const auto recovered = Arena::Load(block);
    Check(recovered.waves.size() == 2 && recovered.waves[1].delay == 2.5f);
    Check(recovered.waves[0].spawners == wave.spawners && recovered.waves[1].end.front().words.at(0) == 0x1234);
    block.data[16] = 0xff;
    bool rejected = false;
    try { Arena::Load(block); }
    catch (const std::invalid_argument&) { rejected = true; }
    Check(rejected);

    PKPackageBuilder builder;
    builder.packageId = 3701;
    builder.gameObjects = {point.BuildResource({100, "Route"}), arena.BuildResource({101, "Arena"})};
    const auto bytes = builder.Build().Serialize();
    PKPackage read;
    read.ReadFromMemory(bytes);
    Check(read.Serialize() == bytes);
}
