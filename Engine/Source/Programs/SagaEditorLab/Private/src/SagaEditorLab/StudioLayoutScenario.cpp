// SPDX-License-Identifier: MPL-2.0
/// @file StudioLayoutScenario.cpp
/// @brief Built-in EditorLab Saga Studio layout validation scenario.

#include "SagaEditorLab/Scenario/StudioLayoutScenario.h"

namespace SagaEditorLab
{

std::vector<ScenarioStep> MakeStudioLayoutValidationScenario()
{
    return {
        ScenarioStep::MakeOpenPanel("saga.panel.viewport"),
        ScenarioStep::MakeAssertion("editor.engine_bridge.state", "Ready"),
        ScenarioStep::MakeAssertion("editor.customization.boundary", "editor_only"),
        ScenarioStep::MakeAssertion("editor.studio.layout", "studio"),
        ScenarioStep::MakeSnapshot("studio"),
        ScenarioStep::MakeAssertion("editor.core.identity.stable", "true"),
        ScenarioStep::MakeAssertion("editor.engine_bridge.identity.stable", "true"),
    };
}

} // namespace SagaEditorLab
