// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Gizmos/RangeRing.h"

#include "SagaEditor/Viewport/ViewportRay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <optional>

namespace SagaEditor
{
namespace
{
constexpr float kPi = 3.14159265358979323846f;
constexpr std::uint32_t kAccent = 0xFFFF5E1Fu;  ///< #1F5EFF, the editor's one accent (ABGR).
constexpr std::uint32_t kShade = 0x66191513u;   ///< A faint dark edge under the ring.
constexpr std::uint32_t kText = 0xFFFFFFFFu;

struct Stroke { float x0, y0, x1, y1; };

/// The label's few characters as strokes on a 4 by 6 grid, read like the
/// editor's monospace numbers.
std::vector<Stroke> Glyph(char c)
{
    switch (c)
    {
    case '0': return {{0, 0, 4, 0}, {4, 0, 4, 6}, {4, 6, 0, 6}, {0, 6, 0, 0}, {4, 0, 0, 6}};
    case '1': return {{1, 1, 2, 0}, {2, 0, 2, 6}, {1, 6, 3, 6}};
    case '2': return {{0, 0, 4, 0}, {4, 0, 4, 3}, {4, 3, 0, 3}, {0, 3, 0, 6}, {0, 6, 4, 6}};
    case '3': return {{0, 0, 4, 0}, {4, 0, 4, 6}, {4, 6, 0, 6}, {1, 3, 4, 3}};
    case '4': return {{0, 0, 0, 3}, {0, 3, 4, 3}, {4, 0, 4, 6}};
    case '5': return {{4, 0, 0, 0}, {0, 0, 0, 3}, {0, 3, 4, 3}, {4, 3, 4, 6}, {4, 6, 0, 6}};
    case '6': return {{4, 0, 0, 0}, {0, 0, 0, 6}, {0, 6, 4, 6}, {4, 6, 4, 3}, {4, 3, 0, 3}};
    case '7': return {{0, 0, 4, 0}, {4, 0, 1, 6}};
    case '8': return {{0, 0, 4, 0}, {4, 0, 4, 6}, {4, 6, 0, 6}, {0, 6, 0, 0}, {0, 3, 4, 3}};
    case '9': return {{4, 3, 0, 3}, {0, 3, 0, 0}, {0, 0, 4, 0}, {4, 0, 4, 6}, {4, 6, 0, 6}};
    case '.': return {{1.6f, 5.4f, 2.4f, 5.4f}, {1.6f, 6, 2.4f, 6}};
    case '-': return {{0.5f, 3, 3.5f, 3}};
    case 'm': return {{0, 2, 0, 6}, {0, 2, 4, 2}, {2, 2, 2, 6}, {4, 2, 4, 6}};
    default: return {};
    }
}
} // namespace

std::string RangeRingLabel(float meters)
{
    char text[32];
    std::snprintf(text, sizeof(text), "%.1f m", static_cast<double>(meters));
    return text;
}

std::vector<TransformGizmoLine> RangeRingOverlay(const ViewportCamera& camera,
                                                 const SagaEngine::Math::Vec3& center,
                                                 float meters,
                                                 bool twoDimensional,
                                                 float viewportWidth,
                                                 float viewportHeight,
                                                 float pixelScale)
{
    std::vector<TransformGizmoLine> lines;
    if (!(meters > 0.0f) || !std::isfinite(meters)) return lines;
    const float scale = std::max(1.0f, pixelScale);

    // The ring, as short straight pieces: on the ground in 3D, on the
    // screen's plane in 2D.
    constexpr int kPieces = 96;
    std::vector<std::optional<std::array<float, 2>>> points;
    points.reserve(kPieces + 1);
    for (int at = 0; at <= kPieces; ++at)
    {
        const float turn = 2.0f * kPi * static_cast<float>(at) / kPieces;
        SagaEngine::Math::Vec3 point = center;
        if (twoDimensional)
        {
            point.x += std::cos(turn) * meters;
            point.y += std::sin(turn) * meters;
        }
        else
        {
            point.x += std::cos(turn) * meters;
            point.z += std::sin(turn) * meters;
        }
        points.push_back(WorldToScreen(camera, point, viewportWidth, viewportHeight));
    }
    std::vector<TransformGizmoLine> ring;
    std::optional<std::array<float, 2>> front;
    for (int at = 0; at < kPieces; ++at)
    {
        if (!points[at] || !points[at + 1]) continue;
        ring.push_back({*points[at], *points[at + 1], kAccent, 2.0f * scale});
        // The label sits where the ring comes nearest: lowest on the screen.
        if (!front || (*points[at])[1] > (*front)[1]) front = points[at];
    }
    if (ring.empty()) return lines;
    for (const auto& piece : ring)
        lines.push_back({piece.from, piece.to, kShade, piece.thickness + 2.0f * scale});
    lines.insert(lines.end(), ring.begin(), ring.end());

    // The label: white numbers on an accent box, centred under the ring's front.
    const std::string text = RangeRingLabel(meters);
    const float unit = 1.5f * scale;   // one grid step of a character
    const float advance = 6.0f * unit; // a character and its gap
    const float pad = 7.0f * scale;
    const float textWidth = advance * static_cast<float>(text.size()) - 2.0f * unit;
    const float boxWidth = textWidth + 2.0f * pad;
    const float boxHeight = 6.0f * unit + 2.0f * pad * 0.8f;
    const float left = (*front)[0] - boxWidth / 2.0f;
    const float middle = (*front)[1] + boxHeight / 2.0f + 6.0f * scale;
    // One line as thick as the box fills it.
    lines.push_back({{left, middle}, {left + boxWidth, middle}, kAccent, boxHeight});
    float x = left + pad;
    const float top = middle - 3.0f * unit;
    for (const char c : text)
    {
        for (const auto& stroke : Glyph(c))
            lines.push_back({{x + stroke.x0 * unit, top + stroke.y0 * unit},
                             {x + stroke.x1 * unit, top + stroke.y1 * unit}, kText, 1.25f * scale});
        x += advance;
    }
    return lines;
}

} // namespace SagaEditor
