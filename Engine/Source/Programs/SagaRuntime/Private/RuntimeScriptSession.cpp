// SPDX-License-Identifier: MPL-2.0

#include "RuntimeScriptSession.h"

#include <SagaEngine/ECS/Components/EntityStateComponent.h>
#include <SagaEngine/ECS/Components/TintComponent.h>
#include <SagaEngine/ECS/Components/TransformComponent.h>

#include <algorithm>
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
    return {entity.entityId, entity.name, entity.parentEntityId, entity.meshRenderer,
            entity.scriptBehavior, entity.actionBindings, entity.triggerParticipant,
            entity.triggerVolume, entity.eventBindings, entity.rigidBody, entity.collider,
            entity.primaryCamera, entity.verticalFovDegrees, entity.nearClip, entity.farClip};
}
} // namespace

RuntimeWorld::RuntimeWorld(const Play::RuntimeSceneArtifact& scene)
{
    namespace ECS = SagaEngine::ECS;
    const auto f = [](const double value) { return static_cast<float>(value); };
    definitions_.reserve(scene.entities.size());
    for (const auto& entity : scene.entities)
    {
        const auto handle = script_.AddEntity(entity.entityId, entity.name);
        definitions_.push_back(DefinitionOf(entity));
        script_.Get<ECS::TransformComponent>(handle)->transform = ToTransform(entity.transform);
        *script_.Get<ECS::EntityStateComponent>(handle) = {entity.active, entity.visible};
        script_.Get<ECS::TintComponent>(handle)->rgba = {
            f(entity.tint[0]), f(entity.tint[1]), f(entity.tint[2]), f(entity.tint[3])};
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
        if (const auto& parent = definitions_[index].parentEntityId)
            (void)script_.SetParent(HandleAt(index), script_.Find(*parent));
    // Entities scripts create get a bare definition: an id and a name.
    script_.SetEntityCreatedListener([this](const Scripting::ScriptEntityHandle handle)
    {
        RuntimeEntityDefinition definition;
        definition.entityId = std::string(script_.StableId(handle));
        definition.name = std::string(script_.Name(handle));
        definitions_.push_back(std::move(definition));
    });
}

std::optional<std::size_t> RuntimeWorld::IndexOf(
    const Scripting::ScriptEntityHandle entity) const noexcept
{
    if (entity.value == 0 || entity.value > definitions_.size()) return std::nullopt;
    return static_cast<std::size_t>(entity.value - 1);
}

bool RuntimeWorld::IsActive(const std::size_t index) const
{
    const auto* state = script_.Get<SagaEngine::ECS::EntityStateComponent>(HandleAt(index));
    return state != nullptr && state->active;
}

bool RuntimeWorld::IsVisible(const std::size_t index) const
{
    const auto* state = script_.Get<SagaEngine::ECS::EntityStateComponent>(HandleAt(index));
    return state != nullptr && state->visible;
}

const SagaEngine::Math::Transform* RuntimeWorld::LocalTransform(const std::size_t index) const
{
    const auto* transform = script_.Get<SagaEngine::ECS::TransformComponent>(HandleAt(index));
    return transform != nullptr ? &transform->transform : nullptr;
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

void RuntimeScriptInputPort::Advance(
    std::set<std::string> pressed, std::set<std::string> held)
{
    released_.clear();
    std::set_difference(held_.begin(), held_.end(), held.begin(), held.end(),
        std::inserter(released_, released_.end()));
    pressed_ = std::move(pressed);
    held_ = std::move(held);
}

void RuntimeScriptInputPort::Clear()
{
    pressed_.clear();
    held_.clear();
    released_.clear();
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
    if (!Allowed(context, action)) return result;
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
    if (!Allowed(context, action)) return result;
    result.succeeded = true;
    result.value = held_.contains(action) ? 1.0 : 0.0;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeExitPort::RequestExit(
    const Scripting::ScriptStateContext&)
{
    requested_ = true;
    Scripting::ScriptHostOperationResult result;
    result.succeeded = true;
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
    if (instance == instances_.end() || method == methods_.end()) return false;
    return host_.InvokeNamedAction(
        {instance->second, method->second, std::string(namedActionId)}).Succeeded();
}

} // namespace SagaRuntimeApp
