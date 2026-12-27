// SPDX-License-Identifier: MPL-2.0
#include "AssemblyGizmo.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SagaEditor
{
using SagaEngine::Math::Quat;

void AssemblyGizmo::SetMode(GizmoMode mode)
{
    if (Active()) return;
    hovered_ = GizmoHandle::None;
    gizmo_.SetMode(mode);
}

void AssemblyGizmo::Fit(const PictureView& view, const PicturePicking& picking, const QRectF& frame,
                        const PictureBounds& bounds, const SceneTransformReadModel& transform)
{
    const auto center = [&](int axis) { return float((bounds.low[axis] + bounds.high[axis]) / 2); };
    drawAt_ = {center(0), center(1), center(2)};
    if (Active()) return;
    side_ = 0;
    if (view.flatLayers || picking.scale <= 0 || frame.width() <= 0) return;

    // RenderPicture fits the projected bounds, which usually puts the
    // principal point off centre. Apply that shift to BOTH drawing and rays.
    side_ = float(frame.width());
    offset_ = frame.topLeft() + QPointF(picking.offsetX - 0.5, picking.offsetY - 0.5) * side_;
    camera_.orbitRadius = 0;
    camera_.pivot = {picking.eye[0], picking.eye[1], picking.eye[2]};
    camera_.yawRadians = view.yawDegrees * std::numbers::pi / 180.0;
    camera_.pitchRadians = -view.pitchDegrees * std::numbers::pi / 180.0;
    camera_.fovYRadians = 2.f * std::atan(0.5f / picking.scale);
    camera_.nearPlane = 0.0001f;

    frame_.pivot = drawAt_;
    // Scale is stored along each part's own axes. Translation and rotation
    // use the group's axes, like the position fields next to the preview.
    const auto& q = transform.rotation;
    frame_.axes = Mode() == GizmoMode::Scale
        ? Quat{float(q[0]), float(q[1]), float(q[2]), float(q[3])}.Normalized() : Quat::Identity();
    config_ = TransformGizmo::ConfigFor(camera_, frame_.pivot, side_);
    config_.axisLength = std::min(88.f, side_ * 0.22f) *
                         TransformGizmo::WorldUnitsPerPixel(camera_, frame_.pivot, side_);
    start_ = transform;
    hovered_ = GizmoHandle::None;
}

ViewportRay AssemblyGizmo::Ray(QPointF point) const
{
    const auto p = point - offset_;
    return frame_.ToLocal(ScreenToWorldRay(camera_, float(p.x()), float(p.y()), side_, side_));
}

GizmoHandle AssemblyGizmo::Hit(QPointF point) const
{
    return side_ > 0 ? gizmo_.HitTest(Ray(point), {}, config_) : GizmoHandle::None;
}

bool AssemblyGizmo::Hover(QPointF point)
{
    const auto before = hovered_;
    hovered_ = Hit(point);
    return before != hovered_;
}

void AssemblyGizmo::Paint(QPainter& painter) const
{
    if (side_ <= 0) return;
    const auto lines = gizmo_.Draw(camera_, drawAt_, config_, side_, side_,
                                  Active() ? gizmo_.ActiveHandle() : hovered_, frame_.axes);
    painter.save();
    painter.translate(offset_);
    painter.setRenderHint(QPainter::Antialiasing);
    for (const bool outline : {true, false})
        for (const auto& line : lines)
        {
            const auto c = line.colorRgba8;
            const auto color = outline ? QColor(15, 17, 24, 165) :
                QColor(c & 255, (c >> 8) & 255, (c >> 16) & 255, (c >> 24) & 255);
            painter.setPen(QPen(color, line.thickness + (outline ? 2 : 0), Qt::SolidLine, Qt::RoundCap));
            painter.drawLine(QPointF(line.from[0], line.from[1]), QPointF(line.to[0], line.to[1]));
        }
    painter.restore();
}

bool AssemblyGizmo::Begin(QPointF point)
{
    if (side_ <= 0 || Active()) return false;
    press_ = point;
    // The selection frame puts the pivot at zero. Keep the original
    // rotation for world turns and scale for incremental size changes.
    auto proxy = start_;
    proxy.position = {};
    return gizmo_.BeginDrag(Ray(point), {}, proxy, config_);
}

std::optional<SceneTransformReadModel> AssemblyGizmo::Drag(QPointF point, bool snap)
{
    if (!Active()) return {};
    if (point == press_) return start_;
    auto result = start_;
    if (gizmo_.ActiveHandle() == GizmoHandle::ScaleUniform)
    {
        // A press exactly at the pivot has zero radius. A signed screen
        // distance keeps uniform scaling usable there and preserves ratios.
        const auto delta = point - press_;
        double factor = std::exp2(std::clamp((delta.x() - delta.y()) / 120.0, -20.0, 20.0));
        if (snap) factor = std::max(0.1, std::round(factor * 10) / 10);
        const auto [small, large] = std::minmax_element(start_.scale.begin(), start_.scale.end());
        factor = std::clamp(factor, 0.001 / *small, 1000.0 / *large);
        for (auto& value : result.scale) value *= factor;
    }
    else
    {
        TransformGizmoSnap steps;
        steps.enabled = snap;
        steps.translateStep = 0.1f;
        steps.translationMode = GizmoTranslationSnap::DragIncrement;
        const auto value = gizmo_.UpdateDrag(Ray(point), steps, {});
        if (!value) return {};
        if (Mode() == GizmoMode::Translate)
        {
            for (int axis = 0; axis < 3; ++axis)
                result.position[axis] += value->position[axis];
        }
        else if (Mode() == GizmoMode::Rotate) result.rotation = value->rotation;
        else result.scale = value->scale;
    }
    for (auto& scale : result.scale) scale = std::clamp(scale, 0.001, 1000.0);
    return result;
}

void AssemblyGizmo::End()
{
    gizmo_.EndDrag();
    hovered_ = GizmoHandle::None;
}
} // namespace SagaEditor
