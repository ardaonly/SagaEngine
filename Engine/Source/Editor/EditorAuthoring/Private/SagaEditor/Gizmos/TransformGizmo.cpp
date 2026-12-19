// SPDX-License-Identifier: MPL-2.0
/// @file TransformGizmo.cpp
/// @brief Transform handle hit testing, dragging and line drawing.

#include "SagaEditor/Gizmos/TransformGizmo.h"

#include "SagaEngine/Math/MathConstants.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace SagaEditor
{
namespace
{
using SagaEngine::Math::Quat;
using SagaEngine::Math::Transform;
using SagaEngine::Math::Vec3;

constexpr float kEpsilon = 1.0e-6f;
constexpr float kHandlePixels = 110.0f;

Vec3 AxisVector(int axis) noexcept
{
    return axis == 0 ? Vec3{1.0f, 0.0f, 0.0f} : axis == 1 ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
}

/// The world axis a handle works along or around; -1 for planes and the centre.
int HandleAxis(GizmoHandle handle) noexcept
{
    switch (handle)
    {
        case GizmoHandle::AxisX: case GizmoHandle::RotationX: return 0;
        case GizmoHandle::AxisY: case GizmoHandle::RotationY: return 1;
        case GizmoHandle::AxisZ: case GizmoHandle::RotationZ: return 2;
        default: return -1;
    }
}

/// The normal of a plane handle.
int PlaneNormalAxis(GizmoHandle handle) noexcept
{
    switch (handle)
    {
        case GizmoHandle::PlaneYZ: return 0;
        case GizmoHandle::PlaneXZ: return 1;
        case GizmoHandle::PlaneXY: return 2;
        default: return -1;
    }
}

Transform ToTransform(const SceneTransformReadModel& value) noexcept
{
    Transform result;
    result.position = {static_cast<float>(value.position[0]), static_cast<float>(value.position[1]),
                       static_cast<float>(value.position[2])};
    result.rotation = {static_cast<float>(value.rotation[0]), static_cast<float>(value.rotation[1]),
                       static_cast<float>(value.rotation[2]), static_cast<float>(value.rotation[3])};
    result.scale = {static_cast<float>(value.scale[0]), static_cast<float>(value.scale[1]),
                    static_cast<float>(value.scale[2])};
    return result;
}

/// Closest point on the line through `origin` along unit `axis` to the ray.
std::optional<Vec3> ClosestOnAxis(const ViewportRay& ray, const Vec3& origin, const Vec3& axis) noexcept
{
    const Vec3 w = origin - ray.origin;
    const float b = axis.Dot(ray.direction);
    const float denominator = 1.0f - b * b;
    if (std::fabs(denominator) < 1.0e-4f) return std::nullopt;
    const float s = (b * ray.direction.Dot(w) - axis.Dot(w)) / denominator;
    return origin + axis * s;
}

std::optional<Vec3> OnPlane(const ViewportRay& ray, const Vec3& origin, const Vec3& normal) noexcept
{
    const auto t = IntersectRayPlane(ray, origin, normal);
    if (!t || *t < 0.0f) return std::nullopt;
    return ray.PointAt(*t);
}

bool ValidStep(double step) noexcept
{
    return step > 0.0 && std::isfinite(step);
}

double Snap(double value, double step) noexcept
{
    return std::round(value / step) * step;
}

std::uint32_t Rgba(std::uint32_t r, std::uint32_t g, std::uint32_t b, std::uint32_t a = 255) noexcept
{
    return r | (g << 8) | (b << 16) | (a << 24);
}

std::uint32_t AxisColor(int axis, bool hot) noexcept
{
    if (hot) return Rgba(255, 214, 64);
    if (axis == 0) return Rgba(232, 72, 72);
    if (axis == 1) return Rgba(112, 204, 80);
    return Rgba(72, 132, 240);
}

// Distances are measured before projection, so points far off the active
// axis cannot attract the drag. Cast first to avoid overflow with large worlds.
double TargetDistanceSq(const Vec3& world, const GizmoSnapTarget& target) noexcept
{
    const double x = double(target.position.x) - world.x;
    const double y = double(target.position.y) - world.y;
    const double z = double(target.position.z) - world.z;
    return x * x + y * y + z * z;
}

const GizmoSnapCandidate* PickCandidate(const Vec3& world,
    std::span<const GizmoSnapCandidate> candidates,
    std::optional<std::uint64_t> previous, float hysteresis) noexcept
{
    const double margin = std::isfinite(hysteresis) ? std::clamp(double(hysteresis), 0.0, 1.0) : 0.0;
    const GizmoSnapCandidate* best = nullptr;
    const GizmoSnapCandidate* held = nullptr;
    double bestSq = 0.0;
    double heldSq = 0.0;
    for (const auto& candidate : candidates)
    {
        const auto& target = candidate.target;
        if (!target.position.IsFinite() || !ValidStep(target.radius)) continue;
        const double distanceSq = TargetDistanceSq(world, target);
        const double radius = target.radius;
        if (previous && *previous == candidate.id && margin > 0.0)
        {
            const double release = radius * (1.0 + margin);
            if (distanceSq <= release * release)
            {
                held = &candidate;
                heldSq = distanceSq;
            }
        }
        if (distanceSq > radius * radius) continue;
        if (!best || distanceSq < bestSq || (distanceSq == bestSq && candidate.id < best->id))
        {
            best = &candidate;
            bestSq = distanceSq;
        }
    }

    // A challenger must improve on the held distance by more than the margin.
    if (held && (!best || best == held ||
        std::sqrt(heldSq) - std::sqrt(bestSq) <= margin * held->target.radius))
        return held;
    return best;
}

std::array<bool, 3> MovableAxes(GizmoHandle handle) noexcept
{
    const int axis = HandleAxis(handle);
    const int normal = PlaneNormalAxis(handle);
    std::array<bool, 3> movable{};
    for (int i = 0; i < 3; ++i)
        movable[i] = i == axis || (normal >= 0 && i != normal);
    return movable;
}

Vec3 ConstrainDelta(Vec3 delta, const std::array<bool, 3>& movable) noexcept
{
    for (int i = 0; i < 3; ++i)
        if (!movable[i]) delta[i] = 0.0f;
    return delta;
}

struct PickedCorner
{
    std::uint32_t index;
    Vec3 position;
};

std::optional<std::array<PickedCorner, 3>> WorldCorners(
    const GizmoVertexSource& source, std::size_t triangleIndex) noexcept
{
    const auto indices = source.indices;
    if (indices.size() % 3 != 0 || triangleIndex >= indices.size() / 3)
        return std::nullopt;
    const auto face = indices.subspan(triangleIndex * 3, 3);
    if (face[0] == face[1] || face[0] == face[2] || face[1] == face[2])
        return std::nullopt;
    std::array<PickedCorner, 3> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const auto index = face[i];
        if (index >= source.positions.size()) return std::nullopt;
        const auto point = source.world.TransformPoint(source.positions[index]);
        if (!point.IsFinite()) return std::nullopt;
        result[i] = {index, point};
    }
    return result;
}

std::optional<Vec3> UnitDirection(double x, double y, double z) noexcept
{
    const double length = std::hypot(x, y, z);
    if (!std::isfinite(length) || length == 0.0) return std::nullopt;
    return Vec3{static_cast<float>(x / length), static_cast<float>(y / length),
                static_cast<float>(z / length)};
}

// A vertical sweep keeps XZ fixed. Clip each moving face to the vertical
// prism of a ground triangle, retaining Y even for a vertical moving face.
struct DropPoint
{
    double x, y, z;
};

struct DropBounds
{
    float minX, maxX, minZ, maxZ;

    void Include(Vec3 p) noexcept
    {
        minX = (std::min)(minX, p.x);
        maxX = (std::max)(maxX, p.x);
        minZ = (std::min)(minZ, p.z);
        maxZ = (std::max)(maxZ, p.z);
    }

    bool Overlaps(const DropBounds& b) const noexcept
    {
        return minX <= b.maxX && b.minX <= maxX && minZ <= b.maxZ && b.minZ <= maxZ;
    }
};

struct DropFace
{
    std::array<Vec3, 3> points;
    DropBounds bounds;
};

std::optional<DropFace> ReadDropFace(const GizmoVertexSource& source, std::size_t face) noexcept
{
    const auto corners = WorldCorners(source, face);
    if (!corners) return std::nullopt;
    const auto a = (*corners)[0].position;
    DropFace result{{a, (*corners)[1].position, (*corners)[2].position}, {a.x, a.x, a.z, a.z}};
    result.bounds.Include(result.points[1]);
    result.bounds.Include(result.points[2]);
    return result;
}

double DropSide(Vec3 a, Vec3 b, DropPoint p) noexcept
{
    return (double(b.x) - a.x) * (p.z - a.z) - (double(b.z) - a.z) * (p.x - a.x);
}

struct DropPolygon
{
    // Clipping a convex triangle by three half spaces adds at most three vertices.
    std::array<DropPoint, 6> points{};
    std::size_t count = 0;

    bool Clip(Vec3 a, Vec3 b, double sign) noexcept
    {
        if (!count) return true;
        DropPolygon next;
        auto previous = points[count - 1];
        double before = sign * DropSide(a, b, previous);
        for (std::size_t i = 0; i < count; ++i)
        {
            const auto p = points[i];
            const double side = sign * DropSide(a, b, p);
            if ((before < 0 && side > 0) || (before > 0 && side < 0))
            {
                if (next.count == next.points.size()) return false;
                const double t = before / (before - side);
                next.points[next.count++] = {std::lerp(previous.x, p.x, t),
                                             std::lerp(previous.y, p.y, t),
                                             std::lerp(previous.z, p.z, t)};
            }
            if (side >= 0)
            {
                if (next.count == next.points.size()) return false;
                next.points[next.count++] = p;
            }
            previous = p;
            before = side;
        }
        *this = next;
        return true;
    }
};

struct DropContact
{
    double distance;
    Vec3 point;
    std::uint32_t groundInstance;
    std::size_t groundTriangle;
};

// The vertical gap is affine on the clipped polygon, so one of its vertices
// is a first contact. This includes edge crossings and small raised platforms
// that a ray at the pivot or each moving vertex would miss.
bool ConsiderDrop(const DropFace& moving, const DropFace& ground, double area,
                  std::uint32_t instance, std::size_t triangle, double limit,
                  std::optional<DropContact>& best) noexcept
{
    DropPolygon poly;
    for (auto v : moving.points) poly.points[poly.count++] = {v.x, v.y, v.z};
    const auto& g = ground.points;
    const double sign = area > 0 ? 1.0 : -1.0;
    for (std::size_t i = 0; i < 3; ++i)
        if (!poly.Clip(g[i], g[(i + 1) % 3], sign)) return false;
    if (!poly.count) return true;

    double low = std::numeric_limits<double>::infinity();
    double high = -low;
    Vec3 contact{};
    for (std::size_t i = 0; i < poly.count; ++i)
    {
        const auto p = poly.points[i];
        const double u = DropSide(g[2], g[0], p) / area;
        const double v = DropSide(g[0], g[1], p) / area;
        const double y = g[0].y + u * (double(g[1].y) - g[0].y) + v * (double(g[2].y) - g[0].y);
        if (!std::isfinite(y) || std::abs(y) > (std::numeric_limits<float>::max)()) return false;
        const double gap = p.y - y;
        high = (std::max)(high, gap);
        if (gap < low)
        {
            low = gap;
            contact = {float(p.x), float(y), float(p.z)};
        }
    }
    if (high < -1.e-6 || low > limit) return true;
    if (low < -1.e-6 && high > 1.e-6) return false;
    if (low < -1.e-6) return true; // touching the underside and moving away
    const double distance = (std::max)(0.0, low);
    if (!best || distance < best->distance ||
        (distance == best->distance && (instance < best->groundInstance ||
         (instance == best->groundInstance && triangle < best->groundTriangle))))
        best = DropContact{distance, contact, instance, triangle};
    return true;
}

using LayoutRoots = std::span<const GizmoSelectionRoot>;

bool ValidateRoots(LayoutRoots roots, std::set<std::uint32_t>& instances)
{
    std::set<std::uint64_t> ids;
    for (const auto& root : roots)
    {
        if (root.meshes.empty() || !ids.insert(root.id).second) return false;
        const auto isFiniteValue = [](double value) { return std::isfinite(value); };
        const auto& local = root.local;
        if (!std::all_of(local.position.begin(), local.position.end(), isFiniteValue) ||
            !std::all_of(local.scale.begin(), local.scale.end(), isFiniteValue) ||
            !std::all_of(local.rotation.begin(), local.rotation.end(), isFiniteValue)) return false;
        for (const auto& mesh : root.meshes)
        {
            if (mesh.indices.empty() || mesh.indices.size() % 3 != 0 ||
                !instances.insert(mesh.instance).second) return false;
        }
    }
    return !roots.empty();
}

struct AxisBounds
{
    std::size_t input;
    double low, high;

    double Center() const noexcept { return (low + high) * 0.5; }
    double Width() const noexcept { return high - low; }
    double Anchor(GizmoAlignment alignment) const noexcept
    {
        if (alignment == GizmoAlignment::Minimum) return low;
        if (alignment == GizmoAlignment::Maximum) return high;
        return Center();
    }
};

std::optional<std::vector<AxisBounds>> SelectionBounds(LayoutRoots roots, int axis)
{
    std::set<std::uint32_t> instances;
    if (axis < 0 || axis >= 3 || !ValidateRoots(roots, instances)) return std::nullopt;
    std::vector<AxisBounds> result;
    result.reserve(roots.size());
    for (const auto& root : roots)
    {
        const double inf = std::numeric_limits<double>::infinity();
        AxisBounds bounds{result.size(), inf, -inf};
        for (const auto& mesh : root.meshes)
        {
            for (std::size_t i = 0; i < mesh.indices.size() / 3; ++i)
            {
                const auto corners = WorldCorners(mesh, i);
                if (!corners) return std::nullopt;
                for (const auto& corner : *corners)
                {
                    const double value = corner.position[axis];
                    bounds.low = (std::min)(bounds.low, value);
                    bounds.high = (std::max)(bounds.high, value);
                }
            }
        }
        result.push_back(bounds);
    }
    return result;
}

// Convert a world displacement, never a world position. Preserve the original
// local translation precision and discard the whole preview on any failure.
std::optional<GizmoSelectionEdits> AxisEdits(
    LayoutRoots roots, int axis, std::span<const double> shifts)
{
    GizmoSelectionEdits edits;
    edits.reserve(roots.size());
    for (std::size_t i = 0; i < roots.size(); ++i)
    {
        const auto& root = roots[i];
        const auto inverse = root.parentWorld.TryInverse();
        if (!inverse || !std::isfinite(shifts[i]) ||
            std::abs(shifts[i]) > (std::numeric_limits<float>::max)()) return std::nullopt;
        Vec3 world{};
        world[axis] = static_cast<float>(shifts[i]);
        const auto delta = inverse->TransformVector(world);
        if (!delta.IsFinite()) return std::nullopt;
        auto local = root.local;
        for (int j = 0; j < 3; ++j)
        {
            local.position[j] += delta[j];
            if (!std::isfinite(local.position[j])) return std::nullopt;
        }
        edits.push_back({root.id, local});
    }
    return edits;
}
}

std::optional<GizmoSelectionEdits> AlignSelection(
    std::span<const GizmoSelectionRoot> roots, GizmoLayoutAxis axis,
    GizmoAlignment alignment, std::uint64_t referenceId)
{
    if (roots.size() < 2 || alignment > GizmoAlignment::Maximum) return std::nullopt;
    const int component = static_cast<int>(axis);
    const auto bounds = SelectionBounds(roots, component);
    if (!bounds) return std::nullopt;
    const auto ref = std::find_if(bounds->begin(), bounds->end(),
        [&](const AxisBounds& item) { return roots[item.input].id == referenceId; });
    if (ref == bounds->end()) return std::nullopt;
    const double target = ref->Anchor(alignment);
    std::vector<double> shifts(roots.size());
    for (const auto& item : *bounds) shifts[item.input] = target - item.Anchor(alignment);
    return AxisEdits(roots, component, shifts);
}

std::optional<GizmoSelectionEdits> DistributeSelection(
    std::span<const GizmoSelectionRoot> roots, GizmoLayoutAxis axis, GizmoDistribution mode)
{
    if (roots.size() < 3 || mode > GizmoDistribution::EqualGaps) return std::nullopt;
    const int component = static_cast<int>(axis);
    auto bounds = SelectionBounds(roots, component);
    if (!bounds) return std::nullopt;
    std::sort(bounds->begin(), bounds->end(), [&](const AxisBounds& a, const AxisBounds& b)
    {
        if (a.Center() != b.Center()) return a.Center() < b.Center();
        return roots[a.input].id < roots[b.input].id;
    });
    const auto& first = bounds->front();
    const auto& last = bounds->back();
    const bool gaps = mode == GizmoDistribution::EqualGaps;
    double available = last.Center() - first.Center();
    if (gaps)
    {
        available = last.low - first.high;
        for (std::size_t i = 1; i + 1 < bounds->size(); ++i)
            available -= (*bounds)[i].Width();
        if (available < 0.0) return std::nullopt;
    }
    const double step = available / static_cast<double>(roots.size() - 1);
    double cursor = gaps ? first.high : first.Center();
    std::vector<double> shifts(roots.size(), 0.0);
    for (std::size_t i = 1; i + 1 < bounds->size(); ++i)
    {
        const auto& item = (*bounds)[i];
        cursor += step;
        shifts[item.input] = cursor - (gaps ? item.low : item.Center());
        if (gaps) cursor += item.Width();
    }
    return AxisEdits(roots, component, shifts);
}

std::optional<GizmoGroupPlacement> DropSelectionToGround(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> ground,
    float maxDistance)
{
    std::set<std::uint32_t> instances;
    if (!std::isfinite(maxDistance) || maxDistance < 0.f || ground.empty() ||
        !ValidateRoots(roots, instances)) return std::nullopt;

    std::vector<DropFace> faces;
    std::size_t total = 0;
    for (const auto& root : roots)
    {
        for (const auto& mesh : root.meshes)
        {
            const auto count = mesh.indices.size() / 3;
            if (count > faces.max_size() - total) return std::nullopt;
            total += count;
        }
    }
    faces.reserve(total);
    for (const auto& root : roots)
    {
        for (const auto& mesh : root.meshes)
        {
            for (std::size_t i = 0; i < mesh.indices.size() / 3; ++i)
            {
                const auto face = ReadDropFace(mesh, i);
                if (!face) return std::nullopt;
                faces.push_back(*face);
            }
        }
    }
    auto footprint = faces.front().bounds;
    for (const auto& face : faces)
        for (auto p : face.points) footprint.Include(p);

    std::optional<DropContact> best;
    for (const auto& source : ground)
    {
        if (instances.contains(source.instance)) continue;
        if (source.indices.size() % 3 != 0) return std::nullopt;
        for (std::size_t i = 0; i < source.indices.size() / 3; ++i)
        {
            const auto target = ReadDropFace(source, i);
            if (!target) return std::nullopt;
            if (!footprint.Overlaps(target->bounds)) continue;
            const auto& g = target->points;
            const double area = DropSide(g[0], g[1], {g[2].x, g[2].y, g[2].z});
            if (area == 0.0) continue; // Vertical walls provide no support.
            for (const auto& face : faces)
            {
                if (!face.bounds.Overlaps(target->bounds)) continue;
                if (!ConsiderDrop(face, *target, area, source.instance, i, maxDistance, best))
                    return std::nullopt;
            }
        }
    }
    if (!best) return std::nullopt;

    const std::vector<double> shifts(roots.size(), -best->distance);
    auto edits = AxisEdits(roots, 1, shifts);
    if (!edits) return std::nullopt;
    return GizmoGroupPlacement{std::move(*edits), best->distance, best->point,
                               best->groundInstance, best->groundTriangle};
}

std::optional<GizmoGroundPlacement> DropToGround(
    const SceneTransformReadModel& local, const SagaEngine::Math::AffineTransform& parentWorld,
    const GizmoVertexSource& moving, std::span<const GizmoVertexSource> ground, float maxDistance)
{
    const GizmoSelectionRoot root{moving.instance, local, parentWorld, {&moving, 1}};
    const auto result = DropSelectionToGround({&root, 1}, ground, maxDistance);
    if (!result) return std::nullopt;
    return GizmoGroundPlacement{result->edits.front().local, result->distance, result->contact,
                                result->groundInstance, result->groundTriangle};
}

std::optional<std::array<GizmoSnapCandidate, 3>> GizmoVertexSource::Candidates(
    const MeshSurfaceHit& hit, float radius) const noexcept
{
    if (!ValidStep(radius)) return std::nullopt;
    const auto corners = WorldCorners(*this, hit.triangleIndex);
    if (!corners) return std::nullopt;
    std::array<GizmoSnapCandidate, 3> result{};
    for (std::size_t i = 0; i < result.size(); ++i)
    {
        const auto& [index, point] = (*corners)[i];
        // Adjacent triangles share a target even if their winding differs.
        result[i] = {(std::uint64_t{instance} << 32) | index, {point, radius}};
    }
    return result;
}

std::optional<GizmoSurface> GizmoVertexSource::SurfaceAt(
    const ViewportRay& ray, const MeshSurfaceHit& hit) const noexcept
{
    if (!std::isfinite(hit.distance) || hit.distance < 0.f ||
        !hit.weights.IsFinite() || !ray.origin.IsFinite() || !ray.direction.IsFinite() ||
        std::fabs(ray.direction.LengthSq() - 1.f) > 1.e-4f) return std::nullopt;
    const auto corners = WorldCorners(*this, hit.triangleIndex);
    if (!corners) return std::nullopt;

    // Transform first so shear, reflection and non-uniform scale affect the
    // actual face. Widen before subtraction and products for large worlds.
    const auto& a = (*corners)[0].position;
    const auto& b = (*corners)[1].position;
    const auto& c = (*corners)[2].position;
    const double ux = double(b.x) - a.x, uy = double(b.y) - a.y, uz = double(b.z) - a.z;
    const double vx = double(c.x) - a.x, vy = double(c.y) - a.y, vz = double(c.z) - a.z;
    const auto n = UnitDirection(uy * vz - uz * vy, uz * vx - ux * vz, ux * vy - uy * vx);
    if (!n) return std::nullopt;
    const float facing = ray.direction.Dot(*n);
    if (!std::isfinite(facing) || std::fabs(facing) < kEpsilon) return std::nullopt;
    const auto point = ray.PointAt(hit.distance);
    if (!point.IsFinite()) return std::nullopt;
    // A stale distance from a previous frame can place the pivot off the face.
    const double error = (double(point.x) - a.x) * n->x + (double(point.y) - a.y) * n->y +
                         (double(point.z) - a.z) * n->z;
    const double scale = 1.0 + hit.distance + std::hypot(ux, uy, uz) + std::hypot(vx, vy, vz) +
                         std::hypot(double(a.x), double(a.y), double(a.z));
    if (std::abs(error) > 32.0 * std::numeric_limits<float>::epsilon() * scale)
        return std::nullopt;
    return GizmoSurface{point, facing > 0.f ? -*n : *n};
}

std::optional<std::array<GizmoSnapCandidate, 3>> GizmoVertexSource::EdgeCandidates(
    const MeshSurfaceHit& hit, float radius, Vec3 pivot, GizmoEdgeMode mode) const noexcept
{
    if (!pivot.IsFinite()) return std::nullopt;
    const auto corners = Candidates(hit, radius);
    if (!corners) return std::nullopt;

    std::array<GizmoSnapCandidate, 3> edges{};
    bool any = false;
    for (std::size_t i = 0; i < edges.size(); ++i)
    {
        const auto& left = (*corners)[i];
        const auto& right = (*corners)[(i + 1) % edges.size()];
        // Canonical order keeps the ID and the arithmetic stable across faces.
        const auto& first = left.id < right.id ? left : right;
        const auto& last = left.id < right.id ? right : left;
        const auto& a = first.target.position;
        const auto& b = last.target.position;
        // Project in world space. Subtract in double before squaring so even
        // opposite finite float endpoints cannot overflow the denominator.
        const double x = double(b.x) - a.x;
        const double y = double(b.y) - a.y;
        const double z = double(b.z) - a.z;
        const double lengthSq = x * x + y * y + z * z;
        if (lengthSq == 0.0) continue;
        double t = 0.5;
        if (mode == GizmoEdgeMode::Nearest)
        {
            const double dot = (double(pivot.x) - a.x) * x + (double(pivot.y) - a.y) * y +
                               (double(pivot.z) - a.z) * z;
            t = std::clamp(dot / lengthSq, 0.0, 1.0);
        }
        const auto mix = [t](float u, float v)
        {
            return static_cast<float>(std::lerp(double(u), double(v), t));
        };
        const Vec3 point{mix(a.x, b.x), mix(a.y, b.y), mix(a.z, b.z)};
        const auto key = (first.id << 32) | static_cast<std::uint32_t>(last.id);
        edges[i] = {key, {point, radius}};
        any = true;
    }
    if (!any) return std::nullopt;
    return edges;
}

std::optional<Vec3> TransformGizmoSnap::SnapTranslation(
    Vec3 start, Vec3 delta, std::array<bool, 3> movable,
    std::span<const GizmoSnapCandidate> candidates, std::optional<std::uint64_t>* activeId) const noexcept
{
    const auto previous = activeId ? *activeId : std::optional<std::uint64_t>{};
    if (activeId) activeId->reset();
    if (!start.IsFinite() || !delta.IsFinite()) return std::nullopt;
    delta = ConstrainDelta(delta, movable);

    Vec3 world = start + delta;
    if (!world.IsFinite()) return std::nullopt;
    if (!enabled) return world;

    const auto* winner = PickCandidate(world, candidates, previous, hysteresis);
    const GizmoSnapTarget* target = nullptr;
    if (winner)
    {
        target = &winner->target;
        if (activeId) *activeId = winner->id;
    }
    else if (translationTarget && translationTarget->position.IsFinite() &&
             ValidStep(translationTarget->radius) &&
             TargetDistanceSq(world, *translationTarget) <=
                 double(translationTarget->radius) * translationTarget->radius)
    {
        target = &*translationTarget;
    }
    if (target)
    {
        Vec3 projected = target->position;
        for (int i = 0; i < 3; ++i)
            if (!movable[i]) projected[i] = start[i];
        return projected;
    }

    if (!ValidStep(translateStep)) return world;
    const bool relative = translationMode == GizmoTranslationSnap::DragIncrement;
    Vec3 base = relative ? start : gridOrigin;
    if (!base.IsFinite()) return std::nullopt;
    for (int i = 0; i < 3; ++i)
    {
        if (!movable[i]) continue;
        const double offset = relative ? double(delta[i]) : double(world[i]) - base[i];
        const double value = base[i] + Snap(offset, translateStep);
        if (!std::isfinite(value) || std::fabs(value) > (std::numeric_limits<float>::max)())
            return std::nullopt;
        world[i] = static_cast<float>(value);
    }
    return world;
}

void TransformGizmo::SetMode(GizmoMode mode) noexcept
{
    if (!IsDragging()) m_mode = mode;
}

GizmoMode TransformGizmo::GetMode() const noexcept { return m_mode; }

GizmoHitConfig TransformGizmo::ConfigFor(const ViewportCamera& camera, const Vec3& origin,
                                         float viewportHeight) noexcept
{
    const float height = std::max(viewportHeight, 1.0f);
    float worldPerPixel = 2.0f * camera.orthoHalfHeight / height;
    if (camera.mode == ProjectionMode::Perspective)
    {
        const float depth = std::max((origin - camera.GetPosition()).Dot(camera.GetForward()),
                                     camera.nearPlane);
        worldPerPixel = 2.0f * depth * std::tan(camera.fovYRadians * 0.5f) / height;
    }
    GizmoHitConfig config;
    config.axisLength = kHandlePixels * worldPerPixel;
    config.planeHalfExtent = 14.0f * worldPerPixel;
    config.axisHitTolerance = 8.0f * worldPerPixel;
    config.planeHitTolerance = 2.0f * worldPerPixel;
    return config;
}

GizmoHandle TransformGizmo::HitTest(const ViewportRay& ray, const Vec3& origin,
                                    const GizmoHitConfig& config) const noexcept
{
    std::optional<GizmoHandleHit> hit;
    switch (m_mode)
    {
        case GizmoMode::Rotate: hit = HitTestRotateGizmo(ray, origin, config); break;
        case GizmoMode::Scale: hit = HitTestScaleGizmo(ray, origin, config); break;
        case GizmoMode::Translate:
        case GizmoMode::Universal: hit = HitTestTranslateGizmo(ray, origin, config); break;
    }
    return hit ? hit->handle : GizmoHandle::None;
}

std::optional<Vec3> TransformGizmo::DragPoint(const ViewportRay& ray) const noexcept
{
    const Vec3 origin = m_startWorld.position;
    if (m_handle == GizmoHandle::ScaleUniform) return OnPlane(ray, origin, m_viewNormal);
    if (const int normal = PlaneNormalAxis(m_handle); normal >= 0)
        return OnPlane(ray, origin, AxisVector(normal));
    const int axis = HandleAxis(m_handle);
    if (axis < 0) return std::nullopt;
    if (m_mode == GizmoMode::Rotate) return OnPlane(ray, origin, AxisVector(axis));
    return ClosestOnAxis(ray, origin, AxisVector(axis));
}

bool TransformGizmo::BeginDrag(const ViewportRay& ray, const SagaEngine::Math::AffineTransform& parentWorld,
                               const SceneTransformReadModel& local,
                               const GizmoHitConfig& config) noexcept
{
    m_edgeInstance.reset();
    m_snapId.reset();
    m_parentWorld = parentWorld;
    m_startLocal = local;
    m_startWorld = parentWorld.CombineWith(ToTransform(local));
    m_handle = HitTest(ray, m_startWorld.position, config);
    if (m_handle == GizmoHandle::None) return false;
    m_viewNormal = -ray.direction;
    const auto grab = DragPoint(ray);
    if (!grab) { m_handle = GizmoHandle::None; return false; }
    m_grab = *grab;
    return true;
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateDrag(
    const ViewportRay& ray, const TransformGizmoSnap& snap) const noexcept
{
    return UpdateDragImpl(ray, snap, {}, nullptr);
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateDrag(
    const ViewportRay& ray, const TransformGizmoSnap& snap,
    std::span<const GizmoSnapCandidate> candidates) noexcept
{
    if (m_edgeInstance)
    {
        m_edgeInstance.reset();
        m_snapId.reset();
    }
    auto id = m_snapId;
    const auto result = UpdateDragImpl(ray, snap, candidates, &id);
    if (result && (m_mode == GizmoMode::Translate || m_mode == GizmoMode::Universal))
        m_snapId = id;
    else
        m_snapId.reset();
    return result;
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateVertexDrag(
    const ViewportRay& ray, const TransformGizmoSnap& snap,
    const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
    float radius) noexcept
{
    if (hit && snap.enabled && IsDragging() &&
        (m_mode == GizmoMode::Translate || m_mode == GizmoMode::Universal))
    {
        if (const auto vertices = source.Candidates(*hit, radius))
            return UpdateDrag(ray, snap, *vertices);
    }
    return UpdateDrag(ray, snap, {});
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateEdgeDrag(
    const ViewportRay& ray, const TransformGizmoSnap& snap,
    const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
    float radius, GizmoEdgeMode mode) noexcept
{
    if (!hit || !snap.enabled || !IsDragging() ||
        (m_mode != GizmoMode::Translate && m_mode != GizmoMode::Universal))
        return UpdateDrag(ray, snap, {});

    // A vertex, another mesh or a different mode must not inherit this latch.
    auto id = m_edgeInstance == source.instance && m_edgeMode == mode
        ? m_snapId : std::optional<std::uint64_t>{};
    m_snapId.reset();
    m_edgeInstance.reset();
    const auto point = DragPoint(ray);
    if (!point) return std::nullopt;
    const auto delta = *point - m_grab;
    const auto pivot = m_startWorld.position + ConstrainDelta(delta, MovableAxes(m_handle));
    const auto edges = source.EdgeCandidates(*hit, radius, pivot, mode);
    if (!edges) return TranslateDrag(delta, snap, {}, nullptr);

    const auto result = TranslateDrag(delta, snap, *edges, &id);
    if (result && id)
    {
        m_snapId = id;
        m_edgeInstance = source.instance;
        m_edgeMode = mode;
    }
    return result;
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateSurfaceDrag(
    const ViewportRay& ray, const TransformGizmoSnap& snap,
    const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
    GizmoSurfaceOptions options) noexcept
{
    m_snapId.reset();
    m_edgeInstance.reset();
    if (!snap.enabled || !hit || !IsDragging() ||
        (m_mode != GizmoMode::Translate && m_mode != GizmoMode::Universal))
        return UpdateDrag(ray, snap, {});

    const auto surface = source.SurfaceAt(ray, *hit);
    if (!surface) return UpdateDrag(ray, snap, {});
    if (!std::isfinite(options.offset)) return std::nullopt;
    const auto point = surface->point + surface->normal * options.offset;
    return LocalPreview(point, options.alignUp ? &surface->normal : nullptr);
}

std::optional<SceneTransformReadModel> TransformGizmo::UpdateDragImpl(
    const ViewportRay& ray, const TransformGizmoSnap& snap,
    std::span<const GizmoSnapCandidate> candidates, std::optional<std::uint64_t>* activeId) const noexcept
{
    if (!IsDragging()) return std::nullopt;
    const auto point = DragPoint(ray);
    if (!point) return std::nullopt;
    const Vec3 origin = m_startWorld.position;
    auto result = m_startLocal;

    if (m_mode == GizmoMode::Rotate)
    {
        const int axis = HandleAxis(m_handle);
        const Vec3 from = m_grab - origin;
        const Vec3 to = *point - origin;
        if (from.LengthSq() < kEpsilon || to.LengthSq() < kEpsilon) return std::nullopt;
        const Vec3 normal = AxisVector(axis);
        float angle = from.SignedAngle(to, normal);
        if (snap.enabled && ValidStep(snap.rotateDegrees))
        {
            const double degrees = Snap(SagaEngine::Math::RadiansToDegrees(angle), snap.rotateDegrees);
            angle = SagaEngine::Math::DegreesToRadians(static_cast<float>(degrees));
        }
        const auto turn = Quat::FromAxisAngle(normal, angle);
        const auto world = (turn * m_startWorld.rotation).Normalized();
        const auto local = (m_parentWorld.rotation.Conjugate() * world).Normalized();
        result.rotation = {local.x, local.y, local.z, local.w};
        return result;
    }

    if (m_mode == GizmoMode::Scale)
    {
        double ratio = 1.0;
        if (m_handle == GizmoHandle::ScaleUniform)
        {
            const float before = (m_grab - origin).Length();
            if (before < kEpsilon) return std::nullopt;
            ratio = (*point - origin).Length() / before;
        }
        else
        {
            const Vec3 axis = AxisVector(HandleAxis(m_handle));
            const float before = (m_grab - origin).Dot(axis);
            if (std::fabs(before) < kEpsilon) return std::nullopt;
            ratio = (*point - origin).Dot(axis) / before;
        }
        for (int index = 0; index < 3; ++index)
        {
            if (m_handle != GizmoHandle::ScaleUniform && index != HandleAxis(m_handle)) continue;
            const double raw = m_startLocal.scale[index] * ratio;
            double value = snap.enabled && ValidStep(snap.scaleStep) ? Snap(raw, snap.scaleStep) : raw;
            if (!std::isfinite(value)) return std::nullopt;
            if (std::fabs(value) < 0.001) value = std::copysign(0.001, raw);
            result.scale[index] = value;
        }
        return result;
    }

    return TranslateDrag(*point - m_grab, snap, candidates, activeId);
}

std::optional<SceneTransformReadModel> TransformGizmo::TranslateDrag(
    Vec3 delta, const TransformGizmoSnap& snap, std::span<const GizmoSnapCandidate> candidates,
    std::optional<std::uint64_t>* activeId) const noexcept
{
    const auto world = snap.SnapTranslation(m_startWorld.position, delta, MovableAxes(m_handle),
                                            candidates, activeId);
    if (!world) return std::nullopt;
    return LocalPreview(*world, nullptr);
}

std::optional<SceneTransformReadModel> TransformGizmo::LocalPreview(
    Vec3 worldPoint, const Vec3* worldUp) const noexcept
{
    if (!worldPoint.IsFinite()) return std::nullopt;
    const auto inverse = m_parentWorld.TryInverse();
    if (!inverse) return {};
    const auto local = inverse->TransformVector(worldPoint - m_parentWorld.position);
    if (!local.IsFinite()) return {};
    auto result = m_startLocal;
    if (worldUp)
    {
        // The object's up axis is a direction, not a surface normal. Undo
        // the full parent linear transform before rotating in parent space.
        const auto desired = inverse->TransformVector(*worldUp);
        const auto up = UnitDirection(desired.x, desired.y, desired.z);
        const auto start = ToTransform(m_startLocal);
        if (!up || !std::isfinite(start.scale.y) || start.scale.y == 0.f) return std::nullopt;
        Transform basis;
        basis.rotation = start.rotation.Normalized();
        const auto from = basis.TransformPoint({0.f, start.scale.y < 0.f ? -1.f : 1.f, 0.f});
        const auto turn = Quat::FromToRotation(from, *up);
        const auto q = (turn * basis.rotation).Normalized();
        if (!std::isfinite(q.x) || !std::isfinite(q.y) ||
            !std::isfinite(q.z) || !std::isfinite(q.w)) return std::nullopt;
        result.rotation = {q.x, q.y, q.z, q.w};
    }
    result.position = {local.x, local.y, local.z};
    return result;
}

void TransformGizmo::EndDrag() noexcept
{
    m_edgeInstance.reset();
    m_snapId.reset();
    m_handle = GizmoHandle::None;
}
bool TransformGizmo::IsDragging() const noexcept { return m_handle != GizmoHandle::None; }
GizmoHandle TransformGizmo::ActiveHandle() const noexcept { return m_handle; }

std::vector<TransformGizmoLine> TransformGizmo::Draw(const ViewportCamera& camera, const Vec3& origin,
                                                     const GizmoHitConfig& config, float width,
                                                     float height, GizmoHandle highlighted) const
{
    std::vector<TransformGizmoLine> lines;
    const auto project = [&](const Vec3& point) { return WorldToScreen(camera, point, width, height); };
    const auto line = [&](const Vec3& a, const Vec3& b, std::uint32_t color, float thickness)
    {
        const auto from = project(a);
        const auto to = project(b);
        if (from && to) lines.push_back({*from, *to, color, thickness});
    };
    const auto box = [&](const Vec3& centre, float half, std::uint32_t color)
    {
        const auto at = project(centre);
        if (!at) return;
        const float x = (*at)[0];
        const float y = (*at)[1];
        lines.push_back({{x - half, y - half}, {x + half, y - half}, color, 2.0f});
        lines.push_back({{x + half, y - half}, {x + half, y + half}, color, 2.0f});
        lines.push_back({{x + half, y + half}, {x - half, y + half}, color, 2.0f});
        lines.push_back({{x - half, y + half}, {x - half, y - half}, color, 2.0f});
    };
    const float length = config.axisLength;

    if (m_mode == GizmoMode::Rotate)
    {
        constexpr int kSegments = 64;
        for (int axis = 0; axis < 3; ++axis)
        {
            const Vec3 u = AxisVector((axis + 1) % 3);
            const Vec3 v = AxisVector((axis + 2) % 3);
            const bool hot = HandleAxis(highlighted) == axis;
            for (int segment = 0; segment < kSegments; ++segment)
            {
                const float a0 = SagaEngine::Math::kTwoPi * segment / kSegments;
                const float a1 = SagaEngine::Math::kTwoPi * (segment + 1) / kSegments;
                line(origin + (u * std::cos(a0) + v * std::sin(a0)) * length,
                     origin + (u * std::cos(a1) + v * std::sin(a1)) * length,
                     AxisColor(axis, hot), hot ? 3.0f : 2.0f);
            }
        }
        return lines;
    }

    for (int axis = 0; axis < 3; ++axis)
    {
        const bool hot = HandleAxis(highlighted) == axis;
        const auto color = AxisColor(axis, hot);
        const Vec3 tip = origin + AxisVector(axis) * length;
        line(origin, tip, color, hot ? 3.5f : 2.5f);
        if (m_mode == GizmoMode::Scale) { box(tip, 5.0f, color); continue; }
        // Arrow head: two short strokes back from the tip.
        const auto from = project(origin);
        const auto to = project(tip);
        if (!from || !to) continue;
        const float dx = (*to)[0] - (*from)[0];
        const float dy = (*to)[1] - (*from)[1];
        const float span = std::sqrt(dx * dx + dy * dy);
        if (span < 1.0f) continue;
        const float ux = dx / span;
        const float uy = dy / span;
        for (const float side : {1.0f, -1.0f})
            lines.push_back({*to, {(*to)[0] - ux * 12.0f + uy * 6.0f * side,
                                   (*to)[1] - uy * 12.0f - ux * 6.0f * side}, color, hot ? 3.5f : 2.5f});
    }

    if (m_mode == GizmoMode::Scale)
    {
        box(origin, 6.0f, highlighted == GizmoHandle::ScaleUniform ? AxisColor(0, true) : Rgba(235, 235, 235));
        return lines;
    }

    const float extent = config.planeHalfExtent * 2.0f;
    const GizmoHandle planes[] = {GizmoHandle::PlaneYZ, GizmoHandle::PlaneXZ, GizmoHandle::PlaneXY};
    for (int normal = 0; normal < 3; ++normal)
    {
        const Vec3 u = AxisVector((normal + 1) % 3) * extent;
        const Vec3 v = AxisVector((normal + 2) % 3) * extent;
        const auto color = AxisColor(normal, highlighted == planes[normal]);
        line(origin + u, origin + u + v, color, 2.0f);
        line(origin + u + v, origin + v, color, 2.0f);
    }
    return lines;
}

} // namespace SagaEditor
