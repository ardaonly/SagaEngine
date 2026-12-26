// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaRuntime/Play/RuntimePlayContracts.hpp"

#include <cstddef>
#include <filesystem>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace SagaRuntimeApp
{

/// What went wrong in a game that still plays. Each warning is said once:
/// on standard output, which Play keeps as SagaRuntime.log, and as a line
/// in the warnings file beside the result, which the editor reads into
/// Problems while the game runs.
class RuntimePlayWarnings
{
public:
    /// The one list a running game reports to.
    [[nodiscard]] static RuntimePlayWarnings& Game();

    /// Starts an empty warnings file for this run. Without one, warnings go
    /// to standard output only.
    void Open(const std::filesystem::path& file);

    /// Says `message` once, prefixed with its area on standard output
    /// ("[input] ..."). False when it was already said or the list is full.
    bool Report(std::string_view area, std::string code, std::string message,
                std::string subject = {});

    [[nodiscard]] std::vector<SagaRuntime::Play::RuntimeDiagnostic> Reported() const;

    /// Forgets the file and what was said, for a new run in the same process.
    void Reset();

    /// A game that repeats new mistakes every frame stops being listed here.
    static constexpr std::size_t MaximumWarnings = 200;

private:
    mutable std::mutex mutex_;
    std::filesystem::path file_;
    std::set<std::string> said_;
    std::vector<SagaRuntime::Play::RuntimeDiagnostic> reported_;
};

/// Shorthand for RuntimePlayWarnings::Game().Report(...).
bool WarnPlay(std::string_view area, std::string code, std::string message, std::string subject = {});

} // namespace SagaRuntimeApp
