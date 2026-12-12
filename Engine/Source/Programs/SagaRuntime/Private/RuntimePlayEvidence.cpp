// SPDX-License-Identifier: MPL-2.0

#include "RuntimePlayEvidence.h"

#include "RuntimeArtifactSession.h"
#include "RuntimeUiPromptController.h"

#include <algorithm>
#include <limits>

namespace SagaRuntimeApp
{
using Json = nlohmann::json;
namespace Scripting = SagaEngine::Scripting;
namespace Play = SagaRuntime::Play;

RuntimePlayEvidence::RuntimePlayEvidence(
    const RuntimePlayArtifacts& artifacts, const RuntimeScriptWorld& world)
{
    const auto observedEntity = std::find_if(world.Scene().entities.begin(), world.Scene().entities.end(),
        [](const auto& entity) { return !entity.actionBindings.empty(); });
    if (observedEntity != world.Scene().entities.end())
        observedEntityId = observedEntity->entityId;
    challengeMicrogame = std::any_of(artifacts.input.actions.begin(), artifacts.input.actions.end(),
        [](const auto& action) { return action.actionId == "StartChallenge"; });
    if (!challengeMicrogame) return;
    if (artifacts.ui && artifacts.ui->schemaVersion == 2 && !artifacts.ui->documents.empty())
    {
        const auto& document = artifacts.ui->documents.front();
        challengeBehaviorId = document.visibilityBehaviorId;
        challengePhaseKey = document.visibilityStateKey;
    }
    std::string participantCategory;
    for (const auto& entity : world.Scene().entities)
        for (const auto& binding : entity.eventBindings)
            if (binding.behaviorModuleId == challengeBehaviorId &&
                binding.eventType == "TriggerEnter" &&
                binding.namedActionId.starts_with("Collect") &&
                entity.triggerVolume)
            {
                collectibleEntityIds.push_back(entity.entityId);
                participantCategory =
                    entity.triggerVolume->acceptedCategory;
            }
    std::sort(collectibleEntityIds.begin(),
              collectibleEntityIds.end());
    for (const auto& entity : world.Scene().entities)
        if (entity.triggerParticipant &&
            entity.triggerParticipant->category == participantCategory)
        {
            participantEntityId = entity.entityId;
            break;
        }
    for (const auto& entity : world.Scene().entities)
        if (entity.scriptBehavior &&
            entity.scriptBehavior->behaviorModuleId == challengeBehaviorId)
        {
            try
            {
                authoredChallengeConfiguration = Json::parse(
                    entity.scriptBehavior
                        ->instanceConfigurationCanonicalJson);
            }
            catch (const Json::exception&) {}
            break;
        }
    authoredDuration =
        authoredChallengeConfiguration.value(
            "challengeDurationSeconds", 60.0);
    authoredTarget =
        authoredChallengeConfiguration.value("targetProgress", 100);
    timeoutConfigurationScenario = authoredDuration <= 1.0;
}

void RuntimePlayEvidence::Record(RuntimeScriptWorld& world, const RuntimeStateStore& stateStore,
    const RuntimeUiBinding& binding, const Play::RuntimeInputMapArtifact& input)
{
    if (!observedEntityId.empty())
    {
        const auto position = world.GetPosition(world.Handle(observedEntityId));
        if (position.Succeeded()) observedHeights.push_back(position.position.y);
    }
    if (binding.prompt)
    {
        const auto text = RuntimeUiPromptController::Compose(
            *binding.prompt, input, stateStore, binding.entity);
        if (text) observedPrompts.push_back(*text);
    }
}

void RuntimePlayEvidence::RecordPhase(
    const RuntimeStateStore& stateStore, Scripting::ScriptEntityHandle gameModeEntity)
{
    const auto snapshot = stateStore.SnapshotValue(gameModeEntity,
        challengeBehaviorId, challengePhaseKey);
    if (snapshot && std::holds_alternative<std::string>(snapshot->value))
        observedPhases.push_back(std::get<std::string>(snapshot->value));
}

std::size_t RuntimePlayEvidence::PendingRespawns(
    const RuntimeStateStore& stateStore, Scripting::ScriptEntityHandle gameModeEntity) const
{
    if (!challengeMicrogame) return 0;
    const auto pending = stateStore.SnapshotValue(gameModeEntity,
        challengeBehaviorId, "challenge.pending-respawns");
    return pending &&
            std::holds_alternative<std::int32_t>(pending->value) &&
            std::get<std::int32_t>(pending->value) >= 0
        ? static_cast<std::size_t>(
            std::get<std::int32_t>(pending->value))
        : std::numeric_limits<std::size_t>::max();
}

void RuntimePlayEvidence::RecordUi(const RuntimeUiSession& ui, const RuntimeStateStore& stateStore,
    Scripting::ScriptEntityHandle gameModeEntity)
{
    const auto phase = stateStore.SnapshotValue(gameModeEntity,
        challengeBehaviorId, challengePhaseKey);
    Json visible = Json::array();
    for (const auto& document : ui.VisibleDocuments())
        visible.push_back(document);
    uiStateEvidence.push_back({
        {"drawCallCount", ui.LastDrawCallCount()},
        {"frame", frames},
        {"phase", phase &&
            std::holds_alternative<std::string>(phase->value)
                ? std::get<std::string>(phase->value)
                : std::string{}},
        {"visibleDocuments", std::move(visible)}});
}

} // namespace SagaRuntimeApp
