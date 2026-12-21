// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/PlacementMarker.h"

#include "SagaEditor/Viewport/ViewportRay.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>

namespace SagaEditor
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;
constexpr std::uint32_t kAccent = 0xFFFF5E1Fu; ///< #1F5EFF, the editor's one accent (ABGR).
constexpr std::uint32_t kShade = 0x66191513u;  ///< A faint dark edge under the mark.
} // namespace

SagaEngine::Math::Vec3 PlacementFacing(float turnDegrees, bool twoDimensional)
{
    const float turn = turnDegrees * kPi / 180.0f;
    if (twoDimensional) return {std::cos(turn), std::sin(turn), 0.0f};
    return {-std::sin(turn), 0.0f, -std::cos(turn)};
}

std::vector<TransformGizmoLine> PlacementMarkerOverlay(const ViewportCamera& camera,
                                                       const SagaEngine::Math::Vec3& at,
                                                       float turnDegrees,
                                                       bool twoDimensional,
                                                       float footprint,
                                                       float viewportWidth,
                                                       float viewportHeight,
                                                       float pixelScale)
{
    std::vector<TransformGizmoLine> lines;
    if (!(footprint > 0.0f) || !std::isfinite(footprint)) return lines;
    const float scale = std::max(1.0f, pixelScale);
    const auto forward = PlacementFacing(turnDegrees, twoDimensional);
    // The square's other side: across the facing, on the same plane.
    const SagaEngine::Math::Vec3 side = twoDimensional ? SagaEngine::Math::Vec3{-forward.y, forward.x, 0.0f}
                                                       : SagaEngine::Math::Vec3{-forward.z, 0.0f, forward.x};
    const auto point = [&](float along, float across) -> SagaEngine::Math::Vec3
    {
        return {at.x + forward.x * along + side.x * across, at.y + forward.y * along + side.y * across,
                at.z + forward.z * along + side.z * across};
    };
    const auto screen = [&](const SagaEngine::Math::Vec3& world)
    { return WorldToScreen(camera, world, viewportWidth, viewportHeight); };

    std::vector<TransformGizmoLine> marks;
    const auto add = [&](const SagaEngine::Math::Vec3& from, const SagaEngine::Math::Vec3& to, float width)
    {
        const auto a = screen(from);
        const auto b = screen(to);
        if (a && b) marks.push_back({*a, *b, kAccent, width * scale});
    };

    // The square it will stand on.
    const float half = footprint / 2.0f;
    const std::array<SagaEngine::Math::Vec3, 4> corners{point(half, half), point(half, -half),
                                                        point(-half, -half), point(-half, half)};
    for (std::size_t corner = 0; corner < corners.size(); ++corner)
        add(corners[corner], corners[(corner + 1) % corners.size()], 2.0f);
    // Its middle, where the pointer is.
    const float tick = footprint * 0.12f;
    add(point(-tick, 0.0f), point(tick, 0.0f), 1.5f);
    add(point(0.0f, -tick), point(0.0f, tick), 1.5f);
    // An arrow from the middle out past the front edge: the way it will face.
    const float tip = half + footprint * 0.35f;
    add(point(tick, 0.0f), point(tip, 0.0f), 2.5f);
    add(point(tip, 0.0f), point(tip - footprint * 0.18f, footprint * 0.14f), 2.5f);
    add(point(tip, 0.0f), point(tip - footprint * 0.18f, -footprint * 0.14f), 2.5f);

    for (const auto& mark : marks) lines.push_back({mark.from, mark.to, kShade, mark.thickness + 2.0f * scale});
    lines.insert(lines.end(), marks.begin(), marks.end());
    return lines;
}

} // namespace SagaEditor
