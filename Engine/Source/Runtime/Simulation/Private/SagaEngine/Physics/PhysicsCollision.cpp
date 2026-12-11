// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsCollision.cpp
/// @brief Narrowphase contacts, bounds and ray tests for sphere, capsule
///        and oriented box.

#include "PhysicsCollision.h"

#include "SagaEngine/Math/Geometry3.h"

#include <algorithm>
#include <cmath>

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

[[nodiscard]] Vec3 ClosestOnSegment(const Vec3& p, const Vec3& a, const Vec3& b) noexcept
{
    return Math::Segment3{a, b}.ClosestPoint(p);
}

/// Closest points between segments p1-q1 and p2-q2 (Ericson, RTCD 5.1.9).
void ClosestSegmentSegment(const Vec3& p1, const Vec3& q1, const Vec3& p2, const Vec3& q2,
                           Vec3& c1, Vec3& c2) noexcept
{
    const Vec3 d1 = q1 - p1;
    const Vec3 d2 = q2 - p2;
    const Vec3 r = p1 - p2;
    const float a = d1.LengthSq();
    const float e = d2.LengthSq();
    const float f = Dot(d2, r);
    float s = 0.0f;
    float t = 0.0f;

    if (a <= kEpsilon && e <= kEpsilon)
    {
        c1 = p1;
        c2 = p2;
        return;
    }
    if (a <= kEpsilon)
    {
        t = std::clamp(f / e, 0.0f, 1.0f);
    }
    else
    {
        const float c = Dot(d1, r);
        if (e <= kEpsilon)
        {
            s = std::clamp(-c / a, 0.0f, 1.0f);
        }
        else
        {
            const float b = Dot(d1, d2);
            const float denom = a * e - b * b;
            s = denom > kEpsilon ? std::clamp((b * f - c * e) / denom, 0.0f, 1.0f) : 0.0f;
            t = (b * s + f) / e;
            if (t < 0.0f)
            {
                t = 0.0f;
                s = std::clamp(-c / a, 0.0f, 1.0f);
            }
            else if (t > 1.0f)
            {
                t = 1.0f;
                s = std::clamp((b - c) / a, 0.0f, 1.0f);
            }
        }
    }
    c1 = p1 + d1 * s;
    c2 = p2 + d2 * t;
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
                const Vec3 pb0 = ClosestOnSegment(pa0, b.p0, b.p1);
                const Vec3 pb1 = ClosestOnSegment(pa1, b.p0, b.p1);
                const Vec3 fallback = SafeNormal(pb0 - pa0, {0.0f, 1.0f, 0.0f});
                bool hit = AddSphereContact(pa0, pb0, radiusSum, fallback, out);
                hit = AddSphereContact(pa1, pb1, radiusSum, out.normal, out) || hit;
                if (hit)
                {
                    // One shared normal for the manifold.
                    for (std::uint32_t i = 0; i < out.count; ++i)
                        out.points[i].depth = std::max(out.points[i].depth, 0.0f);
                }
                return hit;
            }
        }
    }

    Vec3 ca, cb;
    ClosestSegmentSegment(a.p0, a.p1, b.p0, b.p1, ca, cb);
    return AddSphereContact(ca, cb, radiusSum, {0.0f, 1.0f, 0.0f}, out);
}

// ─── Box helpers ─────────────────────────────────────────────────────

[[nodiscard]] Vec3 ToLocal(const WorldShape& box, const Vec3& p) noexcept
{
    const Vec3 d = p - box.centre;
    return {Dot(d, box.axes[0]), Dot(d, box.axes[1]), Dot(d, box.axes[2])};
}

[[nodiscard]] Vec3 ToWorld(const WorldShape& box, const Vec3& local) noexcept
{
    return box.centre + box.axes[0] * local.x + box.axes[1] * local.y + box.axes[2] * local.z;
}

/// Sphere at `centre` against an oriented box; normal from box to sphere.
bool SphereBox(const WorldShape& box, const Vec3& centre, float radius,
               Vec3& outNormal, Vec3& outBoxPoint, float& outDepth) noexcept
{
    const Vec3& h = box.params;
    const Vec3 local = ToLocal(box, centre);
    const Vec3 clamped{std::clamp(local.x, -h.x, h.x), std::clamp(local.y, -h.y, h.y),
                       std::clamp(local.z, -h.z, h.z)};
    const Vec3 diff = local - clamped;
    const float distSq = diff.LengthSq();
    if (distSq > radius * radius)
        return false;

    if (distSq > kEpsilon * kEpsilon)
    {
        const float dist = std::sqrt(distSq);
        const Vec3 nLocal = diff * (1.0f / dist);
        outNormal = box.axes[0] * nLocal.x + box.axes[1] * nLocal.y + box.axes[2] * nLocal.z;
        outBoxPoint = ToWorld(box, clamped);
        outDepth = radius - dist;
        return true;
    }

    // Centre inside the box: push out through the nearest face.
    const float dx = h.x - std::fabs(local.x);
    const float dy = h.y - std::fabs(local.y);
    const float dz = h.z - std::fabs(local.z);
    int axis = 0;
    float face = dx;
    if (dy < face) { axis = 1; face = dy; }
    if (dz < face) { axis = 2; face = dz; }
    const float sign = local[static_cast<std::size_t>(axis)] >= 0.0f ? 1.0f : -1.0f;
    outNormal = box.axes[axis] * sign;
    Vec3 surface = local;
    surface[static_cast<std::size_t>(axis)] = h[static_cast<std::size_t>(axis)] * sign;
    outBoxPoint = ToWorld(box, surface);
    outDepth = radius + face;
    return true;
}

bool CollideBoxSwept(const WorldShape& box, const Swept& swept, ContactResult& out) noexcept
{
    // Test the segment ends and the segment point nearest the box centre;
    // a capsule lying on a face gets two points from its ends.
    Vec3 candidates[3] = {swept.p0, swept.p1, ClosestOnSegment(box.centre, swept.p0, swept.p1)};
    const std::uint32_t candidateCount = (swept.p0 - swept.p1).LengthSq() > kEpsilon ? 3u : 1u;

    ContactPoint found[3]{};
    Vec3 normals[3]{};
    std::uint32_t foundCount = 0;
    float deepest = -1.0f;
    std::uint32_t deepestIndex = 0;
    for (std::uint32_t i = 0; i < candidateCount; ++i)
    {
        Vec3 normal, boxPoint;
        float depth = 0.0f;
        if (!SphereBox(box, candidates[i], swept.radius, normal, boxPoint, depth))
            continue;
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
    const Vec3 t = b.centre - a.centre;
    const float ha[3] = {a.params.x, a.params.y, a.params.z};
    const float hb[3] = {b.params.x, b.params.y, b.params.z};

    float absR[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            absR[i][j] = std::fabs(Dot(a.axes[i], b.axes[j])) + 1.0e-5f;

    auto penetration = [&](const Vec3& axis, float& outPen) -> bool
    {
        float ra = 0.0f, rb = 0.0f;
        for (int k = 0; k < 3; ++k)
        {
            ra += ha[k] * std::fabs(Dot(a.axes[k], axis));
            rb += hb[k] * std::fabs(Dot(b.axes[k], axis));
        }
        outPen = ra + rb - std::fabs(Dot(t, axis));
        return outPen >= 0.0f;
    };

    // Face axes of A (0-2) and B (3-5).
    float bestFacePen = 1e30f;
    int bestFace = -1;
    for (int i = 0; i < 6; ++i)
    {
        const Vec3& axis = i < 3 ? a.axes[i] : b.axes[i - 3];
        float pen;
        if (!penetration(axis, pen))
            return false;
        // Prefer A's faces on near-ties so the reference face stays stable.
        if (pen < bestFacePen - (i >= 3 ? 1.0e-4f : 0.0f))
        {
            bestFacePen = pen;
            bestFace = i;
        }
    }

    // Edge axes.
    float bestEdgePen = 1e30f;
    int bestEdgeA = -1, bestEdgeB = -1;
    Vec3 bestEdgeAxis{};
    for (int i = 0; i < 3; ++i)
    {
        for (int j = 0; j < 3; ++j)
        {
            Vec3 axis = a.axes[i].Cross(b.axes[j]);
            const float lenSq = axis.LengthSq();
            if (lenSq < 1.0e-6f)
                continue;
            axis = axis * (1.0f / std::sqrt(lenSq));
            float pen;
            if (!penetration(axis, pen))
                return false;
            if (pen < bestEdgePen)
            {
                bestEdgePen = pen;
                bestEdgeA = i;
                bestEdgeB = j;
                bestEdgeAxis = axis;
            }
        }
    }
    (void)absR;

    // Edge contact only when clearly better than any face.
    if (bestEdgeA >= 0 && bestEdgePen < 0.95f * bestFacePen - 0.005f)
    {
        Vec3 n = bestEdgeAxis;
        if (Dot(n, t) < 0.0f)
            n = n * -1.0f;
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
        Vec3 ca, cb;
        ClosestSegmentSegment(pa - ea, pa + ea, pb - eb, pb + eb, ca, cb);
        out.normal = n;
        out.count = 1;
        out.points[0] = {(ca + cb) * 0.5f, bestEdgePen};
        return true;
    }

    // Face contact: reference face on `ref`, clip the incident face of `inc`.
    const bool refIsA = bestFace < 3;
    const WorldShape& ref = refIsA ? a : b;
    const WorldShape& inc = refIsA ? b : a;
    const float* hRef = refIsA ? ha : hb;
    const float* hInc = refIsA ? hb : ha;
    const int refAxis = refIsA ? bestFace : bestFace - 3;

    Vec3 n = refIsA ? a.axes[refAxis] : b.axes[refAxis];
    if (Dot(n, t) < 0.0f)
        n = n * -1.0f;                         // A → B.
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

// ─── Rays ────────────────────────────────────────────────────────────

bool RaySphere(const Vec3& origin, const Vec3& dir, const Vec3& centre, float radius, float& t) noexcept
{
    // From inside the sphere this reports the exit, as before.
    const auto hit = Math::IntersectUnitRaySphere({origin, dir}, centre, radius);
    if (!hit)
        return false;
    t = *hit;
    return true;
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
        case ShapeType::Sphere:
            half = {s.params.x, s.params.x, s.params.x};
            break;
        case ShapeType::Box:
            for (std::size_t i = 0; i < 3; ++i)
            {
                half[i] = std::fabs(s.axes[0][i]) * s.params.x +
                          std::fabs(s.axes[1][i]) * s.params.y +
                          std::fabs(s.axes[2][i]) * s.params.z;
            }
            break;
        case ShapeType::Capsule:
            for (std::size_t i = 0; i < 3; ++i)
                half[i] = std::fabs(s.axes[1][i]) * s.params.y + s.params.x;
            break;
    }
    return {s.centre - half, s.centre + half};
}

bool Collide(const WorldShape& a, const WorldShape& b, ContactResult& out) noexcept
{
    out = ContactResult{};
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
    float t = 0.0f;
    switch (s.type)
    {
        case ShapeType::Sphere:
        {
            if (!RaySphere(origin, dir, s.centre, s.params.x, t) || t > maxDistance)
                return false;
            outDistance = t;
            outNormal = SafeNormal(origin + dir * t - s.centre, dir * -1.0f);
            return true;
        }
        case ShapeType::Box:
        {
            // Oriented box: intersect in the box's own frame.
            const Vec3 o = ToLocal(s, origin);
            const Vec3 d{Dot(dir, s.axes[0]), Dot(dir, s.axes[1]), Dot(dir, s.axes[2])};
            const Math::Aabb3 local{s.params * -1.0f, s.params};
            const auto range = Math::IntersectRay({o, d}, local, maxDistance, kEpsilon);
            if (!range)
                return false;
            outDistance = range->enter;
            if (range->enter <= 0.0f)
            {
                outNormal = dir * -1.0f;  // Started inside the box.
                return true;
            }
            // The entry face is the axis whose slab was entered last.
            const Vec3 hit = o + d * range->enter;
            std::size_t axis = 0;
            float best = -1.0f;
            for (std::size_t i = 0; i < 3; ++i)
            {
                const float h = s.params[i];
                const float closeness = h > 0.0f ? std::fabs(hit[i]) / h : 1.0f;
                if (std::fabs(d[i]) > kEpsilon && closeness > best)
                {
                    best = closeness;
                    axis = i;
                }
            }
            outNormal = s.axes[axis] * (hit[axis] >= 0.0f ? 1.0f : -1.0f);
            return true;
        }
        case ShapeType::Capsule:
        {
            const Swept sw = AsSwept(s);
            float best = 1e30f;
            // Cylinder body (Inigo Quilez's capsule intersection).
            const Vec3 ba = sw.p1 - sw.p0;
            const Vec3 oa = origin - sw.p0;
            const float baba = Dot(ba, ba);
            const float bard = Dot(ba, dir);
            const float baoa = Dot(ba, oa);
            const float rdoa = Dot(dir, oa);
            const float oaoa = Dot(oa, oa);
            const float qa = baba - bard * bard;
            const float qb = baba * rdoa - baoa * bard;
            const float qc = baba * oaoa - baoa * baoa - sw.radius * sw.radius * baba;
            const float h = qb * qb - qa * qc;
            if (qa > kEpsilon && h >= 0.0f)
            {
                const float tb = (-qb - std::sqrt(h)) / qa;
                const float y = baoa + tb * bard;
                if (tb >= 0.0f && y > 0.0f && y < baba)
                    best = tb;
            }
            float tc = 0.0f;
            if (RaySphere(origin, dir, sw.p0, sw.radius, tc))
                best = std::min(best, tc);
            if (RaySphere(origin, dir, sw.p1, sw.radius, tc))
                best = std::min(best, tc);
            if (best > maxDistance)
                return false;
            outDistance = best;
            const Vec3 hit = origin + dir * best;
            outNormal = SafeNormal(hit - ClosestOnSegment(hit, sw.p0, sw.p1), dir * -1.0f);
            return true;
        }
    }
    return false;
}

Vec3 UnitInertia(const CollisionShape& shape) noexcept
{
    const Vec3& p = shape.params;
    switch (shape.type)
    {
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
