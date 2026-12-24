// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include <gtest/gtest.h>
#include <algorithm>

namespace SagaEditor
{
TEST(AuthoringModeTests, ExposesExactlyThreeStableOfficialWorkModes)
{
    MemoryEditorSettingsStore settings;
    AuthoringModeService service;
    ASSERT_TRUE(service.Init(settings));
    ASSERT_EQ(service.Modes().size(), 3u);
    EXPECT_EQ(service.Modes()[0].id, "quick-production");
    EXPECT_EQ(service.Modes()[1].id, "balanced");
    EXPECT_EQ(service.Modes()[2].id, "full-control");
    // The editor opens as Saga Studio's one layout, which Balanced carries.
    EXPECT_EQ(service.Active().id, "balanced");
    EXPECT_EQ(settings.GetString(AuthoringModeService::SettingKey, {}),
        "balanced");
}

TEST(AuthoringModeTests, PerformanceAndPackagesOpenInTheirOwnWindowInEveryMode)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    for (const auto& mode : service.Modes())
    {
        for (const char* panel : {"saga.panel.performance_transition", "saga.panel.packages"})
        {
            EXPECT_EQ(std::count(mode.defaultVisiblePanels.begin(),
                          mode.defaultVisiblePanels.end(), std::string(panel)), 0)
                << mode.id << " opens " << panel << " by itself";
            EXPECT_EQ(std::count(mode.layout.ownWindowPanels.begin(),
                          mode.layout.ownWindowPanels.end(), std::string(panel)), 1)
                << mode.id << " docks " << panel;
        }
    }
}

TEST(AuthoringModeTests, ExplicitValidWinsAndExplicitUnknownFails)
{
    MemoryEditorSettingsStore settings;
    settings.SetString(AuthoringModeService::SettingKey, "balanced");
    AuthoringModeService valid;
    ASSERT_TRUE(valid.Init(settings, "full-control"));
    EXPECT_EQ(valid.Active().id, "full-control");
    AuthoringModeService invalid;
    EXPECT_FALSE(invalid.Init(settings, "unknown"));
}

TEST(AuthoringModeTests, MigratesProfileBeforePersonaIdempotently)
{
    MemoryEditorSettingsStore settings;
    settings.SetString("profile.activeId", "saga.profile.creator");
    settings.SetString("persona.activeId", "saga.persona.technical");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(AuthoringModeService::SettingKey, {}),
        "quick-production");
    EXPECT_EQ(settings.GetString(
        AuthoringModeService::MigrationVersionKey, {}), "3");
    EXPECT_EQ(settings.GetString(
        AuthoringModeService::ThemeSettingKey, {}), "SwissDark");
    settings.SetString("profile.activeId", "saga.profile.advanced_pipeline");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(AuthoringModeService::SettingKey, {}),
        "quick-production");
}

TEST(AuthoringModeTests, MapsEveryLegacyBuiltinDeterministically)
{
    const std::pair<const char*, const char*> cases[] = {
        {"saga.profile.basic", "quick-production"},
        {"saga.persona.beginner", "quick-production"},
        {"saga.profile.node_editor", "balanced"},
        {"saga.profile.standard_pipeline", "balanced"},
        {"saga.profile.custom", "balanced"},
        {"saga.persona.indie", "balanced"},
        {"saga.persona.custom", "balanced"},
        {"saga.profile.advanced_pipeline", "full-control"},
        {"saga.persona.pro", "full-control"},
        {"saga.persona.technical", "full-control"},
    };
    for (const auto& [legacy, expected] : cases)
        EXPECT_EQ(AuthoringModeForLegacyPreference(legacy), expected) << legacy;
}

TEST(AuthoringModeTests, MissingAndPartialLegacySettingsCompleteMigrationOnce)
{
    MemoryEditorSettingsStore settings;
    settings.SetString("persona.activeId", "saga.persona.technical");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(AuthoringModeService::SettingKey, {}),
        "full-control");
    settings.SetString("profile.activeId", "saga.profile.basic");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(AuthoringModeService::SettingKey, {}),
        "full-control");
}

TEST(AuthoringModeTests, MigratesEveryLegacyBuiltinPersonaThemeFromVersion1)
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
        settings.SetString(AuthoringModeService::MigrationVersionKey, "1");
        settings.SetString(AuthoringModeService::SettingKey, "balanced");
        settings.SetString("persona.activeId", persona);

        MigrateLegacyEditorPreferences(settings);

        EXPECT_EQ(settings.GetString(
            AuthoringModeService::ThemeSettingKey, {}), expected) << persona;
        EXPECT_EQ(settings.GetString(
            AuthoringModeService::SettingKey, {}), "balanced") << persona;
        EXPECT_EQ(settings.GetString(
            AuthoringModeService::MigrationVersionKey, {}), "3") << persona;
    }
}

TEST(AuthoringModeTests, IndependentThemeWinsAndMigrationIsIdempotent)
{
    MemoryEditorSettingsStore settings;
    settings.SetString(AuthoringModeService::ThemeSettingKey, "Nord");
    settings.SetString("persona.activeId", "saga.persona.beginner");

    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(
        AuthoringModeService::ThemeSettingKey, {}), "Nord");

    settings.SetString("persona.activeId", "saga.persona.pro");
    MigrateLegacyEditorPreferences(settings);
    EXPECT_EQ(settings.GetString(
        AuthoringModeService::ThemeSettingKey, {}), "Nord");
}

TEST(AuthoringModeTests, UnknownPersonaDoesNotCreateThemePreference)
{
    MemoryEditorSettingsStore settings;
    settings.SetString("persona.activeId", "studio.persona.custom");

    MigrateLegacyEditorPreferences(settings);

    EXPECT_FALSE(settings.Has(AuthoringModeService::ThemeSettingKey));
    EXPECT_EQ(settings.GetString(
        AuthoringModeService::MigrationVersionKey, {}), "3");
}

TEST(AuthoringModeTests, LegacyModeAliasesResolveImmediatelyToCanonicalIds)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings, "level3"));
    EXPECT_EQ(service.Active().id, "full-control");
    ASSERT_TRUE(service.SetActive("level1"));
    EXPECT_EQ(service.Active().id, "quick-production");
    EXPECT_EQ(settings.GetString(EditorWorkModeService::SettingKey, {}),
        "quick-production");
}

TEST(AuthoringModeTests, ModesGoFromSimpleToDeep)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    const auto& modes = service.Modes();
    EXPECT_LT(modes[0].defaultVisiblePanels.size(), modes[1].defaultVisiblePanels.size());
    EXPECT_LT(modes[1].defaultVisiblePanels.size(), modes[2].defaultVisiblePanels.size());
    EXPECT_EQ(modes[0].codeBoxView, "blocks");
    // Balanced carries Saga Studio, which opens a behavior on its blocks.
    EXPECT_EQ(modes[1].codeBoxView, "blocks");
    EXPECT_EQ(modes[2].codeBoxView, "code");
    EXPECT_EQ(modes[0].blockDepth, "high");
    EXPECT_EQ(modes[1].blockDepth, "high");
    EXPECT_EQ(modes[2].blockDepth, "low");
    EXPECT_FALSE(modes[0].technicalDetails);
    EXPECT_FALSE(modes[1].technicalDetails);
    EXPECT_TRUE(modes[2].technicalDetails);
    EXPECT_EQ(modes[0].iconRole, "quick");
    EXPECT_EQ(modes[1].iconRole, "balanced");
    EXPECT_EQ(modes[2].iconRole, "full");
    for (const auto& mode : modes)
    {
        EXPECT_FALSE(mode.shortName.empty()) << mode.id;
        EXPECT_FALSE(mode.tagline.empty()) << mode.id;
        EXPECT_EQ(mode.highlights.size(), 3u) << mode.id;
        ASSERT_FALSE(mode.toolbarCommands.empty()) << mode.id;
        EXPECT_EQ(mode.toolbarCommands.front(), "saga.command.world.play") << mode.id;
        // Without this a Quick maker had no way to reach their blocks
        // unless an object already had a behavior to Edit.
        EXPECT_NE(std::find(mode.toolbarCommands.begin(), mode.toolbarCommands.end(),
            "saga.command.view.code_box"), mode.toolbarCommands.end()) << mode.id;
    }
    EXPECT_EQ(modes[2].tagline.rfind("Code first", 0), 0u);
}

TEST(AuthoringModeTests, EveryVisiblePanelHasOnePlaceAndNoModeHasMoreThanFourZones)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    for (const auto& mode : service.Modes())
    {
        EXPECT_LE(mode.layout.groups.size(), 4u) << mode.id;
        std::vector<std::string> placed;
        for (const auto& group : mode.layout.groups)
        {
            EXPECT_TRUE(group.area == "left" || group.area == "right" ||
                        group.area == "right_below" || group.area == "bottom" ||
                        group.area == "bottom_strip")
                << mode.id << " " << group.area;
            EXPECT_FALSE(group.panels.empty()) << mode.id;
            for (const auto& panel : group.panels)
            {
                EXPECT_EQ(std::count(placed.begin(), placed.end(), panel), 0)
                    << mode.id << " places " << panel << " twice";
                placed.push_back(panel);
            }
        }
        for (const auto& panel : mode.defaultVisiblePanels)
        {
            if (panel == "saga.panel.viewport") continue;
            EXPECT_EQ(std::count(placed.begin(), placed.end(), panel), 1)
                << mode.id << " has no place for " << panel;
        }
    }
}

TEST(AuthoringModeTests, QuickPutsTheObjectCardsInAStripUnderTheScene)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    const auto& quick = service.Modes()[0];
    bool strip = false;
    for (const auto& group : quick.layout.groups)
    {
        EXPECT_NE(group.area, "left") << "the scene runs to the window edge";
        if (group.area == "bottom_strip")
        {
            strip = true;
            // The strip is the Kit, with the objects as its first tab, so
            // ready-made parts and art are one click away without taking
            // room from the scene.
            EXPECT_EQ(group.panels, (std::vector<std::string>{"saga.panel.kit"}));
            EXPECT_GT(group.size, 0);
        }
    }
    EXPECT_TRUE(strip);
    // Full Control keeps the tree on the left.
    const auto& groups = service.Modes()[2].layout.groups;
    EXPECT_TRUE(std::any_of(groups.begin(), groups.end(), [](const auto& group)
    {
        return group.area == "left" && !group.panels.empty() &&
            group.panels.front() == "saga.panel.hierarchy";
    }));
}

TEST(AuthoringModeTests, StudioKeepsTheKitOnTheLeftAndStacksObjectsOverProperties)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    const auto& studio = service.Modes()[1];
    ASSERT_EQ(studio.id, "balanced");
    const auto group = [&studio](const char* area) -> const WorkModeDockGroup*
    {
        for (const auto& candidate : studio.layout.groups)
            if (candidate.area == area) return &candidate;
        return nullptr;
    };
    // The Kit is always open on the left, on its own.
    ASSERT_NE(group("left"), nullptr);
    EXPECT_EQ(group("left")->panels, (std::vector<std::string>{"saga.panel.kit"}));
    // Objects on top of the right column, their properties under them.
    ASSERT_NE(group("right"), nullptr);
    EXPECT_EQ(group("right")->panels, (std::vector<std::string>{"saga.panel.hierarchy"}));
    ASSERT_NE(group("right_below"), nullptr);
    EXPECT_EQ(group("right_below")->panels, (std::vector<std::string>{"saga.panel.inspector"}));
    EXPECT_GT(group("right_below")->size, 0);
    // The code and its problems sit under the scene.
    ASSERT_NE(group("bottom"), nullptr);
    ASSERT_GE(group("bottom")->panels.size(), 3u);
    EXPECT_EQ(group("bottom")->panels[0], "saga.panel.code_box");
    EXPECT_EQ(group("bottom")->panels[1], "saga.panel.problems");
    EXPECT_EQ(group("bottom")->panels[2], "saga.panel.assetbrowser")
        << "the project's files are a tab under the scene";
    EXPECT_EQ(group("bottom_strip"), nullptr) << "no strip takes room from the scene";
}

TEST(AuthoringModeTests, EveryModeOpensTheKit)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    for (const auto& mode : service.Modes())
    {
        EXPECT_EQ(std::count(mode.defaultVisiblePanels.begin(),
                      mode.defaultVisiblePanels.end(), std::string("saga.panel.kit")), 1)
            << mode.id;
    }
}

TEST(AuthoringModeTests, FullControlTabsItsExtraPanelsInsteadOfStackingThem)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    const auto& full = service.Modes()[2];
    int bottomZones = 0;
    for (const auto& group : full.layout.groups)
    {
        if (group.area == "bottom" || group.area == "bottom_strip")
            ++bottomZones;
        // Problems and Console are tabs beside the code, not a strip under it.
        if (group.area == "bottom")
        {
            EXPECT_EQ(group.panels, (std::vector<std::string>{
                "saga.panel.code_box", "saga.panel.problems", "saga.panel.console",
                "saga.panel.local_session", "saga.panel.gpu_timings", "saga.panel.replay_timeline"}));
        }
        if (group.area == "right")
        {
            EXPECT_EQ(group.panels, (std::vector<std::string>{"saga.panel.inspector"}));
        }
    }
    EXPECT_EQ(bottomZones, 1);
}

TEST(AuthoringModeTests, DescribesWhatAModeSwitchOpenedAndClosed)
{
    MemoryEditorSettingsStore settings;
    EditorWorkModeService service;
    ASSERT_TRUE(service.Init(settings));
    const auto& quick = service.Modes()[0];
    const auto& balanced = service.Modes()[1];
    const auto& full = service.Modes()[2];
    EXPECT_EQ(DescribeWorkModeChange(quick, balanced), "Balanced: Hierarchy opened.");
    EXPECT_EQ(DescribeWorkModeChange(full, quick),
        "Quick: Hierarchy, Code Box, Assets, Problems and Console closed.");
    EXPECT_EQ(DescribeWorkModeChange(balanced, full),
        "Full Control: Code Box, Assets, Problems and Console opened. "
        "The Code Box opens on C#.");
    EXPECT_EQ(DescribeWorkModeChange(balanced, balanced), "Balanced is on.");
    EXPECT_EQ(WorkModePanelDisplayName("saga.panel.viewport"), "Scene");
    EXPECT_EQ(WorkModePanelDisplayName("plugin.panel"), "plugin.panel");
}
} // namespace SagaEditor
