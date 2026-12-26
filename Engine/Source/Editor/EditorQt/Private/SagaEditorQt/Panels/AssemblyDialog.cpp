// SPDX-License-Identifier: MPL-2.0
#include "AssemblyDialog.h"

#include "DrawingDialog.h"
#include "DrawingPreview.h"
#include "SagaEditor/Kit/PartPicture.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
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
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace SagaEditor
{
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
    out.pivot = frame.topLeft() + QPointF(
        frame.width() * camera.offsetX + (m[12] - camera.eye[0]) * out.pixelsPerUnit,
        frame.height() * camera.offsetY - (m[13] - camera.eye[1]) * out.pixelsPerUnit);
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
    sides(right, Kind::Width);
    sides(up, Kind::Height);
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

namespace
{
QString Text(const std::string& text) { return QString::fromStdString(text); }

std::string Title(const std::string& id) { return id.starts_with("drawing.") ? id.substr(8) : id; }

class AssemblyPreview final : public QWidget
{
public:
    explicit AssemblyPreview(QWidget* parent) : QWidget(parent)
    {
        setObjectName("AssemblyPreview");
        setAccessibleName("Assembly preview");
        setMinimumSize(300, 300);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }

    struct LayerGesture
    {
        LayerHandles frame;
        LayerHandles::Grip grip;
        QPointF press;
    };
    std::function<void(const LayerGesture&, QPointF, bool)> dragLayer;
    std::function<void(bool)> finishLayer;
    std::function<void(int)> picked;
    std::function<void(double, double, bool, bool)> movePart;
    QString hint;

    void Show(std::vector<PictureObject> objects, int current)
    {
        objects_ = std::move(objects);
        current_ = current;
        if (!pressed_) setCursor(objects_.empty() ? Qt::ArrowCursor : Qt::OpenHandCursor);
        Invalidate();
    }

    void Layers()
    {
        view_.flatLayers = true;
        setFocusPolicy(Qt::ClickFocus);
        setMouseTracking(true);
        setAccessibleName("Layer preview");
        Camera(0, 0);
    }

    bool CancelLayerDrag()
    {
        if (!gesture_) return false;
        EndLayerDrag(true);
        return true;
    }

    void Camera(float yaw, float pitch)
    {
        front_ = yaw == 0 && pitch == 0;
        view_.yawDegrees = yaw;
        view_.pitchDegrees = pitch;
        view_.shadow = !front_;
        Invalidate();
    }

private:
    PictureView view_{360, 28, 16, true};
    std::vector<PictureObject> objects_;
    PicturePicking picking_;
    PicturePicking::Hit hit_;
    std::optional<LayerHandles> handles_;
    std::optional<LayerGesture> gesture_;
    int current_ = -1;
    QImage image_;
    QPoint press_, last_;
    bool pressed_ = false, orbit_ = false, front_ = false;

    void Invalidate()
    {
        image_ = {};
        handles_.reset();
        picking_.hits.clear();
        update();
    }

    QRect Frame() const
    {
        const int margin = view_.flatLayers ? 32 : 0;
        const int side = std::max(1, std::min(width(), height()) - 2 * margin);
        return {(width() - side) / 2, (height() - side) / 2, side, side};
    }

    void Render()
    {
        view_.size = orbit_ || picking_.holdFrame ? 168 : std::min(448, Frame().width());
        const auto picture = RenderPicture(objects_, view_, &picking_);
        if (picture.rgba8.empty()) return;
        const int n = view_.size;
        image_ = QImage(picture.rgba8.data(), n, n, QImage::Format_RGBA8888).copy();
        if (current_ < 0 || current_ >= int(objects_.size())) return;
        if (view_.flatLayers) handles_ = LayerHandles::Project(objects_[current_], picking_, Frame());
        // Outline the visible silhouette. Leave the material and texture intact.
        const auto color = palette().base().color().lightness() < 128 ? QColor("#79C8FF") : QColor("#155CBE");
        const auto selected = [this](int i) { return picking_.hits[i].object == current_; };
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
        auto dot = palette().text().color();
        dot.setAlpha(32);
        painter.setPen(dot);
        for (int y = height() / 2 % 20; y < height(); y += 20)
            for (int x = width() / 2 % 20; x < width(); x += 20)
                painter.drawPoint(x, y);
        if (objects_.empty())
        {
            painter.setPen(palette().text().color());
            painter.drawText(rect().adjusted(24, 12, -24, -12), Qt::AlignCenter | Qt::TextWordWrap, hint);
            return;
        }
        if (image_.isNull()) Render();
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const auto frame = Frame();
        painter.drawImage(frame, image_);
        if (!handles_) return;
        const auto& box = *handles_;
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
        finishLayer(cancel);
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

    void mousePressEvent(QMouseEvent* e) override
    {
        if (pressed_ || objects_.empty() || e->button() != Qt::LeftButton) return;
        if (image_.isNull()) Render();
        press_ = last_ = e->pos();
        hit_ = {};
        const auto frame = Frame();
        auto grip = handles_ ? handles_->Hit(e->position()) : LayerHandles::Grip{};
        if (grip.kind == LayerHandles::Kind::None && frame.contains(press_) && !picking_.hits.empty())
        {
            const auto p = press_ - frame.topLeft();
            hit_ = picking_.hits[(p.y() * view_.size / frame.height()) * view_.size +
                                 p.x() * view_.size / frame.width()];
            if (front_ && hit_.object >= 0 && picked) picked(hit_.object);
        }
        if (view_.flatLayers)
        {
            if (!dragLayer || !finishLayer || current_ < 0 || current_ >= int(objects_.size())) return;
            if (grip.kind == LayerHandles::Kind::None)
            {
                // Only rendered pixels select a layer. The empty part of its
                // rectangle must still let you select the layer behind it.
                if (hit_.object != current_) return;
                grip = {LayerHandles::Kind::Move, e->position()};
                // Picking another layer may have invalidated the old overlay.
                handles_ = LayerHandles::Project(objects_[current_], picking_, frame);
            }
            if (!handles_) return;
            gesture_ = LayerGesture{*handles_, grip, e->position()};
            pressed_ = true;
            dragLayer(*gesture_, gesture_->press, false);
        }
        else pressed_ = true;
        setCursor(Qt::ClosedHandCursor);
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        if (!pressed_) { if (view_.flatLayers) Hover(e->position()); return; }
        if (!orbit_ && !picking_.holdFrame && (e->pos() - press_).manhattanLength() < 4) return;
        if (gesture_)
        {
            picking_.holdFrame = true;
            dragLayer(*gesture_, e->position(), e->modifiers().testFlag(Qt::ShiftModifier));
            return;
        }
        if (front_)
        {
            if (hit_.object < 0 || !movePart) return;
            const bool first = !picking_.holdFrame;
            picking_.holdFrame = true;
            const auto delta = e->pos() - press_;
            const double units = hit_.unitsPerFrame / Frame().width();
            movePart(delta.x() * units, -delta.y() * units, first, e->modifiers().testFlag(Qt::ShiftModifier));
            return;
        }
        orbit_ = true;
        const auto d = e->pos() - last_;
        last_ = e->pos();
        Camera(view_.yawDegrees - d.x() * 0.6f, std::clamp(view_.pitchDegrees + d.y() * 0.6f, -85.f, 85.f));
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if (!pressed_ || e->button() != Qt::LeftButton) return;
        if (gesture_)
        {
            if (picking_.holdFrame || (e->pos() - press_).manhattanLength() >= 4)
                dragLayer(*gesture_, e->position(), e->modifiers().testFlag(Qt::ShiftModifier));
            EndLayerDrag(false);
            return;
        }
        pressed_ = false;
        setCursor(Qt::OpenHandCursor);
        if (orbit_ || picking_.holdFrame)
        {
            orbit_ = picking_.holdFrame = false;
            Invalidate();
        }
        else if (!front_ && hit_.object >= 0 && picked) picked(hit_.object);
    }

    void resizeEvent(QResizeEvent* event) override
    {
        if (view_.flatLayers) Invalidate();
        QWidget::resizeEvent(event);
    }

    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Escape && CancelLayerDrag()) return;
        QWidget::keyPressEvent(event);
    }

    void focusOutEvent(QFocusEvent* event) override
    {
        CancelLayerDrag();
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

struct AssemblyDialog::State
{
    DrawingAssembly draft;
    Read read;
    Apply apply;
    int current = -1;
    struct Step { std::vector<AssemblyPart> parts; int current; };
    std::vector<Step> undo, redo;
    std::optional<Step> layerStart;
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
    QPushButton *back = nullptr, *forward = nullptr, *add = nullptr, *copy = nullptr, *remove = nullptr, *save = nullptr;
    QPushButton *draw = nullptr, *edit = nullptr, *up = nullptr, *down = nullptr;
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

    void Remember() { Remember({draft.parts, current}); }

    void DragLayer(const AssemblyPreview::LayerGesture& drag, QPointF cursor, bool snap)
    {
        if (!draft.layers || current < 0 || !Ready()) return;
        if (!layerStart) layerStart = Step{draft.parts, current};
        const auto& start = layerStart->parts[current].transform;
        draft.parts[current].transform = drag.frame.Drag(start, drag.grip, drag.press, cursor, snap);
        Refresh();
    }

    void FinishLayer(bool discard)
    {
        if (!layerStart) return;
        auto before = std::move(*layerStart);
        layerStart.reset();
        const auto& a = before.parts[current].transform;
        const auto& b = draft.parts[current].transform;
        // Defer history changes until release. Escape, picking a layer and
        // a drag back to the starting point must all preserve the redo stack.
        if (discard) draft.parts = std::move(before.parts);
        else if (a.position != b.position || a.rotation != b.rotation || a.scale != b.scale)
            Remember(std::move(before));
        Refresh();
    }

    void Restore(std::vector<Step>& from, std::vector<Step>& to)
    {
        if (cancel || layerStart || from.empty()) return;
        to.push_back({std::move(draft.parts), current});
        draft.parts = std::move(from.back().parts);
        current = from.back().current;
        from.pop_back();
        Refresh();
    }

    bool Ready() const
    {
        return !cancel && std::all_of(draft.parts.begin(), draft.parts.end(),
            [this](const auto& p) { return meshes.contains(p.modelId); });
    }

    void UpdateSave()
    {
        save->setEnabled(!layerStart && Ready() && draft.parts.size() >= 2 && !name->text().trimmed().isEmpty());
    }

    void Refresh(int relativeTo = -1)
    {
        const bool loaded = Ready();
        const bool ready = loaded && !layerStart;
        const bool active = ready && current >= 0;
        if (draft.layers) preview->setEnabled(loaded);
        const bool space = ready && draft.parts.size() < DrawingAssembly::MaxParts;
        back->setEnabled(ready && !undo.empty());
        forward->setEnabled(ready && !redo.empty());
        list->setEnabled(ready);
        add->setEnabled(space && models->count() > 0);
        models->setEnabled(space);
        draw->setEnabled(space && !Existing());
        edit->setEnabled(active && !Existing());
        up->setEnabled(active && current > 0);
        down->setEnabled(active && current + 1 < int(draft.parts.size()));
        copy->setEnabled(!Existing() && active && space);
        remove->setEnabled(!Existing() && active);
        fields->setEnabled(active);
        alignment->setEnabled(active && draft.parts.size() >= 2);
        UpdateSave();
        count->setText(QString(draft.layers ? "Layers  ·  %1" : "Parts  ·  %1").arg(draft.parts.size()));
        const QSignalBlocker block(list);
        while (list->count() > int(draft.parts.size())) delete list->takeItem(list->count() - 1);
        if (relativeTo < 0 && reference->currentIndex() >= 0) relativeTo = reference->currentData().toInt();
        reference->clear();
        std::vector<PictureObject> objects;
        for (int i = 0; i < int(draft.parts.size()); ++i)
        {
            const auto& part = draft.parts[i];
            auto* row = list->item(i);
            if (!row) row = new QListWidgetItem(list);
            row->setText(Text(part.name));
            row->setToolTip(Text(part.modelId));
            if (i != current) reference->addItem(Text(part.name), i);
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
        list->setCurrentRow(current);
        reference->setCurrentIndex(std::max(0, reference->findData(relativeTo)));
        preview->hint = cancel ? "Preparing models..." : Existing() ? "Could not load the group." :
            draft.layers ? "Draw a layer or choose a flat drawing from Kit. The top row is in front." :
            "Choose a project model and click Add part.\nNew parts stack on the selected part.";
        preview->Show(std::move(objects), current);
        size->clear();
        if (active || layerStart)
        {
            const auto& part = draft.parts[current];
            const auto& t = part.transform;
            const auto angles = RotationToEulerDegrees(t.rotation);
            for (int axis = 0; axis < 3; ++axis)
                for (int row = 0; row < 3; ++row)
                {
                    const QSignalBlocker stop(values[row][axis]);
                    values[row][axis]->setValue(row == 0 ? t.position[axis] :
                                                row == 1 ? angles[axis] : t.scale[axis]);
                }
            const auto box = Bounds(part);
            auto dimensions = QString("%1 × %2").arg(box.high[0] - box.low[0], 0, 'f', 2)
                .arg(box.high[1] - box.low[1], 0, 'f', 2);
            if (!draft.layers) dimensions += QString(" × %1").arg(box.high[2] - box.low[2], 0, 'f', 2);
            size->setText(dimensions);
        }
        if (layerStart)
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
        status->setText(cancel ? "Preparing models..." : Existing() ?
            "Only local transforms will change. The group keeps its parts." :
            draft.parts.size() < 2 ? "Add at least two parts to create a group." :
            "The group will be added to the active scene. Each part stays editable.");
    }

    void Move(int delta)
    {
        const int next = current + delta;
        if (!draft.layers || !Ready() || current < 0 || next < 0 || next >= int(draft.parts.size())) return;
        const int anchor = reference->currentData().toInt();
        Remember();
        if (draft.MoveLayer(std::size_t(current), std::size_t(next)))
        {
            const int previous = std::exchange(current, next);
            Refresh(anchor == next ? previous : anchor);
        }
    }

    void Add(AssemblyPart part, bool duplicate = false)
    {
        Remember();
        const auto base = Title(part.modelId);
        part.name = base;
        for (int n = 2; std::any_of(draft.parts.begin(), draft.parts.end(),
             [&](const auto& p) { return p.name == part.name; }); ++n) part.name = base + " " + std::to_string(n);
        if (draft.layers)
        {
            // New shapes share the group origin. Offset a duplicate just enough
            // to grab the original again without having to find it in the list.
            if (duplicate)
            {
                part.transform.position[0] += 0.1;
                part.transform.position[1] -= 0.1;
            }
            current = std::max(0, current);
            draft.parts.insert(draft.parts.begin() + current, std::move(part));
            draft.SpaceNewLayers();
            Refresh(current + 1);
            return;
        }
        const auto referenceRow = current;
        const auto box = Bounds(part);
        if (current >= 0) Align(part, box, Bounds(draft.parts[current]), Dock::Above);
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
            }, DrawingDialog::Start::Layer);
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
    : QDialog(parent), state_(std::make_unique<State>())
{
    auto& s = *state_;
    s.draft = std::move(draft);
    s.read = std::move(read);
    s.apply = std::move(apply);
    if (s.Existing()) s.current = 0;
    setObjectName("SagaAssemblyDialog");
    setWindowTitle(s.draft.layers ? "2D layers  |  Saga Canvas" : "Assemble parts  |  Saga Canvas");
    resize(964, 630);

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
    body->setContentsMargins(16, 16, 16, 16);
    body->setSpacing(12);
    auto* top = new QHBoxLayout;
    top->addWidget(section("Saga Canvas"));
    top->addSpacing(12);
    s.name = new QLineEdit(Text(s.draft.name), this);
    s.name->setObjectName("AssemblyName");
    s.name->setAccessibleName("Group name");
    s.name->setReadOnly(s.Existing());
    if (!s.Existing()) s.name->setMaxLength(64);
    top->addWidget(s.name, 1);
    top->addSpacing(12);
    top->addWidget(s.back = button("Undo", "Undo"));
    top->addWidget(s.forward = button("Redo", "Redo"));
    s.back->setShortcut(QKeySequence::Undo);
    s.forward->setShortcut(QKeySequence::Redo);
    connect(s.back, &QPushButton::clicked, this, [&s] { s.Restore(s.undo, s.redo); });
    connect(s.forward, &QPushButton::clicked, this, [&s] { s.Restore(s.redo, s.undo); });
    body->addLayout(top);

    auto* content = new QHBoxLayout;
    content->setSpacing(16);
    body->addLayout(content, 1);
    auto* left = new QVBoxLayout;
    content->addLayout(left, 1);
    s.preview = new AssemblyPreview(this);
    left->addWidget(s.preview, 1);
    auto* views = new QHBoxLayout;
    auto* guide = new QLabel("Click to select. Drag to orbit.", this);
    guide->setWordWrap(true);
    views->addWidget(guide, 1);
    auto* front = button("Front", "Front");
    auto* iso = button("3D", "ThreeD");
    views->addWidget(front);
    views->addWidget(iso);
    left->addLayout(views);
    connect(front, &QPushButton::clicked, this, [&s, guide]
    {
        s.preview->Camera(0, 0);
        guide->setText("Drag to move. Hold Shift to snap to 0.1 units.");
    });
    connect(iso, &QPushButton::clicked, this, [&s, guide]
    {
        s.preview->Camera(28, 16);
        guide->setText("Click to select. Drag to orbit.");
    });

    if (s.draft.layers)
    {
        s.preview->Layers();
        front->hide();
        iso->hide();
        guide->setText("Drag a corner to resize, a side to stretch or the circle to rotate around the gold pivot. "
                       "Shift snaps moves and turns.");
        s.preview->dragLayer = [&s](const AssemblyPreview::LayerGesture& drag, QPointF at, bool snap)
        { s.DragLayer(drag, at, snap); };
        s.preview->finishLayer = [&s](bool discard) { s.FinishLayer(discard); };
    }

    auto* panel = new QWidget(this);
    panel->setFixedWidth(340);
    auto* side = new QVBoxLayout(panel);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(8);
    content->addWidget(panel);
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
    const bool chooseModel = !s.Existing() && (!s.draft.layers || !models.empty());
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
    s.list->setMinimumHeight(84);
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
    connect(s.copy, &QPushButton::clicked, this, [&s] { s.Add(s.draft.parts[s.current], true); });
    connect(s.remove, &QPushButton::clicked, this, [&s]
    {
        s.Remember();
        s.draft.parts.erase(s.draft.parts.begin() + s.current);
        s.draft.SpaceNewLayers();
        s.current = std::min(s.current, int(s.draft.parts.size()) - 1);
        s.Refresh();
    });
    s.preview->picked = [&s](int index) { if (s.list->isEnabled()) s.list->setCurrentRow(index); };
    s.preview->movePart = [&s](double dx, double dy, bool first, bool snap)
    {
        if (s.current < 0 || !s.fields->isEnabled()) return;
        if (first) s.Remember();
        if (s.undo.empty() || s.undo.back().current != s.current) return;
        const auto& start = s.undo.back().parts[s.current].transform.position;
        auto& p = s.draft.parts[s.current].transform.position;
        const auto move = [snap](double v) { return std::clamp(snap ? std::round(v * 10) / 10 : v, -1e5, 1e5); };
        p[0] = move(start[0] + dx);
        p[1] = move(start[1] + dy);
        s.Refresh();
    };
    connect(s.list, &QListWidget::currentRowChanged, this, [&s](int index)
    {
        if (index < 0 || s.current == index) return;
        const auto previous = std::exchange(s.current, index);
        s.Refresh(previous);
    });

    auto* metrics = new QHBoxLayout;
    metrics->addWidget(section("Transform"));
    metrics->addStretch();
    metrics->addWidget(s.size = new QLabel(this));
    s.size->setObjectName("AssemblySize");
    s.size->setToolTip(s.draft.layers ? "Width × height in group coordinates" :
                       "Width × height × depth in group coordinates");
    side->addLayout(metrics);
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
            const int at = s.reference->currentData().toInt();
            auto& part = s.draft.parts[s.current];
            s.Remember();
            Align(part, s.Bounds(part), s.Bounds(s.draft.parts[at]), Dock(i), s.draft.layers);
            s.Refresh(at);
        });
    }
    side->addWidget(s.alignment);

    auto* bottom = new QHBoxLayout;
    s.status = new QLabel(this);
    s.status->setObjectName("AssemblyStatus");
    s.status->setTextFormat(Qt::PlainText);
    s.status->setWordWrap(true);
    bottom->addWidget(s.status, 1);
    auto* close = button("Cancel", "Cancel");
    bottom->addWidget(close);
    connect(close, &QPushButton::clicked, this, &QDialog::reject);
    s.save = button(s.Existing() ? "Apply changes" : "Add group to scene", "Save");
    s.save->setProperty("kind", "primary");
    bottom->addWidget(s.save);
    body->addLayout(bottom);
    connect(s.name, &QLineEdit::textChanged, this, [&s] { s.UpdateSave(); });
    connect(s.save, &QPushButton::clicked, this, [this, &s]
    {
        if (!s.Existing()) s.draft.name = s.name->text().trimmed().toStdString();
        const auto error = s.apply(s.draft);
        if (error.empty()) accept();
        else s.status->setText(Text(error));
    });
    connect(&s.job, &QFutureWatcher<DrawingMeshes>::finished, this, [&s] { s.Finished(); });
    if (s.Existing()) s.Build(s.draft.sources);
    else s.Refresh();
}

void AssemblyDialog::reject()
{
    const auto& s = *state_;
    if (s.preview->CancelLayerDrag()) return;
    if (s.draft.layers && (!s.undo.empty() || s.draft.pendingDrawings.contains(s.adding)) &&
        QMessageBox::question(this, "Discard layer changes?",
            "The new drawings and layout changes in this draft will be lost.",
            QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Cancel) != QMessageBox::Discard)
        return;
    QDialog::reject();
}

AssemblyDialog::~AssemblyDialog()
{
    state_->preview->CancelLayerDrag();
    if (state_->cancel) state_->cancel->store(true);
}
} // namespace SagaEditor
