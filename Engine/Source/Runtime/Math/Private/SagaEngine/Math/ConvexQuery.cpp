// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/ConvexQuery.h"
#include "VectorProducts.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace SagaEngine::Math
{
std::optional<Aabb3> ConvexHull3::Bounds() const noexcept
{
    if (vertices.empty()) return {};
    Aabb3 box{vertices.front(), vertices.front()};
    for (Vec3 p : vertices)
    {
        if (!p.IsFinite()) return {};
        box.min = Min(box.min, p);
        box.max = Max(box.max, p);
    }
    return box;
}

namespace
{
using D = Detail::WideVector;
using Detail::DotWide;
using Detail::CrossWide;

D Wide(Vec3 p) noexcept { return {p.x, p.y, p.z}; }
Vec3 Narrow(D p) noexcept { return {float(p.x), float(p.y), float(p.z)}; }
D operator+(D a, D b) noexcept { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
D operator-(D a, D b) noexcept { return Detail::DifferenceWide(a, b); }
D operator*(D p, double s) noexcept { return {p.x * s, p.y * s, p.z * s}; }
double Length(D v) noexcept { return std::sqrt(DotWide(v, v)); }

// A sphere is a point plus a radius, a capsule a segment plus a radius.
// Offset the final witnesses analytically instead of tessellating rounded surfaces.
struct Core
{
    const Obb3* box = nullptr;
    std::span<const Vec3> hull;
    D start{}, end{};
    double radius = 0, extent = 0;

    bool Init(const ConvexShape3& shape) noexcept
    {
        if (const auto* h = std::get_if<ConvexHull3>(&shape))
        {
            const auto bounds = h->Bounds();
            if (!bounds) return false;
            hull = h->vertices;
            start = Wide(bounds->min);
            end = Wide(bounds->max);
        }
        else if (const auto* obb = std::get_if<Obb3>(&shape))
        {
            box = obb;
            if (!box->IsValid()) return false;
            start = end = Wide(box->centre);
            extent = 2 * Length(Wide(box->halfExtents));
            return true;
        }
        else if (const auto* s = std::get_if<Sphere3>(&shape))
        {
            if (!s->centre.IsFinite() || !(s->radius > 0) || !std::isfinite(s->radius)) return false;
            start = end = Wide(s->centre);
            radius = s->radius;
        }
        else
        {
            const auto& c = std::get<Capsule3>(shape);
            if (!c.spine.start.IsFinite() || !c.spine.end.IsFinite() ||
                !(c.radius > 0) || !std::isfinite(c.radius)) return false;
            start = Wide(c.spine.start);
            end = Wide(c.spine.end);
            radius = c.radius;
        }
        extent = Length(end - start);
        return true;
    }

    D Support(D direction) const noexcept
    {
        if (box)
        {
            D p = start;
            for (int i = 0; i < 3; ++i)
            {
                const D axis = Wide(box->axes[i]);
                const double half = box->halfExtents[i];
                p = p + axis * (DotWide(direction, axis) < 0 ? -half : half);
            }
            return p;
        }
        if (hull.empty()) return DotWide(end - start, direction) > 0 ? end : start;
        D best = Wide(hull.front());
        for (Vec3 p : hull.subspan(1))
            if (DotWide(Wide(p) - best, direction) > 0) best = Wide(p);
        return best;
    }
};

// Preserve the original support pair for barycentric contact reconstruction.
struct Vertex { D a, b, diff; };

struct Pair
{
    Core a, b;
    double epsilon;
    D offsetA{}, offsetB{};

    bool Init(const ConvexShape3& first, const ConvexShape3& second) noexcept
    {
        if (!a.Init(first) || !b.Init(second)) return false;
        // Translation and the initial gap must not inflate the contact tolerance.
        epsilon = 1.e-10 * std::max({a.extent, b.extent, a.radius + b.radius});
        return true;
    }

    Vertex Support(D direction) const noexcept
    {
        const D pa = a.Support(direction), pb = b.Support(direction * -1);
        // Translate support points without moving or copying the hull vertices.
        return {pa + offsetA, pb + offsetB, (pa - pb) + (offsetA - offsetB)};
    }

    ConvexContact Result(D pa, D pb, D normal, double distance) const noexcept
    {
        distance -= a.radius + b.radius;
        const auto pointA = Narrow(pa + normal * a.radius);
        const auto pointB = Narrow(pb - normal * b.radius);
        if (!pointA.IsFinite() || !pointB.IsFinite()) return {ConvexStatus::NoConvergence};
        if (std::abs(distance) <= epsilon) distance = 0;
        const auto status = distance > 0 ? ConvexStatus::Separated :
                            distance < 0 ? ConvexStatus::Penetrating : ConvexStatus::Touching;
        return {status, distance, Narrow(normal), pointA, pointB};
    }
};

// Closest point to the origin on a vertex, edge or triangle. Both algorithms
// use the same feature calculation and interpolate the same support pairs.
struct Feature
{
    double squared = std::numeric_limits<double>::infinity();
    D point{};
    int count = 0;
    int ids[3]{};
    double weights[3]{};

    void Consider(D p, int i, int j = -1, int k = -1, double v = 0, double w = 0) noexcept
    {
        const double d = DotWide(p, p);
        const int size = 1 + (j >= 0) + (k >= 0);
        // An interior projection can tie its edge after rounding. Prefer the
        // higher-dimensional feature so GJK does not re-add the same vertex.
        constexpr double slack = 8 * std::numeric_limits<double>::epsilon();
        if (d < squared || (size > count && d <= squared * (1 + slack)))
            *this = {d, p, size, {i, j, k}, {1 - v - w, v, w}};
    }

    void Edge(const Vertex* points, int i, int j) noexcept
    {
        const D a = points[i].diff, axis = points[j].diff - a;
        const double denom = DotWide(axis, axis);
        if (denom == 0) return;
        const double t = -DotWide(a, axis) / denom;
        if (t > 0 && t < 1) Consider(a + axis * t, i, j, -1, t);
    }

    void Triangle(const Vertex* points, int i, int j, int k) noexcept
    {
        const D a = points[i].diff, ab = points[j].diff - a, ac = points[k].diff - a;
        const D n = CrossWide(ab, ac);
        const double denom = DotWide(n, n);
        if (denom == 0) return;
        const double v = DotWide(CrossWide(ac, a), n) / denom;
        const double w = DotWide(CrossWide(a, ab), n) / denom;
        if (v > 0 && w > 0 && v + w < 1)
            Consider(n * (DotWide(a, n) / denom), i, j, k, v, w);
    }

    ConvexContact Contact(const Pair& pair, const Vertex* points, D normal, double distance) const noexcept
    {
        D a{}, b{};
        for (int i = 0; i < count; ++i)
        {
            a = a + points[ids[i]].a * weights[i];
            b = b + points[ids[i]].b * weights[i];
        }
        return pair.Result(a, b, normal, distance);
    }
};

struct Simplex
{
    Vertex points[4];
    int count = 0;

    bool EnclosesOrigin() const noexcept
    {
        if (count != 4) return false;
        for (int i = 0; i < 4; ++i)
        {
            const D a = points[(i + 1) % 4].diff;
            const D n = CrossWide(points[(i + 2) % 4].diff - a, points[(i + 3) % 4].diff - a);
            const double side = DotWide(n, points[i].diff - a);
            if (side == 0 || (side > 0 ? DotWide(n, a) > 0 : DotWide(n, a) < 0)) return false;
        }
        return true;
    }

    Feature Closest() const noexcept
    {
        Feature f;
        for (int i = 0; i < count; ++i)
        {
            f.Consider(points[i].diff, i);
            for (int j = i + 1; j < count; ++j)
            {
                f.Edge(points, i, j);
                for (int k = j + 1; k < count; ++k) f.Triangle(points, i, j, k);
            }
        }
        return f;
    }

    void Reduce(const Feature& f) noexcept
    {
        // Closest enumerates indices in increasing order, so this copy is safe in place.
        count = f.count;
        for (int i = 0; i < count; ++i) points[i] = points[f.ids[i]];
    }
};

D Perpendicular(D line) noexcept
{
    const D basis = std::abs(line.x) < std::abs(line.y) ? D{1, 0, 0} : D{0, 1, 0};
    return CrossWide(line, basis);
}

// GJK can reach the origin on a point, edge or triangle. Grow the simplex in
// independent directions before EPA. A flat Minkowski difference has zero
// core penetration along its missing dimension.
std::optional<D> CompleteSeed(const Pair& pair, Simplex& seed) noexcept
{
    while (seed.count < 4)
    {
        const D p = seed.points[0].diff;
        D n{1, 0, 0};
        if (seed.count == 2) n = Perpendicular(seed.points[1].diff - p);
        if (seed.count == 3) n = CrossWide(seed.points[1].diff - p, seed.points[2].diff - p);
        n = n * (1 / Length(n));
        const auto high = pair.Support(n), low = pair.Support(n * -1);
        const double plus = DotWide(high.diff - p, n), minus = DotWide(p - low.diff, n);
        if (std::max(plus, minus) <= pair.epsilon) return n;
        seed.points[seed.count++] = plus >= minus ? high : low;
    }
    return {};
}

struct Face
{
    int a, b, c;
    D normal;
    Feature closest;
};

struct Edge { int from, to; };

ConvexContact Expand(const Pair& pair, const Simplex& seed) noexcept
{
    constexpr int capacity = 96;
    constexpr ConvexContact failed{ConvexStatus::NoConvergence};
    // A triangulated convex polyhedron with V vertices has 2V - 4 faces.
    Vertex points[capacity];
    Face faces[2 * capacity];
    Edge horizon[3 * capacity];
    int count = 4, faceCount = 0;
    D interior{};
    for (int i = 0; i < 4; ++i)
    {
        points[i] = seed.points[i];
        interior = interior + points[i].diff * 0.25;
    }
    const auto addFace = [&](int i, int j, int k) {
        const D a = points[i].diff;
        D n = CrossWide(points[j].diff - a, points[k].diff - a);
        const double length = Length(n);
        if (length == 0 || faceCount == 2 * capacity) return false;
        if (DotWide(n, interior - a) > 0)
        {
            std::swap(j, k);
            n = n * -1;
        }
        Feature f;
        f.Consider(a, i);
        f.Consider(points[j].diff, j);
        f.Consider(points[k].diff, k);
        f.Edge(points, i, j);
        f.Edge(points, j, k);
        f.Edge(points, k, i);
        f.Triangle(points, i, j, k);
        faces[faceCount++] = {i, j, k, n * (1 / length), f};
        return true;
    };
    if (!addFace(0, 1, 2) || !addFace(0, 1, 3) ||
        !addFace(0, 2, 3) || !addFace(1, 2, 3)) return failed;

    while (count < capacity)
    {
        const auto& face = *std::min_element(faces, faces + faceCount, [](const Face& a, const Face& b) {
            return a.closest.squared < b.closest.squared;
        });
        const auto& f = face.closest;
        const double depth = std::sqrt(f.squared);
        const D n = depth > pair.epsilon ? f.point * (1 / depth) : face.normal;
        const Vertex next = pair.Support(n);
        if (DotWide(next.diff, n) - depth <= pair.epsilon)
            return f.Contact(pair, points, n, -depth);

        // Remove visible faces. Opposite directed edges cancel, leaving
        // exactly the boundary to connect to the new support vertex.
        int edges = 0;
        const auto addEdge = [&](int a, int b) {
            for (int i = 0; i < edges; ++i)
                if (horizon[i].from == b && horizon[i].to == a)
                {
                    horizon[i] = horizon[--edges];
                    return true;
                }
            if (edges == 3 * capacity) return false;
            horizon[edges++] = {a, b};
            return true;
        };
        for (int i = faceCount - 1; i >= 0; --i)
        {
            const auto& visible = faces[i];
            if (DotWide(visible.normal, next.diff - points[visible.a].diff) <= pair.epsilon * 0.01)
                continue;
            if (!addEdge(visible.a, visible.b) || !addEdge(visible.b, visible.c) ||
                !addEdge(visible.c, visible.a)) return failed;
            faces[i] = faces[--faceCount];
        }
        if (edges < 3) return failed;
        points[count] = next;
        for (int i = 0; i < edges; ++i)
            if (!addFace(horizon[i].from, horizon[i].to, count)) return failed;
        ++count;
    }
    return failed;
}

ConvexContact Solve(const Pair& pair, bool details, D* separatingAxis = nullptr) noexcept
{
    const double margin = pair.a.radius + pair.b.radius;
    D direction = (pair.b.start - pair.a.start) + (pair.b.end - pair.a.end) +
                  (pair.offsetB - pair.offsetA) * 2;
    if (Length(direction) == 0) direction = {1, 0, 0};
    Simplex simplex{};
    simplex.points[simplex.count++] = pair.Support(direction);
    for (int iteration = 0; iteration < 64; ++iteration)
    {
        if (simplex.EnclosesOrigin())
            return details ? Expand(pair, simplex) : ConvexContact{ConvexStatus::Penetrating};

        const Feature closest = simplex.Closest();
        const double distance = std::sqrt(closest.squared);
        if (!details && distance <= margin + pair.epsilon)
            return {ConvexStatus::Touching};
        if (distance <= pair.epsilon)
        {
            simplex.Reduce(closest);
            if (const auto normal = CompleteSeed(pair, simplex))
                return simplex.Closest().Contact(pair, simplex.points, *normal, 0);
            return Expand(pair, simplex);
        }
        direction = closest.point * (-1 / distance);
        const auto next = pair.Support(direction);
        // The support plane gives a lower bound, the simplex an upper bound.
        const double lower = -DotWide(next.diff, direction);
        if (!details && lower > margin + pair.epsilon)
            return {ConvexStatus::Separated};
        // The two bounds also carry roundoff proportional to the gap.
        // In particular, two point hulls have zero geometric extent.
        const double roundoff = 8 * std::numeric_limits<double>::epsilon() * distance;
        if (distance - lower <= pair.epsilon + roundoff)
        {
            if (separatingAxis) *separatingAxis = direction;
            return closest.Contact(pair, simplex.points, direction, distance);
        }
        simplex.Reduce(closest);
        simplex.points[simplex.count++] = next;
    }
    return {ConvexStatus::NoConvergence};
}
} // namespace

ConvexContact QueryConvex(const ConvexShape3& a, const ConvexShape3& b) noexcept
{
    Pair pair{};
    if (!pair.Init(a, b)) return {};
    return Solve(pair, true);
}

std::optional<bool> IntersectsConvex(const ConvexShape3& a, const ConvexShape3& b) noexcept
{
    Pair pair{};
    if (!pair.Init(a, b)) return {};
    const auto hit = Solve(pair, false);
    if (hit.status == ConvexStatus::InvalidInput || hit.status == ConvexStatus::NoConvergence) return {};
    return hit.Intersects();
}

ConvexSweep SweepConvex(const ConvexShape3& a, Vec3 deltaA,
                        const ConvexShape3& b, Vec3 deltaB) noexcept
{
    Pair pair{};
    if (!deltaA.IsFinite() || !deltaB.IsFinite() || !pair.Init(a, b)) return {};
    const D relative = Wide(deltaA) - Wide(deltaB);
    double t = 0;
    D lastAxis{};
    for (int step = 0; step < 64; ++step)
    {
        pair.offsetA = Wide(deltaA) * t;
        pair.offsetB = Wide(deltaB) * t;
        D axis{};
        const auto contact = Solve(pair, true, &axis);
        if (contact.status == ConvexStatus::NoConvergence)
            return {SweepStatus::NoConvergence, t};
        if (contact.Intersects() || contact.signedDistance <= 2 * pair.epsilon)
        {
            // At a zero-thickness feature the contact normal can be ambiguous.
            // Use the last separating plane when approaching from outside.
            return {t == 0 ? SweepStatus::InitialOverlap : SweepStatus::Hit, t,
                    t == 0 ? contact.normal : Narrow(lastAxis), contact.pointA, contact.pointB};
        }

        // A separating support plane cannot close before gap / closing.
        // Advance by that lower bound, then query again as the nearest feature
        // can change. An upper bound from the closest simplex could skip a thin wall.
        const double closing = DotWide(relative, axis);
        const double gap = -DotWide(pair.Support(axis).diff, axis) - pair.a.radius - pair.b.radius;
        if (closing <= 0 || gap > closing * (1 - t) + pair.epsilon)
            return {SweepStatus::Miss, 1};
        const double next = std::min(1.0, t + gap / closing);
        if (!(next > t)) return {SweepStatus::NoConvergence, t};
        lastAxis = axis;
        t = next;
    }
    return {SweepStatus::NoConvergence, t};
}
} // namespace SagaEngine::Math
