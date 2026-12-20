#include "GameObj/GOSpawner.h"
#include "Package/PKPackageBuilder.h"

using namespace GOEncounter;

static void Check(bool ok)
{
    if (!ok)
        throw std::runtime_error("Encounter check failed");
}

struct SpawnHost : SpawnerRuntime::Host
{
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
        Check(id == 55 && posted == (message == ArenaRuntime::AddedMessage));
        trace.push_back(message);
    }
    bool IsKilled(uint32_t) const override { return false; }
    bool ChildAllowsRespawn(uint32_t) const override { return true; }
};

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
    auto resource = s.BuildResource(object, Spawner::VersatileLogicId);
    auto original = InlineObject::Load(resource);
    Check(original.logicId == Spawner::VersatileLogicId && original.object.parent == 17);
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
    Check(runtime.Message(0x4986C308, host) && runtime.Message(0x6AD3BAEC, host));
    Check(runtime.Message(0x00F0810B, host));
    Check(host.trace == std::vector<uint32_t>({100, 3, ArenaRuntime::AddedMessage, 101, 2, 4, 5,
                                               1, ArenaRuntime::RemovedMessage}));
    Check(runtime.Message(ArenaRuntime::ResetSpawner, host) && runtime.Child() == UINT32_MAX);
    s.templateObject = 71;
    s.replaceActive = 1;
    SpawnerRuntime replacement(s);
    host.trace.clear();
    replacement.Activate(request, host);
    replacement.Activate(request, host);
    Check(host.created == 3 && host.trace == std::vector<uint32_t>({100, ArenaRuntime::AddedMessage,
                                                                  100, ArenaRuntime::AddedMessage}));
}

int main()
{
    CheckSpawner();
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
    arena.actions20 = {{9, GOTrigger::Action::IncrementCounter}};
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
