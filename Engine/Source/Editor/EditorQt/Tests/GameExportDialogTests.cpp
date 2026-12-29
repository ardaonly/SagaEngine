// SPDX-License-Identifier: MPL-2.0

#include "../Private/SagaEditorQt/Panels/GameExportDialog.h"
#include "SagaEditor/Standalone/StandaloneBuildCoordinator.h"
#include "SagaEditor/Standalone/ExportedGame.h"

#include <QApplication>
#include <QBuffer>
#include <QCheckBox>
#include <QComboBox>
#include <QEventLoop>
#include <QImage>
#include <QListWidget>
#include <QTimer>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QTabWidget>
#include <QSpinBox>
#include <QTreeWidget>
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <memory>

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
    auto* title = dialog.findChild<QLabel*>("exportTitlePreview");
    ASSERT_NE(title, nullptr);
    EXPECT_EQ(title->text(), "Blue Valley");
    auto* tabs = dialog.findChild<QTabWidget*>("exportTabs");
    ASSERT_NE(tabs, nullptr);
    ASSERT_EQ(tabs->count(), 3);
    tabs->setCurrentIndex(1);
    dialog.findChild<QLineEdit*>("exportTitle")->setText("Night Flight");
    EXPECT_EQ(title->text(), "Night Flight");
    auto* version = dialog.findChild<QLineEdit*>("exportVersion");
    version->setText("1.beta");
    EXPECT_FALSE(submit->isEnabled());
    version->setText("2.1.0.5");
    EXPECT_TRUE(submit->isEnabled());
    tabs->setCurrentIndex(0);
    ASSERT_EQ(preview->topLevelItem(0)->childCount(), 2);
    EXPECT_EQ(preview->topLevelItem(0)->child(1)->text(0), "Data");
#ifdef _WIN32
    EXPECT_EQ(preview->topLevelItem(0)->child(0)->text(0), "Blue Valley.exe");
    auto* console = dialog.findChild<QComboBox*>("exportConsole");
    ASSERT_NE(console, nullptr);
    EXPECT_EQ(console->count(), 3);
    EXPECT_EQ(console->currentData().toString(), "OnDemand");
#else
    EXPECT_EQ(preview->topLevelItem(0)->child(0)->text(0), "run");
    EXPECT_EQ(dialog.findChild<QComboBox*>("exportConsole"), nullptr);
#endif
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

TEST(GameExportDialogTests, DistributionUpdatesPreviewAndEnablesOnlyRelevantServerSettings)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Blue Valley", "", false}, std::filesystem::temp_directory_path(), {}};
    int exports = 0;
    GameExportDialog dialog(settings, [&](GameExportSettings& next)
    {
        ++exports;
        EXPECT_EQ(next.options.distribution, GameDistribution::DedicatedServer);
        EXPECT_EQ(next.options.server.port, 28011);
        EXPECT_EQ(next.options.server.maxPlayers, 16);
        EXPECT_EQ(next.options.server.playerRange, 80);
        EXPECT_TRUE(next.options.server.openPort);
        return std::string{};
    }, [] {}, nullptr);
    dialog.open();
    auto* distribution = dialog.findChild<QComboBox*>("exportDistribution");
    auto* tabs = dialog.findChild<QTabWidget*>("exportTabs");
    auto* preview = dialog.findChild<QTreeWidget*>("exportPreview");
    ASSERT_NE(distribution, nullptr);
    ASSERT_EQ(distribution->count(), 4);
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(preview, nullptr);
    auto* folder = preview->topLevelItem(0);
    EXPECT_FALSE(tabs->isTabEnabled(2));
    distribution->setCurrentIndex(distribution->findData(static_cast<int>(GameDistribution::Client)));
    EXPECT_EQ(folder->text(0), "Blue Valley (Client)");
    EXPECT_FALSE(tabs->isTabEnabled(2));
    distribution->setCurrentIndex(distribution->findData(static_cast<int>(GameDistribution::GameAndServer)));
    EXPECT_TRUE(tabs->isTabEnabled(2));
    EXPECT_EQ(folder->text(0), "Blue Valley (Host)");
    auto* forwarding = dialog.findChild<QCheckBox*>("exportOpenPort");
    ASSERT_NE(forwarding, nullptr);
    EXPECT_FALSE(forwarding->isChecked());
    forwarding->setChecked(true);
    dialog.findChild<QSpinBox*>("exportServerPort")->setValue(28011);
    dialog.findChild<QSpinBox*>("exportMaxPlayers")->setValue(16);
    dialog.findChild<QSpinBox*>("exportPlayerRange")->setValue(80);
    distribution->setCurrentIndex(distribution->findData(static_cast<int>(GameDistribution::DedicatedServer)));
    EXPECT_EQ(folder->text(0), "Blue Valley (Server)");
#ifdef _WIN32
    EXPECT_EQ(folder->child(0)->text(0), "Blue Valley Server.exe");
#else
    EXPECT_EQ(folder->child(0)->text(0), "start-server");
#endif
    dialog.findChild<QPushButton*>("exportSubmit")->click();
    EXPECT_EQ(exports, 1);
    dialog.Finish({});
}

TEST(GameExportDialogTests, KeepsConsoleAndArchiveChoicesSeparateWhileSwitchingProfiles)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Blue Valley", "", true}, std::filesystem::temp_directory_path(), {}};
    GameExportDialog dialog(settings, [](GameExportSettings&) { return std::string{}; }, [] {}, nullptr);
    dialog.open();
    auto* mode = dialog.findChild<QComboBox*>("exportMode");
    auto* zip = dialog.findChild<QCheckBox*>("exportZip");
    auto* preview = dialog.findChild<QTreeWidget*>("exportPreview");
    ASSERT_NE(mode, nullptr);
    ASSERT_NE(zip, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_EQ(mode->count(), 2);
    EXPECT_EQ(mode->currentData().toInt(), static_cast<int>(GameExportMode::Release));
    auto* pack = dialog.findChild<QCheckBox*>("exportPackContent");
    ASSERT_NE(pack, nullptr);
    EXPECT_TRUE(pack->isChecked());
    pack->setChecked(false);
    const auto originalLauncher = preview->topLevelItem(0)->child(0)->text(0);
    zip->setChecked(false);
    mode->setCurrentIndex(mode->findData(static_cast<int>(GameExportMode::Development)));
    EXPECT_FALSE(zip->isChecked());
    EXPECT_EQ(preview->topLevelItem(0)->text(0), "Blue Valley (Dev)");
    EXPECT_EQ(preview->topLevelItem(0)->child(0)->text(0), originalLauncher);
    EXPECT_FALSE(pack->isChecked());
    pack->setChecked(true);
    zip->setChecked(true);
    EXPECT_EQ(preview->topLevelItem(1)->text(0), "Blue Valley (Dev).zip");
#ifdef _WIN32
    auto* console = dialog.findChild<QComboBox*>("exportConsole");
    ASSERT_NE(console, nullptr);
    EXPECT_EQ(console->currentData().toString(), "Always");
    console->setCurrentIndex(console->findData(QStringLiteral("Disabled")));
#endif
    mode->setCurrentIndex(mode->findData(static_cast<int>(GameExportMode::Release)));
    EXPECT_EQ(preview->topLevelItem(0)->text(0), "Blue Valley");
    EXPECT_FALSE(zip->isChecked());
    EXPECT_FALSE(pack->isChecked());
#ifdef _WIN32
    EXPECT_EQ(console->currentData().toString(), "OnDemand");
#endif
    mode->setCurrentIndex(mode->findData(static_cast<int>(GameExportMode::Development)));
    EXPECT_TRUE(zip->isChecked());
    EXPECT_TRUE(pack->isChecked());
#ifdef _WIN32
    EXPECT_EQ(console->currentData().toString(), "Disabled");
#endif
    dialog.reject();
}

#ifdef _WIN32
TEST(GameExportDialogTests, RestoresAndRemovesIconWithoutSavingBeforeExport)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Demo", "", false}, std::filesystem::temp_directory_path(), {}};
    QImage image(256, 256, QImage::Format_RGBA8888);
    image.fill(Qt::green);
    QBuffer buffer;
    ASSERT_TRUE(buffer.open(QIODevice::WriteOnly));
    ASSERT_TRUE(image.save(&buffer, "PNG"));
    settings.options.identity.iconPng = buffer.data().toBase64().toStdString();
    int starts = 0;
    GameExportDialog dialog(settings, [&](GameExportSettings& next)
    {
        ++starts;
        EXPECT_TRUE(next.options.identity.iconPng.empty());
        return std::string{};
    }, [] {}, nullptr);
    dialog.open();
    auto* submit = dialog.findChild<QPushButton*>("exportSubmit");
    auto* remove = dialog.findChild<QPushButton*>("exportRemoveIcon");
    ASSERT_NE(submit, nullptr);
    ASSERT_NE(remove, nullptr);
    ASSERT_TRUE(submit->isEnabled());
    ASSERT_TRUE(remove->isEnabled());
    remove->click();
    EXPECT_FALSE(remove->isEnabled());
    EXPECT_EQ(starts, 0);
    EXPECT_FALSE(settings.options.identity.iconPng.empty());
    submit->click();
    EXPECT_EQ(starts, 1);
    dialog.Finish({});
}
#endif

bool WaitForChecks(const std::function<bool()>& done)
{
    if (done()) return true;
    QEventLoop loop;
    QTimer timer;
    QObject::connect(&timer, &QTimer::timeout, &loop, [&] { if (done()) loop.quit(); });
    timer.start(10);
    QTimer::singleShot(5000, &loop, &QEventLoop::quit);
    loop.exec();
    return done();
}

TEST(GameExportDialogTests, RechecksBeforeSavingAndOnlyErrorsBlockExport)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Demo", "", false}, std::filesystem::temp_directory_path(), {}};
    const auto missing = std::make_shared<std::atomic_bool>(false);
    int starts = 0;
    GameExportDialog dialog(settings, [&](GameExportSettings&) { ++starts; return std::string{}; },
        [] {}, nullptr, [missing](const GameExportSettings&)
        {
            GameExportReport report;
            if (missing->load())
                report.checks.push_back({GameExportSeverity::Error, "Runtime", "Missing runtime.", {}});
            else
                report.checks.push_back({GameExportSeverity::Warning, "Tools", "Managed fallback.", {}});
            return report;
        });
    dialog.open();
    auto* tabs = dialog.findChild<QTabWidget*>("exportTabs");
    auto* checks = dialog.findChild<QListWidget*>("exportChecks");
    auto* retry = dialog.findChild<QPushButton*>("exportRecheck");
    auto* submit = dialog.findChild<QPushButton*>("exportSubmit");
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(checks, nullptr);
    ASSERT_NE(retry, nullptr);
    ASSERT_NE(submit, nullptr);
    ASSERT_EQ(tabs->count(), 4);
    tabs->setCurrentIndex(3);
    EXPECT_FALSE(submit->isEnabled());
    ASSERT_TRUE(WaitForChecks([&] { return submit->isEnabled(); }));
    ASSERT_EQ(checks->count(), 1);
    EXPECT_TRUE(checks->item(0)->text().contains("Managed fallback"));
    missing->store(true);
    auto* run = dialog.findChild<QPushButton*>("exportAndRun");
    ASSERT_NE(run, nullptr);
    EXPECT_TRUE(run->isEnabled());
    run->click();
    ASSERT_TRUE(WaitForChecks([&] { return retry->isEnabled(); }));
    EXPECT_FALSE(submit->isEnabled());
    EXPECT_FALSE(run->isEnabled());
    EXPECT_EQ(starts, 0);
    ASSERT_EQ(checks->count(), 1);
    EXPECT_TRUE(checks->item(0)->text().contains("Missing runtime"));
    missing->store(false);
    retry->click();
    ASSERT_TRUE(WaitForChecks([&] { return submit->isEnabled(); }));
    submit->click();
    submit->click();
    ASSERT_TRUE(WaitForChecks([&] { return starts > 0; }));
    EXPECT_EQ(starts, 1);
    dialog.Finish({});
}

TEST(GameExportDialogTests, IgnoresAnObsoleteCheckAfterEditingTheDestination)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Before", "", false}, std::filesystem::temp_directory_path(), {}};
    auto started = std::make_shared<std::atomic_bool>(false);
    auto release = std::make_shared<std::promise<void>>();
    auto gate = release->get_future().share();
    GameExportDialog dialog(settings, [](GameExportSettings&) { return std::string{}; },
        [] {}, nullptr, [started, gate](const GameExportSettings& draft)
        {
            const bool old = draft.options.gameName == "Before";
            if (old)
            {
                started->store(true);
                (void)gate.wait_for(std::chrono::seconds(5));
            }
            GameExportReport report;
            report.checks.push_back({old ? GameExportSeverity::Passed : GameExportSeverity::Error,
                                     "Folder", draft.options.gameName, {}});
            return report;
        });
    dialog.open();
    ASSERT_TRUE(WaitForChecks([&] { return started->load(); }));
    dialog.findChild<QLineEdit*>("exportGameName")->setText("After");
    release->set_value();
    auto* retry = dialog.findChild<QPushButton*>("exportRecheck");
    ASSERT_NE(retry, nullptr);
    ASSERT_TRUE(WaitForChecks([&] { return retry->isEnabled(); }));
    EXPECT_FALSE(dialog.findChild<QPushButton*>("exportSubmit")->isEnabled());
    auto* rows = dialog.findChild<QListWidget*>("exportChecks");
    ASSERT_EQ(rows->count(), 1);
    EXPECT_TRUE(rows->item(0)->text().contains("After"));
    dialog.reject();
}

TEST(GameExportDialogTests, PlainExportPreservesSettingsAndNeverRunsAutomatically)
{
    EnsureExportApplication();
    GameExportSettings settings{{"Demo", "", false}, std::filesystem::temp_directory_path(), {}};
    GameExportDialog dialog(settings, [](GameExportSettings&) { return std::string{}; }, [] {}, nullptr);
    dialog.open();
    dialog.findChild<QLineEdit*>("exportGameName")->setText("First Game");
    dialog.findChild<QPushButton*>("exportSubmit")->click();
    ExportedGame game;
    game.title = "First Game";
    game.zip = settings.exportsRoot / "First Game.zip";
    dialog.Complete(game);
    ASSERT_TRUE(dialog.isVisible());
    ASSERT_NE(dialog.findChild<QPushButton*>("exportOpenArchive"), nullptr);
    EXPECT_TRUE(dialog.findChild<QPushButton*>("exportRun")->isEnabled());
    EXPECT_FALSE(dialog.findChild<QPushButton*>("exportStop")->isEnabled());
    EXPECT_FALSE(dialog.findChild<QPushButton*>("exportOpenReports")->isEnabled());
    dialog.findChild<QPushButton*>("exportBack")->click();
    EXPECT_TRUE(dialog.findChild<QPushButton*>("exportSubmit")->isEnabled());
    EXPECT_EQ(dialog.findChild<QLineEdit*>("exportGameName")->text(), "First Game");
}

TEST(GameExportDialogTests, RunRequiresACompleteExportAndAsksForAClientDestination)
{
    EnsureExportApplication();
    for (int scenario : {0, 1, 2, 3})
    {
        GameExportSettings settings{{"Demo", "", false}, std::filesystem::temp_directory_path(), {}};
        GameExportDialog dialog(settings, [](GameExportSettings&) { return std::string{}; }, [] {}, nullptr);
        dialog.open();
        auto* automatic = dialog.findChild<QPushButton*>("exportAndRun");
        ASSERT_NE(automatic, nullptr);
        automatic->click();
        EXPECT_FALSE(automatic->isEnabled());
        ExportedGame game;
        if (scenario == 1) game.zipProblem = "Disk full";
        if (scenario == 2) game.cancelled = true;
        if (scenario == 3) game.distribution = GameDistribution::Client;
        dialog.Complete(game);
        auto* run = dialog.findChild<QPushButton*>("exportRun");
        ASSERT_NE(run, nullptr);
        if (scenario == 0)
        {
            EXPECT_FALSE(run->isEnabled());
            ASSERT_TRUE(WaitForChecks([&] { return run->isEnabled(); }));
            EXPECT_TRUE(dialog.findChild<QLabel*>("exportRunStatus")->text().contains("missing"));
        }
        else EXPECT_TRUE(run->isEnabled());
        if (scenario == 1)
        {
            EXPECT_NE(dialog.findChild<QLabel*>("exportZipProblem"), nullptr);
            EXPECT_EQ(dialog.findChild<QPushButton*>("exportOpenArchive"), nullptr);
        }
        if (scenario == 3) EXPECT_NE(dialog.findChild<QLineEdit*>("exportRunAddress"), nullptr);
        dialog.findChild<QPushButton*>("exportClose")->click();
        EXPECT_FALSE(dialog.isVisible());
    }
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
        EXPECT_EQ(options.options.identity.title, "Demo Window");
        EXPECT_EQ(options.options.identity.company, "North Studio");
        EXPECT_EQ(options.options.identity.version, "2.0.3");
#ifdef _WIN32
        EXPECT_EQ(options.options.consoleMode, "Always");
#endif
        return starts == 1 ? std::string("Profile changed") : std::string{};
    }, [&] { ++stops; }, nullptr);
    dialog.open();
    dialog.findChild<QLineEdit*>("exportLauncher")->setText("Launch");
    dialog.findChild<QLineEdit*>("exportTitle")->setText("Demo Window");
    dialog.findChild<QLineEdit*>("exportCompany")->setText("North Studio");
    dialog.findChild<QLineEdit*>("exportVersion")->setText("2.0.3");
#ifdef _WIN32
    auto* console = dialog.findChild<QComboBox*>("exportConsole");
    ASSERT_NE(console, nullptr);
    console->setCurrentIndex(console->findData(QStringLiteral("Always")));
#endif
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
