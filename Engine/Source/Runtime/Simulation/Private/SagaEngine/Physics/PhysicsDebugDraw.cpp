// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Physics/PhysicsDebugDraw.h>

#include <SagaEngine/Math/HeightField.h>

#include <algorithm>
#include <cmath>

namespace SagaEngine::Physics
{
bool DrawCollider(DebugDraw::Recorder& draw, const CollisionShape& shape,
                  Math::Vec3 origin, Math::Quat rotation, DebugDraw::Style style)
{
    const auto p = shape.params;
    if (!p.IsFinite() || p.x <= 0) return false;
    style.category = DebugDraw::Category::Physics;
    const float norm = rotation.NormSq();
    if (!std::isfinite(norm) || norm <= 1.e-12f) return false;
    rotation = rotation.Normalized();
    const auto centre = origin + rotation.Rotate(shape.offset);
    switch (shape.type)
    {
        case ShapeType::Box:
            return p.y > 0 && p.z > 0 && draw.Box(centre, p, rotation, style);
        case ShapeType::Sphere:
            return draw.Sphere(centre, p.x, style);
        case ShapeType::Capsule:
        {
            if (p.y < 0) return false;
            const auto axis = rotation.Rotate({0, p.y, 0});
            return draw.Capsule(centre - axis, centre + axis, p.x, style);
        }
        case ShapeType::Mesh:
        case ShapeType::ConvexHull:
        case ShapeType::Compound:
        case ShapeType::Terrain:
            return false;
    }
    return false;
}

bool DrawTerrain(DebugDraw::Recorder& draw, const Math::HeightField& field,
                 Math::Vec3 origin, Math::Quat rotation, DebugDraw::Style style)
{
    const auto width = field.Width(), depth = field.Depth();
    const float norm = rotation.NormSq();
    if (width < 2 || depth < 2 || field.Heights().size() != width * depth ||
        !origin.IsFinite() || !std::isfinite(norm) || norm <= 1.e-12f) return false;
    rotation = rotation.Normalized();
    style.category = DebugDraw::Category::Physics;
    const auto vertex = [&](std::size_t index) {
        return origin + rotation.Rotate(field.Vertex(index % width, index / width));
    };
    // Match AddTerrain's cell diagonals and winding, even on non-planar cells.
    for (std::size_t z = 0; z + 1 < depth; ++z)
    for (std::size_t x = 0; x + 1 < width; ++x)
    {
        const auto indices = field.CellIndices(x, z);
        for (int i : {0, 3})
            if (!draw.Triangle(vertex(indices[i]), vertex(indices[i+1]), vertex(indices[i+2]), style))
                return false;
    }
    return true;
}

void DrawContactPoint(DebugDraw::Recorder& draw, Math::Vec3 point, Math::Vec3 normal,
                      float normalLength, DebugDraw::Style style)
{
    style.category = DebugDraw::Category::Physics;
    style.filled = true;
    draw.Sphere(point, .065f, style);
    if (normalLength > 0 && std::isfinite(normalLength) && normal.LengthSq() > 0)
        draw.Arrow(point, point + normal * normalLength, style);
}

void DrawContacts(DebugDraw::Recorder& draw, const CollisionEvent& event,
                  float normalLength, DebugDraw::Style style)
{
    const auto count = std::min<std::size_t>(event.pointCount, event.points.size());
    for (std::size_t i = 0; i < count; ++i)
        DrawContactPoint(draw, event.points[i], event.normal, normalLength, style);
}
} // namespace SagaEngine::Physics
