// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>
#include <memory>
#include <string>

namespace SagaEditor
{
/// The Kit camera, pointed at an unsaved draft. No scene or project files are read or written.
class DrawingPreview final : public QWidget
{
public:
    explicit DrawingPreview(QWidget* parent);
    ~DrawingPreview() override;

    // The caller supplies the same profile at unit depth for every slider position.
    void SetOutline(std::string unitSource);
    void SetAppearance(double thickness, const QColor& tint);
    void SetFront(bool front);

private:
    struct State;
    std::unique_ptr<State> state_;
    void Build();
    void paintEvent(QPaintEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void mouseMoveEvent(QMouseEvent*) override;
    void mouseReleaseEvent(QMouseEvent*) override;
};
} // namespace SagaEditor
