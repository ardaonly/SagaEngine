// SPDX-License-Identifier: MPL-2.0
#include "DrawingDialog.h"
#include "CanvasWorkspace.h"
#include "DrawingPreview.h"
#include "FaceModel.h"
#include "PaintCanvas.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QSignalBlocker>
#include <QSlider>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QWheelEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QStackedLayout>
#include <QResizeEvent>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <optional>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
// Keep every tool reachable when the inspector or a narrow monitor reduces
// the drawing area. The same buttons keep their shortcuts and checked state.
class DrawingTools final : public QFrame
{
public:
    explicit DrawingTools(QWidget* parent) : QFrame(parent)
    {
        setProperty("role","card");
        setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        setAccessibleName("Drawing tools");
        row = new QHBoxLayout(this);
        row->setContentsMargins(4,4,4,4);
        row->setSpacing(3);
    }
    void addWidget(QToolButton* button)
    {
        button->setAccessibleName(button->text());
        row->addWidget(button);
        buttons.push_back(button);
    }
    void addSeparator() { row->addSpacing(6); }
    void finish() { row->addStretch(); }
private:
    QHBoxLayout* row;
    std::vector<QToolButton*> buttons;
    void resizeEvent(QResizeEvent* e) override
    {
        QFrame::resizeEvent(e);
        int expanded = 40;
        for (auto* b : buttons)
            expanded += b->fontMetrics().horizontalAdvance(b->text()) + b->iconSize().width() + 40;
        for (auto* b : buttons)
            b->setToolButtonStyle(width() < expanded ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    }
};

struct Corner
{
    QString id;
    QPointF position;
    // Absolute profile coordinates, in the same space as the anchor and pivot.
    std::optional<QPointF> incoming{}, outgoing{};

    void moveTo(QPointF next)
    {
        if (incoming) *incoming += next - position;
        if (outgoing) *outgoing += next - position;
        position = next;
    }
    bool operator==(const Corner&) const = default;
};

struct Shape
{
    std::vector<Corner> points;
    QColor fill{31, 94, 255};
    QPointF pivot;
    double thickness = 0;
    bool closed = false;
    bool operator==(const Shape&) const = default;
};

constexpr int MaxPoints = 256;

// A cylinder has an editable circular profile. Boxes open in FaceModel.
Shape Cylinder()
{
    Shape result;
    result.closed = true;
    result.thickness = 1;
    for (int i = 0; i < 32; ++i)
    {
        const auto angle = i * std::numbers::pi / 16;
        result.points.push_back({"p" + QString::number(i + 1),
                                 {0.65 * std::cos(angle), 0.65 * std::sin(angle)}});
    }
    return result;
}

struct SampledOutline
{
    QPolygonF path;
    std::vector<int> anchors; // Each knot's starting vertex in the sampled path.
    int steps = 16;
    bool fits = true;
};

QPointF Cubic(const Corner& a, const Corner& b, double t)
{
    const double u = 1 - t;
    const auto q = a.outgoing.value_or(a.position), r = b.incoming.value_or(b.position);
    return (u*u*u * a.position + t*t*t * b.position) + (3*u*t) * (u*q + t*r);
}

SampledOutline Sample(const Shape& shape)
{
    SampledOutline result;
    const int n = int(shape.points.size());
    const int edges = shape.closed ? n : n - 1;
    const auto curved = [&](int i)
    {
        return i < edges && (shape.points[i].outgoing || shape.points[(i+1)%n].incoming);
    };
    int curves = 0;
    for (int i = 0; i < edges; ++i) curves += curved(i) ? 1 : 0;
    // Match ProfileCompiler.cs, even at the limit of the compiled profile.
    while (result.steps > 4 && n + (result.steps - 1) * curves > MaxPoints) result.steps /= 2;
    result.fits = n + (result.steps - 1) * curves <= MaxPoints;
    for (int i = 0; i < n; ++i)
    {
        result.anchors.push_back(int(result.path.size()));
        result.path << shape.points[i].position;
        if (curved(i))
            for (int j = 1; j < result.steps; ++j)
                result.path << Cubic(shape.points[i], shape.points[(i+1)%n], double(j) / result.steps);
    }
    return result;
}

QRectF Bounds(const Shape& shape) { return Sample(shape).path.boundingRect(); }

bool InRange(QPointF p)
{
    return std::abs(p.x()) <= 16384 && std::abs(p.y()) <= 16384;
}

// Indices refer to sampled edges so the highlighted segment matches the cooked contour.
struct OutlineIssue
{
    QString message;
    int firstEdge = -1;
    int secondEdge = -1;
    int point = -1;
};

OutlineIssue CheckOutline(const Shape& shape)
{
    if (shape.points.size() < 3) return {"Add at least three points."};
    if (!shape.closed) return {"Click the first point or choose Close shape."};
    for (const auto& point : shape.points)
        if (!InRange(point.position) || (point.incoming && !InRange(*point.incoming)) ||
            (point.outgoing && !InRange(*point.outgoing)))
            return {"Keep points and curve handles inside +/-16384 units."};
    auto sampled = Sample(shape);
    if (!sampled.fits) return {"Simplify the outline or straighten a curve to fit 256 vertices."};
    auto& points = sampled.path;
    const int n = int(points.size());
    std::map<std::pair<float, float>, int> positions;
    for (int i = 0; i < n; ++i)
    {
        const auto offset = points[i] - shape.pivot;
        const auto xy = std::pair{float(offset.x()), float(offset.y())};
        points[i] = {xy.first, xy.second};
        const auto [other, added] = positions.emplace(xy, i);
        if (!added)
            return {QString("Points %1 and %2 overlap. Drag one away or click again to select the other.")
                        .arg(other->second + 1).arg(i + 1), -1, -1, i};
    }
    const auto turn = [](QPointF a, QPointF b, QPointF c)
    { return (b.x()-a.x()) * (c.y()-a.y()) - (b.y()-a.y()) * (c.x()-a.x()); };
    for (int i = 0; i < n; ++i)
    {
        const auto a = points[i], b = points[(i+1)%n], c = points[(i+2)%n];
        if (QLineF(a, b).length() < 0.00001)
            return {QString("Edge %1 is too short. Move its points apart.").arg(i + 1), i, -1, i};
        if (turn(a, b, c) == 0 && QPointF::dotProduct(b - a, c - b) < 0)
            return {QString("The outline doubles back at point %1. Move or delete it.").arg((i+1)%n + 1),
                    i, (i+1)%n, (i+1)%n};
        for (int j = i + 2; j < n; ++j)
        {
            if (i == 0 && j == n - 1) continue;
            const auto p = points[j], q = points[(j+1)%n];
            if (std::max(a.x(), b.x()) < std::min(p.x(), q.x()) ||
                std::max(p.x(), q.x()) < std::min(a.x(), b.x()) ||
                std::max(a.y(), b.y()) < std::min(p.y(), q.y()) ||
                std::max(p.y(), q.y()) < std::min(a.y(), b.y())) continue;
            if (turn(a,b,p) * turn(a,b,q) <= 0 && turn(p,q,a) * turn(p,q,b) <= 0)
                return {QString("Edges %1 and %2 touch or cross. Move a highlighted point.").arg(i + 1).arg(j + 1),
                        i, j};
        }
    }
    return {};
}

// Only a single closed profile is editable. Never reinterpret mesh buffers as drawings.
std::optional<Shape> ReadShape(const std::string& source)
{
    if (source.empty()) return Shape{};
    const auto model = QJsonDocument::fromJson(QByteArray::fromStdString(source)).object();
    const auto geometry = model["geometry"].toObject();
    const auto profile = geometry["profile"].toObject();
    const auto material = model["material"].toObject();
    const auto rgba = material["baseColor"].toArray();
    const auto points = profile["points"].toArray();
    const auto pivot = profile["pivot"].toArray();
    const auto depth = profile["thickness"].toDouble(profile.contains("thickness") ? -1 : 0);
    const auto layer = profile["layerId"].toString();
    if (model["schemaVersion"].toInt() != 2 || model["kind"].toString() != "static-model" ||
        model["provenance"].toObject()["origin"].toString().isEmpty() ||
        geometry.size() != 1 || layer.trimmed().isEmpty() || layer.size() > 128 ||
        pivot.size() != 2 || !profile["closed"].toBool() ||
        depth < 0 || depth > 16384 || (depth > 0 && depth < 0.00001) ||
        points.size() < 3 || points.size() > MaxPoints ||
        material["shaderDependency"].toString() != "renderer.solid" || rgba.size() != 4 ||
        rgba[3].toDouble() != 1) return {};
    for (auto key : profile.keys())
        if (key != "layerId" && key != "points" && key != "pivot" && key != "closed" &&
            key != "thickness" && key != "uvRect" && key != "bodyUv") return {};
    for (const auto& p : pivot)
        if (!p.isDouble() || std::abs(p.toDouble()) > 16384) return {};
    for (const auto key : {"bodyUv", "uvRect"})
    {
        if (!profile.contains(key)) continue;
        const auto coords = profile[key].toArray();
        const bool rect = QString::fromLatin1(key) == "uvRect";
        if (coords.size() != (rect ? 4 : 2)) return {};
        for (const auto& value : coords)
            if (!value.isDouble() || value.toDouble() < 0 || value.toDouble() > 1) return {};
        if (rect && (float(coords[0].toDouble()) >= float(coords[2].toDouble()) ||
                     float(coords[1].toDouble()) >= float(coords[3].toDouble()))) return {};
    }
    for (const auto v : rgba)
        if (!v.isDouble() || v.toDouble() < 0 || v.toDouble() > 1) return {};
    Shape shape;
    shape.thickness = depth;
    shape.pivot = {pivot[0].toDouble(), pivot[1].toDouble()};
    shape.fill = QColor::fromRgbF(float(rgba[0].toDouble()), float(rgba[1].toDouble()), float(rgba[2].toDouble()));
    shape.closed = true;
    for (const auto value : points)
    {
        const auto item = value.toObject();
        const auto id = item["id"].toString();
        const auto xy = item["position"].toArray();
        for (const auto& key : item.keys())
            if (key != "id" && key != "position" && key != "inHandle" && key != "outHandle") return {};
        if (id.trimmed().isEmpty() || id.size() > 128 || xy.size() != 2 ||
            !xy[0].isDouble() || !xy[1].isDouble() || std::abs(xy[0].toDouble()) > 16384 ||
            std::abs(xy[1].toDouble()) > 16384 ||
            std::any_of(shape.points.begin(), shape.points.end(), [&](const Corner& p) { return p.id == id; }))
            return {};
        Corner corner{id, {xy[0].toDouble(), xy[1].toDouble()}};
        const auto readHandle = [&](const QString& key, std::optional<QPointF>& handle)
        {
            if (!item.contains(key)) return true;
            const auto coords = item[key].toArray();
            if (coords.size() != 2 || !coords[0].isDouble() || !coords[1].isDouble()) return false;
            handle = QPointF(coords[0].toDouble(), coords[1].toDouble());
            return InRange(*handle);
        };
        if (!readHandle("inHandle", corner.incoming) || !readHandle("outHandle", corner.outgoing)) return {};
        shape.points.push_back(std::move(corner));
    }
    return shape;
}

std::string Source(const Shape& shape, const std::string& id, const std::string& original)
{
    auto model = QJsonDocument::fromJson(QByteArray::fromStdString(original)).object();
    model["schemaVersion"] = 2;
    model["assetId"] = QString::fromStdString(id);
    model["kind"] = "static-model";
    if (original.empty())
        model["provenance"] = QJsonObject{{"license", "LicenseRef-Project"}, {"author", "Project author"},
                                           {"origin", "Saga Studio drawing"}};
    QJsonArray points;
    for (const auto& p : shape.points)
    {
        const auto xy = [](QPointF v) { return QJsonArray{v.x(), v.y()}; };
        QJsonObject point{{"id", p.id}, {"position", xy(p.position)}};
        if (p.incoming) point["inHandle"] = xy(*p.incoming);
        if (p.outgoing) point["outHandle"] = xy(*p.outgoing);
        points.append(point);
    }
    auto profile = model["geometry"].toObject()["profile"].toObject();
    if (original.empty())
        profile = QJsonObject{{"layerId", "shape"}, {"closed", true}};
    profile["pivot"] = QJsonArray{shape.pivot.x(), shape.pivot.y()};
    profile["points"] = points;
    if (shape.thickness > 0) profile["thickness"] = shape.thickness;
    else profile.remove("thickness");
    model["geometry"] = QJsonObject{{"profile", profile}};
    const auto& c = shape.fill;
    auto material = model["material"].toObject();
    const auto rgba = material["baseColor"].toArray();
    if (rgba.size() != 4 ||
        c != QColor::fromRgbF(float(rgba[0].toDouble()), float(rgba[1].toDouble()), float(rgba[2].toDouble())))
        material["baseColor"] = QJsonArray{c.redF(), c.greenF(), c.blueF(), 1};
    material["shaderDependency"] = "renderer.solid";
    model["material"] = material;
    return QJsonDocument(model).toJson(QJsonDocument::Indented).toStdString();
}

class Surface final : public QWidget
{
public:
    explicit Surface(Shape initial, QWidget* parent) : QWidget(parent), shape(std::move(initial))
    {
        setObjectName("SagaDrawingSurface");
        setMinimumSize(280, 240);
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
        setAccessibleName("Drawing surface");
        setAcceptDrops(true);
        fit();
    }

    bool loadTexture(const QJsonObject& model)
    {
        const auto material = model["material"].toObject();
        if (!material.contains("albedo")) return true;
        const auto image = material["albedo"].toObject();
        const int w = image["width"].toInt(), h = image["height"].toInt();
        if (w < 1 || w > 2048 || h < 1 || h > 2048) return false;
        const auto bytes = QByteArray::fromBase64(image["rgba8"].toString().toLatin1(),
                                                  QByteArray::AbortOnBase64DecodingErrors);
        if (bytes.size() != w * h * 4) return false;
        texture = QImage(reinterpret_cast<const uchar*>(bytes.constData()), w, h, QImage::Format_RGBA8888).copy();
        const auto rect = model["geometry"].toObject()["profile"].toObject()["uvRect"].toArray();
        sample = rect.isEmpty() ? QRectF(0, 0, w, h)
            : QRectF(QPointF(w * rect[0].toDouble(), h * rect[1].toDouble()),
                     QPointF(w * rect[2].toDouble(), h * rect[3].toDouble()));
        return !texture.isNull();
    }

    Shape shape;
    OutlineIssue issue;
    bool snap = true;
    int selected = -1;
    std::function<void()> changed;
    bool canUndo() const { return !undo.empty(); }
    bool canRedo() const { return !redo.empty(); }
    bool dragging() const { return start.has_value(); }
    bool sizing = false;
    // A local tracing guide belongs to the view, never to Shape or the saved asset.
    QImage reference;
    QPointF referenceCenter;
    QSizeF referenceSize;
    double opacity = 0.4;
    void loadReference(const QString& path)
    {
        if (dragging() || panButton != Qt::NoButton) return;
        if (path.isEmpty())
        {
            reference = {};
            feedback.clear();
            refresh();
            return;
        }
        const QFileInfo file(path);
        const auto type = file.suffix().toLower();
        const bool jpeg = (type == "jpg" || type == "jpeg") &&
                          QImageReader::supportedImageFormats().contains("jpeg");
        QImage image;
        if ((jpeg || type == "png") && file.isFile() && file.size() <= 32 * 1024 * 1024)
        {
            QImageReader reader(path, jpeg ? "jpeg" : "png");
            reader.setAutoDetectImageFormat(false);
            reader.setAutoTransform(true);
            const auto size = reader.size();
            if (!size.isEmpty() && size.width() <= 4096 && size.height() <= 4096)
                image = reader.read();
        }
        if (image.isNull())
            feedback = "Try a PNG up to 4096 pixels per side and 32 MB.";
        else
        {
            reference = std::move(image);
            referenceCenter = viewCenter;
            const auto side = 0.84 * std::min(width(),height()) / scale();
            referenceSize = QSizeF(reference.size()).scaled(side,side,Qt::KeepAspectRatio);
            feedback.clear();
        }
        refresh();
        setFocus();
    }
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        const auto files = event->mimeData()->urls();
        if (!dragging() && files.size() == 1 && files.front().isLocalFile() &&
            event->possibleActions().testFlag(Qt::CopyAction))
        {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }
    void dropEvent(QDropEvent* event) override
    {
        const auto files = event->mimeData()->urls();
        if (files.size() != 1 || !files.front().isLocalFile() ||
            !event->possibleActions().testFlag(Qt::CopyAction)) return;
        loadReference(files.front().toLocalFile());
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
    enum class Tool { Pen, Pivot, Curve, Pencil, Rectangle, Ellipse };
    Tool tool = Tool::Pen;
    QString feedback;

    std::function<void()> viewChanged;
    double magnification() const { return zoom; }

    void zoomBy(double factor) { zoomAt(center(), factor); }

    void resetView(bool frame = false)
    {
        if (start || panButton != Qt::NoButton) return;
        manualView = false;
        fit(frame);
        redrawView();
    }

    bool cancelPan()
    {
        if (panButton == Qt::NoButton) return false;
        viewCenter = panCenter;
        manualView = wasManual;
        endPan();
        return true;
    }

    void setPivot(QPointF position)
    {
        if (start || panButton != Qt::NoButton || shape.points.empty() ||
            !InRange(position) || position == shape.pivot) return;
        const Shape before = shape;
        feedback.clear();
        manualView = true;
        shape.pivot = position;
        record(before);
    }

    void choose(Tool next)
    {
        if (start || panButton != Qt::NoButton || (next == Tool::Pivot && shape.points.empty()) ||
            (next > Tool::Curve && !shape.points.empty())) return;
        tool = next;
        feedback.clear();
        setFocus();
        refresh();
    }

    void stamp(Canvas::Symbol symbol)
    {
        if (dragging() || panButton != Qt::NoButton || !shape.points.empty()) return;
        const auto before = shape;
        QPolygonF path;
        if (symbol == Canvas::Symbol::Star)
        {
            for (int i = 0; i < 10; ++i)
            {
                const double angle = i * std::numbers::pi / 5;
                const double r = i % 2 ? 0.68 : 1.45;
                path << QPointF(-r * std::sin(angle), r * std::cos(angle));
            }
        }
        else if (symbol == Canvas::Symbol::Bolt)
            path = {{0.17,1.4},{-1,-0.2},{-0.24,-0.2},{-0.49,-1.4},{1,0.35},{0.16,0.35},{0.7,1.4}};
        else if (symbol == Canvas::Symbol::Shield)
            path = {{0,1.4},{-1.2,0.93},{-1.1,-0.37},{-0.75,-0.88},{0,-1.4},
                    {0.75,-0.88},{1.1,-0.37},{1.2,0.93}};
        else return;
        for (const auto& p : path) shape.points.push_back({nextId(),p});
        shape.closed = true;
        selected = -1;
        feedback.clear();
        tool = Tool::Pen;
        resetView();
        record(before);
        setFocus();
    }

    void mirror(bool vertical)
    {
        if (start || shape.points.size() < 2) return;
        feedback.clear();
        const Shape before = shape;
        const auto reflect = [&](QPointF p)
        {
            if (vertical) p.rx() = 2 * shape.pivot.x() - p.x();
            else p.ry() = 2 * shape.pivot.y() - p.y();
            return p;
        };
        const auto flip = [&](Corner c)
        {
            c.position = reflect(c.position);
            if (c.incoming) c.incoming = reflect(*c.incoming);
            if (c.outgoing) c.outgoing = reflect(*c.outgoing);
            return c;
        };
        if (shape.closed)
        {
            for (auto& p : shape.points) p = flip(p);
        }
        else
        {
            // Walk the reflected half backwards. At an endpoint on the axis
            // share its original ID and reflect just the connecting tangent.
            const int n = int(before.points.size());
            for (int i = n - 1; i >= 0; --i)
            {
                auto reflected = flip(before.points[i]);
                std::swap(reflected.incoming, reflected.outgoing);
                if (reflected.position == before.points[i].position)
                {
                    if (i == n - 1) shape.points[i].outgoing = reflected.outgoing;
                    else if (i == 0) shape.points[i].incoming = reflected.incoming;
                    else { feedback = "Only the two ends of a half outline can touch the mirror axis."; break; }
                    continue;
                }
                if (i == n - 1) { shape.points[i].outgoing.reset(); reflected.incoming.reset(); }
                if (i == 0) { shape.points[i].incoming.reset(); reflected.outgoing.reset(); }
                reflected.id = nextId();
                shape.points.push_back(std::move(reflected));
            }
            shape.closed = true;
        }
        if (feedback.isEmpty() && !CheckOutline(shape).message.isEmpty())
            feedback = "Mirror could not form a valid outline. Check for crossings, size and point count.";
        if (!feedback.isEmpty()) { shape = before; refresh(); return; }
        selected = -1;
        fit();
        record(before);
    }

    void beginSizing()
    {
        if (start) return;
        sizing = true;
        start = shape;
        refresh();
    }
    void setThickness(double value)
    {
        if ((start && !sizing) || value == shape.thickness) return;
        const auto before = shape;
        shape.thickness = value;
        if (sizing) refresh();
        else record(before);
    }

    void setExtent(bool horizontal, double size)
    {
        if (!shape.closed || (start && !sizing)) return;
        const Shape& base = start ? *start : shape;
        const auto bounds = Bounds(base);
        const double extent = horizontal ? bounds.width() : bounds.height();
        if (extent <= 0 || size <= 0) { refresh(); return; }
        auto resized = base;
        const double anchor = horizontal ? base.pivot.x() : base.pivot.y();
        for (auto& corner : resized.points)
        {
            const auto stretch = [&](QPointF& point)
            {
                auto& axis = horizontal ? point.rx() : point.ry();
                axis = anchor + (axis - anchor) * size / extent;
            };
            stretch(corner.position);
            if (corner.incoming) stretch(*corner.incoming);
            if (corner.outgoing) stretch(*corner.outgoing);
        }
        if (!CheckOutline(resized).message.isEmpty()) { refresh(); return; }
        const Shape before = shape;
        shape = std::move(resized);
        fit();
        if (sizing) refresh();
        else record(before);
    }

    void finishDrag(bool cancel)
    {
        if (!start) return;
        Shape before = std::move(*start);
        start.reset();
        sizing = false;
        if (gesture == Gesture::Primitive || gesture == Gesture::Sketch)
        {
            if (shape.points.size() < 3 || !shape.closed) cancel = true;
            if (!cancel) tool = Tool::Pen;
        }
        if (gesture == Gesture::Pivot && (cancel || shape.pivot == before.pivot)) manualView = wasManual;
        gesture = Gesture::None;
        stroke.clear();
        if (cancel) { shape = before; selected = -1; fit(); }
        record(before);
    }
    void step(bool back)
    {
        if (cancelPan()) return;
        if (start) { finishDrag(true); return; }
        auto& from = back ? undo : redo;
        if (from.empty()) return;
        (back ? redo : undo).push_back(shape);
        shape = std::move(from.back());
        from.pop_back();
        feedback.clear();
        if ((!shape.points.empty() && tool > Tool::Curve) ||
            (shape.points.empty() && tool == Tool::Pivot)) tool = Tool::Pen;
        fit();
        selected = -1;
        refresh();
    }
    void closeShape()
    {
        if (tool == Tool::Pivot || shape.closed || shape.points.size() < 3 || start) return;
        const Shape before = shape;
        shape.closed = true;
        selected = -1;
        record(before);
    }
    void removePoint()
    {
        if (tool == Tool::Pivot || selected < 0 || start) return;
        const Shape before = shape;
        shape.points.erase(shape.points.begin() + selected);
        if (shape.points.size() < 3) shape.closed = false;
        if (shape.points.size() < 2) tool = Tool::Pen;
        selected = -1;
        record(before);
    }
    void color(const QColor& fill)
    {
        if (start || !fill.isValid() || shape.fill == fill) return;
        const Shape before = shape;
        shape.fill = fill;
        record(before);
    }

private:
    QImage texture, tinted;
    QRectF sample;
    QColor lastTint;

    const QImage& artwork()
    {
        if (shape.fill == lastTint) return tinted;
        lastTint = shape.fill;
        tinted = texture;
        if (lastTint != Qt::white)
        {
            auto* rgba = tinted.bits();
            for (qsizetype i = 0; i < tinted.sizeInBytes(); i += 4)
            {
                rgba[i] = uchar(rgba[i] * lastTint.red() / 255);
                rgba[i+1] = uchar(rgba[i+1] * lastTint.green() / 255);
                rgba[i+2] = uchar(rgba[i+2] * lastTint.blue() / 255);
            }
        }
        return tinted;
    }

    enum class Gesture { None, Move, Pivot, Tangent, Incoming, Outgoing, Bend, Primitive, Sketch };
    Gesture gesture = Gesture::None;
    QPointF press;
    double bendAt = 0.5;
    std::vector<QPointF> stroke;
    std::vector<Shape> undo, redo;
    std::optional<Shape> start;
    // Navigation never changes the profile or participates in drawing history.
    static constexpr double MinZoom = 0.05, MaxZoom = 64.0;
    double half = 2.0, zoom = 1.0;
    QPointF viewCenter, panStart, panCenter;
    bool manualView = false, wasManual = false, spaceDown = false;
    Qt::MouseButton panButton = Qt::NoButton;

    void fit(bool frame = false)
    {
        if (manualView) return;
        QPolygonF extent;
        extent << shape.pivot;
        for (const auto& p : shape.points)
        {
            extent << p.position;
            if (p.incoming) extent << *p.incoming;
            if (p.outgoing) extent << *p.outgoing;
        }
        // Recompute the reference scale even for Fit. A distant numeric
        // pivot can otherwise put the drawing outside the zoom range.
        const auto box = extent.boundingRect();
        viewCenter = shape.pivot;
        half = std::max({2.0, 1.2 * (box.right() - viewCenter.x()), 1.2 * (viewCenter.x() - box.left()),
                         1.2 * (box.bottom() - viewCenter.y()), 1.2 * (viewCenter.y() - box.top())});
        zoom = 1.0;
        if (!frame || box.isNull()) return;
        const double available = std::min((width() - 48) / std::max(1e-6, box.width()),
                                          (height() - 48) / std::max(1e-6, box.height()));
        manualView = true;
        viewCenter = box.center();
        zoom = std::clamp(available / baseScale(), MinZoom, MaxZoom);
    }
    int serial = 0;
    std::optional<QPointF> hover;
    double baseScale() const { return std::max(1, std::min(width(), height())) / (2.0 * half); }
    double scale() const { return baseScale() * zoom; }
    QPointF center() const { return {width() / 2.0, height() / 2.0}; }
    QPointF screen(QPointF p) const
    {
        p -= viewCenter;
        return center() + QPointF(p.x(), -p.y()) * scale();
    }
    QPointF worldAt(QPointF pixel) const
    {
        const auto d = (pixel - center()) / scale();
        return viewCenter + QPointF(d.x(), -d.y());
    }
    QPointF local(QPointF pos, bool allowSnap = true) const
    {
        const auto p = worldAt(pos);
        const auto coordinate = [&](double v)
        { return float(std::clamp(snap && allowSnap ? std::round(v * 10) / 10 : v, -16384.0, 16384.0)); };
        return {coordinate(p.x()), coordinate(p.y())};
    }
    QPointF pivotAt(QPointF pixel, Qt::KeyboardModifiers modifiers) const
    {
        const bool free = modifiers.testFlag(Qt::AltModifier);
        const int anchor = free ? -1 : hit(pixel);
        return anchor >= 0 ? shape.points[anchor].position : local(pixel, !free);
    }

    void redrawView()
    {
        hover.reset();
        update();
        if (viewChanged) viewChanged();
    }
    void zoomAt(QPointF pixel, double factor)
    {
        if (start || panButton != Qt::NoButton) return;
        const double next = std::clamp(zoom * factor, MinZoom, MaxZoom);
        if (next == zoom) return;
        const auto anchor = worldAt(pixel);
        zoom = next;
        viewCenter += anchor - worldAt(pixel);
        manualView = true;
        redrawView();
    }
    void panTo(QPointF pixel)
    {
        const auto delta = (pixel - panStart) / scale();
        viewCenter = panCenter + QPointF(-delta.x(), delta.y());
        manualView = wasManual || !delta.isNull();
        update();
    }
    void endPan()
    {
        panButton = Qt::NoButton;
        setCursor(spaceDown ? Qt::OpenHandCursor : Qt::CrossCursor);
        update();
    }
    void refresh() { update(); if (changed) changed(); }
    void record(const Shape& before)
    {
        if (shape != before)
        {
            if (undo.size() >= 128) undo.erase(undo.begin());
            undo.push_back(before);
            redo.clear();
        }
        refresh();
    }
    int hit(QPointF pos, bool cycle = false) const
    {
        // Start after the current point to let repeated clicks reach stacked points.
        const int n = int(shape.points.size());
        const int first = cycle && shape.closed ? selected + 1 : 0;
        int nearest = -1;
        double best = 10;
        for (int k = 0; k < n; ++k)
        {
            const int i = (first + k) % n;
            const double distance = QLineF(pos, screen(shape.points[i].position)).length();
            if (distance <= 10 && (nearest < 0 || distance < best))
            {
                nearest = i;
                best = distance;
            }
        }
        return nearest;
    }
    QString nextId()
    {
        QString id;
        do { id = "p" + QString::number(++serial); }
        while (std::any_of(shape.points.begin(), shape.points.end(), [&](const Corner& p){ return p.id == id; }));
        return id;
    }

    void primitive(QPointF pos, bool square)
    {
        const auto a = local(press);
        auto b = local(pos);
        if (square)
        {
            const auto d = b - a;
            const double side = std::min(std::abs(d.x()), std::abs(d.y()));
            b = a + QPointF(std::copysign(side, d.x()), std::copysign(side, d.y()));
        }
        const auto box = QRectF(a, b).normalized();
        shape.points.clear();
        shape.closed = box.width() >= 0.0001 && box.height() >= 0.0001;
        if (!shape.closed) { refresh(); return; }
        if (tool == Tool::Rectangle)
        {
            shape.points = {{"p1", box.topLeft()}, {"p2", box.topRight()},
                            {"p3", box.bottomRight()}, {"p4", box.bottomLeft()}};
        }
        else
        {
            // Four cubic arcs, tangent at all four editable extrema.
            constexpr double k = 0.5522847498307936;
            const QPointF x(box.width()/2, 0), y(0, box.height()/2);
            const auto c = box.center();
            shape.points = {{"p1", c+x, c+x-k*y, c+x+k*y}, {"p2", c+y, c+y+k*x, c+y-k*x},
                            {"p3", c-x, c-x+k*y, c-x-k*y}, {"p4", c-y, c-y-k*x, c-y+k*x}};
        }
        refresh();
    }

    static double nearest(QPointF p, QPointF a, QPointF b)
    {
        const auto d = b - a;
        const double length2 = QPointF::dotProduct(d, d);
        return length2 ? std::clamp(QPointF::dotProduct(p - a, d) / length2, 0.0, 1.0) : 0;
    }

    void finishSketch(QPointF last)
    {
        if (QLineF(stroke.back(), last).length() > 1) stroke.push_back(last);
        while (stroke.size() > 1 && QLineF(stroke.front(), stroke.back()).length() < 7) stroke.pop_back();
        if (stroke.size() < 3) return;
        stroke.push_back(stroke.front());
        // Simplify a closed stroke in screen space. Increase tolerance only
        // when needed to keep the whole contour inside the compiler budget.
        std::vector<bool> keep(stroke.size());
        for (double tolerance = 1.75; ; tolerance *= 1.5)
        {
            std::fill(keep.begin(), keep.end(), false);
            keep[0] = true;
            std::vector<std::pair<int, int>> pending{{0, int(stroke.size()) - 1}};
            while (!pending.empty())
            {
                const auto [first, end] = pending.back();
                pending.pop_back();
                const auto a = stroke[first], b = stroke[end];
                double best = tolerance;
                int split = -1;
                for (int i = first + 1; i < end; ++i)
                {
                    const auto p = stroke[i];
                    const double distance = QLineF(p, a + nearest(p, a, b) * (b-a)).length();
                    if (distance > best) { best = distance; split = i; }
                }
                if (split < 0) continue;
                keep[split] = true;
                pending.emplace_back(first, split);
                pending.emplace_back(split, end);
            }
            if (std::count(keep.begin(), keep.end(), true) <= MaxPoints) break;
        }
        for (std::size_t i = 0; i + 1 < stroke.size(); ++i)
            if (keep[i]) shape.points.push_back({nextId(), local(stroke[i], false)});
        shape.closed = shape.points.size() >= 3;
    }

    // Locate an edge using the very same segments that are painted.
    std::pair<int, double> edgeAt(QPointF pos) const
    {
        const auto sampled = Sample(shape);
        const int n = int(shape.points.size());
        const int length = int(sampled.path.size());
        double best = 9;
        std::pair<int, double> result{-1, 0};
        for (int i = 0; i < (shape.closed ? n : n - 1); ++i)
        {
            const int first = sampled.anchors[i];
            const int end = i + 1 < n ? sampled.anchors[i+1] : length;
            for (int j = first; j < end; ++j)
            {
                const auto a = screen(sampled.path[j]), b = screen(sampled.path[(j+1)%length]);
                const double t = nearest(pos, a, b);
                const double distance = QLineF(pos, a + t*(b-a)).length();
                if (distance >= best) continue;
                best = distance;
                result = {i, (j - first + t) / (end - first)};
            }
        }
        return result;
    }

    Corner split(int edge, double t, QPointF pos)
    {
        auto& a = shape.points[edge];
        auto& b = shape.points[(edge+1)%shape.points.size()];
        if (!a.outgoing && !b.incoming) return {nextId(), local(pos)};
        // De Casteljau subdivision retains the curve on both sides of a new point.
        const auto mix = [t](QPointF p, QPointF q) { return p + t*(q-p); };
        const auto p = a.outgoing.value_or(a.position), q = b.incoming.value_or(b.position);
        const auto x = mix(a.position, p), y = mix(p, q), z = mix(q, b.position);
        const auto left = mix(x, y), right = mix(y, z);
        a.outgoing = x;
        b.incoming = z;
        return {nextId(), mix(left, right), left, right};
    }

    void wheelEvent(QWheelEvent* event) override
    {
        const double steps = event->angleDelta().y() != 0 ? event->angleDelta().y() / 120.0
                                                           : event->pixelDelta().y() / 100.0;
        if (steps != 0) zoomAt(event->position(), std::pow(1.25, std::clamp(steps, -6.0, 6.0)));
        event->accept();
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        if (start || panButton != Qt::NoButton) return;
        if (event->button() == Qt::MiddleButton || (spaceDown && event->button() == Qt::LeftButton))
        {
            setFocus();
            panButton = event->button();
            panStart = event->position();
            panCenter = viewCenter;
            wasManual = manualView;
            hover.reset();
            setCursor(Qt::ClosedHandCursor);
            update();
            return;
        }
        if (event->button() != Qt::LeftButton) return;
        setFocus();
        feedback.clear();
        press = event->position();
        if (tool == Tool::Pivot)
        {
            start = shape;
            gesture = Gesture::Pivot;
            wasManual = manualView;
            manualView = true;
            shape.pivot = pivotAt(press, event->modifiers());
            refresh();
            return;
        }
        if (tool > Tool::Curve && shape.points.empty())
        {
            start = shape;
            selected = -1;
            gesture = tool == Tool::Pencil ? Gesture::Sketch : Gesture::Primitive;
            if (gesture == Gesture::Sketch) stroke = {press};
            refresh();
            return;
        }

        const bool alt = event->modifiers().testFlag(Qt::AltModifier);
        const int anchor = hit(press, true);
        if (anchor < 0 && !alt)
        {
            for (int i = 0; i < int(shape.points.size()); ++i)
            {
                if (tool != Tool::Curve && selected != i) continue;
                const auto& p = shape.points[i];
                const auto nearHandle = [&](const std::optional<QPointF>& handle)
                { return handle && QLineF(press, screen(*handle)).length() < 8; };
                if (nearHandle(p.incoming)) gesture = Gesture::Incoming;
                else if (nearHandle(p.outgoing)) gesture = Gesture::Outgoing;
                else continue;
                selected = i;
                start = shape;
                refresh();
                return;
            }
        }
        selected = anchor;
        if (selected == 0 && !shape.closed && shape.points.size() >= 3 && tool == Tool::Pen)
        { closeShape(); return; }
        if (selected >= 0)
        {
            start = shape;
            gesture = Gesture::Move;
            refresh();
            return;
        }
        if (tool == Tool::Curve || shape.closed)
        {
            const auto [edge, t] = edgeAt(press);
            if (edge < 0) { refresh(); return; }
            if (tool == Tool::Curve)
            {
                selected = edge;
                if (alt)
                {
                    const Shape before = shape;
                    shape.points[edge].outgoing.reset();
                    shape.points[(edge+1)%shape.points.size()].incoming.reset();
                    record(before);
                    return;
                }
                start = shape;
                gesture = Gesture::Bend;
                bendAt = std::clamp(t, 0.15, 0.85);
            }
            else if (shape.points.size() < MaxPoints)
            {
                start = shape;
                gesture = Gesture::Move;
                const auto point = split(edge, t, press);
                selected = edge + 1;
                shape.points.insert(shape.points.begin() + selected, point);
            }
        }
        else if (shape.points.size() < MaxPoints)
        {
            start = shape;
            gesture = Gesture::Tangent;
            selected = int(shape.points.size());
            shape.points.push_back({nextId(), local(press)});
        }
        refresh();
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (panButton != Qt::NoButton) { panTo(event->position()); return; }
        hover = event->position();
        if (!start || sizing) { update(); return; }
        if (gesture == Gesture::Pivot)
        {
            const auto next = pivotAt(*hover, event->modifiers());
            if (shape.pivot != next) { shape.pivot = next; refresh(); }
            return;
        }
        if (gesture == Gesture::Sketch)
        {
            if (stroke.size() >= 4096)
            {
                // Preserve both ends of a long stroke without an unbounded trace.
                for (std::size_t i = 1; i < 2048; ++i) stroke[i] = stroke[i * 2];
                stroke.resize(2048);
            }
            if (QLineF(stroke.back(), *hover).length() >= 2) stroke.push_back(*hover);
            update();
            return;
        }
        if (gesture == Gesture::Primitive)
        {
            primitive(*hover, event->modifiers().testFlag(Qt::ShiftModifier));
            return;
        }
        if (selected < 0) return;
        auto& p = shape.points[selected];
        if (gesture == Gesture::Move) p.moveTo(local(*hover));
        else if (gesture == Gesture::Tangent)
        {
            const auto control = local(*hover);
            if (QLineF(press, *hover).length() < 4 || control == p.position)
            { p.incoming.reset(); p.outgoing.reset(); }
            else { p.outgoing = control; p.incoming = 2*p.position - control; }
        }
        else if (gesture == Gesture::Incoming || gesture == Gesture::Outgoing)
        {
            auto& handle = gesture == Gesture::Incoming ? p.incoming : p.outgoing;
            handle = local(*hover);
            if (event->modifiers().testFlag(Qt::ShiftModifier))
                (gesture == Gesture::Incoming ? p.outgoing : p.incoming) = 2*p.position - *handle;
        }
        else if (gesture == Gesture::Bend)
        {
            const int j = (selected + 1) % int(shape.points.size());
            const auto& a = start->points[selected];
            const auto& b = start->points[j];
            const auto d = (b.position - a.position) / 3;
            const bool straight = !a.outgoing && !b.incoming;
            const auto delta = (local(*hover) - local(press)) / (3*bendAt*(1-bendAt));
            if (delta.isNull())
            {
                p.outgoing = a.outgoing;
                shape.points[j].incoming = b.incoming;
            }
            else
            {
                p.outgoing = a.outgoing.value_or(a.position + (straight ? d : QPointF{})) + delta;
                shape.points[j].incoming = b.incoming.value_or(b.position - (straight ? d : QPointF{})) + delta;
            }
        }
        refresh();
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (panButton != Qt::NoButton && event->button() == panButton)
        {
            panTo(event->position());
            endPan();
            return;
        }
        if (event->button() != Qt::LeftButton || !start) return;
        if (gesture == Gesture::Pivot) shape.pivot = pivotAt(event->position(), event->modifiers());
        if (gesture == Gesture::Primitive)
            primitive(event->position(), event->modifiers().testFlag(Qt::ShiftModifier));
        if (gesture == Gesture::Sketch) finishSketch(event->position());
        finishDrag(false);
    }
    void leaveEvent(QEvent*) override { hover.reset(); update(); }
    void focusOutEvent(QFocusEvent* event) override
    {
        spaceDown = false;
        endPan();
        QWidget::focusOutEvent(event);
    }
    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Space)
        {
            if (!event->isAutoRepeat())
            {
                spaceDown = false;
                if (panButton == Qt::NoButton) setCursor(Qt::CrossCursor);
            }
            return;
        }
        QWidget::keyReleaseEvent(event);
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        const int key = event->key();
        if (key == Qt::Key_Escape && cancelPan()) return;
        if (panButton != Qt::NoButton) return;
        if (key == Qt::Key_Space && !start)
        {
            spaceDown = true;
            setCursor(Qt::OpenHandCursor);
            return;
        }
        if (!start && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)))
        {
            if (key == Qt::Key_Plus || key == Qt::Key_Equal) { zoomBy(1.25); return; }
            if (key == Qt::Key_Minus) { zoomBy(0.8); return; }
            if (key == Qt::Key_F) { resetView(true); return; }
            if (key == Qt::Key_0) { resetView(); return; }
            if (key == Qt::Key_P && !event->isAutoRepeat())
            {
                choose(tool == Tool::Pivot ? Tool::Pen : Tool::Pivot);
                return;
            }
        }
        if (key == Qt::Key_Escape && start && !sizing) { finishDrag(true); return; }
        if (key == Qt::Key_Delete || key == Qt::Key_Backspace) { removePoint(); return; }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) { closeShape(); return; }
        if (!start && (tool == Tool::Pivot || selected >= 0) && key >= Qt::Key_Left && key <= Qt::Key_Down)
        {
            const double step = snap ? 0.1 : 0.01;
            auto p = tool == Tool::Pivot ? shape.pivot : shape.points[selected].position;
            auto& axis = (key == Qt::Key_Left || key == Qt::Key_Right) ? p.rx() : p.ry();
            const bool positive = key == Qt::Key_Right || key == Qt::Key_Up;
            axis = std::clamp(axis + (positive ? step : -step), -16384.0, 16384.0);
            if (tool == Tool::Pivot) { setPivot(p); return; }
            const Shape before = shape;
            axis = float(axis);
            shape.points[selected].moveTo(p);
            record(before);
            return;
        }
        QWidget::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const QColor bg = palette().base().color(), text = palette().text().color();
        painter.fillRect(rect(), bg);
        if (!reference.isNull() && opacity > 0)
        {
            painter.save();
            painter.setOpacity(opacity);
            painter.setRenderHint(QPainter::SmoothPixmapTransform);
            QRectF target(QPointF{},referenceSize * scale());
            target.moveCenter(screen(referenceCenter));
            painter.drawImage(target,reference);
            painter.restore();
        }
        const auto faded = [text](int alpha) { auto ink = text; ink.setAlpha(alpha); return ink; };
        double step = 0.1 * scale();
        while (step < 9.0) step *= 2;
        painter.setPen(faded(32));
        // Snap is in source coordinates. Moving the pivot must not move the dots.
        const auto grid = screen({});
        const auto origin = screen(shape.pivot);
        for (double x = std::fmod(grid.x(), step); x < width(); x += step)
            for (double y = std::fmod(grid.y(), step); y < height(); y += step)
                painter.drawPoint(QPointF(x,y));
        painter.setPen(faded(34));
        painter.drawLine(QPointF(0, origin.y()), QPointF(width(), origin.y()));
        painter.drawLine(QPointF(origin.x(), 0), QPointF(origin.x(), height()));
        painter.setRenderHint(QPainter::Antialiasing);
        if (gesture == Gesture::Sketch && !stroke.empty())
        {
            painter.setPen(QPen(shape.fill, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolyline(stroke.data(), int(stroke.size()));
            painter.setPen(QPen(faded(150), 1, Qt::DashLine));
            painter.drawLine(stroke.back(), stroke.front());
            return;
        }
        if (shape.points.empty())
        {
            if (!reference.isNull() && opacity > 0) return;
            painter.setPen(faded(175));
            painter.drawText(rect().adjusted(0, 0, 0, -48), Qt::AlignCenter,
                tool == Tool::Pencil ? "Drag to draw a silhouette" :
                tool > Tool::Curve ? "Drag to set the bounds" : "Click to place the first point");
            return;
        }
        const auto sampled = Sample(shape);
        QPolygonF path;
        for (const auto& p : sampled.path) path << screen(p);
        const bool invalid = shape.closed && !issue.message.isEmpty();
        const QColor warning = bg.lightness() < 128 ? QColor(255, 142, 101) : QColor(192, 58, 26);
        const auto line = invalid ? faded(135)
            : std::abs(bg.lightness() - shape.fill.lightness()) < 38 ? text : shape.fill;
        painter.setPen(QPen(line, 2));
        if (shape.closed)
        {
            if (!invalid && !texture.isNull())
            {
                QPainterPath outline;
                outline.addPolygon(path);
                painter.save();
                painter.setClipPath(outline);
                painter.drawImage(path.boundingRect(), artwork(), sample);
                painter.restore();
            }
            painter.setBrush(invalid || !texture.isNull() ? QBrush(Qt::NoBrush) : QBrush(shape.fill));
            painter.drawPolygon(path);
        }
        else
        {
            painter.drawPolyline(path);
            if (hover && tool != Tool::Pivot && !spaceDown)
            {
                painter.setPen(QPen(line, 1.5, Qt::DashLine));
                painter.drawLine(path.back(), hit(*hover) == 0 ? path.front() : screen(local(*hover)));
            }
        }
        const int n = int(path.size());
        if (invalid)
        {
            const auto edge = [&](int i) { return QLineF(path[i], path[(i+1)%n]); };
            painter.setPen(QPen(warning, 3, Qt::SolidLine, Qt::RoundCap));
            for (int i : {issue.firstEdge, issue.secondEdge})
                if (i >= 0) painter.drawLine(edge(i));
            QPointF mark;
            const bool crossed = issue.point < 0 && issue.firstEdge >= 0 && issue.secondEdge >= 0 &&
                edge(issue.firstEdge).intersects(edge(issue.secondEdge), &mark) == QLineF::BoundedIntersection;
            if (issue.point >= 0 || crossed)
            {
                if (issue.point >= 0) mark = path[issue.point];
                painter.setBrush(bg);
                painter.drawEllipse(mark, 10, 10);
            }
            // Keep edge numbers clear of both the crossing and the handles.
            if (crossed)
            {
                for (int i : {issue.firstEdge, issue.secondEdge})
                {
                    const QLineF a(mark, edge(i).p1()), b(mark, edge(i).p2());
                    const auto& longer = a.length() > b.length() ? a : b;
                    const auto number = QString::number(i + 1);
                    const auto bounds = painter.fontMetrics().boundingRect(number).adjusted(-5, -2, 5, 2);
                    if (longer.length() < 28 + std::max(bounds.width(), bounds.height())) continue;
                    QRectF badge(bounds);
                    badge.moveCenter(longer.center());
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(warning);
                    painter.drawRoundedRect(badge, 5, 5);
                    painter.setPen(bg);
                    painter.drawText(badge, Qt::AlignCenter, number);
                }
            }
        }
        const int count = int(shape.points.size());
        const int chosen = selected < 0 ? -1 : sampled.anchors[selected];
        const int marked = issue.point >= 0 && chosen >= 0 && path[chosen] == path[issue.point]
            ? chosen : issue.point;
        for (int i = 0; i < count; ++i)
        {
            const int vertex = sampled.anchors[i];
            const auto at = path[vertex];
            if (i != selected && chosen >= 0 && at == path[chosen]) continue;
            if (tool == Tool::Curve || (tool != Tool::Pivot && i == selected))
            {
                const auto control = [&](const std::optional<QPointF>& handle)
                {
                    if (!handle) return;
                    const auto point = screen(*handle);
                    painter.setPen(QPen(faded(180), 1));
                    painter.drawLine(at, point);
                    painter.setBrush(bg);
                    painter.setPen(QPen(text, 1.5));
                    painter.drawRect(QRectF(point.x()-3.5, point.y()-3.5, 7, 7));
                };
                control(shape.points[i].incoming);
                control(shape.points[i].outgoing);
            }
            const bool first = !shape.closed && i == 0;
            const bool end = !shape.closed && i == count - 1;
            const int previous = (vertex+n-1)%n;
            const bool affected = invalid && (vertex == marked || vertex == issue.firstEdge ||
                vertex == issue.secondEdge || previous == issue.firstEdge || previous == issue.secondEdge);
            const QColor ink = affected ? warning : line;
            painter.setBrush(bg);
            painter.setPen(QPen(i == selected ? text : ink, 2));
            const int r = first || end || affected || i == selected ? 6 : 4;
            painter.drawEllipse(at, r, r);
            if (first || end || i == selected)
            {
                painter.setBrush(ink);
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(at, 3, 3);
            }
            if (invalid && vertex == marked)
            {
                painter.setPen(text);
                painter.drawText(at + QPointF(12,-12), QString::number(vertex + 1));
            }
        }
        if (tool == Tool::Pivot)
        {
            painter.setBrush(Qt::NoBrush);
            for (const auto& pen : {QPen(QColor(32, 29, 24), 4), QPen(QColor(255, 197, 66), 2)})
            {
                painter.setPen(pen);
                painter.drawEllipse(origin, 7, 7);
                painter.drawLine(origin - QPointF(11, 0), origin + QPointF(11, 0));
                painter.drawLine(origin - QPointF(0, 11), origin + QPointF(0, 11));
            }
        }
    }
};

class DepthInput final : public QDoubleSpinBox
{
public:
    using QDoubleSpinBox::QDoubleSpinBox;
    QString textFromValue(double v) const override
    {
        QString text = QDoubleSpinBox::textFromValue(v);
        if (text.contains(locale().decimalPoint()))
        {
            while (text.endsWith('0')) text.chop(1);
            if (text.endsWith(locale().decimalPoint())) text.chop(locale().decimalPoint().size());
        }
        return text;
    }
};

// The label drags continuously. The adjacent field also accepts exact scene units.
class ExtentHandle final : public QLabel
{
public:
    ExtentHandle(Surface* surface, bool horizontal, QWidget* parent)
        : QLabel(horizontal ? "X  Width" : "Y  Height", parent), surface_(surface), horizontal_(horizontal)
    {
        setCursor(Qt::SizeHorCursor);
        setToolTip("Drag left or right to resize around the pivot");
        setObjectName(horizontal ? "DrawingWidthHandle" : "DrawingHeightHandle");
    }
private:
    Surface* surface_;
    bool horizontal_;
    double initial_ = 0, pressed_ = 0;
    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || surface_->dragging()) return;
        const auto bounds = Bounds(surface_->shape);
        initial_ = horizontal_ ? bounds.width() : bounds.height();
        pressed_ = event->globalPosition().x();
        surface_->beginSizing();
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        if (!surface_->sizing || !event->buttons().testFlag(Qt::LeftButton)) return;
        const double delta = event->globalPosition().x() - pressed_;
        const double units = delta * std::max(initial_, 1.0) / 100.0;
        const auto size = initial_ + (surface_->snap ? std::round(units * 10) / 10 : units);
        surface_->setExtent(horizontal_, std::clamp(size, 0.00001, 32768.0));
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && surface_->sizing) surface_->finishDrag(false);
    }
};

class Swatch final : public QToolButton
{
public:
    Swatch(QWidget* parent, QColor fill) : QToolButton(parent), color(fill) {}
    bool matches(const QColor& fill) const { return color.name() == fill.name(); }
    void paintEvent(QPaintEvent* e) override
    {
        QToolButton::paintEvent(e);
        QPainter painter(this);
        painter.fillRect(rect().adjusted(3, 3, -3, -3), color);
        if (isChecked() || hasFocus())
        {
            painter.setPen(QPen(palette().text().color(), 2));
            painter.drawRect(rect().adjusted(1, 1, -1, -1));
        }
    }
private:
    QColor color;
};

QPushButton* Button(const char* title, const char* name, QWidget* parent)
{
    auto* button = new QPushButton(title, parent);
    button->setObjectName(name);
    button->setAutoDefault(false);
    return button;
}
} // namespace

DrawingDialog::DrawingDialog(QWidget* parent, const std::string& name, const std::string& source,
                             bool copy, Save save, Start start, const std::string& targetName,
                             const Canvas::PaintPreview& paintPreview, const CanvasModel* canvas) : QDialog(parent)
{
    setObjectName("SagaDrawingDialog");
    setWindowTitle("Saga Canvas");
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(12,12,12,12);
    body->setSpacing(12);
    const bool applying = !targetName.empty();
    const bool layer = start == Start::Layer;
    const auto model = QJsonDocument::fromJson(QByteArray::fromStdString(source)).object();
    const bool forScene = source.empty() && !copy && !applying && start == Start::PaintForScene;
    if (forScene || (source.empty() && start == Start::Paint) || model["geometry"].toObject().contains("paint"))
    {
        cancelGesture_ = Canvas::BuildPaint(*this, *body, model, QString::fromStdString(name),
            copy, QString::fromStdString(targetName), paintPreview, std::move(save), dirty_, forScene, canvas);
        return;
    }
    const bool solid = model["geometry"].toObject().contains("quadMesh") || (source.empty() && start == Start::Box);
    const auto initial = solid ? std::optional<Shape>(Shape{}) :
        source.empty() && start == Start::Cylinder ? std::optional<Shape>(Cylinder()) : ReadShape(source);
    auto* surface = initial ? new Surface(*initial, this) : nullptr;
    if (!surface || !surface->loadTexture(model))
    {
        delete surface;
        body->addWidget(new QLabel("This drawing format is unsupported. Its source is unchanged.", this));
        auto* back = Button("Back", "DrawingBack", this);
        body->addWidget(back);
        connect(back, &QPushButton::clicked, this, &QDialog::reject);
        return;
    }
    auto* top = new QHBoxLayout;
    auto* context = Canvas::Begin(*this,*top,layer ? "LAYER" : "DRAW");
    if (applying)
        setWindowTitle(QString::fromStdString(targetName) + " | Edit appearance | Saga Canvas");
    auto font = this->font();
    font.setBold(true);
    auto* field = new QLineEdit(QString::fromStdString(name), this);
    field->setObjectName("DrawingName");
    field->setAccessibleName("Drawing name");
    field->setMaxLength(48);
    field->setMinimumWidth(60);
    field->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
    field->setReadOnly(!source.empty() && !copy);
    top->addWidget(field, 1);
    auto* switchTool = Button("Model in 3D", "DrawingModel3D", this);
    switchTool->setVisible(source.empty() && start == Start::Drawing);
    top->addWidget(switchTool);
    auto* undo = Button("Undo", "DrawingUndo", this);
    auto* redo = Button("Redo", "DrawingRedo", this);
    top->addWidget(undo);
    top->addWidget(redo);
    Canvas::AddViewActions(*this,*top);
    body->addLayout(top);
    auto* pages = new QStackedLayout;
    body->addLayout(pages, 1);
    auto* drawingPage = new QWidget(this);
    pages->addWidget(drawingPage);
    auto* faces = (solid || (source.empty() && start == Start::Drawing)) ? new FaceModel(this, source) : nullptr;
    if (faces) pages->addWidget(faces);
    if (solid) pages->setCurrentWidget(faces);
    const auto modeling = [pages, faces] { return faces && pages->currentWidget() == faces; };
    auto* row = new QHBoxLayout(drawingPage);
    row->setContentsMargins(0,0,0,0);
    row->setSpacing(12);
    auto* drawing = new QVBoxLayout;
    row->addLayout(drawing, 1);
    auto* toolsRow = new DrawingTools(drawingPage);
    drawing->addWidget(toolsRow);
    auto* modes = new QButtonGroup(this);
    using Tool = Surface::Tool;
    using Canvas::Symbol;
    const auto addTool = [&](Tool tool, Symbol icon, const char* caption, const char* key, const char* tip)
    {
        auto* button = new QToolButton(drawingPage);
        button->setText(caption);
        button->setObjectName(key);
        const int shortcut = Qt::Key_1 + int(modes->buttons().size());
        button->setToolTip(QString("%1  (%2)").arg(tip).arg(QKeySequence(shortcut).toString()));
        button->setIcon(Canvas::Icon(icon));
        button->setIconSize(QSize(20,20));
        button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        new QShortcut(QKeySequence(shortcut),surface,[button] { button->click(); },Qt::WidgetShortcut);
        button->setCheckable(true);
        modes->addButton(button, int(tool));
        toolsRow->addWidget(button);
        connect(button, &QToolButton::clicked, this, [surface, tool] { surface->choose(tool); });
    };
    addTool(Tool::Pen, Symbol::Pen, "Pen", "DrawingPen", "Click for a corner. Drag for a smooth point.");
    addTool(Tool::Curve, Symbol::Curve, "Curve", "DrawingCurve", "Drag an edge to bend it. Alt-click to straighten.");
    addTool(Tool::Pencil, Symbol::Pencil, "Pencil", "DrawingPencil", "Draw a closed silhouette freehand on an empty canvas.");
    toolsRow->addSeparator();
    addTool(Tool::Rectangle, Symbol::Rectangle, "Rectangle", "DrawingRectangle", "Start a rectangle. Hold Shift for a square.");
    addTool(Tool::Ellipse, Symbol::Ellipse, "Ellipse", "DrawingEllipse", "Start an ellipse. Hold Shift for a circle.");
    toolsRow->addSeparator();
    auto* mirror = new QToolButton(drawingPage);
    mirror->setText("Mirror");
    mirror->setIcon(Canvas::Icon(Symbol::Mirror));
    mirror->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    mirror->setObjectName("DrawingMirror");
    mirror->setPopupMode(QToolButton::InstantPopup);
    auto* mirrorMenu = new QMenu(mirror);
    mirror->setMenu(mirrorMenu);
    auto* acrossX = mirrorMenu->addAction("Left / right", [surface] { surface->mirror(true); });
    auto* acrossY = mirrorMenu->addAction("Top / bottom", [surface] { surface->mirror(false); });
    acrossX->setObjectName("DrawingMirrorLR");
    acrossY->setObjectName("DrawingMirrorTB");
    toolsRow->addWidget(mirror);
    toolsRow->finish();
    auto* edit = new QHBoxLayout;
    auto* count = new QLabel(this);
    count->setFont(font);
    auto* close = Button("Close shape", "DrawingClose", this);
    auto* remove = Button("Delete point", "DrawingDelete", this);
    auto* snap = new QCheckBox("Snap to 0.1 units", this);
    snap->setObjectName("DrawingSnap");
    snap->setChecked(true);
    edit->addWidget(count);
    edit->addStretch();
    edit->addWidget(close);
    edit->addWidget(remove);
    drawing->addWidget(surface, 1);
    auto* navigation = new QHBoxLayout;
    navigation->setSpacing(4);
    const auto control = [&](const char* caption, const char* key, const char* tip)
    {
        auto* button = new QToolButton(drawingPage);
        button->setText(caption);
        button->setObjectName(key);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        navigation->addWidget(button);
        return button;
    };
    auto* pivot = control("Pivot", "DrawingPivot", "Set the rotation and scale origin (P)");
    pivot->setCheckable(true);
    modes->addButton(pivot, int(Tool::Pivot));
    connect(pivot, &QToolButton::clicked, this, [surface] { surface->choose(Tool::Pivot); });
    auto* pivotMenu = new QMenu(pivot);
    pivot->setMenu(pivotMenu);
    pivot->setPopupMode(QToolButton::MenuButtonPopup);
    const auto preset = [surface](QPointF point)
    {
        surface->choose(Tool::Pivot);
        surface->setPivot(point);
    };
    pivotMenu->addAction("Center of shape", [surface, preset]
        { preset(Bounds(surface->shape).center()); })->setObjectName("DrawingPivotCenter");
    pivotMenu->addAction("Bottom center", [surface, preset]
    {
        const auto box = Bounds(surface->shape);
        // Profile Y increases upwards. QRectF::top() is the lower numeric Y.
        preset({box.center().x(), box.top()});
    })->setObjectName("DrawingPivotBottom");
    auto* selectedPoint = pivotMenu->addAction("Selected point", [surface, preset]
    {
        if (surface->selected >= 0) preset(surface->shape.points[surface->selected].position);
    });
    selectedPoint->setObjectName("DrawingPivotSelected");
    pivotMenu->addSeparator();
    pivotMenu->addAction("Original pivot", [preset, original = initial->pivot]
        { preset(original); })->setObjectName("DrawingPivotOriginal");

    const auto pivotInput = [&](const QString& axis, bool horizontal)
    {
        auto* number = new QDoubleSpinBox(drawingPage);
        number->setObjectName("DrawingPivot" + axis);
        number->setAccessibleName("Pivot " + axis);
        number->setPrefix(axis + "  ");
        number->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        number->setMaximumWidth(136);
        number->setDecimals(5);
        number->setRange(-16384, 16384);
        number->setKeyboardTracking(false);
        number->setSingleStep(0.1);
        number->setButtonSymbols(QAbstractSpinBox::NoButtons);
        connect(number, &QDoubleSpinBox::valueChanged, this, [surface, horizontal](double value)
        {
            auto p = surface->shape.pivot;
            if (horizontal) p.setX(value);
            else p.setY(value);
            surface->setPivot(p);
        });
        navigation->addWidget(number,1);
        return number;
    };
    auto* pivotX = pivotInput("X", true);
    auto* pivotY = pivotInput("Y", false);
    auto* panHint = new QLabel("Scroll to zoom. Space + drag to pan.", drawingPage);
    panHint->setWordWrap(true);
    panHint->setProperty("role", "muted");
    panHint->setToolTip("You can also drag with the middle mouse button.");
    panHint->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Preferred);
    navigation->addWidget(panHint,1);
    auto* zoomOut = control("-", "DrawingZoomOut", "Zoom out (-)");
    auto* reset = control("100%", "DrawingZoomReset", "Reset zoom and center on the pivot (0)");
    auto* zoomIn = control("+", "DrawingZoomIn", "Zoom in (+)");
    auto* frame = control("Fit", "DrawingFit", "Fit shape, handles and pivot (F)");
    connect(zoomOut, &QToolButton::clicked, this, [surface] { surface->zoomBy(0.8); surface->setFocus(); });
    connect(zoomIn, &QToolButton::clicked, this, [surface] { surface->zoomBy(1.25); surface->setFocus(); });
    connect(reset, &QToolButton::clicked, this, [surface] { surface->resetView(); surface->setFocus(); });
    connect(frame, &QToolButton::clicked, this, [surface] { surface->resetView(true); surface->setFocus(); });
    surface->viewChanged = [surface, reset]
    {
        reset->setText(QString::number(qRound(100 * surface->magnification())) + "%");
    };
    drawing->addLayout(navigation);
    auto* hint = new QLabel(this);
    hint->setProperty("role", "muted");
    hint->setWordWrap(true);
    drawing->addWidget(hint);
    auto* panel = new QWidget(this);
    auto* tools = new QVBoxLayout(panel);
    tools->setContentsMargins(14,14,14,14);
    tools->setSpacing(9);
    row->addWidget(Canvas::Inspector(panel,324));
    auto* starters = Canvas::Starters(panel,{{Symbol::Star,"Star"},{Symbol::Bolt,"Bolt"},{Symbol::Shield,"Shield"}},
                                     [surface](Symbol icon) { surface->stamp(icon); });
    tools->addWidget(starters);
    tools->addLayout(edit);
    tools->addWidget(snap);
    tools->addSpacing(6);
    auto* guideRow = new QHBoxLayout;
    auto* guide = Button("Add reference...", "DrawingReference",panel);
    guide->setToolTip("Drop a PNG on the canvas to trace it. References are not saved.");
    guideRow->addWidget(guide);
    auto* fade = new QSlider(Qt::Horizontal,panel);
    fade->setObjectName("DrawingReferenceOpacity");
    fade->setAccessibleName("Reference opacity");
    fade->setRange(0,100);
    fade->setValue(40);
    guideRow->addWidget(fade,1);
    auto* clear = Button("Clear", "DrawingClearReference",panel);
    guideRow->addWidget(clear);
    tools->addLayout(guideRow);
    auto* note = new QLabel("Reference only. Excluded from the saved model.",panel);
    note->setProperty("role","muted");
    note->setWordWrap(true);
    tools->addWidget(note);
    connect(guide,&QPushButton::clicked,this,[this,surface]
    {
        const auto path = QFileDialog::getOpenFileName(this,"Choose a tracing reference",{},
            QImageReader::supportedImageFormats().contains("jpeg") ? "Images (*.png *.jpg *.jpeg)" : "Images (*.png)");
        if (!path.isEmpty()) surface->loadReference(path);
    });
    connect(fade,&QSlider::valueChanged,surface,[surface](int n)
    { surface->opacity = n/100.; surface->update(); });
    connect(clear,&QPushButton::clicked,surface,[surface] { surface->loadReference({}); });
    auto* camera = new QHBoxLayout;
    auto* heading = new QLabel("Preview", panel);
    heading->setFont(font);
    auto* front = Button("Front", "DrawingFront", panel);
    auto* orbit = Button("3D", "DrawingAngle", panel);
    camera->addWidget(heading, 1);
    camera->addWidget(front);
    camera->addWidget(orbit);
    tools->addLayout(camera);
    auto* preview = new DrawingPreview(panel);
    preview->SetFront(initial->thickness == 0);
    tools->addWidget(preview, 1);
    connect(front, &QPushButton::clicked, preview, [preview] { preview->SetFront(true); });
    connect(orbit, &QPushButton::clicked, preview, [preview] { preview->SetFront(false); });

    auto* sizes = new QGridLayout;
    sizes->setHorizontalSpacing(10);
    sizes->setVerticalSpacing(4);
    auto addExtent = [&](int col, bool horizontal)
    {
        auto* handle = new ExtentHandle(surface, horizontal, panel);
        handle->setFont(font);
        auto* field = new DepthInput(panel);
        field->setObjectName(horizontal ? "DrawingWidth" : "DrawingHeight");
        field->setAccessibleName(horizontal ? "Width in scene units" : "Height in scene units");
        field->setButtonSymbols(QAbstractSpinBox::NoButtons);
        field->setDecimals(5);
        field->setRange(0, 32768);
        field->setSpecialValueText("-");
        field->setSingleStep(0.1);
        field->setKeyboardTracking(false);
        handle->setBuddy(field);
        sizes->addWidget(handle, 0, col);
        sizes->addWidget(field, 1, col);
        connect(field, &QDoubleSpinBox::valueChanged, this,
                [surface, horizontal](double v) { surface->setExtent(horizontal, v); });
        return std::pair{handle, field};
    };
    const auto xSize = addExtent(0, true), ySize = addExtent(1, false);
    tools->addLayout(sizes);
    auto* depthRow = new QHBoxLayout;
    auto* depthLabel = new QLabel("Z  Thickness", panel);
    depthLabel->setFont(font);
    depthRow->addWidget(depthLabel, 1);
    auto* depth = new DepthInput(panel);
    depth->setButtonSymbols(QAbstractSpinBox::NoButtons);
    depth->setAlignment(Qt::AlignRight);
    depth->setMinimumWidth(106);
    depth->setObjectName("DrawingThickness");
    depth->setAccessibleName("Thickness in scene units");
    depth->setDecimals(5);
    depth->setRange(0, 16384);
    depth->setSingleStep(0.05);
    depth->setKeyboardTracking(false);
    depth->setToolTip("Depth in scene units. Zero restores the flat drawing.");
    depthLabel->setBuddy(depth);
    depthRow->addWidget(depth);
    tools->addLayout(depthRow);
    auto* sliderRow = new QHBoxLayout;
    auto* slider = new QSlider(Qt::Horizontal, panel);
    slider->setObjectName("DrawingThicknessHandle");
    slider->setAccessibleName("Drag to change thickness");
    slider->setRange(0, 200);
    auto* flat = Button("Flat", "DrawingFlat", panel);
    sliderRow->addWidget(slider, 1);
    sliderRow->addWidget(flat);
    tools->addLayout(sliderRow);
    if (layer)
    {
        front->hide();
        orbit->hide();
        depthLabel->hide();
        depth->hide();
        slider->hide();
        flat->hide();
    }
    auto* fillRow = new QHBoxLayout;
    const auto textured = model["material"].toObject().contains("albedo");
    auto* label = new QLabel(textured ? "Tint" : "Fill", panel);
    label->setFont(font);
    fillRow->addWidget(label, 1);
    auto* custom = Button("Choose color", "DrawingColor", panel);
    fillRow->addWidget(custom);
    tools->addLayout(fillRow);
    auto* swatches = new QGridLayout;
    swatches->setSpacing(4);
    tools->addLayout(swatches);
    int index = 0;
    std::vector<Swatch*> chips;
    for (const char* hex : {"#1f5eff","#008567","#ec942b","#db4145","#774bd5","#ec6898","#20242d","#ffffff"})
    {
        const auto color = QColor(QString::fromLatin1(hex));
        auto* swatch = new Swatch(panel, color);
        chips.push_back(swatch);
        swatch->setCheckable(true);
        swatch->setObjectName("DrawingFill" + QString::number(index));
        swatch->setAccessibleName(color.name());
        swatch->setToolTip(color.name());
        swatch->setFixedSize(28,28);
        swatches->addWidget(swatch, 0, index);
        connect(swatch, &QToolButton::clicked, this, [surface, color, swatch]
        {
            surface->color(color);
            swatch->setChecked(surface->shape.fill.name() == color.name());
        });
        ++index;
    }
    connect(custom, &QPushButton::clicked, this, [this, surface]
    {
        surface->color(QColorDialog::getColor(surface->shape.fill, this, "Fill color"));
    });
    auto* bottom = new QHBoxLayout;
    auto* status = new QLabel(this);
    status->setObjectName("DrawingStatus");
    status->setWordWrap(true);
    status->setTextFormat(Qt::PlainText);
    bottom->addWidget(status, 1);
    auto* cancel = Button("Cancel", "DrawingCancel", this);
    auto* commit = Button(applying ? "Save && apply" : copy ? "Save copy" :
                          start == Start::Drawing ? "Save drawing" : "Save model", "DrawingSave", this);
    commit->setProperty("kind", "primary");
    bottom->addWidget(cancel);
    bottom->addWidget(commit);
    body->addLayout(bottom);
    surface->changed = [=, this, shown = std::vector<Corner>{}, shownPivot = QPointF{},
                        compiled = QSizeF{}]() mutable
    {
        static const QRegularExpression validName("^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$");
        context->setText(modeling() ? "MODEL" : layer ? "LAYER" : "DRAW");
        const bool named = validName.match(field->text()).hasMatch();
        const auto nameHint = "Use a name with letters A-Z, digits, dashes or underscores.";
        if (modeling())
        {
            dirty_ = faces->Dirty() || field->text() != QString::fromStdString(name);
            undo->setEnabled(!faces->Busy() && faces->CanUndo());
            redo->setEnabled(!faces->Busy() && faces->CanRedo());
            switchTool->setText("Draw in 2D");
            switchTool->setEnabled(!faces->Busy() && !faces->Dirty());
            switchTool->setToolTip("Undo model changes before starting a flat drawing.");
            commit->setText(applying ? "Save && apply" : copy ? "Save copy" : "Save model");
            commit->setEnabled(named && faces->Supported() && !faces->Busy() && (!applying || faces->Dirty()));
            status->setText(!named ? QString(nameHint) : applying
                            ? "Save a new model and apply only to " + QString::fromStdString(targetName) + "."
                            : copy ? "Saving a copy keeps the original unchanged."
                            : "Select a face and drag to shape it. Escape cancels a drag.");
            return;
        }
        const auto& shape = surface->shape;
        switchTool->setText("Model in 3D");
        switchTool->setEnabled(!surface->dragging() && shape == *initial);
        switchTool->setToolTip("Start with a box on an empty canvas. Undo drawing changes first.");
        commit->setText(layer ? (copy ? "Replace layer" : "Add layer") : applying ? "Save && apply" : copy ? "Save copy" :
                        start == Start::Cylinder ? "Save model" : "Save drawing");
        const auto total = int(shape.points.size());
        starters->setVisible(source.empty() && total == 0);
        starters->setEnabled(!surface->dragging());
        dirty_ = shape != *initial || field->text() != QString::fromStdString(name);
        count->setText(QString("%1 points").arg(total));
        count->setToolTip(QString("%1 of 256 mesh vertices including curve samples").arg(Sample(shape).path.size()));
        for (auto* chip : chips) chip->setChecked(chip->matches(shape.fill));
        custom->setText(shape.fill.name().toUpper() + "   Edit...");
        surface->issue = CheckOutline(shape);
        const bool valid = surface->issue.message.isEmpty();
        const bool idle = !surface->dragging();
        const bool tracing = !surface->reference.isNull();
        guide->setText(tracing ? "Replace..." : "Add reference...");
        guide->setEnabled(idle);
        clear->setEnabled(idle);
        clear->setVisible(tracing);
        fade->setVisible(tracing);
        note->setVisible(tracing);
        for (auto* button : modes->buttons())
        {
            const auto mode = Tool(modes->id(button));
            button->setChecked(mode == surface->tool);
            button->setEnabled(idle && (mode == Tool::Pen || (mode == Tool::Pivot ? total > 0 :
                               mode == Tool::Curve ? total >= 2 : total == 0)));
        }
        const bool pivotMode = surface->tool == Tool::Pivot;
        selectedPoint->setEnabled(idle && surface->selected >= 0);
        panHint->setVisible(!pivotMode);
        for (auto* input : {pivotX, pivotY})
        {
            const QSignalBlocker block(input);
            input->setVisible(pivotMode);
            input->setEnabled(idle);
            input->setSingleStep(surface->snap ? 0.1 : 0.01);
            input->setValue(input == pivotX ? shape.pivot.x() : shape.pivot.y());
        }
        mirror->setEnabled(idle && total >= 2);
        mirror->setToolTip(shape.closed ? "Flip the shape across the pivot." : "Complete a half outline across the pivot.");
        acrossX->setText(shape.closed ? "Flip left / right" : "Complete left / right");
        acrossY->setText(shape.closed ? "Flip top / bottom" : "Complete top / bottom");
        QString help;
        if (!surface->feedback.isEmpty()) help = surface->feedback;
        else if (pivotMode)
            help = "Click or drag to set the pivot. Alt skips snapping. Arrow keys nudge. P returns to Pen.";
        else if (surface->tool == Tool::Curve)
            help = "Drag an edge or a square handle. Shift links handles. Alt-click an edge to straighten it.";
        else if (surface->tool == Tool::Pencil)
            help = "Draw one stroke. Release to close and simplify it. The pencil ignores grid snap.";
        else if (surface->tool > Tool::Curve)
            help = "Drag between opposite corners. Hold Shift for equal sides.";
        else if (!shape.closed)
            help = "Click for a corner or drag for a curve. Click the first point to close, or mirror a half outline.";
        else if (valid) help = "Drag a point to move it. Click an edge to add a point. Use Curve to bend an edge.";
        else help = "Move a point or a curve handle. Delete removes the selected point.";
        hint->setText(help);
        close->setEnabled(idle && !pivotMode && !shape.closed && total >= 3);
        remove->setEnabled(idle && !pivotMode && surface->selected >= 0);
        undo->setEnabled(!surface->dragging() && surface->canUndo());
        redo->setEnabled(!surface->dragging() && surface->canRedo());
        const bool outlineDrag = surface->dragging() && !surface->sizing;
        const auto bounds = Bounds(shape);
        for (const auto& [handle, number] : {xSize, ySize})
        {
            const QSignalBlocker block(number);
            handle->setEnabled(valid && !outlineDrag);
            number->setEnabled(valid && !surface->dragging());
            number->setValue(handle == xSize.first ? bounds.width() : bounds.height());
        }
        {
            const QSignalBlocker blockNumber(depth), blockSlider(slider);
            depth->setValue(shape.thickness);
            if (!surface->sizing)
                slider->setMaximum(std::max(200, int(std::ceil(shape.thickness * 100))));
            slider->setValue(qRound(shape.thickness * 100));
        }
        depth->setEnabled(valid && !surface->dragging());
        slider->setEnabled(valid && !outlineDrag);
        flat->setEnabled(valid && !surface->dragging() && shape.thickness > 0);
        if (!valid || (outlineDrag && shape.points != shown))
        {
            shown.clear();
            preview->SetOutline({});
        }
        else if (idle && (shown != shape.points || shownPivot != shape.pivot))
        {
            shown = shape.points;
            shownPivot = shape.pivot;
            compiled = bounds.size();
            Shape unit = shape;
            unit.thickness = 1;
            preview->SetOutline(Source(unit, "drawing.preview", source));
        }
        preview->SetAppearance(shape.thickness, shape.fill,
            valid && compiled.width() > 0 ? bounds.width() / compiled.width() : 1,
            valid && compiled.height() > 0 ? bounds.height() / compiled.height() : 1, surface->sizing);
        const QString issue = named ? surface->issue.message : nameHint;
        commit->setEnabled(issue.isEmpty() && !surface->dragging() &&
                           (!applying || (shape != *initial && preview->Ready())) && (!layer || preview->Ready()));
        status->setText(!issue.isEmpty() ? issue : layer && !preview->Ready()
                           ? "Wait for a valid preview before adding this layer."
                           : applying && !preview->Ready()
                           ? "A successful preview is required before applying to the scene."
                           : applying
                           ? "Save a new drawing and apply only to " + QString::fromStdString(targetName) + "."
                           : layer ? "This drawing stays in the draft until you add the group to the scene."
                           : copy ? "Saving a copy keeps the original unchanged."
                           : "Saved drawings appear in Kit under In this project.");
    };
    if (applying || layer) preview->buildFinished = [surface] { surface->changed(); };
    if (faces)
    {
        faces->changed = [surface] { surface->changed(); };
        connect(switchTool, &QPushButton::clicked, this, [=]
        {
            pages->setCurrentWidget(modeling() ? drawingPage : faces);
            surface->changed();
            if (modeling()) faces->setFocus();
            else surface->setFocus();
        });
    }
    cancelGesture_ = [surface, slider, modeling, faces]
    {
        if (modeling()) return faces->CancelGesture();
        if (surface->cancelPan()) return true;
        if (!surface->dragging()) return false;
        const QSignalBlocker block(slider);
        slider->setSliderDown(false);
        surface->finishDrag(true);
        return true;
    };
    connect(field, &QLineEdit::textChanged, this, [surface] { surface->changed(); });
    connect(depth, &QDoubleSpinBox::valueChanged, this, [surface](double v) { surface->setThickness(v); });
    connect(flat, &QPushButton::clicked, this, [surface] { surface->setThickness(0); });
    connect(slider, &QSlider::sliderPressed, this, [surface] { surface->beginSizing(); });
    connect(slider, &QSlider::valueChanged, this, [surface](int v) { surface->setThickness(v / 100.0); });
    connect(slider, &QSlider::sliderReleased, this, [surface] { surface->finishDrag(false); });
    connect(snap, &QCheckBox::toggled, this, [surface](bool on)
    {
        surface->snap = on;
        surface->setFocus();
        surface->changed();
    });
    connect(undo, &QPushButton::clicked, this, [=] { if (modeling()) faces->Step(true); else surface->step(true); });
    connect(redo, &QPushButton::clicked, this, [=] { if (modeling()) faces->Step(false); else surface->step(false); });
    connect(close, &QPushButton::clicked, this, [surface] { surface->closeShape(); });
    connect(remove, &QPushButton::clicked, this, [surface] { surface->removePoint(); });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(commit, &QPushButton::clicked, this, [=, this]
    {
        if (!modeling())
        {
            if (surface->tool == Tool::Pivot)
            {
                pivotX->interpretText();
                pivotY->interpretText();
            }
            xSize.second->interpretText();
            ySize.second->interpretText();
            depth->interpretText();
        }
        if (!commit->isEnabled()) return;
        const auto id = "drawing." + field->text().toStdString();
        const auto error = save(id, modeling() ? faces->Source(id) : Source(surface->shape, id, source));
        if (!error.empty()) { status->setText(QString::fromStdString(error)); return; }
        accept();
    });
    new QShortcut(QKeySequence::Undo, this, [undo] { undo->click(); });
    new QShortcut(QKeySequence::Redo, this, [redo] { redo->click(); });
    new QShortcut(QKeySequence::Save, this, [commit] { commit->click(); });
    surface->changed();
    if (modeling()) faces->setFocus();
    else surface->setFocus();
}

void DrawingDialog::reject()
{
    if (cancelGesture_ && cancelGesture_()) return;
    if (dirty_ && QMessageBox::question(this, "Discard Canvas changes?",
        "Your unsaved edits will be lost.", QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Cancel) != QMessageBox::Discard) return;
    QDialog::reject();
}

} // namespace SagaEditor
