// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "DrawingDialog.h"
#include <QJsonObject>

class QVBoxLayout;

namespace SagaEditor::Canvas
{
// The owning dialog handles confirmation, project writes and copy semantics.
std::function<bool()> BuildPaint(DrawingDialog& dialog, QVBoxLayout& body, const QJsonObject& model,
                                 const QString& name, bool copy, const QString& target, const PaintPreview& preview,
                                 DrawingDialog::Save save, bool& dirty, bool forScene, const CanvasModel* canvas);
} // namespace SagaEditor::Canvas
