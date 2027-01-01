// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Panels/PackagesPanel.h"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTabBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QWidget>
#include <gtest/gtest.h>

#include <memory>

namespace
{
/// Everything the details column says, its tooltips included.
QString Details(QWidget* preview)
{
    QString text;
    for (auto* label : preview->findChildren<QLabel*>())
        if (!label->isHidden()) text += label->text() + '\n';
    for (auto* each : preview->findChildren<QWidget*>())
        if (!each->toolTip().isEmpty()) text += each->toolTip() + '\n';
    return text;
}

TEST(PackageBrowserTests, SearchesDisabledBlockApisWithoutEnablingSiblingModules)
{
    int argc = 1;
    char name[] = "PackageBrowserTests";
    char* argv[] = {name, nullptr};
    std::unique_ptr<QApplication> app;
    if (!QApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QApplication>(argc, argv);
    }
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"test",
      "modules":[
        {"packageId":"com.saga.physics","version":"1","module":"physics.highlevel",
         "enabled":false,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["physics"],"blocksSurfaces":[],"previewBlockApiIds":["ScriptPhysics.Jump"],
         "capabilities":["World.Physics.ReadWrite"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"com.saga.physics","version":"1","module":"physics.lowlevel",
         "enabled":true,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["bodies"],"blocksSurfaces":[],"capabilities":["Physics"],
         "license":"MPL-2.0","trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
      ]})", diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    std::unique_ptr<QWidget> widget;
    SagaEditor::PackagesPanel panel;
    widget.reset(panel.Widget());
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    panel.OnInit();
    auto* search = widget->findChild<QLineEdit*>("PackageSearch");
    auto* tabs = widget->findChild<QTabBar*>("PackageTabs");
    auto* kinds = widget->findChild<QListWidget*>("PackageKinds");
    auto* browser = widget->findChild<QListWidget*>("PackageBrowser");
    auto* preview = widget->findChild<QWidget*>("PackagePreview");
    auto* description = widget->findChild<QLabel*>("PackageDescription");
    auto* access = widget->findChild<QLabel*>("PackageAccess");
    auto* count = widget->findChild<QLabel*>("PackageCount");
    auto* change = widget->findChild<QPushButton*>("PackageChangeButton");
    ASSERT_NE(search, nullptr);
    ASSERT_NE(tabs, nullptr);
    ASSERT_NE(kinds, nullptr);
    ASSERT_NE(description, nullptr);
    ASSERT_NE(access, nullptr);
    ASSERT_NE(count, nullptr);
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(change, nullptr);
    auto* rescan = widget->findChild<QPushButton*>("PackageRescan");
    auto* warnings = widget->findChild<QLabel*>("PackageLocalWarnings");
    ASSERT_NE(rescan, nullptr);
    ASSERT_NE(warnings, nullptr);
    EXPECT_FALSE(rescan->isEnabled()); // No controller attached.
    ASSERT_EQ(browser->count(), 1) << "high and low level are one package";
    EXPECT_EQ(count->text(), "1 package");
    ASSERT_EQ(kinds->count(), 2) << "packages are C# libraries; blocks are one way to use them";
    kinds->setCurrentRow(1); // Local data
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(description->text().contains("package.json"));
    kinds->setCurrentRow(0);
    search->setText("  jUMP ");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(Details(preview).contains("ScriptPhysics.Jump"));
    const auto blocks = preview->findChildren<QLabel*>("PackageBlock");
    ASSERT_EQ(blocks.size(), 1);
    EXPECT_EQ(blocks.front()->text(), "Jump") << "a block reads as words";
    EXPECT_EQ(access->text(), "Pushes objects and reads what they touch.");
    EXPECT_TRUE(Details(preview).contains("1 BLOCK"));
    EXPECT_TRUE(Details(preview).contains("in the Code Box under Physics"));
    EXPECT_TRUE(Details(preview).contains("World.Physics.ReadWrite"));
    EXPECT_FALSE(Details(preview).contains("No network or file access requested."))
        << "a creator hears about access only when it reaches outside the game";
    EXPECT_TRUE(widget->findChild<QLabel*>("PackageInfo")->isHidden()) << "ids wait for technical details";
    EXPECT_TRUE(widget->findChild<QLabel*>("PackageVersion")->isHidden());
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_FALSE(change->isEnabled()); // No transaction controller attached.
    const auto* item = browser->currentItem();
    ASSERT_NE(item, nullptr);
    panel.Refresh();
    EXPECT_EQ(browser->currentItem(), item);
    tabs->setCurrentIndex(1); // In project: its low level is.
    ASSERT_EQ(browser->count(), 1);
    search->setText("no such block");
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(description->text().isEmpty());
    EXPECT_TRUE(preview->findChildren<QLabel*>("PackageBlock").isEmpty());
    EXPECT_TRUE(change->isHidden());
    search->clear();
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(Details(preview).contains("physics.lowlevel"));
    EXPECT_EQ(change->text(), "Add to project") << "the high level is not in the project yet";
    const auto lowButtons = preview->findChildren<QPushButton*>("PackageDeeperChange");
    ASSERT_EQ(lowButtons.size(), 1) << "low level that is on shows open";
    EXPECT_EQ(lowButtons.front()->text(), "Turn off low level");
    tabs->setCurrentIndex(0);
    search->setText("highlevel");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(Details(preview).contains("physics.highlevel"));
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_EQ(change->property("kind").toString(), "accent") << "adding is the page's main action";
    EXPECT_FALSE(catalog.Modules().front().enabled);
    EXPECT_TRUE(catalog.Modules().front().blocksSurfaces.empty());
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:data","generationId":"local",
      "diagnostics":[{"code":"Package.Inspect.LocalSkipped","severity":"Warning",
        "path":"Packages/org.example.invalid/package.json","message":"Invalid metadata"}],
      "modules":[
        {"packageId":"org.example.movement","version":"1.2.0","module":"player",
         "enabled":true,"runtimeReadiness":"DataOnly","artifactKinds":["localData"],
         "apiSurfaces":[],"blocksSurfaces":[],"capabilities":[],"license":"MIT",
         "localSourceHash":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
         "trust":"ProjectLocalData","origin":"local:Packages/org.example.movement","offline":true},
        {"packageId":"org.example.movement","version":"1.2.0","module":"vehicle",
         "enabled":false,"runtimeReadiness":"DataOnly","artifactKinds":["localData"],
         "apiSurfaces":[],"blocksSurfaces":[],"capabilities":[],"license":"MIT",
         "localSourceHash":"sha256:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
         "trust":"ProjectLocalData","origin":"local:Packages/org.example.movement","offline":true}
      ]})", diagnostic)) << diagnostic;
    panel.Refresh();
    EXPECT_EQ(browser->count(), 0); // Nothing new matches the search.
    search->clear();
    tabs->setCurrentIndex(1);
    kinds->setCurrentRow(0);
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(Details(preview).contains("local:Packages/org.example.movement"));
    EXPECT_TRUE(Details(preview).contains("MIT"));
    EXPECT_EQ(change->text(), "Review removal");
    EXPECT_TRUE(warnings->text().contains("org.example.invalid"));
    tabs->setCurrentIndex(0);
    kinds->setCurrentRow(1);
    ASSERT_EQ(browser->count(), 2);
    search->setText("vehicle");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_TRUE(Details(preview).contains("package.json"));
    EXPECT_FALSE(change->isEnabled());

    panel.SetCatalog(nullptr);
    panel.Refresh();
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(description->text().isEmpty());
    panel.OnShutdown();
}

TEST(PackageBrowserTests, ABlockedRemovalListsEachScriptBesideThePackage)
{
    int argc = 1;
    char name[] = "PackageBrowserTests";
    char* argv[] = {name, nullptr};
    std::unique_ptr<QApplication> app;
    if (!QApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QApplication>(argc, argv);
    }
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"test",
      "modules":[
        {"packageId":"example.tween","version":"1.0.0","module":"tween.highlevel",
         "enabled":true,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["tween"],"blocksSurfaces":[],"previewBlockApiIds":["Tween.MoveTo"],
         "capabilities":["World.Transform.ReadWrite"],"license":"MIT",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"com.saga.physics","version":"1","module":"physics.highlevel",
         "enabled":false,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["physics"],"blocksSurfaces":[],"capabilities":[],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
      ]})", diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    std::unique_ptr<QWidget> widget;
    SagaEditor::PackagesPanel panel;
    widget.reset(panel.Widget());
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    std::vector<std::pair<std::string, int>> opened;
    panel.SetOpenSourceHandler([&](const std::string& path, int line) { opened.emplace_back(path, line); });
    panel.OnInit();
    auto* browser = widget->findChild<QListWidget*>("PackageBrowser");
    auto* removal = widget->findChild<QWidget*>("PackageRemovalReview");
    auto* title = widget->findChild<QLabel*>("PackageRemovalTitle");
    auto* table = widget->findChild<QTreeWidget*>("PackageUsageTable");
    auto* review = widget->findChild<QPushButton*>("PackageReviewReferences");
    auto* keep = widget->findChild<QPushButton*>("PackageKeep");
    auto* remove = widget->findChild<QPushButton*>("PackageRemoveBlocked");
    ASSERT_TRUE(browser && removal && title && table && review && keep && remove);
    const auto pick = [&](const char* name)
    {
        const auto found = browser->findItems(QString::fromLatin1(name), Qt::MatchExactly);
        ASSERT_EQ(found.size(), 1);
        browser->setCurrentItem(found.front());
    };
    pick("Tween");
    EXPECT_TRUE(removal->isHidden()) << "nothing to review before a removal is tried";

    SagaEditor::PackageTransactionReview blocked;
    blocked.operation = SagaEditor::PackageModuleOperation::Disable;
    blocked.packageId = "example.tween";
    blocked.module = "tween.highlevel";
    blocked.blocked = true;
    SagaEditor::PackageUsageLocation lift;
    lift.sourcePath = "Scripts/LiftPlatform.cs";
    lift.startLine = 24;
    lift.apiId = "Tween.MoveTo";
    lift.module = "tween.highlevel";
    lift.documentationId = "M:Tween.MoveTo(Vector3,float)";
    auto camera = lift;
    camera.sourcePath = "Scripts/CameraRig.cs";
    camera.startLine = 58;
    camera.apiId = "Tween.RotateBy";
    blocked.usageLocations = {lift, camera};
    panel.ShowRemovalReview(blocked);
    ASSERT_FALSE(removal->isHidden());
    EXPECT_EQ(title->text(), "2 scripts still use Tween");
    ASSERT_EQ(table->topLevelItemCount(), 2);
    EXPECT_EQ(table->topLevelItem(0)->text(0), "LiftPlatform.cs  /  24");
    EXPECT_EQ(table->topLevelItem(0)->text(1), "tween.highlevel");
    EXPECT_EQ(table->topLevelItem(0)->text(2), "Move to");
    EXPECT_EQ(table->topLevelItem(1)->text(2), "Rotate by");
    EXPECT_FALSE(remove->isEnabled()) << "removal waits until no script uses it";

    auto* open = qobject_cast<QToolButton*>(table->itemWidget(table->topLevelItem(1), 3));
    ASSERT_NE(open, nullptr);
    open->click();
    review->click();
    ASSERT_EQ(opened.size(), 2u);
    EXPECT_EQ(opened[0], std::make_pair(std::string("Scripts/CameraRig.cs"), 58));
    EXPECT_EQ(opened[1], std::make_pair(std::string("Scripts/LiftPlatform.cs"), 24));

    pick("Physics");
    EXPECT_TRUE(removal->isHidden()) << "the review belongs to the package it is about";
    pick("Tween");
    EXPECT_FALSE(removal->isHidden());
    keep->click();
    EXPECT_TRUE(removal->isHidden());
    panel.OnShutdown();
}

TEST(PackageBrowserTests, TechnicalDetailsGroupPackagesAndSplitOneIntoPages)
{
    int argc = 1;
    char name[] = "PackageBrowserTests";
    char* argv[] = {name, nullptr};
    std::unique_ptr<QApplication> app;
    if (!QApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QApplication>(argc, argv);
    }
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"test",
      "modules":[
        {"packageId":"example.tween","version":"1.0.0","module":"tween.highlevel",
         "enabled":true,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["tween"],"blocksSurfaces":[],"previewBlockApiIds":["Tween.MoveTo"],
         "capabilities":[],"license":"MIT","trust":"ProjectDependency","origin":"example","offline":true},
        {"packageId":"com.saga.physics","version":"0.0.11","module":"physics.highlevel",
         "enabled":false,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["physics"],"blocksSurfaces":[],"capabilities":[],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"com.saga.physics","version":"0.0.11","module":"physics.lowlevel",
         "enabled":true,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["bodies"],"blocksSurfaces":[],"capabilities":[],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true}
      ]})", diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    std::unique_ptr<QWidget> widget;
    SagaEditor::PackagesPanel panel;
    widget.reset(panel.Widget());
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    panel.SetOpenSourceHandler([](const std::string&, int) {});
    panel.OnInit();
    panel.SetTechnicalDetails(true);
    auto* browser = widget->findChild<QListWidget*>("PackageBrowser");
    auto* count = widget->findChild<QLabel*>("PackageCount");
    auto* identity = widget->findChild<QLabel*>("PackageIdentity");
    auto* pages = widget->findChild<QTabBar*>("PackageDetailTabs");
    auto* overview = widget->findChild<QWidget*>("PackageOverviewPage");
    auto* modules = widget->findChild<QTreeWidget*>("PackageModuleList");
    auto* usagePage = widget->findChild<QWidget*>("PackageUsagePage");
    auto* usage = widget->findChild<QTreeWidget*>("PackageUsageList");
    auto* usageNote = widget->findChild<QLabel*>("PackageUsageNote");
    auto* historyNote = widget->findChild<QLabel*>("PackageHistoryNote");
    auto* removal = widget->findChild<QWidget*>("PackageRemovalReview");
    auto* removalTable = widget->findChild<QTreeWidget*>("PackageUsageTable");
    ASSERT_TRUE(browser && count && identity && pages && overview && modules && usagePage && usage &&
                usageNote && historyNote && removal && removalTable);

    // What ships with Saga comes first, under its own title.
    QStringList rows;
    for (int i = 0; i < browser->count(); ++i) rows << browser->item(i)->text();
    EXPECT_EQ(rows, (QStringList{"Built in", "Physics", "Project", "Tween"}));
    EXPECT_EQ(browser->item(0)->flags(), Qt::NoItemFlags) << "a group title can't be picked";
    EXPECT_EQ(browser->currentRow(), 1);
    EXPECT_EQ(count->text(), "2 packages");

    const auto pick = [&](const char* package)
    {
        const auto found = browser->findItems(QString::fromLatin1(package), Qt::MatchExactly);
        ASSERT_FALSE(found.isEmpty());
        browser->setCurrentItem(found.front());
    };
    pick("Tween");
    EXPECT_EQ(identity->text(), "example.tween  /  Project dependency");
    EXPECT_FALSE(pages->isHidden());
    ASSERT_EQ(pages->count(), 4);
    EXPECT_EQ(pages->tabText(0), "Overview");
    EXPECT_FALSE(overview->isHidden());

    pages->setCurrentIndex(1);
    EXPECT_TRUE(overview->isHidden());
    ASSERT_EQ(modules->topLevelItemCount(), 1);
    EXPECT_EQ(modules->topLevelItem(0)->text(0), "tween.highlevel");
    pick("Physics");
    ASSERT_EQ(modules->topLevelItemCount(), 2) << "each module of the package";
    // Picking the low level on Modules opens it on the overview.
    auto* low = modules->topLevelItem(1);
    ASSERT_EQ(low->text(0), "physics.lowlevel");
    Q_EMIT modules->itemClicked(low, 0);
    EXPECT_EQ(pages->currentIndex(), 0);
    EXPECT_FALSE(widget->findChild<QWidget*>("PackageDeeperBody")->isHidden());

    pick("Tween");
    pages->setCurrentIndex(2);
    EXPECT_FALSE(usagePage->isHidden());
    EXPECT_EQ(usageNote->text(), "Open a project to see which scripts use Tween.");
    EXPECT_TRUE(removal->isHidden());

    SagaEditor::PackageTransactionReview blocked;
    blocked.operation = SagaEditor::PackageModuleOperation::Disable;
    blocked.packageId = "example.tween";
    blocked.module = "tween.highlevel";
    blocked.blocked = true;
    SagaEditor::PackageUsageLocation lift;
    lift.sourcePath = "Scripts/LiftPlatform.cs";
    lift.startLine = 24;
    lift.apiId = "Tween.MoveTo";
    lift.module = "tween.highlevel";
    auto camera = lift;
    camera.sourcePath = "Scripts/CameraRig.cs";
    camera.startLine = 58;
    camera.apiId = "Tween.RotateBy";
    blocked.usageLocations = {lift, camera};
    pages->setCurrentIndex(0);
    panel.ShowRemovalReview(blocked);
    // A blocked removal opens Usage: the scripts above, the review below.
    EXPECT_EQ(pages->currentIndex(), 2);
    EXPECT_EQ(pages->tabText(2), "Usage  2");
    ASSERT_EQ(usage->topLevelItemCount(), 2);
    EXPECT_EQ(usage->topLevelItem(1)->text(0), "CameraRig.cs  /  58");
    EXPECT_NE(usage->itemWidget(usage->topLevelItem(1), 3), nullptr);
    EXPECT_FALSE(removal->isHidden());
    EXPECT_TRUE(removalTable->isHidden()) << "the scripts are listed once";
    pages->setCurrentIndex(0);
    EXPECT_TRUE(removal->isHidden());

    pages->setCurrentIndex(3);
    EXPECT_EQ(historyNote->text(), "No changes to Tween since the project opened.");

    panel.SetTechnicalDetails(false);
    EXPECT_EQ(browser->count(), 2) << "Saga Studio keeps one list";
    EXPECT_TRUE(pages->isHidden());
    EXPECT_TRUE(identity->isHidden());
    EXPECT_FALSE(overview->isHidden());
    EXPECT_FALSE(removal->isHidden());
    EXPECT_FALSE(removalTable->isHidden());
    panel.OnShutdown();
}
}

namespace
{
TEST(PackageBrowserTests, OnePackageShowsItsHighLevelFirstAndOpensItsLowLevelOnRequest)
{
    int argc = 1;
    char name[] = "PackageBrowserTests";
    char* argv[] = {name, nullptr};
    std::unique_ptr<QApplication> app;
    if (!QApplication::instance())
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QApplication>(argc, argv);
    }
    SagaEditor::PackageStateCatalog catalog;
    std::string diagnostic;
    ASSERT_TRUE(catalog.LoadInspection(R"({
      "schemaVersion":1,"status":"Passed","offline":true,
      "graphHash":"sha256:graph","generationId":"test",
      "modules":[
        {"packageId":"com.saga.net","version":"1","module":"net.highlevel",
         "enabled":true,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["net"],"blocksSurfaces":[],"previewBlockApiIds":["ScriptGame.Players"],
         "capabilities":["Net.Session"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"com.saga.net","version":"1","module":"net.lowlevel",
         "enabled":false,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["net.low"],"blocksSurfaces":[],
         "previewBlockApiIds":["ScriptNet.Send","ScriptNet.Listen"],
         "capabilities":["Net.Session"],"license":"MPL-2.0",
         "trust":"TrustedEngineDistribution","origin":"built-in","offline":true},
        {"packageId":"example.tween","version":"1.0.0","module":"tween.highlevel",
         "enabled":false,"runtimeReadiness":"RuntimeBacked","artifactKinds":["apiSurface"],
         "apiSurfaces":["tween"],"blocksSurfaces":[],"previewBlockApiIds":["Tween.MoveTo"],
         "capabilities":[],"license":"MIT","trust":"ProjectDependency","origin":"example","offline":true}
      ]})", diagnostic)) << diagnostic;
    SagaEditor::ProjectReadinessSession readiness;
    std::unique_ptr<QWidget> widget;
    SagaEditor::PackagesPanel panel;
    widget.reset(panel.Widget());
    panel.SetCatalog(&catalog);
    panel.SetReadiness(&readiness);
    panel.OnInit();
    auto* browser = widget->findChild<QListWidget*>("PackageBrowser");
    auto* search = widget->findChild<QLineEdit*>("PackageSearch");
    auto* preview = widget->findChild<QWidget*>("PackagePreview");
    auto* deeper = widget->findChild<QWidget*>("PackageDeeper");
    auto* body = widget->findChild<QWidget*>("PackageDeeperBody");
    auto* toggle = widget->findChild<QToolButton*>("PackageDeeperToggle");
    auto* state = widget->findChild<QLabel*>("PackageDeeperState");
    auto* kicker = widget->findChild<QLabel*>("PackageBlocksKicker");
    ASSERT_TRUE(browser && search && preview && deeper && body && toggle && state && kicker);

    QStringList cards;
    for (int i = 0; i < browser->count(); ++i) cards << browser->item(i)->text();
    EXPECT_EQ(cards, (QStringList{"Multiplayer", "Tween"})) << "no card for a package's low level";
    EXPECT_EQ(browser->currentItem()->text(), "Multiplayer");
    EXPECT_EQ(browser->currentItem()->data(Qt::UserRole + 6).toInt(), 1) << "the card says low level is there";

    // High level first, as blocks; low level shut, one line about it.
    EXPECT_TRUE(kicker->text().startsWith("HIGH LEVEL"));
    const auto blocks = preview->findChildren<QLabel*>("PackageBlock");
    ASSERT_EQ(blocks.size(), 1);
    EXPECT_EQ(blocks.front()->text(), "Players");
    EXPECT_FALSE(deeper->isHidden());
    EXPECT_TRUE(body->isHidden());
    EXPECT_TRUE(state->isHidden()) << "off needs no word";
    EXPECT_EQ(toggle->text(), "Show low level");
    EXPECT_TRUE(preview->findChildren<QLabel*>("PackageDeeperMethod").isEmpty());

    // A search that only the low level answers opens it.
    search->setText("Listen");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_FALSE(body->isHidden());
    search->clear();
    EXPECT_TRUE(body->isHidden());

    // Opened, low level reads as C#, with its own button.
    toggle->click();
    EXPECT_FALSE(body->isHidden());
    EXPECT_EQ(toggle->text(), "Hide low level");
    QStringList calls;
    for (auto* call : preview->findChildren<QLabel*>("PackageDeeperMethod")) calls << call->text();
    EXPECT_EQ(calls, (QStringList{"ScriptNet.Listen", "ScriptNet.Send"}));
    const auto buttons = preview->findChildren<QPushButton*>("PackageDeeperChange");
    ASSERT_EQ(buttons.size(), 1);
    EXPECT_EQ(buttons.front()->text(), "Turn on low level");
    EXPECT_FALSE(buttons.front()->isEnabled()) << "no transaction controller attached";

    // The choice stays with the package while another is browsed.
    browser->setCurrentRow(1);
    EXPECT_TRUE(deeper->isHidden()) << "Tween has no low level";
    browser->setCurrentRow(0);
    EXPECT_FALSE(body->isHidden());
    toggle->click();
    EXPECT_TRUE(body->isHidden());

    search->setText("Listen");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(body->isHidden()) << "once closed, it stays closed";
    search->clear();
    panel.OnShutdown();
}
}
