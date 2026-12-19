// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/SceneEditing/PathPlacement.h"

class QWidget;
namespace SagaEditor
{
[[nodiscard]] std::optional<PathSettings> AskPathPlacement(QWidget* parent,
    const PathPlacement& placement, const SceneDocument& scene, std::string_view sourceId);
}
