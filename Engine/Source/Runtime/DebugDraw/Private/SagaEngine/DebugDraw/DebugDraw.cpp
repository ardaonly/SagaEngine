// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDraw.h"

#include <algorithm>
#include <cmath>

namespace SagaEngine::DebugDraw
{
namespace
{
bool Finite(Vec3 p)
{
    return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}

bool Valid(const Command& cmd)
{
    const auto& s = cmd.style;
    for (float v : {s.color.r, s.color.g, s.color.b, s.color.a})
        if (!(v >= 0 && v <= 1)) return false;
    if (!Finite(cmd.a) || !Finite(cmd.b) || !std::isfinite(s.seconds) || s.seconds < 0 ||
        !(s.width > 0 && s.width <= 4096) || s.depth > Depth::XRay) return false;
    if (cmd.shape == Shape::Capsule || cmd.shape == Shape::Circle2D)
        return std::isfinite(cmd.radius) && cmd.radius > 0;
    if (cmd.shape == Shape::Box)
    {
        const auto q = cmd.rotation;
        const float norm = q.x*q.x + q.y*q.y + q.z*q.z + q.w*q.w;
        return std::isfinite(norm) && norm > 1.e-12f &&
               cmd.b.x >= 0 && cmd.b.y >= 0 && cmd.b.z >= 0;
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
    if (m_commands.empty() && !m_dropped) return {};
    auto frame = std::make_shared<Frame>();
    frame->canvas = m_canvas;
    frame->dropped = m_dropped;
    frame->commands = m_commands;
    return frame;
}

void Recorder::Clear()
{
    std::lock_guard lock(m_mutex);
    m_commands.clear();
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
        m_open = false;
    }
}

void Recorder::SetMask(std::uint32_t mask)
{
    std::lock_guard lock(m_mutex);
    m_mask = mask;
    std::erase_if(m_commands, [mask](const Command& c) {
        return !(mask & static_cast<std::uint32_t>(c.style.category));
    });
}

bool Recorder::Add(Command cmd)
{
    std::lock_guard lock(m_mutex);
    if (!m_open || !(m_mask & static_cast<std::uint32_t>(cmd.style.category))) return false;
    if (m_commands.size() >= m_capacity || !Valid(cmd))
    {
        ++m_dropped;
        return false;
    }
    if (cmd.shape == Shape::Box) cmd.rotation = cmd.rotation.Normalized();
    m_commands.push_back(cmd);
    return true;
}

bool Recorder::Line(Vec3 a, Vec3 b, Style s) { return Add({Shape::Line, s, a, b}); }
bool Recorder::Ray(Vec3 p, Vec3 d, float length, Style s)
{
    const float norm = d.Length();
    if (!(norm > 0 && std::isfinite(norm) && length > 0)) return false;
    return Line(p, p + (d / norm) * length, s);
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
} // namespace SagaEngine::DebugDraw
