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

TEST(BuiltinThemesTests, TextSizeAndDensityScaleOnlySizesAndSpacing)
{
    const std::string qss =
        "QWidget { color: #111111; font-size: 13px; }\n"
        "QLabel[role=\"kicker\"] { font-size: 11px; font-weight: 700; }\n"
        "QPushButton { padding: 6px 12px; min-height: 18px; }\n"
        "QTabBar::tab { padding: 6px 12px; border-bottom: 2px solid transparent; }";
    EXPECT_EQ(ScaleStyleSheet(qss, 100, "system"), qss);
    const std::string larger = ScaleStyleSheet(qss, 130, "system");
    EXPECT_NE(larger.find("font-size: 17px"), std::string::npos);
    EXPECT_NE(larger.find("font-size: 14px"), std::string::npos);
    EXPECT_NE(larger.find("padding: 6px 12px"), std::string::npos);
    EXPECT_NE(larger.find("min-height: 18px"), std::string::npos);
    EXPECT_NE(larger.find("#111111"), std::string::npos);
    const std::string compact = ScaleStyleSheet(qss, 100, "compact");
    EXPECT_NE(compact.find("padding: 4px 8px"), std::string::npos);
    EXPECT_NE(compact.find("font-size: 13px"), std::string::npos);
    EXPECT_NE(compact.find("border-bottom: 2px"), std::string::npos);
    const std::string roomy = ScaleStyleSheet(qss, 100, "comfortable");
    EXPECT_NE(roomy.find("padding: 8px 16px"), std::string::npos);
    // The real themes keep their flat, square look at every size.
    const std::string theme = ScaleStyleSheet(MakeSwissDarkTheme().stylesheet, 115, "compact");
    EXPECT_EQ(theme.find("border-radius"), std::string::npos);
    EXPECT_NE(theme.find("font-size: 15px"), std::string::npos);
}
} // namespace SagaEditor
