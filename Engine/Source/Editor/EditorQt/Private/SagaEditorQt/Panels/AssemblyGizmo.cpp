// SPDX-License-Identifier: MPL-2.0
#include "AssemblyGizmo.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include <QPainter>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace SagaEditor
{
using SagaEngine::Math::Quat;

AssemblyProjection::AssemblyProjection(const PictureView& view, const PicturePicking& picking,
                                       const QRectF& frame, std::optional<AxisSnap> axis)
{
    if (view.flatLayers || !(picking.scale > 0) || frame.width() <= 0) return;
    side = float(frame.width());
    // Kit fits projected extents. Its principal point can be off centre.
    offset = frame.topLeft() + QPointF(picking.offsetX - 0.5, picking.offsetY - 0.5) * side;
    camera.orbitRadius = 0;
    camera.pivot = {picking.eye[0], picking.eye[1], picking.eye[2]};
    camera.nearPlane = 0.0001f;
    if (axis)
    {
        camera.SnapToAxis(*axis);
        // Match PartPicture's exact basis at the two orbit poles.
        if (*axis == AxisSnap::Top) camera.pitchRadians = -std::numbers::pi / 2;
        if (*axis == AxisSnap::Bottom) camera.pitchRadians = std::numbers::pi / 2;
        camera.orthoHalfHeight = 0.5f / picking.scale;
    }
    else
    {
        camera.yawRadians = view.yawDegrees * std::numbers::pi / 180.0;
        camera.pitchRadians = -view.pitchDegrees * std::numbers::pi / 180.0;
        camera.fovYRadians = 2.f * std::atan(0.5f / picking.scale);
    }
}

std::optional<QPointF> AssemblyProjection::Project(Point world) const
{
    const auto p = WorldToScreen(camera, world, side, side);
    if (!p || !std::isfinite((*p)[0]) || !std::isfinite((*p)[1])) return {};
    return offset + QPointF((*p)[0], (*p)[1]);
}

double AssemblyProjection::GridStep(double pixelsPerUnit, double snap)
{
    if (!(pixelsPerUnit > 0) || !(snap > 0) || !std::isfinite(pixelsPerUnit) || !std::isfinite(snap)) return 0;
    const double multiple = std::max(1., 19. / (pixelsPerUnit * snap));
    const double base = std::pow(10., std::floor(std::log10(multiple)));
    const double mantissa = multiple / base;
    return snap * base * (mantissa <= 1 ? 1 : mantissa <= 2 ? 2 : mantissa <= 5 ? 5 : 10);
}

double AssemblyProjection::PaintGrid(QPainter& painter, const QRectF& pane, double snap, bool dark) const
{
    if (side <= 0) return 0;
    const auto center = pane.center() - offset;
    const auto ray = ScreenToWorldRay(camera, float(center.x()), float(center.y()), side, side);
    const bool ortho = camera.mode == ProjectionMode::Orthographic;
    const auto normal = ortho ? camera.GetForward() : Point::Up();
    const auto t = IntersectRayPlane(ray, {}, normal);
    if (!t || (!ortho && *t <= 0)) return 0;
    const auto anchor = ray.PointAt(*t);
    const auto depth = (anchor - camera.GetPosition()).Dot(camera.GetForward());
    const double pixels = ortho ? side / (2 * camera.orthoHalfHeight)
                                : side / (2 * depth * std::tan(camera.fovYRadians * 0.5));
    const auto step = GridStep(pixels, snap);
    if (!(step > 0) || !std::isfinite(step) || !anchor.IsFinite()) return 0;
    const int hidden = std::abs(normal.x) > 0.5f ? 0 : std::abs(normal.y) > 0.5f ? 1 : 2;
    const int count = std::clamp(int(std::ceil(side / (step * pixels))), 12, 80);
    const QColor axes[] = {QColor("#E15B58"), QColor("#65B965"), QColor("#508EEC")};
    painter.save();
    painter.setClipRect(pane);
    painter.setRenderHint(QPainter::Antialiasing);
    for (int pass = 1; pass <= 2; ++pass)
    {
        const int along = (hidden + pass) % 3, across = 3 - hidden - along;
        const double nearest = std::round(anchor[across] / step);
        for (int i = -count; i <= count; ++i)
        {
            const double index = nearest + i;
            Point a{}, b{};
            a[across] = b[across] = float(index * step);
            a[along] = float(anchor[along] - count * step);
            b[along] = float(anchor[along] + count * step);
            if (!ortho)
            {
                // Clip before projecting lines that cross the camera plane.
                const auto forward = camera.GetForward();
                const auto da = (a - camera.GetPosition()).Dot(forward);
                const auto db = (b - camera.GetPosition()).Dot(forward);
                const auto limit = std::max(0.001f, depth * 0.12f);
                if (da < limit && db < limit) continue;
                if (da < limit) a = a + (b - a) * ((limit - da) / (db - da));
                else if (db < limit) b = b + (a - b) * ((limit - db) / (da - db));
            }
            const auto start = Project(a), end = Project(b);
            if (!start || !end) continue;
            auto color = index == 0 ? axes[along] : dark ? QColor(Qt::white) : QColor(Qt::black);
            color.setAlpha(index == 0 ? 155 : std::fmod(index, 5) == 0 ? 52 : 23);
            painter.setPen(QPen(color, index == 0 ? 1.4 : 1.0));
            painter.drawLine(*start, *end);
        }
    }
    painter.restore();
    return step;
}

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

    const AssemblyProjection projection(view, picking, frame);
    if (!projection.Project(drawAt_)) return;
    side_ = projection.side;
    camera_ = projection.camera;
    offset_ = projection.offset;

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
