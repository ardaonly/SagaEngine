// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/HeightField.h"
#include "SagaEngine/Render/Materials/MeshAsset.h"
#include <optional>
#include <utility>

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
    [[nodiscard]] Math::Vec3d Anchor() const noexcept { return surface_.Anchor(); }
    [[nodiscard]] const Math::HeightField& Surface() const noexcept { return surface_; }

    /// Sample the actual triangles (including the outer edges). No noise
    /// evaluation, clamping to unrelated terrain, or physics side effects.
    [[nodiscard]] std::optional<float> HeightAt(double worldX, double worldZ) const noexcept;

private:
    explicit TerrainMesh(Math::HeightField surface) : surface_(std::move(surface)) {}
    MeshAsset mesh_;
    Math::HeightField surface_;
};
} // namespace SagaEngine::Render
