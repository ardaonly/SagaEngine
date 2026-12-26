// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include <gtest/gtest.h>
#include <algorithm>

namespace SagaEditor
{
namespace
{
const StudioDockGroup* Group(const StudioLayout& studio, const char* area)
{
    for (const auto& candidate : studio.docks.groups)
        if (candidate.area == area) return &candidate;
    return nullptr;
}
} // namespace

TEST(StudioLayoutTests, SagaStudioIsTheOneLayout)
{
    const StudioLayout& studio = SagaStudioLayout();
    EXPECT_EQ(studio.id, "studio");
    EXPECT_EQ(studio.displayName, "Saga Studio");
    // A behavior opens on its blocks; the engine's words wait for the
    // person to turn technical details on.
    EXPECT_EQ(studio.codeBoxView, "blocks");
    EXPECT_EQ(studio.blockDepth, "high");
    EXPECT_FALSE(studio.technicalDetails);
    ASSERT_FALSE(studio.toolbarCommands.empty());
    EXPECT_EQ(studio.toolbarCommands.front(), "saga.command.world.play");
    EXPECT_NE(std::find(studio.toolbarCommands.begin(), studio.toolbarCommands.end(),
        "saga.command.view.code_box"), studio.toolbarCommands.end());
}

TEST(StudioLayoutTests, PerformanceAndPackagesOpenInTheirOwnWindow)
{
    const StudioLayout& studio = SagaStudioLayout();
    for (const char* panel : {"saga.panel.performance_transition", "saga.panel.packages"})
    {
        EXPECT_EQ(std::count(studio.defaultVisiblePanels.begin(),
                      studio.defaultVisiblePanels.end(), std::string(panel)), 0)
            << "Saga Studio opens " << panel << " by itself";
        EXPECT_EQ(std::count(studio.docks.ownWindowPanels.begin(),
                      studio.docks.ownWindowPanels.end(), std::string(panel)), 1)
            << "Saga Studio docks " << panel;
    }
}

TEST(StudioLayoutTests, EveryVisiblePanelHasOnePlaceInAtMostFourZones)
{
    const StudioLayout& studio = SagaStudioLayout();
    EXPECT_LE(studio.docks.groups.size(), 4u);
    std::vector<std::string> placed;
    for (const auto& group : studio.docks.groups)
    {
        EXPECT_TRUE(group.area == "left" || group.area == "right" ||
                    group.area == "right_below" || group.area == "bottom")
            << group.area;
        EXPECT_FALSE(group.panels.empty());
        EXPECT_GT(group.size, 0) << group.area;
        for (const auto& panel : group.panels)
        {
            EXPECT_EQ(std::count(placed.begin(), placed.end(), panel), 0)
                << "places " << panel << " twice";
            placed.push_back(panel);
        }
    }
    for (const auto& panel : SagaStudioLayout().defaultVisiblePanels)
    {
        if (panel == "saga.panel.viewport") continue;
        EXPECT_EQ(std::count(placed.begin(), placed.end(), panel), 1)
            << "has no place for " << panel;
    }
}

TEST(StudioLayoutTests, KeepsTheKitOnTheLeftAndStacksObjectsOverProperties)
{
    const StudioLayout& studio = SagaStudioLayout();
    ASSERT_NE(Group(studio, "left"), nullptr);
    EXPECT_EQ(Group(studio, "left")->panels, (std::vector<std::string>{"saga.panel.kit"}));
    ASSERT_NE(Group(studio, "right"), nullptr);
    EXPECT_EQ(Group(studio, "right")->panels,
              (std::vector<std::string>{"saga.panel.hierarchy"}));
    ASSERT_NE(Group(studio, "right_below"), nullptr);
    EXPECT_EQ(Group(studio, "right_below")->panels,
              (std::vector<std::string>{"saga.panel.inspector"}));
    // The code and its problems sit under the scene, the project's files
    // and the engine's console as tabs beside them.
    ASSERT_NE(Group(studio, "bottom"), nullptr);
    const auto& bottom = Group(studio, "bottom")->panels;
    ASSERT_GE(bottom.size(), 3u);
    EXPECT_EQ(bottom[0], "saga.panel.code_box");
    EXPECT_EQ(bottom[1], "saga.panel.problems");
    EXPECT_EQ(bottom[2], "saga.panel.assetbrowser");
    EXPECT_NE(std::find(bottom.begin(), bottom.end(), "saga.panel.console"), bottom.end());
}

TEST(StudioLayoutTests, OpensTheKitObjectsSceneAndProperties)
{
    EXPECT_EQ(SagaStudioLayout().defaultVisiblePanels, (std::vector<std::string>{
        "saga.panel.hierarchy", "saga.panel.kit", "saga.panel.viewport",
        "saga.panel.inspector"}));
}

TEST(StudioLayoutTests, MigrationDropsWorkModesAndKeepsTheStudioChoices)
{
    MemoryEditorSettingsStore settings;
    settings.SetString("Editor/WorkMode/v1", "full-control");
    settings.SetString("Editor/AuthoringMode/v1", "level3");
    settings.SetString("profile.activeId", "saga.profile.creator");
    settings.SetString("Editor/Preferences/Mode/balanced/CodeBoxView", "split");
    settings.SetString("Editor/Preferences/Mode/balanced/TechnicalDetails", "on");
    settings.SetString("Editor/Preferences/Mode/full-control/BlockDepth", "low");
    settings.SetString("Editor/WorkModeLayout/balanced/version", "5");

    MigrateLegacyEditorPreferences(settings);

    for (const char* gone : {"Editor/WorkMode/v1", "Editor/AuthoringMode/v1",
             "profile.activeId", "Editor/Preferences/Mode/balanced/CodeBoxView",
             "Editor/Preferences/Mode/full-control/BlockDepth",
             "Editor/WorkModeLayout/balanced/version"})
        EXPECT_FALSE(settings.Has(gone)) << gone;
    // Saga Studio was the work mode called balanced, so its choices stay.
    EXPECT_EQ(settings.GetString(EditorPreferencesService::CodeBoxViewSettingKey, {}), "split");
    EXPECT_EQ(settings.GetString(EditorPreferencesService::TechnicalDetailsSettingKey, {}), "on");
    EXPECT_FALSE(settings.Has(EditorPreferencesService::BlockDepthSettingKey))
        << "another mode's choice is not carried over";
    EXPECT_EQ(settings.GetString(PreferenceMigrationVersionKey, {}), "4");
}

TEST(StudioLayoutTests, MigrationCarriesAPersonaThemeOnceAndKeepsAChosenOne)
{
    const std::pair<const char*, const char*> cases[] = {
        {"saga.persona.beginner", "SwissLight"},
        {"saga.persona.indie", "SwissDark"},
        {"saga.persona.custom", "SwissDark"},
        {"saga.persona.pro", "SwissDark"},
        {"saga.persona.technical", "SwissDark"},
    };
    for (const auto& [persona, expected] : cases)
    {
        MemoryEditorSettingsStore settings;
        settings.SetString(PreferenceMigrationVersionKey, "3");
        settings.SetString("persona.activeId", persona);
        MigrateLegacyEditorPreferences(settings);
        EXPECT_EQ(settings.GetString(AppearanceSettingKey, {}), expected) << persona;
        EXPECT_FALSE(settings.Has("persona.activeId")) << persona;
    }

    MemoryEditorSettingsStore chosen;
    chosen.SetString(AppearanceSettingKey, "Nord");
    chosen.SetString("persona.activeId", "saga.persona.beginner");
    MigrateLegacyEditorPreferences(chosen);
    EXPECT_EQ(chosen.GetString(AppearanceSettingKey, {}), "Nord");
}

TEST(StudioLayoutTests, MigrationRunsOnceAndAnUnknownPersonaSetsNoTheme)
{
    MemoryEditorSettingsStore settings;
    settings.SetString("persona.activeId", "studio.persona.custom");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_FALSE(settings.Has(AppearanceSettingKey));
    EXPECT_EQ(settings.GetString(PreferenceMigrationVersionKey, {}), "4");

    // Once done, a setting that appears later is left alone.
    settings.SetString("Editor/Preferences/Mode/balanced/CodeBoxView", "code");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_TRUE(settings.Has("Editor/Preferences/Mode/balanced/CodeBoxView"));
    EXPECT_FALSE(settings.Has(EditorPreferencesService::CodeBoxViewSettingKey));
}

TEST(StudioLayoutTests, NamesPanelsForPeople)
{
    EXPECT_EQ(PanelDisplayName("saga.panel.viewport"), "Scene");
    EXPECT_EQ(PanelDisplayName("saga.panel.inspector"), "Properties");
    EXPECT_EQ(PanelDisplayName("plugin.panel"), "plugin.panel");
}
} // namespace SagaEditor
