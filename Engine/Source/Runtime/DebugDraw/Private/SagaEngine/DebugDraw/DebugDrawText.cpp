// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/DebugDraw/DebugDrawBatch.h"

#include <cmath>

namespace SagaEngine::DebugDraw
{
namespace
{
char32_t Next(std::string_view& text)
{
    const auto first = static_cast<unsigned char>(text.front());
    text.remove_prefix(1);
    if (first < 0x80) return first;
    if (first < 0xc2 || first > 0xf4) return 0xfffd;
    const int tail = first < 0xe0 ? 1 : first < 0xf0 ? 2 : 3;
    char32_t value = first & (0x3f >> tail);
    for (int i = 0; i < tail; ++i)
    {
        if (text.empty() || (text.front() & 0xc0) != 0x80) return 0xfffd;
        value = (value << 6) | (text.front() & 0x3f);
        text.remove_prefix(1);
    }
    if ((tail == 2 && value < 0x800) || (tail == 3 && value < 0x10000) ||
        (value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) return 0xfffd;
    return value;
}

bool Finite(Vec2 v) { return std::isfinite(v.x) && std::isfinite(v.y); }

bool Layout(const Label& label, const Math::Mat4& vp, Vec2 canvas, const Font& font,
            GlyphVertices& out, std::size_t available)
{
    Vec2 start{label.anchor.x, label.anchor.y};
    float depth = 0;
    if (label.world)
    {
        const auto p = vp.TransformPointHomogeneous(label.anchor);
        if (!(p[3] > 0 && p[2] >= 0 && p[2] <= p[3]) || !std::isfinite(p[3])) return true;
        start = {(.5f + .5f * p[0] / p[3]) * canvas.x, (.5f - .5f * p[1] / p[3]) * canvas.y};
        depth = p[2] / p[3];
    }
    start.x = std::round(start.x + label.offset.x);
    start.y = std::round(start.y + label.offset.y);
    if (!Finite(start)) return false;
    const float scale = label.height / font.lineHeight;
    auto pen = start;
    std::string_view text = label.utf8;
    while (!text.empty())
    {
        const auto code = Next(text);
        if (code == '\r') continue;
        if (code == '\n') { pen.x = start.x; pen.y += label.height; continue; }
        auto it = font.glyphs.find(code == '\t' ? U' ' : code);
        if (it == font.glyphs.end()) it = font.glyphs.find(font.fallback);
        if (it == font.glyphs.end()) continue;
        const auto& g = it->second;
        const Vec2 a = pen + g.min * scale, b = pen + g.max * scale;
        pen.x += g.advance * scale * (code == '\t' ? 4.f : 1.f);
        if (!Finite(a) || !Finite(b) || !Finite(g.uvMin) || !Finite(g.uvMax)) return false;
        if (b.x <= a.x || b.y <= a.y || b.x <= 0 || b.y <= 0 ||
            a.x >= canvas.x || a.y >= canvas.y) continue;
        if (available < 6) return false;
        available -= 6;
        const auto vertex = [&](float x, float y, float u, float v) -> GlyphVertex {
            return {{2*x/canvas.x - 1, 1 - 2*y/canvas.y, depth, 1, label.style.color}, {u,v}};
        };
        const auto tl = vertex(a.x, a.y, g.uvMin.x, g.uvMin.y);
        const auto tr = vertex(b.x, a.y, g.uvMax.x, g.uvMin.y);
        const auto br = vertex(b.x, b.y, g.uvMax.x, g.uvMax.y);
        const auto bl = vertex(a.x, b.y, g.uvMin.x, g.uvMax.y);
        out.insert(out.end(), {tl,tr,br,tl,br,bl});
    }
    return true;
}
} // namespace

std::size_t TextBatches::Build(const Frame& frame, const Math::Mat4& vp, Vec2 canvas,
                               const Font* font, std::size_t remaining)
{
    tested.clear();
    hidden.clear();
    overlay.clear();
    screen.clear();
    if (!font || !(font->lineHeight > 0) || !std::isfinite(font->lineHeight) ||
        !(canvas.x > 0 && canvas.y > 0)) return frame.labels.size();
    std::size_t dropped = 0;
    for (const auto& label : frame.labels)
    {
        const bool xray = label.world && label.style.depth == Depth::XRay;
        auto& dst = !label.world ? screen : label.style.depth == Depth::Overlay ? overlay : tested;
        const auto first = dst.size();
        const auto passes = xray ? 2u : 1u;
        if (!Layout(label, vp, canvas, *font, dst, remaining / passes))
        {
            dst.resize(first);
            ++dropped;
            continue;
        }
        remaining -= passes * (dst.size() - first);
        if (xray)
            for (auto i = first; i < dst.size(); ++i)
            {
                auto v = dst[i];
                v.vertex.color.a *= .22f;
                hidden.push_back(v);
            }
    }
    return dropped;
}
} // namespace SagaEngine::DebugDraw
