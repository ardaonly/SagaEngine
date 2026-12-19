// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/ScatterPlacement.h"

class QWidget;
namespace SagaEditor
{
[[nodiscard]] std::optional<ScatterSettings> AskScatterPlacement(QWidget* parent,
    const ScatterPlacement& placement, const SceneDocument& scene, std::string_view sourceId);
}
