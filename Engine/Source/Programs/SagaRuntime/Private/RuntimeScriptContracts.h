// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "RuntimeHost.h"
#include "RuntimeScriptSession.h"
#include "RuntimeStateStore.h"

#include <SagaEngine/Scripting/BehaviorBackend.hpp>
#include <nlohmann/json.hpp>

namespace SagaRuntimeApp
{
struct RuntimePlayArtifacts;

/// Only the verified manifest may grant script access to state and logical input.
struct RuntimeScriptContracts
{
    RuntimeStateStore::TypedWritePolicy stateWrites;
    RuntimeScriptInputPort::Policy inputReads;
    RuntimeScriptInputPort::ContextPolicy inputContexts;
    std::map<std::pair<std::string, std::string>, std::string> methods;
    std::map<std::string, SagaShared::Behavior::BehaviorModuleDescriptor> behaviorModules;
    /// Problems the game starts with anyway, one line each for its log.
    std::vector<std::string> warnings;

    [[nodiscard]] std::optional<RuntimePlayError> Read(
        const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope,
        const RuntimePlayArtifacts& artifacts);
    [[nodiscard]] std::optional<RuntimePlayError> Validate(
        const RuntimePlayArtifacts& artifacts, const RuntimeWorld& world,
        SagaEngine::Scripting::BehaviorBackendCatalog& backendCatalog);

private:
    void Warn(std::string message);
    [[nodiscard]] std::optional<RuntimePlayError> ReadStatePolicy();
    [[nodiscard]] std::optional<RuntimePlayError> ReadInputPolicy(
        const SagaRuntime::Play::RuntimeInputMapArtifact& input);
    [[nodiscard]] std::optional<RuntimePlayError> ValidateCatalog(
        const SagaRuntime::Play::CanonicalRuntimeLaunchManifest& launch,
        SagaEngine::Scripting::BehaviorBackendCatalog& backendCatalog);

    int behaviorSchema = 0;
    nlohmann::json namedActions, behaviorManifest, capabilityManifest;
    nlohmann::json behaviorModuleCatalog, behaviorArtifactCatalog;
};

} // namespace SagaRuntimeApp
