// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostSubsceneTests.hpp
/// @brief A scene inside another (com.saga.subscene) runs the same C# behavior
///        beside the outer scene, and the two meet only in what they send.

#pragma once

#include <algorithm>

namespace
{

/// The outer scene's side: one scene can be open, under the id 1.
class OneSubscenePort final : public SagaEngine::Scripting::ISagaScriptSubscenePort
{
public:
    using Operation = SagaEngine::Scripting::ScriptSubsceneOperation;
    bool Command(const Operation operation, const std::int64_t id, const std::string& scene,
                 const double value, double& result) override
    {
        result = 0.0;
        if (operation == Operation::Open)
        {
            opened = scene;
            open = true;
            result = 1.0;
        }
        else if (operation == Operation::IsOpen) result = open && id == 1 ? 1.0 : 0.0;
        else if (operation == Operation::Close) open = false;
        else if (operation == Operation::SetSpeed) speeds.push_back(value);
        return true;
    }

    std::string opened;
    bool open = false;
    std::vector<double> speeds;
};

/// The inner scene's side: it is the scene with the id 1.
class InsideSubscenePort final : public SagaEngine::Scripting::ISagaScriptSubscenePort
{
public:
    bool Command(const SagaEngine::Scripting::ScriptSubsceneOperation operation, std::int64_t,
                 const std::string&, double, double& result) override
    {
        result = operation == SagaEngine::Scripting::ScriptSubsceneOperation::Inside ? 1.0 : 0.0;
        return result == 1.0;
    }
};

[[nodiscard]] bool Logged(const std::vector<ScriptLogEvent>& logs, const std::string& message)
{
    return std::any_of(logs.begin(), logs.end(),
        [&](const ScriptLogEvent& event) { return event.message == message; });
}

} // namespace

TEST(CSharpScriptHostSubsceneTests, TwoScenesShareNothingButWhatTheySend)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_subscene", {"World.Subscene.Control"});
    std::vector<ScriptLogEvent> outerLogs;
    std::vector<ScriptLogEvent> innerLogs;
    TestScriptWorld outerWorld;
    TestScriptWorld innerWorld;
    OneSubscenePort outerPort;
    InsideSubscenePort innerPort;
    auto outerOptions = HostOptions(&outerWorld, &outerLogs);
    outerOptions.subscenePort = &outerPort;
    auto innerOptions = HostOptions(&innerWorld, &innerLogs);
    innerOptions.subscenePort = &innerPort;

    CSharpScriptHost outerHost(outerOptions);
    ScriptLifecycleService outer(outerHost);
    const auto outerPackage = outer.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(outerPackage.Succeeded()) << DescribeDiagnostics(outerPackage.diagnostics);
    const auto outerSelf = outerWorld.CreateEntity("machine").entity;
    const auto outerScript = outer.CreateInstance(
        MakeInstanceRequest(outerPackage.package, "Game.SubsceneProbeScript", outerSelf));
    ASSERT_TRUE(outerScript.Succeeded()) << DescribeDiagnostics(outerScript.diagnostics);
    ASSERT_TRUE(outer.StartInstance(outerScript.instance).Succeeded());
    EXPECT_EQ(outerPort.opened, "Level2");
    EXPECT_TRUE(Logged(outerLogs, "outside opened:True"));
    // Slowed down, paused, and back at the speed it had.
    EXPECT_EQ(outerPort.speeds, (std::vector<double>{0.5, 0.0, 0.5}));

    {
        CSharpScriptHost innerHost(innerOptions);
        ScriptLifecycleService inner(innerHost);
        const auto innerPackage = inner.LoadPackage(MakePackageRequest(packageRoot));
        ASSERT_TRUE(innerPackage.Succeeded()) << DescribeDiagnostics(innerPackage.diagnostics);
        // The same behavior on an object with the same handle as the outer one.
        const auto innerSelf = innerWorld.CreateEntity("hero").entity;
        ASSERT_EQ(innerSelf.value, outerSelf.value);
        const auto innerScript = inner.CreateInstance(
            MakeInstanceRequest(innerPackage.package, "Game.SubsceneProbeScript", innerSelf));
        ASSERT_TRUE(innerScript.Succeeded()) << DescribeDiagnostics(innerScript.diagnostics);
        ASSERT_TRUE(inner.StartInstance(innerScript.instance).Succeeded());
        // Given a difficulty before it began, and none of the outer score.
        EXPECT_TRUE(Logged(innerLogs, "inside difficulty:3 score:0"));
        EXPECT_TRUE(Logged(innerLogs, "inside opened:False"));

        ASSERT_TRUE(outer.UpdateInstance(outerScript.instance, 0.1).Succeeded());
        EXPECT_TRUE(Logged(outerLogs, "outside finds itself:True"));
        ASSERT_TRUE(inner.UpdateInstance(innerScript.instance, 0.1).Succeeded());
        EXPECT_TRUE(Logged(innerLogs, "inside finds itself:True"));
        EXPECT_TRUE(Logged(innerLogs, "inside got the coin"));
        // Sent in, so it is no message of the outer scene.
        EXPECT_FALSE(Logged(outerLogs, "outside got the coin"));

        ASSERT_TRUE(outer.UpdateInstance(outerScript.instance, 0.1).Succeeded());
        EXPECT_TRUE(Logged(outerLogs, "outside heard over: arcade 40, own 5, as its own message False"));
        EXPECT_FALSE(outerPort.open);
        EXPECT_TRUE(Logged(outerLogs, "outside still open:False"));
        ASSERT_TRUE(inner.DestroyInstance(innerScript.instance).Succeeded());
    }

    // The outer scene goes on once the inner one is gone.
    outerLogs.clear();
    ASSERT_TRUE(outer.UpdateInstance(outerScript.instance, 0.1).Succeeded());
    EXPECT_TRUE(Logged(outerLogs, "outside finds itself:True"));
}
