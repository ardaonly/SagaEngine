// SPDX-License-Identifier: MPL-2.0
/// @file CustomizationScenario.cpp
/// @brief Built-in EditorLab customisation precedence scenario.

#include "SagaEditorLab/Scenario/CustomizationScenario.h"

namespace SagaEditorLab
{

std::vector<ScenarioStep> MakeCustomizationPrecedenceScenario()
{
    return {
        ScenarioStep::MakeAssertion("editor.studio.layout", "studio"),
        ScenarioStep::MakeAssertion("editor.customization.project.source", "builtin"),
        ScenarioStep::MakeAssertion("editor.customization.user.source", "~/.config/Saga"),
        ScenarioStep::MakeSnapshot("customization.builtin"),
        ScenarioStep::MakeAssertion("editor.customization.user.override.applied", "true"),
        ScenarioStep::MakeAssertion("editor.customization.project.source.unchanged", "true"),
        ScenarioStep::MakeAssertion("editor.core.identity.stable", "true"),
    };
}

} // namespace SagaEditorLab
