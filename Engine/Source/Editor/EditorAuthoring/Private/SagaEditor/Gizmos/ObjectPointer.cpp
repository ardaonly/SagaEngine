// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/ObjectPointer.h"

#include "SagaEditor/Viewport/ViewportRay.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace SagaEditor
{
namespace
{
constexpr std::uint32_t kAccent = 0xFFFF5E1Fu; ///< #1F5EFF, the editor's one accent (ABGR).
constexpr std::uint32_t kShade = 0x66191513u;  ///< A faint dark edge under the corners.
} // namespace

std::vector<TransformGizmoLine> ObjectPointerOverlay(const ViewportCamera& camera,
                                                     const SagaEngine::Math::Vec3& center,
                                                     float radius,
                                                     float viewportWidth,
                                                     float viewportHeight,
                                                     float pixelScale)
{
    const float scale = std::max(1.0f, pixelScale);
    const auto middle = WorldToScreen(camera, center, viewportWidth, viewportHeight);
    if (!middle) return {};
    // How far the object reaches on the screen, measured across the view.
    const float reach = std::isfinite(radius) ? std::max(0.0f, radius) : 0.0f;
    const auto right = camera.GetRight();
    const SagaEngine::Math::Vec3 side{center.x + right.x * reach, center.y + right.y * reach,
                                      center.z + right.z * reach};
    float half = 0.0f;
    if (const auto edge = WorldToScreen(camera, side, viewportWidth, viewportHeight))
        half = std::hypot((*edge)[0] - (*middle)[0], (*edge)[1] - (*middle)[1]);
    const float smallest = 16.0f * scale;
    const float largest = std::max(smallest, 0.48f * std::min(viewportWidth, viewportHeight));
    half = std::clamp(half + 6.0f * scale, smallest, largest);
    const float arm = half * 0.45f;

    std::vector<TransformGizmoLine> corners;
    for (const float x : {-1.0f, 1.0f})
        for (const float y : {-1.0f, 1.0f})
        {
            const std::array<float, 2> corner{(*middle)[0] + x * half, (*middle)[1] + y * half};
            corners.push_back({corner, {corner[0] - x * arm, corner[1]}, kAccent, 3.0f * scale});
            corners.push_back({corner, {corner[0], corner[1] - y * arm}, kAccent, 3.0f * scale});
        }
    std::vector<TransformGizmoLine> lines;
    lines.reserve(corners.size() * 2);
    for (const auto& line : corners) lines.push_back({line.from, line.to, kShade, line.thickness + 2.0f * scale});
    lines.insert(lines.end(), corners.begin(), corners.end());
    return lines;
}

} // namespace SagaEditor
