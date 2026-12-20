// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoSnapping.h"
#include "SagaEditor/SceneEditing/SceneDocument.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace SagaEditor
{
/// Convert a world pivot into the parent frame, optionally aligning scaled +Y.
[[nodiscard]] std::optional<SceneTransformReadModel> PlaceWorldPivot(
    const SceneTransformReadModel& startLocal, const SagaEngine::Math::AffineTransform& parentWorld,
    SagaEngine::Math::Vec3 worldPoint, const SagaEngine::Math::Vec3* worldUp = nullptr) noexcept;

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

/// Test selected triangle surfaces against the other meshes, including touching
/// edges and coplanar faces. A closed shell fully inside another without contact
/// is clear. Invalid geometry or an inconclusive narrow phase returns nullopt.
[[nodiscard]] std::optional<bool> SelectionTouchesMeshes(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> others);

/// Translate all roots by the first contact of any selected mesh. Members
/// without direct support also move. Selected meshes never support each other.
[[nodiscard]] std::optional<GizmoGroupPlacement> DropSelectionToGround(
    std::span<const GizmoSelectionRoot> roots, std::span<const GizmoVertexSource> ground,
    float maxDistance);
} // namespace SagaEditor
