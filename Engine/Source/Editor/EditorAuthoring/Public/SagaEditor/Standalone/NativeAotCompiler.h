// SPDX-License-Identifier: MPL-2.0

#pragma once

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

/// The tools that compile a game's C# into machine code: Saga's staged
/// NativeAOT compiler and runtime pack, and the platform linker with its
/// libraries.
struct NativeAotToolchain
{
    std::filesystem::path compiler;      ///< ilc
    std::filesystem::path framework;     ///< NativeAOT framework assemblies
    std::filesystem::path native;        ///< NativeAOT runtime libraries
    std::filesystem::path windowsApis;   ///< direct P/Invoke list
    std::filesystem::path linker;
    std::vector<std::filesystem::path> libraryDirectories;
};

/// Finds the toolchain under a Saga product or stage root (its
/// toolchains/NativeAot folder) and the platform linker. Returns nothing,
/// with the reason in whyMissing, when any piece is absent. needsCppTools
/// says the missing piece is Microsoft's C++ Build Tools, which Saga may not
/// ship but can install for the creator.
[[nodiscard]] std::optional<NativeAotToolchain> FindNativeAotToolchain(
    const std::filesystem::path& productRoot, std::string& whyMissing,
    bool* needsCppTools = nullptr);

/// Starts Microsoft's own installer for the free C++ Build Tools (the
/// "Desktop development with C++" workload) in a window the creator sees and
/// accepts Microsoft's license in. Returns false when it could not start.
[[nodiscard]] bool StartCppBuildToolsInstall(std::string& error);

struct NativeAotRequest
{
    NativeAotToolchain toolchain;
    std::filesystem::path scriptAssembly;   ///< the game's compiled scripts
    std::filesystem::path runtimeBridge;    ///< SagaScript.RuntimeBridge.dll
    std::filesystem::path workDirectory;    ///< scratch, kept short
    std::filesystem::path outputLibrary;    ///< the native library to write
    std::function<bool()> cancellationRequested;
};

struct NativeAotResult
{
    bool succeeded = false;
    bool cancelled = false;
    std::string message;
};

/// The native library's file name in a published game.
[[nodiscard]] const char* NativeGameCodeFileName();

/// Compiles the scripts and the bridge into one native library that exports
/// the bridge entry points (SagaBridge_*), with no IL and no stack trace
/// names left in it.
[[nodiscard]] NativeAotResult CompileNativeGameCode(const NativeAotRequest& request);

} // namespace SagaEditor
