// SPDX-License-Identifier: MPL-2.0
#include "FaceModel.h"
#include "SagaEditor/Kit/PartPicture.h"
#include "CanvasWorkspace.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPolygonF>
#include <QPushButton>
#include <QShortcut>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QToolButton>
#include <QVector3D>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <set>
#include <vector>

namespace SagaEditor
{
namespace
{
using Vec = QVector3D;
using Face = std::array<int, 4>;
enum class Tool { Pull, Inset, Taper, Panel };
using Corners = std::array<Vec, 4>;

struct Solid
{
    std::vector<Vec> vertices;
    std::vector<Face> faces;
    QColor color{74, 139, 227};
    bool operator==(const Solid&) const = default;

    Vec Dimensions() const
    {
        Vec lo = vertices.front(), hi = lo;
        for (auto v : vertices)
            for (int i = 0; i < 3; ++i)
            {
                lo[i] = std::min(lo[i],v[i]);
                hi[i] = std::max(hi[i],v[i]);
            }
        return hi-lo;
    }

    Vec Normal(const Face& f) const
    {
        return Vec::crossProduct(vertices[f[1]] - vertices[f[0]], vertices[f[2]] - vertices[f[0]]).normalized();
    }
    Vec Center(const Face& f) const
    {
        return (vertices[f[0]] + vertices[f[1]] + vertices[f[2]] + vertices[f[3]]) * 0.25f;
    }
};

Solid Box()
{
    return {{{-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1},
             {-1,-1, 1}, {1,-1, 1}, {1,1, 1}, {-1,1, 1}},
            {{4,5,6,7}, {1,0,3,2}, {5,1,2,6}, {0,4,7,3}, {7,6,2,3}, {0,1,5,4}}};
}

// Latitude rings share longitudes so the sloped sides stay planar. Stop
// half a latitude step short of each pole and close the small flat ends
// with pairs of rim edges. This avoids both triangles and repeated corners
// in the editable quad mesh. All three tools create a 2 x 2 x 2 part.
Solid RoundSolid(bool sphere)
{
    constexpr int sides = 32;
    const int rings = sphere ? 15 : 2;
    const double step = std::numbers::pi / rings;
    const double height = std::cos(step * 0.5);
    Solid mesh;
    mesh.vertices.reserve(sides * rings + 2);
    mesh.faces.reserve(sides * rings);
    for (int row = 0; row < rings; ++row)
    {
        const double latitude = (row - (rings - 1) * 0.5) * step;
        const double r = sphere ? std::cos(latitude) : 1.0;
        const double y = sphere ? std::sin(latitude) / height : (row ? 1.0 : -1.0);
        for (int i = 0; i < sides; ++i)
        {
            const double angle = i * (2 * std::numbers::pi / sides);
            mesh.vertices.emplace_back(float(r * std::cos(angle)), float(y), float(r * std::sin(angle)));
            if (!row) continue;
            const int a = (row - 1) * sides + i;
            const int b = (row - 1) * sides + (i + 1) % sides;
            mesh.faces.push_back({a, a + sides, b + sides, b});
        }
    }
    const int bottom = rings * sides, top = bottom + 1, last = bottom - sides;
    mesh.vertices.emplace_back(0, -1, 0);
    mesh.vertices.emplace_back(0, 1, 0);
    for (int i = 0; i < sides; i += 2)
    {
        const int end = (i + 2) % sides;
        mesh.faces.push_back({bottom, i, i + 1, end});
        mesh.faces.push_back({top, last + end, last + i + 1, last + i});
    }
    return mesh;
}

bool ValidFace(const Solid& mesh, const Face& f)
{
    const auto normal = mesh.Normal(f);
    for (int i = 0; i < 4; ++i)
    {
        const auto& a = mesh.vertices[f[i]];
        const auto& b = mesh.vertices[f[(i+1)%4]];
        const auto& c = mesh.vertices[f[(i+2)%4]];
        const auto cross = Vec::crossProduct(b-a, c-b);
        if (cross.lengthSquared() < 1.e-14f || Vec::dotProduct(cross.normalized(), normal) < 0.9999f)
            return false;
    }
    return true;
}

std::optional<Solid> Read(const QJsonObject& model)
{
    auto geometry = model["geometry"].toObject();
    auto data = geometry["quadMesh"].toObject();
    auto points = data["vertices"].toArray();
    auto faces = data["faces"].toArray();
    auto material = model["material"].toObject();
    auto rgba = material["baseColor"].toArray();
    if (model["schemaVersion"].toInt() != 2 || model["kind"].toString() != "static-model" ||
        geometry.size() != 1 || data.size() != 2 || faces.size() < 6 || faces.size() > 512 ||
        points.size() != faces.size()+2 || material["shaderDependency"].toString() != "renderer.solid" ||
        material.contains("albedo") || rgba.size() != 4 || rgba[3].toDouble() != 1) return {};
    for (auto c : rgba)
        if (!c.isDouble() || c.toDouble() < 0 || c.toDouble() > 1) return {};
    Solid mesh;
    mesh.color = QColor::fromRgbF(float(rgba[0].toDouble()), float(rgba[1].toDouble()), float(rgba[2].toDouble()));
    std::set<std::array<float, 3>> distinct;
    for (const auto value : points)
    {
        const auto xyz = value.toArray();
        if (xyz.size() != 3) return {};
        std::array<float, 3> v{};
        for (int i = 0; i < 3; ++i)
        {
            if (!xyz[i].isDouble() || std::abs(xyz[i].toDouble()) > 16384) return {};
            v[i] = float(xyz[i].toDouble());
        }
        if (!distinct.insert(v).second) return {};
        mesh.vertices.emplace_back(v[0], v[1], v[2]);
    }
    std::map<std::pair<int, int>, int> edges;
    std::set<int> used;
    double volume = 0;
    for (const auto entry : faces)
    {
        const auto corners = entry.toArray();
        if (corners.size() != 4) return {};
        Face f{};
        for (int i = 0; i < 4; ++i)
        {
            f[i] = corners[i].toInt(-1);
            if (f[i] < 0 || f[i] >= points.size()) return {};
            used.insert(f[i]);
        }
        if (!ValidFace(mesh, f)) return {};
        for (int i = 0; i < 4; ++i)
            if (!edges.emplace(std::pair{f[i],f[(i+1)%4]}, int(mesh.faces.size())).second) return {};
        const auto& v = mesh.vertices;
        volume += Vec::dotProduct(v[f[0]]-v[0], Vec::crossProduct(v[f[1]]-v[f[0]], v[f[2]]-v[f[0]]) +
                                                 Vec::crossProduct(v[f[2]]-v[f[0]], v[f[3]]-v[f[0]]));
        mesh.faces.push_back(f);
    }
    if (used.size() != mesh.vertices.size() || volume <= 0) return {};
    std::set<int> visited;
    std::vector<int> pending{0};
    while (!pending.empty())
    {
        int k = pending.back();
        pending.pop_back();
        if (!visited.insert(k).second) continue;
        const auto& f = mesh.faces[k];
        for (int i = 0; i < 4; ++i)
        {
            const auto it = edges.find({f[(i+1)%4],f[i]});
            if (it == edges.end()) return {};
            pending.push_back(it->second);
        }
    }
    if (visited.size() != mesh.faces.size()) return {};
    return mesh;
}

// Keep the selected face's index. Its four new neighbours can each be pulled in turn.
QString ConnectCap(Solid& mesh, int selected, const Corners& corners)
{
    if (mesh.faces.size() + 4 > 512) return "This model has reached its face limit.";
    const Face base = mesh.faces[selected];
    Face cap{};
    for (int i = 0; i < 4; ++i)
    {
        const auto v = corners[i];
        if (std::max({std::abs(v.x()), std::abs(v.y()), std::abs(v.z())}) > 16384)
            return "This edit exceeds the model bounds.";
        if (std::find(mesh.vertices.begin(), mesh.vertices.end(), v) != mesh.vertices.end())
            return "This edit would put two corners together.";
        cap[i] = int(mesh.vertices.size());
        mesh.vertices.push_back(v);
    }
    mesh.faces[selected] = cap;
    if (!ValidFace(mesh, cap)) return "The new face is too small.";
    for (int i = 0; i < 4; ++i)
    {
        int j = (i+1)%4;
        Face side{base[i], base[j], cap[j], cap[i]};
        if (!ValidFace(mesh, side)) return "The new edge is too small. Try a larger step.";
        mesh.faces.push_back(side);
    }
    return {};
}

QString Extend(Solid& mesh, int selected, float distance, float ratio)
{
    const auto& f = mesh.faces[selected];
    const auto normal = mesh.Normal(f), center = mesh.Center(f);
    Corners cap;
    for (int i = 0; i < 4; ++i)
        cap[i] = center + (mesh.vertices[f[i]] - center) * ratio + normal * distance;
    return ConnectCap(mesh, selected, cap);
}

// Clip each other face against the swept prism, including its boundary.
// Checking only the panel corners would miss a narrow wall through the middle.
bool HitsSurface(const Solid& mesh, int selected, const Corners& rim, Vec travel)
{
    const auto normal = mesh.Normal(mesh.faces[selected]);
    const auto axis = travel.normalized();
    struct Plane { Vec at, inward; };
    std::array<Plane, 6> planes;
    planes[0] = {rim[0], axis};
    planes[1] = {rim[0] + travel, -axis};
    for (int i = 0; i < 4; ++i)
        planes[i+2] = {rim[i], Vec::crossProduct(normal, rim[(i+1)%4]-rim[i]).normalized()};

    std::vector<Vec> polygon, clipped;
    for (int k = 0; k < int(mesh.faces.size()); ++k)
    {
        if (k == selected) continue;
        polygon.clear();
        for (int index : mesh.faces[k]) polygon.push_back(mesh.vertices[index]);
        for (const auto& plane : planes)
        {
            const auto distance = [&](Vec p) { return Vec::dotProduct(p-plane.at, plane.inward) + 1.e-5f; };
            clipped.clear();
            auto a = polygon.back();
            float da = distance(a);
            for (auto b : polygon)
            {
                const float db = distance(b);
                if ((da < 0) != (db < 0))
                    clipped.push_back(a + (b-a)*(da/(da-db)));
                if (db >= 0) clipped.push_back(b);
                a = b;
                da = db;
            }
            polygon.swap(clipped);
            if (polygon.empty()) break;
        }
        if (!polygon.empty()) return true;
    }
    return false;
}

// The rim and the walls are one edit. The final cap remains the selected face.
QString MakePanel(Solid& mesh, int selected, QRectF area, float depth)
{
    if (mesh.faces.size()+8 > 512) return "This panel needs eight more faces.";
    if (area.width() < 0.0099 || area.height() < 0.0099) return "Drag across the face to set both dimensions.";
    const auto& f = mesh.faces[selected];
    const auto& v = mesh.vertices;
    const auto position = [&](QPointF uv)
    {
        const float s = float(uv.x()), t = float(uv.y());
        const auto bottom = v[f[0]] + (v[f[1]]-v[f[0]])*s;
        const auto top = v[f[3]] + (v[f[2]]-v[f[3]])*s;
        return bottom + (top-bottom)*t;
    };
    const Corners rim{position(area.topLeft()), position(area.topRight()),
                      position(area.bottomRight()), position(area.bottomLeft())};
    const Vec travel = mesh.Normal(f)*depth;
    if (HitsSurface(mesh, selected, rim, travel))
        return "Panel touches another face. Reduce its depth or size.";
    if (const auto issue = ConnectCap(mesh, selected, rim); !issue.isEmpty()) return issue;
    Corners cap = rim;
    for (auto& vtx : cap) vtx += travel;
    return ConnectCap(mesh, selected, cap);
}

// Starters are ordinary connected quads. Build off the draft so a failed
// operation cannot leave a partial object or several undo steps behind.
QString StartSolid(Solid& mesh, Canvas::Symbol shape)
{
    QString issue;
    const auto size = [&](Vec scale)
    {
        for (auto& p : mesh.vertices) p *= scale;
    };
    const auto section = [&](int face, float length, float ratio = 1.f)
    {
        const int wall = int(mesh.faces.size());
        if (issue.isEmpty()) issue = Extend(mesh,face,length,ratio);
        return wall;
    };
    const auto detail = [&](int face, double width, double height, float depth)
    {
        if (issue.isEmpty())
            issue = MakePanel(mesh,face,{(1-width)/2,(1-height)/2,width,height},depth);
    };
    constexpr int front = 0, right = 2, left = 3, top = 4, bottom = 5;
    if (shape == Canvas::Symbol::Bot)
    {
        size({1.1f,0.74f,0.74f});
        detail(front,0.84,0.64,-0.18f);
        detail(front,0.88,0.7,0.07f);
        for (int side : {left,right}) detail(side,0.5,0.52,0.22f);
        detail(top,0.12,0.18,0.38f);
        section(top,0.09f,1.6f);
        section(top,0.22f);
        detail(bottom,0.36,0.36,0.2f);
        section(bottom,0.18f,2.1f);
        const int body = section(bottom,1.f);
        detail(body+2,0.62,0.58,-0.08f);
        for (int side : {body+1,body+3}) detail(side,0.62,0.8,0.33f);
        section(bottom,0.19f,0.78f);
        detail(bottom,0.78,0.78,0.24f);
        section(bottom,0.15f,1.62f);
    }
    else if (shape == Canvas::Symbol::Tower)
    {
        size({0.84f,1.44f,0.84f});
        section(bottom,0.3f,1.2f);
        section(bottom,0.32f);
        section(top,0.28f,1.32f);
        const int deck = section(top,0.88f);
        for (int side = 0; side < 4; ++side) detail(deck+side,0.78,0.54,-0.2f);
        section(top,0.12f,1.14f);
        section(top,0.19f);
        section(top,0.84f,0.36f);
        detail(top,0.26,0.26,0.64f);
        detail(front,0.42,0.82,-0.16f);
        detail(right,0.24,0.54,-0.16f);
    }
    else if (shape == Canvas::Symbol::Rocket)
    {
        size({0.68f,1.3f,0.68f});
        section(top,0.2f,0.9f);
        section(top,1.44f,0.12f);
        section(bottom,0.3f,0.7f);
        section(bottom,0.25f,1.18f);
        detail(bottom,0.8,0.8,-0.2f);
        detail(front,0.58,0.32,-0.12f);
        for (int fin : {left,right})
        {
            if (!issue.isEmpty()) break;
            issue = MakePanel(mesh,fin,{0.4,0.06,0.2,0.48},0.12f);
            if (!issue.isEmpty()) break;
            const auto& face = mesh.faces[fin];
            Corners cap;
            for (int i = 0; i < 4; ++i)
                cap[i] = mesh.vertices[face[i]] + mesh.Normal(face)*0.9f - Vec(0,i < 2 ? 0.52f : 1.25f,0);
            issue = ConnectCap(mesh,fin,cap);
        }
    }
    return issue;
}

QPushButton* Button(QWidget* parent, const char* text, const char* name)
{
    auto* b = new QPushButton(text, parent);
    b->setObjectName(name);
    b->setAutoDefault(false);
    return b;
}

// Orthographic view. The same projection drives drawing, picking and drag distances.
struct Camera
{
    float yaw = 0.61f, pitch = 0.46f;
    Vec target{};
    double zoom = 1;
    QPointF pan;
    Vec right, up, eye;
    QPointF origin;
    double scale = 1;

    void Update(int w, int h)
    {
        const float c = std::cos(yaw), s = std::sin(yaw), t = std::cos(pitch), u = std::sin(pitch);
        right = {c, 0, -s};
        up = {-s*u, t, -c*u};
        eye = {s*t, u, c*t};
        scale = std::min(w,h) * 0.215 * zoom;
        origin = QPointF(w*0.5, h*0.5) + pan;
    }
    QPointF Project(Vec v) const
    {
        v -= target;
        return origin + QPointF(Vec::dotProduct(v, right), -Vec::dotProduct(v, up))*scale;
    }
};
} // namespace

class FaceModel::View final : public QWidget
{
public:
    explicit View(QWidget* parent) : QWidget(parent)
    {
        setObjectName("FaceViewport");
        setAccessibleName("3D modeling view");
        setFocusPolicy(Qt::StrongFocus);
        setMinimumSize(320, 260);
        setMouseTracking(true);
        setCursor(Qt::CrossCursor);
    }

    struct State { Solid mesh; int face = 4; };
    State state;
    Solid initial;
    QJsonObject original;
    bool supported = true;
    std::vector<State> undo, redo;
    std::function<void()> refresh;
    Camera camera;
    Tool tool = Tool::Pull;
    double distance = 0.6;
    int percent = 65;
    bool raised = false;
    bool panelSnap = true;
    bool snap = true, edges = true, grid = true;
    enum class Gesture { None, Orbit, Pan, Edit };
    Gesture gesture = Gesture::None;
    QPointF start, last, axis;
    QPolygonF panelOutline;
    std::optional<State> before;
    QString message;
    int hover = -1;
    bool changed = false;

    void Notify() { update(); refresh(); }
    void Frame()
    {
        const auto& vertices = state.mesh.vertices;
        camera.Update(width(), height());
        const auto viewPoint = [&](Vec v) {
            return Vec(Vec::dotProduct(v, camera.right), Vec::dotProduct(v, camera.up),
                       Vec::dotProduct(v, camera.eye));
        };
        Vec low = viewPoint(vertices[0]), high = low;
        for (auto v : vertices)
        {
            const auto point = viewPoint(v);
            for (int k = 0; k < 3; ++k)
            {
                low[k] = std::min(low[k], point[k]);
                high[k] = std::max(high[k], point[k]);
            }
        }
        const auto center = (low+high)*0.5f;
        camera.target = camera.right*center.x() + camera.up*center.y() + camera.eye*center.z();
        const auto span = high-low;
        camera.zoom = std::clamp(3.55 / std::max(span.x(),span.y()), 0.0001, 500.0);
        camera.pan = {};
        update();
    }
    void Look(float yaw, float pitch)
    {
        if (gesture != Gesture::None) return;
        camera.yaw = yaw;
        camera.pitch = pitch;
        hover = -1;
        Frame();
        setFocus();
    }
    void Start(Canvas::Symbol shape)
    {
        if (gesture != Gesture::None || !original.isEmpty() || state.mesh.vertices != initial.vertices) return;
        auto next = state;
        message = StartSolid(next.mesh,shape);
        if (message.isEmpty())
        {
            next.face = 0;
            Record(std::move(state));
            state = std::move(next);
            Look(0.55f,0.28f);
        }
        Notify();
    }
    void ResizeModel(int axis, double size, bool uniform)
    {
        if (gesture != Gesture::None) return;
        auto next = state;
        const auto span = next.mesh.Dimensions()[axis];
        if (span <= 0) return;
        const double ratio = size/span;
        std::set<std::array<float,3>> distinct;
        // Scale around the model origin. Keep all existing face indices and the pivot.
        for (auto& point : next.mesh.vertices)
        {
            for (int i = 0; i < 3; ++i)
                if (i == axis || uniform) point[i] = float(point[i] * ratio);
            if (std::max({std::abs(point.x()),std::abs(point.y()),std::abs(point.z())}) > 16384 ||
                !distinct.insert({point.x(),point.y(),point.z()}).second)
            {
                message = "This size exceeds the model limits.";
                Notify();
                return;
            }
        }
        for (const auto& face : next.mesh.faces)
            if (!ValidFace(next.mesh,face))
            {
                message = "This size would collapse a face.";
                Notify();
                return;
            }
        if (next.mesh != state.mesh)
        {
            Record(std::move(state));
            state = std::move(next);
            Frame();
        }
        message.clear();
        Notify();
    }
    void Record(State old)
    {
        if (undo.size() >= 96) undo.erase(undo.begin());
        undo.push_back(std::move(old));
        redo.clear();
    }
    void History(bool back)
    {
        if (gesture != Gesture::None) return;
        auto& from = back ? undo : redo;
        if (from.empty()) return;
        (back ? redo : undo).push_back(std::move(state));
        state = std::move(from.back());
        from.pop_back();
        hover = -1;
        message.clear();
        Notify();
    }
    void Color(QColor value)
    {
        if (!value.isValid() || state.mesh.color == value || gesture != Gesture::None) return;
        Record(state);
        state.mesh.color = value;
        message.clear();
        Notify();
    }
    void Apply(double amount, int size)
    {
        if (gesture != Gesture::None) return;
        auto next = state;
        if (tool == Tool::Panel)
        {
            const double scale = size/100.0, border = (1-scale)/2;
            message = MakePanel(next.mesh, state.face, QRectF(border,border,scale,scale),
                                float(raised ? amount : -amount));
        }
        else
            message = Extend(next.mesh, state.face, tool == Tool::Inset ? 0.f : float(amount),
                             tool == Tool::Pull ? 1.f : float(size)*0.01f);
        if (message.isEmpty())
        {
            Record(std::move(state));
            state = std::move(next);
            hover = -1;
        }
        Notify();
    }
    bool Finish(bool cancel)
    {
        if (gesture == Gesture::None) return false;
        if (before)
        {
            if (cancel || !changed) state = std::move(*before);
            else Record(std::move(*before));
            before.reset();
        }
        changed = false;
        panelOutline.clear();
        gesture = Gesture::None;
        setCursor(Qt::CrossCursor);
        if (cancel) message.clear();
        Notify();
        return true;
    }

private:
    int Hit(QPointF pos)
    {
        camera.Update(width(), height());
        float best = -std::numeric_limits<float>::infinity();
        int result = -1;
        for (int k = 0; k < int(state.mesh.faces.size()); ++k)
        {
            const auto& f = state.mesh.faces[k];
            const auto n = state.mesh.Normal(f);
            const float denom = Vec::dotProduct(n, camera.eye);
            if (denom <= 1.e-5f) continue;
            const auto offset = (pos - camera.origin) / camera.scale;
            const auto base = camera.target + camera.right*float(offset.x()) - camera.up*float(offset.y());
            const float z = Vec::dotProduct(n, state.mesh.vertices[f[0]] - base) / denom;
            if (z <= best) continue;
            auto pt = base + camera.eye*z;
            bool inside = true;
            for (int i = 0; i < 4; ++i)
            {
                const auto a = state.mesh.vertices[f[i]], b = state.mesh.vertices[f[(i+1)%4]];
                if (Vec::dotProduct(Vec::crossProduct(b-a, pt-a), n) < -1.e-6f) { inside = false; break; }
            }
            if (inside) { result = k; best = z; }
        }
        return result;
    }

    // Invert the projected bilinear patch, including trapezoidal side faces.
    // Keep the original hit face for the whole drag, even outside its outline.
    QPointF PanelPoint(const QPolygonF& quad, QPointF pos) const
    {
        if (!quad.containsPoint(pos, Qt::OddEvenFill))
        {
            double best = std::numeric_limits<double>::infinity();
            auto closest = pos;
            for (int i = 0; i < 4; ++i)
            {
                const auto edge = quad[(i+1)%4] - quad[i];
                const auto length2 = QPointF::dotProduct(edge,edge);
                if (length2 == 0) continue;
                const auto t = std::clamp(QPointF::dotProduct(pos-quad[i],edge)/length2,0.0,1.0);
                const auto candidate = quad[i] + edge*t;
                const auto d = QLineF(pos,candidate).length();
                if (d < best) { best = d; closest = candidate; }
            }
            pos = closest;
        }
        const auto low = QLineF(quad[0],quad[1]), high = QLineF(quad[3],quad[2]);
        const auto cross = [](QPointF a, QPointF b) { return a.x()*b.y() - a.y()*b.x(); };
        const bool positive = cross(quad[3]-quad[0],quad[1]-quad[0]) > 0;
        double a = 0, b = 1;
        for (int i = 0; i < 24; ++i)
        {
            const double mid = (a+b)/2;
            const auto p = low.pointAt(mid);
            if ((cross(high.pointAt(mid)-p,pos-p) > 0) == positive) a = mid;
            else b = mid;
        }
        const double u = (a+b)/2;
        const auto across = high.pointAt(u)-low.pointAt(u);
        const double v = QPointF::dotProduct(pos-low.pointAt(u),across) /
                         std::max(1.e-14,QPointF::dotProduct(across,across));
        const auto limit = [this](double x)
        {
            return panelSnap ? std::clamp(std::round(x*20)/20,0.05,0.95) : std::clamp(x,0.01,0.99);
        };
        return {limit(u),limit(v)};
    }

    void DragPanel(QPointF pos)
    {
        panelOutline.clear();
        if (QLineF(start,pos).length() < 4) return;
        const auto& originalMesh = before->mesh;
        QPolygonF quad;
        for (int i : originalMesh.faces[before->face]) quad << camera.Project(originalMesh.vertices[i]);
        const auto area = QRectF(PanelPoint(quad,start), PanelPoint(quad,pos)).normalized();
        for (const QPointF uv : {area.topLeft(), area.topRight(), area.bottomRight(), area.bottomLeft()})
        {
            const auto p = QLineF(quad[0],quad[1]).pointAt(uv.x());
            const auto q = QLineF(quad[3],quad[2]).pointAt(uv.x());
            panelOutline << QLineF(p,q).pointAt(uv.y());
        }
        auto next = *before;
        message = MakePanel(next.mesh, next.face, area, float(raised ? distance : -distance));
        if (message.isEmpty())
        {
            state = std::move(next);
            changed = true;
            message = QString("%1% × %2%    %3 %4").arg(qRound(area.width()*100)).arg(qRound(area.height()*100))
                .arg(raised ? "Height" : "Depth").arg(distance,0,'f',3);
        }
    }

    void mousePressEvent(QMouseEvent* e) override
    {
        if (gesture != Gesture::None) return;
        setFocus();
        start = last = e->position();
        hover = -1;
        message.clear();
        if (e->button() == Qt::MiddleButton) gesture = Gesture::Pan;
        else if (e->button() == Qt::RightButton) gesture = Gesture::Orbit;
        else if (e->button() == Qt::LeftButton)
        {
            const int face = Hit(start);
            if (face < 0) gesture = Gesture::Orbit;
            else
            {
                state.face = face;
                before = state;
                gesture = Gesture::Edit;
                const auto& f = state.mesh.faces[face];
                const auto n = state.mesh.Normal(f);
                axis = tool == Tool::Inset ? camera.Project(state.mesh.Center(f)) - start
                                           : QPointF(Vec::dotProduct(n, camera.right), -Vec::dotProduct(n, camera.up));
                const double length = std::hypot(axis.x(), axis.y());
                axis = length < (tool == Tool::Inset ? 8.0 : 0.18) ? QPointF(0,-1) : axis / length;
            }
        }
        else return;
        setCursor(Qt::ClosedHandCursor);
        Notify();
    }

    void mouseMoveEvent(QMouseEvent* e) override
    {
        const auto pos = e->position();
        const auto delta = pos - last;
        last = pos;
        if (gesture == Gesture::Orbit)
        {
            camera.yaw -= float(delta.x())*0.009f;
            camera.pitch = std::clamp(camera.pitch + float(delta.y())*0.009f, -1.56f, 1.56f);
            update();
        }
        else if (gesture == Gesture::Pan) { camera.pan += delta; update(); }
        else if (before)
        {
            const double pixels = QPointF::dotProduct(pos-start, axis);
            changed = false;
            state = *before;
            message.clear();
            if (tool == Tool::Panel) DragPanel(pos);
            else if (pixels >= 4)
            {
                auto next = *before;
                const double raw = pixels / camera.scale;
                const auto amount = tool == Tool::Inset ? 0.0 :
                    std::clamp(snap ? std::max(0.1, std::round(raw*10)/10) : raw, 0.001, 100.0);
                const auto ratio = tool == Tool::Pull ? 1.0 : tool == Tool::Taper ? percent / 100.0
                    : std::clamp(1.0 - pixels/180.0, 0.1, 0.95);
                message = Extend(next.mesh, next.face, float(amount), float(ratio));
                if (message.isEmpty())
                {
                    changed = true;
                    state = std::move(next);
                    message = tool == Tool::Inset ? QString("Inner face %1%").arg(qRound(ratio*100))
                                                   : QString("Distance %1").arg(amount, 0, 'f', 3);
                }
            }
            else if (pixels < -4)
                message = tool == Tool::Inset ? "Drag toward the face center." : "Drag outward from the model.";
            Notify();
        }
        else
        {
            const int face = Hit(pos);
            if (face != hover) { hover = face; update(); }
        }
    }

    void mouseReleaseEvent(QMouseEvent* e) override
    {
        if ((e->button() == Qt::LeftButton && (before || gesture == Gesture::Orbit)) ||
            (e->button() == Qt::RightButton && gesture == Gesture::Orbit) ||
            (e->button() == Qt::MiddleButton && gesture == Gesture::Pan))
        {
            if (before && tool == Tool::Panel && last != e->position())
            {
                changed = false;
                state = *before;
                message.clear();
                DragPanel(e->position());
            }
            if (changed) message.clear();
            Finish(false);
        }
    }
    void leaveEvent(QEvent*) override { hover = -1; update(); }
    void wheelEvent(QWheelEvent* e) override
    {
        if (gesture != Gesture::None) return;
        camera.Update(width(),height());
        const auto old = camera.zoom;
        camera.zoom = std::clamp(old * std::pow(1.15, e->angleDelta().y() / 120.0), 0.0001, 500.0);
        camera.pan += (e->position()-camera.origin) * (1.0-camera.zoom/old);
        hover = -1;
        update();
        e->accept();
    }
    void keyPressEvent(QKeyEvent* e) override
    {
        if (e->key() == Qt::Key_Escape && Finish(true)) return;
        if (e->key() == Qt::Key_F && gesture == Gesture::None) { Frame(); return; }
        QWidget::keyPressEvent(e);
    }

    // Draw only the nearest surface at each pixel. A face-center sort fails when
    // a pulled side hides part of a neighbouring face.
    QImage Raster() const
    {
        const int factor = (width()*height() < 1250000 && gesture == Gesture::None) ? 2 : 1;
        const int w = width()*factor, h = height()*factor;
        QImage image(w,h,QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);
        std::vector<float> depth(w*h, -std::numeric_limits<float>::infinity());
        std::vector<int> visible(w*h, -1);
        std::vector<QRgb> colors(state.mesh.faces.size());
        const Vec light = (camera.up*0.78f - camera.right*0.42f + camera.eye*0.54f).normalized();
        for (int k = 0; k < int(state.mesh.faces.size()); ++k)
        {
            const auto& face = state.mesh.faces[k];
            const auto n = state.mesh.Normal(face);
            if (Vec::dotProduct(n,camera.eye) <= 1.e-5f) continue;
            const float intensity = 0.60f + 0.57f*std::max(0.f, Vec::dotProduct(n,light));
            const auto tint = state.mesh.color;
            auto shade = [=](int channel) { return std::clamp(qRound(channel*intensity) + (k == hover ? 22 : 0), 0, 255); };
            colors[k] = qRgb(shade(tint.red()), shade(tint.green()), shade(tint.blue()));
            std::array<QPointF,4> xy;
            std::array<float,4> z;
            double top = h, bottom = 0;
            for (int i = 0; i < 4; ++i)
            {
                const auto v = state.mesh.vertices[face[i]];
                xy[i] = camera.Project(v)*factor;
                z[i] = Vec::dotProduct(v-camera.target, camera.eye);
                top = std::min(top, xy[i].y());
                bottom = std::max(bottom, xy[i].y());
            }
            const int first = int(std::clamp(std::ceil(top-0.5), 0.0, double(h)));
            const int stop = int(std::clamp(std::ceil(bottom-0.5), 0.0, double(h)));
            for (int y = first; y < stop; ++y)
            {
                double left = std::numeric_limits<double>::infinity(), right = -left;
                float zLeft = 0, zRight = 0;
                for (int i = 0; i < 4; ++i)
                {
                    const int j = (i+1)%4;
                    if ((xy[i].y() > y+0.5) == (xy[j].y() > y+0.5)) continue;
                    const double t = (y+0.5-xy[i].y()) / (xy[j].y()-xy[i].y());
                    const double x = xy[i].x() + (xy[j].x()-xy[i].x())*t;
                    const float value = z[i] + (z[j]-z[i])*float(t);
                    if (x < left) { left = x; zLeft = value; }
                    if (x > right) { right = x; zRight = value; }
                }
                if (right <= left) continue;
                const int startX = int(std::clamp(std::ceil(left-0.5), 0.0, double(w)));
                const int endX = int(std::clamp(std::ceil(right-0.5), 0.0, double(w)));
                const float step = (zRight-zLeft)/float(right-left);
                for (int x = startX; x < endX; ++x)
                {
                    const float value = zLeft + step*float(x+0.5-left);
                    const int pixel = y*w+x;
                    if (value > depth[pixel]) { depth[pixel] = value; visible[pixel] = k; }
                }
            }
        }
        for (int y = 0; y < h; ++y)
        {
            auto* row = reinterpret_cast<QRgb*>(image.scanLine(y));
            for (int x = 0; x < w; ++x)
            {
                const int i = y*w+x;
                const int face = visible[i];
                if (face < 0) continue;
                const int step = face == state.face || face == hover ? 2*factor : factor;
                const bool border = (x>=step && visible[i-step]!=face) || (x+step<w && visible[i+step]!=face) ||
                                    (y>=step && visible[i-w*step]!=face) || (y+step<h && visible[i+w*step]!=face);
                row[x] = border && face == state.face ? qRgb(255,191,84)
                       : border && face == hover ? qRgb(210,239,255)
                       : border && edges ? qRgb(37,52,79) : colors[face];
            }
        }
        return image;
    }

    void paintEvent(QPaintEvent*) override
    {
        camera.Update(width(), height());
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        QLinearGradient background(0,0,0,height());
        background.setColorAt(0, QColor(28,35,48));
        background.setColorAt(1, QColor(45,55,72));
        p.fillRect(rect(), background);
        const auto origin = camera.Project({0,-1,0});
        double step = 0.5;
        while (step*camera.scale < 23) step *= 2;
        while (step*camera.scale > 85) step *= 0.5;
        const auto x = camera.Project({float(step),-1,0})-origin;
        const auto z = camera.Project({0,-1,float(step)})-origin;
        for (int i = -40; grid && i <= 40; ++i)
        {
            p.setPen(QPen(QColor(193,214,240, i==0 ? 50 : 18), 1));
            p.drawLine(origin+x*i-z*40, origin+x*i+z*40);
            p.drawLine(origin+z*i-x*40, origin+z*i+x*40);
        }
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        p.drawImage(rect(), Raster());
        if (!panelOutline.isEmpty())
        {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(changed ? QColor(226,241,255) : QColor(255,128,106), 2, Qt::DashLine));
            p.drawPolygon(panelOutline);
        }
        p.setPen(QColor(218,228,246));
        p.drawText(rect().adjusted(17,14,-17,-14), Qt::AlignTop|Qt::AlignLeft,
                   QString("3D    /    %1 faces").arg(state.mesh.faces.size()));
        p.setPen(QColor(255,199,105));
        p.drawText(rect().adjusted(17,14,-17,-14), Qt::AlignTop|Qt::AlignRight,
                   QString("Face %1").arg(state.face+1));
        const QPointF pivot(48,height()-47);
        const auto axisMark = [&](Vec v, const QColor& c, const char* name)
        {
            auto end = pivot + QPointF(Vec::dotProduct(v,camera.right),-Vec::dotProduct(v,camera.up))*27;
            p.setPen(QPen(c,2));
            p.drawLine(pivot,end);
            p.drawText(QRectF(end.x()-10, end.y()-10, 20,20).translated((end-pivot)*0.4), Qt::AlignCenter, name);
        };
        axisMark({1,0,0}, QColor(255,131,123), "X");
        axisMark({0,1,0}, QColor(117,220,166), "Y");
        axisMark({0,0,1}, QColor(127,182,255), "Z");
        if (!message.isEmpty())
        {
            p.setPen(QColor(255,210,132));
            p.drawText(rect().adjusted(90,0,-16,-18), Qt::AlignBottom|Qt::AlignRight|Qt::TextWordWrap, message);
        }
    }
};

FaceModel::FaceModel(QWidget* parent, const std::string& source) : QWidget(parent), view_(new View(this))
{
    auto* v = view_;
    auto* row = new QHBoxLayout(this);
    row->setContentsMargins(0,0,0,0);
    row->setSpacing(12);
    v->original = QJsonDocument::fromJson(QByteArray::fromStdString(source)).object();
    auto start = source.empty() ? std::optional<Solid>(Box()) : Read(v->original);
    if (!start)
    {
        v->supported = false;
        v->hide();
        row->addWidget(new QLabel("This solid cannot be edited safely. Its source is unchanged.", this));
        return;
    }
    v->state.mesh = v->initial = *start;
    v->Frame();
    auto* stage = new QVBoxLayout;
    row->addLayout(stage,1);
    auto* options = new QHBoxLayout;
    options->setSpacing(4);
    stage->addLayout(options);
    stage->addWidget(v,1);
    auto* rail = new QWidget(this);
    row->addWidget(Canvas::Inspector(rail,324));
    auto* tools = new QVBoxLayout(rail);
    tools->setContentsMargins(16,16,16,16);
    tools->setSpacing(10);
    auto heading = [&](const char* text)
    {
        auto* label = new QLabel(text,rail);
        auto f = label->font();
        f.setBold(true);
        label->setFont(f);
        tools->addWidget(label);
    };
    using Canvas::Symbol;
    auto* starters = Canvas::Starters(rail,{{Symbol::Bot,"Bot"},{Symbol::Tower,"Tower"},{Symbol::Rocket,"Rocket"}},
                                      [v](Symbol choice) { v->Start(choice); });
    tools->addWidget(starters);
    auto* selected = new QLabel(rail);
    selected->setProperty("role","sectionTitle");
    tools->addWidget(selected);
    auto* group = new QButtonGroup(this);
    auto* pull = Button(rail,"Pull","FacePull");
    auto* inset = Button(rail,"Inset","FaceInset");
    auto* taper = Button(rail,"Taper","FaceTaper");
    auto* panel = Button(rail,"Panel","FacePanel");
    const std::array symbols{Symbol::Pull,Symbol::Inset,Symbol::Taper,Symbol::Panel};
    int option = 0;
    for (auto* b : {pull,inset,taper,panel})
    {
        b->setCheckable(true);
        b->setProperty("kind","chip");
        b->setIcon(Canvas::Icon(symbols[option]));
        b->setIconSize(QSize(20,20));
        b->setToolTip(b->text() + "  (" + QString::number(option+1) + ")");
        new QShortcut(QKeySequence(Qt::Key_1+option),v,[b] { b->click(); },Qt::WidgetShortcut);
        b->setMinimumWidth(0);
        b->setSizePolicy(QSizePolicy::Preferred,QSizePolicy::Fixed);
        group->addButton(b);
        options->addWidget(b);
        ++option;
    }
    options->addStretch();
    pull->setChecked(true);
    auto* hint = new QLabel(rail);
    hint->setWordWrap(true);
    hint->setMinimumHeight(50);
    tools->addWidget(hint);
    auto* form = new QFormLayout;
    auto* direction = new QComboBox(rail);
    direction->setObjectName("FacePanelDirection");
    direction->addItems({"Recessed", "Raised"});
    form->addRow("Panel",direction);
    auto* distance = new QDoubleSpinBox(rail);
    distance->setObjectName("FaceDistance");
    distance->setDecimals(3);
    distance->setRange(0.001,100.0);
    distance->setSingleStep(0.1);
    distance->setValue(v->distance);
    auto* distanceLabel = new QLabel("Distance",rail);
    distanceLabel->setBuddy(distance);
    form->addRow(distanceLabel,distance);
    auto* ratio = new QSpinBox(rail);
    ratio->setObjectName("FacePercent");
    ratio->setRange(10,95);
    ratio->setSuffix("%");
    ratio->setValue(v->percent);
    auto* sizeLabel = new QLabel("End size",rail);
    sizeLabel->setBuddy(ratio);
    form->addRow(sizeLabel,ratio);
    tools->addLayout(form);
    auto* apply = Button(rail,"Pull face","FaceApply");
    apply->setProperty("kind","primary");
    tools->addWidget(apply);
    auto* snap = new QCheckBox("Snap drags to 0.1 units",rail);
    snap->setObjectName("FaceSnap");
    snap->setChecked(true);
    tools->addWidget(snap);
    tools->addSpacing(6);
    heading("Model color");
    auto* colors = new QHBoxLayout;
    colors->setSpacing(3);
    tools->addLayout(colors);
    for (const char* hex : {"#4a8be3","#20ac94","#f29145","#ca6c94","#a782ed","#e1e7ef"})
    {
        auto* chip = new QToolButton(rail);
        chip->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        const QColor color(QString::fromLatin1(hex));
        chip->setAccessibleName(hex);
        chip->setToolTip(hex);
        QPixmap icon(22,20);
        icon.fill(color);
        chip->setIcon(QIcon(icon));
        chip->setIconSize(icon.size());
        colors->addWidget(chip);
        connect(chip,&QToolButton::clicked,this,[v,color] { v->Color(color); });
    }
    auto* color = Button(rail,"Custom color","FaceColor");
    tools->addWidget(color);
    tools->addSpacing(8);
    heading("Model size");
    auto* dimensions = new QGridLayout;
    dimensions->setHorizontalSpacing(6);
    tools->addLayout(dimensions);
    auto* lock = new QCheckBox("Keep proportions",rail);
    lock->setObjectName("FaceUniformScale");
    tools->addWidget(lock);
    std::array<QDoubleSpinBox*,3> extents{};
    for (int i = 0; i < 3; ++i)
    {
        const QString axis = QString("XYZ").mid(i,1);
        auto* label = new QLabel(axis,rail);
        label->setProperty("role","kicker");
        auto* input = extents[i] = new QDoubleSpinBox(rail);
        input->setObjectName("FaceSize" + axis);
        input->setAccessibleName("Model size " + axis);
        input->setToolTip("Size along " + axis + " in scene units. Scales around the origin.");
        input->setDecimals(5);
        input->setRange(0.00001,32768);
        input->setButtonSymbols(QAbstractSpinBox::NoButtons);
        input->setSizePolicy(QSizePolicy::Ignored,QSizePolicy::Fixed);
        input->setKeyboardTracking(false);
        input->setSingleStep(0.1);
        label->setBuddy(input);
        dimensions->addWidget(label,0,i);
        dimensions->addWidget(input,1,i);
        dimensions->setColumnStretch(i,1);
        connect(input,&QDoubleSpinBox::valueChanged,v,[v,lock,i](double value)
        { v->ResizeModel(i,value,lock->isChecked()); });
    }
    tools->addStretch();
    auto* camera = new QHBoxLayout;
    stage->addLayout(camera);
    const auto view = [&](const char* label, float yaw, float pitch)
    {
        auto* b = new QToolButton(this);
        b->setObjectName("FaceView" + QString(label));
        b->setText(label);
        b->setToolTip("Frame the model from this direction");
        camera->addWidget(b);
        connect(b,&QToolButton::clicked,v,[v,yaw,pitch] { v->Look(yaw,pitch); });
    };
    constexpr float quarter = std::numbers::pi_v<float> / 2;
    view("Front",0,0);
    view("Right",quarter,0);
    view("Top",0,quarter);
    view("3D",0.61f,0.46f);
    camera->addStretch();
    auto* fit = Button(this,"Frame   F","FaceFrame");
    fit->setProperty("kind","chip");
    camera->addWidget(fit);
    auto* wire = new QCheckBox("Show edges",rail);
    wire->setObjectName("FaceEdges");
    wire->setChecked(true);
    tools->addWidget(wire);
    auto* grid = new QCheckBox("Show grid",rail);
    grid->setObjectName("FaceGrid");
    grid->setChecked(true);
    tools->addWidget(grid);
    connect(grid,&QCheckBox::toggled,this,[v](bool on) { v->grid=on; v->update(); });
    auto* help = new QLabel("Right drag to orbit. Middle drag to pan. Scroll to zoom.",rail);
    help->setWordWrap(true);
    help->setProperty("role","muted");
    tools->addWidget(help);
    connect(fit,&QPushButton::clicked,this,[v] { v->Frame(); v->setFocus(); });
    connect(wire,&QCheckBox::toggled,this,[v](bool on) { v->edges=on; v->update(); });
    connect(snap,&QCheckBox::toggled,this,[v](bool on)
    {
        if (v->tool == Tool::Panel) v->panelSnap = on;
        else v->snap = on;
    });
    connect(direction,&QComboBox::currentIndexChanged,this,[v,distanceLabel](int index)
    {
        v->raised = index == 1;
        distanceLabel->setText(v->raised ? "Height" : "Depth");
        v->message.clear();
        v->update();
    });
    connect(distance,&QDoubleSpinBox::valueChanged,this,[v](double n){ v->distance=n; });
    connect(ratio,&QSpinBox::valueChanged,this,[v](int n){ v->percent=n; });
    connect(color,&QPushButton::clicked,this,[this,v]
    {
        v->Color(QColorDialog::getColor(v->state.mesh.color,this,"Model color"));
    });
    connect(apply,&QPushButton::clicked,this,[v,distance,ratio]
    {
        distance->interpretText();
        ratio->interpretText();
        v->Apply(v->distance,v->percent);
        v->setFocus();
    });
    const auto choose = [=](Tool tool)
    {
        v->tool = tool;
        v->message.clear();
        v->update();
        const bool isPanel = tool == Tool::Panel;
        form->setRowVisible(direction,isPanel);
        distanceLabel->setText(isPanel ? (v->raised ? "Height" : "Depth") : "Distance");
        sizeLabel->setText(isPanel ? "Center size" : "End size");
        snap->setText(isPanel ? "Snap to 5% of face" : "Snap drags to 0.1 units");
        snap->setChecked(isPanel ? v->panelSnap : v->snap);
        distance->setEnabled(tool != Tool::Inset);
        ratio->setEnabled(tool != Tool::Pull);
        snap->setEnabled(tool != Tool::Inset);
        hint->setText(isPanel ? "Drag a rectangle on a face, or select a face and add a centered panel."
                     : tool == Tool::Pull ? "Drag a face outward or select it and set a distance."
                     : tool == Tool::Inset ? "Drag toward the face center to make a smaller face inside it."
                     : "Pull a face outward while narrowing its end. Set the end size below.");
        apply->setText(isPanel ? "Add centered panel" : tool == Tool::Pull ? "Pull face"
                        : tool == Tool::Inset ? "Inset face" : "Taper face");
        selected->setText(group->checkedButton()->text() + "   /   Face " + QString::number(v->state.face+1));
        v->setFocus();
    };
    connect(pull,&QPushButton::clicked,this,[choose] { choose(Tool::Pull); });
    connect(inset,&QPushButton::clicked,this,[choose] { choose(Tool::Inset); });
    connect(taper,&QPushButton::clicked,this,[choose] { choose(Tool::Taper); });
    connect(panel,&QPushButton::clicked,this,[choose] { choose(Tool::Panel); });
    v->refresh = [this,v,color,rail,starters,selected,group,extents,enabled = source.empty()]
    {
        starters->setVisible(enabled && v->state.mesh.vertices == v->initial.vertices);
        const auto span = v->state.mesh.Dimensions();
        for (int i = 0; i < 3; ++i)
        {
            const QSignalBlocker block(extents[i]);
            extents[i]->setValue(span[i]);
        }
        selected->setText(group->checkedButton()->text() + "   /   Face " + QString::number(v->state.face+1));
        for (auto* button : group->buttons()) button->setEnabled(v->gesture == View::Gesture::None);
        color->setText(v->state.mesh.color.name().toUpper() + "   Edit...");
        rail->setEnabled(v->gesture == View::Gesture::None);
        if (changed) changed();
    };
    choose(Tool::Pull);
    v->refresh();
    setFocusProxy(v);
}

bool FaceModel::Supported() const { return view_->supported; }
bool FaceModel::Dirty() const { return view_->state.mesh != view_->initial; }
bool FaceModel::Busy() const { return view_->gesture != View::Gesture::None; }
bool FaceModel::CanUndo() const { return !view_->undo.empty(); }
bool FaceModel::CanRedo() const { return !view_->redo.empty(); }
void FaceModel::Step(bool undo) { if (Supported()) view_->History(undo); }
bool FaceModel::CancelGesture() { return view_->Finish(true); }

namespace
{
std::string SerializeSolid(const std::string& id, const Solid& mesh, QJsonObject model, QColor initial)
{
    if (model.isEmpty())
    {
        model["kind"] = "static-model";
        model["schemaVersion"] = 2;
        model["provenance"] = QJsonObject{{"author","Project author"},{"license","LicenseRef-Project"},
                                          {"origin","Saga Studio drawing"}};
    }
    model["assetId"] = QString::fromStdString(id);
    QJsonArray vertices, faces;
    for (const auto v : mesh.vertices) vertices.append(QJsonArray{v.x(),v.y(),v.z()});
    for (const auto& f : mesh.faces) faces.append(QJsonArray{f[0],f[1],f[2],f[3]});
    const QJsonObject data{{"vertices",vertices},{"faces",faces}};
    model["geometry"] = QJsonObject{{"quadMesh",data}};
    auto material = model["material"].toObject();
    const auto& c = mesh.color;
    if (material.isEmpty() || c != initial)
        material["baseColor"] = QJsonArray{c.redF(),c.greenF(),c.blueF(),1};
    material["shaderDependency"] = "renderer.solid";
    model["material"] = material;
    return QJsonDocument(model).toJson(QJsonDocument::Indented).toStdString();
}
} // namespace

std::string FaceModel::Source(const std::string& id) const
{
    if (!Supported() || Busy()) return {};
    return SerializeSolid(id, view_->state.mesh, view_->original, view_->initial.color);
}

std::string FaceModel::MakePrimitive(Primitive kind, const std::string& id, QColor color, PictureMesh& picture)
{
    auto mesh = kind == Primitive::Cube ? Box() : RoundSolid(kind == Primitive::Sphere);
    mesh.color = color;
    picture = {};
    picture.vertices.reserve(mesh.faces.size() * 4);
    picture.indices.reserve(mesh.faces.size() * 6);
    picture.color = {float(color.redF()), float(color.greenF()), float(color.blueF()), 1.f};
    for (const auto& face : mesh.faces)
    {
        const auto n = mesh.Normal(face);
        const auto base = static_cast<std::uint32_t>(picture.vertices.size());
        for (int i : face)
        {
            const auto& v = mesh.vertices[i];
            picture.vertices.push_back({v.x(), v.y(), v.z(), n.x(), n.y(), n.z(), 0, 0});
        }
        for (auto corner : {0u, 1u, 2u, 0u, 2u, 3u}) picture.indices.push_back(base + corner);
    }
    return SerializeSolid(id, mesh, {}, {});
}
} // namespace SagaEditor
