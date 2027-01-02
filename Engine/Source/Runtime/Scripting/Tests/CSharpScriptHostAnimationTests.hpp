// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostAnimationTests.hpp
/// @brief What the Animation package (com.saga.animation) asks of an object's
///        character, and what it makes of the answers.

#pragma once

#include <algorithm>

namespace
{
/// A character that knows Run, Idle and Attack, and is half way through.
class OneCharacterPort final : public SagaEngine::Scripting::ISagaScriptAnimationPort
{
public:
    using Operation = SagaEngine::Scripting::ScriptAnimationOperation;
    using Entity = SagaEngine::Scripting::ScriptEntityHandle;
    bool Play(Entity, const std::string&, double) override { return false; }
    bool Stop(Entity) override { asked.push_back("stop"); return true; }
    [[nodiscard]] bool IsPlaying(Entity, const std::string& clip) const override { return clip == "Run"; }
    [[nodiscard]] int Frame(Entity) const override { return 0; }
    bool TakeEvent(Entity, const std::string&) override { return false; }

    bool Character(const Operation operation, Entity, const std::string& clip, const double value,
                   int& result) override
    {
        const auto amount = std::to_string(static_cast<int>(value * 100.0));
        result = 1;
        if (operation == Operation::Keep || operation == Operation::Once)
        {
            if (clip == "Swim") result = kNoSuchClip;
            else asked.push_back((operation == Operation::Keep ? "keep " : "once ") + clip + " " + amount);
        }
        else if (operation == Operation::NextChange) asked.push_back("change " + amount);
        else if (operation == Operation::Pace) asked.push_back("pace " + amount);
        else if (operation == Operation::Pause) asked.push_back("pause");
        else if (operation == Operation::Resume) asked.push_back("resume");
        else if (operation == Operation::Progress) result = kProgressParts / 2;
        else if (operation == Operation::Ended) result = ends-- > 0 ? 1 : 0;
        return true;
    }

    std::vector<std::string> asked;
    int ends = 1;
};
} // namespace

TEST(CSharpScriptHostAnimationTests, ABehaviorMovesItsCharacterAndHearsWhatIsWrong)
{
    const auto packageRoot = CreateValidPackage("saga_csharp_host_animation", {"World.Appearance.ReadWrite"});
    std::vector<ScriptLogEvent> logs;
    TestScriptWorld world;
    OneCharacterPort port;
    auto options = HostOptions(&world, &logs);
    options.animationPort = &port;
    CSharpScriptHost host(options);
    ScriptLifecycleService service(host);
    const auto package = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(package.Succeeded()) << DescribeDiagnostics(package.diagnostics);
    const auto self = world.CreateEntity("hero").entity;
    const auto script = service.CreateInstance(
        MakeInstanceRequest(package.package, "Game.AnimationProbeScript", self));
    ASSERT_TRUE(script.Succeeded()) << DescribeDiagnostics(script.diagnostics);
    ASSERT_TRUE(service.StartInstance(script.instance).Succeeded());

    const auto said = [&](const std::string& message)
    {
        return std::count_if(logs.begin(), logs.end(),
            [&](const ScriptLogEvent& event) { return event.message == message; });
    };
    EXPECT_EQ(said("plays:True blends:True"), 1);
    EXPECT_EQ(said("once:True swims:False swims:False"), 1);
    EXPECT_EQ(said("too fast:False too long:False"), 1);
    EXPECT_EQ(said("progress:True past:True not past:False"), 1);
    EXPECT_EQ(said("ended:True again:False"), 1);
    EXPECT_EQ(port.asked, (std::vector<std::string>{"keep Run 200", "change 25", "keep Idle 100", "once Attack 100",
        "pause", "resume", "pace 0", "stop"}));
    // Said once, however often it is asked.
    EXPECT_EQ(std::count_if(logs.begin(), logs.end(), [](const ScriptLogEvent& event)
        { return event.message.find("\"Swim\"") != std::string::npos; }), 1);
}
