// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <SagaEngine/DebugDraw/DebugDraw.h>
#include <SagaEngine/DebugDraw/DebugDrawBatch.h>
#include <SagaEngine/Math/Mat4.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaRuntimeApp
{

/// One line an object says this frame, and the point just above the object
/// that its bubble points at.
struct RuntimeSpeechLine
{
    SagaEngine::Math::Vec3 anchor{};
    std::string text;
};

/// Sizes of a bubble in logical pixels; the drawing multiplies them by the
/// window's pixel ratio.
struct RuntimeSpeechStyle
{
    float textHeight = 18.0F;
    float padding = 9.0F;
    float corner = 9.0F;
    float border = 2.0F;
    float tail = 14.0F;
    float maxTextWidth = 220.0F;
    std::size_t maxLines = 5;
};

/// Splits text into lines no wider than maxWidth at the given text height.
/// Words go whole onto the next line; a word wider than a line is cut. A
/// line past maxLines is dropped and the last one ends in "...".
[[nodiscard]] std::vector<std::string> WrapSpeech(std::string_view text,
    const SagaEngine::DebugDraw::Font& font, float height, float maxWidth,
    std::size_t maxLines);

/// Width of one line of text at the given height, in the font's pixels.
[[nodiscard]] float MeasureSpeech(std::string_view text,
    const SagaEngine::DebugDraw::Font& font, float height);

/// Records one bubble per line: a white box with rounded corners above and
/// to the right of the point, a tail down to it and the text inside. A
/// bubble whose point is behind the camera is left out. The box stays inside
/// the canvas. Returns how many bubbles were recorded.
std::size_t RecordSpeechBubbles(SagaEngine::DebugDraw::Recorder& recorder,
    std::span<const RuntimeSpeechLine> lines,
    const SagaEngine::Math::Mat4& viewProjection, SagaEngine::Math::Vec2 canvas,
    const SagaEngine::DebugDraw::Font& font, float pixelRatio,
    const RuntimeSpeechStyle& style = {});

/// Keeps time for what each object says. A new line starts its own clock,
/// so saying the same words again shows them for the whole time again.
class RuntimeSpeechClock
{
public:
    using Clock = std::chrono::steady_clock;
    /// True while a line said with `seconds` (zero: until the next line)
    /// should still show at `now`.
    [[nodiscard]] bool Showing(std::uint64_t entity, std::uint64_t revision,
        double seconds, Clock::time_point now);
    /// Forgets every object, for a new scene.
    void Clear() noexcept { started_.clear(); }

private:
    std::map<std::uint64_t, std::pair<std::uint64_t, Clock::time_point>> started_;
};

/// A font for the bubbles: white pixels with the glyph coverage in alpha.
struct RuntimeSpeechFont
{
    SagaEngine::DebugDraw::Font metrics;
    std::vector<std::uint8_t> rgba;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    /// The font file used; empty for the small built-in font.
    std::filesystem::path source;
};

/// Bakes the first readable font among `candidates`, with the letters of
/// Western and Turkish text, at pixelHeight. A letter the font lacks is shown
/// as its plain Latin letter. With no readable candidate it falls back to a
/// small built-in font. Empty only when nothing could be baked.
[[nodiscard]] std::optional<RuntimeSpeechFont> BuildSpeechFont(
    std::span<const std::filesystem::path> candidates, float pixelHeight);

/// Fonts that come with the operating system, best first.
[[nodiscard]] std::vector<std::filesystem::path> SystemSpeechFonts();

} // namespace SagaRuntimeApp
