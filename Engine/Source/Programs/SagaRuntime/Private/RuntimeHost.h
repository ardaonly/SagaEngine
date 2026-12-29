// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeHost.h
/// @brief Declares the app-private host boundary for standalone runtime modes.

#pragma once

#include "RuntimeGraphicsSettings.h"
#include "RuntimeNetOptions.h"

#include <filesystem>
#include <string>

namespace SagaRuntimeApp
{

namespace RuntimeHostDiagnostics
{

inline constexpr const char* PlayEnvelopeRequired =
    "Runtime.Host.PlayEnvelopeRequired";
inline constexpr const char* GenericProjectModeUnsupported =
    "Runtime.Host.GenericProjectModeUnsupported";

} // namespace RuntimeHostDiagnostics

/// Result returned after attempting to run the standalone runtime host.
struct RuntimeHostResult
{
    bool ok = false;              ///< True when the requested runtime mode ran successfully.
    int exitCode = 1;             ///< Process exit code for the host result.
    std::string diagnosticId;     ///< Stable diagnostic identifier when the host rejects a mode.
    std::string message;          ///< Operator-facing explanation of the result.
};

struct InputBaselineOptions
{
    std::filesystem::path write;
    std::filesystem::path check;
};

struct RuntimeInputOptions
{
    bool localZone = false;
    std::filesystem::path recording;
    std::filesystem::path replay;
    std::string expectedHash;
    std::filesystem::path replayMap;
    InputBaselineOptions baseline;

    [[nodiscard]] std::string Validate(bool smokeInteractions) const;
};

/// Owns app-private dispatch for generic standalone runtime behavior.
class RuntimeHost
{
public:
    RuntimeHost() = default;
    RuntimeHost(std::filesystem::path playEnvelope, bool headless,
                bool smokeInteractions, RuntimeInputOptions input = {},
                RuntimeNetOptions net = {}, RuntimeGraphicsOptions graphics = {},
                std::string exportRunId = {});
    [[nodiscard]] RuntimeHostResult Run() const;

private:
    std::filesystem::path playEnvelope_;
    bool headless_ = false;
    bool smokeInteractions_ = false;
    bool legacyGenericMode_ = true;
    RuntimeInputOptions input_;
    RuntimeNetOptions net_;
    RuntimeGraphicsOptions graphics_;
    std::string exportRunId_;
};

struct RuntimePlayError
{
    std::string code;
    std::string message;
    std::string classification;
    // Some validators have already supplied their own detailed diagnostics.
    bool appendDiagnostic = true;
};

} // namespace SagaRuntimeApp
