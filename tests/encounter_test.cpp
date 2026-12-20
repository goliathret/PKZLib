#include "GameObj/GOEncounter.h"
#include "Package/PKPackageBuilder.h"

using namespace GOEncounter;

static void Check(bool ok)
{
    if (!ok)
        throw std::runtime_error("Encounter check failed");
}

int main()
{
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
