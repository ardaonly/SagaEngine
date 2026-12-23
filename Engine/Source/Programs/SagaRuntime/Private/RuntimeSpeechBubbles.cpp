// SPDX-License-Identifier: MPL-2.0
#include "RuntimeSpeechBubbles.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <system_error>

namespace SagaRuntimeApp
{
namespace
{
namespace DebugDraw = SagaEngine::DebugDraw;
using SagaEngine::Math::Vec2;
using SagaEngine::Math::Vec3;

/// The next character of UTF-8 text, and how many bytes it took.
std::pair<char32_t, std::size_t> NextCharacter(std::string_view text)
{
    const auto first = static_cast<unsigned char>(text.front());
    if (first < 0x80U) return {first, 1};
    const std::size_t tail = first >= 0xF0U ? 3 : first >= 0xE0U ? 2 : first >= 0xC0U ? 1 : 0;
    if (tail == 0 || tail >= text.size()) return {U'\uFFFD', 1};
    char32_t value = first & (0x3FU >> tail);
    for (std::size_t i = 1; i <= tail; ++i)
    {
        const auto next = static_cast<unsigned char>(text[i]);
        if ((next & 0xC0U) != 0x80U) return {U'\uFFFD', i};
        value = (value << 6U) | (next & 0x3FU);
    }
    return {value, tail + 1};
}

float Advance(const DebugDraw::Font& font, const char32_t code)
{
    auto found = font.glyphs.find(code == U'\t' ? U' ' : code);
    if (found == font.glyphs.end()) found = font.glyphs.find(font.fallback);
    return found == font.glyphs.end() ? 0.0F : found->second.advance;
}

/// Cuts a word wider than a line into pieces that fit.
void BreakWord(std::string_view word, const DebugDraw::Font& font, const float height,
    const float maxWidth, std::vector<std::string>& lines)
{
    const float scale = height / font.lineHeight;
    std::string piece;
    float width = 0;
    while (!word.empty())
    {
        const auto [code, size] = NextCharacter(word);
        const float advance = Advance(font, code) * scale;
        if (!piece.empty() && width + advance > maxWidth)
        {
            lines.push_back(std::move(piece));
            piece.clear();
            width = 0;
        }
        piece.append(word.substr(0, size));
        width += advance;
        word.remove_prefix(size);
    }
    if (!piece.empty()) lines.push_back(std::move(piece));
}

void RoundedBox(DebugDraw::Recorder& recorder, const Vec2 min, const Vec2 max, float radius,
    const DebugDraw::Style& style)
{
    radius = std::min({radius, (max.x - min.x) * 0.5F, (max.y - min.y) * 0.5F});
    (void)recorder.Rect2D({min.x + radius, min.y}, {max.x - radius, max.y}, style);
    (void)recorder.Rect2D({min.x, min.y + radius}, {max.x, max.y - radius}, style);
    for (const Vec2 corner : {Vec2{min.x + radius, min.y + radius}, Vec2{max.x - radius, min.y + radius},
                              Vec2{min.x + radius, max.y - radius}, Vec2{max.x - radius, max.y - radius}})
        (void)recorder.Circle2D(corner, radius, style);
}

/// A tail that narrows in steps from the box's bottom edge down to the point.
void Tail(DebugDraw::Recorder& recorder, const float centre, const float top, const float length,
    const float width, const DebugDraw::Style& style)
{
    const int steps = std::max(3, static_cast<int>(std::lround(length / 2.0F)));
    const float step = length / static_cast<float>(steps);
    for (int i = 0; i < steps; ++i)
    {
        const float half = width * 0.5F * (1.0F - static_cast<float>(i) / static_cast<float>(steps));
        // Each step leans a little left, like a comic's tail.
        const float lean = step * static_cast<float>(i) * 0.45F;
        (void)recorder.Rect2D({centre - half - lean, top + step * static_cast<float>(i)},
            {centre + half - lean, top + step * static_cast<float>(i + 1)}, style);
    }
}

bool LooksLikeFont(const std::vector<std::uint8_t>& data)
{
    if (data.size() < 12) return false;
    const auto tag = std::string_view(reinterpret_cast<const char*>(data.data()), 4);
    return tag == std::string_view("\0\1\0\0", 4) || tag == "true" || tag == "OTTO";
}

std::vector<std::uint8_t> ReadFontFile(const std::filesystem::path& path)
{
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error || size < 1024U || size > 32U * 1024U * 1024U) return {};
    std::ifstream input(path, std::ios::binary);
    std::vector<std::uint8_t> data(static_cast<std::size_t>(size));
    if (!input.read(reinterpret_cast<char*>(data.data()), static_cast<std::streamsize>(size)))
        return {};
    return LooksLikeFont(data) ? data : std::vector<std::uint8_t>{};
}

// Letters of Western and Turkish text, and the plain letter each one shows as
// in a font that lacks it.
constexpr std::array<std::pair<char32_t, char32_t>, 28> kPlainLetters{{
    {U'\u00C7', U'C'}, {U'\u00E7', U'c'}, {U'\u011E', U'G'}, {U'\u011F', U'g'},
    {U'\u0130', U'I'}, {U'\u0131', U'i'}, {U'\u00D6', U'O'}, {U'\u00F6', U'o'},
    {U'\u015E', U'S'}, {U'\u015F', U's'}, {U'\u00DC', U'U'}, {U'\u00FC', U'u'},
    {U'\u00C2', U'A'}, {U'\u00E2', U'a'}, {U'\u00CE', U'I'}, {U'\u00EE', U'i'},
    {U'\u00DB', U'U'}, {U'\u00FB', U'u'}, {U'\u00C9', U'E'}, {U'\u00E9', U'e'},
    {U'\u00C8', U'E'}, {U'\u00E8', U'e'}, {U'\u00C1', U'A'}, {U'\u00E1', U'a'},
    {U'\u00D1', U'N'}, {U'\u00F1', U'n'}, {U'\u2026', U'.'}, {U'\u2019', U'\''},
}};
} // namespace

float MeasureSpeech(const std::string_view text, const DebugDraw::Font& font, const float height)
{
    if (!(font.lineHeight > 0)) return 0;
    const float scale = height / font.lineHeight;
    float width = 0;
    auto rest = text;
    while (!rest.empty())
    {
        const auto [code, size] = NextCharacter(rest);
        rest.remove_prefix(size);
        width += Advance(font, code) * scale;
    }
    return width;
}

std::vector<std::string> WrapSpeech(const std::string_view text, const DebugDraw::Font& font,
    const float height, const float maxWidth, const std::size_t maxLines)
{
    std::vector<std::string> lines;
    if (!(font.lineHeight > 0) || !(height > 0) || !(maxWidth > 0) || maxLines == 0) return lines;
    // A line break the game wrote starts a new line too.
    std::size_t start = 0;
    while (start <= text.size())
    {
        const auto end = std::min(text.find('\n', start), text.size());
        auto paragraph = text.substr(start, end - start);
        std::string line;
        while (!paragraph.empty())
        {
            const auto space = paragraph.find(' ');
            const auto word = paragraph.substr(0, space);
            paragraph.remove_prefix(space == std::string_view::npos ? paragraph.size() : space + 1);
            if (word.empty()) continue;
            const auto joined = line.empty() ? std::string(word) : line + " " + std::string(word);
            if (MeasureSpeech(joined, font, height) <= maxWidth)
            {
                line = joined;
                continue;
            }
            if (!line.empty()) lines.push_back(std::move(line));
            line.clear();
            if (MeasureSpeech(word, font, height) <= maxWidth) line = word;
            else
            {
                BreakWord(word, font, height, maxWidth, lines);
                line = std::move(lines.back());
                lines.pop_back();
            }
        }
        if (!line.empty()) lines.push_back(std::move(line));
        start = end + 1;
    }
    if (lines.size() > maxLines)
    {
        lines.resize(maxLines);
        auto& last = lines.back();
        while (!last.empty() && MeasureSpeech(last + "...", font, height) > maxWidth)
        {
            // Drop whole characters from the end.
            auto cut = last.size() - 1;
            while (cut > 0 && (static_cast<unsigned char>(last[cut]) & 0xC0U) == 0x80U) --cut;
            last.resize(cut);
        }
        last += "...";
    }
    return lines;
}

std::size_t RecordSpeechBubbles(DebugDraw::Recorder& recorder,
    const std::span<const RuntimeSpeechLine> lines, const SagaEngine::Math::Mat4& viewProjection,
    const Vec2 canvas, const DebugDraw::Font& font, float pixelRatio,
    const RuntimeSpeechStyle& style)
{
    if (!(canvas.x > 0 && canvas.y > 0) || !(font.lineHeight > 0)) return 0;
    if (!std::isfinite(pixelRatio) || pixelRatio <= 0) pixelRatio = 1.0F;
    const float height = style.textHeight * pixelRatio;
    const float padding = style.padding * pixelRatio;
    const float corner = style.corner * pixelRatio;
    const float border = style.border * pixelRatio;
    const float tail = style.tail * pixelRatio;
    const float margin = 4.0F * pixelRatio;
    const float maxWidth = std::min(style.maxTextWidth * pixelRatio, canvas.x - 2 * (margin + padding));
    if (!(maxWidth > 0)) return 0;

    DebugDraw::Style outline;
    outline.color = {0.16F, 0.18F, 0.22F, 1.0F};
    outline.depth = DebugDraw::Depth::Overlay;
    outline.filled = true;
    auto fill = outline;
    fill.color = {1.0F, 1.0F, 1.0F, 1.0F};
    auto ink = outline;
    ink.color = {0.08F, 0.09F, 0.11F, 1.0F};
    ink.filled = false;

    std::size_t drawn = 0;
    for (const auto& line : lines)
    {
        const auto clip = viewProjection.TransformPointHomogeneous(line.anchor);
        if (!(clip[3] > 0) || !std::isfinite(clip[3]) || clip[2] < 0 || clip[2] > clip[3]) continue;
        const Vec2 point{(0.5F + 0.5F * clip[0] / clip[3]) * canvas.x,
                         (0.5F - 0.5F * clip[1] / clip[3]) * canvas.y};
        if (!std::isfinite(point.x) || !std::isfinite(point.y) || point.x < 0 || point.y < 0 ||
            point.x > canvas.x || point.y > canvas.y) continue;
        const auto wrapped = WrapSpeech(line.text, font, height, maxWidth, style.maxLines);
        if (wrapped.empty()) continue;
        float textWidth = 0;
        for (const auto& text : wrapped) textWidth = std::max(textWidth, MeasureSpeech(text, font, height));
        const float boxWidth = std::max(textWidth + 2 * padding, 2 * corner + 2 * tail);
        const float boxHeight = static_cast<float>(wrapped.size()) * height + 2 * padding;
        // Like a comic: the box sits above the object, its tail near the left.
        Vec2 min{point.x - corner - tail, point.y - tail - boxHeight};
        min.x = std::clamp(min.x, margin, std::max(margin, canvas.x - margin - boxWidth));
        min.y = std::clamp(min.y, margin, std::max(margin, canvas.y - margin - boxHeight));
        const Vec2 max{min.x + boxWidth, min.y + boxHeight};
        const float tailCentre = std::clamp(point.x, min.x + corner + tail * 0.5F,
                                            max.x - corner - tail * 0.5F);
        const float tailLength = std::clamp(point.y - max.y, 0.0F, tail);

        RoundedBox(recorder, min - Vec2{border, border}, max + Vec2{border, border}, corner + border, outline);
        if (tailLength > 0)
            Tail(recorder, tailCentre, max.y, tailLength + border, 1.5F * tail + 2 * border, outline);
        RoundedBox(recorder, min, max, corner, fill);
        if (tailLength > 0)
            Tail(recorder, tailCentre, max.y - border, tailLength + border, 1.5F * tail, fill);
        for (std::size_t i = 0; i < wrapped.size(); ++i)
            (void)recorder.Text2D({min.x + padding, min.y + padding + static_cast<float>(i) * height},
                wrapped[i], ink, height);
        ++drawn;
    }
    return drawn;
}

bool RuntimeSpeechClock::Showing(const std::uint64_t entity, const std::uint64_t revision,
    const double seconds, const Clock::time_point now)
{
    auto [entry, added] = started_.try_emplace(entity, revision, now);
    if (!added && entry->second.first != revision) entry->second = {revision, now};
    if (!(seconds > 0)) return true;
    return std::chrono::duration<double>(now - entry->second.second).count() < seconds;
}

std::optional<RuntimeSpeechFont> BuildSpeechFont(
    const std::span<const std::filesystem::path> candidates, const float pixelHeight)
{
    if (!std::isfinite(pixelHeight) || pixelHeight < 6.0F || pixelHeight > 128.0F) return std::nullopt;
    // Basic Latin, Latin-1, Latin Extended-A (Turkish letters) and the ellipsis.
    static const ImWchar kRanges[] = {0x0020, 0x00FF, 0x0100, 0x017F, 0x2019, 0x2019,
                                      0x2026, 0x2026, 0};
    ImFontAtlas atlas;
    atlas.Flags |= ImFontAtlasFlags_NoMouseCursors;
    std::vector<std::uint8_t> data;
    ImFont* face = nullptr;
    RuntimeSpeechFont result;
    for (const auto& candidate : candidates)
    {
        data = ReadFontFile(candidate);
        if (data.empty()) continue;
        ImFontConfig config;
        config.FontDataOwnedByAtlas = false;
        config.OversampleH = 2;
        config.OversampleV = 1;
        face = atlas.AddFontFromMemoryTTF(data.data(), static_cast<int>(data.size()),
            pixelHeight, &config, kRanges);
        if (face && atlas.Build())
        {
            result.source = candidate;
            break;
        }
        atlas.Clear();
        face = nullptr;
    }
    if (!face)
    {
        ImFontConfig config;
        config.SizePixels = pixelHeight;
        face = atlas.AddFontDefault(&config);
        if (!face || !atlas.Build()) return std::nullopt;
    }
    unsigned char* pixels = nullptr;
    int width = 0;
    int height = 0;
    atlas.GetTexDataAsRGBA32(&pixels, &width, &height);
    if (!pixels || width <= 0 || height <= 0) return std::nullopt;
    result.width = static_cast<std::uint32_t>(width);
    result.height = static_cast<std::uint32_t>(height);
    result.rgba.assign(pixels, pixels + static_cast<std::size_t>(width) * height * 4U);
    result.metrics.lineHeight = face->FontSize;
    result.metrics.fallback = static_cast<char32_t>(face->FallbackChar);
    for (const auto& glyph : face->Glyphs)
    {
        DebugDraw::Glyph out{};
        out.advance = glyph.AdvanceX;
        if (glyph.Visible)
        {
            out.min = {glyph.X0, glyph.Y0};
            out.max = {glyph.X1, glyph.Y1};
            out.uvMin = {glyph.U0, glyph.V0};
            out.uvMax = {glyph.U1, glyph.V1};
        }
        result.metrics.glyphs.emplace(static_cast<char32_t>(glyph.Codepoint), out);
    }
    for (const auto& [letter, plain] : kPlainLetters)
        if (!result.metrics.glyphs.contains(letter))
            if (const auto found = result.metrics.glyphs.find(plain); found != result.metrics.glyphs.end())
            {
                const auto copy = found->second;
                result.metrics.glyphs.emplace(letter, copy);
            }
    if (result.metrics.glyphs.empty() || !(result.metrics.lineHeight > 0)) return std::nullopt;
    return result;
}

std::vector<std::filesystem::path> SystemSpeechFonts()
{
    std::vector<std::filesystem::path> fonts;
#if defined(_WIN32)
    const char* windows = std::getenv("WINDIR");
    const std::filesystem::path folder =
        std::filesystem::path(windows && *windows ? windows : "C:\\Windows") / "Fonts";
    for (const char* name : {"segoeui.ttf", "arial.ttf", "tahoma.ttf", "verdana.ttf"})
        fonts.push_back(folder / name);
#elif defined(__APPLE__)
    for (const char* path : {"/System/Library/Fonts/Supplemental/Arial.ttf", "/Library/Fonts/Arial.ttf",
                             "/System/Library/Fonts/Supplemental/Verdana.ttf",
                             "/System/Library/Fonts/Supplemental/Tahoma.ttf"})
        fonts.emplace_back(path);
#else
    for (const char* path : {"/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
                             "/usr/share/fonts/TTF/DejaVuSans.ttf",
                             "/usr/share/fonts/dejavu/DejaVuSans.ttf",
                             "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                             "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
                             "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                             "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
                             "/usr/share/fonts/liberation-sans/LiberationSans-Regular.ttf"})
        fonts.emplace_back(path);
#endif
    return fonts;
}

} // namespace SagaRuntimeApp
