// SPDX-License-Identifier: MPL-2.0
#include "AssemblyDialog.h"
#include "CanvasWorkspace.h"

#include "AssemblyGizmo.h"
#include "FaceModel.h"
#include "SagaEditorQt/EditorIcons.h"
#include <QToolButton>
#include <QShortcut>
#include "DrawingDialog.h"
#include "DrawingPreview.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/Viewport/CameraController.h"

#include <QElapsedTimer>
#include <QGuiApplication>
#include <QTimer>

#include <QtConcurrent/QtConcurrentRun>
#include <QButtonGroup>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineF>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStackedLayout>
#include <QTransform>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace SagaEditor
{
namespace
{
// The camera and transform controls must fit beside a restored inspector
// even on a small monitor. Keep each label readable and wrap whole buttons.
class ButtonRow final : public QLayout
{
public:
    ButtonRow() { setSpacing(4); setContentsMargins(0,0,0,0); }
    ~ButtonRow() override { while (!items_.isEmpty()) delete items_.takeLast(); }
    void addItem(QLayoutItem* item) override { items_.append(item); invalidate(); }
    int count() const override { return int(items_.size()); }
    QLayoutItem* itemAt(int i) const override { return items_.value(i); }
    QLayoutItem* takeAt(int i) override
    {
        if (i < 0 || i >= count()) return nullptr;
        auto* item = items_.takeAt(i);
        invalidate();
        return item;
    }
    QSize minimumSize() const override
    {
        QSize minimum(0,0);
        for (auto* item : items_) minimum = minimum.expandedTo(item->minimumSize());
        return minimum;
    }
    QSize sizeHint() const override { return minimumSize(); }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override { return rows({0,0,w,0},false); }
    void setGeometry(const QRect& r) override { QLayout::setGeometry(r); rows(r,true); }

private:
    QList<QLayoutItem*> items_;
    int rows(const QRect& r, bool apply) const
    {
        int x = 0, y = 0, line = 0;
        for (auto* item : items_)
        {
            if (item->isEmpty()) continue;
            const auto size = item->sizeHint();
            if (x && x + size.width() > r.width())
            {
                x = 0;
                y += line + spacing();
                line = 0;
            }
            if (apply) item->setGeometry(QRect(r.topLeft()+QPoint(x,y),size));
            line = std::max(line,size.height());
            x += size.width() + spacing();
        }
        return y + line;
    }
};

QPointF ProjectPoint(QPointF point, const PicturePicking& camera, const QRectF& frame)
{
    const auto unit = frame.width() * camera.scale;
    return frame.topLeft() + QPointF(frame.width() * camera.offsetX + (point.x() - camera.eye[0]) * unit,
                                     frame.height() * camera.offsetY - (point.y() - camera.eye[1]) * unit);
}

LayerHandles MakeBox(LayerHandles out, QPointF center, QPointF right, QPointF up,
                     const QRectF& frame, bool individual)
{
    using Kind = LayerHandles::Kind;
    const auto length = [](QPointF v) { return std::hypot(v.x(), v.y()); };
    out.corners = {center - right + up, center + right + up,
                   center + right - up, center - right - up};
    for (const auto& corner : out.corners)
        if (length(corner - out.pivot) >= 10) out.grips.push_back({Kind::Corner, corner});
    const auto sides = [&](QPointF axis, Kind kind)
    {
        for (const auto& mid : {center - axis, center + axis})
        {
            // A handle on the pivot axis has zero leverage. Leave the
            // opposite one available instead of dividing by a tiny number.
            if (std::abs(QPointF::dotProduct(mid - out.pivot, axis)) >= 8 * length(axis))
                out.grips.push_back({kind, mid});
        }
    };
    if (individual)
    {
        sides(right, Kind::Width);
        sides(up, Kind::Height);
    }
    const auto box = frame.adjusted(-24, -24, 24, 24);
    for (const auto& axis : {up, right, -up, -right})
    {
        const auto turn = center + axis + axis * (24 / length(axis));
        if (!box.contains(turn) || length(turn - out.pivot) < 18) continue;
        out.stem = center + axis;
        out.grips.push_back({Kind::Turn, turn});
        break;
    }
    return out;
}

} // namespace

std::optional<LayerHandles> LayerHandles::Project(const PictureObject& object, const PicturePicking& camera,
                                                   const QRectF& frame)
{
    if (camera.scale <= 0 || frame.isEmpty()) return {};
    // Measure before rotation. A world-aligned box would stretch the wrong
    // axis on a turned part and would change shape throughout a rotation.
    const auto bounds = MeasurePicture(PictureObject{object.mesh});
    if (!bounds) return {};
    LayerHandles out;
    const auto& m = object.world;
    out.pixelsPerUnit = frame.width() * camera.scale;
    out.pivot = ProjectPoint({m[12], m[13]}, camera, frame);
    const auto dx = QPointF(m[0], -m[1]) * out.pixelsPerUnit;
    const auto dy = QPointF(m[4], -m[5]) * out.pixelsPerUnit;
    const auto length = [](QPointF v) { return std::hypot(v.x(), v.y()); };
    const double sx = length(dx), sy = length(dy);
    if (sx <= 0 || sy <= 0) return {};
    const auto& lo = bounds->low;
    const auto& hi = bounds->high;
    const auto center = out.pivot + dx * ((lo[0] + hi[0]) / 2) + dy * ((lo[1] + hi[1]) / 2);
    // A very thin layer still needs a usable box and a target for moving it.
    const auto right = dx * std::max((hi[0] - lo[0]) / 2, 12.0 / sx);
    const auto up = dy * std::max((hi[1] - lo[1]) / 2, 12.0 / sy);
    return MakeBox(out, center, right, up, frame, true);
}

std::optional<LayerHandles> LayerHandles::Group(const QRectF& bounds, const PicturePicking& camera,
                                                 const QRectF& frame, double degrees)
{
    if (camera.scale <= 0 || frame.isEmpty() || bounds.isEmpty()) return {};
    LayerHandles out;
    out.pixelsPerUnit = frame.width() * camera.scale;
    out.pivot = ProjectPoint(bounds.center(), camera, frame);
    QTransform rotate;
    rotate.rotate(-degrees);
    const auto right = rotate.map(QPointF(std::max(12.0, bounds.width() * out.pixelsPerUnit / 2), 0));
    const auto up = rotate.map(QPointF(0, -std::max(12.0, bounds.height() * out.pixelsPerUnit / 2)));
    // Non-uniform group scaling would shear rotated drawings.
    return MakeBox(out, out.pivot, right, up, frame, false);
}

LayerHandles::Grip LayerHandles::Hit(QPointF pixel) const
{
    Grip hit;
    double nearest = 9;
    for (const auto& grip : grips)
    {
        const auto distance = QLineF(grip.point, pixel).length();
        if (distance <= nearest) { hit = grip; nearest = distance; }
    }
    return hit;
}

SceneTransformReadModel LayerHandles::Drag(const SceneTransformReadModel& start, Grip grip,
                                           QPointF press, QPointF cursor, bool snap) const
{
    auto result = start;
    const auto delta = cursor - press;
    if (delta.isNull() || grip.kind == Kind::None || pixelsPerUnit <= 0) return result;
    if (grip.kind == Kind::Move)
    {
        const auto limit = [snap](double v)
        {
            return std::clamp(snap ? std::round(v * 10) / 10 : v, -1e5, 1e5);
        };
        result.position[0] = limit(start.position[0] + delta.x() / pixelsPerUnit);
        result.position[1] = limit(start.position[1] - delta.y() / pixelsPerUnit);
        return result;
    }

    // Use displacement from the press, so grabbing the edge of a handle
    // never introduces a jump. The pivot stays fixed in group coordinates.
    const auto arm = grip.point - pivot;
    if (grip.kind == Kind::Turn)
    {
        const auto next = arm + delta;
        if (QPointF::dotProduct(next, next) < 4) return result;
        const double radians = std::atan2(arm.y()*next.x() - arm.x()*next.y(), QPointF::dotProduct(arm, next));
        auto angles = RotationToEulerDegrees(start.rotation);
        angles[2] += radians * 180 / std::numbers::pi;
        if (snap) angles[2] = std::round(angles[2] / 15) * 15;
        angles[2] = std::remainder(angles[2], 360.0);
        result.rotation = EulerDegreesToRotation(angles);
        return result;
    }

    const auto axis = grip.kind == Kind::Width ? corners[1] - corners[0] :
                      grip.kind == Kind::Height ? corners[0] - corners[3] : arm;
    const double span = QPointF::dotProduct(arm, axis);
    if (std::abs(span) < 1e-8) return result;
    double ratio = 1 + QPointF::dotProduct(delta, axis) / span;
    const int first = grip.kind == Kind::Height ? 1 : 0;
    const int last = grip.kind == Kind::Width ? 0 : 1;
    // Clamp a shared factor, so a corner drag preserves the original
    // proportions even when one dimension reaches an editor limit.
    for (int i = first; i <= last; ++i)
    {
        if (start.scale[i] < 0.001 || start.scale[i] > 1000) return start;
        ratio = std::clamp(ratio, 0.001 / start.scale[i], 1000.0 / start.scale[i]);
    }
    for (int i = first; i <= last; ++i)
        result.scale[i] = std::clamp(start.scale[i] * ratio, 0.001, 1000.0);
    return result;
}

void LayerMotion::Snap(const QRectF& bounds, const std::vector<QRectF>& others, double pixelsPerUnit)
{
    guides = {};
    if (bounds.isEmpty() || pixelsPerUnit <= 0 || delta.isNull()) return;
    const auto moved = bounds.translated(delta);
    for (int axis = 0; axis < 2; ++axis)
    {
        const auto marks = [axis](const QRectF& r) -> std::array<double, 3>
        {
            if (axis == 0) return {r.center().x(), r.left(), r.right()};
            return {r.center().y(), r.top(), r.bottom()};
        };
        double best = 6.0 / pixelsPerUnit, correction = 0;
        for (const auto& other : others)
            for (const double source : marks(moved))
                for (const double target : marks(other))
                {
                    const double gap = target - source;
                    if (std::abs(gap) >= best) continue;
                    best = std::abs(gap);
                    correction = gap;
                    guides[axis] = target;
                }
        (axis == 0 ? delta.rx() : delta.ry()) += correction;
    }
}

bool LayerMotion::Apply(std::vector<AssemblyPart>& parts, const std::set<int>& rows, QPointF center)
{
    if (rows.empty() || *rows.begin() < 0 || *rows.rbegin() >= int(parts.size()) ||
        !std::isfinite(factor) || !std::isfinite(degrees) ||
        !std::isfinite(delta.x()) || !std::isfinite(delta.y())) return false;
    // Clamp the whole selection once. Independent clamps would change the
    // spacing between parts or distort them at the edge of the editor.
    for (int row : rows)
        for (int axis = 0; axis < 2; ++axis)
        {
            const auto scale = parts[row].transform.scale[axis];
            if (!(scale >= 0.001 && scale <= 1000)) return false;
            factor = std::clamp(factor, 0.001 / scale, 1000.0 / scale);
        }
    QTransform transform;
    transform.rotate(degrees);
    transform.scale(factor, factor);
    std::vector<QPointF> positions;
    positions.reserve(rows.size());
    QPointF lower(-2e5, -2e5), upper(2e5, 2e5);
    for (int row : rows)
    {
        const auto& p = parts[row].transform.position;
        QPointF point(p[0], p[1]);
        if (degrees != 0 || factor != 1) point = center + transform.map(point - center);
        if (std::abs(point.x()) > 1e5 || std::abs(point.y()) > 1e5) return false;
        positions.push_back(point);
        lower.setX(std::max(lower.x(), -1e5 - point.x()));
        lower.setY(std::max(lower.y(), -1e5 - point.y()));
        upper.setX(std::min(upper.x(), 1e5 - point.x()));
        upper.setY(std::min(upper.y(), 1e5 - point.y()));
    }
    const QPointF limited(std::clamp(delta.x(), lower.x(), upper.x()),
                          std::clamp(delta.y(), lower.y(), upper.y()));
    if (limited.x() != delta.x()) guides[0].reset();
    if (limited.y() != delta.y()) guides[1].reset();
    delta = limited;
    std::size_t index = 0;
    for (int row : rows)
    {
        auto& t = parts[row].transform;
        const auto position = positions[index++] + delta;
        t.position[0] = position.x();
        t.position[1] = position.y();
        if (factor != 1)
            for (int axis = 0; axis < 2; ++axis)
                t.scale[axis] = std::clamp(t.scale[axis] * factor, 0.001, 1000.0);
        if (degrees != 0)
        {
            auto angles = RotationToEulerDegrees(t.rotation);
            angles[2] = std::remainder(angles[2] + degrees, 360.0);
            t.rotation = EulerDegreesToRotation(angles);
        }
    }
    return true;
}

namespace
{
QString Text(const std::string& text) { return QString::fromStdString(text); }

std::string Title(const std::string& id) { return id.starts_with("drawing.") ? id.substr(8) : id; }

struct ShapeTool
{
    FaceModel::Primitive kind;
    const char* label;
    const char* source;
    Canvas::Symbol icon;
};

constexpr std::array ShapeTools{
    ShapeTool{FaceModel::Primitive::Cube, "Cube", "drawing.box", Canvas::Symbol::Cube},
    ShapeTool{FaceModel::Primitive::Sphere, "Sphere", "drawing.sphere", Canvas::Symbol::Sphere},
    ShapeTool{FaceModel::Primitive::Cylinder, "Cylinder", "drawing.cylinder", Canvas::Symbol::Cylinder}
};

class AssemblyPreview final : public QWidget
{
public:
    explicit AssemblyPreview(QWidget* parent) : QWidget(parent), movement_(this)
    {
        setObjectName("AssemblyPreview");
        setAccessibleName("Assembly preview");
        movement_.setObjectName("CanvasFlyTimer");
        movement_.setTimerType(Qt::PreciseTimer);
        movement_.setInterval(16);
        connect(&movement_, &QTimer::timeout, this, [this]
        {
            if (!hasFocus() || !isVisible() || !isActiveWindow()) { StopMotion(); return; }
            AdvanceMotion();
        });
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
        setMinimumSize(300, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    struct LayerGesture
    {
        LayerHandles frame;
        LayerHandles::Grip grip;
        QPointF press;
    };
    std::function<void(const LayerGesture&, QPointF, Qt::KeyboardModifiers)> dragLayer;
    std::function<void(int, bool)> pick;
    std::function<void()> selectAll;
    std::function<void()> drop;
    std::set<int> selectedRows;
    QRectF selectionBox;
    LayerMotion motion;
    std::function<void(bool)> finishDrag;
    std::function<void(const SceneTransformReadModel&)> dragPart;
    std::function<void(int)> chooseTool;
    std::optional<SceneTransformReadModel> target;
    std::function<void(std::array<double, 3>, bool, bool)> movePart;
    QString hint;
    bool building = false;

    void Tool(std::optional<GizmoMode> mode)
    {
        if (pressed_ || view_.flatLayers) return;
        showGizmo_ = mode.has_value();
        if (mode) gizmo_.SetMode(*mode);
        Invalidate();
    }

    void Show(std::vector<PictureObject> objects, int current)
    {
        if (objects.size() != objects_.size()) ResetFraming();
        objects_ = std::move(objects);
        current_ = current;
        if (!pressed_) setCursor(view_.flatLayers && objects_.empty() ? Qt::ArrowCursor : Qt::OpenHandCursor);
        Invalidate();
    }

    void Layers()
    {
        view_.flatLayers = true;
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
        setAccessibleName("Layer preview");
        view_.yawDegrees = view_.pitchDegrees = 0;
        view_.shadow = false;
        Invalidate();
    }

    bool CancelDrag()
    {
        if (gesture_) { EndLayerDrag(true); return true; }
        if (looking_ || movement_.isActive()) { StopMotion(); return true; }
        if (!pressed_) return false;
        if (panning_)
        {
            framing_.panX = panStart_.x();
            framing_.panY = panStart_.y();
            if (startedFit_) ResetFraming();
            panning_ = false;
        }
        EndPartDrag(true);
        return true;
    }

    bool Orthographic() const { return framing_.axis.has_value(); }

    void Camera(std::optional<AxisSnap> axis)
    {
        if (pressed_ || view_.flatLayers) return;
        StopMotion();
        framing_.axis = axis;
        framing_.eye.reset();
        framing_.perspectiveScale = 0;
        view_.shadow = !axis;
        if (!axis)
        {
            view_.yawDegrees = 28;
            view_.pitchDegrees = 16;
        }
        // Keep the focused objects across views, but discard screen offsets
        // that only made sense for the previous direction.
        framing_.panX = framing_.panY = 0;
        framing_.zoom = 1;
        setFocus(Qt::OtherFocusReason);
        Invalidate();
    }

    void Fit(bool selection)
    {
        if (pressed_ || view_.flatLayers || (selection && selectedRows.empty())) return;
        ResetFraming();
        if (objects_.empty() && !framing_.axis)
        {
            view_.yawDegrees = 28;
            view_.pitchDegrees = 16;
        }
        if (selection)
            for (int i : selectedRows)
                if (i >= 0 && i < int(objects_.size())) framing_.fit.push_back(objects_[i]);
        setFocus(Qt::OtherFocusReason);
        Invalidate();
    }

private:
    PictureFraming framing_;
    QPointF panStart_;
    bool panning_ = false, startedFit_ = false;

    QTimer movement_;
    QElapsedTimer elapsed_;
    std::set<int> keys_;
    ViewportCamera flight_;
    bool looking_ = false;

    double FrameZoom() const
    {
        const auto ratio = double(std::min(width(), height())) / Frame().width();
        return framing_.zoom * ratio * (building ? 0.72 : 1.0);
    }

    void EmptyCamera()
    {
        picking_.offsetX = float(0.5 + framing_.panX);
        picking_.offsetY = float(0.5 + framing_.panY);
        if (framing_.perspectiveScale > 0 && framing_.eye)
        {
            picking_.eye = *framing_.eye;
            picking_.scale = float(framing_.perspectiveScale * FrameZoom());
            return;
        }
        const auto scale = framing_.zoom * std::min(width(), height()) / Frame().width();
        picking_.scale = float(scale * (framing_.axis ? 0.1 : 1.2));
        const AssemblyProjection empty(view_, picking_, Frame(), framing_.axis);
        const auto eye = empty.camera.GetForward() * -12.f;
        picking_.eye = {eye.x, eye.y, eye.z};
    }

    // Start from the exact fitted view, including off-centre pan and zoom.
    // Once the eye moves the renderer must not fit the objects again.
    bool BeginFlight()
    {
        if (view_.flatLayers || framing_.axis) return false;
        if (framing_.perspectiveScale > 0) return true;
        if (objects_.empty()) EmptyCamera();
        else if (image_.isNull()) Render();
        if (!(picking_.scale > 0) || !(FrameZoom() > 0)) return false;
        flight_ = AssemblyProjection(view_, picking_, Frame()).camera;
        const auto eye = flight_.GetPosition();
        const auto forward = flight_.GetForward();
        flight_.orbitRadius = 12.f;
        if (!objects_.empty())
        {
            const auto index = current_ >= 0 && current_ < int(objects_.size()) ? current_ : 0;
            if (const auto bounds = MeasurePicture(objects_[index]))
            {
                ViewportCamera::Vec3 center;
                for (int i = 0; i < 3; ++i) center[i] = float((bounds->low[i] + bounds->high[i]) / 2);
                flight_.orbitRadius = std::clamp((center - eye).Dot(forward),
                                                  flight_.minOrbitRadius, flight_.maxOrbitRadius);
            }
        }
        flight_.pivot = eye + forward * flight_.orbitRadius;
        framing_.eye = picking_.eye;
        framing_.perspectiveScale = picking_.scale / FrameZoom();
        framing_.panX = picking_.offsetX - 0.5;
        framing_.panY = picking_.offsetY - 0.5;
        return true;
    }

    void Navigate(const ViewportInputState& input)
    {
        CameraController controller(&flight_);
        auto config = controller.GetConfig();
        config.flyBaseSpeed = 4.f;
        controller.SetConfig(config);
        (void)controller.Tick(input);
        const auto eye = flight_.GetPosition();
        framing_.eye = std::array<float, 3>{eye.x, eye.y, eye.z};
        view_.yawDegrees = float(flight_.yawRadians * 180 / std::numbers::pi);
        view_.pitchDegrees = float(-flight_.pitchRadians * 180 / std::numbers::pi);
        Invalidate();
    }

    static FlyDirection Direction(int key)
    {
        switch (key)
        {
            case Qt::Key_W: return FlyDirection::Forward;
            case Qt::Key_S: return FlyDirection::Backward;
            case Qt::Key_A: return FlyDirection::Left;
            case Qt::Key_D: return FlyDirection::Right;
            default: return FlyDirection::None;
        }
    }

    void AdvanceMotion()
    {
        ViewportInputState input;
        input.deltaSeconds = std::min(0.075f, float(elapsed_.nsecsElapsed() * 1.e-9));
        elapsed_.restart();
        for (int key : keys_) input.flyMask |= Direction(key);
        if (QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier))
            input.modifiers = KeyModifiers::Shift;
        Navigate(input);
    }

    void StopMotion()
    {
        if (!looking_ && !movement_.isActive()) return;
        movement_.stop();
        keys_.clear();
        if (looking_)
        {
            looking_ = pressed_ = false;
            setCursor(Qt::OpenHandCursor);
        }
        Invalidate();
    }

    void ResetFraming()
    {
        StopMotion();
        const auto axis = framing_.axis;
        framing_ = {};
        framing_.axis = axis;
    }

    void Pan(QPoint point)
    {
        const auto offset = QPointF(point - press_) / Frame().width();
        framing_.panX = panStart_.x() + offset.x();
        framing_.panY = panStart_.y() + offset.y();
        Invalidate();
    }

    AssemblyGizmo gizmo_;
    bool showGizmo_ = false;
    bool HasHandles() const
    {
        return !view_.flatLayers && !framing_.axis && showGizmo_ && target && !image_.isNull() &&
               current_ >= 0 && current_ < int(objects_.size());
    }

    void EndPartDrag(bool discard)
    {
        const bool editing = gizmo_.Active() || picking_.holdFrame;
        gizmo_.End();
        pressed_ = orbit_ = picking_.holdFrame = false;
        setCursor(Qt::OpenHandCursor);
        if (editing && finishDrag) finishDrag(discard);
        Invalidate();
    }

    void UpdatePart(QMouseEvent* e)
    {
        const bool snap = e->modifiers().testFlag(Qt::ShiftModifier);
        if (gizmo_.Active())
        {
            picking_.holdFrame = true;
            if (const auto next = gizmo_.Drag(e->position(), snap)) dragPart(*next);
        }
        else if (framing_.axis && hit_.object >= 0 && movePart)
        {
            const bool first = !picking_.holdFrame;
            picking_.holdFrame = true;
            const auto delta = e->pos() - press_;
            const double units = hit_.unitsPerFrame / Frame().width();
            movePart(framing_.PlaneDelta(delta.x() * units, -delta.y() * units), first, snap);
        }
    }

    PictureView view_{360, 28, 16, true};
    std::vector<PictureObject> objects_;
    PicturePicking picking_;
    PicturePicking::Hit hit_;
    std::optional<LayerHandles> handles_;
    std::optional<LayerGesture> gesture_;
    int current_ = -1;
    QImage image_;
    QPoint press_, last_;
    bool pressed_ = false, orbit_ = false;

    void Invalidate()
    {
        image_ = {};
        handles_.reset();
        picking_.hits.clear();
        update();
    }

    QRect Frame() const
    {
        // Render through the full pane. A square inscribed in a wide window
        // would cut off zoomed models while their handles remained visible.
        const int side = view_.flatLayers ? std::max(1, std::min(width(), height()) - 64)
                                          : std::max(width(), height());
        return {(width() - side) / 2, (height() - side) / 2, side, side};
    }

    std::optional<LayerHandles> SelectionHandles() const
    {
        if (!view_.flatLayers || current_ < 0 || current_ >= int(objects_.size())) return {};
        if (selectedRows.size() > 1)
            return LayerHandles::Group(selectionBox, picking_, Frame(), motion.degrees);
        return LayerHandles::Project(objects_[current_], picking_, Frame());
    }

    void Render()
    {
        const int side = Frame().width();
        const int limit = view_.flatLayers ? 448 : building && objects_.size() <= 8 ? 896 : 576;
        // Without a fixed camera, releasing a move handle recenters a single
        // part and makes the move look like it was undone. Fit on insertion
        // and keep that frame until the user asks for a new one.
        if (building && framing_.fit.empty() && framing_.perspectiveScale == 0) framing_.fit = objects_;
        const bool moving = orbit_ || panning_ || looking_ || movement_.isActive() || picking_.holdFrame;
        view_.size = moving ? (view_.flatLayers ? 168 : 224) : std::min(limit, side);
        auto camera = framing_;
        if (!view_.flatLayers) camera.zoom = FrameZoom();
        const auto picture = RenderPicture(objects_, view_, &picking_, camera);
        if (picture.rgba8.empty()) return;
        if (!framing_.fit.empty() && framing_.perspectiveScale == 0) framing_.eye = picking_.eye;
        const int n = view_.size;
        image_ = QImage(picture.rgba8.data(), n, n, QImage::Format_RGBA8888).copy();
        if (current_ < 0 || current_ >= int(objects_.size())) return;
        handles_ = SelectionHandles();
        if (HasHandles())
        {
            // A multi-part target already sits at the common pivot. During
            // a turn the enclosing box may shift, but the pivot stays fixed.
            if (selectedRows.size() > 1)
                gizmo_.Fit(view_, picking_, Frame(), {target->position, target->position}, *target);
            else if (const auto box = MeasurePicture(objects_[current_]))
                gizmo_.Fit(view_, picking_, Frame(), *box, *target);
        }
        // Outline the visible silhouette. Leave the material and texture intact.
        const auto color = palette().base().color().lightness() < 128 ? QColor("#79C8FF") : QColor("#155CBE");
        std::array<bool, DrawingAssembly::MaxParts> marked{};
        for (int row : selectedRows)
            if (row >= 0 && row < int(marked.size())) marked[row] = true;
        const auto selected = [&](int i)
        {
            const int row = picking_.hits[i].object;
            return row == current_ || (row >= 0 && row < int(marked.size()) && marked[row]);
        };
        for (int y = 1; y < n - 1; ++y)
            for (int x = 1; x < n - 1; ++x)
            {
                const int i = y * n + x;
                if (!selected(i) && (selected(i - 1) || selected(i + 1) || selected(i - n) || selected(i + n)))
                    image_.setPixelColor(x, y, color);
            }
    }

    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), palette().base());
        if (view_.flatLayers)
        {
            auto dot = palette().text().color();
            dot.setAlpha(32);
            painter.setPen(dot);
            for (int y = height() / 2 % 20; y < height(); y += 20)
                for (int x = width() / 2 % 20; x < width(); x += 20)
                    painter.drawPoint(x, y);
        }
        if (!objects_.empty() && image_.isNull()) Render();
        if (!view_.flatLayers)
        {
            // The empty floor has an orbit target but no fake pickable mesh.
            if (objects_.empty()) EmptyCamera();
            const AssemblyProjection grid(view_, picking_, Frame(), framing_.axis);
            grid.PaintGrid(painter, rect(), 0.1, palette().base().color().lightness() < 128);
        }
        if (objects_.empty())
        {
            painter.setPen(palette().text().color());
            painter.drawText(rect().adjusted(24, 24, -24, -24), Qt::AlignHCenter |
                             (view_.flatLayers ? Qt::AlignVCenter : Qt::AlignTop) | Qt::TextWordWrap, hint);
            return;
        }
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto frame = Frame();
        painter.drawImage(frame, image_);
        if (HasHandles() && !orbit_ && !panning_ && !looking_ && !movement_.isActive()) gizmo_.Paint(painter);
        if (!handles_) return;
        const auto& box = *handles_;
        painter.setPen(QPen(QColor(222, 69, 158), 1.5, Qt::DashLine));
        if (motion.guides[0])
        {
            const auto x = ProjectPoint({*motion.guides[0], 0}, picking_, frame).x();
            painter.drawLine(QPointF(x, 0), QPointF(x, height()));
        }
        if (motion.guides[1])
        {
            const auto y = ProjectPoint({0, *motion.guides[1]}, picking_, frame).y();
            painter.drawLine(QPointF(0, y), QPointF(width(), y));
        }
        const QColor blue(26, 108, 219);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setBrush(Qt::NoBrush);
        for (const auto& pen : {QPen(QColor(255, 255, 255, 195), 3), QPen(blue, 1)})
        {
            painter.setPen(pen);
            painter.drawPolygon(box.corners.data(), int(box.corners.size()));
            for (const auto& grip : box.grips)
                if (grip.kind == LayerHandles::Kind::Turn) painter.drawLine(box.stem, grip.point);
        }
        for (const auto& grip : box.grips)
        {
            const bool turn = grip.kind == LayerHandles::Kind::Turn;
            painter.setPen(QPen(turn ? QColor(Qt::white) : blue, 1.5));
            painter.setBrush(turn ? blue : QColor(Qt::white));
            if (turn) painter.drawEllipse(grip.point, 6, 6);
            else painter.drawRect(QRectF(grip.point - QPointF(4, 4), QSizeF(8, 8)));
        }
        const auto anchor = box.pivot;
        if (!QRectF(rect()).contains(anchor)) return;
        painter.setBrush(Qt::NoBrush);
        for (const auto& pen : {QPen(QColor(32, 29, 24), 4), QPen(QColor(255, 197, 66), 2)})
        {
            painter.setPen(pen);
            painter.drawEllipse(anchor, 5, 5);
            painter.drawLine(anchor - QPointF(8, 0), anchor + QPointF(8, 0));
            painter.drawLine(anchor - QPointF(0, 8), anchor + QPointF(0, 8));
        }
    }

    void EndLayerDrag(bool cancel)
    {
        gesture_.reset();
        pressed_ = picking_.holdFrame = false;
        setCursor(Qt::OpenHandCursor);
        finishDrag(cancel);
        Invalidate();
    }

    void Hover(QPointF at)
    {
        if (!handles_) return;
        const auto grip = handles_->Hit(at);
        if (grip.kind == LayerHandles::Kind::Turn) { setCursor(Qt::CrossCursor); return; }
        if (grip.kind == LayerHandles::Kind::None) { setCursor(Qt::OpenHandCursor); return; }
        const auto d = grip.point - (handles_->corners[0] + handles_->corners[2]) / 2;
        const auto sector = qRound(std::atan2(d.y(), d.x()) * 4 / std::numbers::pi);
        constexpr Qt::CursorShape cursors[] = {Qt::SizeHorCursor, Qt::SizeFDiagCursor,
                                                Qt::SizeVerCursor, Qt::SizeBDiagCursor};
        setCursor(cursors[(sector + 4) % 4]);
    }

    void wheelEvent(QWheelEvent* e) override
    {
        if (view_.flatLayers) { QWidget::wheelEvent(e); return; }
        e->accept();
        if (pressed_) return;
        const auto frame = Frame();
        const auto cursor = (e->position() - frame.topLeft()) / frame.width();
        const double steps = e->pixelDelta().y() ? e->pixelDelta().y() / 80.0 : e->angleDelta().y() / 120.0;
        if (steps == 0) return;
        if (framing_.fit.empty()) framing_.fit = objects_;
        framing_.ZoomAt(std::exp2(std::clamp(steps, -12.0, 12.0) / 4), cursor.x(), cursor.y());
        setFocus(Qt::MouseFocusReason);
        Invalidate();
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (pressed_ || (objects_.empty() && view_.flatLayers)) return;
        if (e->button() == Qt::RightButton && BeginFlight())
        {
            setFocus(Qt::MouseFocusReason);
            looking_ = pressed_ = true;
            last_ = e->pos();
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        StopMotion();
        if (!view_.flatLayers && e->button() == Qt::MiddleButton)
        {
            pressed_ = panning_ = true;
            press_ = e->pos();
            panStart_ = {framing_.panX, framing_.panY};
            startedFit_ = framing_.fit.empty() && framing_.perspectiveScale == 0;
            if (startedFit_) framing_.fit = objects_;
            setCursor(Qt::ClosedHandCursor);
            return;
        }
        if (e->button() != Qt::LeftButton) return;
        if (image_.isNull() && !objects_.empty()) Render();
        press_ = last_ = e->pos();
        hit_ = {};
        const bool toggle = e->modifiers().testFlag(Qt::ControlModifier);
        if (!toggle && HasHandles() && dragPart && gizmo_.Begin(e->position()))
        {
            pressed_ = true;
            picking_.holdFrame = true;
            setCursor(Qt::ClosedHandCursor);
            dragPart(*target);
            return;
        }
        const auto frame = Frame();
        auto grip = handles_ && !toggle ? handles_->Hit(e->position()) : LayerHandles::Grip{};
        if (grip.kind == LayerHandles::Kind::None && frame.contains(press_) && !picking_.hits.empty())
        {
            const auto p = press_ - frame.topLeft();
            hit_ = picking_.hits[(p.y() * view_.size / frame.height()) * view_.size +
                                 p.x() * view_.size / frame.width()];
        }
        if (toggle && pick) { pick(hit_.object, true); return; }
        if (view_.flatLayers)
        {
            if (!dragLayer || !finishDrag || !pick) return;
            if (grip.kind == LayerHandles::Kind::None)
            {
                // Keep a selection together when dragging any visible member.
                if (!selectedRows.contains(hit_.object)) pick(hit_.object, false);
                if (hit_.object < 0 || !selectedRows.contains(hit_.object)) return;
                grip = {LayerHandles::Kind::Move, e->position()};
                handles_ = SelectionHandles();
            }
            if (!handles_) return;
            gesture_ = LayerGesture{*handles_, grip, e->position()};
            pressed_ = true;
            dragLayer(*gesture_, gesture_->press, e->modifiers());
        }
        else
        {
            if (framing_.axis && hit_.object >= 0 && !selectedRows.contains(hit_.object) && pick)
                pick(hit_.object, false);
            pressed_ = true;
        }
        setCursor(Qt::ClosedHandCursor);
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!pressed_)
        {
            if (view_.flatLayers) Hover(e->position());
            else if (HasHandles() && gizmo_.Hover(e->position()))
            {
                setCursor(gizmo_.Hit(e->position()) == GizmoHandle::None ? Qt::OpenHandCursor : Qt::SizeAllCursor);
                update();
            }
            return;
        }
        if (looking_)
        {
            TurnCamera(e->pos(), MouseButton::Right);
            return;
        }
        if (panning_) { Pan(e->pos()); return; }
        if (!orbit_ && !picking_.holdFrame && (e->pos() - press_).manhattanLength() < 4) return;
        if (gesture_)
        {
            picking_.holdFrame = true;
            dragLayer(*gesture_, e->position(), e->modifiers());
            return;
        }
        if (framing_.axis || gizmo_.Active())
        {
            UpdatePart(e);
            return;
        }
        orbit_ = true;
        if (framing_.perspectiveScale > 0)
        {
            TurnCamera(e->pos(), MouseButton::Left);
            return;
        }
        framing_.eye.reset();
        const auto d = e->pos() - last_;
        last_ = e->pos();
        view_.yawDegrees -= d.x() * 0.6f;
        view_.pitchDegrees = std::clamp(view_.pitchDegrees + d.y() * 0.6f, -85.f, 85.f);
        Invalidate();
    }

    void TurnCamera(QPoint at, MouseButton button)
    {
        const auto d = at - last_;
        if (d.isNull()) return;
        last_ = at;
        ViewportInputState input;
        input.buttons = button;
        input.mouseDeltaX = float(d.x());
        input.mouseDeltaY = float(d.y());
        Navigate(input);
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (looking_)
        {
            if (e->button() != Qt::RightButton) return;
            TurnCamera(e->pos(), MouseButton::Right);
            looking_ = pressed_ = false;
            setCursor(Qt::OpenHandCursor);
            Invalidate();
            return;
        }
        if (panning_)
        {
            if (e->button() != Qt::MiddleButton) return;
            Pan(e->pos());
            panning_ = pressed_ = false;
            setCursor(Qt::OpenHandCursor);
            return;
        }
        if (!pressed_ || e->button() != Qt::LeftButton) return;
        if (gesture_)
        {
            if (picking_.holdFrame || (e->pos() - press_).manhattanLength() >= 4)
                dragLayer(*gesture_, e->position(), e->modifiers());
            EndLayerDrag(false);
            return;
        }
        if (gizmo_.Active() || (framing_.axis && (picking_.holdFrame || (e->pos() - press_).manhattanLength() >= 4)))
            UpdatePart(e);
        const bool select = !orbit_ && !gizmo_.Active() && !picking_.holdFrame && hit_.object >= 0;
        EndPartDrag(false);
        if (select && pick && (selectedRows.size() != 1 || current_ != hit_.object))
            pick(hit_.object, false);
    }

    void resizeEvent(QResizeEvent* event) override
    {
        if (pressed_ && !view_.flatLayers) CancelDrag();
        Invalidate();
        QWidget::resizeEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && CancelDrag()) return;
        if (!view_.flatLayers && !framing_.axis && (!pressed_ || looking_) &&
            (event->modifiers() == Qt::NoModifier || event->modifiers() == Qt::ShiftModifier) &&
            Direction(event->key()) != FlyDirection::None)
        {
            if (event->isAutoRepeat() || keys_.contains(event->key()) || !BeginFlight()) return;
            if (keys_.empty())
            {
                elapsed_.start();
                movement_.start();
            }
            else AdvanceMotion();
            keys_.insert(event->key());
            return;
        }
        if (!pressed_ && !view_.flatLayers && chooseTool && event->modifiers() == Qt::NoModifier)
        {
            switch (event->key())
            {
                case Qt::Key_Q: chooseTool(0); return;
                case Qt::Key_F: Fit(true); return;
                case Qt::Key_Home: Fit(false); return;
                case Qt::Key_W: if (framing_.axis) chooseTool(1); return;
                case Qt::Key_1: chooseTool(1); return;
                case Qt::Key_2: case Qt::Key_E: chooseTool(2); return;
                case Qt::Key_3: case Qt::Key_R: chooseTool(3); return;
                case Qt::Key_End: if (drop) drop(); return;
            }
        }
        if (!pressed_)
        {
            if (event->matches(QKeySequence::SelectAll) && selectAll) { selectAll(); return; }
        }
        QWidget::keyPressEvent(event);
    }

    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (!keys_.contains(event->key())) { QWidget::keyReleaseEvent(event); return; }
        if (event->isAutoRepeat()) return;
        AdvanceMotion();
        keys_.erase(event->key());
        if (keys_.empty()) movement_.stop();
    }

    bool event(QEvent* e) override
    {
        if (e->type() == QEvent::WindowDeactivate || e->type() == QEvent::Hide) StopMotion();
        return QWidget::event(e);
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        CancelDrag();
        QWidget::focusOutEvent(event);
    }
};

double Midpoint(const PictureBounds& b, int axis)
{
    return (b.low[axis] + b.high[axis]) * 0.5;
}

enum class Dock { Above, Below, Left, Right, Front, Back, Center };

void Align(AssemblyPart& part, const PictureBounds& from, const PictureBounds& to, Dock dock,
           bool layers = false)
{
    for (int axis = 0; axis < (layers ? 2 : 3); ++axis)
    {
        double offset = Midpoint(to, axis) - Midpoint(from, axis);
        if ((axis == 0 && dock == Dock::Right) || (axis == 1 && dock == Dock::Above) ||
            (axis == 2 && dock == Dock::Front)) offset = to.high[axis] - from.low[axis];
        if ((axis == 0 && dock == Dock::Left) || (axis == 1 && dock == Dock::Below) ||
            (axis == 2 && dock == Dock::Back)) offset = to.low[axis] - from.high[axis];
        part.transform.position[axis] += offset;
    }
}
} // namespace

struct AssemblyWorkspace::State
{
    DrawingAssembly draft;
    Read read;
    Apply apply, store;
    std::vector<QToolButton*> shapeButtons;
    QWidget* colors = nullptr;
    QPushButton *keep = nullptr, *details = nullptr;
    struct Variant { ShapeTool tool; QRgb rgb; };
    std::map<std::string, Variant> variants;
    QColor color{"#4a8be3"};
    std::string originalName;
    std::vector<AssemblyPart> storedParts;
    int current = -1;
    std::set<int> rows;
    struct Step
    {
        std::vector<AssemblyPart> parts;
        int current;
        std::set<int> rows;
    };
    QRectF initialBox;
    std::vector<QRectF> neighbours;
    bool blocked = false;
    std::vector<Step> undo, redo;
    std::optional<Step> dragStart;
    SceneTransformReadModel groupStart, groupPose;
    std::map<std::string, std::shared_ptr<PictureMesh>> meshes;
    QFutureWatcher<DrawingMeshes> job;
    std::shared_ptr<std::atomic_bool> cancel;
    std::string adding;
    int replacing = -1;
    QPointF replacementPosition;

    AssemblyPreview* preview = nullptr;
    QLineEdit* name = nullptr;
    QComboBox *models = nullptr, *reference = nullptr;
    QListWidget* list = nullptr;
    QLabel *status = nullptr, *count = nullptr, *size = nullptr;
    QStackedLayout* partStatus = nullptr;
    QLabel *dragHint = nullptr, *dragLimit = nullptr;
    QPushButton *back = nullptr, *forward = nullptr, *add = nullptr, *copy = nullptr, *remove = nullptr, *save = nullptr;
    QPushButton *draw = nullptr, *edit = nullptr, *up = nullptr, *down = nullptr;
    QPushButton* drop = nullptr;
    QPushButton *focus = nullptr, *fit = nullptr;
    QWidget *fields = nullptr, *alignment = nullptr;
    QDoubleSpinBox* values[3][3]{};

    bool Existing() const { return !draft.rootId.empty(); }

    PictureObject Object(const AssemblyPart& part) const
    {
        return TransformedPicture(*meshes.at(part.modelId), part.transform);
    }

    PictureBounds Bounds(const AssemblyPart& part) const
    {
        return MeasurePicture(Object(part)).value();
    }

    void Remember(Step before)
    {
        if (undo.size() == 100) undo.erase(undo.begin());
        undo.push_back(std::move(before));
        redo.clear();
    }

    void Remember() { Remember({draft.parts, current, rows}); }

    QRectF Rectangle(const AssemblyPart& part) const
    {
        const auto b = Bounds(part);
        return {QPointF(b.low[0], b.low[1]), QPointF(b.high[0], b.high[1])};
    }

    QRectF SelectionBox() const
    {
        QRectF box;
        for (int row : rows) box = box.united(Rectangle(draft.parts[row]));
        return box;
    }

    PictureBounds PartBounds() const
    {
        auto result = Bounds(draft.parts[current]);
        for (int row : rows)
        {
            if (row == current) continue;
            const auto b = Bounds(draft.parts[row]);
            for (int i = 0; i < 3; ++i)
            {
                result.low[i] = std::min(result.low[i], b.low[i]);
                result.high[i] = std::max(result.high[i], b.high[i]);
            }
        }
        return result;
    }

    void Pick(int row, bool toggle)
    {
        if (!Ready() || dragStart || row >= int(draft.parts.size())) return;
        if (toggle && row < 0) return;
        const auto previous = current;
        if (!toggle) rows.clear();
        if (row >= 0)
        {
            if (rows.contains(row)) rows.erase(row);
            else rows.insert(row);
        }
        current = rows.contains(row) ? row : rows.empty() ? -1 : *rows.begin();
        Refresh(draft.layers || toggle ? -1 : previous);
    }

    void DragLayer(const AssemblyPreview::LayerGesture& drag, QPointF cursor, Qt::KeyboardModifiers mods)
    {
        if (!draft.layers || current < 0 || rows.empty() || !Ready()) return;
        if (!dragStart)
        {
            dragStart = Step{draft.parts, current, rows};
            initialBox = SelectionBox();
            neighbours.clear();
            for (int i = 0; i < int(draft.parts.size()); ++i)
                if (!rows.contains(i)) neighbours.push_back(Rectangle(draft.parts[i]));
        }
        // Always start from the press snapshot. Snapping, changing modifiers
        // and reversing direction must not accumulate movement or rounding.
        const auto& before = dragStart->parts;
        const bool grid = mods.testFlag(Qt::ShiftModifier);
        const bool move = drag.grip.kind == LayerHandles::Kind::Move;
        auto& motion = preview->motion;
        motion = {};
        blocked = false;
        if (rows.size() == 1 && !move)
        {
            draft.parts[current].transform = drag.frame.Drag(before[current].transform, drag.grip,
                                                             drag.press, cursor, grid);
        }
        else
        {
            const auto center = initialBox.center();
            SceneTransformReadModel base;
            if (rows.size() == 1) base = before[current].transform;
            else base.position = {center.x(), center.y(), 0};
            const auto next = drag.frame.Drag(base, drag.grip, drag.press, cursor, grid);
            if (move)
            {
                motion.delta = {next.position[0] - base.position[0], next.position[1] - base.position[1]};
                if (!grid && !mods.testFlag(Qt::AltModifier))
                    motion.Snap(initialBox, neighbours, drag.frame.pixelsPerUnit);
            }
            else
            {
                motion.factor = next.scale[0];
                motion.degrees = RotationToEulerDegrees(next.rotation)[2];
            }
            for (int row : rows) draft.parts[row].transform = before[row].transform;
            blocked = !motion.Apply(draft.parts, rows, center);
            if (blocked) motion = {};
        }
        Refresh();
    }

    void StartPartDrag()
    {
        dragStart = Step{draft.parts, current, rows};
        if (rows.size() > 1) groupStart = groupPose = *preview->target;
    }

    void DragPart(SceneTransformReadModel next)
    {
        if (draft.layers || !Ready() || current < 0) return;
        if (!dragStart) StartPartDrag();
        if (rows.size() > 1)
        {
            AssemblyMotion motion;
            for (int i = 0; i < 3; ++i)
            {
                motion.delta[i] = next.position[i] - groupStart.position[i];
                // Any scale grip changes the same ratio for a selection.
                if (next.scale[i] != 1) motion.factor = next.scale[i];
            }
            motion.rotation = next.rotation;
            for (int row : rows) draft.parts[row].transform = dragStart->parts[row].transform;
            blocked = !motion.Apply(draft.parts, rows, groupStart.position);
            next.scale.fill(motion.factor);
            groupPose = blocked ? groupStart : next;
            Refresh();
            return;
        }
        const auto& before = dragStart->parts[current];
        auto& part = draft.parts[current];
        part.transform = next;
        // Match the numeric controls. Do not accumulate correction on an
        // off-centre model as the pointer moves through intermediate poses.
        if (next.rotation != before.transform.rotation || next.scale != before.transform.scale)
            Align(part, Bounds(part), Bounds(before), Dock::Center);
        blocked = std::any_of(part.transform.position.begin(), part.transform.position.end(),
                              [](double x) { return !std::isfinite(x) || std::abs(x) > 100000; });
        if (blocked) part.transform = before.transform;
        Refresh();
    }

    void FinishDrag(bool discard)
    {
        if (!dragStart) return;
        auto before = std::move(*dragStart);
        dragStart.reset();
        preview->motion = {};
        neighbours.clear();
        const auto changed = [&](int row)
        {
            const auto& a = before.parts[row].transform;
            const auto& b = draft.parts[row].transform;
            return a.position != b.position || a.rotation != b.rotation || a.scale != b.scale;
        };
        if (discard) draft.parts = std::move(before.parts);
        else if (std::any_of(rows.begin(), rows.end(), changed))
            Remember(std::move(before));
        blocked = false;
        Refresh();
    }

    void Restore(std::vector<Step>& from, std::vector<Step>& to)
    {
        if (cancel || dragStart || from.empty()) return;
        to.push_back({std::move(draft.parts), current, std::move(rows)});
        rows = std::move(from.back().rows);
        draft.parts = std::move(from.back().parts);
        current = from.back().current;
        from.pop_back();
        Refresh();
    }

    void Drop()
    {
        if (draft.layers || !Ready() || dragStart || current < 0 || rows.size() == draft.parts.size()) return;
        Step before{draft.parts, current, rows};
        const auto contact = DropAssemblySelection(draft.parts, rows, meshes);
        if (!contact)
        {
            status->setText("No clear surface below. Move the selection above another part and try again.");
            return;
        }
        const auto support = Text(draft.parts[contact->support].name);
        if (contact->distance == 0)
        {
            status->setText("Already touching " + support + ".");
            return;
        }
        Remember(std::move(before));
        Refresh(int(contact->support));
        status->setText(QString("Moved down %1 units onto %2.").arg(contact->distance, 0, 'f', 3).arg(support));
    }

    bool Ready() const
    {
        return !cancel && std::all_of(draft.parts.begin(), draft.parts.end(),
            [this](const auto& p) { return meshes.contains(p.modelId); });
    }

    void UpdateSave()
    {
        const auto minimum = preview->building || (Existing() && !draft.layers) ? 1u : 2u;
        const bool ok = !dragStart && Ready() && draft.parts.size() >= minimum && !name->text().trimmed().isEmpty();
        save->setEnabled(ok);
        if (keep) keep->setEnabled(ok);
    }

    void Refresh(int relativeTo = -1)
    {
        if (current >= 0 && !rows.contains(current)) rows = {current};
        const bool group = rows.size() > 1;
        const bool loaded = Ready();
        const bool ready = loaded && !dragStart;
        const bool active = ready && current >= 0;
        preview->setEnabled(loaded);
        const bool space = ready && draft.parts.size() < DrawingAssembly::MaxParts;
        if (preview->building)
        {
            for (auto* button : shapeButtons) button->setEnabled(space);
            colors->setVisible(current >= 0 && std::all_of(rows.begin(), rows.end(), [&](int row)
            { return variants.contains(draft.parts[row].modelId); }));
            colors->setEnabled(active);
            details->setEnabled(active);
            fields->setVisible(current >= 0 && details->isChecked());
            const bool canAlign = current >= 0 && draft.parts.size() > rows.size();
            alignment->setVisible(canAlign && details->isChecked());
            drop->setVisible(canAlign);
        }
        back->setEnabled(ready && !undo.empty());
        forward->setEnabled(ready && !redo.empty());
        list->setEnabled(ready);
        add->setEnabled(space && models->count() > 0);
        models->setEnabled(space);
        draw->setEnabled(space && !Existing());
        edit->setEnabled(active && !group && !Existing());
        const int first = group ? *rows.begin() : current;
        const int last = group ? *rows.rbegin() : current;
        up->setEnabled(active && first > 0);
        down->setEnabled(active && last + 1 < int(draft.parts.size()));
        const auto copies = group ? rows.size() : std::size_t{1};
        copy->setEnabled(!Existing() && active && draft.parts.size() + copies <= DrawingAssembly::MaxParts);
        remove->setEnabled(!Existing() && active);
        fields->setEnabled(active);
        for (int row = 1; row <= 2; ++row)
            for (auto* value : values[row]) value->setEnabled(!group);
        alignment->setEnabled(active && draft.parts.size() > copies);
        if (drop) drop->setEnabled(active && draft.parts.size() > copies);
        if (focus) focus->setEnabled(active);
        if (fit) fit->setEnabled(ready && (preview->building || !draft.parts.empty()));
        UpdateSave();
        count->setText(group ? QString("%1 selected").arg(rows.size()) :
                       QString(draft.layers ? "Layers  ·  %1" : "Parts  ·  %1").arg(draft.parts.size()));
        const QSignalBlocker block(list);
        while (list->count() > int(draft.parts.size())) delete list->takeItem(list->count() - 1);
        if (relativeTo < 0 && reference->currentIndex() >= 0) relativeTo = reference->currentData().toInt();
        reference->clear();
        std::vector<PictureObject> objects;
        for (int i = 0; i < int(draft.parts.size()); ++i)
        {
            const auto& part = draft.parts[i];
            auto* row = list->item(i);
            if (!row)
            {
                row = new QListWidgetItem(list);
                if (!Existing()) row->setFlags(row->flags() | Qt::ItemIsEditable);
            }
            row->setText(Text(part.name));
            row->setToolTip(Text(part.modelId));
            if (i != current && !rows.contains(i)) reference->addItem(Text(part.name), i);
            if (const auto mesh = meshes.find(part.modelId); mesh != meshes.end())
            {
                if (row->data(Qt::UserRole).toString() != Text(part.modelId))
                {
                    const auto& c = mesh->second->color;
                    QPixmap swatch(12, 12);
                    swatch.fill(QColor::fromRgbF(c[0], c[1], c[2]));
                    row->setIcon(QIcon(swatch));
                    row->setData(Qt::UserRole, Text(part.modelId));
                }
                objects.push_back(Object(part));
            }
        }
        if (list->currentRow() != current) list->setCurrentRow(current, QItemSelectionModel::NoUpdate);
        for (int i = 0; i < list->count(); ++i)
            if (list->item(i)->isSelected() != rows.contains(i)) list->item(i)->setSelected(rows.contains(i));
        reference->setCurrentIndex(std::max(0, reference->findData(relativeTo)));
        preview->hint = cancel ? "Preparing models..." : Existing() ? "Could not load the group." :
            draft.layers ? "Draw a layer or choose a flat drawing from Kit. The top row is in front." :
            preview->building ? "Choose a shape on the left to start building." :
            "Choose a project model and click Add part.\nNew parts stack on the selected part.";
        preview->selectedRows = rows;
        preview->selectionBox = draft.layers && group && loaded ? SelectionBox() : QRectF{};
        if (group && dragStart && preview->motion.degrees != 0) preview->selectionBox = initialBox;
        preview->target.reset();
        preview->Show(std::move(objects), current);
        size->clear();
        if (active || dragStart)
        {
            const auto& part = draft.parts[current];
            const auto box = draft.layers ? Bounds(part) : PartBounds();
            auto t = part.transform;
            if (group && !draft.layers)
            {
                t = dragStart ? groupPose : SceneTransformReadModel{};
                if (!dragStart)
                    for (int i = 0; i < 3; ++i) t.position[i] = Midpoint(box, i);
            }
            else if (group)
            {
                const auto center = preview->selectionBox.center();
                t = SceneTransformReadModel{};
                t.position = {center.x(), center.y(), 0};
                t.scale = {preview->motion.factor, preview->motion.factor, 1};
                t.rotation = EulerDegreesToRotation({0, 0, preview->motion.degrees});
            }
            if (!draft.layers) preview->target = t;
            const auto angles = RotationToEulerDegrees(t.rotation);
            for (int axis = 0; axis < 3; ++axis)
                for (int row = 0; row < 3; ++row)
                {
                    const QSignalBlocker stop(values[row][axis]);
                    values[row][axis]->setValue(row == 0 ? t.position[axis] :
                                                row == 1 ? angles[axis] : t.scale[axis]);
                }
            auto dimensions = QString("%1 × %2").arg(box.high[0] - box.low[0], 0, 'f', 2)
                .arg(box.high[1] - box.low[1], 0, 'f', 2);
            if (!draft.layers) dimensions += QString(" × %1").arg(box.high[2] - box.low[2], 0, 'f', 2);
            if (draft.layers && group)
                dimensions = QString("%1 × %2").arg(preview->selectionBox.width(), 0, 'f', 2)
                    .arg(preview->selectionBox.height(), 0, 'f', 2);
            size->setText(dimensions);
        }
        if (partStatus)
        {
            if (dragStart)
            {
                partStatus->setCurrentWidget(blocked ? dragLimit : dragHint);
                return;
            }
            partStatus->setCurrentWidget(status);
        }
        if (dragStart && blocked)
        {
            status->setText("Layer position limit reached. Drag closer to the starting point.");
            return;
        }
        if (group && loaded && !draft.layers)
        {
            status->setText("Position sets the center. Esc returns to a single part.");
            return;
        }
        if (group && loaded)
        {
            const auto& change = preview->motion;
            status->setText(dragStart ?
                QString("%1 layers    X %2   Y %3    Scale %4%    Angle %5°    Esc to cancel")
                    .arg(rows.size()).arg(preview->selectionBox.center().x(), 0, 'f', 2)
                    .arg(preview->selectionBox.center().y(), 0, 'f', 2)
                    .arg(change.factor * 100, 0, 'f', 1).arg(change.degrees, 0, 'f', 1) :
                QString("Position sets the selection center. Use the corners or circle to transform all %1 layers.")
                    .arg(rows.size()));
            return;
        }
        if (dragStart)
        {
            const auto& t = draft.parts[current].transform;
            status->setText(QString("X %1   Y %2     Scale %3 × %4     Angle %5°     Esc to cancel")
                .arg(t.position[0], 0, 'f', 2).arg(t.position[1], 0, 'f', 2)
                .arg(t.scale[0], 0, 'f', 2).arg(t.scale[1], 0, 'f', 2)
                .arg(RotationToEulerDegrees(t.rotation)[2], 0, 'f', 1));
            return;
        }
        if (draft.layers && !cancel)
        {
            status->setText(Existing() ? "Reorder or move layers. Edit a shape from its own appearance."
                : draft.parts.size() < 2 ? "Add 2 to 32 layers. New drawings stay in the draft until you finish."
                : "Add one group to the scene. New drawings stay in Kit even if you undo placement.");
            return;
        }
        if (preview->building && !cancel)
        {
            status->setText(preview->Orthographic()
                ? "Drag parts to move. Middle-drag to pan. Scroll to zoom. W returns to perspective."
                : "WASD to move. Right-drag to look. Drag to orbit. F to focus.");
            return;
        }
        status->setText(cancel ? "Preparing models..." : Existing() ?
            "Only local transforms will change. The group keeps its parts." :
            draft.parts.size() < 2 ? "Add at least two parts to create a group." :
            "The group will be added to the active scene. Each part stays editable.");
    }

    void Move(int delta)
    {
        if (!draft.layers || !Ready() || dragStart || rows.empty()) return;
        if (*rows.begin() + delta < 0 || *rows.rbegin() + delta >= int(draft.parts.size())) return;
        int anchor = reference->currentData().toInt();
        Remember();
        // Move leading layers first and retain the scene's existing Z slots.
        std::set<int> next;
        const auto shift = [&](int row)
        {
            if (anchor == row + delta) anchor = row;
            (void)draft.MoveLayer(std::size_t(row), std::size_t(row + delta));
            next.insert(row + delta);
        };
        if (delta < 0) for (int row : rows) shift(row);
        else for (auto i = rows.rbegin(); i != rows.rend(); ++i) shift(*i);
        current += delta;
        rows = std::move(next);
        Refresh(anchor);
    }

    void Duplicate()
    {
        if (Existing() || dragStart || current < 0 || !Ready()) return;
        if (rows.size() < 2) { Add(draft.parts[current], true); return; }
        if (draft.parts.size() + rows.size() > DrawingAssembly::MaxParts) return;
        std::set<std::string> names;
        for (const auto& p : draft.parts) names.insert(p.name);
        std::vector<AssemblyPart> copies;
        std::set<int> next;
        int insert = *rows.begin(), active = insert;
        for (int row : rows)
        {
            auto part = draft.parts[row];
            if (row == current) active = insert;
            next.insert(insert++);
            const auto base = PartTitle(part.modelId);
            part.name = base;
            for (int suffix = 2; names.contains(part.name); ++suffix)
                part.name = base + " " + std::to_string(suffix);
            names.insert(part.name);
            copies.push_back(std::move(part));
        }
        std::set<int> local;
        for (int i = 0; i < int(copies.size()); ++i) local.insert(i);
        if (draft.layers)
        {
            LayerMotion offset;
            offset.delta = {0.1, -0.1};
            (void)offset.Apply(copies, local, {});
        }
        else
        {
            const auto box = PartBounds();
            AssemblyMotion offset;
            offset.delta[0] = box.high[0] - box.low[0] + 0.1;
            if (!offset.Apply(copies, local, {}))
            {
                status->setText("Move the selection closer to the origin before duplicating it.");
                return;
            }
        }
        Remember();
        draft.parts.insert(draft.parts.begin() + *rows.begin(), copies.begin(), copies.end());
        draft.SpaceNewLayers();
        current = active;
        rows = std::move(next);
        Refresh();
    }

    void Remove()
    {
        if (Existing() || dragStart || current < 0 || !Ready()) return;
        Remember();
        current = *rows.begin();
        for (auto i = rows.rbegin(); i != rows.rend(); ++i) draft.parts.erase(draft.parts.begin() + *i);
        rows.clear();
        draft.SpaceNewLayers();
        current = std::min(current, int(draft.parts.size()) - 1);
        Refresh();
    }

    void Translate(QPointF offset)
    {
        if (offset.isNull()) return;
        LayerMotion change;
        change.delta = offset;
        Step before{draft.parts, current, rows};
        if (change.Apply(draft.parts, rows, {}) && !change.delta.isNull()) Remember(std::move(before));
        Refresh();
    }

    void TranslateParts(std::array<double, 3> delta)
    {
        if (delta == std::array<double, 3>{}) return;
        Step before{draft.parts, current, rows};
        AssemblyMotion motion;
        motion.delta = delta;
        const bool moved = motion.Apply(draft.parts, rows, {});
        if (moved) Remember(std::move(before));
        Refresh();
        if (!moved) status->setText("Position limit reached. No parts were moved.");
    }

    std::string PartTitle(const std::string& id) const
    {
        const auto found = variants.find(id);
        return found == variants.end() ? Title(id) : std::string(found->second.tool.label);
    }

    // Keep the shape as well as the color when sharing sources. Undo and
    // redo refer to immutable variants, and only used sources are saved.
    std::string ShapeId(ShapeTool tool, QColor tint)
    {
        for (const auto& [id, variant] : variants)
            if (variant.tool.kind == tool.kind && variant.rgb == tint.rgb()) return id;
        const std::string base = tool.source;
        auto id = base;
        for (int n = 2; draft.sources.contains(id) || models->findData(Text(id)) >= 0 ||
             (read && !read(id).empty()); ++n) id = base + "-" + std::to_string(n);
        auto mesh = std::make_shared<PictureMesh>();
        draft.sources[id] = FaceModel::MakePrimitive(tool.kind, id, tint, *mesh);
        draft.pendingDrawings.insert(id);
        meshes.emplace(id, std::move(mesh));
        variants.emplace(id, Variant{tool, tint.rgb()});
        return id;
    }

    void PaintShapes(QColor next)
    {
        if (!Ready() || dragStart || rows.empty() || !next.isValid()) return;
        bool changed = false;
        for (int row : rows)
        {
            const auto it = variants.find(draft.parts[row].modelId);
            if (it == variants.end()) return;
            if (it->second.rgb != next.rgb()) changed = true;
        }
        color = next;
        if (!changed) return;
        Remember();
        for (int row : rows)
        {
            auto& part = draft.parts[row];
            part.modelId = ShapeId(variants.at(part.modelId).tool, next);
        }
        Refresh();
    }

    void Add(AssemblyPart part, bool duplicate = false)
    {
        Remember();
        const auto base = PartTitle(part.modelId);
        part.name = base;
        for (int n = 2; std::any_of(draft.parts.begin(), draft.parts.end(),
             [&](const auto& p) { return p.name == part.name; }); ++n) part.name = base + " " + std::to_string(n);
        if (draft.layers)
        {
            // New shapes share the group origin. Offset a duplicate just enough
            // to grab the original again without having to find it in the list.
            if (duplicate)
            {
                auto& p = part.transform.position;
                p[0] = std::min(1e5, p[0] + 0.1);
                p[1] = std::max(-1e5, p[1] - 0.1);
            }
            current = std::max(0, current);
            rows = {current};
            draft.parts.insert(draft.parts.begin() + current, std::move(part));
            draft.SpaceNewLayers();
            Refresh(current + 1);
            return;
        }
        const auto referenceRow = current;
        const auto box = Bounds(part);
        if (!duplicate && variants.contains(part.modelId))
        {
            Align(part, box, PictureBounds{}, Dock::Above);
            if (!draft.parts.empty())
            {
                double edge = Bounds(draft.parts.front()).high[0];
                for (const auto& other : draft.parts) edge = std::max(edge, Bounds(other).high[0]);
                part.transform.position[0] = std::min(1e5, edge - box.low[0]);
            }
        }
        else if (current >= 0) Align(part, box, PartBounds(), Dock::Above);
        else Align(part, box, PictureBounds{}, Dock::Above);
        draft.parts.push_back(std::move(part));
        current = int(draft.parts.size()) - 1;
        Refresh(referenceRow);
    }

    void Build(std::map<std::string, std::string> sources)
    {
        cancel = std::make_shared<std::atomic_bool>(false);
        Refresh();
        job.setFuture(QtConcurrent::run(CompileDrawingMeshes, std::move(sources), cancel));
    }

    void DrawLayer(QWidget* parent, bool replace)
    {
        if (!draft.layers || Existing() || !Ready()) return;
        if ((replace && current < 0) || (!replace && draft.parts.size() >= DrawingAssembly::MaxParts)) return;
        const auto taken = [this](const std::string& id)
        {
            return draft.sources.contains(id) || models->findData(Text(id)) >= 0;
        };
        std::string name = "layer";
        for (int n = 2; taken("drawing." + name); ++n) name = "layer-" + std::to_string(n);
        std::string id, source;
        // Each revision gets its own source so undo and other instances of the
        // drawing retain the original shape. Unused draft sources stay in memory.
        const auto original = replace ? draft.sources.at(draft.parts[current].modelId) : std::string{};
        DrawingDialog editor(parent, name, original, replace,
            [&](const std::string& key, const std::string& bytes) -> std::string
            {
                if (taken(key) || !read(key).empty()) return "Choose a new drawing name.";
                if (!IsFlatDrawing(key, bytes)) return "Close a flat shape before adding it.";
                if (replace)
                {
                    // Preserve the drawing's location in the group when moving
                    // its local origin. Only commit this offset after compilation.
                    const auto pivot = [](const std::string& data)
                    {
                        const auto model = QJsonDocument::fromJson(QByteArray::fromStdString(data)).object();
                        if (model["geometry"].toObject().contains("paint")) return QPointF{};
                        const auto xy = model["geometry"].toObject()["profile"].toObject()["pivot"].toArray();
                        return QPointF(xy.at(0).toDouble(), xy.at(1).toDouble());
                    };
                    const auto delta = pivot(bytes) - pivot(original);
                    const auto& part = draft.parts[current];
                    const auto m = Object(part).world;
                    const auto& p = part.transform.position;
                    replacementPosition = {p[0] + m[0]*delta.x() + m[4]*delta.y(),
                                           p[1] + m[1]*delta.x() + m[5]*delta.y()};
                    if (std::abs(replacementPosition.x()) > 100000 || std::abs(replacementPosition.y()) > 100000)
                        return "This pivot would move the layer origin outside the position limits.";
                }
                id = key;
                source = bytes;
                return {};
            }, original.empty() ? DrawingDialog::Start::Paint : DrawingDialog::Start::Layer);
        if (editor.exec() != QDialog::Accepted || id.empty()) return;
        replacing = replace ? current : -1;
        draft.pendingDrawings.insert(id);
        adding = id;
        draft.sources[id] = source;
        Build({{id, source}});
    }

    void Request()
    {
        const auto id = models->currentData().toString().toStdString();
        if (meshes.contains(id)) { Add({{}, id, {}, {}}); return; }
        const auto source = read(id);
        if (source.empty()) { status->setText("This model is unavailable. Choose a Canvas drawing or solid."); return; }
        if (draft.layers && !IsFlatDrawing(id, source))
        {
            status->setText("Choose a drawing with zero thickness.");
            return;
        }
        adding = id;
        draft.sources[id] = source;
        Build({{id, source}});
    }

    void Finished()
    {
        cancel.reset();
        auto result = job.result();
        const auto id = std::exchange(adding, {});
        const int target = std::exchange(replacing, -1);
        if (!result.error.isEmpty() || result.meshes.empty())
        {
            if (!id.empty())
            {
                draft.sources.erase(id);
                draft.pendingDrawings.erase(id);
            }
            Refresh();
            status->setText(result.error.isEmpty() ? "Could not build the preview." : result.error);
            return;
        }
        meshes.merge(result.meshes);
        if (target >= 0)
        {
            Remember();
            current = target;
            auto& part = draft.parts[current];
            part.modelId = id;
            part.name = Title(id);
            part.transform.position[0] = replacementPosition.x();
            part.transform.position[1] = replacementPosition.y();
            Refresh();
        }
        else if (!id.empty()) Add({{}, id, {}, {}});
        else Refresh();
    }

    void Change(int row, int axis, double value)
    {
        if (current < 0 || !fields->isEnabled()) return;
        if (rows.size() > 1)
        {
            if (!draft.layers)
            {
                if (row != 0) return;
                std::array<double, 3> delta{};
                delta[axis] = value - Midpoint(PartBounds(), axis);
                TranslateParts(delta);
                return;
            }
            if (row != 0 || axis > 1) return;
            const auto center = SelectionBox().center();
            Translate(axis == 0 ? QPointF(value - center.x(), 0) : QPointF(0, value - center.y()));
            return;
        }
        Remember();
        auto& part = draft.parts[current];
        auto& t = part.transform;
        const auto old = draft.layers ? PictureBounds{} : Bounds(part);
        if (row == 0) t.position[axis] = value;
        else
        {
            if (row == 1)
            {
                auto angles = RotationToEulerDegrees(t.rotation);
                angles[axis] = value;
                t.rotation = EulerDegreesToRotation(angles);
            }
            else t.scale[axis] = value;
            // The layer position is its authored pivot. Keep it fixed as
            // rotation and scale change. Solids still turn about their centre.
            if (!draft.layers) Align(part, Bounds(part), old, Dock::Center);
        }
        Refresh();
    }
};

AssemblyDialog::AssemblyDialog(QWidget* parent, DrawingAssembly draft, const std::vector<std::string>& models,
                               Read read, Apply apply)
    : QDialog(parent)
{
    setObjectName("SagaAssemblyDialog");
    setWindowTitle(draft.layers ? "2D layers  |  Saga Canvas" : "3D  |  Saga Canvas");
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(0,0,0,0);
    page_ = new AssemblyWorkspace(*this, std::move(draft), models, std::move(read), std::move(apply));
    body->addWidget(page_);
}

AssemblyWorkspace::AssemblyWorkspace(QDialog& host, DrawingAssembly draft, const std::vector<std::string>& models,
                                     Read read, Apply apply, QHBoxLayout* header, Apply store)
    : QWidget(&host), state_(std::make_unique<State>())
{
    auto& s = *state_;
    s.draft = std::move(draft);
    s.read = std::move(read);
    s.apply = std::move(apply);
    if (s.Existing()) s.current = 0;
    const bool embedded = header != nullptr;
    s.originalName = s.draft.name;
    s.store = std::move(store);
    setObjectName(s.draft.layers ? "CanvasLayers" : "CanvasWorkspace3D");

    const auto button = [this](const QString& text, const QString& id)
    {
        auto* b = new QPushButton(text, this);
        b->setObjectName("Assembly" + id);
        b->setAutoDefault(false);
        return b;
    };
    const auto section = [this](const QString& text)
    {
        auto* label = new QLabel(text, this);
        auto font = label->font();
        font.setBold(true);
        label->setFont(font);
        label->setProperty("role", "sectionTitle");
        return label;
    };
    auto* body = new QVBoxLayout(this);
    const int margin = embedded ? 0 : 12;
    body->setContentsMargins(margin, margin, margin, margin);
    body->setSpacing(margin);
    auto* top = embedded ? header : new QHBoxLayout;
    if (!embedded) Canvas::Begin(host,*top,s.draft.layers ? "LAYERS" : "3D");
    s.name = new QLineEdit(Text(s.draft.name), this);
    s.name->setObjectName("AssemblyName");
    s.name->setAccessibleName("Group name");
    s.name->setReadOnly(s.Existing());
    if (!s.Existing()) s.name->setMaxLength(64);
    top->addWidget(s.name, 1);
    top->addSpacing(12);
    top->addWidget(s.back = button("Undo", "Undo"));
    top->addWidget(s.forward = button("Redo", "Redo"));
    if (embedded)
    {
        s.name->setMaximumWidth(244);
        s.name->setMinimumWidth(56);
        s.name->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        top->insertStretch(2, 1);
        for (auto* b : {s.back, s.forward})
        {
            b->setAccessibleName(b->text());
            b->setToolTip(b->text());
            const auto icon = MakeEditorIcon(b == s.back ? EditorIcon::Undo : EditorIcon::Redo);
            if (!icon.isNull()) { b->setIcon(icon); b->setText({}); b->setFixedWidth(36); }
            b->setFlat(true);
        }
    }
    else Canvas::AddViewActions(host,*top);
    s.back->setShortcut(QKeySequence::Undo);
    s.forward->setShortcut(QKeySequence::Redo);
    connect(s.back, &QPushButton::clicked, this, [&s] { s.Restore(s.undo, s.redo); });
    connect(s.forward, &QPushButton::clicked, this, [&s] { s.Restore(s.redo, s.undo); });
    if (!embedded) body->addLayout(top);

    auto* content = new QHBoxLayout;
    content->setSpacing(margin);
    body->addLayout(content, 1);
    QVBoxLayout* rail = nullptr;
    if (embedded)
    {
        rail = new QVBoxLayout;
        rail->setContentsMargins(8,12,8,8);
        rail->setSpacing(5);
        content->addLayout(rail);
    }
    const auto toolButton = [this, rail](QString title, QString id, Canvas::Symbol symbol)
    {
        auto* b = new QToolButton(this);
        b->setText(title);
        b->setObjectName(id);
        b->setToolButtonStyle(Qt::ToolButtonTextUnderIcon);
        b->setIcon(Canvas::Icon(symbol));
        b->setIconSize(QSize(23,23));
        b->setFixedSize(64,57);
        b->setCursor(Qt::PointingHandCursor);
        b->setProperty("modelTool", true);
        rail->addWidget(b);
        return b;
    };
    auto* left = new QVBoxLayout;
    content->addLayout(left, 1);
    s.preview = new AssemblyPreview(this);
    s.preview->building = embedded;
    auto* tools = new ButtonRow;
    left->addLayout(tools);
    left->addWidget(s.preview, 1);
    QLayout* views;
    if (embedded) views = new QHBoxLayout;
    else views = new ButtonRow;
    auto* guide = new QLabel("Click to select. Drag to orbit.", this);
    guide->setWordWrap(true);
    if (embedded)
    {
        guide->hide();
        views->setContentsMargins(0,0,0,0);
    }
    else
    {
        left->addLayout(views);
        left->addWidget(guide);
    }

    s.preview->pick = [&s](int row, bool toggle) { s.Pick(row, toggle); };
    s.preview->selectAll = [&s] { if (s.list->isEnabled()) s.list->selectAll(); };
    if (s.draft.layers)
    {
        s.preview->Layers();
        guide->setText("Ctrl-click to select layers. Drag corners to resize or the circle to rotate. "
                       "Shift snaps to the grid or 15 degrees. Alt skips guides.");
        s.preview->dragLayer = [&s](const AssemblyPreview::LayerGesture& drag, QPointF at, Qt::KeyboardModifiers mods)
        { s.DragLayer(drag, at, mods); };
    }
    else
    {
        auto* modes = new QButtonGroup(this);
        const QStringList labels{"Select", "Move", "Rotate", "Scale"};
        const QStringList hints{"Ctrl-click to select multiple parts. Drag to orbit.",
            "Drag a handle to move. WASD to navigate. Right-drag to look.",
            "Drag a ring to rotate around the selection center. Shift snaps to 15 degrees.",
            "Drag an axis or the center. Multiple parts always scale proportionally."};
        for (int index = 0; index < labels.size(); ++index)
        {
            const auto key = QString("Q123").mid(index, 1);
            constexpr std::array symbols{Canvas::Symbol::Select, Canvas::Symbol::Move,
                                         Canvas::Symbol::Rotate, Canvas::Symbol::Scale};
            QAbstractButton* tool;
            if (embedded) tool = toolButton(labels[index], "AssemblyTool" + labels[index], symbols[index]);
            else
            {
                auto* b = button(labels[index] + "   " + key, "Tool" + labels[index]);
                tools->addWidget(b);
                tool = b;
            }
            tool->setProperty("kind", "chip");
            tool->setCheckable(true);
            tool->setToolTip(hints[index] + " (" + key + ")");
            modes->addButton(tool, index);
        }
        s.drop = button("Drop to surface", "Drop");
        s.drop->setToolTip("Move down until any selected part touches another part (End in preview).");
        if (embedded)
        {
            rail->addSpacing(10);
            for (const auto& shape : ShapeTools)
            {
                const auto title = QString::fromLatin1(shape.label);
                auto* b = toolButton(title, "Canvas" + title, shape.icon);
                b->setToolTip("Place a " + title.toLower() + " on the floor");
                s.shapeButtons.push_back(b);
                connect(b, &QToolButton::clicked, this, [&s, shape]
                {
                    if (!s.Ready() || s.dragStart || s.draft.parts.size() >= DrawingAssembly::MaxParts) return;
                    s.Add({{}, s.ShapeId(shape, s.color), {}, {}});
                    s.preview->chooseTool(1);
                });
            }
            rail->addStretch();
        }
        else tools->addWidget(s.drop);
        connect(s.drop, &QPushButton::clicked, this, [&s] { s.Drop(); });
        s.preview->drop = [&s] { s.Drop(); };
        const auto choose = [&s, modes, guide, hints](int index)
        {
            if (s.dragStart) return;
            modes->button(index)->setChecked(true);
            std::optional<GizmoMode> mode;
            if (index == 1) mode = GizmoMode::Translate;
            if (index == 2) mode = GizmoMode::Rotate;
            if (index == 3) mode = GizmoMode::Scale;
            s.preview->Tool(mode);
            guide->setText(hints[index]);
            s.preview->setFocus(Qt::OtherFocusReason);
        };
        choose(1);
        connect(modes, &QButtonGroup::idClicked, this, choose);
        auto* directions = new QButtonGroup(this);
        views->setSpacing(4);
        QComboBox* camera = nullptr;
        if (embedded)
        {
            camera = new QComboBox(this);
            camera->setObjectName("CanvasView");
            camera->setAccessibleName("Camera view");
            views->addWidget(camera);
            connect(camera, &QComboBox::activated, this, [directions](int index)
            { if (auto* b = directions->button(index)) b->click(); });
        }
        const auto view = [&](const QString& label, std::optional<AxisSnap> axis)
        {
            auto* b = button(label, axis ? label : "ThreeD");
            b->setProperty("kind", "chip");
            b->setCheckable(true);
            b->setChecked(!axis);
            b->setToolTip(axis ? label + " view. Drag parts in the screen plane." : "Perspective view. Drag to orbit.");
            if (camera)
            {
                b->hide();
                const int index = camera->count();
                camera->addItem(axis ? label : "Perspective");
                directions->addButton(b, index);
                connect(b, &QPushButton::clicked, this, [camera,index] { camera->setCurrentIndex(index); });
            }
            else
            {
                directions->addButton(b);
                views->addWidget(b);
            }
            connect(b, &QPushButton::clicked, this, [&s, axis, modes, guide, choose]
            {
                s.preview->Camera(axis);
                for (auto* tool : modes->buttons()) tool->setEnabled(!axis);
                if (axis) guide->setText("Drag to move. Shift snaps to 0.1 units. Scroll to zoom. Middle-drag to pan.");
                else choose(modes->checkedId());
                if (s.preview->building) s.Refresh();
            });
            return b;
        };
        auto* iso = view("3D", {});
        view("Front", AxisSnap::Front);
        view("Back", AxisSnap::Back);
        view("Left", AxisSnap::Left);
        view("Right", AxisSnap::Right);
        view("Top", AxisSnap::Top);
        view("Bottom", AxisSnap::Bottom);
        auto* focus = s.focus = button("Focus", "Focus");
        auto* fit = s.fit = button("Fit all", "Fit");
        focus->setToolTip("Frame the selected parts (F in preview)");
        fit->setToolTip("Fit the whole assembly (Home in preview)");
        views->addWidget(focus);
        views->addWidget(fit);
        connect(focus, &QPushButton::clicked, this, [&s] { s.preview->Fit(true); });
        connect(fit, &QPushButton::clicked, this, [&s] { s.preview->Fit(false); });
        s.preview->setToolTip("WASD to move. Shift to go faster. Right-drag to look.\n"
                               "Scroll to zoom. Middle-drag to pan. F to focus. Home to fit all.");
        s.preview->chooseTool = [modes, iso, choose](int index)
        {
            if (!modes->button(index)->isEnabled()) iso->click();
            choose(index);
        };
        s.preview->dragPart = [&s](const SceneTransformReadModel& next) { s.DragPart(next); };
    }
    s.preview->finishDrag = [&s](bool discard) { s.FinishDrag(discard); };

    auto* panel = new QWidget(this);
    auto* side = new QVBoxLayout(panel);
    side->setContentsMargins(12, 12, 12, 12);
    side->setSpacing(8);
    content->addWidget(Canvas::Inspector(panel, embedded ? 304 : 380));
    auto* choose = new QHBoxLayout;
    s.models = new QComboBox(this);
    s.models->setObjectName("AssemblyModels");
    s.models->setAccessibleName("Project models");
    s.models->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    for (const auto& id : models)
    {
        const auto title = Title(id);
        const bool ambiguous = title != id && std::find(models.begin(), models.end(), title) != models.end();
        s.models->addItem(Text(ambiguous ? id : title), Text(id));
    }
    choose->addWidget(s.models, 1);
    choose->addWidget(s.add = button(s.draft.layers ? "Add" : "Add part", "Add"));
    choose->addWidget(s.draw = button("Draw layer...", "DrawLayer"));
    side->addLayout(choose);
    const bool chooseModel = !s.Existing() && ((!s.draft.layers && !embedded) || !models.empty());
    s.add->setVisible(chooseModel);
    s.models->setVisible(chooseModel);
    s.draw->setVisible(s.draft.layers && !s.Existing());
    connect(s.draw, &QPushButton::clicked, this, [&s, this] { s.DrawLayer(this, false); });
    auto* actions = new QHBoxLayout;
    actions->addWidget(s.count = section("Parts"), 1);
    actions->addWidget(s.copy = button("Duplicate", "Duplicate"));
    actions->addWidget(s.remove = button("Remove", "Remove"));
    s.copy->setVisible(!s.Existing());
    s.remove->setVisible(!s.Existing());
    side->addLayout(actions);
    s.list = new QListWidget(this);
    s.list->setObjectName("AssemblyParts");
    s.list->setAccessibleName(s.draft.layers ? "Layers, front to back" : "Parts");
    s.list->setSelectionMode(QAbstractItemView::ExtendedSelection);
    s.list->setToolTip("Ctrl-click individual items, Shift-click a range or press Ctrl+A to select all.");
    s.list->setMinimumHeight(84);
    if (!s.Existing())
    {
        s.list->setEditTriggers(QAbstractItemView::DoubleClicked | QAbstractItemView::EditKeyPressed);
        s.list->setToolTip(s.list->toolTip() + (s.draft.layers ? "\n" : "") + "Double-click a name or press F2 to rename.");
        connect(s.list,&QListWidget::itemChanged,this,[&s](QListWidgetItem* item)
        {
            const int i = s.list->row(item);
            if (i < 0 || i >= int(s.draft.parts.size()) || !s.Ready() || s.dragStart) return;
            const auto label = item->text().simplified();
            auto& part = s.draft.parts[i];
            const auto name = label.toStdString();
            const bool duplicate = std::any_of(s.draft.parts.begin(),s.draft.parts.end(),
                [&](const auto& p) { return &p != &part && p.name == name; });
            if (label.isEmpty() || label.size() > 64 || duplicate || part.name == name)
            {
                const QSignalBlocker block(s.list);
                item->setText(Text(part.name));
                if (part.name != name) s.status->setText("Use a unique name with 1 to 64 characters.");
                return;
            }
            s.Remember();
            part.name = name;
            s.Refresh();
        });
    }
    s.list->setSpacing(2);
    side->addWidget(s.list, 1);
    auto* order = new QHBoxLayout;
    order->addWidget(s.edit = button("Edit shape...", "EditLayer"));
    s.edit->setVisible(s.draft.layers && !s.Existing());
    connect(s.edit, &QPushButton::clicked, this, [&s, this] { s.DrawLayer(this, true); });
    order->addWidget(s.up = button("Move up", "LayerUp"));
    order->addWidget(s.down = button("Move down", "LayerDown"));
    s.up->setVisible(s.draft.layers);
    s.down->setVisible(s.draft.layers);
    side->addLayout(order);
    connect(s.up, &QPushButton::clicked, this, [&s] { s.Move(-1); });
    connect(s.down, &QPushButton::clicked, this, [&s] { s.Move(1); });
    connect(s.add, &QPushButton::clicked, this, [&s] { s.Request(); });
    connect(s.copy, &QPushButton::clicked, this, [&s] { s.Duplicate(); });
    connect(s.remove, &QPushButton::clicked, this, [&s] { s.Remove(); });
    s.preview->movePart = [&s](std::array<double, 3> delta, bool first, bool snap)
    {
        if (s.current < 0 || !s.Ready()) return;
        if (first) s.StartPartDrag();
        if (!s.dragStart) return;
        auto next = s.rows.size() > 1 ? s.groupStart : s.dragStart->parts[s.current].transform;
        const auto move = [snap](double v) { return std::clamp(snap ? std::round(v * 10) / 10 : v, -1e5, 1e5); };
        for (int i = 0; i < 3; ++i)
            if (delta[i] != 0) next.position[i] = move(next.position[i] + delta[i]);
        s.DragPart(next);
    };
    connect(s.list, &QListWidget::itemSelectionChanged, this, [&s]
    {
        if (s.dragStart || !s.Ready()) return;
        std::set<int> selected;
        for (int i = 0; i < s.list->count(); ++i)
            if (s.list->item(i)->isSelected()) selected.insert(i);
        if (s.rows == selected) return;
        const auto previous = s.current;
        s.rows = std::move(selected);
        const int active = s.list->currentRow();
        s.current = s.rows.contains(active) ? active : s.rows.empty() ? -1 : *s.rows.begin();
        s.Refresh(s.draft.layers || s.rows.size() != 1 ? -1 : previous);
    });

    if (embedded)
    {
        s.colors = new QWidget(panel);
        auto* swatches = new QHBoxLayout(s.colors);
        swatches->setContentsMargins(0,6,0,6);
        swatches->setSpacing(5);
        for (const char* hex : {"#4a8be3","#19b899","#69c65c","#ffcc46","#ff8b32","#ee4b64","#996beb","#e3e6ef"})
        {
            const QColor color(QString::fromLatin1(hex));
            auto* chip = new QToolButton(s.colors);
            chip->setAccessibleName("Shape color " + color.name());
            chip->setToolTip(color.name());
            chip->setObjectName("ShapeColor" + color.name().mid(1));
            chip->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
            chip->setFixedHeight(30);
            chip->setCursor(Qt::PointingHandCursor);
            chip->setStyleSheet("background:" + color.name() + "; border:0;");
            swatches->addWidget(chip);
            connect(chip,&QToolButton::clicked,this,[&s,color]
            {
                s.PaintShapes(color);
                s.preview->setFocus(Qt::OtherFocusReason);
            });
        }
        side->addWidget(s.colors);
    }
    auto* metrics = new QHBoxLayout;
    if (!embedded) metrics->addWidget(section("Transform"));
    metrics->addStretch();
    metrics->addWidget(s.size = new QLabel(this));
    s.size->setObjectName("AssemblySize");
    s.size->setToolTip(s.draft.layers ? "Width × height in group coordinates" :
                       "Width × height × depth in group coordinates");
    side->addLayout(metrics);
    if (embedded)
    {
        auto* details = button("Transform", "Details");
        details->setCheckable(true);
        details->setFlat(true);
        metrics->insertWidget(0, details);
        connect(details,&QPushButton::toggled,this,[&s,details](bool open)
        {
            details->setText(open ? "Hide transform" : "Transform");
            s.fields->setVisible(open && s.current >= 0);
            s.alignment->setVisible(open && s.current >= 0 && s.draft.parts.size() > s.rows.size());
        });
        s.details = details;
    }
    s.fields = new QWidget(this);
    auto* grid = new QGridLayout(s.fields);
    grid->setContentsMargins(0, 0, 0, 0);
    const QStringList labels{"Position", "Rotation", "Scale"};
    for (int row = 0; row < 3; ++row)
    {
        grid->addWidget(new QLabel(labels[row], s.fields), row + 1, 0);
        for (int axis = 0; axis < 3; ++axis)
        {
            const auto letter = QString("XYZ").mid(axis, 1);
            if (!row && (!s.draft.layers || axis < 2))
                grid->addWidget(new QLabel(letter, s.fields), 0, axis + 1, Qt::AlignCenter);
            auto* input = s.values[row][axis] = new QDoubleSpinBox(s.fields);
            input->setObjectName("Assembly" + labels[row] + letter);
            input->setAccessibleName(labels[row] + " " + letter);
            input->setButtonSymbols(QAbstractSpinBox::NoButtons);
            input->setDecimals(row == 1 ? 1 : 3);
            input->setRange(row == 2 ? 0.001 : row == 1 ? -360 : -100000,
                            row == 2 ? 1000 : row == 1 ? 360 : 100000);
            if (row == 1) input->setSuffix("°");
            input->setSingleStep(row == 1 ? 15 : 0.1);
            input->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            input->setKeyboardTracking(false);
            if (s.draft.layers && (row == 1 ? axis != 2 : axis == 2))
            {
                input->hide();
                continue;
            }
            if (s.draft.layers && row == 1) grid->addWidget(input, row + 1, 1, 1, 2);
            else
            {
                grid->addWidget(input, row + 1, axis + 1);
                grid->setColumnStretch(axis + 1, 1);
            }
            connect(input, &QDoubleSpinBox::valueChanged, this, [&s, row, axis](double v) { s.Change(row, axis, v); });
        }
    }
    side->addWidget(s.fields);
    s.alignment = new QWidget(this);
    auto* snap = new QGridLayout(s.alignment);
    snap->setContentsMargins(0, 4, 0, 0);
    snap->addWidget(section("Align to"), 0, 0);
    s.reference = new QComboBox(s.alignment);
    s.reference->setAccessibleName("Reference part");
    s.reference->setObjectName("AssemblyReference");
    s.reference->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    snap->addWidget(s.reference, 0, 1, 1, 3);
    const QStringList directions{"Above", "Below", "Left", "Right", "Front", "Back", "Center"};
    for (int i = 0; i < directions.size(); ++i)
    {
        if (s.draft.layers && (i == 4 || i == 5)) continue;
        auto* b = button(directions[i], "Align" + directions[i]);
        if (s.draft.layers && i == 6) snap->addWidget(b, 2, 0, 1, 4);
        else snap->addWidget(b, 1 + i / 4, i % 4, 1, i == 6 ? 2 : 1);
        connect(b, &QPushButton::clicked, this, [&s, i]
        {
            if (s.reference->currentIndex() < 0) return;
            const int at = s.reference->currentData().toInt();
            if (!s.draft.layers)
            {
                AssemblyPart offset;
                Align(offset, s.PartBounds(), s.Bounds(s.draft.parts[at]), Dock(i));
                s.TranslateParts(offset.transform.position);
                return;
            }
            if (s.rows.size() > 1)
            {
                const auto box = s.SelectionBox();
                const PictureBounds from{{box.left(), box.top(), 0}, {box.right(), box.bottom(), 0}};
                AssemblyPart offset;
                Align(offset, from, s.Bounds(s.draft.parts[at]), Dock(i), true);
                s.Translate({offset.transform.position[0], offset.transform.position[1]});
                return;
            }
            auto& part = s.draft.parts[s.current];
            s.Remember();
            Align(part, s.Bounds(part), s.Bounds(s.draft.parts[at]), Dock(i), s.draft.layers);
            s.Refresh(at);
        });
    }
    if (embedded) side->addWidget(s.drop);
    side->addWidget(s.alignment);

    auto* bottom = new QHBoxLayout;
    const auto message = [this](const QString& text)
    {
        auto* label = new QLabel(text, this);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        return label;
    };
    s.status = message({});
    s.status->setObjectName("AssemblyStatus");
    if (s.draft.layers) bottom->addWidget(s.status, 1);
    else
    {
        // A wrapped hint must not resize the preview and cancel its own drag.
        // The stack measures all three messages at the current width.
        s.partStatus = new QStackedLayout;
        s.dragHint = message("Shift snaps the drag. Press Esc to restore the starting transform.");
        s.dragLimit = message("Position limit reached. Move back toward the group.");
        s.partStatus->addWidget(s.status);
        s.partStatus->addWidget(s.dragHint);
        s.partStatus->addWidget(s.dragLimit);
        bottom->addLayout(s.partStatus, 1);
    }
    auto* close = button("Cancel", "Cancel");
    auto* actionsRow = embedded ? top : bottom;
    actionsRow->addWidget(close);
    connect(close, &QPushButton::clicked, &host, &QDialog::reject);
    if (embedded)
    {
        close->setFlat(true);
        bottom->setContentsMargins(16,6,8,6);
        bottom->addLayout(views);
        if (s.apply)
        {
            s.keep = button("Save to My Kit","Keep");
            s.keep->setFlat(true);
            actionsRow->addWidget(s.keep);
        }
    }
    s.save = button(embedded ? (s.apply ? "Add to scene" : "Save to My Kit") :
                    s.Existing() ? "Apply changes" : "Add group to scene", "Save");
    s.save->setProperty("kind", "primary");
    actionsRow->addWidget(s.save);
    body->addLayout(bottom);
    connect(s.name, &QLineEdit::textChanged, this, [&s] { s.UpdateSave(); });
    const auto finish = [this, &host, &s](bool toKit)
    {
        if (!s.save->isEnabled()) return;
        auto result = s.draft;
        if (!s.Existing()) result.name = s.name->text().trimmed().toStdString();
        const auto& applyDraft = toKit ? s.store : s.apply;
        if (!applyDraft) return;
        const auto error = applyDraft(result);
        if (!error.empty()) { s.status->setText(Text(error)); return; }
        if (toKit && resumePainting)
        {
            s.originalName = result.name;
            s.storedParts = result.parts;
            if (resumePainting())
            {
                s.status->setText("Model saved to My Kit.");
                return;
            }
        }
        host.accept();
    };
    connect(s.save, &QPushButton::clicked, this, [finish, &s] { finish(!s.apply); });
    if (s.keep) connect(s.keep,&QPushButton::clicked,this,[finish] { finish(true); });
    if (embedded)
    {
        (s.keep ? s.keep : s.save)->setShortcut(QKeySequence::Save);
        s.copy->setShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_D));
        new QShortcut(QKeySequence::Delete,s.preview,[&s] { s.remove->click(); },Qt::WidgetShortcut);
        setFocusProxy(s.preview);
    }
    connect(&s.job, &QFutureWatcher<DrawingMeshes>::finished, this, [&s] { s.Finished(); });
    if (s.Existing()) s.Build(s.draft.sources);
    else s.Refresh();
}

void AssemblyDialog::keyPressEvent(QKeyEvent* event)
{
    // The list and preview share a selection. Escape should not discard
    // an entire assembly just because focus is on the list or toolbar.
    if (event->key() == Qt::Key_Escape && page_->ClearGroupSelection()) return;
    QDialog::keyPressEvent(event);
}

void AssemblyDialog::reject()
{
    if (page_->CancelGesture()) return;
    if (page_->Layers() && page_->Dirty() &&
        QMessageBox::question(this, "Discard layer changes?",
            "The new drawings and layout changes in this draft will be lost.",
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard)
        return;
    QDialog::reject();
}

bool AssemblyWorkspace::ClearGroupSelection()
{
    auto& s = *state_;
    if (s.rows.size() < 2 || !s.Ready() || s.dragStart) return false;
    s.Pick(s.current, false);
    return true;
}

bool AssemblyWorkspace::CancelGesture() { return state_->preview->CancelDrag(); }
bool AssemblyWorkspace::Layers() const { return state_->draft.layers; }
bool AssemblyWorkspace::Dirty() const
{
    const auto& s = *state_;
    if (s.name->text().trimmed().toStdString() != s.originalName) return true;
    if (!s.preview->building) return !s.undo.empty() || s.draft.pendingDrawings.contains(s.adding);
    return !std::equal(s.draft.parts.begin(), s.draft.parts.end(), s.storedParts.begin(), s.storedParts.end(),
        [](const auto& a, const auto& b)
        {
            return a.modelId == b.modelId && a.name == b.name && a.transform.position == b.transform.position &&
                   a.transform.rotation == b.transform.rotation && a.transform.scale == b.transform.scale;
        });
}

AssemblyWorkspace::~AssemblyWorkspace()
{
    state_->preview->CancelDrag();
    if (state_->cancel) state_->cancel->store(true);
}
} // namespace SagaEditor
