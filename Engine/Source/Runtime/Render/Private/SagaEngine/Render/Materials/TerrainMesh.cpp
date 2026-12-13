// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Render/Materials/TerrainMesh.h"
#include "SagaEngine/Math/OrientedBox.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace SagaEngine::Render
{
std::optional<TerrainMesh> TerrainMesh::Build(
    const Math::FractalNoise& field, const Math::TerrainGrid& grid, std::uint64_t meshId)
{
    const auto w = grid.width, d = grid.depth;
    if (!Math::HeightField::ValidSize(grid)) return {};
    std::vector<Math::Vec3> normals(w*d);
    auto surface = Math::HeightField::Generate(field,grid,normals);
    if (!surface) return {};
    TerrainMesh tile(std::move(*surface));
    const auto heights = tile.surface_.Heights();
    const auto [lo, hi] = std::minmax_element(heights.begin(), heights.end());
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
        if (!tangent || !n.IsFinite()) return {};
        const auto p = tile.surface_.Vertex(x,z);
        vertex.position = {p.x,p.y,p.z};
        vertex.normal = {n.x,n.y,n.z};
        vertex.tangent = {tangent->x,tangent->y,tangent->z};
        vertex.handedness = -1.f;
        vertex.uv0 = {float(x)/float(w-1),float(z)/float(d-1)};
        if (x+1 == w || z+1 == d) continue;
        const auto indices = tile.surface_.CellIndices(x,z);
        lod.indices.insert(lod.indices.end(),indices.begin(),indices.end());
    }
    lod.vertexCountHint = static_cast<std::uint32_t>(lod.vertices.size());
    lod.indexCountHint = static_cast<std::uint32_t>(lod.indices.size());
    lod.approxGpuBytes = lod.vertices.size()*sizeof(MeshVertex) + lod.indices.size()*sizeof(std::uint32_t);
    const auto last = lod.vertices.back().position;
    const auto box = Math::Obb3::FromTransform({{0,*lo,0},{last.x,*hi,last.z}});
    mesh.rootBounds.centre = {box.centre.x,box.centre.y,box.centre.z};
    mesh.rootBounds.halfExtents = {box.halfExtents.x,box.halfExtents.y,box.halfExtents.z};
    return tile;
}

std::optional<float> TerrainMesh::HeightAt(double worldX, double worldZ) const noexcept
{
    const auto sample = surface_.Sample(worldX,worldZ);
    if (!sample) return {};
    return sample->height;
}
} // namespace SagaEngine::Render
