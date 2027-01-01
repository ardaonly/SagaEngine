// SPDX-License-Identifier: MPL-2.0

#include "RuntimeScriptSession.h"

#include "RuntimePlayWarnings.h"
#include <SagaEngine/ServerAuthority/Simulation/MovementPrediction.h>

#include "RuntimeArtifactSession.h"
#include "RuntimeScriptContracts.h"

#include <SagaEngine/ECS/Components/EntityStateComponent.h>
#include <SagaEngine/ECS/Components/TintComponent.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace SagaRuntimeApp
{
namespace Scripting = SagaEngine::Scripting;
namespace Play = SagaRuntime::Play;

namespace
{
[[nodiscard]] SagaEngine::Math::Transform ToTransform(const Play::RuntimeTransform& source) noexcept
{
    const auto f = [](const double value) { return static_cast<float>(value); };
    return {{f(source.position[0]), f(source.position[1]), f(source.position[2])},
            {f(source.rotation[0]), f(source.rotation[1]), f(source.rotation[2]),
             f(source.rotation[3])},
            {f(source.scale[0]), f(source.scale[1]), f(source.scale[2])}};
}

[[nodiscard]] RuntimeEntityDefinition DefinitionOf(const Play::RuntimeSceneEntity& entity)
{
    return {entity.entityId, entity.name, entity.meshRenderer,
            entity.scriptBehaviors, entity.actionBindings, entity.triggerParticipant,
            entity.triggerVolume, entity.eventBindings, entity.rigidBody, entity.collider,
            entity.primaryCamera, entity.verticalFovDegrees, entity.nearClip, entity.farClip,
            entity.orthographicSize, entity.kind, entity.place, entity.sprite,
            entity.spriteAnimation, entity.camera2D, entity.parallax, entity.joints2D, entity.foldlight};
}

/// "behavior://project/retro-raid.door" gives "door": the name a creator gave it.
[[nodiscard]] std::string BehaviorClassName(const std::string& behaviorModuleId)
{
    auto name = behaviorModuleId.substr(behaviorModuleId.find_last_of('/') + 1);
    if (const auto dot = name.find_last_of('.'); dot != std::string::npos) name.erase(0, dot + 1);
    return name.empty() ? behaviorModuleId : name;
}
} // namespace

RuntimeWorld::RuntimeWorld(const Play::RuntimeSceneArtifact& scene, const bool singlePlayer)
    : twoDimensional_(scene.twoDimensional)
{
    gravity2D_ = Play::Gravity2DOf(scene);
    namespace ECS = SagaEngine::ECS;
    const auto f = [](const double value) { return static_cast<float>(value); };
    definitions_.reserve(scene.entities.size());
    for (const auto& entity : scene.entities)
    {
        const auto handle = script_.AddEntity(entity.entityId, entity.name);
        definitions_.push_back(DefinitionOf(entity));
        (void)script_.Set(handle, ECS::TransformComponent{ToTransform(entity.transform), {}});
        (void)script_.Set(handle, ECS::EntityStateComponent{entity.active, entity.visible});
        (void)script_.Set(handle, ECS::TintComponent{{
            f(entity.tint[0]), f(entity.tint[1]), f(entity.tint[2]), f(entity.tint[3])}});
        if (entity.directionalLight)
            (void)script_.Set(handle, ECS::DirectionalLightComponent{
                {f(entity.lightColor[0]), f(entity.lightColor[1]), f(entity.lightColor[2])},
                f(entity.lightIntensity), entity.castsShadows});
        if (entity.localLight)
        {
            const auto& light = *entity.localLight;
            (void)script_.Set(handle, ECS::LocalLightComponent{light.spot,
                {f(light.color[0]), f(light.color[1]), f(light.color[2])},
                f(light.intensity), f(light.range),
                f(light.innerConeDegrees), f(light.outerConeDegrees)});
        }
    }
    // Parents are linked once every entity exists, so a child may come
    // before its parent in the scene; destroying a parent destroys its children.
    for (std::size_t index = 0; index < definitions_.size(); ++index)
        if (const auto& parent = scene.entities[index].parentEntityId)
            (void)script_.SetParent(HandleAt(index), script_.Find(*parent));
    // Stored objects wait out of play. Their children follow them: a
    // child is only active and visible when its ancestors are.
    using Place = Play::RuntimeScenePlace;
    const Play::RuntimeSceneEntity* start = nullptr;
    for (const auto& entity : scene.entities)
        if (entity.kind == "PlayerStart" && entity.place == Place::World)
        {
            start = &entity;
            break;
        }
    for (std::size_t index = 0; index < definitions_.size(); ++index)
    {
        const auto& entity = scene.entities[index];
        if (entity.kind == "PlayerStart" && entity.place == Place::World) playerStarts_.push_back(index);
        if (entity.place == Place::PlayerTemplate && !singlePlayer && !entity.parentEntityId)
            templateTops_.push_back(index);
        if (entity.place == Place::World) continue;
        if (entity.place == Place::PlayerTemplate && singlePlayer)
        {
            // The one player's character: the template itself, so it keeps
            // its ids, standing where the first player start is.
            definitions_[index].place = Place::World;
            if (!entity.parentEntityId && start)
            {
                auto transform = ToTransform(entity.transform);
                const auto at = ToTransform(start->transform);
                transform.position = at.position;
                transform.rotation = at.rotation;
                (void)script_.Set(HandleAt(index), ECS::TransformComponent{transform, {}});
            }
            continue;
        }
        if (!entity.parentEntityId)
            (void)script_.Set(HandleAt(index), ECS::EntityStateComponent{false, false});
    }
    // Entities scripts create get a bare definition: an id and a name.
    script_.SetEntityCreatedListener([this](const Scripting::ScriptEntityHandle handle)
    {
        RuntimeEntityDefinition definition;
        definition.entityId = std::string(script_.StableId(handle));
        definition.name = std::string(script_.Name(handle));
        definitions_.push_back(std::move(definition));
    });
    // A copy has its original's mesh, collider, body and behavior; its parent
    // lives in the script world. Scene bindings name the original, so the
    // copy has none of them.
    script_.SetEntityClonedListener(
        [this](const Scripting::ScriptEntityHandle original, const Scripting::ScriptEntityHandle copy)
    {
        auto definition = definitions_[original.value - 1];
        if (definition.place != Play::RuntimeScenePlace::World)
        {
            // One record per copy made: its top, then the children under it.
            const auto parent = script_.Parent(copy);
            auto* last = storedCopies_.empty() ? nullptr : &storedCopies_.back();
            if (last && parent.IsValid() &&
                std::any_of(last->entities.begin(), last->entities.end(),
                    [&](const auto made) { return made.value == parent.value; }))
                last->entities.push_back(copy);
            else
                storedCopies_.push_back({original, {copy}});
        }
        definition.entityId = std::string(script_.StableId(copy));
        definition.name = std::string(script_.Name(copy));
        definition.actionBindings.clear();
        definition.eventBindings.clear();
        definition.primaryCamera = false;
        // A copy of a stored object is in play: it lives in the world, and
        // the top of the copy turns on, since the original waited switched off.
        if (definition.place != Play::RuntimeScenePlace::World)
        {
            definition.place = Play::RuntimeScenePlace::World;
            if (!script_.Parent(copy).IsValid())
                (void)script_.Set(copy, ECS::EntityStateComponent{true, true});
        }
        definitions_.push_back(std::move(definition));
    });
}

std::vector<Scripting::ScriptEntityHandle> RuntimeWorld::AddPlayer(const std::uint32_t player)
{
    std::vector<Scripting::ScriptEntityHandle> tops;
    for (const auto index : templateTops_)
    {
        const auto made = script_.CloneEntity(HandleAt(index));
        if (!made.succeeded) continue;
        // Players take the starts in turn; with none, the template's own spot.
        if (!playerStarts_.empty())
        {
            const auto start = HandleAt(playerStarts_[nextStart_ % playerStarts_.size()]);
            if (const auto at = script_.GetPosition(start); at.Succeeded())
                (void)script_.SetPosition(made.entity, at.position);
            if (const auto turn = script_.GetRotation(start); turn.Succeeded())
                (void)script_.SetRotation(made.entity, turn.rotation);
        }
        tops.push_back(made.entity);
    }
    if (!tops.empty()) ++nextStart_;
    auto& mine = playerCopies_[player];
    mine.insert(mine.end(), tops.begin(), tops.end());
    return tops;
}

void RuntimeWorld::RemovePlayer(const std::uint32_t player)
{
    const auto found = playerCopies_.find(player);
    if (found == playerCopies_.end()) return;
    for (const auto top : found->second)
        if (!script_.IsDestroyed(top)) (void)script_.DestroyEntity(top);
    playerCopies_.erase(found);
}

std::optional<std::size_t> RuntimeWorld::IndexOf(
    const Scripting::ScriptEntityHandle entity) const noexcept
{
    if (entity.value == 0 || entity.value > definitions_.size()) return std::nullopt;
    return static_cast<std::size_t>(entity.value - 1);
}

bool RuntimeWorld::IsActive(const std::size_t index) const
{
    const auto entity = script_.EcsEntity(HandleAt(index));
    return entity && state_.StateInHierarchy(*entity).active;
}

bool RuntimeWorld::IsVisible(const std::size_t index) const
{
    const auto entity = script_.EcsEntity(HandleAt(index));
    return entity && state_.StateInHierarchy(*entity).visible;
}

const SagaEngine::Math::Transform* RuntimeWorld::LocalTransform(const std::size_t index) const
{
    const auto* transform = script_.Get<SagaEngine::ECS::TransformComponent>(HandleAt(index));
    return transform != nullptr ? &transform->transform : nullptr;
}

std::span<const SagaEngine::ECS::EntityHandle> RuntimeWorld::EntityOrder() const
{
    // slots stay put and the world checks the generation even if an id is used again
    if (entityOrder_.empty()) entityOrder_.reserve(definitions_.size());
    while (entityOrder_.size() < definitions_.size())
    {
        const auto handle = HandleAt(entityOrder_.size());
        entityOrder_.push_back(script_.EcsEntity(handle).value_or(SagaEngine::ECS::EntityHandle{}));
    }
    return entityOrder_;
}

std::vector<SagaEngine::ECS::HierarchyState> RuntimeWorld::WorldStates() const
{
    return state_.StatesInHierarchy(EntityOrder());
}

std::vector<SagaEngine::Math::AffineTransform> RuntimeWorld::WorldTransforms() const
{
    const auto order = EntityOrder();
    if (!transformJobs_ && order.size() >= SagaEngine::ECS::WorldState::kParallelTransformThreshold)
        transformJobs_ = std::make_unique<SagaEngine::Core::JobSystem>(1);
    return state_.WorldTransforms(order, transformJobs_.get());
}

std::array<float, 4> RuntimeWorld::Tint(const std::size_t index) const
{
    const auto* tint = script_.Get<SagaEngine::ECS::TintComponent>(HandleAt(index));
    return tint != nullptr ? tint->rgba : std::array<float, 4>{1.0F, 1.0F, 1.0F, 1.0F};
}

const SagaEngine::ECS::DirectionalLightComponent* RuntimeWorld::DirectionalLight(
    const std::size_t index) const
{
    return script_.Get<SagaEngine::ECS::DirectionalLightComponent>(HandleAt(index));
}

const SagaEngine::ECS::LocalLightComponent* RuntimeWorld::LocalLight(const std::size_t index) const
{
    return script_.Get<SagaEngine::ECS::LocalLightComponent>(HandleAt(index));
}

Play::RuntimeSpriteAnimatorState* RuntimeWorld::SpriteAnimator(const std::size_t index)
{
    if (index >= definitions_.size() || !definitions_[index].spriteAnimation) return nullptr;
    // Copies made while playing get their own place in their flipbook.
    if (spriteAnimators_.size() < definitions_.size()) spriteAnimators_.resize(definitions_.size());
    return &spriteAnimators_[index];
}

RuntimeAnimationPort::Animated RuntimeAnimationPort::Find(const Scripting::ScriptEntityHandle entity) const
{
    if (world_ == nullptr) return {};
    const auto index = world_->IndexOf(entity);
    if (!index || world_->IsDestroyed(*index)) return {};
    auto* state = world_->SpriteAnimator(*index);
    if (state == nullptr) return {};
    return {&*world_->Definitions()[*index].spriteAnimation, state};
}

bool RuntimeAnimationPort::Play(const Scripting::ScriptEntityHandle entity, const std::string& clip,
                                const double speed)
{
    const auto found = Find(entity);
    return found.state != nullptr && Play::PlaySpriteClip(*found.animation, *found.state, clip, speed);
}

bool RuntimeAnimationPort::Stop(const Scripting::ScriptEntityHandle entity)
{
    const auto found = Find(entity);
    if (found.state == nullptr) return false;
    Play::StopSpriteClip(*found.state);
    return true;
}

bool RuntimeAnimationPort::IsPlaying(const Scripting::ScriptEntityHandle entity, const std::string& clip) const
{
    const auto found = Find(entity);
    return found.state != nullptr && Play::SpriteClipShowing(*found.animation, *found.state, clip);
}

int RuntimeAnimationPort::Frame(const Scripting::ScriptEntityHandle entity) const
{
    const auto found = Find(entity);
    return found.state != nullptr ? Play::SpriteFrameShowing(*found.state) : 0;
}

bool RuntimeAnimationPort::TakeEvent(const Scripting::ScriptEntityHandle entity, const std::string& name)
{
    const auto found = Find(entity);
    return found.state != nullptr && Play::TakeSpriteEvent(*found.state, name);
}

bool RuntimeScriptInputPort::Compile(const InputMap& input, Compiled& compiled) const
{
    auto& [actions, vectors, primary] = compiled;
    std::set<std::string> authored;
    std::set<std::string> keyContexts{""};
    for (const auto& context : input.contexts)
        if (!actions.DefineContext(context.contextId, context.priority, context.exclusive, context.enabled))
            return false;
    for (const auto& action : input.actions)
    {
        using namespace SagaEngine::Input;
        authored.insert(action.actionId);
        // Share the game's initial layers (for example Global with WASD).
        // Temporary exclusive overlays such as a pause menu keep their input.
        if (action.runtimeRole == "Gameplay" && actions.IsContextActive(action.context))
            keyContexts.insert(action.context);
        if (action.valueType == "Axis2D") vectors.insert(action.actionId);
        else if (action.valueType != "Button" && action.valueType != "Axis1D") return false;
        for (const auto& binding : action.bindings)
        {
            if (action.valueType != "Button")
            {
                const auto type = action.valueType == "Axis2D" ? ActionValueType::Axis2D : ActionValueType::Axis1D;
                const auto source = ParseAxisBinding(type, binding.device, binding.control, binding.direction,
                    {binding.deadZone, binding.saturation, binding.exponent, binding.invertX, binding.invertY});
                if (!source || !actions.BindAxis(action.actionId, type, *source, action.context, action.consumeInput))
                    return false;
                continue;
            }
            const auto control = SagaEngine::Input::ParseDigitalControl(binding.device, binding.control);
            if (!control || !actions.Bind(action.actionId, *control, action.context, action.consumeInput))
                return false;
            auto [it, inserted] = primary.try_emplace(action.actionId, *control);
            if (!inserted && binding.device == "Keyboard" &&
                !std::holds_alternative<SagaEngine::Input::KeyCode>(it->second)) it->second = *control;
        }
    }
    for (const auto& interaction : input.interactions)
    {
        authored.insert(interaction.actionId);
        const auto type = SagaEngine::Input::ParseInteractionType(interaction.type);
        if (!type || !actions.BindInteraction(interaction.actionId, *type, interaction.inputs,
                                               interaction.durationMs, interaction.windowMs)) return false;
    }
    // Rebuild the same set of observations when a player rebinds an action.
    // Empty authored actions also reserve their names. Nothing is added to
    // the project's input map, the dispatch list or the network profile.
    for (const auto& entry : policy_)
        for (const auto& name : entry.second)
        {
            if (authored.contains(name) || actions.IsObservedKey(name)) continue;
            const auto keys = SagaEngine::Input::ParseKeyboardKeys(name);
            if (keys && !actions.ObserveKey(name, *keys, keyContexts)) return false;
        }
    return true;
}

bool RuntimeScriptInputPort::ConnectInput(SagaEngine::Input::InputCommandLayout layout,
                                         std::uint32_t firstServerTick, SendInput send,
                                         std::uint32_t serverHz)
{
    if (network_ || !send || serverHz == 0 || serverHz > 1000) return false;
    auto connection = std::make_unique<Connection>();
    if (!connection->stream.Configure(actions_, std::move(layout))) return false;
    connection->nextTick = firstServerTick;
    connection->serverHz = serverHz;
    connection->send = std::move(send);
    network_ = std::move(connection);
    return true;
}

bool RuntimeScriptInputPort::StartInputRecording(std::uint32_t maxTicks)
{
    if (!network_ || network_->recording) return false;
    auto recording = std::make_unique<SagaEngine::Input::InputReplay>();
    if (recording->Record(network_->stream, network_->serverHz, maxTicks) !=
        SagaEngine::Input::ReplayResult::Ok) return false;
    network_->recording = std::move(recording);
    return true;
}

std::unique_ptr<SagaEngine::Input::InputReplay> RuntimeScriptInputPort::TakeInputRecording() noexcept
{
    if (!network_) return {};
    auto recording = std::move(network_->recording);
    if (recording) recording->Stop();
    return recording;
}

void RuntimeScriptInputPort::StepNetworkInput(std::uint32_t localHz, std::uint32_t earliestTick)
{
    if (!network_ || localHz == 0) return;
    auto& connection = *network_;
    connection.nextTick = std::max(connection.nextTick, earliestTick);
    // Integer resampling avoids drift between a 60 Hz client and e.g. a 64 Hz zone.
    connection.tickRemainder += connection.serverHz;
    while (connection.tickRemainder >= localHz)
    {
        connection.tickRemainder -= localHz;
        const auto tick = connection.nextTick++;
        const auto status = connection.recording
            ? connection.recording->QueueTick(connection.stream, tick, connection.timestampUs, connection.serverHz)
            : connection.stream.QueueTick(tick, connection.timestampUs);
        if (status != SagaEngine::Input::QueueInputResult::Queued &&
            status != SagaEngine::Input::QueueInputResult::Full)
        {
            DisconnectInput(); // A wrapped clock needs a fresh session.
            return;
        }
    }
    FlushNetworkInput();
}

bool RuntimeScriptInputPort::QueueReplayTick(SagaEngine::Input::InputReplay& replay, std::uint32_t target)
{
    using namespace SagaEngine::Input;
    if (!network_ || network_->recording || replay.Mode() != ReplayMode::Playing) return false;
    const auto hz = network_->serverHz;
    const auto time = static_cast<std::uint64_t>(replay.Cursor()) * 1'000'000 / hz;
    return replay.QueueTick(network_->stream, target, time, hz) == QueueInputResult::Queued;
}

void RuntimeScriptInputPort::FlushNetworkInput()
{
    if (network_) network_->stream.FlushZone(network_->send);
}

bool RuntimeScriptInputPort::ReconcileMovement(
    SagaEngine::ServerAuthority::Simulation::MovementPrediction& prediction,
    const SagaEngine::Networking::Packet& packet)
{
    return network_ && prediction.Reconcile(network_->stream, packet);
}

bool RuntimeScriptInputPort::ReceiveInputAck(std::span<const std::uint8_t> frame)
{
    return network_ && network_->stream.ReceiveZoneAck(frame);
}

const SagaEngine::Input::InputActionSet& RuntimeScriptInputPort::Poll(
    const SagaEngine::Input::RawInputFrame& raw, bool cancel, std::string_view injection,
    const SagaEngine::Input::RawInputFrame* physical, std::span<const std::string> buttons)
{
    sampled_ = !cancel;
    keysPending_ = !cancel && !capture_;
    if (network_) network_->timestampUs = raw.frameTimestampUs;
    if (cancel)
    {
        clicked_ = {};
        if (capture_) Profile(ProfileOp::CancelCapture);
        if (network_) network_->stream.CancelInput();
        actions_.Cancel();
        return actions_;
    }
    if (capture_)
    {
        ConsumePointerInput();
        actions_.Advance(raw, true);
        const auto& source = physical ? *physical : raw;
        if (const auto key = SagaEngine::Input::CaptureDigitalControl(source, std::get<1>(*capture_)))
        {
            auto [action, device, original] = std::move(*capture_);
            capture_.reset();
            status_ = *key == "Escape" ? ProfileStatus::Cancelled :
                Profile(ProfileOp::Rebind, action, device, original, *key).status;
        }
        return actions_;
    }
    actions_.Advance(raw);
    for (const auto& button : buttons) actions_.TriggerButton(button);
    if (network_) network_->stream.Sample(actions_);
    if (const auto it = primary_.find(injection); it != primary_.end()) actions_.Tap(it->second);
    actions_.AccumulatePointerDeltas();
    return actions_;
}

Scripting::ScriptStateBoolResult RuntimeScriptInputPort::Context(
    const Scripting::ScriptStateContext& caller, const std::string& name, Operation operation)
{
    Scripting::ScriptStateBoolResult result;
    // The cursor is the game's, not a context's: the host checked that the
    // behavior reads input, and the name is not looked at.
    if (operation == Operation::LockCursor || operation == Operation::UnlockCursor ||
        operation == Operation::IsCursorLocked)
    {
        if (operation != Operation::IsCursorLocked) cursorLocked_ = operation == Operation::LockCursor;
        result.succeeded = true;
        result.value = cursorLocked_;
        return result;
    }
    const auto behavior = contexts_.find(caller.behaviorId);
    if (behavior == contexts_.end()) return result;
    const auto grant = behavior->second.find(name);
    if (grant == behavior->second.end() || !grant->second.contains(operation)) return result;
    switch (operation)
    {
    case Operation::Push: result.value = actions_.PushContext(name); break;
    case Operation::Pop: result.value = actions_.PopContext(name); break;
    case Operation::IsActive: result.value = actions_.IsContextActive(name); break;
    default: return result;
    }
    result.succeeded = true;
    return result;
}

void RuntimeScriptInputPort::Advance(
    std::set<std::string> pressed, std::set<std::string> held, std::set<std::string> released)
{
    // One poll can span several ticks, or several polls can precede a tick.
    // Feed the same pending-edge accumulator used by logical buttons.
    if (std::exchange(keysPending_, false))
        actions_.AppendObservedKeys(pressed, held, released);
    std::set_difference(held_.begin(), held_.end(), held.begin(), held.end(),
        std::inserter(released, released.end()));
    pressed_ = std::move(pressed);
    released_ = std::move(released);
    held_ = std::move(held);
}

void RuntimeScriptInputPort::Accumulate(
    std::set<std::string> pressed, std::set<std::string> held, std::set<std::string> released)
{
    // Snapshot-only clients omit releases. Explicit edges also cover a complete
    // tap or release/repress between two identical held snapshots.
    pressed.merge(pressed_);
    released.merge(released_);
    Advance(std::move(pressed), std::move(held), std::move(released));
}

void RuntimeScriptInputPort::ClearEdges()
{
    pressed_.clear();
    released_.clear();
}

void RuntimeScriptInputPort::Clear()
{
    if (network_) network_->stream.CancelInput();
    sampled_ = false;
    keysPending_ = false;
    ClearEdges();
    held_.clear();
    ConsumePointerInput();
}

void RuntimeScriptInputPort::ConsumePointerInput() noexcept
{
    actions_.ClearPointerDeltas();
    clicked_ = {};
}

bool RuntimeScriptInputPort::Allowed(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    const auto behavior = policy_.find(context.behaviorId);
    return behavior != policy_.end() && behavior->second.contains(action);
}

Scripting::ScriptStateBoolResult RuntimeScriptInputPort::Query(
    const Scripting::ScriptStateContext& context, const std::string& action,
    const Scripting::ScriptLogicalInputState state) const
{
    Scripting::ScriptStateBoolResult result;
    if (!Allowed(context, action) || actions_.Axis(action)) return result;
    result.succeeded = true;
    result.value = state == Scripting::ScriptLogicalInputState::Pressed
        ? pressed_.contains(action)
        : state == Scripting::ScriptLogicalInputState::Held
            ? held_.contains(action) : released_.contains(action);
    return result;
}

Scripting::ScriptStateDoubleResult RuntimeScriptInputPort::GetValue(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    Scripting::ScriptStateDoubleResult result;
    if (!Allowed(context, action) || vectors_.contains(action) || actions_.IsObservedKey(action)) return result;
    result.succeeded = true;
    const auto axis = actions_.Axis(action);
    result.value = axis ? (sampled_ ? axis->x : 0.0) : (held_.contains(action) ? 1.0 : 0.0);
    return result;
}

Scripting::ScriptInputVectorResult RuntimeScriptInputPort::GetVector(
    const Scripting::ScriptStateContext& context, const std::string& action) const
{
    Scripting::ScriptInputVectorResult result;
    if (!Allowed(context, action) || !vectors_.contains(action)) return result;
    const auto axis = actions_.Axis(action);
    if (!axis) return result;
    result.succeeded = true;
    if (sampled_)
    {
        result.x = axis->x;
        result.y = axis->y;
    }
    return result;
}

Scripting::ScriptHostOperationResult RuntimeControlPort::RequestExit(
    const Scripting::ScriptStateContext&)
{
    requested_ = true;
    Scripting::ScriptHostOperationResult result;
    result.succeeded = true;
    return result;
}

void RuntimeControlPort::SetScenes(std::vector<RuntimeSceneChoice> scenes, const RuntimeSceneRule rule)
{
    scenes_ = std::move(scenes);
    rule_ = rule;
}

namespace
{
/// "Level 2", "level-2.scene" and "Level2" all read "level2": a scene's name
/// as the creator types it, without letter case, spaces or marks.
std::string LooseSceneName(std::string_view name)
{
    constexpr std::string_view ending = ".scene";
    if (name.size() > ending.size() && name.substr(name.size() - ending.size()) == ending)
        name.remove_suffix(ending.size());
    std::string loose;
    for (const char c : name)
        if (std::isalnum(static_cast<unsigned char>(c)))
            loose += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return loose;
}
} // namespace

std::optional<std::size_t> RuntimeControlPort::FindScene(const std::string_view scene) const
{
    if (scene.empty()) return std::nullopt;
    for (const auto field : {&RuntimeSceneChoice::id, &RuntimeSceneChoice::name})
        for (std::size_t index = 0; index < scenes_.size(); ++index)
            if (scenes_[index].*field == scene) return index;
    // The name as the creator wrote it, such as "Level 2" for Level2.sagascene,
    // when it fits only one scene.
    const auto wanted = LooseSceneName(scene);
    if (wanted.empty()) return std::nullopt;
    std::optional<std::size_t> found;
    for (std::size_t index = 0; index < scenes_.size(); ++index)
        if (LooseSceneName(scenes_[index].id) == wanted || LooseSceneName(scenes_[index].name) == wanted)
        {
            if (found && *found != index) return std::nullopt;
            found = index;
        }
    return found;
}

void RuntimeControlPort::Report(
    const std::string& behavior, const std::string& scene, const std::string& problem)
{
    // A behavior may ask every frame; say it once.
    if (!reported_.emplace(behavior, scene).second) return;
    WarnPlay("script error", "Runtime.Script.SceneUnavailable",
        behavior + ": World.LoadScene(\"" + scene + "\"): " + problem, behavior);
}

Scripting::ScriptHostOperationResult RuntimeControlPort::LoadScene(
    const Scripting::ScriptStateContext& context, const std::string& scene)
{
    Scripting::ScriptHostOperationResult result;
    if (rule_ == RuntimeSceneRule::PlayersFollowServer)
        Report(context.behaviorId, scene, "only the server changes the scene; players follow it.");
    else if (rule_ == RuntimeSceneRule::EvidenceRun)
        Report(context.behaviorId, scene, "a scripted evidence run stays in its scene.");
    // No name means the scene that is running, for a script that restarts it.
    else if (const auto found = FindScene(scene.empty() ? current_ : scene))
    {
        scene_ = found;
        result.succeeded = true;
    }
    else
    {
        std::string known;
        for (const auto& choice : scenes_)
            known += (known.empty() ? "" : ", ") + (choice.name.empty() ? choice.id : choice.name);
        Report(context.behaviorId, scene, "the project has no scene with this name. Its scenes: " +
            known + ".");
    }
    return result;
}

RuntimeNamedActionTarget::RuntimeNamedActionTarget(Scripting::CSharpScriptHost& host,
    std::map<std::pair<std::string, std::string>, Scripting::ScriptInstanceHandle> instances,
    std::map<std::pair<std::string, std::string>, std::string> methods)
    : host_(host), instances_(std::move(instances)), methods_(std::move(methods)) {}

bool RuntimeNamedActionTarget::InvokeNamedAction(std::string_view behaviorModuleId,
    std::string_view namedActionId, std::string_view entityId)
{
    const auto instance = instances_.find({std::string(entityId), std::string(behaviorModuleId)});
    const auto method = methods_.find({std::string(behaviorModuleId), std::string(namedActionId)});
    if (method == methods_.end()) return false;
    // The object was removed during play, so its key or trigger has no one to call.
    if (instance == instances_.end()) return true;
    const auto invoked = host_.InvokeNamedAction(
        {instance->second, method->second, std::string(namedActionId)});
    if (invoked.Succeeded()) return true;
    // The method itself went wrong: say so and keep playing.
    std::string line = std::string(behaviorModuleId) + " " + std::string(namedActionId) + " failed.";
    if (!invoked.diagnostics.empty())
    {
        const auto& diagnostic = invoked.diagnostics.front();
        line += " " + diagnostic.diagnostic.message;
        if (const auto error = diagnostic.metadata.find("bridgeError");
            error != diagnostic.metadata.end() && !error->second.empty())
            line += " (" + error->second + ")";
    }
    WarnPlay("script error", "Runtime.Script.BehaviorFailed", line, std::string(behaviorModuleId));
    return true;
}

namespace
{
Scripting::CSharpScriptHostOptions MakeHostOptions(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
    RuntimeWorld& world, RuntimeStateStore& stateStore,
    RuntimeScriptInputPort& inputPort, RuntimeControlPort& controlPort,
    Scripting::ISagaScriptNetPort* netPort, Scripting::ISagaScriptSoundPort* soundPort,
    Scripting::ISagaScriptAnimationPort* animationPort)
{
    const auto& launch = artifacts.launch;
    const auto& nativeScriptLibrary = artifacts.nativeScriptLibrary;
    Scripting::CSharpScriptHostOptions hostOptions;
    if (nativeScriptLibrary.empty())
        hostOptions.runtimeBridgeAssembly =
            envelope.artifacts.at(launch.runtimeBridge.logicalReferenceId);
    hostOptions.nativeScriptLibrary = nativeScriptLibrary;
    hostOptions.world = &world.Script();
    hostOptions.statePort = &stateStore;
    hostOptions.grantStatePortAccess = true;
    hostOptions.inputPort = &inputPort;
    hostOptions.runtimePort = &controlPort;
    hostOptions.netPort = netPort;
    hostOptions.soundPort = soundPort;
    hostOptions.animationPort = animationPort;
    // A behavior that throws or misuses an object is reported, and the game
    // goes on, so one mistake doesn't end a whole play session.
    hostOptions.keepUpdatingAfterScriptErrors = true;
    // What behaviors say (Log.Info and the Say block) goes to standard output,
    // which Play keeps as SagaRuntime.log. A game that says something every
    // frame is cut off after a while so the log stays readable.
    hostOptions.logSink = [said = std::size_t{0}](const Scripting::ScriptLogEvent& event) mutable
    {
        constexpr std::size_t MaximumLines = 2000;
        if (said > MaximumLines) return;
        const char* level = event.level == Scripting::ScriptLogLevel::Error ? "error"
            : event.level == Scripting::ScriptLogLevel::Warn ? "warning" : "info";
        if (++said > MaximumLines)
            std::fputs("[script] More messages were left out.\n", stdout);
        else
            std::fprintf(stdout, "[script %s] %s: %s\n", level, event.scriptId.c_str(),
                event.message.c_str());
        std::fflush(stdout);
    };
    return hostOptions;
}

std::string DescribeHostFailure(std::string detail, const Scripting::ScriptHostOperationResult& result)
{
    if (result.diagnostics.empty()) return detail;
    const auto& diagnostic = result.diagnostics.front();
    detail += " " + diagnostic.diagnostic.code.value + ": " +
        diagnostic.diagnostic.message;
    const auto bridgeError = diagnostic.metadata.find("bridgeError");
    if (bridgeError != diagnostic.metadata.end() &&
        !bridgeError->second.empty())
        detail += " (" + bridgeError->second + ")";
    for (const auto& [key, value] : diagnostic.metadata)
        if (key != "bridgeError" && !value.empty())
            detail += " [" + key + "=" + value + "]";
    return detail;
}
} // namespace

RuntimeScriptSession::RuntimeScriptSession(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
    RuntimeWorld& world, RuntimeStateStore& stateStore,
    RuntimeScriptInputPort& inputPort, RuntimeControlPort& controlPort,
    Scripting::ISagaScriptNetPort* netPort, Scripting::ISagaScriptSoundPort* soundPort,
    Scripting::ISagaScriptAnimationPort* animationPort)
    : host(MakeHostOptions(envelope, artifacts, world, stateStore, inputPort, controlPort, netPort,
          soundPort, animationPort)),
      lifecycle(host)
{
}

std::optional<RuntimePlayError> RuntimeScriptSession::Start(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
    RuntimeWorld& world, RuntimeScriptContracts& contracts)
{
    const auto& launch = artifacts.launch;
    if (launch.apiOperations.logicalId.empty())
        return RuntimePlayError{"Runtime.Script.OperationCatalogMissing",
            "Verified script loading requires a launch manifest with an API operation catalog.",
            "ScriptLoadFailure"};

    auto csharpBackend = std::make_shared<Scripting::CSharpBehaviorBackend>(host);
    Scripting::BehaviorBackendCatalog backendCatalog;
    const auto backendRegistration = backendCatalog.Register(csharpBackend);
    if (!backendRegistration.succeeded)
        return RuntimePlayError{"Runtime.Script.BackendRegistrationFailed",
            backendRegistration.message, "ScriptLoadFailure"};
    // Native packages may omit these two managed payloads. Keep their verified
    // hashes even when only the compiled library is present.
    const auto managedPayload = [&](const Play::ArtifactIdentity& identity)
    {
        const auto file = envelope.artifacts.find(identity.logicalId);
        return Scripting::VerifiedScriptFile{
            file == envelope.artifacts.end() ? std::filesystem::path{} : file->second,
            identity.hash};
    };
    Scripting::VerifiedScriptGenerationLoadRequest loadRequest{
        .assembly = managedPayload(launch.scriptAssembly),
        .runtimeConfig = managedPayload(launch.scriptRuntimeConfig),
        .assemblyManifest = {envelope.artifacts.at(launch.scriptAssemblyManifest.logicalId), launch.scriptAssemblyManifest.hash},
        .behaviorManifest = {envelope.artifacts.at(launch.behaviors.logicalId), launch.behaviors.hash},
        .namedActionManifest = {envelope.artifacts.at(launch.namedActions.logicalId), launch.namedActions.hash},
        .capabilityManifest = {envelope.artifacts.at(launch.capabilities.logicalId), launch.capabilities.hash},
        .operationCatalog = {envelope.artifacts.at(launch.apiOperations.logicalId), launch.apiOperations.hash},
        .projectId = launch.projectId, .projectHash = launch.projectHash,
        .sourceRevision = launch.scriptSourceRevision, .sourceSetHash = launch.scriptSourceSetHash,
        .referenceManifestHash = launch.scriptReferenceManifest.hash,
        .packageGraphHash = launch.packageGraphHash,
        .packageGenerationId = launch.packageGeneration.logicalId,
        .packageGenerationHash = launch.packageGeneration.hash,
        .runtimeBridgeLogicalReferenceId = launch.runtimeBridge.logicalReferenceId,
        .runtimeBridgeHash = launch.runtimeBridge.assemblyHash, .runtimeBridgeAbi = launch.runtimeBridge.abi,
        .targetFramework = launch.runtimeBridge.targetFramework,
        .runtimeCompatibility = launch.runtimeBridge.runtimeCompatibility,
        .trust = launch.runtimeBridge.trust};
    const auto csharpResolution = backendCatalog.Resolve(
        SagaShared::Behavior::CSharpBehaviorLanguage);
    if (!csharpResolution.succeeded || csharpResolution.backend != csharpBackend.get())
        return RuntimePlayError{"Runtime.Script.BackendUnavailable",
            csharpResolution.message, "ScriptLoadFailure"};
    const auto package = csharpBackend->LoadVerifiedGeneration(loadRequest);
    if (!package.Succeeded())
        return RuntimePlayError{"Runtime.Script.PackageLoadFailed",
            DescribeHostFailure(
                "Verified script assembly could not be loaded.", package),
            "ScriptLoadFailure"};
    if (auto error = contracts.Validate(artifacts, world, backendCatalog)) return error;
    return StartInstances(envelope, world, contracts, package.package, csharpBackend);
}

std::optional<RuntimePlayError> RuntimeScriptSession::BeginScene(RuntimeWorld* world)
{
    world_ = world;
    startedEntities_ = 0;
    if (host.BeginScene(world == nullptr ? nullptr : &world->Script())) return std::nullopt;
    return RuntimePlayError{"Runtime.Script.SceneChangeFailed",
        "The script host could not move to another scene.", "ScriptLifecycleFailure"};
}

std::optional<RuntimePlayError> RuntimeScriptSession::StartScene(
    const Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeWorld& world,
    const RuntimeScriptContracts& contracts)
{
    return StartInstances(envelope, world, contracts, package_, backend_);
}

std::optional<RuntimePlayError> RuntimeScriptSession::StartInstances(
    const Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeWorld& world,
    const RuntimeScriptContracts& contracts, Scripting::ScriptPackageHandle package,
    std::shared_ptr<Scripting::CSharpBehaviorBackend> backend)
{
    // Kept for the copies scripts make while playing.
    backend_ = std::move(backend);
    package_ = package;
    behaviorModules_ = contracts.behaviorModules;
    playSessionId_ = envelope.playSessionId;
    world_ = &world;
    // OnStart may create entities and reallocate the definitions. Each
    // original slot is reacquired by index; entities made meanwhile wait for
    // the first update.
    const auto initialCount = world.EntityCount();
    for (std::size_t index = 0; index < initialCount; ++index)
        if (auto error = StartEntity(index)) return error;
    startedEntities_ = initialCount;
    // Scene behaviors update in identity order, copies after them in the
    // order they were made.
    updateOrder.reserve(instances.size());
    for (const auto& [identity, instance] : instances)
    {
        (void)identity;
        updateOrder.push_back(instance);
    }
    playing_ = true;
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeScriptSession::StartEntity(const std::size_t index)
{
    auto& world = *world_;
    if (world.IsDestroyed(index)) return std::nullopt;
    // Copied: starting the behavior may add entities and move the definitions.
    const auto entity = world.Definitions()[index];
    // A stored object's behaviors run on its copies, not on the original.
    if (entity.place != Play::RuntimeScenePlace::World) return std::nullopt;
    // Each behavior on the entity is its own instance, started in scene order.
    for (const auto& behavior : entity.scriptBehaviors)
        if (behavior.enabled)
            if (auto error = StartBehavior(index, entity, behavior)) return error;
    return std::nullopt;
}

std::optional<RuntimePlayError> RuntimeScriptSession::StartBehavior(const std::size_t index,
    const RuntimeEntityDefinition& entity, const Play::RuntimeScriptBehavior& behavior)
{
    const auto key = std::make_pair(entity.entityId, behavior.behaviorModuleId);
    // A behavior that cannot start is left off its object and said once;
    // the object and every other behavior still play.
    const auto leaveOut = [&](std::string code, const std::string& why)
    {
        const auto object = entity.name.empty() ? entity.entityId : entity.name;
        WarnPlay("script error", std::move(code), BehaviorClassName(behavior.behaviorModuleId) +
            " on " + object + " did not start, so the object plays without it: " + why,
            behavior.behaviorModuleId);
        return std::optional<RuntimePlayError>{};
    };
    if (instances.contains(key))
        return leaveOut("Runtime.Script.InstanceIdentityDuplicate",
            "the object has this behavior twice.");
    const auto module = behaviorModules_.find(behavior.behaviorModuleId);
    if (module == behaviorModules_.end() && !behavior.legacyCSharpTypeIdentity)
        return leaveOut("Runtime.Script.ModuleCatalogMismatch",
            "its script was not in the game that was built. Save the script and press Play again.");
    Scripting::ScriptInstanceCreateResult created;
    if (behavior.legacyCSharpTypeIdentity)
    {
        Scripting::ScriptInstanceCreateRequest legacy;
        legacy.package = package_;
        legacy.classId.value = behavior.behaviorModuleId;
        legacy.scriptId = behavior.behaviorModuleId;
        legacy.selfEntity = RuntimeWorld::HandleAt(index);
        legacy.instanceConfigurationCanonicalJson =
            behavior.instanceConfigurationCanonicalJson;
        created = lifecycle.CreateInstance(legacy);
    }
    else
    {
        Scripting::CSharpBehaviorInstanceCreateRequest create;
        create.package = package_;
        create.module = module->second;
        create.attachment.attachmentId = behavior.attachmentId;
        create.attachment.behaviorModuleId.value = behavior.behaviorModuleId;
        create.attachment.instanceConfigurationCanonicalJson =
            behavior.instanceConfigurationCanonicalJson;
        create.attachment.requiredCapabilities = behavior.requiredCapabilities;
        create.attachment.enabled = behavior.enabled;
        // A copy shares its original's attachment, so its instance also
        // names the entity.
        create.instanceIdentity.value = "behavior-instance://" + playSessionId_ + "/" +
            behavior.attachmentId + (playing_ ? "/" + entity.entityId : "");
        create.instanceIdentity.behaviorModuleId = create.attachment.behaviorModuleId;
        create.instanceIdentity.attachmentId = create.attachment.attachmentId;
        create.instanceIdentity.worldGenerationId = playSessionId_;
        create.selfEntity = RuntimeWorld::HandleAt(index);
        created = backend_->CreateInstance(create);
    }
    if (!created.Succeeded())
        return leaveOut("Runtime.Script.InstanceCreateFailed",
            DescribeHostFailure("the script could not make it.", created));
    const auto started = lifecycle.StartInstance(created.instance);
    // A behavior whose OnStart throws is reported and still updates, as a
    // mistake in OnUpdate is: the rest of the game should not pay for it.
    if (!started.Succeeded())
    {
        const auto line = DescribeHostFailure(behavior.behaviorModuleId + " OnStart failed.", started);
        if (reportedErrors_.insert(line).second)
            WarnPlay("script error", "Runtime.Script.BehaviorFailed", line, behavior.behaviorModuleId);
    }
    instances.emplace(key, created.instance);
    instanceEntity_.emplace(created.instance.value, index);
    if (playing_) updateOrder.push_back(created.instance);
    return std::nullopt;
}

void RuntimeScriptSession::RetireRemovedEntities()
{
    std::vector<Scripting::ScriptInstanceHandle> retired;
    for (const auto& [instance, index] : instanceEntity_)
        if (world_->IsDestroyed(index)) retired.push_back({instance});
    for (const auto instance : retired)
    {
        // OnDestroy still runs; what it asks of the removed object fails
        // without stopping the game.
        (void)lifecycle.DestroyInstance(instance);
        instanceEntity_.erase(instance.value);
        std::erase_if(updateOrder, [&](const auto& item) { return item.value == instance.value; });
        std::erase_if(instances, [&](const auto& item) { return item.second.value == instance.value; });
    }
}

RuntimeNamedActionTarget RuntimeScriptSession::MakeActionTarget(
    const RuntimeScriptContracts& contracts)
{
    return RuntimeNamedActionTarget(host, instances, contracts.methods);
}

bool RuntimeScriptSession::Update(double fixedDelta)
{
    if (playing_)
    {
        RetireRemovedEntities();
        const auto count = world_->EntityCount();
        // A copy whose behavior cannot start plays without it, as a scene
        // object does.
        for (auto index = startedEntities_; index < count; ++index)
            if (auto error = StartEntity(index))
                WarnPlay("script error", error->code, error->message);
        startedEntities_ = std::max(startedEntities_, count);

        // keep the instance in its old place when it comes back
        activeUpdates_.clear();
        for (const auto instance : updateOrder)
            if (world_->IsActive(instanceEntity_.at(instance.value)))
                activeUpdates_.push_back(instance);
        const auto updated = lifecycle.UpdateInstances(activeUpdates_, fixedDelta);
        ReportScriptErrors(updated);
        return updated.Succeeded();
    }
    const auto updated = lifecycle.UpdateInstances(updateOrder, fixedDelta);
    ReportScriptErrors(updated);
    return updated.Succeeded();
}

void RuntimeScriptSession::ReportScriptErrors(const Scripting::ScriptHostOperationResult& result)
{
    // A failed update ends the game and is reported by whoever ends it.
    if (!result.Succeeded()) return;
    for (const auto& diagnostic : result.diagnostics)
    {
        const auto meta = [&](const char* key)
        {
            const auto found = diagnostic.metadata.find(key);
            return found == diagnostic.metadata.end() ? std::string{} : found->second;
        };
        auto who = meta("classId");
        if (who.empty()) who = diagnostic.scriptId;
        who = who.substr(who.find_last_of('.') == std::string::npos ? 0 : who.find_last_of('.') + 1);
        auto line = who + " " + (meta("lifecycleMethod").empty() ? "OnUpdate" : meta("lifecycleMethod")) +
            ": " + diagnostic.diagnostic.message;
        if (const auto error = meta("bridgeError"); !error.empty()) line += " (" + error + ")";
        if (const auto operation = meta("operation"); !operation.empty()) line += " [" + operation + "]";
        if (const auto capability = meta("capability"); !capability.empty()) line += " [needs " + capability + "]";
        // Each mistake is said once; a behavior that repeats it every frame
        // would otherwise bury the rest of the log.
        constexpr std::size_t MaximumKinds = 200;
        if (reportedErrors_.size() >= MaximumKinds || !reportedErrors_.insert(line).second) continue;
        WarnPlay("script error", "Runtime.Script.BehaviorFailed", line, who);
    }
}

std::size_t RuntimeScriptSession::InstanceCount() const
{
    return host.InstanceCount();
}

std::optional<RuntimePlayError> RuntimeScriptSession::Stop()
{
    // An OnDestroy that throws is said; the others still run, and the game
    // ends as it would have.
    for (auto iterator = instances.rbegin(); iterator != instances.rend(); ++iterator)
        if (!lifecycle.DestroyInstance(iterator->second).Succeeded())
            WarnPlay("script error", "Runtime.Script.DestroyFailed",
                BehaviorClassName(iterator->first.second) + " OnDestroy failed.", iterator->first.second);
    instances.clear();
    updateOrder.clear();
    activeUpdates_.clear();
    instanceEntity_.clear();
    playing_ = false;
    return std::nullopt;
}

} // namespace SagaRuntimeApp
