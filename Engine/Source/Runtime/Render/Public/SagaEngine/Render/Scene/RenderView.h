// SPDX-License-Identifier: MPL-2.0
/// @file RenderView.h
/// @brief Per-camera cull + LOD output consumed by the backend submission layer.
///
/// Layer  : SagaEngine / Render / Scene
/// Purpose: One RenderView per camera per frame. The culling pipeline writes
///          into it; the backend (Diligent, later) reads it to produce GPU
///          draw calls. This is the backend-agnostic draw list.
///
/// Design rules:
///   - One draw item per visible (entity, LOD) pair.
///   - The view owns no GPU state. Mesh / material handles carried here
///     are resolved by the backend at submit time.
///   - Items are not sorted by the culler; a separate sort pass (by
///     material, depth, or whatever the backend prefers) runs before
///     submission. Keeping that out of the view lets different backends
///     pick different sort strategies without changing the cull code.

#pragma once

#include "SagaEngine/Math/Mat4.h"
#include "SagaEngine/Math/Vec3.h"
#include "SagaEngine/Render/World/RenderEntity.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace SagaEngine::Render::Scene
{

// ─── Lighting ─────────────────────────────────────────────────────────

/// Direction is the world-space direction light rays travel. Shaders use
/// -direction as the vector from a surface point toward the light.
struct DirectionalLightData
{
    ::SagaEngine::Math::Vec3 direction{0.0f, -1.0f, 0.0f};
    ::SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
};

struct AmbientLightData
{
    ::SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 0.0f;
};

struct RenderLightingData
{
    bool directionalEnabled = false;
    bool shadowsEnabled = false;
    DirectionalLightData directional{};
    AmbientLightData ambient{};
};

// ─── DrawItem ─────────────────────────────────────────────────────────

/// One draw command at the backend-agnostic level.
struct DrawItem
{
    ::SagaEngine::Render::World::RenderEntityId entity =
        ::SagaEngine::Render::World::RenderEntityId::kInvalid;

    ::SagaEngine::Render::World::MeshId     mesh     =
        ::SagaEngine::Render::World::MeshId::kInvalid;

    ::SagaEngine::Render::World::MaterialId material =
        ::SagaEngine::Render::World::MaterialId::kInvalid;

    /// Object-to-world transform. Backend uploads this to the per-draw
    /// constant buffer so the shader can transform vertices and normals.
    ::SagaEngine::Math::Mat4 model = ::SagaEngine::Math::Mat4::Identity();

    std::uint8_t lod = 0;   ///< Selected LOD level (0 = highest detail).

    /// Per-draw color multiplied with the material's base color (RGBA).
    /// White leaves the material unchanged.
    float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};

    /// Squared distance from camera to entity position. Kept as squared
    /// distance so sort passes can compare without a sqrt. Populated by
    /// the culling pipeline so the LOD pass does not recompute it.
    float        distanceSq = 0.0f;

    // ── Skeletal skinning (Step 4) ─────────────────────────────────
    /// Pointer to an array of skin matrices (world * inverseBind) for
    /// this draw.  nullptr means unskinned — the backend uses the static
    /// VS.  The pointer must remain valid until Submit() returns.  The
    /// count is boneCount; max 128.
    const float* boneMatrices = nullptr;
    std::uint8_t boneCount    = 0;
};

// ─── RenderView ───────────────────────────────────────────────────────

/// The draw list + per-view statistics for a single camera.
struct RenderView
{
    std::vector<DrawItem> drawItems;
    RenderLightingData lighting{};

    // ── Per-frame counters (diagnostic) ──────────────────────────

    std::uint32_t visited         = 0;   ///< Entities the culler walked.
    std::uint32_t culledFrustum   = 0;   ///< Rejected by frustum test.
    std::uint32_t culledDistance  = 0;   ///< Rejected by max-draw-distance.
    std::uint32_t culledVisibility= 0;   ///< Rejected by visibility mask.
    std::uint32_t culledHidden    = 0;   ///< RenderEntity::visible == false.

    /// Clear draw items and counters. Call once per frame before culling.
    void Reset()
    {
        drawItems.clear();
        lighting = {};
        visited          = 0;
        culledFrustum    = 0;
        culledDistance   = 0;
        culledVisibility = 0;
        culledHidden     = 0;
    }

    [[nodiscard]] std::size_t DrawCount() const noexcept { return drawItems.size(); }
};

} // namespace SagaEngine::Render::Scene
