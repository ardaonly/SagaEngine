// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHost.hpp
/// @brief C# SagaScript host implementation over hostfxr.

#pragma once

#include "SagaEngine/Scripting/Namespace.hpp"
#include "SagaEngine/Scripting/ISagaScriptHost.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace SagaEngine::Scripting
{

/// Configuration for the production-oriented C# script host bridge.
struct CSharpScriptHostOptions
{
    std::filesystem::path runtimeBridgeAssembly; ///< SagaScript.RuntimeBridge.dll path.
    std::filesystem::path dotnetRoot;            ///< Optional dotnet root override.
    /// A published game: the bridge and its scripts compiled ahead of time
    /// into one native library. When set, no .NET runtime is loaded and the
    /// caller has already checked that the library was built from the
    /// verified assembly, runtime config and bridge.
    std::filesystem::path nativeScriptLibrary;
    ISagaScriptWorld* world = nullptr;           ///< Optional engine world facade.
    ISagaScriptStatePort* statePort = nullptr;   ///< Optional typed application state facade.
    bool grantStatePortAccess = false;           ///< Explicit host grant for the optional state port.
    ScriptLogSink logSink;                       ///< Optional managed script log sink.
    ISagaScriptInputPort* inputPort = nullptr;   ///< Optional verified logical input snapshot.
    ISagaScriptRuntimePort* runtimePort = nullptr; ///< Optional generic runtime requests.
    ISagaScriptNetPort* netPort = nullptr;       ///< Optional multiplayer session.
    ISagaScriptSoundPort* soundPort = nullptr;   ///< Optional sound engine; silent without one.
    ISagaScriptAnimationPort* animationPort = nullptr; ///< Optional sprite animations.
    ISagaScriptCameraPort* cameraPort = nullptr; ///< Optional camera; nothing moves without one.
    ISagaScriptGraphicsPort* graphicsPort = nullptr; ///< Optional graphics; nothing changes without one.
    ISagaScriptSubscenePort* subscenePort = nullptr; ///< Optional scenes inside this one; none open without it.
    /// A running game sets this: a behavior that throws, or asks for
    /// something it may not have, is reported in the result's diagnostics
    /// and the other behaviors of the batch still update. Without it the
    /// batch stops at the first such behavior and the update fails.
    bool keepUpdatingAfterScriptErrors = false;
};

/// Explicit native request for one public instance int Method(int, int) call.
struct CSharpInt32BinaryMethodInvocation
{
    ScriptInstanceHandle instance;
    std::string methodName;
    std::int32_t left = 0;
    std::int32_t right = 0;
};

/// Result for a CSharpInt32BinaryMethodInvocation.
struct CSharpInt32BinaryMethodInvocationResult : ScriptHostOperationResult
{
    std::int32_t value = 0;
};

/// Native hostfxr-backed C# implementation of ISagaScriptHost.
class CSharpScriptHost final : public ISagaScriptHost
{
public:
    explicit CSharpScriptHost(CSharpScriptHostOptions options = {});
    ~CSharpScriptHost() override;

    CSharpScriptHost(const CSharpScriptHost&) = delete;
    CSharpScriptHost& operator=(const CSharpScriptHost&) = delete;

    [[nodiscard]] ScriptPackageLoadResult LoadPackage(
        const ScriptPackageLoadRequest& request) override;

    [[nodiscard]] ScriptPackageLoadResult LoadVerifiedGeneration(
        const VerifiedScriptGenerationLoadRequest& request) override;

    [[nodiscard]] ScriptInstanceCreateResult CreateInstance(
        ScriptPackageHandle package,
        const ScriptClassId& classId) override;

    [[nodiscard]] ScriptInstanceCreateResult CreateInstance(
        const ScriptInstanceCreateRequest& request) override;

    [[nodiscard]] ScriptHostOperationResult InvokeLifecycle(
        const ScriptLifecycleInvocation& invocation) override;

    /// Updates all the instances in one call into the managed runtime.
    [[nodiscard]] ScriptHostOperationResult UpdateInstances(
        std::span<const ScriptInstanceHandle> instances,
        double deltaTimeSeconds) override;

    [[nodiscard]] ScriptHostOperationResult InvokeUiNamedAction(
        const ScriptUiNamedActionInvocation& invocation) override;

    [[nodiscard]] ScriptHostOperationResult InvokeNamedAction(
        const ScriptNamedActionInvocation& invocation) override;

    [[nodiscard]] CSharpInt32BinaryMethodInvocationResult InvokeInt32BinaryMethod(
        const CSharpInt32BinaryMethodInvocation& invocation);

    [[nodiscard]] std::size_t InstanceCount() const noexcept;

    /// Points the host at the world of the next scene. Every instance of the
    /// last scene must be destroyed first. What the game shares (Shared) and
    /// its loaded code stay. Pass null between worlds. False when instances
    /// are still alive or the managed side could not start over.
    [[nodiscard]] bool BeginScene(ISagaScriptWorld* world);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEngine::Scripting
