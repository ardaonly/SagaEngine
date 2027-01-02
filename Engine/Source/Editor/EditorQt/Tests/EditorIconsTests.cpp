// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QImage>

#include <filesystem>
#include <set>
#include <string>

namespace SagaEditor
{
namespace
{
QApplication& IconApplication()
{
    if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance()))
        return *existing;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "SagaEditorIconsTests";
    static char* argv[] = {name, nullptr};
    static QApplication application(argc, argv);
    return application;
}

bool HasOpaquePixel(const QIcon& icon, int size)
{
    const QImage image = icon.pixmap(size, size).toImage();
    for (int y = 0; y < image.height(); ++y)
        for (int x = 0; x < image.width(); ++x)
            if (qAlpha(image.pixel(x, y)) > 200)
                return true;
    return false;
}

class EditorIconsTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        (void)IconApplication();
        SetEditorContentRoot(std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor");
    }

    void TearDown() override
    {
        // One test points at missing content; the tests after it share this root.
        SetEditorContentRoot(std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor");
    }
};

TEST_F(EditorIconsTest, EveryIconDrawsOnEverySurface)
{
    for (int value = static_cast<int>(EditorIcon::Add);
         value <= static_cast<int>(EditorIcon::Warning); ++value)
    {
        const auto icon = static_cast<EditorIcon>(value);
        SCOPED_TRACE(EditorIconName(icon));
        for (const auto surface : {EditorIconSurface::Theme, EditorIconSurface::Inverse,
                                   EditorIconSurface::Dark})
            for (const auto color : {EditorIconColor::Category, EditorIconColor::Mono})
                EXPECT_TRUE(HasOpaquePixel(MakeEditorIcon(icon, surface, color), 16));
    }
}

TEST_F(EditorIconsTest, ToolIconsUseTheToneOfTheirSurface)
{
    // The play triangle's outline is #111111 on light and #E6E6E3 on dark.
    const QImage light = MakeEditorIcon(EditorIcon::Play, EditorIconSurface::Theme)
        .pixmap(16, 16).toImage();
    const QImage dark = MakeEditorIcon(EditorIcon::Play, EditorIconSurface::Dark)
        .pixmap(16, 16).toImage();
    ASSERT_FALSE(light.isNull());
    ASSERT_FALSE(dark.isNull());
    const QColor lightEdge = light.pixelColor(4, 8);
    const QColor darkEdge = dark.pixelColor(4, 8);
    EXPECT_LT(lightEdge.lightness(), 80);
    EXPECT_GT(darkEdge.lightness(), 180);
}

TEST_F(EditorIconsTest, LogoDrawsBothHalves)
{
    const QImage logo = MakeSagaLogo(false, 24, 1.0).toImage();
    ASSERT_FALSE(logo.isNull());
    // Left block is near-black, right block is Saga blue.
    EXPECT_LT(logo.pixelColor(4, 19).lightness(), 60);
    EXPECT_EQ(logo.pixelColor(19, 19).name(), QStringLiteral("#1f5eff"));
}

// These show their icon on the card until their picture is drawn.
const std::set<std::string> kPackagesWithoutAPicture{"com.saga.animation", "com.saga.tween", "com.saga.windows"};

TEST_F(EditorIconsTest, EveryBuiltInPackageHasItsPictureInBothThemes)
{
    const auto packages = std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine" / "Distribution" / "Packages";
    int count = 0;
    for (const auto& folder : std::filesystem::directory_iterator(packages))
    {
        if (!folder.is_directory())
            continue;
        const std::string id = folder.path().filename().string();
        if (kPackagesWithoutAPicture.contains(id))
        {
            EXPECT_TRUE(EditorPackageArt(id, false).isNull() && EditorPackageArt(id, true).isNull())
                << id << " has a picture now: take it off the list above.";
            continue;
        }
        for (const bool dark : {false, true})
        {
            const QImage art = EditorPackageArt(id, dark);
            ASSERT_FALSE(art.isNull()) << id << (dark ? " (dark)" : "");
            // Pixel art drawn at twice its size fills the card's 126 px picture.
            EXPECT_EQ(art.size(), QSize(110, 63)) << id;
        }
        EXPECT_NE(EditorPackageArt(id, false).pixelColor(0, 0), EditorPackageArt(id, true).pixelColor(0, 0)) << id;
        ++count;
    }
    EXPECT_GT(count, 5);
}

TEST_F(EditorIconsTest, PackagePictureNamesOnlyAPackage)
{
    EXPECT_TRUE(EditorPackageArt("com.example.unknown", false).isNull());
    EXPECT_TRUE(EditorPackageArt("../Icons/objects/light/world", false).isNull());
    EXPECT_TRUE(EditorPackageArt(".hidden", false).isNull());
    EXPECT_TRUE(EditorPackageArt("", true).isNull());
}

TEST_F(EditorIconsTest, MissingContentGivesEmptyIcons)
{
    SetEditorContentRoot(std::filesystem::path(SAGA_SOURCE_ROOT) / "does-not-exist");
    EXPECT_TRUE(MakeEditorIcon(EditorIcon::Play).isNull());
    EXPECT_TRUE(MakeSagaLogo(true, 24).isNull());
    EXPECT_TRUE(EditorPackageArt("com.saga.physics", false).isNull());
}
} // namespace
} // namespace SagaEditor
