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

/// "behavior://project/retro-raid.door" gives "door": the name a creator gave it.
[[nodiscard]] std::string BehaviorClassName(const std::string& behaviorModuleId)
{
    auto name = behaviorModuleId.substr(behaviorModuleId.find_last_of('/') + 1);
    if (const auto dot = name.find_last_of('.'); dot != std::string::npos) name.erase(0, dot + 1);
    return name.empty() ? behaviorModuleId : name;
}

} // namespace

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
    Scripting::ISagaScriptAnimationPort* animationPort,
    Scripting::ISagaScriptCameraPort* cameraPort,
    Scripting::ISagaScriptGraphicsPort* graphicsPort,
    Scripting::ISagaScriptSubscenePort* subscenePort)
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
    hostOptions.cameraPort = cameraPort;
    hostOptions.graphicsPort = graphicsPort;
    hostOptions.subscenePort = subscenePort;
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
    Scripting::ISagaScriptAnimationPort* animationPort,
    Scripting::ISagaScriptCameraPort* cameraPort,
    Scripting::ISagaScriptGraphicsPort* graphicsPort,
    Scripting::ISagaScriptSubscenePort* subscenePort)
    : host(MakeHostOptions(envelope, artifacts, world, stateStore, inputPort, controlPort, netPort,
          soundPort, animationPort, cameraPort, graphicsPort, subscenePort)),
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
        if (fixedDelta > 0.0) world_->Script().BeginCloneStep();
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
