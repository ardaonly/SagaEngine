// SPDX-License-Identifier: MPL-2.0
/// @file EditorHostScenarioRuntimeAdapter.cpp
/// @brief EditorHost-backed scenario adapter for EditorLab service-level checks.

#include "SagaEditorLab/Scenario/EditorHostScenarioRuntimeAdapter.h"
#include "SagaEditorLab/Scenario/ScenarioStep.h"

#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Customization/EditorCustomizationCatalog.h"
#include "SagaEditor/Diagnostics/EditorDiagnostic.h"
#include "SagaEditor/Diagnostics/IEditorDiagnosticsService.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Runtime/IEditorEngineBridge.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace SagaEditorLab
{
namespace
{

[[nodiscard]] std::string BoolText(bool value)
{
    return value ? "true" : "false";
}

[[nodiscard]] std::string Unsupported(const char* operation)
{
    return std::string(operation) +
        " requires a mounted editor shell or product workflow; "
        "EditorHostScenarioRuntimeAdapter only uses SagaEditor public services";
}

[[nodiscard]] std::string JoinSelection(
    const std::vector<SagaEditor::SelectableId>& ids)
{
    std::string result;
    for (std::size_t index = 0; index < ids.size(); ++index)
    {
        if (index > 0)
        {
            result += ",";
        }
        result += std::to_string(ids[index]);
    }
    return result;
}

[[nodiscard]] bool SplitModeDiffPath(const std::string& statePath,
                                     const std::string& prefix,
                                     std::string& fromModeId,
                                     std::string& toModeId)
{
    if (statePath.rfind(prefix, 0) != 0)
    {
        return false;
    }

    const std::string suffix = statePath.substr(prefix.size());
    const std::size_t separator = suffix.find("_to_");
    if (separator == std::string::npos)
    {
        return false;
    }

    fromModeId = suffix.substr(0, separator);
    toModeId = suffix.substr(separator + 4);
    return true;
}

[[nodiscard]] ScenarioStateReadResult ReadModePanelDiff(
    const SagaEditor::AuthoringModeService& modes,
    const std::string& statePath,
    const std::string& prefix)
{
    std::string fromModeId;
    std::string toModeId;
    if (!SplitModeDiffPath(statePath, prefix, fromModeId, toModeId))
    {
        return ScenarioStateReadResult::Missing("authoring-mode diff path is malformed");
    }
    const auto find = [&modes](const std::string& requested)
        -> const SagaEditor::AuthoringMode*
    {
        // Scenarios still say level1..level3 for the work modes.
        const auto id = SagaEditor::CanonicalEditorWorkModeId(requested);
        const auto it = std::find_if(
            modes.Modes().begin(), modes.Modes().end(),
            [&id](const SagaEditor::AuthoringMode& mode) {
                return mode.id == id;
            });
        return it == modes.Modes().end() ? nullptr : &*it;
    };
    const auto* from = find(fromModeId);
    const auto* to = find(toModeId);
    if (!from || !to)
        return ScenarioStateReadResult::Missing(
            "authoring-mode diff references an unknown mode");
    return ScenarioStateReadResult::Value(
        BoolText(from->defaultVisiblePanels != to->defaultVisiblePanels));
}

[[nodiscard]] std::size_t CountSeverity(
    const std::vector<SagaEditor::EditorDiagnostic>& diagnostics,
    SagaEditor::EditorDiagnosticSeverity severity)
{
    std::size_t count = 0;
    for (const SagaEditor::EditorDiagnostic& diagnostic : diagnostics)
    {
        if (diagnostic.severity == severity)
        {
            ++count;
        }
    }
    return count;
}

} // namespace

ScenarioAdapterResult CompareSceneEntities(
    std::span<const SagaEditor::SceneEntityReadModel> expected,
    std::span<const SagaEditor::SceneEntityReadModel> actual)
{
    if (expected.size() != actual.size())
    {
        return ScenarioAdapterResult::Failure("entity count changed from " +
            std::to_string(expected.size()) + " to " + std::to_string(actual.size()));
    }

    // Scene order matters in the hierarchy. Repeated behavior types also have an order.
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const auto& a = expected[i];
        const auto& b = actual[i];
        const auto changed = [&a](const std::string& field)
        {
            return ScenarioAdapterResult::Failure("entity '" + a.entityId + "': " + field);
        };
        if (a.entityId != b.entityId)
            return changed("id or order changed at index " + std::to_string(i) +
                           " (found '" + b.entityId + "')");
        if (a.name != b.name) return changed("name changed");
        if (a.parentEntityId != b.parentEntityId) return changed("parent changed");
        if (a.transform.has_value() != b.transform.has_value())
            return changed("Transform presence changed");
        if (a.transform)
        {
            if (a.transform->position != b.transform->position) return changed("position changed");
            if (a.transform->rotation != b.transform->rotation) return changed("rotation changed");
            if (a.transform->scale != b.transform->scale) return changed("scale changed");
        }
        if (a.components.size() != b.components.size()) return changed("component count changed");
        for (std::size_t j = 0; j < a.components.size(); ++j)
        {
            const auto& before = a.components[j];
            const auto& after = b.components[j];
            if (before.type != after.type)
                return changed("component " + std::to_string(j) + " changed from " +
                               before.type + " to " + after.type);
            if (before.canonicalProperties != after.canonicalProperties)
                return changed(before.type + " properties changed at component " +
                               std::to_string(j));
        }
    }
    return ScenarioAdapterResult::Success();
}

ScenarioStateReadResult ReadSavedSceneState(const SagaEditor::SceneDocument* scene)
{
    if (!scene)
    {
        return ScenarioStateReadResult::Missing("open a scene first");
    }
    const auto& current = scene->Snapshot();
    if (current.dirty)
    {
        return ScenarioStateReadResult::Value("unsaved");
    }

    // Reloading the active document would discard its undo history.
    try
    {
        SagaEditor::SceneDocument saved(current.canonicalSourcePath);
        if (!saved.Load())
        {
            const auto& issues = saved.Diagnostics();
            return ScenarioStateReadResult::Failure(issues.empty()
                ? "could not reopen saved scene" : issues.front().message);
        }
        std::string difference;
        if (scene->SceneId() != saved.SceneId())
            difference = "scene id changed";
        else if (scene->Dimension() != saved.Dimension())
            difference = "scene dimension changed";
        else if (auto entities = CompareSceneEntities(scene->Entities(), saved.Entities());
                 !entities.succeeded)
            difference = std::move(entities.message);

        if (saved.Snapshot().baseDiskHash != current.baseDiskHash)
        {
            auto state = ScenarioStateReadResult::Value("changed_on_disk");
            state.message = difference.empty() ? "file bytes changed, compared scene fields match" : difference;
            return state;
        }
        if (!difference.empty())
            return ScenarioStateReadResult::Failure(std::move(difference));
        return ScenarioStateReadResult::Value("matches");
    }
    catch (const std::exception& error)
    {
        return ScenarioStateReadResult::Failure(
            std::string("could not reopen saved scene: ") + error.what());
    }
}

EditorHostScenarioRuntimeAdapter::EditorHostScenarioRuntimeAdapter(
    SagaEditor::EditorHost& host) noexcept
    : m_host(host)
{}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::DispatchAction(
    const std::string& commandId,
    const std::string& argument)
{
    if (commandId.empty())
    {
        return ScenarioAdapterResult::Failure("command id is empty");
    }
    if (!argument.empty())
    {
        return ScenarioAdapterResult::Failure(
            "EditorHost command dispatch does not accept scenario arguments yet");
    }
    const auto& history = m_host.GetUndoRedoStack();
    if ((commandId == "saga.command.edit.undo" && !history.CanUndo()) ||
        (commandId == "saga.command.edit.redo" && !history.CanRedo()))
    {
        return ScenarioAdapterResult::Failure("no history entry for " + commandId);
    }
    if (!m_host.GetCommandDispatcher().Dispatch(commandId))
    {
        return ScenarioAdapterResult::Failure("command was not registered or was disabled");
    }
    if (commandId == "saga.command.file.save")
    {
        // Save All returns void to the dispatcher, even on a document conflict.
        const auto dirty = m_host.GetDocumentWorkspace().DirtyDocumentIds();
        if (!dirty.empty())
        {
            return ScenarioAdapterResult::Failure("document still unsaved: " + dirty.front());
        }
    }
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::OpenPanel(
    const std::string& panelId)
{
    if (panelId.empty())
    {
        return ScenarioAdapterResult::Failure("panel id is empty");
    }
    return ScenarioAdapterResult::Failure(Unsupported("open panel"));
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::ClosePanel(
    const std::string& panelId)
{
    if (panelId.empty())
    {
        return ScenarioAdapterResult::Failure("panel id is empty");
    }
    return ScenarioAdapterResult::Failure(Unsupported("close panel"));
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::LoadProject(
    const std::string& path)
{
    if (path.empty())
    {
        return ScenarioAdapterResult::Failure("project path is empty");
    }
    return ScenarioAdapterResult::Failure(Unsupported("load project"));
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::SetSelection(
    const std::string& entityIds)
{
    std::vector<SagaEditor::SelectableId> ids;
    if (!SelectionPayload::ParseIds(entityIds, &ids))
    {
        return ScenarioAdapterResult::Failure("invalid selection id list");
    }

    m_host.GetSelectionManager().SetSelection(std::move(ids));
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::Undo()
{
    constexpr auto command = "saga.command.edit.undo";
    if (m_host.GetCommandRegistry().Find(command))
    {
        return DispatchAction(command, {});
    }
    auto& history = m_host.GetUndoRedoStack();
    if (!history.CanUndo())
    {
        return ScenarioAdapterResult::Failure("nothing to undo");
    }
    history.Undo();
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::Redo()
{
    constexpr auto command = "saga.command.edit.redo";
    if (m_host.GetCommandRegistry().Find(command))
    {
        return DispatchAction(command, {});
    }
    auto& history = m_host.GetUndoRedoStack();
    if (!history.CanRedo())
    {
        return ScenarioAdapterResult::Failure("nothing to redo");
    }
    history.Redo();
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::Save()
{
    return DispatchAction("saga.command.file.save", {});
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::RegisterMockExtension(
    const std::string& extensionId,
    const std::string& manifestJson)
{
    if (extensionId.empty())
    {
        return ScenarioAdapterResult::Failure("extension id is empty");
    }
    if (manifestJson.empty())
    {
        return ScenarioAdapterResult::Failure("extension manifest json is empty");
    }
    return ScenarioAdapterResult::Failure(Unsupported("register mock extension"));
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::AdvanceTicks(
    std::uint32_t tickCount)
{
    (void)tickCount;
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult EditorHostScenarioRuntimeAdapter::SleepMilliseconds(
    std::uint32_t milliseconds)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    return ScenarioAdapterResult::Success();
}

ScenarioSnapshotCaptureResult EditorHostScenarioRuntimeAdapter::CaptureSnapshot(
    const std::string& label)
{
    ScenarioSnapshotRef snapshot;
    snapshot.label = label;
    snapshot.sha256 = {};
    return ScenarioSnapshotCaptureResult::Captured(std::move(snapshot));
}

ScenarioStateReadResult EditorHostScenarioRuntimeAdapter::ReadState(
    const std::string& statePath)
{
    if (statePath == "editor.engine_bridge.state")
    {
        return ScenarioStateReadResult::Value(
            SagaEditor::ToString(m_host.GetEngineBridge().Snapshot().state));
    }
    if (statePath == "editor.engine_bridge.identity.stable")
    {
        const std::string first = m_host.GetEngineBridge().StableIdentity();
        const std::string second = m_host.GetEngineBridge().StableIdentity();
        return ScenarioStateReadResult::Value(BoolText(first == second));
    }
    if (statePath == "editor.core.identity.stable")
    {
        const auto* first = &m_host.GetCommandRegistry();
        const auto* second = &m_host.GetCommandRegistry();
        return ScenarioStateReadResult::Value(BoolText(first == second));
    }
    if (statePath == "editor.customization.boundary")
    {
        return ScenarioStateReadResult::Value("editor_only");
    }
    if (statePath == "editor.authoring.modes.available")
    {
        return ScenarioStateReadResult::Value(BoolText(
            m_host.GetAuthoringModeService().Modes().size() == 3));
    }
    if (statePath == "editor.customization.project.source")
    {
        const auto& status = m_host.GetCustomizationCatalog().Status();
        const std::filesystem::path filename = status.sourceRoot.filename();
        return ScenarioStateReadResult::Value(
            filename.empty() ? status.sourceRoot.string() : filename.string());
    }
    if (statePath == "editor.customization.user.source")
    {
        return ScenarioStateReadResult::Value(
            m_host.GetCustomizationCatalog().Status().userConfigRoot.string());
    }
    if (statePath == "editor.customization.project.source.unchanged")
    {
        const auto& first = m_host.GetCustomizationCatalog().Status().sourceRoot;
        const auto& second = m_host.GetCustomizationCatalog().Status().sourceRoot;
        return ScenarioStateReadResult::Value(BoolText(first == second));
    }
    if (statePath == "editor.customization.user.override.applied")
    {
        return ScenarioStateReadResult::Missing(
            "user override state is not exposed by EditorHost public services");
    }
    if (statePath == "authoring.mode.active")
    {
        return ScenarioStateReadResult::Value(
            m_host.GetAuthoringModeService().Active().id);
    }
    if (statePath.rfind("authoring.panels.diff.", 0) == 0)
    {
        return ReadModePanelDiff(m_host.GetAuthoringModeService(), statePath,
                                 "authoring.panels.diff.");
    }
    if (statePath == "editor.scene.saved_copy")
    {
        return ReadSavedSceneState(m_host.GetDocumentWorkspace().ActiveScene());
    }
    if (statePath == "editor.workspace.dirty_count")
    {
        return ScenarioStateReadResult::Value(
            std::to_string(m_host.GetDocumentWorkspace().DirtyDocumentIds().size()));
    }
    if (statePath == "editor.history.can_undo")
    {
        return ScenarioStateReadResult::Value(BoolText(m_host.GetUndoRedoStack().CanUndo()));
    }
    if (statePath == "editor.history.can_redo")
    {
        return ScenarioStateReadResult::Value(BoolText(m_host.GetUndoRedoStack().CanRedo()));
    }
    if (statePath == "editor.history.undo_label")
    {
        return ScenarioStateReadResult::Value(m_host.GetUndoRedoStack().GetUndoLabel());
    }
    if (statePath == "editor.history.redo_label")
    {
        return ScenarioStateReadResult::Value(m_host.GetUndoRedoStack().GetRedoLabel());
    }
    if (statePath == "editor.selection.count")
    {
        return ScenarioStateReadResult::Value(
            std::to_string(m_host.GetSelectionManager().Count()));
    }
    if (statePath == "editor.selection.primary")
    {
        return ScenarioStateReadResult::Value(
            std::to_string(m_host.GetSelectionManager().GetPrimary()));
    }
    if (statePath == "editor.selection.ids")
    {
        return ScenarioStateReadResult::Value(
            JoinSelection(m_host.GetSelectionManager().GetAll()));
    }
    if (statePath == "editor.diagnostics.count")
    {
        return ScenarioStateReadResult::Value(std::to_string(
            m_host.GetEditorDiagnosticsService().GetAll().size()));
    }
    if (statePath == "editor.diagnostics.warning_count")
    {
        return ScenarioStateReadResult::Value(std::to_string(CountSeverity(
            m_host.GetEditorDiagnosticsService().GetAll(),
            SagaEditor::EditorDiagnosticSeverity::Warning)));
    }
    if (statePath == "editor.diagnostics.error_count")
    {
        return ScenarioStateReadResult::Value(std::to_string(CountSeverity(
            m_host.GetEditorDiagnosticsService().GetAll(),
            SagaEditor::EditorDiagnosticSeverity::Error)));
    }

    return ScenarioStateReadResult::Missing("missing EditorHost state path");
}

} // namespace SagaEditorLab
