// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/HeightField.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEngine::Math
{
namespace
{
bool MakeAxis(std::int64_t first, double spacing, std::vector<float>& axis,
              double& start, double& end)
{
    constexpr auto limit = std::int64_t{1} << 52;
    if (first < -limit || first > limit - std::int64_t(axis.size()-1)) return false;
    start = double(first)*spacing;
    if (!std::isfinite(start)) return false;
    for (std::size_t i = 1; i < axis.size(); ++i)
    {
        end = double(first + std::int64_t(i))*spacing;
        const double p = end-start;
        if (!(p <= std::numeric_limits<float>::max()) || float(p) <= axis[i-1]) return false;
        axis[i] = float(p);
    }
    return true;
}

std::size_t Cell(const std::vector<float>& axis, double p) noexcept
{
    // Search only interior boundaries. At the far edge use the last cell.
    const auto it = std::upper_bound(axis.begin()+1,axis.end()-1,p);
    return std::size_t(it-axis.begin()-1);
}

// Both ray and foot sweeps walk only crossed cells, in travel order.
template<class Visitor>
void VisitCells(const std::vector<float>& xs, const std::vector<float>& zs,
                Vec3d o, Vec3d d, double entry, double exit, Visitor visit) noexcept
{
    auto i = Cell(xs,o.x+entry*d.x), j = Cell(zs,o.z+entry*d.z);
    // Recompute boundary times from the original ray to avoid accumulated
    // drift and account for non-uniform rounding of local float vertices.
    const auto next = [](const auto& axis, std::size_t k, double p, double dir) {
        return dir == 0 ? std::numeric_limits<double>::infinity() : (axis[k+(dir>0)]-p)/dir;
    };
    for (;;)
    {
        const double tx = next(xs,i,o.x,d.x), tz = next(zs,j,o.z,d.z);
        const double crossing = std::min(tx,tz);
        if (visit(i,j,entry,std::min(crossing,exit))) break;
        entry = std::max(entry,crossing);
        if (!std::isfinite(crossing) || crossing > exit) break;
        if (tx <= tz)
        {
            if (d.x > 0 ? i+2 == xs.size() : i == 0) break;
            if (d.x > 0) ++i; else --i;
        }
        if (tz <= tx)
        {
            if (d.z > 0 ? j+2 == zs.size() : j == 0) break;
            if (d.z > 0) ++j; else --j;
        }
    }
}
} // namespace

std::optional<HeightField> HeightField::FromHeights(const TerrainGrid& grid,
                                                    std::vector<float> heights)
{
    if (!ValidSize(grid) || heights.size() != grid.width*grid.depth ||
        !(grid.spacing > 0) || !std::isfinite(grid.spacing) ||
        !std::all_of(heights.begin(),heights.end(),[](float y){ return std::isfinite(y); })) return {};
    HeightField field;
    field.x_.resize(grid.width);
    field.z_.resize(grid.depth);
    if (!MakeAxis(grid.firstX,grid.spacing,field.x_,field.anchor_.x,field.endX_) ||
        !MakeAxis(grid.firstZ,grid.spacing,field.z_,field.anchor_.z,field.endZ_)) return {};
    field.heights_ = std::move(heights);
    return field;
}

std::optional<HeightField> HeightField::Generate(const FractalNoise& noise,
    const TerrainGrid& grid, std::span<Vec3> normals)
{
    if (!ValidSize(grid)) return {};
    std::vector<float> heights(grid.width*grid.depth);
    if (!GenerateTerrain(noise,grid,heights,normals)) return {};
    return FromHeights(grid,std::move(heights));
}

Vec3 HeightField::Vertex(std::size_t x, std::size_t z) const noexcept
{
    return {x_[x],heights_[z*Width()+x],z_[z]};
}

std::array<std::uint32_t,6> HeightField::CellIndices(std::size_t x, std::size_t z) const noexcept
{
    const auto a = std::uint32_t(z*Width()+x);
    const auto b = a + std::uint32_t(Width());
    return {a,b,a+1, a+1,b,b+1};
}

TerrainSample HeightField::Face(std::size_t x, std::size_t z, bool second,
                                double u, double v) const noexcept
{
    const auto a = z*Width()+x, b = a+Width();
    const double y00 = heights_[a], y10 = heights_[a+1], y01 = heights_[b], y11 = heights_[b+1];
    const double height = second ? (u+v-1)*y11 + (1-u)*y01 + (1-v)*y10
                                 : (1-u-v)*y00 + u*y10 + v*y01;
    const double nx = (second ? y01-y11 : y00-y10)/(double(x_[x+1])-x_[x]);
    const double nz = (second ? y10-y11 : y00-y01)/(double(z_[z+1])-z_[z]);
    const double len = std::hypot(nx,1.,nz);
    return {float(height),{float(nx/len),float(1/len),float(nz/len)},2*(z*(Width()-1)+x)+second};
}

std::optional<Vec3d> HeightField::LocalXZ(double worldX, double worldZ) const noexcept
{
    if (heights_.empty() || !(worldX >= anchor_.x && worldX <= endX_ &&
                              worldZ >= anchor_.z && worldZ <= endZ_)) return {};
    // An absolute shared edge may round in either direction on the GPU.
    const double x = worldX == endX_ ? x_.back() : std::min(worldX-anchor_.x,double(x_.back()));
    const double z = worldZ == endZ_ ? z_.back() : std::min(worldZ-anchor_.z,double(z_.back()));
    return Vec3d{x,0,z};
}

std::optional<TerrainSample> HeightField::Sample(double worldX, double worldZ) const noexcept
{
    const auto local = LocalXZ(worldX,worldZ);
    if (!local) return {};
    const double x = local->x, z = local->z;
    const auto i = Cell(x_,x), j = Cell(z_,z);
    const double u = (x-x_[i])/(double(x_[i+1])-x_[i]);
    const double v = (z-z_[j])/(double(z_[j+1])-z_[j]);
    return Face(i,j,u+v > 1,u,v);
}

std::optional<TerrainSlopeHit> HeightField::SweepUphill(Vec3d from, Vec3d to, float minUp) const noexcept
{
    const auto a = LocalXZ(from.x,from.z), b = LocalXZ(to.x,to.z);
    if (!a || !b || !std::isfinite(from.y) || !std::isfinite(to.y) ||
        !(minUp >= 0 && minUp <= 1) || *a == *b) return {};
    const Vec3d d = *b - *a;
    std::optional<TerrainSlopeHit> result;
    VisitCells(x_,z_,*a,d,0,1,[&](std::size_t i, std::size_t j, double lo, double hi) {
        if (hi <= lo) return false;
        const double dx = double(x_[i+1])-x_[i], dz = double(z_[j+1])-z_[j];
        const auto u = [&](double t) { return (a->x-x_[i]+d.x*t)/dx; };
        const auto v = [&](double t) { return (a->z-z_[j]+d.z*t)/dz; };
        const auto test = [&](double start, double end, bool second) {
            const auto face = Face(i,j,second,u(start),v(start));
            if (face.normal.y >= minUp) return false;
            const double x = d.x*face.normal.x, z = d.z*face.normal.z;
            if (x+z >= 0) return false;
            // A contour slide cancels the two contributions. Account for
            // float normals and the precision of the absolute endpoints.
            // Never discard a small uphill step solely because it is short.
            if (x*z < 0)
            {
                const double error = std::numeric_limits<float>::epsilon() * (std::abs(x)+std::abs(z))
                    + std::numeric_limits<double>::epsilon() *
                      (std::abs(from.x*face.normal.x)+std::abs(from.z*face.normal.z));
                if (-(x+z) <= error) return false;
            }
            const double ground = Face(i,j,second,u(end),v(end)).height;
            const double above = ground - std::lerp(from.y,to.y,end);
            if (above <= 0) return false;
            // Both paths are linear within a face. A foot already in contact
            // stops at entry, an airborne foot may clear part or all of it.
            const double gap = std::lerp(from.y,to.y,start) - face.height;
            const double time = gap > 0 ? std::lerp(start,end,gap/(gap+above)) : start;
            result = TerrainSlopeHit{time,face.normal,face.triangleIndex};
            return true;
        };
        const double left = u(lo)+v(lo)-1, right = u(hi)+v(hi)-1;
        if ((left < 0 && right > 0) || (left > 0 && right < 0))
        {
            const double mid = std::lerp(lo,hi,left/(left-right));
            return test(lo,mid,left > 0) || test(mid,hi,right > 0);
        }
        return test(lo,hi,left+right > 0);
    });
    return result;
}

std::optional<TerrainRayHit> HeightField::RaycastLocal(Ray3 ray, float maxT) const noexcept
{
    const auto o = ray.origin, d = ray.direction;
    if (heights_.empty() || !o.IsFinite() || !d.IsFinite() || d == Vec3{} || !(maxT >= 0)) return {};
    double entry = 0, exit = std::numeric_limits<double>::infinity();
    const auto clip = [&](double p, double dir, double high) {
        if (dir == 0) return p >= 0 && p <= high;
        const double a = -p/dir, b = (high-p)/dir;
        entry = std::max(entry,std::min(a,b));
        exit = std::min(exit,std::max(a,b));
        return entry <= exit;
    };
    if (!clip(o.x,d.x,x_.back()) || !clip(o.z,d.z,z_.back())) return {};

    // IntersectTriangle returns a rounded float t. Keep a boundary hit when
    // the caller reuses that t as the inclusive upper limit.
    exit = std::min(exit,double(std::nextafter(maxT,std::numeric_limits<float>::infinity())));
    if (entry > exit) return {};
    std::optional<TerrainRayHit> result;
    VisitCells(x_,z_,Vec3d::From(o),Vec3d::From(d),entry,exit,
               [&](std::size_t i, std::size_t j, double, double) {
        const auto a = Vertex(i,j), b = Vertex(i,j+1), c = Vertex(i+1,j), e = Vertex(i+1,j+1);
        const auto first = IntersectTriangle(ray,{a,b,c});
        const auto last = IntersectTriangle(ray,{c,b,e});
        const bool second = last && (!first || last->t < first->t);
        const auto& hit = second ? last : first;
        if (hit && hit->t <= maxT)
        {
            // Both faces meet at (u,v) = (1,0) and have constant normals.
            const auto face = Face(i,j,second,1,0);
            result = TerrainRayHit{hit->t,face.normal,face.triangleIndex};
            return true;
        }
        return false;
    });
    return result;
}
} // namespace SagaEngine::Math
