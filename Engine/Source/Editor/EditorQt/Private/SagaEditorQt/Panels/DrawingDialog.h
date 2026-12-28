// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "PaintPreview.h"
#include <QDialog>
#include <functional>
#include <string>

namespace SagaEditor
{
struct CanvasModel;
/// Edits a draft. The caller owns project I/O. A failed save leaves the draft open.
class DrawingDialog final : public QDialog
{
public:
    enum class Start { Drawing, Box, Cylinder, Layer, Paint, PaintForScene, Model };
    // A new painting can also request placement. The source is saved in both
    // cases. Only the caller knows the scene and owns its undo history.
    static constexpr int AddToScene = QDialog::Accepted + 1;
    using Save = std::function<std::string(const std::string& id, const std::string& bytes)>;
    DrawingDialog(QWidget* parent, const std::string& name, const std::string& source,
                  bool copy, Save save, Start start = Start::Drawing,
                  const std::string& targetName = {}, const Canvas::PaintPreview& preview = {},
                  const CanvasModel* canvas = nullptr);
    void reject() override;

private:
    std::function<bool()> cancelGesture_;
    bool dirty_ = false;
};
} // namespace SagaEditor
