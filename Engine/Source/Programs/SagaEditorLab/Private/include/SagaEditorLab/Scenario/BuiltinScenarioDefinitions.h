// SPDX-License-Identifier: MPL-2.0
/// @file BuiltinScenarioDefinitions.h
/// @brief Built-in EditorLab scenarios exposed to the Scenario Runner panel.

#pragma once

#include "SagaEditorLab/Scenario/ScenarioDefinition.h"

#include <vector>

namespace SagaEditorLab
{

/// Return built-in scenarios with their editor connection requirements.
[[nodiscard]] std::vector<ScenarioDefinition> MakeBuiltinScenarioDefinitions();

} // namespace SagaEditorLab
