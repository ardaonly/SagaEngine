// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeSubscenes.h
/// @brief Scenes that play inside the running scene (com.saga.subscene).

#pragma once

#include "RuntimeScriptSession.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace SagaRuntimeApp
{

struct RuntimePlayArtifacts;

/// One scene that plays inside another: its own objects, physics, clock and
/// scripts. Nothing in it reaches the scene outside but messages and numbers,
/// which the scripts hand over between them.
class RuntimeSubscene
{
public:
    virtual ~RuntimeSubscene() = default;
    /// Plays on for this long. False when its scripts can no longer run.
    [[nodiscard]] virtual bool Advance(double seconds) = 0;
    /// The scene asked to quit, as a game does.
    [[nodiscard]] virtual bool Ended() const = 0;
    /// Ends its behaviors. Called once, before it is destroyed.
    virtual void Stop() = 0;
};

/// Opens, steps and closes the scenes inside. Scripts only ask: a scene
/// starts and stops in Advance, when no behavior of the scene outside runs.
class RuntimeSubscenes final : public SagaEngine::Scripting::ISagaScriptSubscenePort
{
public:
    /// Every open scene costs as much as a game of its own.
    static constexpr std::size_t MaximumOpen = 4;

    /// Makes the scene at this index of the project's scenes play. Returns
    /// nothing, and says why, when it cannot.
    using Starter = std::function<std::unique_ptr<RuntimeSubscene>(
        std::size_t scene, std::int64_t id, std::string& problem)>;

    /// `scenes` knows the project's scenes by name; it must outlive this.
    RuntimeSubscenes(const RuntimeControlPort& scenes, Starter starter)
        : scenes_(scenes), starter_(std::move(starter)) {}

    bool Command(SagaEngine::Scripting::ScriptSubsceneOperation operation, std::int64_t id,
                 const std::string& scene, double value, double& result) override;

    /// Plays every open scene on by real seconds, whether or not the scene
    /// outside is paused or slowed down.
    void Advance(double seconds);
    /// The scene outside ends: so does everything in it.
    void CloseAll();
    /// Scenes that are open or about to open.
    [[nodiscard]] std::size_t OpenCount() const noexcept;

private:
    struct Slot
    {
        std::int64_t id = 0;
        std::size_t scene = 0;
        std::string name;
        double speed = 1.0;
        bool closing = false;
        std::unique_ptr<RuntimeSubscene> playing; ///< None until the next Advance.
    };
    [[nodiscard]] Slot* Find(std::int64_t id) noexcept;
    [[nodiscard]] bool Open(std::int64_t replaced, const std::string& scene, double& result);

    const RuntimeControlPort& scenes_;
    Starter starter_;
    std::vector<Slot> slots_;
    std::int64_t nextId_ = 1;
};

/// Plays scenes of the same project with the same scripts.
[[nodiscard]] RuntimeSubscenes::Starter MakeSubsceneStarter(
    const SagaRuntime::Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts);

} // namespace SagaRuntimeApp
