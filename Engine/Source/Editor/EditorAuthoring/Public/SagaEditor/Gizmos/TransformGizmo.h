// SPDX-License-Identifier: MPL-2.0
/// @file TransformGizmo.h
/// @brief Move, rotate and scale handles for the selected scene entity.

#pragma once

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/Viewport/GizmoHandle.h"
#include "SagaEditor/Viewport/ViewportCamera.h"
#include "SagaEditor/Viewport/ViewportRay.h"

#include "SagaEngine/Math/Transform.h"

#include "SagaEditor/Gizmos/GizmoPlacement.h"
#include "SagaEditor/Gizmos/GizmoSnapping.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace SagaEditor
{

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

    [[nodiscard]] static float WorldUnitsPerPixel(const ViewportCamera& camera,
                                                   const SagaEngine::Math::Vec3& origin,
                                                   float viewportHeight) noexcept;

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
                                                       GizmoHandle highlighted,
                                                       SagaEngine::Math::Quat axes =
                                                           SagaEngine::Math::Quat::Identity()) const;

private:
    [[nodiscard]] std::optional<SagaEngine::Math::Vec3> DragPoint(
        const ViewportRay& ray) const noexcept;
    [[nodiscard]] std::optional<SceneTransformReadModel> UpdatePointDrag(
        const ViewportRay& ray, const TransformGizmoSnap& snap,
        std::span<const GizmoSnapCandidate> candidates, bool vertices) noexcept;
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
    bool m_vertexTarget = false;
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
