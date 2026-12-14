// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry2.h"
#include "SagaEngine/Math/Quat.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace SagaEngine::Math { struct Mat4; }

namespace SagaEngine::DebugDraw
{
using Math::Vec2;
using Math::Vec3;

struct Color
{
    float r = 1, g = 1, b = 1, a = 1;
};

enum class Depth : std::uint8_t { Tested, Overlay, XRay };
enum class Category : std::uint32_t
{
    General = 1, Physics = 2, Audio = 4, Network = 8, Gameplay = 16, Navigation = 32
};

struct Style
{
    Color color{};
    float width = 1.5f;   // Stroke width in pixels.
    Depth depth = Depth::Tested;
    Category category = Category::General;
    float seconds = 0;    // Zero expires at the next BeginFrame.
    bool filled = false;
};

enum class Shape : std::uint8_t { Line, Box, Capsule, Line2D, Rect2D, Circle2D, Cone, Cylinder, Arrow };

struct Command
{
    Shape shape{};
    Style style{};
    Vec3 a{}, b{}; // Endpoints, or centre and half extents for a box.
    float radius{};
    Math::Quat rotation = Math::Quat::Identity();
};

// Owned by the reader. Safe to submit to multiple views after the recorder
// has advanced or been destroyed. Screen coordinates start at the top left.
struct Frame
{
    std::vector<Command> commands;
    std::size_t dropped{};
    Vec2 canvas{}; // Optional logical size. Zero uses drawable pixels.
};
using Snapshot = std::shared_ptr<const Frame>;

// One recorder per world or tool. Begin/Seal belong to the frame owner;
// producers may record concurrently during the open interval.
class Recorder final
{
public:
    explicit Recorder(std::size_t capacity = 4096);
    bool BeginFrame(float elapsedSeconds, Vec2 canvas = {});
    [[nodiscard]] Snapshot Seal();
    void Clear();
    void SetEnabled(bool enabled);
    void SetMask(std::uint32_t categories);

    bool Line(Vec3 a, Vec3 b, Style style = {});
    bool Ray(Vec3 origin, Vec3 direction, float length, Style style = {});
    bool Box(Vec3 centre, Vec3 half, Math::Quat rotation, Style style = {});
    bool Aabb(Vec3 centre, Vec3 half, Style style = {});
    bool Sphere(Vec3 centre, float radius, Style style = {});
    bool Capsule(Vec3 a, Vec3 b, float radius, Style style = {});
    // Axial shapes use world units. Cone points from the base centre towards the tip.
    bool Cone(Vec3 base, Vec3 tip, float radius, Style style = {});
    bool Cylinder(Vec3 a, Vec3 b, float radius, Style style = {});
    bool Arrow(Vec3 start, Vec3 tip, Style style = {});

    // Composite calls are all-or-nothing at recorder capacity. Coordinates
    // are copied during the call. Axes use red X, green Y and blue Z.
    bool Axes(Vec3 origin, Math::Quat rotation, float length, Style style = {});
    bool Frustum(const Math::Mat4& viewProjection, Style style = {});
    bool Polyline(std::span<const Vec3> points, Style style = {}, bool closed = false);
    bool Polyline2D(std::span<const Vec2> points, Style style = {}, bool closed = false);
    /// Square grid on the local XZ plane, extending halfCells in each direction.
    bool Grid(Vec3 centre, Math::Quat rotation, float spacing, std::uint32_t halfCells, Style style = {});

    bool Line2D(Vec2 a, Vec2 b, Style style = {});
    bool Rect2D(Vec2 a, Vec2 b, Style style = {});
    bool Circle2D(Vec2 centre, float radius, Style style = {});

private:
    bool Add(Command cmd);
    template<class Generate>
    bool AddGroup(std::size_t count, Category category, Generate generate);
    std::mutex m_mutex;
    std::vector<Command> m_commands;
    std::size_t m_capacity;
    std::size_t m_dropped{};
    std::uint32_t m_mask = ~0u;
    Vec2 m_canvas{};
    bool m_enabled = true;
    bool m_open = false;
};
} // namespace SagaEngine::DebugDraw
