// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Simulation/TerrainMotion.h"
#include "SagaEngine/Math/MathConstants.h"

#include <algorithm>

namespace SagaEngine::Simulation
{
namespace
{
using Tiles = std::span<const Math::HeightField* const>;
using Math::Vec3d;
using Math::Deterministic::FixedPosition3;

struct Trace
{
    double fraction = 1;
    Math::Vec3 normal{};
};

// At a shared edge, select the tile ahead, even when travelling west or north.
const Math::HeightField* TileAt(Tiles tiles, Vec3d p, Vec3d d) noexcept
{
    const auto inside = [](double x, double dir, double low, double high) {
        return (x > low || (x == low && dir >= 0)) &&
               (x < high || (x == high && dir <= 0));
    };
    const Math::HeightField* selected = nullptr;
    std::optional<float> seam;
    for (const auto* tile : tiles)
    {
        if (!tile || !tile->Width()) continue;
        const auto a = tile->Anchor(), b = tile->End();
        if (p.x < a.x || p.x > b.x || p.z < a.z || p.z > b.z) continue;
        if (p.x > a.x && p.x < b.x && p.z > a.z && p.z < b.z) return tile;

        // Validate shared vertices and edges even when a tick starts or
        // ends exactly on one. Tile iteration order must not change foot Y.
        const auto sample = tile->Sample(p.x,p.z);
        if (!sample || (seam && *seam != sample->height)) return nullptr;
        seam = sample->height;
        if (inside(p.x,d.x,a.x,b.x) && inside(p.z,d.z,a.z,b.z)) selected = tile;
    }
    return selected;
}

std::optional<Trace> Sweep(Tiles tiles, Vec3d from, Vec3d to, float minUp) noexcept
{
    const auto d = to-from;
    const auto edgeTime = [](double start, double dir, double edge) {
        return dir == 0 ? 1.0 : (edge-start)/dir;
    };
    Vec3d p = from;
    double start = 0;
    for (std::size_t i = 0; i < tiles.size(); ++i)
    {
        const auto* tile = TileAt(tiles,p,d);
        if (!tile) return {};
        const auto a = tile->Anchor(), b = tile->End();
        const double x = d.x > 0 ? b.x : a.x, z = d.z > 0 ? b.z : a.z;
        const double tx = edgeTime(from.x,d.x,x), tz = edgeTime(from.z,d.z,z);
        const double end = std::min({1.,tx,tz});
        if (end <= start) return {};
        Vec3d q = to;
        if (end < 1)
        {
            q = {std::lerp(from.x,to.x,end),std::lerp(from.y,to.y,end),std::lerp(from.z,to.z,end)};
            if (tx == end) q.x = x;
            if (tz == end) q.z = z;
        }
        if (q.x < a.x || q.x > b.x || q.z < a.z || q.z > b.z) return {};
        if (const auto hit = tile->SweepUphill(p,q,minUp))
            return Trace{std::lerp(start,end,hit->fraction),hit->normal};
        if (end == 1) return Trace{};
        p = q;
        start = end;
    }
    return {};
}

// Scale the small per-tick displacement, never the absolute world coordinate.
// Truncation keeps the stopped position on the approach side of the boundary.
FixedPosition3 Stop(FixedPosition3 a, FixedPosition3 b, double fraction) noexcept
{
    if (fraction == 1) return b;
    a.x.raw += std::int64_t(double(b.x.raw-a.x.raw)*fraction);
    a.z.raw += std::int64_t(double(b.z.raw-a.z.raw)*fraction);
    return a;
}
} // namespace

std::optional<TerrainMoveResult> TerrainMotion::Move(
    FixedMotion& horizontal, Tiles tiles, Math::Deterministic::FixedVec3 input,
    Math::Deterministic::Fixed16 speed, std::uint32_t hz, bool jump,
    const TerrainMotionConfig& cfg) noexcept
{
    if (input.y || !(cfg.maxSlopeDegrees >= 0 && cfg.maxSlopeDegrees < 90)) return {};
    auto next = horizontal;
    const auto flight = Flight(hz,jump,cfg);
    if (!flight || !next.Step(input,speed,hz)) return {};
    const float minUp = std::cos(Math::DegreesToRadians(cfg.maxSlopeDegrees));
    auto from = horizontal.position.ToWorld(), to = next.position.ToWorld();
    from.y = footY;
    to.y = flight->footY;
    const auto hit = Sweep(tiles,from,to,minUp);
    if (!hit) return {};
    const bool blocked = hit->fraction < 1;
    if (blocked)
    {
        const auto stop = Stop(horizontal.position,next.position,hit->fraction);
        const double dx = double(next.position.x.raw-stop.x.raw);
        const double dz = double(next.position.z.raw-stop.z.raw);
        const double nx = hit->normal.x, nz = hit->normal.z;
        const double dot = (dx*nx+dz*nz)/(nx*nx+nz*nz);
        // Round toward the downhill side, so converting the tangent back to
        // Q32.32 cannot turn a slide into a second uphill collision.
        const auto tangent = [dot](double value, double normal) {
            const double along = value-dot*normal;
            const double raw = normal > 0 ? std::ceil(along) : std::floor(along);
            return Math::Deterministic::Fixed32{std::int64_t(raw)};
        };
        const auto slide = stop.TryAdd({tangent(dx,nx),{},tangent(dz,nz)});
        if (!slide) return {};
        auto start = stop.ToWorld(), end = slide->ToWorld();
        start.y = std::lerp(from.y,to.y,hit->fraction);
        end.y = to.y;
        const auto second = Sweep(tiles,start,end,minUp);
        if (!second) return {};
        const auto resolved = Stop(stop,*slide,second->fraction);
        if (resolved.x != next.position.x) next.remainder[0] = 0;
        if (resolved.z != next.position.z) next.remainder[2] = 0;
        next.position = resolved;
    }

    const auto p = next.position.ToWorld();
    const auto* ground = TileAt(tiles,p,{});
    if (!ground) return {};
    const auto sample = ground->Sample(p.x,p.z);
    if (!sample) return {};
    Land(*flight,sample->height,cfg);
    horizontal = next;
    return TerrainMoveResult{blocked,hit->normal};
}
} // namespace SagaEngine::Simulation
