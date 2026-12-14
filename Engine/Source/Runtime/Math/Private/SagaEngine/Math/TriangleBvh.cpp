// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/TriangleBvh.h"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace SagaEngine::Math
{
namespace
{
constexpr std::size_t kLeafSize = 8;

struct Primitive
{
    Vec3 centre;
    std::uint32_t id;
};

Aabb3 Bounds(Triangle3 tri) noexcept
{
    return {Min(Min(tri.a, tri.b), tri.c), Max(Max(tri.a, tri.b), tri.c)};
}

Aabb3 Merge(Aabb3 a, Aabb3 b) noexcept
{
    return {Min(a.min, b.min), Max(a.max, b.max)};
}
} // namespace

Triangle3 TriangleBvh::Triangle(std::uint32_t id) const noexcept
{
    const std::size_t i = std::size_t(id) * 3;
    return {positions_[indices_[i]], positions_[indices_[i + 1]], positions_[indices_[i + 2]]};
}

TriangleBvh::TriangleBvh(std::vector<Vec3> positions, std::vector<std::uint32_t> indices)
    : positions_(std::move(positions)), indices_(std::move(indices))
{
    const std::size_t count = indices_.size() / 3;
    if (count > std::numeric_limits<std::uint32_t>::max())
        throw std::length_error("TriangleBvh exceeds 32-bit triangle capacity");

    // Cache split keys only during construction. Each leaf retains the source IDs.
    std::vector<Primitive> primitives;
    primitives.reserve(count);
    for (std::size_t i = 0; i < count; ++i)
    {
        const auto start = i * 3;
        if (std::max({indices_[start], indices_[start + 1], indices_[start + 2]}) >= positions_.size())
            continue;
        const auto id = static_cast<std::uint32_t>(i);
        const auto tri = Triangle(id);
        if (!tri.a.IsFinite() || !tri.b.IsFinite() || !tri.c.IsFinite()) continue;
        const auto box = Bounds(tri);
        primitives.push_back({box.min * 0.5f + box.max * 0.5f, id});
    }
    if (primitives.empty()) return;

    // Split by leaf count. The tree stays balanced even for identical centres
    // and its final node count is known before the first partition.
    order_.resize(primitives.size());
    nodes_.reserve(2 * ((primitives.size() - 1) / kLeafSize + 1) - 1);
    nodes_.emplace_back();
    const auto build = [&](auto& self, std::size_t node, std::size_t first, std::size_t end) -> Aabb3 {
        const auto size = end - first;
        if (size <= kLeafSize)
        {
            auto bounds = Bounds(Triangle(primitives[first].id));
            for (auto i = first; i < end; ++i)
            {
                order_[i] = primitives[i].id;
                if (i != first) bounds = Merge(bounds, Bounds(Triangle(order_[i])));
            }
            nodes_[node] = {bounds, static_cast<std::uint32_t>(first), static_cast<std::uint32_t>(size)};
            return bounds;
        }

        auto lo = primitives[first].centre, hi = lo;
        for (auto i = first + 1; i < end; ++i)
        {
            lo = Min(lo, primitives[i].centre);
            hi = Max(hi, primitives[i].centre);
        }
        const Vec3 extent = hi - lo;
        const auto axis = extent.x >= extent.y && extent.x >= extent.z ? &Vec3::x :
                          extent.y >= extent.z ? &Vec3::y : &Vec3::z;
        const auto leaves = 1 + (size - 1) / kLeafSize;
        const auto mid = first + (leaves / 2) * kLeafSize;
        const auto begin = primitives.begin();
        std::nth_element(begin + first, begin + mid, begin + end,
            [axis](const Primitive& a, const Primitive& b) {
                const float x = a.centre.*axis, y = b.centre.*axis;
                return x == y ? a.id < b.id : x < y;
            });

        const auto child = nodes_.size();
        nodes_.resize(child + 2);
        const auto left = self(self, child, first, mid);
        const auto right = self(self, child + 1, mid, end);
        const auto bounds = Merge(left, right);
        nodes_[node] = {bounds, static_cast<std::uint32_t>(child), 0};
        return bounds;
    };
    build(build, 0, 0, primitives.size());
}

std::optional<MeshRayHit> TriangleBvh::Intersect(Ray3 ray, float minT, float maxT) const noexcept
{
    return Trace(ray, minT, maxT, nullptr);
}

std::optional<MeshRayHit> TriangleBvh::IntersectTransformed(Ray3 ray,
    const AffineTransform& localToWorld, float minT, float maxT) const noexcept
{
    const auto inverse = localToWorld.TryInverse();
    if (!inverse) return Trace(ray, minT, maxT, &localToWorld);
    // Subtract first to retain precision near distant origins. Keep world ray units.
    const Ray3 local{inverse->TransformVector(ray.origin - localToWorld.position),
                     inverse->TransformVector(ray.direction)};
    // An invertible instance may still have no representable local ray.
    if (!local.origin.IsFinite() || !local.direction.IsFinite() || local.direction == Vec3{})
        return Trace(ray, minT, maxT, &localToWorld);
    return Intersect(local, minT, maxT);
}

std::optional<MeshRayHit> TriangleBvh::Trace(Ray3 ray, float minT, float maxT,
                                             const AffineTransform* singular) const noexcept
{
    if (nodes_.empty() || !(minT <= maxT && maxT >= 0) || !ray.origin.IsFinite() ||
        !ray.direction.IsFinite() || ray.direction == Vec3{}) return {};

    std::optional<MeshRayHit> best;
    const auto test = [&](std::uint32_t id) {
        auto tri = Triangle(id);
        if (singular)
            tri = {singular->TransformPoint(tri.a), singular->TransformPoint(tri.b),
                   singular->TransformPoint(tri.c)};
        const auto hit = IntersectTriangle(ray, tri);
        if (!hit || hit->t < minT || hit->t > maxT) return;
        if (best && hit->t == maxT && id >= best->triangleIndex) return;
        maxT = hit->t;
        best = MeshRayHit{id, hit->t, hit->weights};
    };
    if (singular)
    {
        // A zero scale can leave a visible plane but has no inverse for a local BVH.
        for (const auto id : order_) test(id);
        return best;
    }

    const auto entry = [&](const Node& node) -> std::optional<float> {
        const auto range = IntersectRay(ray, node.bounds, maxT);
        if (!range || range->exit < minT) return {};
        return range->enter;
    };
    if (!entry(nodes_.front())) return {};
    const auto visit = [&](auto& self, const Node& node) -> void {
        if (node.count)
        {
            for (std::uint32_t i = 0; i < node.count; ++i) test(order_[node.first + i]);
            return;
        }

        auto nearIndex = node.first, farIndex = node.first + 1;
        auto nearT = entry(nodes_[nearIndex]), farT = entry(nodes_[farIndex]);
        if (!nearT || (farT && *farT < *nearT))
        {
            std::swap(nearIndex, farIndex);
            std::swap(nearT, farT);
        }
        if (nearT) self(self, nodes_[nearIndex]);
        // Keep equality so a lower source ID at the same depth can still win.
        if (farT && *farT <= maxT) self(self, nodes_[farIndex]);
    };
    visit(visit, nodes_.front());
    return best;
}
} // namespace SagaEngine::Math
