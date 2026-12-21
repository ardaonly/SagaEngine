// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Panels/PackagesPanel.h"

#include <QApplication>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QTextEdit>
#include <QWidget>
#include <gtest/gtest.h>

#include <memory>

namespace
{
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
    auto* scope = widget->findChild<QComboBox*>("PackageScope");
    auto* browser = widget->findChild<QListWidget*>("PackageBrowser");
    auto* preview = widget->findChild<QTextEdit*>("PackagePreview");
    auto* change = widget->findChild<QPushButton*>("PackageChangeButton");
    ASSERT_NE(search, nullptr);
    ASSERT_NE(scope, nullptr);
    ASSERT_NE(browser, nullptr);
    ASSERT_NE(preview, nullptr);
    ASSERT_NE(change, nullptr);
    auto* rescan = widget->findChild<QPushButton*>("PackageRescan");
    auto* warnings = widget->findChild<QLabel*>("PackageLocalWarnings");
    ASSERT_NE(rescan, nullptr);
    ASSERT_NE(warnings, nullptr);
    EXPECT_FALSE(rescan->isEnabled()); // No controller attached.
    ASSERT_EQ(browser->count(), 2);
    scope->setCurrentIndex(3);
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(preview->toPlainText().contains("package.json"));
    scope->setCurrentIndex(0);
    search->setText("  jUMP ");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(preview->toPlainText().contains("ScriptPhysics.Jump"));
    EXPECT_TRUE(preview->toPlainText().contains("World.Physics.ReadWrite"));
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_FALSE(change->isEnabled()); // No transaction controller attached.
    const auto* item = browser->currentItem();
    ASSERT_NE(item, nullptr);
    panel.Refresh();
    EXPECT_EQ(browser->currentItem(), item);
    scope->setCurrentIndex(1);
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(preview->toPlainText().isEmpty());
    EXPECT_TRUE(change->isHidden());
    search->clear();
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(preview->toPlainText().contains("physics.lowlevel"));
    EXPECT_EQ(change->text(), "Review removal");
    scope->setCurrentIndex(2);
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(preview->toPlainText().contains("physics.highlevel"));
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
    EXPECT_EQ(browser->count(), 0); // No block APIs to preview.
    scope->setCurrentIndex(1);
    ASSERT_EQ(browser->count(), 1);
    EXPECT_TRUE(preview->toPlainText().contains("local:Packages/org.example.movement"));
    EXPECT_TRUE(preview->toPlainText().contains("MIT"));
    EXPECT_EQ(change->text(), "Review removal");
    EXPECT_TRUE(warnings->text().contains("org.example.invalid"));
    scope->setCurrentIndex(3);
    ASSERT_EQ(browser->count(), 2);
    search->setText("vehicle");
    ASSERT_EQ(browser->count(), 1);
    EXPECT_EQ(change->text(), "Add to project");
    EXPECT_TRUE(preview->toPlainText().contains("package.json"));
    EXPECT_FALSE(change->isEnabled());

    panel.SetCatalog(nullptr);
    panel.Refresh();
    EXPECT_EQ(browser->count(), 0);
    EXPECT_TRUE(preview->toPlainText().isEmpty());
    panel.OnShutdown();
}
}
