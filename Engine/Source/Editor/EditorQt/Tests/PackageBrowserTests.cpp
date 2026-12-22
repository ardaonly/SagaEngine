// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Panels/PackagesPanel.h"

#include <QApplication>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTabBar>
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
    ASSERT_EQ(browser->count(), 2);
    EXPECT_EQ(count->text(), "2 packages");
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
    EXPECT_TRUE(Details(preview).contains("1 NEW METHOD"));
    EXPECT_TRUE(Details(preview).contains("C# you can call from a script"));
    EXPECT_TRUE(Details(preview).contains("World.Physics.ReadWrite"));
    EXPECT_TRUE(Details(preview).contains("No network or file access requested."));
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_FALSE(change->isEnabled()); // No transaction controller attached.
    const auto* item = browser->currentItem();
    ASSERT_NE(item, nullptr);
    panel.Refresh();
    EXPECT_EQ(browser->currentItem(), item);
    tabs->setCurrentIndex(1); // In project
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(description->text().isEmpty());
    EXPECT_TRUE(preview->findChildren<QLabel*>("PackageBlock").isEmpty());
    EXPECT_TRUE(change->isHidden());
    search->clear();
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(Details(preview).contains("physics.lowlevel"));
    EXPECT_EQ(change->text(), "Review removal");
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
}
