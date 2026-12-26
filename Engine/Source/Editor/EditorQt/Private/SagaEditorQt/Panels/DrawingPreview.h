// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QWidget>
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <string>

namespace SagaEditor
{
struct PictureMesh;
struct DrawingMeshes
{
    std::map<std::string, std::shared_ptr<PictureMesh>> meshes;
    QString error;
};

/// Compile a snapshot in isolation. No workspace or widget crosses the thread boundary.
[[nodiscard]] DrawingMeshes CompileDrawingMeshes(const std::map<std::string, std::string>& sources,
                                                 const std::shared_ptr<std::atomic_bool>& cancel);

/// The Kit camera, pointed at an unsaved draft. No scene or project files are read or written.
class DrawingPreview final : public QWidget
{
public:
    explicit DrawingPreview(QWidget* parent);
    ~DrawingPreview() override;

    // The caller supplies the same profile at unit depth for every slider position.
    void SetOutline(std::string unitSource);
    void SetAppearance(double thickness, const QColor& tint, double widthScale, double heightScale,
                       bool resizing);
    void SetFront(bool front);
    bool Ready() const;
    std::function<void()> buildFinished;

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
