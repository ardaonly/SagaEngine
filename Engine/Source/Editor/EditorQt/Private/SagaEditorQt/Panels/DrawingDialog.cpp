// SPDX-License-Identifier: MPL-2.0
#include "DrawingDialog.h"
#include "DrawingPreview.h"
#include "FaceModel.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QDoubleSpinBox>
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
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRegularExpression>
#include <QShortcut>
#include <QStackedLayout>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <optional>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
struct Corner
{
    QString id;
    QPointF position;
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

// Zero-based indices refer to the editable order. Edge i starts at point i.
struct OutlineIssue
{
    QString message;
    int firstEdge = -1;
    int secondEdge = -1;
    int point = -1;
};

OutlineIssue CheckOutline(const Shape& shape)
{
    auto points = shape.points;
    const int n = int(points.size());
    if (n < 3) return {"Add at least three points."};
    if (!shape.closed) return {"Click the first point or choose Close shape."};
    std::map<std::pair<float, float>, int> positions;
    for (int i = 0; i < n; ++i)
    {
        const auto offset = points[i].position - shape.pivot;
        const auto xy = std::pair{float(offset.x()), float(offset.y())};
        points[i].position = {xy.first, xy.second};
        const auto [other, added] = positions.emplace(xy, i);
        if (!added)
            return {QString("Points %1 and %2 overlap. Drag one away or click again to select the other.")
                        .arg(other->second + 1).arg(i + 1), -1, -1, i};
    }
    const auto turn = [](QPointF a, QPointF b, QPointF c)
    { return (b.x()-a.x()) * (c.y()-a.y()) - (b.y()-a.y()) * (c.x()-a.x()); };
    for (int i = 0; i < n; ++i)
    {
        const auto a = points[i].position, b = points[(i+1)%n].position, c = points[(i+2)%n].position;
        if (QLineF(a, b).length() < 0.00001)
            return {QString("Edge %1 is too short. Move its points apart.").arg(i + 1), i, -1, i};
        if (turn(a, b, c) == 0 && QPointF::dotProduct(b - a, c - b) < 0)
            return {QString("The outline doubles back at point %1. Move or delete it.").arg((i+1)%n + 1),
                    i, (i+1)%n, (i+1)%n};
        for (int j = i + 2; j < n; ++j)
        {
            if (i == 0 && j == n - 1) continue;
            const auto p = points[j].position, q = points[(j+1)%n].position;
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
        if (item.size() != 2 || id.trimmed().isEmpty() || id.size() > 128 || xy.size() != 2 ||
            !xy[0].isDouble() || !xy[1].isDouble() || std::abs(xy[0].toDouble()) > 16384 ||
            std::abs(xy[1].toDouble()) > 16384 ||
            std::any_of(shape.points.begin(), shape.points.end(), [&](const Corner& p) { return p.id == id; }))
            return {};
        shape.points.push_back({id, {xy[0].toDouble(), xy[1].toDouble()}});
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
        points.append(QJsonObject{{"id", p.id}, {"position", QJsonArray{p.position.x(), p.position.y()}}});
    auto profile = model["geometry"].toObject()["profile"].toObject();
    if (original.empty())
        profile = QJsonObject{{"layerId", "shape"}, {"closed", true}, {"pivot", QJsonArray{0, 0}}};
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
        for (const auto& p : shape.points)
            half = std::max({half, std::abs(p.position.x()-shape.pivot.x()) * 1.2,
                             std::abs(p.position.y()-shape.pivot.y()) * 1.2});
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

    void beginThickness()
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

    void finishDrag(bool cancel)
    {
        if (!start) return;
        Shape before = std::move(*start);
        start.reset();
        sizing = false;
        if (cancel) { shape = before; selected = -1; }
        record(before);
    }
    void step(bool back)
    {
        if (start) { finishDrag(true); return; }
        auto& from = back ? undo : redo;
        if (from.empty()) return;
        (back ? redo : undo).push_back(shape);
        shape = std::move(from.back());
        from.pop_back();
        selected = -1;
        refresh();
    }
    void closeShape()
    {
        if (shape.closed || shape.points.size() < 3 || start) return;
        const Shape before = shape;
        shape.closed = true;
        selected = -1;
        record(before);
    }
    void removePoint()
    {
        if (selected < 0 || start) return;
        const Shape before = shape;
        shape.points.erase(shape.points.begin() + selected);
        if (shape.points.size() < 3) shape.closed = false;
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

    std::vector<Shape> undo, redo;
    std::optional<Shape> start;
    double half = 2.0;
    int serial = 0;
    std::optional<QPointF> hover;
    double scale() const { return std::min(width(), height()) / (2.0 * half); }
    QPointF center() const { return {width() / 2.0, height() / 2.0}; }
    QPointF screen(QPointF p) const
    {
        p -= shape.pivot;
        return center() + QPointF(p.x(), -p.y()) * scale();
    }
    QPointF local(QPointF pos) const
    {
        const QPointF p = (pos - center()) / scale() + QPointF(shape.pivot.x(), -shape.pivot.y());
        const auto coordinate = [&](double v)
        { return float(std::clamp(snap ? std::round(v * 10) / 10 : v, -16384.0, 16384.0)); };
        return {coordinate(p.x()), coordinate(-p.y())};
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
    Corner corner(QPointF pos)
    {
        QString id;
        do { id = "p" + QString::number(++serial); }
        while (std::any_of(shape.points.begin(), shape.points.end(), [&](const Corner& p){ return p.id == id; }));
        return {id, local(pos)};
    }

    void mousePressEvent(QMouseEvent* event) override
    {
        if (event->button() != Qt::LeftButton || start) return;
        setFocus();
        const auto pos = event->position();
        selected = hit(pos, true);
        if (selected == 0 && !shape.closed && shape.points.size() >= 3) { closeShape(); return; }
        if (selected >= 0) { start = shape; refresh(); return; }
        if (shape.points.size() >= MaxPoints) { refresh(); return; }
        int insert = int(shape.points.size());
        if (shape.closed)
        {
            // Only a click near an edge inserts a new corner.
            double best = 9;
            insert = -1;
            for (int i = 0; i < int(shape.points.size()); ++i)
            {
                const auto a = screen(shape.points[i].position);
                const auto delta = screen(shape.points[(i+1)%shape.points.size()].position) - a;
                const double length2 = QPointF::dotProduct(delta, delta);
                if (length2 == 0) continue;
                const double t = std::clamp(QPointF::dotProduct(pos-a, delta) / length2, 0.0, 1.0);
                const double distance = QLineF(pos, a + t * delta).length();
                if (distance < best) { best = distance; insert = i + 1; }
            }
            if (insert < 0) { refresh(); return; }
        }
        start = shape;
        shape.points.insert(shape.points.begin() + insert, corner(pos));
        selected = insert;
        refresh();
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        hover = event->position();
        if (start && !sizing && selected >= 0)
        {
            shape.points[selected].position = local(*hover);
            refresh();
        }
        else update();
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton) finishDrag(false);
    }
    void leaveEvent(QEvent*) override { hover.reset(); update(); }
    void keyPressEvent(QKeyEvent* event) override
    {
        const int key = event->key();
        if (key == Qt::Key_Escape && start) { finishDrag(true); return; }
        if (key == Qt::Key_Delete || key == Qt::Key_Backspace) { removePoint(); return; }
        if (key == Qt::Key_Return || key == Qt::Key_Enter) { closeShape(); return; }
        if (!start && selected >= 0 && key >= Qt::Key_Left && key <= Qt::Key_Down)
        {
            const Shape before = shape;
            const double step = snap ? 0.1 : 0.01;
            auto& p = shape.points[selected].position;
            p.rx() = float(std::clamp(p.x() + step * ((key == Qt::Key_Right) - (key == Qt::Key_Left)), -16384.0, 16384.0));
            p.ry() = float(std::clamp(p.y() + step * ((key == Qt::Key_Up) - (key == Qt::Key_Down)), -16384.0, 16384.0));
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
        const auto faded = [text](int alpha) { auto ink = text; ink.setAlpha(alpha); return ink; };
        double step = 0.1 * scale();
        while (step < 9.0) step *= 2;
        painter.setPen(faded(32));
        for (double x = std::fmod(center().x(), step); x < width(); x += step)
            for (double y = std::fmod(center().y(), step); y < height(); y += step)
                painter.drawPoint(QPointF(x,y));
        painter.setPen(faded(34));
        painter.drawLine(QPointF(0, center().y()), QPointF(width(), center().y()));
        painter.drawLine(QPointF(center().x(), 0), QPointF(center().x(), height()));
        if (shape.points.empty())
        {
            painter.setPen(faded(175));
            painter.drawText(rect().adjusted(0, 0, 0, -48), Qt::AlignCenter, "Click to place the first point");
            return;
        }
        painter.setRenderHint(QPainter::Antialiasing);
        QPolygonF path;
        for (const auto& p : shape.points) path << screen(p.position);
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
            if (hover)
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
        const int marked = issue.point >= 0 && selected >= 0 && path[selected] == path[issue.point]
            ? selected : issue.point;
        for (int i = 0; i < n; ++i)
        {
            if (i != selected && selected >= 0 && path[i] == path[selected]) continue;
            const bool first = !shape.closed && i == 0;
            const bool end = !shape.closed && i == n - 1;
            const int previous = (i+n-1)%n;
            const bool affected = invalid && (i == marked || i == issue.firstEdge || i == issue.secondEdge ||
                                              previous == issue.firstEdge || previous == issue.secondEdge);
            const QColor ink = affected ? warning : line;
            painter.setBrush(bg);
            painter.setPen(QPen(i == selected ? text : ink, 2));
            const int r = first || end || affected || i == selected ? 6 : 4;
            painter.drawEllipse(path[i], r, r);
            if (first || end || i == selected)
            {
                painter.setBrush(ink);
                painter.setPen(Qt::NoPen);
                painter.drawEllipse(path[i], 3, 3);
            }
            if (invalid && i == marked)
            {
                painter.setPen(text);
                painter.drawText(path[i] + QPointF(12,-12), QString::number(i + 1));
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
                             bool copy, Save save) : QDialog(parent)
{
    setObjectName("SagaDrawingDialog");
    setWindowTitle("Saga Canvas  |  Saga Studio");
    resize(940, 600);
    auto* body = new QVBoxLayout(this);
    body->setContentsMargins(16,16,16,16);
    body->setSpacing(12);
    const auto model = QJsonDocument::fromJson(QByteArray::fromStdString(source)).object();
    const bool solid = model["geometry"].toObject().contains("quadMesh");
    const auto initial = solid ? std::optional<Shape>(Shape{}) : ReadShape(source);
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
    auto* title = new QLabel("Saga Canvas", this);
    title->setProperty("role", "sectionTitle");
    auto font = title->font();
    font.setBold(true);
    title->setFont(font);
    top->addWidget(title);
    auto* field = new QLineEdit(QString::fromStdString(name), this);
    field->setObjectName("DrawingName");
    field->setAccessibleName("Drawing name");
    field->setMaxLength(48);
    field->setReadOnly(!source.empty() && !copy);
    top->addWidget(field, 1);
    auto* switchTool = Button("Model in 3D", "DrawingModel3D", this);
    switchTool->setVisible(source.empty());
    top->addWidget(switchTool);
    auto* undo = Button("Undo", "DrawingUndo", this);
    auto* redo = Button("Redo", "DrawingRedo", this);
    top->addWidget(undo);
    top->addWidget(redo);
    body->addLayout(top);
    auto* pages = new QStackedLayout;
    body->addLayout(pages, 1);
    auto* drawingPage = new QWidget(this);
    pages->addWidget(drawingPage);
    auto* faces = (solid || source.empty()) ? new FaceModel(this, source) : nullptr;
    if (faces) pages->addWidget(faces);
    if (solid) pages->setCurrentWidget(faces);
    const auto modeling = [pages, faces] { return faces && pages->currentWidget() == faces; };
    auto* row = new QHBoxLayout(drawingPage);
    row->setContentsMargins(0,0,0,0);
    row->setSpacing(16);
    auto* drawing = new QVBoxLayout;
    row->addLayout(drawing, 1);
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
    edit->addWidget(snap);
    edit->addWidget(close);
    edit->addWidget(remove);
    drawing->addLayout(edit);
    drawing->addWidget(surface, 1);
    auto* hint = new QLabel(this);
    hint->setProperty("role", "muted");
    hint->setWordWrap(true);
    drawing->addWidget(hint);
    auto* panel = new QWidget(this);
    panel->setFixedWidth(264);
    auto* tools = new QVBoxLayout(panel);
    tools->setContentsMargins(0,0,0,0);
    tools->setSpacing(9);
    row->addWidget(panel);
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

    auto* depthRow = new QHBoxLayout;
    auto* depthLabel = new QLabel("Thickness", panel);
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
    auto* commit = Button(copy ? "Save copy" : "Save drawing", "DrawingSave", this);
    commit->setProperty("kind", "primary");
    bottom->addWidget(cancel);
    bottom->addWidget(commit);
    body->addLayout(bottom);
    surface->changed = [=, this, shown = std::vector<Corner>{}]() mutable
    {
        static const QRegularExpression validName("^[a-zA-Z0-9][a-zA-Z0-9_-]{0,47}$");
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
            commit->setText(copy ? "Save copy" : "Save model");
            commit->setEnabled(named && faces->Supported() && !faces->Busy());
            status->setText(!named ? nameHint : copy ? "Saving a copy keeps the original unchanged."
                            : "Select a face and drag to shape it. Escape cancels a drag.");
            return;
        }
        const auto& shape = surface->shape;
        switchTool->setText("Model in 3D");
        switchTool->setEnabled(!surface->dragging() && shape == *initial);
        switchTool->setToolTip("Start with a box on an empty canvas. Undo drawing changes first.");
        commit->setText(copy ? "Save copy" : "Save drawing");
        const auto total = int(shape.points.size());
        dirty_ = shape != *initial || field->text() != QString::fromStdString(name);
        count->setText(QString("%1 points").arg(total));
        count->setToolTip("Up to 256 points");
        for (auto* chip : chips) chip->setChecked(chip->matches(shape.fill));
        custom->setText(shape.fill.name().toUpper() + "   Edit...");
        surface->issue = CheckOutline(shape);
        const bool valid = surface->issue.message.isEmpty();
        hint->setText(!shape.closed ? "Click to add points. Click the first point to fill the shape."
                      : valid ? "Drag a point to move it. Click an edge to add a point. Drag the preview to turn it."
                      : "Select a point and drag it or use the arrow keys. Delete removes the selected point.");
        close->setEnabled(!surface->dragging() && !shape.closed && total >= 3);
        remove->setEnabled(!surface->dragging() && surface->selected >= 0);
        undo->setEnabled(!surface->dragging() && surface->canUndo());
        redo->setEnabled(!surface->dragging() && surface->canRedo());
        const bool outlineDrag = surface->dragging() && !surface->sizing;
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
        else if (!outlineDrag && shown != shape.points)
        {
            shown = shape.points;
            Shape unit = shape;
            unit.thickness = 1;
            preview->SetOutline(Source(unit, "drawing.preview", source));
        }
        preview->SetAppearance(shape.thickness, shape.fill);
        const QString issue = named ? surface->issue.message : nameHint;
        commit->setEnabled(issue.isEmpty() && !surface->dragging());
        status->setText(!issue.isEmpty() ? issue : copy ? "Saving a copy keeps the original unchanged."
                           : "Saved drawings appear in Kit under In this project.");
    };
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
        if (!surface->dragging()) return false;
        const QSignalBlocker block(slider);
        slider->setSliderDown(false);
        surface->finishDrag(true);
        return true;
    };
    connect(field, &QLineEdit::textChanged, this, [surface] { surface->changed(); });
    connect(depth, &QDoubleSpinBox::valueChanged, this, [surface](double v) { surface->setThickness(v); });
    connect(flat, &QPushButton::clicked, this, [surface] { surface->setThickness(0); });
    connect(slider, &QSlider::sliderPressed, this, [surface] { surface->beginThickness(); });
    connect(slider, &QSlider::valueChanged, this, [surface](int v) { surface->setThickness(v / 100.0); });
    connect(slider, &QSlider::sliderReleased, this, [surface] { surface->finishDrag(false); });
    connect(snap, &QCheckBox::toggled, this, [surface](bool on) { surface->snap = on; surface->setFocus(); });
    connect(undo, &QPushButton::clicked, this, [=] { if (modeling()) faces->Step(true); else surface->step(true); });
    connect(redo, &QPushButton::clicked, this, [=] { if (modeling()) faces->Step(false); else surface->step(false); });
    connect(close, &QPushButton::clicked, this, [surface] { surface->closeShape(); });
    connect(remove, &QPushButton::clicked, this, [surface] { surface->removePoint(); });
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(commit, &QPushButton::clicked, this, [=, this]
    {
        if (!modeling()) depth->interpretText();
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
    if (dirty_ && QMessageBox::question(this, "Discard drawing changes?",
        "Your unsaved edits will be lost.", QMessageBox::Discard | QMessageBox::Cancel,
        QMessageBox::Cancel) != QMessageBox::Discard) return;
    QDialog::reject();
}

} // namespace SagaEditor
