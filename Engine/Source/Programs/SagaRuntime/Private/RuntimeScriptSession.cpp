// SPDX-License-Identifier: MPL-2.0

#include "RuntimeScriptSession.h"

#include "RuntimeArtifactSession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimeScriptContracts.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace SagaRuntimeApp
{
namespace Scripting = SagaEngine::Scripting;
namespace Play = SagaRuntime::Play;

RuntimeScriptWorld::RuntimeScriptWorld(Play::RuntimeSceneArtifact scene)
    : scene_(std::move(scene))
{
    for (std::size_t index = 0; index < scene_.entities.size(); ++index)
        byId_.emplace(scene_.entities[index].entityId, index);
}

Scripting::ScriptEntityHandle RuntimeScriptWorld::Handle(std::string_view id) const
{
    const auto item = byId_.find(std::string(id));
    return item == byId_.end() ? Scripting::ScriptEntityHandle{} :
        Scripting::ScriptEntityHandle{item->second + 1};
}

std::size_t RuntimeScriptWorld::LiveIndex(
    const Scripting::ScriptEntityHandle entity) const noexcept
{
    const auto count = scene_.entities.size();
    if (entity.value == 0 || entity.value > count) return count;
    const auto index = static_cast<std::size_t>(entity.value - 1);
    return IsDestroyed(index) ? count : index;
}

Scripting::ScriptEntityCreateResult RuntimeScriptWorld::CreateEntity(const std::string& name)
{
    Scripting::ScriptEntityCreateResult result;
    Play::RuntimeSceneEntity entity;
    entity.entityId = "runtime-entity-" + std::to_string(scene_.entities.size() + 1);
    entity.name = name;
    byId_.emplace(entity.entityId, scene_.entities.size());
    scene_.entities.push_back(std::move(entity));
    result.succeeded = true;
    result.entity.value = scene_.entities.size();
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetPosition(
    Scripting::ScriptEntityHandle entity, Scripting::ScriptVector3 position)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size() || !std::isfinite(position.x) ||
        !std::isfinite(position.y) || !std::isfinite(position.z)) return result;
    scene_.entities[index].transform.position = {position.x, position.y, position.z};
    result.succeeded = true;
    return result;
}

Scripting::ScriptEntityPositionResult RuntimeScriptWorld::GetPosition(
    Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptEntityPositionResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    const auto& position = scene_.entities[index].transform.position;
    result.position = {static_cast<float>(position[0]), static_cast<float>(position[1]),
                       static_cast<float>(position[2])};
    result.succeeded = true;
    return result;
}

Scripting::ScriptEntityCreateResult RuntimeScriptWorld::FindEntity(
    const std::string& stableId) const
{
    Scripting::ScriptEntityCreateResult result;
    result.entity = Handle(stableId);
    result.succeeded = result.entity.IsValid();
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetActive(
    const Scripting::ScriptEntityHandle entity, const bool active)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].active = active;
    result.succeeded = true;
    return result;
}

Scripting::ScriptStateBoolResult RuntimeScriptWorld::GetActive(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptStateBoolResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    result.value = scene_.entities[index].active;
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetRotation(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptQuaternion rotation)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].transform.rotation = {rotation.x, rotation.y, rotation.z, rotation.w};
    result.succeeded = true;
    return result;
}

Scripting::ScriptEntityRotationResult RuntimeScriptWorld::GetRotation(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptEntityRotationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    const auto& rotation = scene_.entities[index].transform.rotation;
    result.rotation = {static_cast<float>(rotation[0]), static_cast<float>(rotation[1]),
                       static_cast<float>(rotation[2]), static_cast<float>(rotation[3])};
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetScale(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptVector3 scale)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].transform.scale = {scale.x, scale.y, scale.z};
    result.succeeded = true;
    return result;
}

Scripting::ScriptEntityVector3Result RuntimeScriptWorld::GetScale(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptEntityVector3Result result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    const auto& scale = scene_.entities[index].transform.scale;
    result.value = {static_cast<float>(scale[0]), static_cast<float>(scale[1]),
                    static_cast<float>(scale[2])};
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetVisible(
    const Scripting::ScriptEntityHandle entity, const bool visible)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].visible = visible;
    result.succeeded = true;
    return result;
}

Scripting::ScriptStateBoolResult RuntimeScriptWorld::GetVisible(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptStateBoolResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    result.value = scene_.entities[index].visible;
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetColor(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptColor color)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].tint = {color.r, color.g, color.b, color.a};
    result.succeeded = true;
    return result;
}

Scripting::ScriptEntityColorResult RuntimeScriptWorld::GetColor(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptEntityColorResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    const auto& tint = scene_.entities[index].tint;
    result.color = {static_cast<float>(tint[0]), static_cast<float>(tint[1]),
                    static_cast<float>(tint[2]), static_cast<float>(tint[3])};
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::DestroyEntity(
    const Scripting::ScriptEntityHandle entity)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    scene_.entities[index].active = false;
    scene_.entities[index].visible = false;
    if (destroyed_.size() < scene_.entities.size()) destroyed_.resize(scene_.entities.size(), false);
    destroyed_[index] = true;
    result.succeeded = true;
    return result;
}

namespace
{
[[nodiscard]] bool Finite(const Scripting::ScriptVector3& value) noexcept
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}
} // namespace

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetPhysicsVector(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptPhysicsVector kind,
    const Scripting::ScriptVector3 value)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (physics_ == nullptr || index >= scene_.entities.size() || !Finite(value)) return result;
    const auto& id = scene_.entities[index].entityId;
    const RuntimePhysicsSession::Vec3 vector{value.x, value.y, value.z};
    result.succeeded = kind == Scripting::ScriptPhysicsVector::Velocity
        ? physics_->SetVelocity(id, vector)
        : physics_->SetAngularVelocity(id, vector);
    return result;
}

Scripting::ScriptEntityVector3Result RuntimeScriptWorld::GetPhysicsVector(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptPhysicsVector kind) const
{
    Scripting::ScriptEntityVector3Result result;
    const auto index = LiveIndex(entity);
    if (physics_ == nullptr || index >= scene_.entities.size()) return result;
    const auto& id = scene_.entities[index].entityId;
    const auto value = kind == Scripting::ScriptPhysicsVector::Velocity
        ? physics_->GetVelocity(id) : physics_->GetAngularVelocity(id);
    if (!value) return result;
    result.value = {value->x, value->y, value->z};
    result.succeeded = true;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::ApplyForce(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptForceMode mode,
    const Scripting::ScriptVector3 value)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (physics_ == nullptr || index >= scene_.entities.size() || !Finite(value)) return result;
    const auto& id = scene_.entities[index].entityId;
    const RuntimePhysicsSession::Vec3 vector{value.x, value.y, value.z};
    switch (mode)
    {
    case Scripting::ScriptForceMode::Force: result.succeeded = physics_->AddForce(id, vector); break;
    case Scripting::ScriptForceMode::Impulse: result.succeeded = physics_->AddImpulse(id, vector); break;
    case Scripting::ScriptForceMode::Torque: result.succeeded = physics_->AddTorque(id, vector); break;
    }
    return result;
}

Scripting::ScriptRaycastResult RuntimeScriptWorld::Raycast(
    const Scripting::ScriptVector3 origin, const Scripting::ScriptVector3 direction,
    const float maxDistance, const Scripting::ScriptEntityHandle ignore) const
{
    Scripting::ScriptRaycastResult result;
    if (physics_ == nullptr || !Finite(origin) || !Finite(direction) ||
        !(maxDistance > 0.0F) || direction.x * direction.x + direction.y * direction.y +
            direction.z * direction.z < 1.0e-12F) return result;
    const auto ignoreIndex = LiveIndex(ignore);
    const std::string_view ignoreId = ignoreIndex < scene_.entities.size()
        ? std::string_view(scene_.entities[ignoreIndex].entityId) : std::string_view{};
    result.succeeded = true;
    const auto hit = physics_->Raycast({origin.x, origin.y, origin.z},
        {direction.x, direction.y, direction.z}, maxDistance, ignoreId);
    if (!hit) return result;
    result.hit = true;
    result.entity = Handle(hit->entityId);
    result.point = {hit->point.x, hit->point.y, hit->point.z};
    result.normal = {hit->normal.x, hit->normal.y, hit->normal.z};
    result.distance = hit->distance;
    return result;
}

Scripting::ScriptHostOperationResult RuntimeScriptWorld::SetLight(
    const Scripting::ScriptEntityHandle entity, const Scripting::ScriptLight& light)
{
    Scripting::ScriptHostOperationResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    auto& target = scene_.entities[index];
    const auto& c = light.color;
    if (!std::isfinite(c.r) || !std::isfinite(c.g) || !std::isfinite(c.b) ||
        c.r < 0.0F || c.g < 0.0F || c.b < 0.0F ||
        !std::isfinite(light.intensity) || light.intensity < 0.0F) return result;
    if (target.localLight)
    {
        auto& local = *target.localLight;
        if (!std::isfinite(light.range) || !(light.range > 0.0F)) return result;
        if (local.spot && (!std::isfinite(light.innerConeDegrees) ||
                !std::isfinite(light.outerConeDegrees) || light.innerConeDegrees < 0.0F ||
                light.outerConeDegrees <= light.innerConeDegrees ||
                light.outerConeDegrees >= 180.0F)) return result;
        local.color = {c.r, c.g, c.b};
        local.intensity = light.intensity;
        local.range = light.range;
        if (local.spot)
        {
            local.innerConeDegrees = light.innerConeDegrees;
            local.outerConeDegrees = light.outerConeDegrees;
        }
    }
    else if (target.directionalLight)
    {
        target.lightColor = {c.r, c.g, c.b};
        target.lightIntensity = light.intensity;
    }
    else return result;
    result.succeeded = true;
    return result;
}

Scripting::ScriptLightResult RuntimeScriptWorld::GetLight(
    const Scripting::ScriptEntityHandle entity) const
{
    Scripting::ScriptLightResult result;
    const auto index = LiveIndex(entity);
    if (index >= scene_.entities.size()) return result;
    const auto& source = scene_.entities[index];
    const auto narrow = [](const double value) { return static_cast<float>(value); };
    if (source.localLight)
    {
        const auto& local = *source.localLight;
        result.light.color = {narrow(local.color[0]), narrow(local.color[1]), narrow(local.color[2]), 1.0F};
        result.light.intensity = narrow(local.intensity);
        result.light.range = narrow(local.range);
        if (local.spot)
        {
            result.light.innerConeDegrees = narrow(local.innerConeDegrees);
            result.light.outerConeDegrees = narrow(local.outerConeDegrees);
        }
    }
    else if (source.directionalLight)
    {
        result.light.color = {narrow(source.lightColor[0]), narrow(source.lightColor[1]),
                              narrow(source.lightColor[2]), 1.0F};
        result.light.intensity = narrow(source.lightIntensity);
    }
    else return result;
    result.succeeded = true;
    return result;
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

namespace
{
Scripting::CSharpScriptHostOptions MakeHostOptions(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
    RuntimeScriptWorld& world, RuntimeStateStore& stateStore,
    RuntimeScriptInputPort& inputPort, RuntimeExitPort& exitPort)
{
    const auto& launch = artifacts.launch;
    const auto& nativeScriptLibrary = artifacts.nativeScriptLibrary;
    Scripting::CSharpScriptHostOptions hostOptions;
    if (nativeScriptLibrary.empty())
        hostOptions.runtimeBridgeAssembly =
            envelope.artifacts.at(launch.runtimeBridge.logicalReferenceId);
    hostOptions.nativeScriptLibrary = nativeScriptLibrary;
    hostOptions.world = &world;
    hostOptions.statePort = &stateStore;
    hostOptions.grantStatePortAccess = true;
    hostOptions.inputPort = &inputPort;
    hostOptions.runtimePort = &exitPort;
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
    RuntimeScriptWorld& world, RuntimeStateStore& stateStore,
    RuntimeScriptInputPort& inputPort, RuntimeExitPort& exitPort)
    : host(MakeHostOptions(envelope, artifacts, world, stateStore, inputPort, exitPort)),
      lifecycle(host)
{
}

std::optional<RuntimePlayError> RuntimeScriptSession::Start(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
    RuntimeScriptWorld& world, RuntimeScriptContracts& contracts)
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
    return StartInstances(envelope, world, contracts, package.package, *csharpBackend);
}

std::optional<RuntimePlayError> RuntimeScriptSession::StartInstances(
    const Play::ResolvedLocalLaunchEnvelope& envelope, RuntimeScriptWorld& world,
    const RuntimeScriptContracts& contracts, Scripting::ScriptPackageHandle package,
    Scripting::CSharpBehaviorBackend& backend)
{
    const auto& behaviorModules = contracts.behaviorModules;
    // OnStart may append entities and reallocate the scene vector. Reacquire
    // each original slot by index and leave spawned entities out of this pass.
    const auto initialCount = world.EntityCount();
    for (std::size_t index = 0; index < initialCount; ++index)
    {
        const auto& entity = world.Scene().entities[index];
        if (!entity.scriptBehavior || !entity.scriptBehavior->enabled) continue;
        const auto key = std::make_pair(entity.entityId, entity.scriptBehavior->behaviorModuleId);
        if (instances.contains(key))
            return RuntimePlayError{"Runtime.Script.InstanceIdentityDuplicate",
                "Script instance identity must be unique by entity and behavior type.",
                "ScriptLifecycleFailure"};
        const auto module = behaviorModules.find(entity.scriptBehavior->behaviorModuleId);
        if (module == behaviorModules.end() &&
            !entity.scriptBehavior->legacyCSharpTypeIdentity)
            return RuntimePlayError{"Runtime.Script.ModuleCatalogMismatch",
                "Scene attachment has no canonical behavior module descriptor.",
                "ScriptLifecycleFailure"};
        Scripting::ScriptInstanceCreateResult created;
        if (entity.scriptBehavior->legacyCSharpTypeIdentity)
        {
            Scripting::ScriptInstanceCreateRequest legacy;
            legacy.package = package;
            legacy.classId.value = entity.scriptBehavior->behaviorModuleId;
            legacy.scriptId = entity.scriptBehavior->behaviorModuleId;
            legacy.selfEntity = world.Handle(entity.entityId);
            legacy.instanceConfigurationCanonicalJson =
                entity.scriptBehavior->instanceConfigurationCanonicalJson;
            created = lifecycle.CreateInstance(legacy);
        }
        else
        {
            Scripting::CSharpBehaviorInstanceCreateRequest create;
            create.package = package;
            create.module = module->second;
            create.attachment.attachmentId = entity.scriptBehavior->attachmentId;
            create.attachment.behaviorModuleId.value = entity.scriptBehavior->behaviorModuleId;
            create.attachment.instanceConfigurationCanonicalJson =
                entity.scriptBehavior->instanceConfigurationCanonicalJson;
            create.attachment.requiredCapabilities = entity.scriptBehavior->requiredCapabilities;
            create.attachment.enabled = entity.scriptBehavior->enabled;
            create.instanceIdentity.value = "behavior-instance://" + envelope.playSessionId + "/" +
                entity.scriptBehavior->attachmentId;
            create.instanceIdentity.behaviorModuleId = create.attachment.behaviorModuleId;
            create.instanceIdentity.attachmentId = create.attachment.attachmentId;
            create.instanceIdentity.worldGenerationId = envelope.playSessionId;
            create.selfEntity = world.Handle(entity.entityId);
            created = backend.CreateInstance(create);
        }
        if (!created.Succeeded())
            return RuntimePlayError{"Runtime.Script.InstanceCreateFailed",
                DescribeHostFailure(
                    "Script behavior instance could not be created.", created),
                "ScriptLifecycleFailure"};
        const auto started = lifecycle.StartInstance(created.instance);
        if (!started.Succeeded())
            return RuntimePlayError{"Runtime.Script.InstanceStartFailed",
                DescribeHostFailure(
                    "Script behavior instance failed to start.", started),
                "ScriptLifecycleFailure"};
        instances.emplace(key, created.instance);
    }

    updateOrder.reserve(instances.size());
    for (const auto& [identity, instance] : instances)
    {
        (void)identity;
        updateOrder.push_back(instance);
    }
    return std::nullopt;
}

RuntimeNamedActionTarget RuntimeScriptSession::MakeActionTarget(RuntimeScriptContracts& contracts)
{
    return RuntimeNamedActionTarget(host, instances, std::move(contracts.methods));
}

bool RuntimeScriptSession::Update(double fixedDelta)
{
    return lifecycle.UpdateInstances(updateOrder, fixedDelta).Succeeded();
}

std::size_t RuntimeScriptSession::InstanceCount() const
{
    return host.InstanceCount();
}

std::optional<RuntimePlayError> RuntimeScriptSession::Stop()
{
    for (auto iterator = instances.rbegin(); iterator != instances.rend(); ++iterator)
        if (!lifecycle.DestroyInstance(iterator->second).Succeeded())
            return RuntimePlayError{"Runtime.Script.DestroyFailed",
                "Script OnDestroy failed.", "ScriptLifecycleFailure"};
    instances.clear();
    updateOrder.clear();
    return std::nullopt;
}

} // namespace SagaRuntimeApp
