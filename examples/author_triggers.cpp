#include "GameObj/GOTrigger.h"
#include "Package/PKPackageBuilder.h"

#include <iostream>

int main(int argc, char** argv)
{
    if (argc != 2)
    {
        std::cerr << "Usage: pkz_author_triggers output.pkz\n";
        return 1;
    }
    using namespace GOTrigger;
    constexpr uint32_t timer = 0x33000101, counter = 0x33000102, sequence = 0x33000103;
    PKPackageBuilder builder;
    builder.packageId = 3900;
    builder.packageName = "Pulse";
    builder.gameObjects = {
        Timer({timer, "PulseClock"}, 1.0f, {{kSelf, Action::StartTimer}, {counter, Action::IncrementCounter}}),
        Counter({counter, "PulseCount"}, {{3, {{timer, Action::StopTimer}}}}),
        MultiTimer({sequence, "PulseSequence"}, {{0.5f, {{timer, Action::StartTimer}}},
                                                 {180.f, {{counter, Action::ResetCounter}}, true}})
    };
    if (std::filesystem::exists(argv[1]))
    {
        std::cerr << "Choose a new output path\n";
        return 1;
    }
    PKPackage pak = builder.Build();
    pak.WriteToFile(argv[1], true);
    PKPackage check;
    check.ReadFromFile(argv[1]);
    return check.wasCompressed && check.Serialize() == pak.Serialize() ? 0 : 1;
}
