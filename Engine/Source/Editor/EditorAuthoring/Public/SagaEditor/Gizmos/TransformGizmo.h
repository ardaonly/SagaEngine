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

    /// Use the total world delta since drag start, never the previous preview.
    /// Locked coordinates stay at start. An in-range target wins over the grid
    /// on movable axes only. A non-positive step allows target-only snapping.
    [[nodiscard]] std::optional<SagaEngine::Math::Vec3> SnapTranslation(
        SagaEngine::Math::Vec3 start, SagaEngine::Math::Vec3 delta,
        std::array<bool, 3> movable = {true, true, true}) const noexcept;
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

    GizmoMode m_mode = GizmoMode::Translate;
    GizmoHandle m_handle = GizmoHandle::None;
    SagaEngine::Math::AffineTransform m_parentWorld{};
    SagaEngine::Math::AffineTransform m_startWorld{};
    SceneTransformReadModel m_startLocal{};
    SagaEngine::Math::Vec3 m_grab{};
    SagaEngine::Math::Vec3 m_viewNormal{0.0f, 0.0f, 1.0f};
};

} // namespace SagaEditor
