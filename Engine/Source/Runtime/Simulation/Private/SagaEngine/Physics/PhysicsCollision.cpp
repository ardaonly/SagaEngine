// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsCollision.cpp
/// @brief Narrowphase contacts, bounds and ray tests for sphere, capsule
///        and oriented box.

#include "PhysicsCollision.h"
#include "SagaEngine/Math/ClosestPoints.h"

#include <algorithm>
#include <cmath>
#include <optional>

namespace SagaEngine::Physics::Detail
{

using Math::Vec3;

namespace
{

constexpr float kEpsilon = 1.0e-6f;

[[nodiscard]] float Dot(const Vec3& a, const Vec3& b) noexcept { return a.Dot(b); }

[[nodiscard]] Vec3 SafeNormal(const Vec3& v, const Vec3& fallback) noexcept
{
    const float lenSq = v.LengthSq();
    return lenSq > kEpsilon * kEpsilon ? v * (1.0f / std::sqrt(lenSq)) : fallback;
}

/// Sphere-swept segment: a sphere (p0 == p1) or a capsule.
struct Swept
{
    Vec3  p0{};
    Vec3  p1{};
    float radius = 0.0f;
};

[[nodiscard]] Swept AsSwept(const WorldShape& s) noexcept
{
    if (s.type == ShapeType::Capsule)
    {
        const Vec3 half = s.axes[1] * s.params.y;
        return {s.centre - half, s.centre + half, s.params.x};
    }
    return {s.centre, s.centre, s.params.x};
}

bool AddSphereContact(const Vec3& ca, const Vec3& cb, float radiusSum,
                      const Vec3& fallbackNormal, ContactResult& out) noexcept
{
    const Vec3 delta = cb - ca;
    const float distSq = delta.LengthSq();
    if (distSq >= radiusSum * radiusSum)
        return false;
    const float dist = std::sqrt(distSq);
    const Vec3 normal = dist > kEpsilon ? delta * (1.0f / dist) : fallbackNormal;
    if (out.count == 0)
        out.normal = normal;
    if (out.count < 4)
    {
        const float depth = radiusSum - dist;
        out.points[out.count++] = {ca + normal * (dist * 0.5f), depth};
    }
    return true;
}

bool CollideSwept(const Swept& a, const Swept& b, ContactResult& out) noexcept
{
    const float radiusSum = a.radius + b.radius;
    const Vec3 da = a.p1 - a.p0;
    const Vec3 db = b.p1 - b.p0;

    // Parallel capsules lying side by side need two points to rest stably.
    const float lenA = da.LengthSq();
    const float lenB = db.LengthSq();
    if (lenA > kEpsilon && lenB > kEpsilon)
    {
        const Vec3 cross = da.Cross(db);
        if (cross.LengthSq() < 1.0e-4f * lenA * lenB)
        {
            const float t0 = Dot(b.p0 - a.p0, da) / lenA;
            const float t1 = Dot(b.p1 - a.p0, da) / lenA;
            const float lo = std::max(0.0f, std::min(t0, t1));
            const float hi = std::min(1.0f, std::max(t0, t1));
            if (hi > lo + 1.0e-3f)
            {
                const Vec3 pa0 = a.p0 + da * lo;
                const Vec3 pa1 = a.p0 + da * hi;
                const Math::Segment3 spineB{b.p0, b.p1};
                const Vec3 pb0 = spineB.ClosestPoint(pa0);
                const Vec3 pb1 = spineB.ClosestPoint(pa1);
                const Vec3 fallback = SafeNormal(pb0 - pa0, {0.0f, 1.0f, 0.0f});
                bool hit = AddSphereContact(pa0, pb0, radiusSum, fallback, out);
                hit = AddSphereContact(pa1, pb1, radiusSum, out.normal, out) || hit;
                if (hit)
                {
                    // One shared normal for the manifold.
                    for (std::uint32_t i = 0; i < out.count; ++i)
                        out.points[i].depth = std::max(out.points[i].depth, 0.0f);
                    return true;
                }
                // Nearly parallel spines may touch only in the interior.
            }
        }
    }

    const auto pair = Math::ClosestPoints(Math::Segment3{a.p0, a.p1}, Math::Segment3{b.p0, b.p1});
    return pair && AddSphereContact(pair->pointA, pair->pointB, radiusSum, Vec3::Up(), out);
}

// ─── Box helpers ─────────────────────────────────────────────────────

[[nodiscard]] Math::Obb3 AsBox(const WorldShape& s) noexcept
{
    return {s.centre, s.params, {s.axes[0], s.axes[1], s.axes[2]}};
}

bool CollideBoxSwept(const WorldShape& box, const Swept& swept, ContactResult& out) noexcept
{
    const auto bounds = AsBox(box);
    Vec3 candidates[3] = {swept.p0, swept.p1, {}};
    std::uint32_t candidateCount = 1;
    if (swept.p0 != swept.p1)
    {
        // Keep the ends for resting contacts. The minimum over the full
        // spine also catches a grazing edge between those ends.
        const auto pair = Math::ClosestPoints(Math::Segment3{swept.p0, swept.p1}, bounds);
        if (!pair) return false;
        candidates[2] = pair->pointA;
        candidateCount = 3;
    }

    ContactPoint found[3]{};
    Vec3 normals[3]{};
    std::uint32_t foundCount = 0;
    float deepest = -1.0f;
    std::uint32_t deepestIndex = 0;
    for (std::uint32_t i = 0; i < candidateCount; ++i)
    {
        const auto contact = Math::IntersectBoxSphere(bounds, {candidates[i], swept.radius});
        if (!contact)
            continue;
        const auto& [normal, boxPoint, depth] = *contact;
        // Skip a duplicate of an end point.
        bool duplicate = false;
        for (std::uint32_t k = 0; k < foundCount; ++k)
            duplicate = duplicate || (found[k].position - boxPoint).LengthSq() < 1.0e-6f;
        if (duplicate)
            continue;
        const Vec3 sphereSurface = candidates[i] - normal * swept.radius;
        found[foundCount] = {(boxPoint + sphereSurface) * 0.5f, depth};
        normals[foundCount] = normal;
        if (depth > deepest)
        {
            deepest = depth;
            deepestIndex = foundCount;
        }
        ++foundCount;
    }
    if (foundCount == 0)
        return false;

    out.normal = normals[deepestIndex];
    out.count = 0;
    for (std::uint32_t i = 0; i < foundCount; ++i)
    {
        // Keep only points that push the same way as the deepest one.
        if (Dot(normals[i], out.normal) > 0.7f)
            out.points[out.count++] = found[i];
    }
    return true;
}

// ─── Box vs box: separating axes + face clipping ─────────────────────

struct Polygon
{
    Vec3          v[8]{};
    std::uint32_t count = 0;
};

void ClipPolygon(const Polygon& in, const Vec3& planeNormal, float planeOffset, Polygon& out) noexcept
{
    out.count = 0;
    if (in.count == 0)
        return;
    Vec3 prev = in.v[in.count - 1];
    float prevDist = Dot(prev, planeNormal) - planeOffset;
    for (std::uint32_t i = 0; i < in.count; ++i)
    {
        const Vec3 cur = in.v[i];
        const float curDist = Dot(cur, planeNormal) - planeOffset;
        if ((prevDist <= 0.0f) != (curDist <= 0.0f) && out.count < 8)
        {
            const float t = prevDist / (prevDist - curDist);
            out.v[out.count++] = prev + (cur - prev) * t;
        }
        if (curDist <= 0.0f && out.count < 8)
            out.v[out.count++] = cur;
        prev = cur;
        prevDist = curDist;
    }
}

/// Keeps at most four points that cover the contact patch.
void ReducePoints(ContactPoint* points, std::uint32_t& count, const Vec3& normal) noexcept
{
    if (count <= 4)
        return;
    const Vec3 t1 = SafeNormal(std::fabs(normal.x) > 0.57f ? Vec3{normal.y, -normal.x, 0.0f}
                                                            : Vec3{0.0f, normal.z, -normal.y},
                               {1.0f, 0.0f, 0.0f});
    const Vec3 t2 = normal.Cross(t1);
    std::uint32_t pick[4] = {0, 0, 0, 0};
    float extreme[4] = {1e30f, -1e30f, 1e30f, -1e30f};
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const float a = Dot(points[i].position, t1);
        const float b = Dot(points[i].position, t2);
        if (a < extreme[0]) { extreme[0] = a; pick[0] = i; }
        if (a > extreme[1]) { extreme[1] = a; pick[1] = i; }
        if (b < extreme[2]) { extreme[2] = b; pick[2] = i; }
        if (b > extreme[3]) { extreme[3] = b; pick[3] = i; }
    }
    ContactPoint kept[4];
    std::uint32_t keptCount = 0;
    for (std::uint32_t k = 0; k < 4; ++k)
    {
        bool seen = false;
        for (std::uint32_t j = 0; j < k; ++j)
            seen = seen || pick[j] == pick[k];
        if (!seen)
            kept[keptCount++] = points[pick[k]];
    }
    for (std::uint32_t i = 0; i < keptCount; ++i)
        points[i] = kept[i];
    count = keptCount;
}

bool CollideBoxBox(const WorldShape& a, const WorldShape& b, ContactResult& out) noexcept
{
    const auto overlap = Math::IntersectBoxes(AsBox(a), AsBox(b));
    if (!overlap)
        return false;

    // Prefer stable reference faces on near-ties. Contact policy belongs to the solver.
    const bool refIsA = overlap->faceB.depth >= overlap->faceA.depth - 1.0e-4f;
    const auto& face = refIsA ? overlap->faceA : overlap->faceB;
    const float bestFacePen = face.depth;
    const float ha[3] = {a.params.x, a.params.y, a.params.z};
    const float hb[3] = {b.params.x, b.params.y, b.params.z};

    if (overlap->edge.depth < 0.95f * bestFacePen - 0.005f)
    {
        const auto& [n, bestEdgePen, bestEdgeA, bestEdgeB] = overlap->edge;
        Vec3 pa = a.centre;
        Vec3 pb = b.centre;
        for (int k = 0; k < 3; ++k)
        {
            if (k != bestEdgeA)
                pa = pa + a.axes[k] * (ha[k] * (Dot(a.axes[k], n) > 0.0f ? 1.0f : -1.0f));
            if (k != bestEdgeB)
                pb = pb + b.axes[k] * (hb[k] * (Dot(b.axes[k], n) < 0.0f ? 1.0f : -1.0f));
        }
        const Vec3 ea = a.axes[bestEdgeA] * ha[bestEdgeA];
        const Vec3 eb = b.axes[bestEdgeB] * hb[bestEdgeB];
        const auto pair = Math::ClosestPoints(Math::Segment3{pa - ea, pa + ea},
                                              Math::Segment3{pb - eb, pb + eb});
        if (!pair) return false;
        out.normal = n;
        out.count = 1;
        out.points[0] = {(pair->pointA + pair->pointB) * 0.5f, bestEdgePen};
        return true;
    }

    // Face contact: reference face on `ref`, clip the incident face of `inc`.
    const WorldShape& ref = refIsA ? a : b;
    const WorldShape& inc = refIsA ? b : a;
    const float* hRef = refIsA ? ha : hb;
    const float* hInc = refIsA ? hb : ha;
    const int refAxis = refIsA ? face.axisA : face.axisB;
    const Vec3 n = face.normal;
    const Vec3 refNormal = refIsA ? n : n * -1.0f;  // Outward from the reference box.

    // Incident face: the face of `inc` most opposed to refNormal.
    int incAxis = 0;
    float minDot = 1e30f;
    for (int k = 0; k < 3; ++k)
    {
        const float d = Dot(inc.axes[k], refNormal);
        if (-std::fabs(d) < minDot)
        {
            minDot = -std::fabs(d);
            incAxis = k;
        }
    }
    const float incSign = Dot(inc.axes[incAxis], refNormal) > 0.0f ? -1.0f : 1.0f;
    const Vec3 incFaceNormal = inc.axes[incAxis] * incSign;
    const Vec3 incCentre = inc.centre + incFaceNormal * hInc[incAxis];
    const int iu = (incAxis + 1) % 3;
    const int iv = (incAxis + 2) % 3;
    const Vec3 u = inc.axes[iu] * hInc[iu];
    const Vec3 v = inc.axes[iv] * hInc[iv];

    Polygon poly;
    poly.count = 4;
    poly.v[0] = incCentre + u + v;
    poly.v[1] = incCentre - u + v;
    poly.v[2] = incCentre - u - v;
    poly.v[3] = incCentre + u - v;

    const Vec3 refCentre = ref.centre + refNormal * hRef[refAxis];
    const int ru = (refAxis + 1) % 3;
    const int rv = (refAxis + 2) % 3;
    const Vec3 sideAxes[2] = {ref.axes[ru], ref.axes[rv]};
    const float sideHalf[2] = {hRef[ru], hRef[rv]};

    Polygon tmp;
    for (int s = 0; s < 2; ++s)
    {
        const Vec3& axis = sideAxes[s];
        const float c = Dot(refCentre, axis);
        ClipPolygon(poly, axis, c + sideHalf[s], tmp);
        ClipPolygon(tmp, axis * -1.0f, -c + sideHalf[s], poly);
    }

    ContactPoint points[8];
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < poly.count; ++i)
    {
        const float separation = Dot(poly.v[i] - refCentre, refNormal);
        if (separation <= 0.0f)
            points[count++] = {poly.v[i] - refNormal * (separation * 0.5f), -separation};
    }
    if (count == 0)
    {
        // Numerical miss on a grazing contact: fall back to the centre line.
        points[0] = {(a.centre + b.centre) * 0.5f, bestFacePen};
        count = 1;
    }
    ReducePoints(points, count, n);

    out.normal = n;
    out.count = count;
    for (std::uint32_t i = 0; i < count; ++i)
        out.points[i] = points[i];
    return true;
}

void FlipResult(ContactResult& result) noexcept
{
    result.normal = result.normal * -1.0f;
}

} // namespace

// ─── Public functions ────────────────────────────────────────────────

WorldShape MakeWorldShape(const CollisionShape& shape,
                          const Math::Vec3& position,
                          const Math::Quat& rotation) noexcept
{
    WorldShape out;
    out.type = shape.type;
    out.params = shape.params;
    out.axes[0] = rotation.Rotate({1.0f, 0.0f, 0.0f});
    out.axes[1] = rotation.Rotate({0.0f, 1.0f, 0.0f});
    out.axes[2] = rotation.Rotate({0.0f, 0.0f, 1.0f});
    out.centre = position + rotation.Rotate(shape.offset);
    return out;
}

Aabb ComputeAabb(const WorldShape& s) noexcept
{
    Vec3 half{};
    switch (s.type)
    {
        case ShapeType::Mesh:
        case ShapeType::ConvexHull:
        case ShapeType::Compound:
        case ShapeType::Terrain: return {};
        case ShapeType::Sphere:
            half = {s.params.x, s.params.x, s.params.x};
            break;
        case ShapeType::Box:
            return AsBox(s).Bounds();
        case ShapeType::Capsule:
            for (std::size_t i = 0; i < 3; ++i)
                half[i] = std::fabs(s.axes[1][i]) * s.params.y + s.params.x;
            break;
    }
    return {s.centre - half, s.centre + half};
}

static Math::ConvexShape3 AsConvex(const WorldShape& s) noexcept
{
    if (s.type == ShapeType::Box) return AsBox(s);
    if (s.type == ShapeType::Sphere) return Math::Sphere3{s.centre, s.params.x};
    if (s.type != ShapeType::Capsule || s.params.y < 0) return Math::ConvexHull3{};
    const Swept sw = AsSwept(s);
    return Math::Capsule3{{sw.p0, sw.p1}, sw.radius};
}

Math::ConvexSweep Sweep(const WorldShape& a, Vec3 deltaA, const WorldShape& b, Vec3 deltaB) noexcept
{
    return Math::SweepConvex(AsConvex(a), deltaA, AsConvex(b), deltaB);
}

std::optional<bool> OverlapsHull(Math::ConvexHull3 hull, const WorldShape& s) noexcept
{
    return Math::IntersectsConvex(hull, AsConvex(s));
}

bool Collide(const WorldShape& a, const WorldShape& b, ContactResult& out) noexcept
{
    out = ContactResult{};
    if (!IsPrimitive(a.type) || !IsPrimitive(b.type)) return false;
    const bool boxA = a.type == ShapeType::Box;
    const bool boxB = b.type == ShapeType::Box;
    if (boxA && boxB)
        return CollideBoxBox(a, b, out);
    if (boxA)
        return CollideBoxSwept(a, AsSwept(b), out);
    if (boxB)
    {
        if (!CollideBoxSwept(b, AsSwept(a), out))
            return false;
        FlipResult(out);
        return true;
    }
    return CollideSwept(AsSwept(a), AsSwept(b), out);
}

bool RayCast(const WorldShape& s, const Vec3& origin, const Vec3& dir, float maxDistance,
             float& outDistance, Vec3& outNormal) noexcept
{
    std::optional<Math::RaySurfaceHit> boundary;
    switch (s.type)
    {
        case ShapeType::Mesh:
        case ShapeType::ConvexHull:
        case ShapeType::Compound:
        case ShapeType::Terrain: return false;
        case ShapeType::Sphere:
            boundary = Math::IntersectSphere({origin, dir}, {s.centre, s.params.x}, maxDistance);
            break;
        case ShapeType::Box:
            boundary = Math::IntersectObb({origin, dir}, AsBox(s), maxDistance, kEpsilon);
            break;
        case ShapeType::Capsule:
        {
            if (s.params.y < 0) return false;
            const Swept sw = AsSwept(s);
            boundary = Math::IntersectCapsule({origin, dir}, {{sw.p0, sw.p1}, sw.radius}, maxDistance);
            break;
        }
    }
    if (!boundary) return false;
    outDistance = boundary->t;
    outNormal = boundary->normal;
    return true;
}

Vec3 UnitInertia(const CollisionShape& shape) noexcept
{
    const Vec3& p = shape.params;
    switch (shape.type)
    {
        case ShapeType::Mesh:
        case ShapeType::ConvexHull:
        case ShapeType::Compound:
        case ShapeType::Terrain: return {};
        case ShapeType::Sphere:
        {
            const float i = 0.4f * p.x * p.x;
            return {i, i, i};
        }
        case ShapeType::Box:
        {
            const float x = 2.0f * p.x, y = 2.0f * p.y, z = 2.0f * p.z;
            return {(y * y + z * z) / 12.0f, (x * x + z * z) / 12.0f, (x * x + y * y) / 12.0f};
        }
        case ShapeType::Capsule:
        {
            // Solid cylinder spanning the whole capsule length.
            const float r = p.x;
            const float len = 2.0f * (p.y + p.x);
            const float side = (3.0f * r * r + len * len) / 12.0f;
            return {side, 0.5f * r * r, side};
        }
    }
    return {1.0f, 1.0f, 1.0f};
}

} // namespace SagaEngine::Physics::Detail
