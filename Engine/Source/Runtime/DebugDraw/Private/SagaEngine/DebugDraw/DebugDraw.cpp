// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDraw.h"

#include "SagaEngine/Math/Mat4.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace SagaEngine::DebugDraw
{
namespace
{
bool ValidRotation(Math::Quat rotation)
{
    const float norm = rotation.NormSq();
    return std::isfinite(norm) && norm > 1.e-12f;
}

bool Valid(const Command& cmd)
{
    const auto& s = cmd.style;
    for (float v : {s.color.r, s.color.g, s.color.b, s.color.a})
        if (!(v >= 0 && v <= 1)) return false;
    if (!cmd.a.IsFinite() || !cmd.b.IsFinite() || !std::isfinite(s.seconds) || s.seconds < 0 ||
        !(s.width > 0 && s.width <= 4096) || s.depth > Depth::XRay) return false;
    if (cmd.shape == Shape::Capsule || cmd.shape == Shape::Circle2D)
        return std::isfinite(cmd.radius) && cmd.radius > 0;
    if (cmd.shape == Shape::Triangle)
    {
        const float areaSq = (cmd.b - cmd.a).Cross(cmd.third - cmd.a).LengthSq();
        return areaSq > 0 && std::isfinite(areaSq);
    }
    if (cmd.shape == Shape::Box)
        return ValidRotation(cmd.rotation) && cmd.b.x >= 0 && cmd.b.y >= 0 && cmd.b.z >= 0;
    if (cmd.shape == Shape::Cone || cmd.shape == Shape::Cylinder || cmd.shape == Shape::Arrow)
    {
        const float length = (cmd.b - cmd.a).Length();
        return length > 0 && std::isfinite(length) &&
               (cmd.shape == Shape::Arrow || (cmd.radius > 0 && std::isfinite(cmd.radius)));
    }
    return true;
}
} // namespace

Recorder::Recorder(std::size_t capacity) : m_capacity(capacity)
{
    m_commands.reserve(std::min<std::size_t>(capacity, 128));
}

bool Recorder::BeginFrame(float elapsed, Vec2 canvas)
{
    std::lock_guard lock(m_mutex);
    if (m_open || !m_enabled || !std::isfinite(elapsed) || elapsed < 0 ||
        !std::isfinite(canvas.x) || !std::isfinite(canvas.y) ||
        !((canvas.x == 0 && canvas.y == 0) || (canvas.x > 0 && canvas.y > 0))) return false;
    for (auto& cmd : m_commands) cmd.style.seconds -= elapsed;
    std::erase_if(m_commands, [](const Command& c) { return c.style.seconds <= 0; });
    for (auto& label : m_labels) label.style.seconds -= elapsed;
    std::erase_if(m_labels, [](const Label& l) { return l.style.seconds <= 0; });
    m_canvas = canvas;
    m_dropped = 0;
    m_open = true;
    return true;
}

Snapshot Recorder::Seal()
{
    std::lock_guard lock(m_mutex);
    if (!m_open) return {};
    m_open = false;
    if (m_commands.empty() && m_labels.empty() && !m_dropped) return {};
    auto frame = std::make_shared<Frame>();
    frame->canvas = m_canvas;
    frame->dropped = m_dropped;
    frame->commands = m_commands;
    frame->labels = m_labels;
    return frame;
}

void Recorder::Clear()
{
    std::lock_guard lock(m_mutex);
    m_commands.clear();
    m_labels.clear();
    m_dropped = 0;
    m_open = false;
}

void Recorder::SetEnabled(bool enabled)
{
    std::lock_guard lock(m_mutex);
    m_enabled = enabled;
    if (!enabled)
    {
        m_commands.clear();
        m_labels.clear();
        m_open = false;
    }
}

void Recorder::SetMask(std::uint32_t mask)
{
    std::lock_guard lock(m_mutex);
    m_mask = mask;
    std::erase_if(m_labels, [mask](const Label& l) {
        return !(mask & static_cast<std::uint32_t>(l.style.category));
    });
    std::erase_if(m_commands, [mask](const Command& c) {
        return !(mask & static_cast<std::uint32_t>(c.style.category));
    });
}

template<class Generate>
bool Recorder::AddGroup(std::size_t count, Category category, Generate generate)
{
    std::lock_guard lock(m_mutex);
    if (!m_open || !(m_mask & static_cast<std::uint32_t>(category))) return false;
    const auto start = m_commands.size();
    if (count > m_capacity - start - m_labels.size())
    {
        m_dropped += count;
        return false;
    }
    for (std::size_t i = 0; i < count; ++i)
    {
        Command cmd = generate(i);
        if (!Valid(cmd))
        {
            m_commands.resize(start);
            m_dropped += count;
            return false;
        }
        if (cmd.shape == Shape::Box) cmd.rotation = cmd.rotation.Normalized();
        m_commands.push_back(cmd);
    }
    return true;
}

bool Recorder::Add(Command cmd)
{
    return AddGroup(1, cmd.style.category, [&](std::size_t) { return cmd; });
}

bool Recorder::AddLabel(Label label, std::string_view text)
{
    std::lock_guard lock(m_mutex);
    if (!m_open || !(m_mask & static_cast<std::uint32_t>(label.style.category))) return false;
    if (text.empty() || text.size() > 1024 || !(label.height > 0 && label.height <= 512) ||
        !std::isfinite(label.offset.x) || !std::isfinite(label.offset.y) ||
        m_commands.size() + m_labels.size() >= m_capacity ||
        !Valid({Shape::Line, label.style, label.anchor}))
    {
        ++m_dropped;
        return false;
    }
    label.utf8.assign(text);
    m_labels.push_back(std::move(label));
    return true;
}

bool Recorder::Text2D(Vec2 p, std::string_view text, Style style, float height)
{
    return AddLabel({{p.x, p.y, 0}, {}, style, height, false, {}}, text);
}

bool Recorder::Text3D(Vec3 p, std::string_view text, Style style, float height, Vec2 offset)
{
    return AddLabel({p, offset, style, height, true, {}}, text);
}

bool Recorder::Line(Vec3 a, Vec3 b, Style s) { return Add({Shape::Line, s, a, b}); }
bool Recorder::Triangle(Vec3 a, Vec3 b, Vec3 c, Style s)
{
    return Add({.shape = Shape::Triangle, .style = s, .a = a, .b = b, .third = c});
}

bool Recorder::Ray(Vec3 p, Vec3 d, float length, Style s)
{
    const auto unit = d.TryNormalize();
    if (!unit || !(length > 0)) return false;
    return Line(p, p + *unit * length, s);
}
bool Recorder::Box(Vec3 p, Vec3 half, Math::Quat q, Style s)
{
    return Add({Shape::Box, s, p, half, 0, q});
}
bool Recorder::Aabb(Vec3 p, Vec3 half, Style s) { return Box(p, half, Math::Quat::Identity(), s); }
bool Recorder::Sphere(Vec3 p, float r, Style s) { return Capsule(p, p, r, s); }
bool Recorder::Capsule(Vec3 a, Vec3 b, float r, Style s) { return Add({Shape::Capsule, s, a, b, r}); }
bool Recorder::Line2D(Vec2 a, Vec2 b, Style s)
{
    return Add({Shape::Line2D, s, {a.x, a.y, 0}, {b.x, b.y, 0}});
}
bool Recorder::Rect2D(Vec2 a, Vec2 b, Style s)
{
    return Add({Shape::Rect2D, s, {a.x, a.y, 0}, {b.x, b.y, 0}});
}
bool Recorder::Circle2D(Vec2 p, float r, Style s)
{
    return Add({Shape::Circle2D, s, {p.x, p.y, 0}, {}, r});
}

bool Recorder::Cone(Vec3 base, Vec3 tip, float radius, Style s)
{
    return Add({Shape::Cone, s, base, tip, radius});
}

bool Recorder::Cylinder(Vec3 a, Vec3 b, float radius, Style s)
{
    return Add({Shape::Cylinder, s, a, b, radius});
}

bool Recorder::Arrow(Vec3 start, Vec3 tip, Style s)
{
    return Add({Shape::Arrow, s, start, tip});
}

bool Recorder::Axes(Vec3 origin, Math::Quat rotation, float length, Style s)
{
    if (!ValidRotation(rotation) || !(length > 0 && std::isfinite(length))) return false;
    rotation = rotation.Normalized();
    constexpr Vec3 axes[]{Vec3::Right(), Vec3::Up(), Vec3::Back()};
    const Color colours[]{{1,.08f,.06f,s.color.a}, {.08f,.85f,.18f,s.color.a}, {.06f,.25f,1,s.color.a}};
    return AddGroup(3, s.category, [&](std::size_t i) {
        auto axis = s;
        axis.color = colours[i];
        return Command{Shape::Arrow, axis, origin, origin + rotation.Rotate(axes[i])*length};
    });
}

bool Recorder::Frustum(const Math::Mat4& viewProjection, Style s)
{
    std::array<Vec3,8> corners;
    if (!Math::FrustumCornersZO(viewProjection, corners)) return false;
    return AddGroup(12, s.category, [&](std::size_t i) {
        const auto a = i < 8 ? i : i - 8;
        const auto b = i < 8 ? i / 4 * 4 + (i + 1) % 4 : a + 4;
        return Command{Shape::Line, s, corners[a], corners[b]};
    });
}

bool Recorder::Polyline(std::span<const Vec3> points, Style s, bool closed)
{
    if (points.size() < (closed ? 3u : 2u)) return false;
    return AddGroup(closed ? points.size() : points.size()-1, s.category, [&](std::size_t i) {
        return Command{Shape::Line, s, points[i], points[(i+1)%points.size()]};
    });
}

bool Recorder::Polyline2D(std::span<const Vec2> points, Style s, bool closed)
{
    if (points.size() < (closed ? 3u : 2u)) return false;
    return AddGroup(closed ? points.size() : points.size()-1, s.category, [&](std::size_t i) {
        const Vec2 a = points[i], b = points[(i+1)%points.size()];
        return Command{Shape::Line2D, s, {a.x,a.y,0}, {b.x,b.y,0}};
    });
}

bool Recorder::Grid(Vec3 centre, Math::Quat rotation, float spacing, std::uint32_t halfCells, Style s)
{
    if (!ValidRotation(rotation) || !(spacing > 0 && std::isfinite(spacing)) || !halfCells ||
        halfCells > (std::numeric_limits<std::size_t>::max()-2)/4) return false;
    rotation = rotation.Normalized();
    const auto u = rotation.Rotate(Vec3::Right()), v = rotation.Rotate(Vec3::Back());
    const std::size_t lines = std::size_t(halfCells)*2 + 1;
    return AddGroup(lines*2, s.category, [&](std::size_t i) {
        const float offset = (float(i%lines) - float(halfCells)) * spacing;
        const Vec3 mid = centre + (i < lines ? u : v)*offset;
        const Vec3 extent = (i < lines ? v : u)*(spacing*float(halfCells));
        return Command{Shape::Line, s, mid-extent, mid+extent};
    });
}
} // namespace SagaEngine::DebugDraw
