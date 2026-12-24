// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include <gtest/gtest.h>

namespace SagaEditor
{
namespace
{
struct Fixture
{
    Fixture()
    {
        EXPECT_TRUE(modes.Init(settings));
        preferences.Init(settings);
    }
    MemoryEditorSettingsStore settings;
    EditorWorkModeService modes;
    EditorPreferencesService preferences;
};
}

TEST(EditorPreferencesTests, FollowsTheModeUntilAPersonChoosesOtherwise)
{
    Fixture fixture;
    const auto& balanced = fixture.modes.Modes()[1];
    const auto effective = fixture.preferences.Effective(balanced);
    // Saga Studio opens a behavior on its blocks, in plain sentences.
    EXPECT_EQ(effective.codeBoxView, "blocks");
    EXPECT_EQ(effective.blockDepth, "high");
    EXPECT_FALSE(effective.technicalDetails);
    EXPECT_EQ(effective.toolbarCommands, balanced.toolbarCommands);
    EXPECT_EQ(fixture.preferences.TextScale(), 100);
}

TEST(EditorPreferencesTests, PersonalChoicesPersistPerModeAndReset)
{
    Fixture fixture;
    int changes = 0;
    fixture.preferences.SetOnChanged([&changes] { ++changes; });
    ASSERT_TRUE(fixture.preferences.SetCodeBoxView("quick-production", "split"));
    ASSERT_TRUE(fixture.preferences.SetTechnicalDetails("quick-production", true));
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands("quick-production",
        std::vector<std::string>{"saga.command.edit.redo", "saga.command.file.save"}));
    ASSERT_TRUE(fixture.preferences.SetTextScale(115));
    EXPECT_EQ(changes, 4);

    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    const auto quick = reloaded.Effective(fixture.modes.Modes()[0]);
    EXPECT_EQ(quick.codeBoxView, "split");
    EXPECT_TRUE(quick.technicalDetails);
    EXPECT_EQ(quick.blockDepth, "high");
    // Toolbar order follows the editor, and Play always stays.
    EXPECT_EQ(quick.toolbarCommands, (std::vector<std::string>{
        "saga.command.world.play", "saga.command.file.save", "saga.command.edit.redo"}));
    EXPECT_EQ(reloaded.TextScale(), 115);
    const auto balanced = reloaded.Effective(fixture.modes.Modes()[1]);
    EXPECT_EQ(balanced.codeBoxView, "blocks");
    EXPECT_FALSE(balanced.technicalDetails);

    reloaded.ResetMode("quick-production");
    const auto reset = reloaded.Effective(fixture.modes.Modes()[0]);
    EXPECT_EQ(reset.codeBoxView, "blocks");
    EXPECT_FALSE(reset.technicalDetails);
    EXPECT_EQ(reset.toolbarCommands, fixture.modes.Modes()[0].toolbarCommands);
    EXPECT_EQ(reloaded.TextScale(), 115);
    reloaded.ResetAll(fixture.modes.Modes());
    EXPECT_EQ(reloaded.TextScale(), 100);
}

TEST(EditorPreferencesTests, ChoicesStayInsideSagaBounds)
{
    Fixture fixture;
    EXPECT_FALSE(fixture.preferences.SetCodeBoxView("quick-production", "graph"));
    EXPECT_FALSE(fixture.preferences.SetCodeBoxView("my-own-mode", "code"));
    EXPECT_FALSE(fixture.preferences.SetTextScale(300));
    EXPECT_FALSE(fixture.preferences.SetToolbarCommands("balanced",
        std::vector<std::string>{"saga.command.file.exit"}));
    EXPECT_FALSE(fixture.preferences.SetTechnicalDetails("level4", true));

    fixture.settings.SetString(EditorPreferencesService::TextScaleSettingKey, "999");
    fixture.settings.SetString("Editor/Preferences/Mode/balanced/CodeBoxView", "graph");
    fixture.settings.SetString("Editor/Preferences/Mode/balanced/Toolbar",
        "saga.command.file.exit,saga.command.view.problems");
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.TextScale(), 100);
    const auto balanced = reloaded.Effective(fixture.modes.Modes()[1]);
    EXPECT_EQ(balanced.codeBoxView, "blocks");
    EXPECT_EQ(balanced.toolbarCommands, (std::vector<std::string>{
        "saga.command.world.play", "saga.command.view.problems"}));
}

TEST(EditorPreferencesTests, AnEmptyToolbarChoiceStillKeepsPlay)
{
    Fixture fixture;
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands("full-control",
        std::vector<std::string>{}));
    EXPECT_EQ(fixture.preferences.Effective(fixture.modes.Modes()[2]).toolbarCommands,
        (std::vector<std::string>{"saga.command.world.play"}));
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands("full-control", std::nullopt));
    EXPECT_EQ(fixture.preferences.Effective(fixture.modes.Modes()[2]).toolbarCommands,
        fixture.modes.Modes()[2].toolbarCommands);
}

TEST(EditorPreferencesTests, AnyModeCanShowHighOrLowBlocks)
{
    Fixture fixture;
    const auto& quick = fixture.modes.Modes()[0];
    EXPECT_EQ(fixture.preferences.Effective(quick).blockDepth, "high") << "Quick starts on high blocks";
    EXPECT_FALSE(fixture.preferences.SetBlockDepth("quick-production", "raw"));
    ASSERT_TRUE(fixture.preferences.SetBlockDepth("quick-production", "low"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.Effective(quick).blockDepth, "low");
    EXPECT_EQ(reloaded.Effective(fixture.modes.Modes()[2]).blockDepth, "low");
    ASSERT_TRUE(reloaded.SetBlockDepth("full-control", "high"));
    EXPECT_EQ(reloaded.Effective(fixture.modes.Modes()[2]).blockDepth, "high")
        << "Full Control is not locked to low blocks either";
    reloaded.ResetMode("quick-production");
    EXPECT_EQ(reloaded.Effective(quick).blockDepth, "high");
    reloaded.ResetAll(fixture.modes.Modes());
    EXPECT_EQ(reloaded.Effective(fixture.modes.Modes()[2]).blockDepth, "low");
}

TEST(EditorPreferencesTests, BlockLookIsOneChoiceForEveryMode)
{
    Fixture fixture;
    EXPECT_EQ(fixture.preferences.BlockLook(), "") << "blocks follow the editor theme";
    EXPECT_FALSE(fixture.preferences.SetBlockLook("neon"));
    ASSERT_TRUE(fixture.preferences.SetBlockLook("puzzle"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    for (const auto& mode : fixture.modes.Modes())
        EXPECT_EQ(reloaded.Effective(mode).blockLook, "puzzle") << mode.id;
    reloaded.ResetMode("quick-production");
    EXPECT_EQ(reloaded.BlockLook(), "puzzle") << "a mode reset keeps the look";
    reloaded.ResetAll(fixture.modes.Modes());
    EXPECT_EQ(reloaded.BlockLook(), "");
}
TEST(EditorPreferencesTests, TheBlockValuePanelIsOnUntilTurnedOff)
{
    Fixture fixture;
    EXPECT_TRUE(fixture.preferences.BlockValuePanel());
    ASSERT_TRUE(fixture.preferences.SetBlockValuePanel(false));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_FALSE(reloaded.BlockValuePanel());
    for (const auto& mode : fixture.modes.Modes())
        EXPECT_FALSE(reloaded.Effective(mode).blockValuePanel) << mode.id;
    reloaded.ResetMode("quick-production");
    EXPECT_FALSE(reloaded.BlockValuePanel()) << "a mode reset keeps it";
    reloaded.ResetAll(fixture.modes.Modes());
    EXPECT_TRUE(reloaded.BlockValuePanel());
}

TEST(EditorPreferencesTests, NetworkCostFollowsTechnicalDetailsUntilChosen)
{
    Fixture fixture;
    const auto& modes = fixture.modes.Modes();
    // Quick and Balanced warn only where it is expensive; Full Control shows it all.
    EXPECT_EQ(fixture.preferences.Effective(modes[0]).networkCost, "expensive");
    EXPECT_EQ(fixture.preferences.Effective(modes[1]).networkCost, "expensive");
    EXPECT_EQ(fixture.preferences.Effective(modes[2]).networkCost, "always");
    // Turning technical details on brings the full cost with it.
    ASSERT_TRUE(fixture.preferences.SetTechnicalDetails("balanced", true));
    EXPECT_EQ(fixture.preferences.Effective(modes[1]).networkCost, "always");

    EXPECT_FALSE(fixture.preferences.SetNetworkCost("balanced", "sometimes"));
    EXPECT_FALSE(fixture.preferences.SetNetworkCost("level4", "off"));
    ASSERT_TRUE(fixture.preferences.SetNetworkCost("quick-production", "off"));
    ASSERT_TRUE(fixture.preferences.SetNetworkCost("full-control", "expensive"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.ForMode("quick-production").networkCost, "off");
    EXPECT_EQ(reloaded.Effective(modes[0]).networkCost, "off");
    EXPECT_EQ(reloaded.Effective(modes[2]).networkCost, "expensive");

    ASSERT_TRUE(reloaded.SetNetworkCost("full-control", ""));
    EXPECT_EQ(reloaded.Effective(modes[2]).networkCost, "always");
    reloaded.ResetMode("quick-production");
    EXPECT_EQ(reloaded.Effective(modes[0]).networkCost, "expensive");

    fixture.settings.SetString("Editor/Preferences/Mode/balanced/NetworkCost", "loud");
    EditorPreferencesService guarded;
    guarded.Init(fixture.settings);
    EXPECT_EQ(guarded.ForMode("balanced").networkCost, "");
}
} // namespace SagaEditor
