// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeScriptWorld.cpp
/// @brief The world and the animations a Play's scripts see: players,
///        entities, transforms, lights and sprite animation.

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
            entity.spriteAnimation, entity.camera2D, entity.parallax, entity.joints2D, entity.foldlight,
            entity.characterAnimation};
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
        if (script_.IsVisualCopy(copy))
        {
            // Keep only the drawable hierarchy. Even the children of a visual
            // copy must not create scripts, physics, gameplay triggers or lights.
            RuntimeEntityDefinition image;
            image.entityId = std::move(definition.entityId);
            image.name = std::move(definition.name);
            image.meshRenderer = std::move(definition.meshRenderer);
            image.sprite = std::move(definition.sprite);
            image.spriteAnimation = std::move(definition.spriteAnimation);
            image.characterAnimation = std::move(definition.characterAnimation);
            image.parallax = std::move(definition.parallax);
            definition = std::move(image);
        }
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

Play::RuntimeCharacterAnimatorState* RuntimeWorld::CharacterAnimator(const std::size_t index)
{
    if (index >= definitions_.size() || !definitions_[index].characterAnimation) return nullptr;
    if (characterAnimators_.size() < definitions_.size()) characterAnimators_.resize(definitions_.size());
    return &characterAnimators_[index];
}

const std::vector<std::size_t>& RuntimeWorld::Characters()
{
    // Entities are only ever added at the end.
    for (; charactersLooked_ < definitions_.size(); ++charactersLooked_)
        if (definitions_[charactersLooked_].characterAnimation) characters_.push_back(charactersLooked_);
    return characters_;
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

RuntimeAnimationPort::Character3D RuntimeAnimationPort::FindCharacter(
    const Scripting::ScriptEntityHandle entity) const
{
    if (world_ == nullptr) return {};
    const auto& definitions = world_->Definitions();
    std::optional<std::size_t> nearest;
    std::size_t least = definitions.size();
    for (const auto index : world_->Characters())
    {
        if (world_->IsDestroyed(index)) continue;
        auto at = RuntimeWorld::HandleAt(index);
        for (std::size_t depth = 0; depth < least && at.IsValid(); ++depth)
        {
            if (at.value == entity.value)
            {
                nearest = index;
                least = depth;
                break;
            }
            at = world_->Script().Parent(at);
        }
    }
    if (!nearest) return {};
    return {&*definitions[*nearest].characterAnimation, world_->CharacterAnimator(*nearest)};
}

bool RuntimeAnimationPort::Play(const Scripting::ScriptEntityHandle entity, const std::string& clip,
                                const double speed)
{
    const auto found = Find(entity);
    if (found.state != nullptr) return Play::PlaySpriteClip(*found.animation, *found.state, clip, speed);
    // As with a sprite: a clip that repeats plays on, another plays once.
    const auto character = FindCharacter(entity);
    if (character.state == nullptr) return false;
    const auto& clips = character.animation->clips;
    const bool repeats = std::any_of(clips.begin(), clips.end(),
        [&](const auto& each) { return each.name == clip && each.loop; });
    return repeats ? Play::KeepCharacterClip(*character.animation, *character.state, clip, speed)
                   : Play::PlayCharacterClipOnce(*character.animation, *character.state, clip, speed);
}

bool RuntimeAnimationPort::Stop(const Scripting::ScriptEntityHandle entity)
{
    const auto found = Find(entity);
    if (found.state != nullptr)
    {
        Play::StopSpriteClip(*found.state);
        return true;
    }
    const auto character = FindCharacter(entity);
    if (character.state == nullptr) return false;
    Play::StopCharacterClip(*character.state);
    return true;
}

bool RuntimeAnimationPort::IsPlaying(const Scripting::ScriptEntityHandle entity, const std::string& clip) const
{
    const auto found = Find(entity);
    if (found.state != nullptr) return Play::SpriteClipShowing(*found.animation, *found.state, clip);
    const auto character = FindCharacter(entity);
    return character.state != nullptr && Play::CharacterClipShowing(*character.animation, *character.state, clip);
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

bool RuntimeAnimationPort::Character(const Scripting::ScriptAnimationOperation operation,
    const Scripting::ScriptEntityHandle entity, const std::string& clip, const double value, int& result)
{
    using Operation = Scripting::ScriptAnimationOperation;
    const auto found = FindCharacter(entity);
    result = kNoSuchClip;
    if (found.state == nullptr) return true;
    auto& state = *found.state;
    switch (operation)
    {
    case Operation::Keep:
        if (Play::KeepCharacterClip(*found.animation, state, clip, value)) result = 1;
        return true;
    case Operation::Once:
        if (Play::PlayCharacterClipOnce(*found.animation, state, clip, value)) result = 1;
        return true;
    case Operation::Ended:
        result = Play::TakeEndedCharacterClip(state, clip) ? 1 : 0;
        return true;
    case Operation::Progress:
        result = static_cast<int>(Play::CharacterClipProgress(state) * kProgressParts + 0.5);
        return true;
    case Operation::Pause: state.paused = true; break;
    case Operation::Resume: state.paused = false; break;
    case Operation::Pace: state.pace = std::clamp(value, 0.0, Play::kMaximumCharacterSpeed); break;
    case Operation::NextChange: state.nextChange = std::clamp(value, 0.0, Play::kMaximumCharacterChange); break;
    default: return false;
    }
    result = 1;
    return true;
}

} // namespace SagaRuntimeApp
