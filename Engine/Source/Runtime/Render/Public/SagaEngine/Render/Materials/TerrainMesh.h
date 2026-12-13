// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Noise.h"
#include "SagaEngine/Math/Vec3d.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"
#include <optional>

namespace SagaEngine::Render
{
/// CPU mesh with local float vertices and an absolute XZ anchor. Adjacent
/// tiles advance by width-1 / depth-1 samples to share the boundary.
class TerrainMesh
{
public:
    /// 2..1025 vertices per axis. Sampling and mesh construction happen once
    /// per tile, independently of camera movement and origin shifts.
    [[nodiscard]] static std::optional<TerrainMesh> Build(
        const Math::FractalNoise& field, const Math::TerrainGrid& grid, std::uint64_t meshId);

    [[nodiscard]] const MeshAsset& Asset() const noexcept { return mesh_; }
    [[nodiscard]] Math::Vec3d Anchor() const noexcept { return anchor_; }

    /// Sample the actual triangles (including the outer edges). No noise
    /// evaluation, clamping to unrelated terrain, or physics side effects.
    [[nodiscard]] std::optional<float> HeightAt(double worldX, double worldZ) const noexcept;

private:
    TerrainMesh() = default;
    MeshAsset mesh_;
    Math::Vec3d anchor_{};
    double maxX_{}, maxZ_{};
    std::size_t width_{}, depth_{};
};
} // namespace SagaEngine::Render
