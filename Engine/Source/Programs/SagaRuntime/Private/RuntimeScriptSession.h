// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"

#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace SagaEngine::Scripting { class CSharpBehaviorBackend; }

namespace SagaRuntimeApp
{
class RuntimePhysicsSession;

class RuntimeScriptWorld final : public SagaEngine::Scripting::ISagaScriptWorld
{
public:
    explicit RuntimeScriptWorld(SagaRuntime::Play::RuntimeSceneArtifact scene);
    [[nodiscard]] SagaEngine::Scripting::ScriptEntityHandle Handle(std::string_view id) const;
    [[nodiscard]] const SagaRuntime::Play::RuntimeSceneArtifact& Scene() const noexcept
    { return scene_; }
    [[nodiscard]] std::size_t EntityCount() const noexcept
    { return scene_.entities.size(); }

    SagaEngine::Scripting::ScriptEntityCreateResult CreateEntity(const std::string& name) override;
    SagaEngine::Scripting::ScriptHostOperationResult SetPosition(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptVector3 position) override;
    SagaEngine::Scripting::ScriptEntityPositionResult GetPosition(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    SagaEngine::Scripting::ScriptEntityCreateResult FindEntity(
        const std::string& stableId) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetActive(
        SagaEngine::Scripting::ScriptEntityHandle entity, bool active) override;
    SagaEngine::Scripting::ScriptStateBoolResult GetActive(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetRotation(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptQuaternion rotation) override;
    SagaEngine::Scripting::ScriptEntityRotationResult GetRotation(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetScale(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptVector3 scale) override;
    SagaEngine::Scripting::ScriptEntityVector3Result GetScale(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetVisible(
        SagaEngine::Scripting::ScriptEntityHandle entity, bool visible) override;
    SagaEngine::Scripting::ScriptStateBoolResult GetVisible(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetColor(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptColor color) override;
    SagaEngine::Scripting::ScriptEntityColorResult GetColor(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    /// Hides and deactivates the entity and invalidates its handle. Entities
    /// stay in the scene list so other handles keep their meaning.
    SagaEngine::Scripting::ScriptHostOperationResult DestroyEntity(
        SagaEngine::Scripting::ScriptEntityHandle entity) override;
    [[nodiscard]] bool Exists(SagaEngine::Scripting::ScriptEntityHandle entity) const override
    { return LiveIndex(entity) < scene_.entities.size(); }
    [[nodiscard]] bool IsDestroyed(std::size_t index) const noexcept
    { return index < destroyed_.size() && destroyed_[index]; }

    /// Physics calls from scripts go to this session; without one they fail.
    void AttachPhysics(RuntimePhysicsSession* physics) noexcept { physics_ = physics; }
    SagaEngine::Scripting::ScriptHostOperationResult SetPhysicsVector(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptPhysicsVector kind,
        SagaEngine::Scripting::ScriptVector3 value) override;
    SagaEngine::Scripting::ScriptEntityVector3Result GetPhysicsVector(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptPhysicsVector kind) const override;
    SagaEngine::Scripting::ScriptHostOperationResult ApplyForce(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        SagaEngine::Scripting::ScriptForceMode mode,
        SagaEngine::Scripting::ScriptVector3 value) override;
    SagaEngine::Scripting::ScriptRaycastResult Raycast(
        SagaEngine::Scripting::ScriptVector3 origin,
        SagaEngine::Scripting::ScriptVector3 direction, float maxDistance,
        SagaEngine::Scripting::ScriptEntityHandle ignore) const override;
    SagaEngine::Scripting::ScriptHostOperationResult SetLight(
        SagaEngine::Scripting::ScriptEntityHandle entity,
        const SagaEngine::Scripting::ScriptLight& light) override;
    SagaEngine::Scripting::ScriptLightResult GetLight(
        SagaEngine::Scripting::ScriptEntityHandle entity) const override;

private:
    /// Scene index of a live entity, or the entity count when the handle is
    /// invalid or destroyed.
    [[nodiscard]] std::size_t LiveIndex(
        SagaEngine::Scripting::ScriptEntityHandle entity) const noexcept;

    SagaRuntime::Play::RuntimeSceneArtifact scene_;
    std::map<std::string, std::size_t> byId_;
    std::vector<bool> destroyed_;
    RuntimePhysicsSession* physics_ = nullptr;
};

class RuntimeScriptInputPort final : public SagaEngine::Scripting::ISagaScriptInputPort
{
public:
    using Policy = std::map<std::string, std::set<std::string>>;
    explicit RuntimeScriptInputPort(Policy policy) : policy_(std::move(policy)) {}
    void Advance(std::set<std::string> pressed, std::set<std::string> held);
    void Clear();
    SagaEngine::Scripting::ScriptStateBoolResult Query(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&,
        SagaEngine::Scripting::ScriptLogicalInputState) const override;
    SagaEngine::Scripting::ScriptStateDoubleResult GetValue(
        const SagaEngine::Scripting::ScriptStateContext&,
        const std::string&) const override;
private:
    [[nodiscard]] bool Allowed(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&) const;
    Policy policy_;
    std::set<std::string> pressed_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};

class RuntimeExitPort final : public SagaEngine::Scripting::ISagaScriptRuntimePort
{
public:
    SagaEngine::Scripting::ScriptHostOperationResult RequestExit(
        const SagaEngine::Scripting::ScriptStateContext&) override;
    [[nodiscard]] bool Requested() const noexcept { return requested_; }
    void Reset() noexcept { requested_ = false; }
private:
    bool requested_ = false;
};

class RuntimeNamedActionTarget final : public SagaRuntime::Play::INamedActionTarget
{
public:
    RuntimeNamedActionTarget(SagaEngine::Scripting::CSharpScriptHost& host,
        std::map<std::pair<std::string, std::string>,
                 SagaEngine::Scripting::ScriptInstanceHandle> instances,
        std::map<std::pair<std::string, std::string>, std::string> methods);
    bool InvokeNamedAction(std::string_view behaviorModuleId,
                           std::string_view namedActionId,
                           std::string_view entityId) override;

private:
    SagaEngine::Scripting::CSharpScriptHost& host_;
    std::map<std::pair<std::string, std::string>,
             SagaEngine::Scripting::ScriptInstanceHandle> instances_;
    std::map<std::pair<std::string, std::string>, std::string> methods_;
};

struct RuntimePlayArtifacts;
struct RuntimeScriptContracts;
class RuntimeStateStore;

/// The host borrows the world and ports. Its lifetime encloses all script instances.
class RuntimeScriptSession final
{
public:
    RuntimeScriptSession(const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts, RuntimeScriptWorld& world,
        RuntimeStateStore& stateStore, RuntimeScriptInputPort& inputPort, RuntimeExitPort& exitPort);
    [[nodiscard]] std::optional<RuntimePlayError> Start(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts, RuntimeScriptWorld& world,
        RuntimeScriptContracts& contracts);
    [[nodiscard]] RuntimeNamedActionTarget MakeActionTarget(RuntimeScriptContracts& contracts);
    [[nodiscard]] bool Update(double fixedDelta);
    [[nodiscard]] std::size_t InstanceCount() const;
    [[nodiscard]] std::optional<RuntimePlayError> Stop();

private:
    [[nodiscard]] std::optional<RuntimePlayError> StartInstances(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeScriptWorld& world,
        const RuntimeScriptContracts& contracts, SagaEngine::Scripting::ScriptPackageHandle package,
        SagaEngine::Scripting::CSharpBehaviorBackend& backend);

    SagaEngine::Scripting::CSharpScriptHost host;
    SagaEngine::Scripting::ScriptLifecycleService lifecycle;
    std::map<std::pair<std::string, std::string>, SagaEngine::Scripting::ScriptInstanceHandle> instances;
    std::vector<SagaEngine::Scripting::ScriptInstanceHandle> updateOrder;
};

} // namespace SagaRuntimeApp
