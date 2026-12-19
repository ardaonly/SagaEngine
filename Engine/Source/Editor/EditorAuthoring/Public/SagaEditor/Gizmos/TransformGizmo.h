// SPDX-License-Identifier: MPL-2.0
/// @file TransformGizmo.h
/// @brief Move, rotate and scale handles for the selected scene entity.

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Viewport/GizmoHandle.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include "SagaEngine/Math/Transform.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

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

struct GizmoGroundPlacement
{
    SceneTransformReadModel local;
    double distance; ///< Non-negative translation along world -Y.
    SagaEngine::Math::Vec3 contact;
    std::uint32_t groundInstance;
    std::size_t groundTriangle;
};

/// Preview a single downward translation, without changing scene or drag state.
/// All mesh transforms must describe the same current world snapshot. Supply
/// nearby ground candidates only, with unique instance tokens. The moving
/// instance is ignored. No orientation or scale changes are applied.
/// Returns nullopt for invalid input, initial surface crossings or no support
/// in [0, maxDistance]. A resting object returns a zero-distance preview.
[[nodiscard]] std::optional<GizmoGroundPlacement> DropToGround(
    const SceneTransformReadModel& local, const SagaEngine::Math::AffineTransform& parentWorld,
    const GizmoVertexSource& moving, std::span<const GizmoVertexSource> ground,
    float maxDistance);

/// One independently movable root per entry. Include all its moving meshes
/// (also selected descendants) here once, in the same world snapshot. Do not
/// submit a child again as a root: its transform follows the parent.
struct GizmoSelectionRoot
{
    std::uint64_t id;
    SceneTransformReadModel local;
    SagaEngine::Math::AffineTransform parentWorld;
    std::span<const GizmoVertexSource> meshes;
};

struct GizmoSelectionEdit
{
    std::uint64_t id;
    SceneTransformReadModel local;
};

using GizmoSelectionEdits = std::vector<GizmoSelectionEdit>;
enum class GizmoLayoutAxis : std::uint8_t { X, Y, Z };
enum class GizmoAlignment : std::uint8_t { Minimum, Center, Maximum };
enum class GizmoDistribution : std::uint8_t { EqualCenters, EqualGaps };

/// Preview all roots in input order, including fixed roots. No scene writes.
/// Use world bounds of referenced vertices. Keep the reference root fixed.
[[nodiscard]] std::optional<GizmoSelectionEdits> AlignSelection(
    std::span<const GizmoSelectionRoot> roots, GizmoLayoutAxis axis,
    GizmoAlignment alignment, std::uint64_t referenceId);

/// Sort by bounds center then stable ID, keeping the outer two roots fixed.
/// EqualGaps rejects insufficient space. EqualCenters may overlap wide meshes.
[[nodiscard]] std::optional<GizmoSelectionEdits> DistributeSelection(
    std::span<const GizmoSelectionRoot> roots, GizmoLayoutAxis axis, GizmoDistribution mode);

struct GizmoGroupPlacement
{
    GizmoSelectionEdits edits;
    double distance;
    SagaEngine::Math::Vec3 contact;
    std::uint32_t groundInstance;
    std::size_t groundTriangle;
};

/// Translate all roots by the first contact of any selected mesh. Members
/// without direct support also move. Selected meshes never support each other.
[[nodiscard]] std::optional<GizmoGroupPlacement> DropSelectionToGround(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> ground,
    float maxDistance);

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

/// A coloured line in viewport pixels, top-left origin. The colour is packed
/// R in the low byte, A in the high byte.
struct TransformGizmoLine
{
    std::array<float, 2> from{};
    std::array<float, 2> to{};
    std::uint32_t colorRgba8 = 0xFFFFFFFFu;
    float thickness = 2.0f;
};

/// Hit testing, dragging and drawing of the transform handles. The handles
/// follow the world axes and keep the same size on screen. The gizmo never
/// writes the scene itself: a drag returns the entity's new local transform.
class TransformGizmo
{
public:
    void SetMode(GizmoMode mode) noexcept;
    [[nodiscard]] GizmoMode GetMode() const noexcept;

    /// Handle sizes for an entity at `origin`, about 110 pixels long.
    [[nodiscard]] static GizmoHitConfig ConfigFor(const ViewportCamera& camera,
                                                  const SagaEngine::Math::Vec3& origin,
                                                  float viewportHeight) noexcept;

    [[nodiscard]] GizmoHandle HitTest(const ViewportRay& ray,
                                      const SagaEngine::Math::Vec3& origin,
                                      const GizmoHitConfig& config) const noexcept;

    /// Starts a drag when `ray` grabs a handle. `parentWorld` is the world
    /// transform of the entity's parent, identity at the top level.
    [[nodiscard]] bool BeginDrag(const ViewportRay& ray,
                                 const SagaEngine::Math::AffineTransform& parentWorld,
                                 const SceneTransformReadModel& local,
                                 const GizmoHitConfig& config) noexcept;
    /// The entity's local transform for the current mouse ray.
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap) const noexcept;
    /// A mutable gizmo remembers only the active ID, never the candidate span.
    /// Include the held feature out to radius * (1 + hysteresis) if still visible.
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        std::span<const GizmoSnapCandidate> candidates = {}) noexcept;
    /// Pass the visible hit after excluding the edited selection, or nullopt.
    /// A miss clears the previous vertex and follows the regular snap policy.
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateVertexDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
        float radius) noexcept;
    /// Radius is measured in world space from the constrained, unsnapped pivot.
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateEdgeDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
        float radius, GizmoEdgeMode mode = GizmoEdgeMode::Nearest) noexcept;
    /// Explicit free placement. A valid hit replaces the handle constraint and
    /// grid for this preview. A miss resumes the ordinary handle drag.
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateSurfaceDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        const GizmoVertexSource& source, const std::optional<MeshSurfaceHit>& hit,
        GizmoSurfaceOptions options = {}) noexcept;
    /// For edge drags, interpret ActiveSnapId within this instance only.
    [[nodiscard]] std::optional<std::uint32_t> ActiveEdgeInstance() const noexcept
    {
        return m_edgeInstance;
    }
    [[nodiscard]] std::optional<std::uint64_t> ActiveSnapId() const noexcept { return m_snapId; }
    void EndDrag() noexcept;
    [[nodiscard]] bool IsDragging() const noexcept;
    [[nodiscard]] GizmoHandle ActiveHandle() const noexcept;

    /// Lines that draw the handles, with `highlighted` drawn brightest.
    [[nodiscard]] std::vector<TransformGizmoLine> Draw(const ViewportCamera& camera,
                                                       const SagaEngine::Math::Vec3& origin,
                                                       const GizmoHitConfig& config,
                                                       float viewportWidth,
                                                       float viewportHeight,
                                                       GizmoHandle highlighted) const;

private:
    [[nodiscard]] std::optional<SagaEngine::Math::Vec3> DragPoint(
        const ViewportRay& ray) const noexcept;
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdateDragImpl(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        std::span<const GizmoSnapCandidate> candidates,
        std::optional<std::uint64_t>* activeId) const noexcept;
    [[nodiscard]] std::optional<SceneTransformReadModel> TranslateDrag(
        SagaEngine::Math::Vec3 delta, const TransformGizmoSnap& snap,
        std::span<const GizmoSnapCandidate> candidates,
        std::optional<std::uint64_t>* activeId) const noexcept;
    [[nodiscard]] std::optional<SceneTransformReadModel> LocalPreview(
        SagaEngine::Math::Vec3 worldPoint, const SagaEngine::Math::Vec3* worldUp) const noexcept;
    std::optional<std::uint32_t> m_edgeInstance{};
    GizmoEdgeMode m_edgeMode = GizmoEdgeMode::Nearest;
    std::optional<std::uint64_t> m_snapId{};

    GizmoMode m_mode = GizmoMode::Translate;
    GizmoHandle m_handle = GizmoHandle::None;
    SagaEngine::Math::AffineTransform m_parentWorld{};
    SagaEngine::Math::AffineTransform m_startWorld{};
    SceneTransformReadModel m_startLocal{};
    SagaEngine::Math::Vec3 m_grab{};
    SagaEngine::Math::Vec3 m_viewNormal{0.0f, 0.0f, 1.0f};
};

} // namespace SagaEditor
