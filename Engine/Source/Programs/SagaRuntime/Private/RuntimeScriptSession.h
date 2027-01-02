// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "RuntimeHost.h"
#include "RuntimeGameClock.h"
#include "RuntimeCharacterAnimator.h"
#include "RuntimeSpriteAnimator.h"

#include <SagaEngine/Core/Threading/JobSystem.h>
#include <SagaEngine/ECS/Components/LightComponents.h>
#include <SagaEngine/Math/Transform.h>
#include <SagaEngine/Input/Mapping/DigitalActionMap.h>
#include <SagaEngine/Input/Replay/InputReplay.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include <SagaEngine/Scripting/ScriptLifecycleService.hpp>
#include <SagaEngine/Scripting/WorldStateScriptWorld.hpp>
#include <SagaEngine/Simulation/WorldState.h>
#include <SagaShared/Behavior/BehaviorModuleDescriptor.hpp>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <span>
#include <tuple>
#include <cstddef>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEngine::Scripting { class CSharpBehaviorBackend; }
namespace SagaEngine::ServerAuthority::Simulation { class MovementPrediction; }

namespace SagaRuntimeApp
{

/// Scene definition of one runtime entity: what it was authored with, which
/// does not change while playing. Its live state (transform, active, visible,
/// tint and light values) lives in the WorldState, behind RuntimeWorld.
struct RuntimeEntityDefinition
{
    std::string entityId;
    std::string name;
    std::optional<SagaRuntime::Play::RuntimeMeshRenderer> meshRenderer;
    std::vector<SagaRuntime::Play::RuntimeScriptBehavior> scriptBehaviors;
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
    /// Above zero for an orthographic (2D) camera: half the height it shows.
    double orthographicSize = 0.0;
    /// What the object is (empty before scene schema 3).
    std::string kind;
    /// Where it lives. Only World objects start their behaviors; a copy of a
    /// stored object lives in the world.
    SagaRuntime::Play::RuntimeScenePlace place = SagaRuntime::Play::RuntimeScenePlace::World;
    /// How its MeshRenderer is drawn when it is a sprite.
    std::optional<SagaRuntime::Play::RuntimeSprite> sprite;
    /// The sprite's flipbook, when it has one.
    std::optional<SagaRuntime::Play::RuntimeSpriteAnimation> spriteAnimation;
    /// How a 2D camera follows and shows the scene.
    std::optional<SagaRuntime::Play::RuntimeCamera2D> camera2D;
    /// How much the object moves with the camera.
    std::optional<std::array<double, 2>> parallax;
    /// Its 2D joints, made by the 2D physics once both ends have bodies.
    std::vector<SagaRuntime::Play::RuntimeJoint2D> joints2D;
    std::optional<SagaRuntime::Play::RuntimeFoldlight> foldlight;
    /// The animations of the character its models and those below it make up.
    std::optional<SagaRuntime::Play::RuntimeCharacterAnimation> characterAnimation;
};

/// A copy made of a stored object: the object copied and the copy's
/// entities, its top first, in the order they were made.
struct RuntimeStoredCopy
{
    SagaEngine::Scripting::ScriptEntityHandle source;
    std::vector<SagaEngine::Scripting::ScriptEntityHandle> entities;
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
    /// Objects in server storage and in the player template start out of
    /// play: inactive and hidden. `singlePlayer` (an offline game) puts the
    /// player template in play at once, at the first player start, as the
    /// one player's character.
    explicit RuntimeWorld(const SagaRuntime::Play::RuntimeSceneArtifact& scene,
                          bool singlePlayer = true);
    RuntimeWorld(const RuntimeWorld&) = delete;
    RuntimeWorld& operator=(const RuntimeWorld&) = delete;

    /// The script world over this world's WorldState; give it to the script host.
    [[nodiscard]] SagaEngine::Scripting::WorldStateScriptWorld& Script() noexcept
    { return script_; }
    [[nodiscard]] const SagaEngine::Scripting::WorldStateScriptWorld& Script() const noexcept
    { return script_; }
    [[nodiscard]] const SagaEngine::Simulation::WorldState& State() const noexcept
    { return state_; }

    /// A 2D scene: bodies move on the X/Y plane and turn only around Z.
    [[nodiscard]] bool TwoDimensional() const noexcept { return twoDimensional_; }
    /// How things fall in a 2D scene, across and up, in meters a second each second.
    [[nodiscard]] std::array<double, 2> Gravity2D() const noexcept { return gravity2D_; }

    // ── Stored objects in a multiplayer game ───────────────────────────

    /// Copies made of stored objects since the last call, by scripts or for
    /// players. The server shares them with every player.
    [[nodiscard]] std::vector<RuntimeStoredCopy> TakeStoredCopies()
    { return std::exchange(storedCopies_, {}); }
    /// Copies the player template for a player who joined, standing at the
    /// next player start in turn. Returns the tops of the copies, for the
    /// player to own. Nothing for a scene without a player template.
    std::vector<SagaEngine::Scripting::ScriptEntityHandle> AddPlayer(std::uint32_t player);
    /// Removes the copies made for a player who left.
    void RemovePlayer(std::uint32_t player);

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
    /// Effective flags include every ancestor, even one without a script binding.
    [[nodiscard]] bool IsActive(std::size_t index) const;
    [[nodiscard]] bool IsVisible(std::size_t index) const;
    [[nodiscard]] std::vector<SagaEngine::ECS::HierarchyState> WorldStates() const;
    /// Local transform; nullptr for a destroyed entity.
    [[nodiscard]] const SagaEngine::Math::Transform* LocalTransform(std::size_t index) const;
    /// World transforms in definition order. Destroyed slots hold identity.
    [[nodiscard]] std::vector<SagaEngine::Math::AffineTransform> WorldTransforms() const;
    [[nodiscard]] std::array<float, 4> Tint(std::size_t index) const;
    [[nodiscard]] const SagaEngine::ECS::DirectionalLightComponent* DirectionalLight(
        std::size_t index) const;
    [[nodiscard]] const SagaEngine::ECS::LocalLightComponent* LocalLight(std::size_t index) const;
    /// Where the entity's sprite animation is, kept while the scene plays
    /// for the picture drawn and the scripts that play its clips. nullptr
    /// for an entity without a SpriteAnimation.
    [[nodiscard]] SagaRuntime::Play::RuntimeSpriteAnimatorState* SpriteAnimator(std::size_t index);
    /// The same for an entity with a CharacterAnimation.
    [[nodiscard]] SagaRuntime::Play::RuntimeCharacterAnimatorState* CharacterAnimator(std::size_t index);
    /// The entities with a CharacterAnimation, destroyed ones included.
    [[nodiscard]] const std::vector<std::size_t>& Characters();

private:
    [[nodiscard]] std::span<const SagaEngine::ECS::EntityHandle> EntityOrder() const;
    SagaEngine::Simulation::WorldState state_;
    SagaEngine::Scripting::WorldStateScriptWorld script_{state_};
    std::vector<RuntimeEntityDefinition> definitions_;
    bool twoDimensional_ = false;
    std::array<double, 2> gravity2D_{0.0, -9.81};
    std::vector<std::size_t> templateTops_;  ///< Player template objects with no parent.
    std::vector<std::size_t> playerStarts_;  ///< Player starts in the world.
    std::size_t nextStart_ = 0;
    std::map<std::uint32_t, std::vector<SagaEngine::Scripting::ScriptEntityHandle>> playerCopies_;
    std::vector<RuntimeStoredCopy> storedCopies_;
    mutable std::unique_ptr<SagaEngine::Core::JobSystem> transformJobs_;
    mutable std::vector<SagaEngine::ECS::EntityHandle> entityOrder_;
    std::vector<SagaRuntime::Play::RuntimeSpriteAnimatorState> spriteAnimators_;
    std::vector<SagaRuntime::Play::RuntimeCharacterAnimatorState> characterAnimators_;
    std::vector<std::size_t> characters_;
    std::size_t charactersLooked_ = 0; ///< Definitions looked through for characters_.
};

/// Scripts play the clips of the sprites and characters in the world it is
/// given. An object without an animation of its own speaks for the nearest
/// character below it, so the behavior of a player moves the model it carries.
class RuntimeAnimationPort final : public SagaEngine::Scripting::ISagaScriptAnimationPort
{
public:
    /// The world of the scene that plays; nullptr between scenes.
    void SetWorld(RuntimeWorld* world) noexcept { world_ = world; }

    bool Play(SagaEngine::Scripting::ScriptEntityHandle entity, const std::string& clip,
              double speed) override;
    bool Stop(SagaEngine::Scripting::ScriptEntityHandle entity) override;
    [[nodiscard]] bool IsPlaying(SagaEngine::Scripting::ScriptEntityHandle entity,
                                 const std::string& clip) const override;
    [[nodiscard]] int Frame(SagaEngine::Scripting::ScriptEntityHandle entity) const override;
    bool TakeEvent(SagaEngine::Scripting::ScriptEntityHandle entity, const std::string& name) override;
    bool Character(SagaEngine::Scripting::ScriptAnimationOperation operation,
                   SagaEngine::Scripting::ScriptEntityHandle entity, const std::string& clip, double value,
                   int& result) override;

private:
    struct Animated
    {
        const SagaRuntime::Play::RuntimeSpriteAnimation* animation = nullptr;
        SagaRuntime::Play::RuntimeSpriteAnimatorState* state = nullptr;
    };
    struct Character3D
    {
        const SagaRuntime::Play::RuntimeCharacterAnimation* animation = nullptr;
        SagaRuntime::Play::RuntimeCharacterAnimatorState* state = nullptr;
    };
    [[nodiscard]] Animated Find(SagaEngine::Scripting::ScriptEntityHandle entity) const;
    [[nodiscard]] Character3D FindCharacter(SagaEngine::Scripting::ScriptEntityHandle entity) const;
    RuntimeWorld* world_ = nullptr;
};

class RuntimeScriptInputPort final : public SagaEngine::Scripting::ISagaScriptInputPort
{
public:
    using Policy = std::map<std::string, std::set<std::string>>;
    using Operation = SagaEngine::Scripting::ScriptInputContextOperation;
    using ContextPolicy = std::map<std::string, std::map<std::string, std::set<Operation>>>;
    explicit RuntimeScriptInputPort(Policy policy, ContextPolicy contexts = {})
        : policy_(std::move(policy)), contexts_(std::move(contexts)) {}
    using ProfileOp = SagaEngine::Scripting::ScriptProfileOperation;
    using ProfileResult = SagaEngine::Scripting::ScriptProfileResult;
    using ProfileStatus = SagaEngine::Scripting::ScriptProfileStatus;
    using InputMap = SagaRuntime::Play::RuntimeInputMapArtifact;
    static std::filesystem::path ProfilePath(std::string_view project, std::string_view artifact);
    [[nodiscard]] bool Configure(const InputMap& input, std::filesystem::path file = {});
    const InputMap& EffectiveMap() const noexcept { return effective_; }
    // Local Play stays offline until a transport supplies a synchronized target tick.
    using SendInput = std::function<bool(std::span<const std::uint8_t>)>;
    [[nodiscard]] bool ConnectInput(SagaEngine::Input::InputCommandLayout layout,
                                    std::uint32_t firstServerTick, SendInput send,
                                    std::uint32_t serverHz = 60);
    [[nodiscard]] bool StartInputRecording(std::uint32_t maxTicks = SagaEngine::Input::InputReplay::kMaxTicks);
    [[nodiscard]] const SagaEngine::Input::InputReplay* Recording() const noexcept
    { return network_ ? network_->recording.get() : nullptr; }
    [[nodiscard]] std::unique_ptr<SagaEngine::Input::InputReplay> TakeInputRecording() noexcept;
    void DisconnectInput() noexcept { network_.reset(); }
    void StepNetworkInput(std::uint32_t localHz, std::uint32_t earliestTick = 0);
    [[nodiscard]] bool QueueReplayTick(SagaEngine::Input::InputReplay& replay, std::uint32_t target);
    void FlushNetworkInput();
    [[nodiscard]] bool ReceiveInputBinding(const SagaEngine::Networking::Packet& packet)
    { return network_ && network_->stream.ReceiveZoneBinding(packet); }
    [[nodiscard]] bool ReconcileMovement(SagaEngine::ServerAuthority::Simulation::MovementPrediction& prediction,
                                         const SagaEngine::Networking::Packet& packet);
    [[nodiscard]] bool ReceiveInputAck(std::span<const std::uint8_t> frame);
    [[nodiscard]] const SagaEngine::Input::InputCommandStream* CommandStream() const noexcept
    { return network_ ? &network_->stream : nullptr; }
    bool Capturing() const noexcept { return capture_.has_value(); }
    std::uint64_t BindingRevision() const noexcept { return revision_; }
    ProfileResult Profile(ProfileOp operation, const std::string& action = {},
        const std::string& device = {}, const std::string& original = {},
        const std::string& value = {}) override;
    const SagaEngine::Input::InputActionSet& Poll(const SagaEngine::Input::RawInputFrame& raw,
                                                    bool cancel, std::string_view injection,
                                                    const SagaEngine::Input::RawInputFrame* physical = nullptr,
                                                    std::span<const std::string> buttons = {});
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
    /// Whether a script asked to hold the mouse cursor in the window. The
    /// window applies it while it has focus and lets go when it loses focus.
    [[nodiscard]] bool CursorLockWanted() const noexcept { return cursorLocked_; }
    /// Retain the most recent hit until a fixed update can observe it.
    void ConsumePointerInput() noexcept;
    void SetClicked(SagaEngine::Scripting::ScriptEntityHandle entity) noexcept { clicked_ = entity; }
    [[nodiscard]] SagaEngine::Scripting::ScriptEntityHandle Clicked() const override { return clicked_; }
private:
    [[nodiscard]] bool Allowed(
        const SagaEngine::Scripting::ScriptStateContext&, const std::string&) const;
    // The authored control identifies a slot even after repeated edits or array reordering.
    using Slot = std::tuple<std::string, std::string, std::string>;
    using Overrides = std::map<Slot, std::string>;
    struct Profiles
    {
        std::string active = "Default";
        std::map<std::string, Overrides> players{{"Default", {}}};
    };
    struct Compiled
    {
        SagaEngine::Input::InputActionSet actions;
        std::set<std::string> vectors;
        std::map<std::string, SagaEngine::Input::DigitalControl, std::less<>> primary;
    };
    bool Compile(const InputMap&, Compiled&) const;
    ProfileStatus Build(const Overrides&, InputMap&, Compiled&) const;
    bool Load(Profiles&) const;
    bool Save(const Profiles&) const;
    struct Connection
    {
        SagaEngine::Input::InputCommandStream stream;
        std::unique_ptr<SagaEngine::Input::InputReplay> recording;
        SendInput send;
        std::uint32_t nextTick = 0;
        std::uint32_t serverHz = 0;
        std::uint64_t tickRemainder = 0;
        std::uint64_t timestampUs = 0;
    };
    std::unique_ptr<Connection> network_;
    Profiles profiles_;
    std::filesystem::path profileFile_;
    InputMap defaults_, effective_;
    std::uint64_t revision_ = 0;
    std::optional<Slot> capture_;
    ProfileStatus status_ = ProfileStatus::Ok;
    bool storageError_ = false;

    Policy policy_;
    ContextPolicy contexts_;
    SagaEngine::Input::InputActionSet actions_;
    std::set<std::string> vectors_;
    bool sampled_ = false;
    bool keysPending_ = false;
    bool cursorLocked_ = false;
    SagaEngine::Scripting::ScriptEntityHandle clicked_{};
    std::map<std::string, SagaEngine::Input::DigitalControl, std::less<>> primary_;
    std::set<std::string> pressed_;
    std::set<std::string> held_;
    std::set<std::string> released_;
};

/// A scene a script can ask for, by either name.
struct RuntimeSceneChoice
{
    std::string id;
    std::string name;
};

/// Why this process may not change the scene itself.
enum class RuntimeSceneRule
{
    Allowed,
    PlayersFollowServer, ///< A multiplayer client: the server decides.
    EvidenceRun,         ///< A scripted evidence run checks one scene.
};

/// Scene clock, exit and scene changes requested by scripts. The scheduler
/// checks the clock between ticks, including while gameplay is paused.
class RuntimeControlPort final : public SagaEngine::Scripting::ISagaScriptRuntimePort
{
public:
    bool Clock(SagaEngine::Scripting::ScriptClockOperation operation, double value, double& result) override;
    RuntimeGameClock& GameClock() noexcept { return clock_; }
    const RuntimeGameClock& GameClock() const noexcept { return clock_; }
    SagaEngine::Scripting::ScriptHostOperationResult RequestExit(
        const SagaEngine::Scripting::ScriptStateContext&) override;
    /// The last accepted request of a tick wins. A refused one is reported
    /// on standard output, once per behavior and scene, and changes nothing.
    SagaEngine::Scripting::ScriptHostOperationResult LoadScene(
        const SagaEngine::Scripting::ScriptStateContext& context,
        const std::string& scene) override;

    void SetScenes(std::vector<RuntimeSceneChoice> scenes, RuntimeSceneRule rule);
    /// The scene running now, by id: LoadScene with no name starts it again.
    void SetCurrentScene(std::string id) { current_ = std::move(id); clock_ = {}; }
    /// Index of the scene with this id or, failing that, this name.
    [[nodiscard]] std::optional<std::size_t> FindScene(std::string_view scene) const;
    /// The known scenes, for a message: "Menu, Level2".
    [[nodiscard]] std::string SceneNames() const;
    /// The scene to switch to, as an index into the known scenes.
    [[nodiscard]] std::optional<std::size_t> RequestedScene() const noexcept { return scene_; }
    void ClearScene() noexcept { scene_.reset(); }

    [[nodiscard]] bool Requested() const noexcept { return requested_; }
    void Reset() noexcept { requested_ = false; scene_.reset(); }

private:
    void Report(const std::string& behavior, const std::string& scene, const std::string& problem);

    bool requested_ = false;
    RuntimeGameClock clock_;
    std::vector<RuntimeSceneChoice> scenes_;
    RuntimeSceneRule rule_ = RuntimeSceneRule::Allowed;
    std::optional<std::size_t> scene_;
    std::string current_;
    std::set<std::pair<std::string, std::string>> reported_;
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
        RuntimeStateStore& stateStore, RuntimeScriptInputPort& inputPort, RuntimeControlPort& controlPort,
        SagaEngine::Scripting::ISagaScriptNetPort* netPort = nullptr,
        SagaEngine::Scripting::ISagaScriptSoundPort* soundPort = nullptr,
        SagaEngine::Scripting::ISagaScriptAnimationPort* animationPort = nullptr,
        SagaEngine::Scripting::ISagaScriptCameraPort* cameraPort = nullptr,
        SagaEngine::Scripting::ISagaScriptGraphicsPort* graphicsPort = nullptr,
        SagaEngine::Scripting::ISagaScriptSubscenePort* subscenePort = nullptr);
    [[nodiscard]] std::optional<RuntimePlayError> Start(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts, RuntimeWorld& world,
        RuntimeScriptContracts& contracts);
    /// After Stop: points the host at the next scene's world, or at none
    /// between worlds. The loaded code and Shared values stay.
    [[nodiscard]] std::optional<RuntimePlayError> BeginScene(RuntimeWorld* world);
    /// Starts the behaviors of the scene given to BeginScene.
    [[nodiscard]] std::optional<RuntimePlayError> StartScene(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeWorld& world,
        const RuntimeScriptContracts& contracts);
    [[nodiscard]] RuntimeNamedActionTarget MakeActionTarget(const RuntimeScriptContracts& contracts);
    /// Ends the behaviors of removed objects (OnDestroy), starts the
    /// behaviors of copies made since the last update (OnCreate, OnStart),
    /// then updates the behaviors active at the start of this batch.
    [[nodiscard]] bool Update(double fixedDelta);
    /// Writes what behaviors got wrong in an update that went on anyway.
    void ReportScriptErrors(const SagaEngine::Scripting::ScriptHostOperationResult& result);
    [[nodiscard]] std::size_t InstanceCount() const;
    [[nodiscard]] std::optional<RuntimePlayError> Stop();

private:
    [[nodiscard]] std::optional<RuntimePlayError> StartInstances(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeWorld& world,
        const RuntimeScriptContracts& contracts, SagaEngine::Scripting::ScriptPackageHandle package,
        std::shared_ptr<SagaEngine::Scripting::CSharpBehaviorBackend> backend);
    /// Creates and starts the behavior of the entity at `index`, if it has one.
    [[nodiscard]] std::optional<RuntimePlayError> StartEntity(std::size_t index);
    [[nodiscard]] std::optional<RuntimePlayError> StartBehavior(
        std::size_t index, const RuntimeEntityDefinition& entity,
        const SagaRuntime::Play::RuntimeScriptBehavior& behavior);
    void RetireRemovedEntities();

    SagaEngine::Scripting::CSharpScriptHost host;
    SagaEngine::Scripting::ScriptLifecycleService lifecycle;
    /// What behaviors got wrong, each said once in the log.
    std::set<std::string> reportedErrors_;
    std::map<std::pair<std::string, std::string>, SagaEngine::Scripting::ScriptInstanceHandle> instances;
    std::vector<SagaEngine::Scripting::ScriptInstanceHandle> updateOrder;
    std::vector<SagaEngine::Scripting::ScriptInstanceHandle> activeUpdates_;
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
