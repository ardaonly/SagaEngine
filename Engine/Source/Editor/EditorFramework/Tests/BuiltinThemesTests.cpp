// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Themes/BuiltinThemes.h"
#include <gtest/gtest.h>
#include <regex>

namespace SagaEditor
{
TEST(BuiltinThemesTests, RetiredThemeNamesMapToSwissThemesOfTheSameBrightness)
{
    EXPECT_EQ(CanonicalThemeName("Light"), "SwissLight");
    EXPECT_EQ(CanonicalThemeName("Dark"), "SwissDark");
    EXPECT_EQ(CanonicalThemeName("Midnight"), "SwissDark");
    EXPECT_EQ(CanonicalThemeName("Nord"), "SwissDark");
    EXPECT_EQ(CanonicalThemeName("SolarizedDark"), "SwissDark");
    EXPECT_EQ(CanonicalThemeName("swisslight"), "SwissLight");
    EXPECT_EQ(CanonicalThemeName("extension.theme.custom"), "extension.theme.custom");
    EXPECT_EQ(CanonicalThemeName("system"), "System");
    EXPECT_STREQ(kDefaultThemeName, "System");
}

TEST(BuiltinThemesTests, SystemSchemeFallsBackToLight)
{
    EXPECT_STREQ(ThemeForSystemColorScheme(SystemColorScheme::Dark), "SwissDark");
    EXPECT_STREQ(ThemeForSystemColorScheme(SystemColorScheme::Light), "SwissLight");
    EXPECT_STREQ(ThemeForSystemColorScheme(SystemColorScheme::Unknown), "SwissLight");
}

TEST(BuiltinThemesTests, StylesheetsFillEveryTokenAndStayFlat)
{
    for (const EditorTheme& theme : {MakeSwissLightTheme(), MakeSwissDarkTheme()})
    {
        SCOPED_TRACE(theme.name);
        EXPECT_TRUE(theme.builtin);
        const std::string& qss = theme.stylesheet;
        ASSERT_FALSE(qss.empty());
        // Every {token} was replaced by a color.
        EXPECT_FALSE(std::regex_search(qss, std::regex(R"(\{[a-zA-Z]+\})")));
        // Square corners, no gradients.
        EXPECT_EQ(qss.find("border-radius"), std::string::npos);
        EXPECT_EQ(qss.find("gradient"), std::string::npos);
        EXPECT_NE(qss.find(ToHex(theme.palette.accent)), std::string::npos);
        EXPECT_NE(qss.find(ToHex(theme.palette.background)), std::string::npos);
    }
}

TEST(BuiltinThemesTests, LightThemeUsesTheGuideColors)
{
    const ColorPalette palette = MakeSwissLightPalette();
    EXPECT_EQ(ToHex(palette.background), "#f4f4f2");
    EXPECT_EQ(ToHex(palette.surface), "#ffffff");
    EXPECT_EQ(ToHex(palette.line), "#dcdcd8");
    EXPECT_EQ(ToHex(palette.text), "#18181b");
    EXPECT_EQ(ToHex(palette.accent), "#1f5eff");
    EXPECT_EQ(ToHex(Color{1, 2, 3, 128}), "#80010203");
}
} // namespace SagaEditor
