// SPDX-License-Identifier: MPL-2.0

#include "RuntimeSpeechBubbles.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
namespace DebugDraw = SagaEngine::DebugDraw;
using SagaRuntimeApp::RecordSpeechBubbles;
using SagaRuntimeApp::RuntimeSpeechClock;
using SagaRuntimeApp::RuntimeSpeechLine;
using SagaRuntimeApp::WrapSpeech;

/// Every letter ten pixels wide at a ten pixel line.
DebugDraw::Font EvenFont()
{
    DebugDraw::Font font;
    font.lineHeight = 10.0F;
    for (char32_t code = U' '; code <= U'~'; ++code)
    {
        DebugDraw::Glyph glyph;
        glyph.advance = 10.0F;
        glyph.min = {0.0F, 0.0F};
        glyph.max = {8.0F, 10.0F};
        glyph.uvMax = {1.0F, 1.0F};
        font.glyphs.emplace(code, glyph);
    }
    font.glyphs.emplace(U'\u015F', font.glyphs.at(U's'));
    return font;
}

TEST(RuntimeSpeechBubblesTests, WordsWrapWholeAndLongWordsAreCut)
{
    const auto font = EvenFont();
    EXPECT_EQ(WrapSpeech("hello big world", font, 10.0F, 60.0F, 5),
              (std::vector<std::string>{"hello", "big", "world"}));
    EXPECT_EQ(WrapSpeech("hi there", font, 10.0F, 100.0F, 5),
              (std::vector<std::string>{"hi there"}));
    EXPECT_EQ(WrapSpeech("abcdefghij", font, 10.0F, 40.0F, 5),
              (std::vector<std::string>{"abcd", "efgh", "ij"}));
    EXPECT_EQ(WrapSpeech("one\ntwo", font, 10.0F, 100.0F, 5),
              (std::vector<std::string>{"one", "two"}));
    // A Turkish letter is one letter wide, never cut in two.
    EXPECT_EQ(WrapSpeech("ba\xC5\x9F\xC5\x9F", font, 10.0F, 30.0F, 5),
              (std::vector<std::string>{"ba\xC5\x9F", "\xC5\x9F"}));
    EXPECT_TRUE(WrapSpeech("", font, 10.0F, 100.0F, 5).empty());
}

TEST(RuntimeSpeechBubblesTests, TooManyLinesEndInDots)
{
    const auto lines = WrapSpeech("aa bb cc dd ee", DebugDraw::Font(EvenFont()), 10.0F, 50.0F, 2);
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0], "aa bb");
    EXPECT_EQ(lines[1], "cc...");
}

TEST(RuntimeSpeechBubblesTests, ALineShowsForItsSecondsAndANewLineStartsOver)
{
    RuntimeSpeechClock clock;
    const auto start = RuntimeSpeechClock::Clock::now();
    using std::chrono::milliseconds;
    EXPECT_TRUE(clock.Showing(1, 7, 2.0, start));
    EXPECT_TRUE(clock.Showing(1, 7, 2.0, start + milliseconds(1900)));
    EXPECT_FALSE(clock.Showing(1, 7, 2.0, start + milliseconds(2100)));
    // The same words said again come with a new revision.
    EXPECT_TRUE(clock.Showing(1, 8, 2.0, start + milliseconds(2100)));
    EXPECT_TRUE(clock.Showing(1, 8, 2.0, start + milliseconds(4000)));
    // Zero seconds: until the object says something else.
    EXPECT_TRUE(clock.Showing(2, 1, 0.0, start + std::chrono::hours(1)));
}

TEST(RuntimeSpeechBubblesTests, ABubbleSitsAboveItsPointInsideTheScreen)
{
    const auto font = EvenFont();
    const auto identity = SagaEngine::Math::Mat4::Identity();
    DebugDraw::Recorder recorder;
    ASSERT_TRUE(recorder.BeginFrame(0.0F));
    const std::vector<RuntimeSpeechLine> lines{
        {{0.0F, 0.0F, 0.5F}, "Hello!"},
        // Past the far plane, and off the right of the screen: no bubbles.
        {{0.0F, 0.0F, 2.0F}, "far"},
        {{1.5F, 0.0F, 0.5F}, "off"},
        // At the very top: the bubble is pushed down onto the screen.
        {{-0.5F, 0.99F, 0.5F}, "Up here"},
    };
    EXPECT_EQ(RecordSpeechBubbles(recorder, lines, identity, {800.0F, 600.0F}, font, 1.0F), 2U);
    const auto frame = recorder.Seal();
    ASSERT_EQ(frame->labels.size(), 2U);
    EXPECT_EQ(frame->labels[0].utf8, "Hello!");
    EXPECT_FALSE(frame->labels[0].world);
    // The point is the middle of the screen; the text is above it.
    EXPECT_LT(frame->labels[0].anchor.y, 300.0F);
    EXPECT_GT(frame->labels[0].anchor.x, 300.0F);
    EXPECT_LT(frame->labels[0].anchor.x, 400.0F);
    for (const auto& label : frame->labels)
    {
        EXPECT_GE(label.anchor.y, 0.0F);
        EXPECT_GE(label.anchor.x, 0.0F);
    }
    EXPECT_FALSE(frame->commands.empty());
    for (const auto& command : frame->commands)
    {
        EXPECT_TRUE(command.style.filled);
        EXPECT_EQ(command.style.depth, DebugDraw::Depth::Overlay);
    }
}

TEST(RuntimeSpeechBubblesTests, BubblesGrowWithThePixelRatio)
{
    const auto font = EvenFont();
    const std::vector<RuntimeSpeechLine> lines{{{0.0F, -0.5F, 0.5F}, "Hi"}};
    float heights[2]{};
    for (int i = 0; i < 2; ++i)
    {
        DebugDraw::Recorder recorder;
        ASSERT_TRUE(recorder.BeginFrame(0.0F));
        ASSERT_EQ(RecordSpeechBubbles(recorder, lines, SagaEngine::Math::Mat4::Identity(),
            {1600.0F, 1200.0F}, font, i == 0 ? 1.0F : 2.0F), 1U);
        heights[i] = recorder.Seal()->labels.at(0).height;
    }
    EXPECT_FLOAT_EQ(heights[1], 2.0F * heights[0]);
}

TEST(RuntimeSpeechBubblesTests, TheBuiltInFontStandsInForAMissingOne)
{
    const auto missing = std::filesystem::temp_directory_path() / "saga-no-such-font.ttf";
    const auto notAFont = std::filesystem::temp_directory_path() / "saga-not-a-font.ttf";
    {
        std::ofstream output(notAFont, std::ios::binary);
        output << "this is not a font file at all";
    }
    const std::vector<std::filesystem::path> candidates{missing, notAFont};
    const auto font = SagaRuntimeApp::BuildSpeechFont(candidates, 18.0F);
    std::filesystem::remove(notAFont);
    ASSERT_TRUE(font.has_value());
    EXPECT_TRUE(font->source.empty());
    EXPECT_GT(font->width, 0U);
    EXPECT_EQ(font->rgba.size(), static_cast<std::size_t>(font->width) * font->height * 4U);
    EXPECT_FLOAT_EQ(font->metrics.lineHeight, 18.0F);
    EXPECT_TRUE(font->metrics.glyphs.contains(U'A'));
    // Turkish letters show at least as their plain letters.
    for (const char32_t letter : {U'\u015F', U'\u011F', U'\u0131', U'\u0130', U'\u00E7'})
        EXPECT_TRUE(font->metrics.glyphs.contains(letter)) << static_cast<unsigned>(letter);
    EXPECT_FALSE(SagaRuntimeApp::BuildSpeechFont(candidates, 0.0F).has_value());
}

TEST(RuntimeSpeechBubblesTests, ASystemFontIsUsedWhenThereIsOne)
{
    const auto fonts = SagaRuntimeApp::SystemSpeechFonts();
    ASSERT_FALSE(fonts.empty());
    bool any = false;
    for (const auto& path : fonts) any = any || std::filesystem::exists(path);
    if (!any) GTEST_SKIP() << "This machine has none of the usual system fonts.";
    const auto font = SagaRuntimeApp::BuildSpeechFont(fonts, 24.0F);
    ASSERT_TRUE(font.has_value());
    EXPECT_FALSE(font->source.empty());
    EXPECT_TRUE(font->metrics.glyphs.contains(U'\u011F'));
}

} // namespace
