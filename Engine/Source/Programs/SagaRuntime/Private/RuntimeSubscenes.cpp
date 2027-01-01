// SPDX-License-Identifier: MPL-2.0

#include "RuntimeSubscenes.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeGameplaySession.h"
#include "RuntimePhysicsSession.h"
#include "RuntimePlayWarnings.h"
#include "RuntimeScriptContracts.h"
#include "RuntimeStateStore.h"
#include "RuntimeTriggerSession.h"

#include <algorithm>
#include <cmath>
#include <optional>
#include <utility>

namespace SagaRuntimeApp
{
namespace Play = SagaRuntime::Play;
namespace Scripting = SagaEngine::Scripting;

// ─── What scripts ask ───────────────────────────────────────────────────────

RuntimeSubscenes::Slot* RuntimeSubscenes::Find(const std::int64_t id) noexcept
{
    const auto found = std::find_if(slots_.begin(), slots_.end(),
        [&](const Slot& slot) { return slot.id == id && !slot.closing; });
    return found == slots_.end() ? nullptr : &*found;
}

std::size_t RuntimeSubscenes::OpenCount() const noexcept
{
    return static_cast<std::size_t>(std::count_if(slots_.begin(), slots_.end(),
        [](const Slot& slot) { return !slot.closing; }));
}

bool RuntimeSubscenes::Open(const std::int64_t replaced, const std::string& scene, double& result)
{
    const auto index = scenes_.FindScene(scene);
    if (!index)
    {
        WarnPlay("script error", "Runtime.Subscene.SceneUnknown", "Subscene.Open(\"" + scene +
            "\"): the project has no scene with this name. Its scenes: " + scenes_.SceneNames() + ".");
        return false;
    }
    auto* old = Find(replaced);
    if (!old && OpenCount() >= MaximumOpen)
    {
        WarnPlay("script error", "Runtime.Subscene.TooMany", "Subscene.Open(\"" + scene + "\"): " +
            std::to_string(MaximumOpen) + " scenes are already open. Close one first.");
        return false;
    }
    if (old) old->closing = true;
    Slot slot;
    slot.id = nextId_++;
    slot.scene = *index;
    slot.name = scene;
    result = static_cast<double>(slot.id);
    slots_.push_back(std::move(slot));
    return true;
}

bool RuntimeSubscenes::Command(const Scripting::ScriptSubsceneOperation operation, const std::int64_t id,
    const std::string& scene, const double value, double& result)
{
    using Op = Scripting::ScriptSubsceneOperation;
    result = 0.0;
    switch (operation)
    {
        case Op::Inside: return true;
        case Op::Open: return Open(id, scene, result);
        case Op::IsOpen: result = Find(id) ? 1.0 : 0.0; return true;
        case Op::Close:
            if (auto* slot = Find(id)) slot->closing = true;
            return true;
        case Op::SetSpeed:
        {
            auto* slot = Find(id);
            if (!slot || !std::isfinite(value) || value < 0.0 || value > RuntimeGameClock::MaxSpeed) return false;
            slot->speed = value;
            return true;
        }
    }
    return false;
}

// ─── Each frame ─────────────────────────────────────────────────────────────

void RuntimeSubscenes::Advance(const double seconds)
{
    if (!std::isfinite(seconds) || seconds < 0.0) return;
    // Nothing here can add a slot: scripts inside ask a port of their own.
    for (auto& slot : slots_)
    {
        if (slot.closing) continue;
        if (!slot.playing)
        {
            std::string problem;
            slot.playing = starter_(slot.scene, slot.id, problem);
            if (!slot.playing)
            {
                WarnPlay("script error", "Runtime.Subscene.StartFailed",
                    "The scene " + slot.name + " could not play inside this one. " + problem);
                slot.closing = true;
                continue;
            }
        }
        if (slot.speed > 0.0 && !slot.playing->Advance(seconds * slot.speed))
        {
            WarnPlay("script error", "Runtime.Subscene.UpdateFailed",
                "The scene " + slot.name + " inside this one stopped, because its scripts could not go on.");
            slot.closing = true;
        }
        else if (slot.playing->Ended()) slot.closing = true;
    }
    for (auto& slot : slots_)
        if (slot.closing && slot.playing) slot.playing->Stop();
    std::erase_if(slots_, [](const Slot& slot) { return slot.closing; });
}

void RuntimeSubscenes::CloseAll()
{
    for (auto& slot : slots_)
        if (slot.playing) slot.playing->Stop();
    slots_.clear();
}

// ─── A scene that plays ─────────────────────────────────────────────────────

namespace
{

/// What a scene inside another may ask: only whether it is inside one.
class InnerPort final : public Scripting::ISagaScriptSubscenePort
{
public:
    explicit InnerPort(const std::int64_t id) : id_(id) {}
    bool Command(const Scripting::ScriptSubsceneOperation operation, std::int64_t,
                 const std::string&, double, double& result) override
    {
        result = operation == Scripting::ScriptSubsceneOperation::Inside ? static_cast<double>(id_) : 0.0;
        return operation == Scripting::ScriptSubsceneOperation::Inside;
    }

private:
    std::int64_t id_;
};

/// The part of a scene that is made again when the scene inside changes.
struct SceneRound
{
    SceneRound(RuntimeWorld& world, const Play::RuntimeSceneArtifact& scene, RuntimeScriptSession& scripts,
        const RuntimeScriptContracts& contracts, RuntimeScriptInputPort& input, RuntimeControlPort& control)
        : target(scripts.MakeActionTarget(contracts)), events(target), triggers(world, events), physics(world),
          gameplay(world, input, triggers,
              [&world, &scripts](const double step)
              {
                  const bool updated = scripts.Update(step);
                  (void)world.TakeStoredCopies();
                  return updated;
              },
              [] { return RuntimeGameplayOwnershipCounters{}; }, &physics)
    {
        for (const auto& problem : events.Build(scene))
            WarnPlay("scene", problem.code, problem.code == "Runtime.EventBinding.Duplicate"
                ? "A touch is bound twice to the same behavior method; it calls it once."
                : "A touch calls a behavior that " + problem.subject + " no longer has, so it does nothing.",
                problem.subject);
        gameplay.UseClock(control.GameClock(), [&scripts] { return scripts.Update(0.0); });
    }

    RuntimeNamedActionTarget target;
    Play::ScriptEventBindingDispatcher events;
    RuntimeTriggerSession triggers;
    RuntimePhysicsSession physics;
    RuntimeGameplaySession gameplay;
};

class PlayedSubscene final : public RuntimeSubscene
{
public:
    /// `contracts` has been read, not yet checked.
    PlayedSubscene(const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts,
        const std::size_t scene, const std::int64_t id, RuntimeScriptContracts contracts)
        : envelope_(envelope), artifacts_(artifacts), scene_(scene), contracts_(std::move(contracts)),
          inside_(id), world_(std::make_unique<RuntimeWorld>(Scene())), state_(contracts_.stateWrites),
          input_(contracts_.inputReads, contracts_.inputContexts),
          scripts_(envelope, artifacts, *world_, state_, input_, control_, nullptr, nullptr, &animations_,
              nullptr, nullptr, &inside_)
    {
        std::vector<RuntimeSceneChoice> choices;
        for (const auto& known : artifacts.scenes) choices.push_back({known.artifact.artifactId, known.name});
        control_.SetScenes(std::move(choices), RuntimeSceneRule::Allowed);
        control_.SetCurrentScene(Scene().artifactId);
        animations_.SetWorld(world_.get());
    }

    [[nodiscard]] std::optional<RuntimePlayError> Start()
    {
        if (!input_.Configure(artifacts_.input))
            return RuntimePlayError{"Runtime.Input.BindingInvalid", "Could not configure input contexts.",
                "ArtifactFailure", false};
        if (auto error = scripts_.Start(envelope_, artifacts_, *world_, contracts_)) return error;
        BeginRound();
        return std::nullopt;
    }

    bool Advance(const double seconds) override
    {
        if (!round_->gameplay.AdvanceElapsed(seconds,
                [this] { return control_.Requested() || control_.RequestedScene(); }))
            return false;
        if (control_.Requested() || !control_.RequestedScene()) return true;
        return MoveTo(*control_.RequestedScene());
    }

    [[nodiscard]] bool Ended() const override { return control_.Requested(); }

    void Stop() override
    {
        round_.reset();
        (void)scripts_.Stop();
    }

private:
    [[nodiscard]] const Play::RuntimeSceneArtifact& Scene() const { return artifacts_.scenes[scene_].artifact; }

    void BeginRound()
    {
        round_ = std::make_unique<SceneRound>(*world_, Scene(), scripts_, contracts_, input_, control_);
    }

    /// World.LoadScene and World.RestartScene of a behavior inside: only the
    /// scene inside changes. The same steps as the game's own scene change.
    [[nodiscard]] bool MoveTo(const std::size_t scene)
    {
        round_.reset();
        if (scripts_.Stop()) return false;
        // What OnDestroy asked for came too late: the next scene is chosen.
        control_.ClearScene();
        input_.Clear();
        animations_.SetWorld(nullptr);
        if (scripts_.BeginScene(nullptr)) return false;
        scene_ = scene;
        control_.SetCurrentScene(Scene().artifactId);
        state_.BeginScene();
        world_ = std::make_unique<RuntimeWorld>(Scene());
        animations_.SetWorld(world_.get());
        if (scripts_.BeginScene(world_.get()) || scripts_.StartScene(envelope_, *world_, contracts_)) return false;
        BeginRound();
        return true;
    }

    const Play::ResolvedLocalLaunchEnvelope& envelope_;
    const RuntimePlayArtifacts& artifacts_;
    std::size_t scene_;
    RuntimeScriptContracts contracts_;
    InnerPort inside_;
    std::unique_ptr<RuntimeWorld> world_;
    RuntimeStateStore state_;
    RuntimeScriptInputPort input_; ///< Never given a key: the player plays the scene outside.
    RuntimeAnimationPort animations_;
    RuntimeControlPort control_;
    RuntimeScriptSession scripts_; ///< Borrows everything above.
    std::unique_ptr<SceneRound> round_;
};

} // namespace

RuntimeSubscenes::Starter MakeSubsceneStarter(
    const Play::ResolvedLocalLaunchEnvelope& envelope, const RuntimePlayArtifacts& artifacts)
{
    return [&envelope, &artifacts](const std::size_t scene, const std::int64_t id, std::string& problem)
        -> std::unique_ptr<RuntimeSubscene>
    {
        if (scene >= artifacts.scenes.size())
        {
            problem = "It is not one of the project's scenes.";
            return nullptr;
        }
        // Its warnings were said when the game started.
        RuntimeScriptContracts contracts;
        if (const auto error = contracts.Read(envelope, artifacts))
        {
            problem = error->message;
            return nullptr;
        }
        auto playing = std::make_unique<PlayedSubscene>(envelope, artifacts, scene, id, std::move(contracts));
        if (const auto error = playing->Start())
        {
            problem = error->message;
            playing->Stop();
            return nullptr;
        }
        return playing;
    };
}

} // namespace SagaRuntimeApp
