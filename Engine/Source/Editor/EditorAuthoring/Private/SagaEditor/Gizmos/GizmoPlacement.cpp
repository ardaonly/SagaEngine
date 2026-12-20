// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEngine/Math/ConvexQuery.h"
#include "GizmoGeometry.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <utility>

namespace SagaEditor
{
namespace
{
using SagaEngine::Math::Vec3;
using GizmoDetail::WorldCorners;

// A vertical sweep keeps XZ fixed. Clip each moving face to the vertical
// prism of a ground triangle, retaining Y even for a vertical moving face.
struct DropPoint
{
    double x, y, z;
};

struct DropBounds
{
    float minX, maxX, minZ, maxZ, minY, maxY;

    void Include(Vec3 p) noexcept
    {
        minX = (std::min)(minX, p.x);
        maxX = (std::max)(maxX, p.x);
        minY = (std::min)(minY, p.y);
        maxY = (std::max)(maxY, p.y);
        minZ = (std::min)(minZ, p.z);
        maxZ = (std::max)(maxZ, p.z);
    }

    // The interval covers the entire downward sweep, including initial
    // crossings. A stationary query uses zero travel and no contact slop.
    bool CanReach(const DropBounds& b, double travel, double slop) const noexcept
    {
        return minX <= b.maxX && b.minX <= maxX && minZ <= b.maxZ && b.minZ <= maxZ &&
               double(maxY) + slop >= b.minY && double(minY) - b.maxY <= travel + slop;
    }
};

// A local AABB remains conservative under the full affine transform, including
// mirrored and sheared instances. Transform eight corners once per candidate.
// Without a usable bound, keep the regular per-triangle validation path.
bool OutsideSweep(const DropBounds& footprint, const GizmoVertexSource& source,
                  double travel, double slop) noexcept
{
    if (!source.localBounds || source.indices.size() <= 9) return false;
    const auto& box = *source.localBounds;
    const Vec3 a = source.world.TransformPoint(box.min);
    if (!a.IsFinite()) return false;
    DropBounds bounds{a.x, a.x, a.z, a.z, a.y, a.y};
    for (int mask = 1; mask < 8; ++mask)
    {
        const auto point = source.world.TransformPoint({
            (mask & 1) ? box.max.x : box.min.x,
            (mask & 2) ? box.max.y : box.min.y,
            (mask & 4) ? box.max.z : box.min.z});
        if (!point.IsFinite()) return false;
        bounds.Include(point);
    }
    return !footprint.CanReach(bounds, travel, slop);
}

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
    DropFace result{{a, (*corners)[1].position, (*corners)[2].position}, {a.x, a.x, a.z, a.z, a.y, a.y}};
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

constexpr double kDropSlop = 1.e-6;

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
    if (high < -kDropSlop || low > limit) return true;
    if (low < -kDropSlop && high > kDropSlop) return false;
    if (low < -kDropSlop) return true; // touching the underside and moving away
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
} // namespace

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

namespace
{
// A visitor returns true to stop at a confirmed contact, false to continue,
// or nullopt when the query cannot establish a safe answer.
template<class Visitor>
std::optional<bool> VisitPlacementPairs(LayoutRoots roots, std::span<const GizmoVertexSource> others,
                                        double travel, bool drop, Visitor visit)
{
    const double slop = drop ? kDropSlop : 0.0;
    std::set<std::uint32_t> instances;
    if (!ValidateRoots(roots, instances)) return std::nullopt;
    if (others.empty()) return false;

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

    // For large batches, reject whole ranges before the XZ bounds test.
    // prefixMax[i] covers every face through i, including long, thin faces.
    // Small jobs keep the linear path without a sort or auxiliary storage.
    const bool useX = double(footprint.maxX) - footprint.minX >=
                      double(footprint.maxZ) - footprint.minZ;
    const auto lower = [useX](const DropBounds& b) { return useX ? b.minX : b.minZ; };
    const auto upper = [useX](const DropBounds& b) { return useX ? b.maxX : b.maxZ; };
    std::vector<float> prefixMax;
    if (faces.size() >= 64)
    {
        std::size_t queries = 0;
        for (const auto& source : others)
        {
            if (instances.contains(source.instance)) continue;
            queries += source.indices.size() / 3;
            if (queries >= 16) break;
        }
        if (queries >= 16)
        {
            std::stable_sort(faces.begin(), faces.end(), [&](const DropFace& a, const DropFace& b)
            {
                return lower(a.bounds) < lower(b.bounds);
            });
            prefixMax.reserve(faces.size());
            float highest = upper(faces.front().bounds);
            for (const auto& face : faces)
            {
                highest = (std::max)(highest, upper(face.bounds));
                prefixMax.push_back(highest);
            }
        }
    }

    for (const auto& source : others)
    {
        if (instances.contains(source.instance)) continue;
        if (source.indices.empty() || source.indices.size() % 3 != 0) return std::nullopt;
        if (OutsideSweep(footprint, source, travel, slop)) continue;
        for (std::size_t i = 0; i < source.indices.size() / 3; ++i)
        {
            const auto target = ReadDropFace(source, i);
            if (!target) return std::nullopt;
            if (!footprint.CanReach(target->bounds, travel, slop)) continue;
            const auto& g = target->points;
            const double area = drop ? DropSide(g[0], g[1], {g[2].x, g[2].y, g[2].z}) : 0.0;
            if (drop && area == 0.0) continue; // Only skip vertical walls when seeking support.
            const auto start = std::lower_bound(prefixMax.begin(), prefixMax.end(), lower(target->bounds));
            const auto first = static_cast<std::size_t>(start - prefixMax.begin());
            for (std::size_t j = first; j < faces.size(); ++j)
            {
                const auto& face = faces[j];
                if (!prefixMax.empty() && lower(face.bounds) > upper(target->bounds)) break;
                if (!face.bounds.CanReach(target->bounds, travel, slop)) continue;
                const auto stop = visit(face, *target, area, source.instance, i);
                if (!stop || *stop) return stop;
            }
        }
    }
    return false;
}
} // namespace

std::optional<bool> SelectionTouchesMeshes(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> others)
{
    using SagaEngine::Math::ConvexHull3;
    return VisitPlacementPairs(roots, others, 0.0, false,
        [](const DropFace& a, const DropFace& b, double, std::uint32_t, std::size_t)
        {
            // One convex query per candidate triangle pair preserves holes.
            return SagaEngine::Math::IntersectsConvex(ConvexHull3{a.points}, ConvexHull3{b.points});
        });
}

std::optional<GizmoGroupPlacement> DropSelectionToGround(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> ground,
    float maxDistance)
{
    if (!std::isfinite(maxDistance) || maxDistance < 0.f || ground.empty()) return std::nullopt;
    std::optional<DropContact> best;
    const auto result = VisitPlacementPairs(roots, ground, maxDistance, true,
        [&](const DropFace& face, const DropFace& target, double area,
            std::uint32_t instance, std::size_t triangle) -> std::optional<bool>
        {
            if (!ConsiderDrop(face, target, area, instance, triangle, maxDistance, best))
                return std::nullopt;
            // Even after finding support, a later crossing must cancel the whole edit.
            return false;
        });
    if (!result || !best) return std::nullopt;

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
} // namespace SagaEditor
