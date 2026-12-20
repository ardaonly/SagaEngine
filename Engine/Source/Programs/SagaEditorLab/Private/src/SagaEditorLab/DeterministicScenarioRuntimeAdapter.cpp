// SPDX-License-Identifier: MPL-2.0
/// @file DeterministicScenarioRuntimeAdapter.cpp
/// @brief Local deterministic scenario adapter used by the EditorLab UI.

#include "SagaEditorLab/Scenario/DeterministicScenarioRuntimeAdapter.h"

#include <utility>

namespace SagaEditorLab
{
namespace
{

void PopulateDefaultState(std::unordered_map<std::string, std::string>& state)
{
    state["editor.engine_bridge.state"] = "Ready";
    state["editor.customization.boundary"] = "editor_only";
    state["authoring.panels.diff.level1_to_level3"] = "true";
    state["authoring.panels.diff.level3_to_level2"] = "true";
    state["editor.core.identity.stable"] = "true";
    state["editor.engine_bridge.identity.stable"] = "true";
    state["editor.authoring.modes.available"] = "true";
    state["editor.customization.project.source"] = "builtin";
    state["editor.customization.user.source"] = "~/.config/Saga";
    state["editor.customization.user.override.applied"] = "true";
    state["editor.customization.project.source.unchanged"] = "true";
}

} // namespace

DeterministicScenarioRuntimeAdapter::DeterministicScenarioRuntimeAdapter()
{
    PopulateDefaultState(m_state);
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::DispatchAction(
    const std::string& commandId,
    const std::string& argument)
{
    if (commandId.empty())
    {
        return ScenarioAdapterResult::Failure("command id is empty");
    }

    m_operations.push_back("action:" + commandId + ":" + argument);
    if (commandId == "saga.command.edit.undo" || commandId == "saga.command.edit.redo" ||
        commandId == "saga.command.file.save")
    {
        return ScenarioAdapterResult::Failure(commandId + " requires a connected editor");
    }
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::OpenPanel(
    const std::string& panelId)
{
    if (panelId.empty())
    {
        return ScenarioAdapterResult::Failure("panel id is empty");
    }

    m_operations.push_back("open_panel:" + panelId);
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::ClosePanel(
    const std::string& panelId)
{
    if (panelId.empty())
    {
        return ScenarioAdapterResult::Failure("panel id is empty");
    }

    m_operations.push_back("close_panel:" + panelId);
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::LoadProject(
    const std::string& path)
{
    if (path.empty())
    {
        return ScenarioAdapterResult::Failure("project path is empty");
    }

    m_operations.push_back("load_project:" + path);
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::SetSelection(
    const std::string& entityIds)
{
    m_operations.push_back("selection:" + entityIds);
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::Undo()
{
    m_operations.push_back("undo");
    return ScenarioAdapterResult::Failure("undo requires a connected editor");
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::Redo()
{
    m_operations.push_back("redo");
    return ScenarioAdapterResult::Failure("redo requires a connected editor");
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::Save()
{
    m_operations.push_back("save");
    return ScenarioAdapterResult::Failure("save requires a connected editor");
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::RegisterMockExtension(
    const std::string& extensionId,
    const std::string& manifestJson)
{
    if (extensionId.empty())
    {
        return ScenarioAdapterResult::Failure("extension id is empty");
    }

    m_operations.push_back("mock_extension:" + extensionId + ":" + manifestJson);
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::AdvanceTicks(
    std::uint32_t tickCount)
{
    m_operations.push_back("wait:" + std::to_string(tickCount));
    return ScenarioAdapterResult::Success();
}

ScenarioAdapterResult DeterministicScenarioRuntimeAdapter::SleepMilliseconds(
    std::uint32_t milliseconds)
{
    m_operations.push_back("sleep:" + std::to_string(milliseconds));
    return ScenarioAdapterResult::Success();
}

ScenarioSnapshotCaptureResult DeterministicScenarioRuntimeAdapter::CaptureSnapshot(
    const std::string& label)
{
    ScenarioSnapshotRef snapshot;
    snapshot.label = label;
    snapshot.sha256 = {};
    m_operations.push_back("snapshot:" + label);
    return ScenarioSnapshotCaptureResult::Captured(std::move(snapshot));
}

ScenarioStateReadResult DeterministicScenarioRuntimeAdapter::ReadState(
    const std::string& statePath)
{
    m_operations.push_back("read:" + statePath);

    const auto found = m_state.find(statePath);
    if (found == m_state.end())
    {
        return ScenarioStateReadResult::Missing("missing deterministic state path");
    }

    return ScenarioStateReadResult::Value(found->second);
}

void DeterministicScenarioRuntimeAdapter::SetState(std::string statePath,
                                                   std::string value)
{
    m_state[std::move(statePath)] = std::move(value);
}

const std::vector<std::string>&
DeterministicScenarioRuntimeAdapter::GetOperations() const noexcept
{
    return m_operations;
}

} // namespace SagaEditorLab
