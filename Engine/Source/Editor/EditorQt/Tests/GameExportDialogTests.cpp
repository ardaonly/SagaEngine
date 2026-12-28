// SPDX-License-Identifier: MPL-2.0

#include "../Private/SagaEditorQt/Panels/GameExportDialog.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"

#include <QApplication>
#include <QCheckBox>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTreeWidget>
#include <gtest/gtest.h>

namespace SagaEditor::Tests
{
namespace
{
void EnsureExportApplication()
{
    if (QCoreApplication::instance()) return;
    qputenv("QT_QPA_PLATFORM", "offscreen");
    static int argc = 1;
    static char name[] = "SagaExportTests";
    static char* argv[] = {name, nullptr};
    static QApplication app(argc, argv);
}

TEST(GameExportDialogTests, OpensPreviewsAndClosesWithoutStartingOrSaving)
{
    EnsureExportApplication();
    int calls = 0;
    GameExportSettings settings{{"My game 12", "", true}, std::filesystem::temp_directory_path(), {}};
    GameExportDialog dialog(settings,
        [&](GameExportSettings&) { ++calls; return std::string{}; }, [&] { ++calls; }, nullptr);
    dialog.open();
    auto* preview = dialog.findChild<QTreeWidget*>("exportPreview");
    auto* submit = dialog.findChild<QPushButton*>("exportSubmit");
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(submit, nullptr);
    ASSERT_EQ(preview->topLevelItemCount(), 2);
    EXPECT_TRUE(submit->isEnabled());
    auto* name = dialog.findChild<QLineEdit*>("exportGameName");
    name->setText("../escape");
    EXPECT_FALSE(submit->isEnabled());
    name->setText("Blue Valley");
    EXPECT_EQ(preview->topLevelItem(0)->text(0), "Blue Valley");
    EXPECT_EQ(preview->topLevelItem(1)->text(0), "Blue Valley.zip");
    auto* file = dialog.findChild<QLineEdit*>("exportLauncher");
    file->setText("Join");
    EXPECT_FALSE(submit->isEnabled());
    file->setText("Start Here");
    EXPECT_TRUE(submit->isEnabled());
    EXPECT_EQ(preview->topLevelItem(0)->child(0)->text(0),
              QString::fromStdString(GameLauncherFile("Start Here").string()));
    dialog.findChild<QCheckBox*>("exportZip")->setChecked(false);
    EXPECT_TRUE(preview->topLevelItem(1)->isHidden());
    dialog.reject();
    EXPECT_EQ(calls, 0);
}

TEST(GameExportDialogTests, BlocksDuplicateStartsAndAllowsRetryAfterCancel)
{
    EnsureExportApplication();
    int starts = 0, stops = 0;
    GameExportSettings settings{{"Demo", "", false}, std::filesystem::temp_directory_path(), {}};
    GameExportDialog dialog(settings, [&](GameExportSettings& options)
    {
        ++starts;
        EXPECT_FALSE(options.options.createZip);
        EXPECT_EQ(options.options.launcherName, "Launch");
        return starts == 1 ? std::string("Profile changed") : std::string{};
    }, [&] { ++stops; }, nullptr);
    dialog.open();
    dialog.findChild<QLineEdit*>("exportLauncher")->setText("Launch");
    auto* submit = dialog.findChild<QPushButton*>("exportSubmit");
    auto* status = dialog.findChild<QLabel*>("exportStatus");
    auto* bar = dialog.findChild<QProgressBar*>();
    submit->click();
    EXPECT_EQ(status->text(), "Profile changed");
    submit->click();
    submit->click();
    EXPECT_EQ(starts, 2);
    dialog.UpdateProgress({StandaloneBuildState::Materializing, 2, 5, "Copying"});
    EXPECT_EQ(bar->value(), 2);
    EXPECT_EQ(bar->maximum(), 5);
    EXPECT_EQ(status->text(), "Copying");
    dialog.close();
    dialog.reject();
    EXPECT_EQ(stops, 1);
    EXPECT_TRUE(dialog.isVisible());
    dialog.Finish("Export cancelled.");
    EXPECT_TRUE(submit->isEnabled());
    submit->click();
    dialog.Finish({});
    EXPECT_EQ(starts, 3);
    EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_FALSE(dialog.isVisible());
}
} // namespace
} // namespace SagaEditor::Tests
