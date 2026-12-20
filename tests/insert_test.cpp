#include "GameObj/GOTrigger.h"
#include "Package/PKPackageBuilder.h"

#include <stdexcept>
#include <utility>

static void Check(bool value)
{
    if (!value)
        throw std::runtime_error("insert test failed");
}

template<class F>
static void Reject(F operation)
{
    try { operation(); }
    catch (const std::exception&) { return; }
    throw std::runtime_error("invalid operation accepted");
}

int main()
{
    for (bool little : {false, true})
    {
        PKPackage pak;
        pak.isLittleEndian = little;
        Reject([&] { pak.last(); });
        auto& root = pak.insert(CMChunk::Container(Root, 1));
        Check(&root == &pak.last());
        Reject([&] { root.last(); });
        pak.last().insert(CMChunk::Container(Gen_GameObjLibrary, 4));
        auto& info = pak.last().last().insert(CMChunk::Leaf(GenSub_Info, 1, {}));
        info.Append<uint32_t>(0);
        Check(info.isLittleEndian == little);
        Reject([&] { info.insert(CMChunk{}); });
        for (unsigned i = 1; i <= 128; ++i)
            root.insert(CMChunk::Leaf(GenSub_Info, 1, {})).Append<uint32_t>(i);
        Check(root.last().data[little ? 0 : 3] == 128);
        PKPackage copy = pak;
        copy.last().last().Append<uint32_t>(2);
        Check(root.last().data.size() == 4);
        const PKPackage moved = std::move(copy);
        Check(moved.last().last().data.size() == 8);
        PKPackage parsed;
        parsed.ReadFromMemoryAutoEndian(pak.Serialize());
        Check(parsed.Serialize() == pak.Serialize());
        Check(parsed.last().last().length == 4);
    }

    using namespace GOTrigger;
    const Object object{0x110011, "TestClock"};
    const auto clock = Timer(object, 1, {{Self, Action::StartTimer}});
    Reject([&] { PKChunkBuilders::GameObjects({clock, clock}); });
    Reject([&] { Timer(object, 0, {}); });
    Reject([&] { Counter(object, {{3, {}}, {2, {}}}); });
    Reject([&] { Timer(object, 1, std::vector<Event>(3300, {Self, Action::StartTimer})); });
    PKPackageBuilder builder;
    builder.packageId = 22;
    builder.gameObjects = {clock};
    auto package = builder.Build();
    Check(package.last().last().GetMaskedID() == Gen_GameObjLibrary);
    Check(package.last().last().children.size() == 2);
    builder.littleEndian = true;
    Reject([&] { builder.Build(); });
}
