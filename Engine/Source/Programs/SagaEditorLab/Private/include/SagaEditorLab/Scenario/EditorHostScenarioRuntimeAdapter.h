// SPDX-License-Identifier: MPL-2.0
/// @file EditorHostScenarioRuntimeAdapter.h
/// @brief EditorHost-backed scenario adapter for EditorLab service-level checks.

#pragma once

#include "SagaEditorLab/Scenario/ScenarioRuntimeAdapter.h"

#include <span>

namespace SagaEditor
{
class EditorHost;
class SceneDocument;
struct SceneEntityReadModel;
}

namespace SagaEditorLab
{

/// Compare entities in authoring order and report the first changed field.
[[nodiscard]] ScenarioAdapterResult CompareSceneEntities(
    std::span<const SagaEditor::SceneEntityReadModel> expected,
    std::span<const SagaEditor::SceneEntityReadModel> actual);

/// Inspect a fresh load from disk without reloading the user's open document.
[[nodiscard]] ScenarioStateReadResult ReadSavedSceneState(const SagaEditor::SceneDocument* scene);

/// Routes EditorLab scenario operations through SagaEditor public services.
class EditorHostScenarioRuntimeAdapter final : public IScenarioRuntimeAdapter
{
public:
    explicit EditorHostScenarioRuntimeAdapter(SagaEditor::EditorHost& host) noexcept;

    ScenarioAdapterResult DispatchAction(const std::string& commandId,
                                         const std::string& argument) override;
    ScenarioAdapterResult OpenPanel(const std::string& panelId) override;
    ScenarioAdapterResult ClosePanel(const std::string& panelId) override;
    ScenarioAdapterResult LoadProject(const std::string& path) override;
    ScenarioAdapterResult SetSelection(const std::string& entityIds) override;
    ScenarioAdapterResult Undo() override;
    ScenarioAdapterResult Redo() override;
    ScenarioAdapterResult Save() override;
    ScenarioAdapterResult RegisterMockExtension(const std::string& extensionId,
                                                const std::string& manifestJson) override;
    ScenarioAdapterResult AdvanceTicks(std::uint32_t tickCount) override;
    ScenarioAdapterResult SleepMilliseconds(std::uint32_t milliseconds) override;
    ScenarioSnapshotCaptureResult CaptureSnapshot(const std::string& label) override;
    ScenarioStateReadResult ReadState(const std::string& statePath) override;

private:
    SagaEditor::EditorHost& m_host; ///< Non-owning; caller controls host lifetime.
};

} // namespace SagaEditorLab
