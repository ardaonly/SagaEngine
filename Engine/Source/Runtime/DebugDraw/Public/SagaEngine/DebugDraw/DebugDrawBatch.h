// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/DebugDraw/DebugDraw.h"
#include "SagaEngine/Math/Mat4.h"

#include <unordered_map>

namespace SagaEngine::DebugDraw
{
/// Clip-space position and straight-alpha colour for the renderer.
struct Vertex
{
    float x, y, z, w;
    Color color;
};
using Vertices = std::vector<Vertex>;

// Glyph bounds and advances in pixels at the source font's line height.
// UVs refer to an atlas whose alpha channel stores coverage.
struct Glyph
{
    Vec2 min{}, max{}, uvMin{}, uvMax{};
    float advance{};
};

struct Font
{
    float lineHeight{};
    char32_t fallback = U'?';
    std::unordered_map<char32_t, Glyph> glyphs;
};

struct GlyphVertex
{
    Vertex vertex;
    Vec2 uv;
};
using GlyphVertices = std::vector<GlyphVertex>;

struct TextBatches
{
    GlyphVertices tested, hidden, overlay, screen;
    std::size_t Build(const Frame&, const Math::Mat4&, Vec2 canvas, const Font* font,
                      std::size_t remaining);
};

// Independent of the GPU API. Reuse the buffers across frames and cameras.
struct Batches
{
    Vertices tested, hidden, overlay, screen;
    TextBatches text;
    std::size_t dropped{};
    void Build(const Frame& frame, const Math::Mat4& vp,
               std::uint32_t width, std::uint32_t height, const Font* font = nullptr);
};
} // namespace SagaEngine::DebugDraw
