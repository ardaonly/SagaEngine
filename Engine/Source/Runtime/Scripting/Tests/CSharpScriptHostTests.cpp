// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostTests.cpp
/// @brief Focused tests for the hostfxr-backed C# SagaScript host.

#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include "CSharpScriptHostTestsSupport.h"
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaEngine/UI/CSharpUiNamedActionHandler.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <cstdlib>
using namespace CSharpScriptHostTestsSupport;

namespace
{
using SagaEngine::Scripting::ScriptColor;
using SagaEngine::Scripting::ScriptEntityColorResult;
using SagaEngine::Scripting::ScriptEntityCreateResult;

using SagaEngine::Scripting::ScriptEntityPositionResult;
using SagaEngine::Scripting::ScriptEntityRotationResult;
using SagaEngine::Scripting::ScriptEntityVector3Result;
using SagaEngine::Scripting::ScriptHostOperationResult;

using SagaEngine::Scripting::ScriptHostDiagnostics::InvalidEntityHandle;

using SagaEngine::Scripting::ScriptHostDiagnostics::ScriptCapabilityDenied;

using SagaEngine::Scripting::ScriptQuaternion;
using SagaEngine::Scripting::ScriptStateBoolResult;

using SagaEngine::Scripting::ScriptVector3;

constexpr const char* kCreateEntityCapability = "Gameplay.World.CreateEntity";
constexpr const char* kTransformReadCapability = "Gameplay.Transform.Read";
constexpr const char* kTransformWriteCapability = "Gameplay.Transform.Write";

void SetEnvironment(const char* name, const std::filesystem::path& value)
{
#if defined(_WIN32)
    _putenv_s(name, value.string().c_str());
#else
    setenv(name, value.string().c_str(), 1);
#endif
}

[[nodiscard]] std::vector<std::string> ReadLines(const std::filesystem::path& path)
{
    std::ifstream input(path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(input, line))
    {
        lines.push_back(line);
    }
    return lines;
}

[[nodiscard]] SagaEngine::Scripting::ScriptDiagnostic MakeTestDiagnostic(
    std::string code,
    std::string message)
{
    SagaEngine::Scripting::ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.code.value = std::move(code);
    diagnostic.diagnostic.message = std::move(message);
    return diagnostic;
}

class TestScriptWorld final : public ISagaScriptWorld
{
public:
    ScriptEntityCreateResult CreateEntity(const std::string& name) override
    {
        const auto handle = nextEntityHandle_++;
        entities_.emplace(
            handle,
            EntityState{name, ScriptVector3{}});
        lastCreatedEntity_.value = handle;

        ScriptEntityCreateResult result;
        result.succeeded = true;
        result.entity.value = handle;
        return result;
    }

    ScriptHostOperationResult SetPosition(
        const ScriptEntityHandle entity,
        const ScriptVector3 position) override
    {
        ScriptHostOperationResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end())
        {
            result.diagnostics.push_back(MakeTestDiagnostic(
                InvalidEntityHandle,
                "Test script world received an invalid entity handle."));
            result.diagnostics.back().metadata["entityHandle"] =
                std::to_string(entity.value);
            return result;
        }

        iterator->second.position = position;
        result.succeeded = true;
        return result;
    }

    ScriptEntityPositionResult GetPosition(
        const ScriptEntityHandle entity) const override
    {
        ScriptEntityPositionResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end())
        {
            result.diagnostics.push_back(MakeTestDiagnostic(
                InvalidEntityHandle,
                "Test script world received an invalid entity handle."));
            result.diagnostics.back().metadata["entityHandle"] =
                std::to_string(entity.value);
            return result;
        }

        result.succeeded = true;
        result.position = iterator->second.position;
        return result;
    }

    [[nodiscard]] std::size_t EntityCount() const noexcept
    {
        return entities_.size();
    }

    [[nodiscard]] ScriptVector3 Position(
        const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).position;
    }

    [[nodiscard]] ScriptEntityHandle LastCreatedEntity() const noexcept
    {
        return lastCreatedEntity_;
    }

    ScriptHostOperationResult SetRotation(const ScriptEntityHandle entity,
                                          const ScriptQuaternion rotation) override
    {
        return Modify(entity, [&](EntityState& state) { state.rotation = rotation; });
    }

    ScriptEntityRotationResult GetRotation(const ScriptEntityHandle entity) const override
    {
        ScriptEntityRotationResult result;
        if (const auto* state = Find(entity))
        {
            result.rotation = state->rotation;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetScale(const ScriptEntityHandle entity,
                                       const ScriptVector3 scale) override
    {
        return Modify(entity, [&](EntityState& state) { state.scale = scale; });
    }

    ScriptEntityVector3Result GetScale(const ScriptEntityHandle entity) const override
    {
        ScriptEntityVector3Result result;
        if (const auto* state = Find(entity))
        {
            result.value = state->scale;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetVisible(const ScriptEntityHandle entity,
                                         const bool visible) override
    {
        return Modify(entity, [&](EntityState& state) { state.visible = visible; });
    }

    ScriptStateBoolResult GetVisible(const ScriptEntityHandle entity) const override
    {
        ScriptStateBoolResult result;
        if (const auto* state = Find(entity))
        {
            result.value = state->visible;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult SetColor(const ScriptEntityHandle entity,
                                       const ScriptColor color) override
    {
        return Modify(entity, [&](EntityState& state) { state.color = color; });
    }

    ScriptEntityColorResult GetColor(const ScriptEntityHandle entity) const override
    {
        ScriptEntityColorResult result;
        if (const auto* state = Find(entity))
        {
            result.color = state->color;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult DestroyEntity(const ScriptEntityHandle entity) override
    {
        ScriptHostOperationResult result;
        result.succeeded = entities_.erase(entity.value) == 1;
        return result;
    }

    [[nodiscard]] bool Contains(const ScriptEntityHandle entity) const
    {
        return entities_.contains(entity.value);
    }

    [[nodiscard]] bool Exists(const ScriptEntityHandle entity) const override
    {
        return Contains(entity);
    }

    [[nodiscard]] ScriptQuaternion Rotation(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).rotation;
    }

    [[nodiscard]] ScriptVector3 Scale(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).scale;
    }

    [[nodiscard]] bool Visible(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).visible;
    }

    [[nodiscard]] ScriptColor Color(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).color;
    }

    ScriptEntityCreateResult FindEntity(const std::string& name) const override
    {
        ScriptEntityCreateResult result;
        for (const auto& [handle, state] : entities_)
        {
            if (state.name != name) continue;
            result.entity.value = handle;
            result.succeeded = true;
        }
        return result;
    }

    // Physics: every entity is a body; a wall at x = wall stops rays along +X.
    ScriptHostOperationResult SetPhysicsVector(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptPhysicsVector which,
        const ScriptVector3 value) override
    {
        return Modify(entity, [&](EntityState& state)
        { (which == SagaEngine::Scripting::ScriptPhysicsVector::Velocity
               ? state.velocity : state.angularVelocity) = value; });
    }

    ScriptEntityVector3Result GetPhysicsVector(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptPhysicsVector which) const override
    {
        ScriptEntityVector3Result result;
        if (const auto* state = Find(entity))
        {
            result.value = which == SagaEngine::Scripting::ScriptPhysicsVector::Velocity
                ? state->velocity : state->angularVelocity;
            result.succeeded = true;
        }
        return result;
    }

    ScriptHostOperationResult ApplyForce(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptForceMode mode,
        const ScriptVector3 value) override
    {
        return Modify(entity, [&](EntityState& state)
        { state.pushes.emplace_back(mode, value); });
    }

    SagaEngine::Scripting::ScriptRaycastResult Raycast(const ScriptVector3 origin,
        const ScriptVector3 direction, const float maxDistance,
        const ScriptEntityHandle ignore) const override
    {
        SagaEngine::Scripting::ScriptRaycastResult result;
        result.succeeded = true;
        rayIgnores_.push_back(ignore.value);
        for (const auto& [handle, state] : entities_)
        {
            if (handle == ignore.value || state.name != "wall" || direction.x <= 0.0F) continue;
            const float distance = (state.position.x - origin.x) / direction.x;
            if (distance < 0.0F || distance > maxDistance) continue;
            result.hit = true;
            result.entity.value = handle;
            result.point = ScriptVector3{state.position.x, origin.y, origin.z};
            result.normal = ScriptVector3{-1.0F, 0.0F, 0.0F};
            result.distance = distance;
        }
        return result;
    }

    // Lights: only entities named "lamp" carry one.
    ScriptHostOperationResult SetLight(const ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptLight& light) override
    {
        const auto* state = Find(entity);
        if (state == nullptr || state->name != "lamp") return {};
        return Modify(entity, [&](EntityState& changed) { changed.light = light; });
    }

    SagaEngine::Scripting::ScriptLightResult GetLight(const ScriptEntityHandle entity) const override
    {
        SagaEngine::Scripting::ScriptLightResult result;
        if (const auto* state = Find(entity); state != nullptr && state->name == "lamp")
        {
            result.light = state->light;
            result.succeeded = true;
        }
        return result;
    }

    [[nodiscard]] ScriptVector3 Velocity(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).velocity;
    }

    [[nodiscard]] ScriptVector3 AngularVelocity(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).angularVelocity;
    }

    [[nodiscard]] const std::vector<std::pair<SagaEngine::Scripting::ScriptForceMode, ScriptVector3>>&
    Pushes(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).pushes;
    }

    [[nodiscard]] SagaEngine::Scripting::ScriptLight Light(const ScriptEntityHandle entity) const
    {
        return entities_.at(entity.value).light;
    }

    [[nodiscard]] const std::vector<std::uint64_t>& RayIgnores() const noexcept { return rayIgnores_; }

private:
    struct EntityState
    {
        std::string name;
        ScriptVector3 position;
        ScriptQuaternion rotation;
        ScriptVector3 scale{1.0F, 1.0F, 1.0F};
        bool visible = true;
        ScriptColor color;
        ScriptVector3 velocity;
        ScriptVector3 angularVelocity;
        std::vector<std::pair<SagaEngine::Scripting::ScriptForceMode, ScriptVector3>> pushes;
        SagaEngine::Scripting::ScriptLight light{ScriptColor{}, 1.0F, 8.0F, 30.0F, 45.0F};
    };

    [[nodiscard]] const EntityState* Find(const ScriptEntityHandle entity) const
    {
        const auto iterator = entities_.find(entity.value);
        return iterator == entities_.end() ? nullptr : &iterator->second;
    }

    template <typename Change>
    ScriptHostOperationResult Modify(const ScriptEntityHandle entity, Change&& change)
    {
        ScriptHostOperationResult result;
        const auto iterator = entities_.find(entity.value);
        if (iterator == entities_.end()) return result;
        change(iterator->second);
        result.succeeded = true;
        return result;
    }

    std::uint64_t nextEntityHandle_ = 1;
    ScriptEntityHandle lastCreatedEntity_;
    std::unordered_map<std::uint64_t, EntityState> entities_;
    mutable std::vector<std::uint64_t> rayIgnores_;
};

} // namespace

#include "CSharpScriptHostIdentityTests.hpp"
#include "CSharpScriptHostSemanticOperationTests.hpp"
#include "CSharpScriptHostPerformanceTests.hpp"
#include "CSharpScriptHostHighLevelTests.hpp"
#include "CSharpScriptHostLowLevelTests.hpp"
#include "CSharpScriptHostTwoDepthsTests.hpp"
#include "CSharpScriptHostPhysicsTests.hpp"
#include "CSharpScriptHostSubsceneTests.hpp"
#include "CSharpScriptHostAnimationTests.hpp"

TEST(CSharpScriptHostTests, MinimalManagedScriptLoadsAndRunsLifecycle)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_valid_package");
    const auto& logPath = ManagedLifecycleLogPath();
    std::filesystem::remove(logPath);

    CSharpScriptHost host(HostOptions());
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded());

    const auto instance = service.CreateInstance(
        loadResult.package,
        ScriptClassId{"Game.PlayerScript"});
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    EXPECT_EQ(host.InstanceCount(), 1U);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());
    EXPECT_TRUE(service.DestroyInstance(instance.instance).Succeeded());
    EXPECT_EQ(host.InstanceCount(), 0U);

    const auto lines = ReadLines(logPath);
    ASSERT_EQ(lines.size(), 4u);
    EXPECT_EQ(lines[0], "OnCreate");
    EXPECT_EQ(lines[1], "OnStart");
    EXPECT_EQ(lines[2], "OnUpdate:0.25");
    EXPECT_EQ(lines[3], "OnDestroy");
}

TEST(CSharpScriptHostTests, ScriptContextIsAvailableDuringLifecycle)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_lifecycle");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.ContextProbeScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());
    EXPECT_TRUE(service.DestroyInstance(instance.instance).Succeeded());

    ASSERT_EQ(logs.size(), 4u);
    EXPECT_EQ(logs[0].message, "Context:OnCreate:True");
    EXPECT_EQ(logs[1].message, "Context:OnStart:True");
    EXPECT_EQ(logs[2].message, "Context:OnUpdate:True:0.25");
    EXPECT_EQ(logs[3].message, "Context:OnDestroy:True");
}
TEST(CSharpScriptHostTests, ScriptContextLogInfoIsObservedByNativeHost)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_log");
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(nullptr, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.ContextLogScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());

    ASSERT_EQ(logs.size(), 1u);
    EXPECT_EQ(logs[0].scriptId, "script://game/player");
    EXPECT_EQ(logs[0].message, "ContextLog:OnStart");
}

TEST(CSharpScriptHostTests, ScriptContextWorldCreatesEntityAndSetsPosition)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_world",
        {kCreateEntityCapability, kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.WorldMutationScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    EXPECT_TRUE(service.StartInstance(instance.instance).Succeeded());

    ASSERT_EQ(world.EntityCount(), 1u);
    const auto position = world.Position(world.LastCreatedEntity());
    EXPECT_FLOAT_EQ(position.x, 1.0F);
    EXPECT_FLOAT_EQ(position.y, 2.0F);
    EXPECT_FLOAT_EQ(position.z, 3.0F);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "WorldMutation:Start:1");
}

TEST(CSharpScriptHostTests, ScriptContextOnUpdateMutatesPositionUsingDeltaTime)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_update_position",
        {kCreateEntityCapability, kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.WorldMutationScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.25).Succeeded());

    const auto position = world.Position(world.LastCreatedEntity());
    EXPECT_FLOAT_EQ(position.x, 1.25F);
    EXPECT_FLOAT_EQ(position.y, 2.0F);
    EXPECT_FLOAT_EQ(position.z, 3.0F);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "WorldMutation:Update:0.25");
}

TEST(CSharpScriptHostTests, ScriptContextSelfEntityCanMutatePosition)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_self",
        {kTransformReadCapability, kTransformWriteCapability});
    TestScriptWorld world;
    const auto self = world.CreateEntity("self").entity;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.SelfMutationScript",
        self));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    ASSERT_TRUE(service.StartInstance(instance.instance).Succeeded());
    EXPECT_TRUE(service.UpdateInstance(instance.instance, 0.5).Succeeded());

    const auto position = world.Position(self);
    EXPECT_FLOAT_EQ(position.x, 4.5F);
    EXPECT_FLOAT_EQ(position.y, 5.0F);
    EXPECT_FLOAT_EQ(position.z, 6.0F);
}

TEST(CSharpScriptHostTests, ReplayPresentsOnlyOnTheGhostAndRestoresItsOriginalState)
{
    const auto root = CreateValidPackage("saga_script_replay",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity", "World.Appearance.ReadWrite"});
    TestScriptWorld world;
    const auto self = world.CreateEntity("Runner").entity;
    const auto ghost = world.CreateEntity("Ghost").entity;
    ASSERT_TRUE(world.SetPosition(ghost, {-10, 0, 0}).Succeeded());
    ASSERT_TRUE(world.SetVisible(ghost, false).Succeeded());
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto package = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(package.Succeeded()) << DescribeDiagnostics(package.diagnostics);
    const auto script = service.CreateInstance(MakeInstanceRequest(package.package, "Game.ReplayProbe", self));
    ASSERT_TRUE(script.Succeeded()) << DescribeDiagnostics(script.diagnostics);
    const auto start = service.StartInstance(script.instance);
    ASSERT_TRUE(start.Succeeded()) << DescribeDiagnostics(start.diagnostics);
    const float expected[] = {-10, 0, 4, 4, 8, -10};
    for (int frame = 0; frame < 6; ++frame)
    {
        const auto step = service.UpdateInstance(script.instance, frame == 0 ? 0.5 : 0.25);
        ASSERT_TRUE(step.Succeeded()) << frame << DescribeDiagnostics(step.diagnostics);
        EXPECT_FLOAT_EQ(world.Position(self).x, 8.f);
        EXPECT_FLOAT_EQ(world.Position(ghost).x, expected[frame]) << frame;
        EXPECT_EQ(world.Visible(ghost), frame != 0 && frame != 5);
        if (frame == 2)
        {
            EXPECT_FLOAT_EQ(world.Scale(ghost).x, 2.f);
            EXPECT_NEAR(std::abs(world.GetRotation(ghost).rotation.y), 0.3826834f, 1.e-4f);
        }
    }
    EXPECT_FLOAT_EQ(world.Scale(ghost).x, 1.f);
}

TEST(CSharpScriptHostTests, DestroyingReplayBehaviorRestoresTheGhost)
{
    const auto root = CreateValidPackage("saga_script_replay_destroy",
        {kTransformReadWriteCapability, "Gameplay.World.FindEntity", "World.Appearance.ReadWrite"});
    TestScriptWorld world;
    const auto self = world.CreateEntity("Runner").entity;
    const auto ghost = world.CreateEntity("Ghost").entity;
    ASSERT_TRUE(world.SetPosition(ghost, {19, 0, 0}).Succeeded());
    CSharpScriptHost host(HostOptions(&world));
    ScriptLifecycleService service(host);
    const auto package = service.LoadPackage(MakePackageRequest(root));
    ASSERT_TRUE(package.Succeeded());
    const auto script = service.CreateInstance(MakeInstanceRequest(package.package, "Game.ReplayProbe", self));
    ASSERT_TRUE(script.Succeeded());
    ASSERT_TRUE(service.StartInstance(script.instance).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(script.instance, 0.5).Succeeded());
    ASSERT_TRUE(service.UpdateInstance(script.instance, 0.25).Succeeded());
    EXPECT_FLOAT_EQ(world.Position(ghost).x, 0.f);
    ASSERT_TRUE(service.DestroyInstance(script.instance).Succeeded());
    EXPECT_FLOAT_EQ(world.Position(ghost).x, 19.f);
}

TEST(CSharpScriptHostTests, InvalidScriptEntityHandleProducesDiagnostic)
{
    const auto packageRoot = CreateValidPackage(
        "saga_csharp_host_context_invalid_self",
        {kTransformWriteCapability});
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.InvalidSelfScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = service.StartInstance(instance.instance);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u) << DescribeDiagnostics(result.diagnostics);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, InvalidEntityHandle);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "InvalidSelf:SetPosition:False");
}

TEST(CSharpScriptHostTests, MissingCapabilityBlocksWorldCreateEntity)
{
    const auto packageRoot =
        CreateValidPackage("saga_csharp_host_context_missing_capability");
    TestScriptWorld world;
    std::vector<ScriptLogEvent> logs;

    CSharpScriptHost host(HostOptions(&world, &logs));
    ScriptLifecycleService service(host);

    const auto loadResult = service.LoadPackage(MakePackageRequest(packageRoot));
    ASSERT_TRUE(loadResult.Succeeded()) << DescribeDiagnostics(loadResult.diagnostics);
    const auto instance = service.CreateInstance(MakeInstanceRequest(
        loadResult.package,
        "Game.MissingCapabilityScript"));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);

    const auto result = service.StartInstance(instance.instance);

    ASSERT_FALSE(result.Succeeded());
    ASSERT_EQ(result.diagnostics.size(), 1u) << DescribeDiagnostics(result.diagnostics);
    EXPECT_EQ(result.diagnostics[0].diagnostic.code.value, ScriptCapabilityDenied);
    EXPECT_EQ(
        result.diagnostics[0].metadata.at("capability"),
        kCreateEntityCapability);
    EXPECT_EQ(world.EntityCount(), 0u);
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs.back().message, "MissingCapability:CreateEntity:False");
}

TEST(CSharpScriptHostTests, UiNamedActionPublishesTypedScreenValuesThroughState)
{
    const auto package = CreateValidPackage("saga_screen_state", {"Gameplay.State.ReadWrite"});
    PerformanceStatePort state;
    auto options = HostOptions();
    options.statePort = &state;
    CSharpScriptHost host(std::move(options));
    ScriptLifecycleService service(host);
    const auto load = service.LoadPackage(MakePackageRequest(package));
    ASSERT_TRUE(load.Succeeded()) << DescribeDiagnostics(load.diagnostics);
    const auto instance = service.CreateInstance(
        MakeInstanceRequest(load.package, "Game.UiNamedActionScript", ScriptEntityHandle{7}));
    ASSERT_TRUE(instance.Succeeded()) << DescribeDiagnostics(instance.diagnostics);
    CSharpUiNamedActionHandler handler({host, instance.instance, "PublishHud"});
    const auto result = handler.Invoke(MakeUiHandlerContext());
    ASSERT_TRUE(result.Succeeded()) << result.message;
    EXPECT_TRUE(state.GetBool("hud.ready").value);
    EXPECT_EQ(state.GetInt32("hud.score").value, 42);
    EXPECT_DOUBLE_EQ(state.GetDouble("hud.time").value, 1.5);
    EXPECT_DOUBLE_EQ(state.GetDouble("hud.energy").value, 0.25);
}
