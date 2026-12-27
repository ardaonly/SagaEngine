// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"

#include <QPointF>
#include <QRectF>

class QPainter;

namespace SagaEditor
{
/// Adapts the Kit picture's fitted camera to the scene viewport's handles.
/// Coordinates are logical widget pixels, independent of the raster resolution.
class AssemblyGizmo
{
public:
    void SetMode(GizmoMode mode);
    [[nodiscard]] GizmoMode Mode() const { return gizmo_.GetMode(); }
    [[nodiscard]] bool Active() const { return gizmo_.IsDragging(); }

    void Fit(const PictureView& view, const PicturePicking& picking, const QRectF& frame,
             const PictureBounds& bounds, const SceneTransformReadModel& transform);
    void Paint(QPainter& painter) const;
    [[nodiscard]] GizmoHandle Hit(QPointF point) const;
    [[nodiscard]] bool Hover(QPointF point);
    [[nodiscard]] bool Begin(QPointF point);
    [[nodiscard]] std::optional<SceneTransformReadModel> Drag(QPointF point, bool snap);
    void End();

private:
    [[nodiscard]] ViewportRay Ray(QPointF point) const;
    TransformGizmo gizmo_;
    ViewportCamera camera_;
    SelectionFrame frame_;
    SagaEngine::Math::Vec3 drawAt_{};
    SceneTransformReadModel start_;
    GizmoHitConfig config_;
    GizmoHandle hovered_ = GizmoHandle::None;
    QPointF offset_, press_;
    float side_ = 0;
};
} // namespace SagaEditor
