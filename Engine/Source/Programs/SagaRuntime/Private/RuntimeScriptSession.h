// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"

#include <SagaEngine/ECS/Components/LightComponents.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>
#include <SagaEngine/Simulation/WorldState.h>
#include <SagaShared/Behavior/BehaviorModuleDescriptor.hpp>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <array>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEngine::Scripting { class CSharpBehaviorBackend; }

namespace SagaRuntimeApp
{

/// Scene definition of one runtime entity: what it was authored with, which
/// does not change while playing. Its live state (transform, active, visible,
/// tint and light values) lives in the WorldState, behind RuntimeWorld.
struct RuntimeEntityDefinition
{
    std::string entityId;
    std::string name;
    std::optional<std::string> parentEntityId;
    std::optional<SagaRuntime::Play::RuntimeMeshRenderer> meshRenderer;
    std::optional<SagaRuntime::Play::RuntimeScriptBehavior> scriptBehavior;
    std::vector<SagaRuntime::Play::RuntimeScriptActionBinding> actionBindings;
    std::optional<SagaRuntime::Play::RuntimeTriggerParticipant> triggerParticipant;
    std::optional<SagaRuntime::Play::RuntimeTriggerVolume> triggerVolume;
    std::vector<SagaRuntime::Play::RuntimeScriptEventBinding> eventBindings;
    std::optional<SagaRuntime::Play::RuntimeRigidBody> rigidBody;
    std::optional<SagaRuntime::Play::RuntimeCollider> collider;
    bool primaryCamera = false;
    double verticalFovDegrees = 60.0;
    double nearClip = 0.1;
    double farClip = 1000.0;
};

/// The world a Play session runs: one Simulation::WorldState holding every
/// entity's live state, the script world over it, and the scene definitions.
///
/// Entities are addressed by index: scene entities first, in scene order,
/// then the entities scripts create, in creation order. Index i has script
/// handle i + 1. Destroying an entity destroys its children too. A destroyed
/// entity keeps its index and definition but has no live state left: it reads
/// as inactive and hidden, has no transform, and its id no longer finds it.
class RuntimeWorld
{
public:
    explicit RuntimeWorld(const SagaRuntime::Play::RuntimeSceneArtifact& scene);
    RuntimeWorld(const RuntimeWorld&) = delete;
    RuntimeWorld& operator=(const RuntimeWorld&) = delete;

    /// The script world over this world's WorldState; give it to the script host.
    [[nodiscard]] SagaEngine::Scripting::WorldStateScriptWorld& Script() noexcept
    { return script_; }
    [[nodiscard]] const SagaEngine::Scripting::WorldStateScriptWorld& Script() const noexcept
    { return script_; }
    [[nodiscard]] const SagaEngine::Simulation::WorldState& State() const noexcept
    { return state_; }

    /// Entities ever added, destroyed ones included.
    [[nodiscard]] std::size_t EntityCount() const noexcept { return definitions_.size(); }
    [[nodiscard]] const std::vector<RuntimeEntityDefinition>& Definitions() const noexcept
    { return definitions_; }

    /// Handle of the live entity with this id; invalid once it is destroyed.
    [[nodiscard]] SagaEngine::Scripting::ScriptEntityHandle Handle(std::string_view id) const
    { return script_.Find(id); }
    [[nodiscard]] static SagaEngine::Scripting::ScriptEntityHandle HandleAt(
        std::size_t index) noexcept
    { return SagaEngine::Scripting::ScriptEntityHandle{index + 1}; }
    /// Index of a handle this world issued, destroyed entities included.
    [[nodiscard]] std::optional<std::size_t> IndexOf(
        SagaEngine::Scripting::ScriptEntityHandle entity) const noexcept;

    // ── Live state by index ────────────────────────────────────────────

    [[nodiscard]] bool IsDestroyed(std::size_t index) const noexcept
    { return script_.IsDestroyed(HandleAt(index)); }
    [[nodiscard]] bool IsActive(std::size_t index) const;
    [[nodiscard]] bool IsVisible(std::size_t index) const;
    /// Local transform; nullptr for a destroyed entity.
    [[nodiscard]] const SagaEngine::Math::Transform* LocalTransform(std::size_t index) const;
    [[nodiscard]] std::array<float, 4> Tint(std::size_t index) const;
    [[nodiscard]] const SagaEngine::ECS::DirectionalLightComponent* DirectionalLight(
        std::size_t index) const;
    [[nodiscard]] const SagaEngine::ECS::LocalLightComponent* LocalLight(std::size_t index) const;

private:
    SagaEngine::Simulation::WorldState state_;
    SagaEngine::Scripting::WorldStateScriptWorld script_{state_};
    std::vector<RuntimeEntityDefinition> definitions_;
};

class RuntimeScriptInputPort final : public SagaEngine::Scripting::ISagaScriptInputPort
{
public:
    using Policy = std::map<std::string, std::set<std::string>>;
    using Operation = SagaEngine::Scripting::ScriptInputContextOperation;
    using ContextPolicy = std::map<std::string, std::map<std::string, std::set<Operation>>>;
    explicit RuntimeScriptInputPort(Policy policy, ContextPolicy contexts = {})
        : policy_(std::move(policy)), contexts_(std::move(contexts)) {}
    [[nodiscard]] bool Configure(const SagaRuntime::Play::RuntimeInputMapArtifact& input);
    const SagaEngine::Input::InputActionSet& Poll(const SagaEngine::Input::RawInputFrame& raw,
                                                    bool cancel, std::string_view injection);
    SagaEngine::Scripting::ScriptStateBoolResult Context(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&, Operation) override;
    void Advance(std::set<std::string> pressed, std::set<std::string> held,
                 std::set<std::string> released = {});
    void Accumulate(std::set<std::string> pressed, std::set<std::string> held,
                    std::set<std::string> released);
    void ClearEdges();
    void Clear();
    SagaEngine::Scripting::ScriptStateBoolResult Query(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&,
        SagaEngine::Scripting::ScriptLogicalInputState) const override;
    SagaEngine::Scripting::ScriptInputVectorResult GetVector(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&) const override;
    SagaEngine::Scripting::ScriptStateDoubleResult GetValue(
        const SagaEngine::Scripting::ScriptStateContext&,
        const std::string&) const override;
private:
    [[nodiscard]] bool Allowed(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&) const;
    Policy policy_;
    ContextPolicy contexts_;
    SagaEngine::Input::InputActionSet actions_;
    std::set<std::string> vectors_;
    bool sampled_ = false;
    std::map<std::string, SagaEngine::Input::DigitalControl, std::less<>> primary_;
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
        const RuntimePlayArtifacts& artifacts, RuntimeWorld& world,
        RuntimeStateStore& stateStore, RuntimeScriptInputPort& inputPort, RuntimeExitPort& exitPort);
    [[nodiscard]] std::optional<RuntimePlayError> Start(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts, RuntimeWorld& world,
        RuntimeScriptContracts& contracts);
    [[nodiscard]] RuntimeNamedActionTarget MakeActionTarget(RuntimeScriptContracts& contracts);
    /// Ends the behaviors of removed objects (OnDestroy), starts the
    /// behaviors of copies made since the last update (OnCreate, OnStart),
    /// then runs every behavior's update.
    [[nodiscard]] bool Update(double fixedDelta);
    [[nodiscard]] std::size_t InstanceCount() const;
    [[nodiscard]] std::optional<RuntimePlayError> Stop();

private:
    [[nodiscard]] std::optional<RuntimePlayError> StartInstances(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeWorld& world,
        const RuntimeScriptContracts& contracts, SagaEngine::Scripting::ScriptPackageHandle package,
        std::shared_ptr<SagaEngine::Scripting::CSharpBehaviorBackend> backend);
    /// Creates and starts the behavior of the entity at `index`, if it has one.
    [[nodiscard]] std::optional<RuntimePlayError> StartEntity(std::size_t index);
    void RetireRemovedEntities();

    SagaEngine::Scripting::CSharpScriptHost host;
    SagaEngine::Scripting::ScriptLifecycleService lifecycle;
    std::map<std::pair<std::string, std::string>, SagaEngine::Scripting::ScriptInstanceHandle> instances;
    std::vector<SagaEngine::Scripting::ScriptInstanceHandle> updateOrder;
    /// What starting a behavior after Start needs.
    std::shared_ptr<SagaEngine::Scripting::CSharpBehaviorBackend> backend_;
    SagaEngine::Scripting::ScriptPackageHandle package_{};
    std::map<std::string, SagaShared::Behavior::BehaviorModuleDescriptor> behaviorModules_;
    std::string playSessionId_;
    RuntimeWorld* world_ = nullptr;
    std::size_t startedEntities_ = 0;  ///< Entities looked at for a behavior so far.
    bool playing_ = false;  ///< Start finished; later behaviors belong to copies.
    /// World entity index of each instance, to end it when its object is removed.
    std::map<std::uint64_t, std::size_t> instanceEntity_;
};

} // namespace SagaRuntimeApp
