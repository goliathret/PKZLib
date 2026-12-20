#include "GameObj/GOArenaRuntime.h"

#include <iostream>
#include <limits>

using namespace GOEncounter;
using Runtime = ArenaRuntime;
using State = Runtime::State;
using Action = GOTrigger::Action;

#define CHECK(test) do { if (!(test)) throw std::runtime_error(#test); } while (false)

struct Host final : Runtime::Host
{
    std::vector<uint32_t> actions;
    std::vector<Runtime::Spawn> requests;
    std::vector<uint32_t> messages;
    uint32_t killed = UINT32_MAX;
    unsigned drains = 0, posts = 0;

    void SendAction(const Event& e) override { actions.push_back(e.target); }
    void PostDrain() override { ++drains; }
    void Activate(Runtime::Spawn spawn, bool posted) override
    {
        requests.push_back(spawn);
        if (posted) ++posts;
    }
    bool IsKilled(uint32_t target) const override { return target == killed; }
    bool CanRespawn(uint32_t target) const override { return target == 7; }
    void SendMessage(uint32_t, uint32_t message) override { messages.push_back(message); }
};

static void CheckQueue()
{
    Arena a;
    a.field10 = 12;
    a.actions24 = {{9, Action::StartTimer}};
    a.actions20 = {{10, Action::StopTimer}};
    Arena::Wave wave;
    wave.spawners = {7, 8};
    wave.start = {{11, Action::StartTimer}};
    wave.end = {{12, Action::StopTimer}};
    wave.delay = 1;
    wave.nextDelay = 0.5f;
    wave.field18 = 3;
    wave.field1C = 4;
    a.waves = {wave};
    Runtime r(a, 42);
    Host host;
    CHECK(r.HandleAction(Action::StartArena, host));
    CHECK(host.actions == std::vector<uint32_t>({9, 11}));
    r.Update(1, 2, host);
    r.Update(1, 2, host);
    CHECK(host.drains == 1 && r.Queued() == 2 && r.Remaining() == 1);
    r.Message(Runtime::DrainMessage, host);
    const auto& request = host.requests.at(0);
    CHECK(request.target == 7 && request.owner == 42 && request.arena10 == 12);
    CHECK(request.wave1C == 4 && request.wave18 == 3 && host.posts == 0);
    host.killed = 8;
    r.Message(Runtime::AddedMessage, host);
    r.Update(2, 2, host);
    r.Message(Runtime::DrainMessage, host);
    CHECK(r.Queued() == 0 && host.requests.size() == 1 && r.Live() == 1);
    r.Update(3, 1, host);
    CHECK(r.CurrentState() == State::Intermission && host.actions.back() == 12);
    r.Update(4, 1, host);
    CHECK(r.CurrentState() == State::Intermission);
    r.Message(Runtime::RemovedMessage, host);
    r.Update(5, 0, host);
    CHECK(r.CurrentState() == State::Finished && host.actions.back() == 10);
    r.Message(0x5D3D2690, host);
    r.Reset(host);
    CHECK(!r.HandleAction(Action::StartArena, host));
    CHECK(host.messages.size() == 1 && host.messages[0] == Runtime::ResetSpawner);
    r.Message(0x5D3D2690, host);
    r.HandleAction(Action::PreSpawnArena, host);
    r.PreSpawn();
    CHECK(r.Queued() == 2);
    r.Update(6, 0, host);
    r.Message(Runtime::DrainMessage, host);
    r.Message(Runtime::DrainMessage, host);
    r.Start(host);
    CHECK(r.Queued() == 0 && host.posts == 1);
    r.HandleAction(Action::DeactivateArena, host);
    CHECK(r.CurrentState() == State::Idle && r.Live() == 0);
}

static void CheckTransitions()
{
    Arena a;
    a.waves.resize(3);
    a.waves[0].endEnemyCount = 2;
    a.waves[0].nextDelay = 0.25f;
    a.waves[1].endEnemyCount = 1;
    a.waves[1].delay = 0.5f;
    Runtime r(a, 1);
    Host host;
    r.Start(host);
    r.Update(1, 1, host);
    CHECK(r.CurrentState() == State::Running);
    for (int i = 0; i < 3; ++i)
    {
        r.Message(Runtime::AddedMessage, host);
        r.Message(Runtime::RemovedMessage, host);
    }
    r.Update(2, 1, host);
    CHECK(r.Removals() == 1 && r.Remaining() == 0.25f);
    r.Update(3, 0.125f, host);
    CHECK(r.Started() == 1);
    r.Update(4, 0.125f, host);
    CHECK(r.Started() == 2 && r.Remaining() == 0.5f);
    r.Update(5, 0.5f, host);
    CHECK(r.Removals() == 1); // simultaneous timeout wins over threshold
    r.Update(6, 0, host);
    CHECK(r.Started() == 3);
    r.Update(7, 0, host);
    CHECK(r.Removals() == 0 && r.CurrentState() == State::Intermission);
    r.Update(8, 0, host);
    CHECK(r.CurrentState() == State::Finished);
}

static void CheckLimits()
{
    Arena arena;
    arena.waves.resize(1);
    for (uint32_t i = 0; i < 17; ++i)
        arena.waves.front().spawners.push_back(i);
    Host host;
    Runtime full(arena, 1);
    full.Start(host);
    CHECK(full.Queued() == 16 && full.Dropped() == 1);
    for (uint32_t i = 0; i < 16; ++i)
    {
        full.Message(Runtime::DrainMessage, host);
        CHECK(host.requests.at(i).target == i);
    }
    arena.field1C = 1;
    arena.waves.front().spawners = {7};
    Runtime repeat(arena, 1);
    repeat.Start(host);
    repeat.Message(Runtime::DrainMessage, host);
    repeat.Message(Runtime::AddedMessage, host);
    repeat.Message(Runtime::RemovedMessage, host);
    repeat.Update(1, 1, host);
    CHECK(repeat.Queued() == 1 && repeat.Removals() == 0 && repeat.CurrentState() == State::Running);
    CHECK(host.messages.back() == Runtime::ResetSpawner);
    bool rejected = false;
    try { repeat.Update(2, std::numeric_limits<float>::quiet_NaN(), host); }
    catch (const std::invalid_argument&) { rejected = true; }
    CHECK(rejected);
}

// Optional local corpus test. Supply level packages as command line arguments.
// Drive the controller with synthetic messages, independently of the spawners.
static void Replay(const Arena& arena)
{
    Host host;
    Runtime r(arena, 1);
    r.Start(host);
    uint32_t frame = 0;
    for (const auto& wave : arena.waves)
    {
        CHECK(r.CurrentState() == State::Running);
        const size_t before = host.requests.size();
        while (r.Queued())
        {
            const unsigned drains = host.drains;
            r.Update(++frame, 0, host);
            CHECK(host.drains == drains + 1);
            r.Message(Runtime::DrainMessage, host);
        }
        CHECK(host.requests.size() == before + wave.spawners.size());
        for (size_t i = 0; i < wave.spawners.size(); ++i)
            CHECK(host.requests[before+i].target == wave.spawners[i]);
        for (int i = 0; i < wave.endEnemyCount; ++i)
        {
            r.Message(Runtime::AddedMessage, host);
            r.Message(Runtime::RemovedMessage, host);
        }
        r.Update(++frame, 0, host);
        CHECK(r.CurrentState() == State::Intermission);
        r.Update(++frame, wave.nextDelay, host);
    }
    CHECK(r.CurrentState() == State::Finished && !r.Dropped());
}

int main(int argc, char** argv)
{
    CheckQueue();
    CheckTransitions();
    CheckLimits();
    size_t arenas = 0, waves = 0;
    for (int i = 1; i < argc; ++i)
    {
        PKPackage pkg;
        pkg.ReadFromFile(argv[i]);
        for (const auto& root : pkg.rootChunks)
            root.ForEachDescendant([&](const CMChunk& c) {
                size_t cursor = 8;
                if (c.GetMaskedID() != GenSub_ParamBlock || c.data.size() < 16 ||
                    c.Read<uint32_t>(cursor) != Arena::ClassId)
                    return;
                auto arena = Arena::Load(c);
                Replay(arena);
                ++arenas;
                waves += arena.waves.size();
            });
    }
    if (argc > 1)
        std::cout << "Replayed " << arenas << " arenas, " << waves << " waves\n";
}
