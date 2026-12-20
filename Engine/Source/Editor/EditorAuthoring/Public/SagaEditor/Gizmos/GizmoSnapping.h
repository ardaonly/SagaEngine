// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Viewport/ViewportRay.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace SagaEditor
{
/// Translation steps are measured along world axes in both modes.
enum class GizmoTranslationSnap : std::uint8_t
{
    WorldGrid,     ///< Snap to multiples of translateStep from gridOrigin.
    DragIncrement  ///< Snap the displacement from the original drag position.
};

/// One world-space point supplied by the caller, e.g. a picked mesh vertex.
/// The radius is measured in world units from the unsnapped, constrained pivot.
struct GizmoSnapTarget
{
    SagaEngine::Math::Vec3 position{};
    float radius = 0.0f;
};

/// A feature supplied by scene picking. IDs must be unique per query and
/// stable across one drag, including when the candidate order changes.
struct GizmoSnapCandidate
{
    std::uint64_t id{};
    GizmoSnapTarget target{};
};

enum class GizmoEdgeMode : std::uint8_t { Nearest, Midpoint };

struct GizmoSurface
{
    SagaEngine::Math::Vec3 point;
    SagaEngine::Math::Vec3 normal; ///< Unit world normal facing the picking ray's origin.
};

struct GizmoSurfaceOptions
{
    float offset = 0.f;  ///< Signed world units along the surface normal.
    bool alignUp = false; ///< Align the scaled local +Y axis with the normal.
};

/// Non-owning view of the indexed triangle list used for a viewport pick.
/// Keep the original vertex and triangle order, not the BVH traversal order.
/// Assign a unique 32-bit token per mesh instance for the duration of a drag.
/// Do not truncate scene handles. Renew the token if the topology changes.
struct GizmoVertexSource
{
    std::span<const SagaEngine::Math::Vec3> positions;
    std::span<const std::uint32_t> indices;
    SagaEngine::Math::AffineTransform world;
    std::uint32_t instance{};

    /// Optional conservative bound of the immutable positions before instancing.
    /// Leave empty when borrowing geometry without a verified asset bound.
    std::optional<SagaEngine::Math::Aabb3> localBounds{};

    /// Only the three corners of this visible hit, in world units.
    [[nodiscard]] std::optional<std::array<GizmoSnapCandidate, 3>> Candidates(
        const MeshSurfaceHit& hit, float radius) const noexcept;

    /// Edges of the picked triangle, including internal triangulation edges.
    /// IDs pack the ordered pair of vertex indices and are local to this instance.
    /// A collapsed edge is disabled with a zero radius.
    [[nodiscard]] std::optional<std::array<GizmoSnapCandidate, 3>> EdgeCandidates(
        const MeshSurfaceHit& hit, float radius, SagaEngine::Math::Vec3 pivot,
        GizmoEdgeMode mode) const noexcept;

    /// Supply the same world ray and mesh instance used for the visible hit.
    [[nodiscard]] std::optional<GizmoSurface> SurfaceAt(
        const ViewportRay& ray, const MeshSurfaceHit& hit) const noexcept;
};

/// Step sizes used while snapping is on.
struct TransformGizmoSnap
{
    bool enabled = false;
    float translateStep = 0.5f;
    float rotateDegrees = 15.0f;
    float scaleStep = 0.1f;
    GizmoTranslationSnap translationMode = GizmoTranslationSnap::WorldGrid;
    SagaEngine::Math::Vec3 gridOrigin{};
    std::optional<GizmoSnapTarget> translationTarget{};
    /// Extra capture distance as a fraction of the held radius, clamped
    /// to [0, 1]. Zero always selects the nearest in-range candidate.
    float hysteresis = 0.2f;

    /// Vertex and edge capture radius in physical viewport pixels.
    float featureRadiusPixels = 12.f;

    /// Use the total world delta since drag start, never the previous preview.
    /// Locked coordinates stay at start. An in-range target wins over the grid
    /// on movable axes only. A non-positive step allows target-only snapping.
    /// Candidates precede translationTarget and the grid. Pass one optional
    /// ID per drag for hysteresis. Reset it when starting a different drag.
    [[nodiscard]] std::optional<SagaEngine::Math::Vec3> SnapTranslation(
        SagaEngine::Math::Vec3 start, SagaEngine::Math::Vec3 delta,
        std::array<bool, 3> movable = {true, true, true},
        std::span<const GizmoSnapCandidate> candidates = {},
        std::optional<std::uint64_t>* activeId = nullptr) const noexcept;
};
} // namespace SagaEditor
