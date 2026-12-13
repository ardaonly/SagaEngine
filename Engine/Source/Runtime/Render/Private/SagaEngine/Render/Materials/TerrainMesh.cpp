// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Render/Materials/TerrainMesh.h"
#include "SagaEngine/Math/OrientedBox.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace SagaEngine::Render
{
std::optional<TerrainMesh> TerrainMesh::Build(
    const Math::FractalNoise& field, const Math::TerrainGrid& grid, std::uint64_t meshId)
{
    const auto w = grid.width, d = grid.depth;
    if (w < 2 || d < 2 || w > 1025 || d > 1025 ||
        !(grid.spacing > 0) || !std::isfinite(grid.spacing) ||
        grid.spacing * double(std::max(w,d)-1) > std::numeric_limits<float>::max()) return {};

    std::vector<float> heights(w*d);
    std::vector<Math::Vec3> normals(w*d);
    if (!Math::GenerateTerrain(field,grid,heights,normals)) return {};

    TerrainMesh tile;
    tile.anchor_ = {double(grid.firstX)*grid.spacing, 0, double(grid.firstZ)*grid.spacing};
    tile.maxX_ = double(grid.firstX + std::int64_t(w-1))*grid.spacing;
    tile.maxZ_ = double(grid.firstZ + std::int64_t(d-1))*grid.spacing;
    if (!tile.anchor_.IsFinite() || !std::isfinite(tile.maxX_) || !std::isfinite(tile.maxZ_)) return {};
    tile.width_ = w;
    tile.depth_ = d;
    auto& mesh = tile.mesh_;
    mesh.meshId = meshId;
    mesh.debugName = "Procedural terrain";
    mesh.lodCount = 1;
    auto& lod = mesh.lods[0];
    lod.vertices.resize(w*d);
    lod.indices.reserve(6*(w-1)*(d-1));
    for (std::size_t z = 0; z < d; ++z)
    for (std::size_t x = 0; x < w; ++x)
    {
        const auto i = z*w+x;
        auto& vertex = lod.vertices[i];
        const auto n = normals[i];
        const auto tangent = Math::Vec3{n.y,-n.x,0}.TryNormalize();
        if (!tangent || !n.IsFinite() || !std::isfinite(heights[i])) return {};
        const double localX = double(grid.firstX + std::int64_t(x))*grid.spacing - tile.anchor_.x;
        const double localZ = double(grid.firstZ + std::int64_t(z))*grid.spacing - tile.anchor_.z;
        if (std::max(localX,localZ) > std::numeric_limits<float>::max()) return {};
        vertex.position = {float(localX),heights[i],float(localZ)};
        if ((x && vertex.position.x <= lod.vertices[i-1].position.x) ||
            (z && vertex.position.z <= lod.vertices[i-w].position.z)) return {};
        vertex.normal = {n.x,n.y,n.z};
        vertex.tangent = {tangent->x,tangent->y,tangent->z};
        vertex.handedness = -1.f;
        vertex.uv0 = {float(x)/float(w-1),float(z)/float(d-1)};
        if (x+1 == w || z+1 == d) continue;
        const auto a = static_cast<std::uint32_t>(i);
        const auto b = static_cast<std::uint32_t>(i+w);
        lod.indices.insert(lod.indices.end(), {a,b,a+1, a+1,b,b+1});
    }
    lod.vertexCountHint = static_cast<std::uint32_t>(lod.vertices.size());
    lod.indexCountHint = static_cast<std::uint32_t>(lod.indices.size());
    lod.approxGpuBytes = lod.vertices.size()*sizeof(MeshVertex) + lod.indices.size()*sizeof(std::uint32_t);
    const auto [lo, hi] = std::minmax_element(heights.begin(), heights.end());
    const auto last = lod.vertices.back().position;
    const auto box = Math::Obb3::FromTransform({{0,*lo,0},{last.x,*hi,last.z}});
    mesh.rootBounds.centre = {box.centre.x,box.centre.y,box.centre.z};
    mesh.rootBounds.halfExtents = {box.halfExtents.x,box.halfExtents.y,box.halfExtents.z};
    return tile;
}

std::optional<float> TerrainMesh::HeightAt(double worldX, double worldZ) const noexcept
{
    const auto& v = mesh_.lods[0].vertices;
    if (v.empty()) return {};
    if (!(worldX >= anchor_.x && worldX <= maxX_ && worldZ >= anchor_.z && worldZ <= maxZ_)) return {};
    // A shared grid edge can round in either direction when uploaded as float.
    const double endX = v.back().position.x, endZ = v.back().position.z;
    const double x = worldX == maxX_ ? endX : std::min(worldX-anchor_.x,endX);
    const double z = worldZ == maxZ_ ? endZ : std::min(worldZ-anchor_.z,endZ);
    // Locate intervals using the rounded vertex coordinates used by the GPU.
    const auto interval = [](double p, std::size_t count, auto coord) {
        std::size_t a = 0, b = count-1;
        while (b-a > 1)
        {
            const auto mid = (a+b)/2;
            if (coord(mid) <= p) a = mid;
            else b = mid;
        }
        return std::pair{a, (p-coord(a))/(double(coord(b))-coord(a))};
    };
    const auto [i,u] = interval(x,width_,[&](auto k){ return v[k].position.x; });
    const auto [j,t] = interval(z,depth_,[&](auto k){ return v[k*width_].position.z; });
    const auto a = j*width_+i, b = a+width_;
    const auto y = [&](auto k) { return double(v[k].position.y); };
    if (u+t <= 1) return float((1-u-t)*y(a) + u*y(a+1) + t*y(b));
    return float((u+t-1)*y(b+1) + (1-u)*y(b) + (1-t)*y(a+1));
}
} // namespace SagaEngine::Render
