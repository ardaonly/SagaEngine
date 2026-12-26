// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include <gtest/gtest.h>

namespace SagaEditor
{
namespace
{
struct Fixture
{
    Fixture() { preferences.Init(settings); }
    MemoryEditorSettingsStore settings;
    EditorPreferencesService preferences;
    const StudioLayout& studio = SagaStudioLayout();
};
}

TEST(EditorPreferencesTests, FollowsSagaStudioUntilAPersonChoosesOtherwise)
{
    Fixture fixture;
    const auto effective = fixture.preferences.Effective(fixture.studio);
    // Saga Studio opens a behavior on its blocks, in plain sentences.
    EXPECT_EQ(effective.codeBoxView, "blocks");
    EXPECT_EQ(effective.blockDepth, "high");
    EXPECT_FALSE(effective.technicalDetails);
    EXPECT_EQ(effective.toolbarCommands, fixture.studio.toolbarCommands);
    EXPECT_EQ(fixture.preferences.TextScale(), 100);
}

TEST(EditorPreferencesTests, PersonalChoicesPersistAndReset)
{
    Fixture fixture;
    int changes = 0;
    fixture.preferences.SetOnChanged([&changes] { ++changes; });
    ASSERT_TRUE(fixture.preferences.SetCodeBoxView("split"));
    ASSERT_TRUE(fixture.preferences.SetTechnicalDetails(true));
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands(
        std::vector<std::string>{"saga.command.edit.redo", "saga.command.file.save"}));
    ASSERT_TRUE(fixture.preferences.SetTextScale(115));
    EXPECT_EQ(changes, 4);

    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    const auto own = reloaded.Effective(fixture.studio);
    EXPECT_EQ(own.codeBoxView, "split");
    EXPECT_TRUE(own.technicalDetails);
    EXPECT_EQ(own.blockDepth, "high");
    // Toolbar order follows the editor, and Play always stays.
    EXPECT_EQ(own.toolbarCommands, (std::vector<std::string>{
        "saga.command.world.play", "saga.command.file.save", "saga.command.edit.redo"}));
    EXPECT_EQ(reloaded.TextScale(), 115);

    reloaded.ResetCodeAndBlocks();
    const auto reset = reloaded.Effective(fixture.studio);
    EXPECT_EQ(reset.codeBoxView, "blocks");
    EXPECT_FALSE(reset.technicalDetails);
    EXPECT_EQ(reset.toolbarCommands, fixture.studio.toolbarCommands);
    EXPECT_EQ(reloaded.TextScale(), 115);
    reloaded.ResetAll();
    EXPECT_EQ(reloaded.TextScale(), 100);
}

TEST(EditorPreferencesTests, ChoicesStayInsideSagaBounds)
{
    Fixture fixture;
    EXPECT_FALSE(fixture.preferences.SetCodeBoxView("graph"));
    EXPECT_FALSE(fixture.preferences.SetTextScale(300));
    EXPECT_FALSE(fixture.preferences.SetToolbarCommands(
        std::vector<std::string>{"saga.command.file.exit"}));

    fixture.settings.SetString(EditorPreferencesService::TextScaleSettingKey, "999");
    fixture.settings.SetString(EditorPreferencesService::CodeBoxViewSettingKey, "graph");
    fixture.settings.SetString(EditorPreferencesService::ToolbarSettingKey,
        "saga.command.file.exit,saga.command.view.problems");
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.TextScale(), 100);
    const auto guarded = reloaded.Effective(fixture.studio);
    EXPECT_EQ(guarded.codeBoxView, "blocks");
    EXPECT_EQ(guarded.toolbarCommands, (std::vector<std::string>{
        "saga.command.world.play", "saga.command.view.problems"}));
}

TEST(EditorPreferencesTests, AnEmptyToolbarChoiceStillKeepsPlay)
{
    Fixture fixture;
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands(std::vector<std::string>{}));
    EXPECT_EQ(fixture.preferences.Effective(fixture.studio).toolbarCommands,
        (std::vector<std::string>{"saga.command.world.play"}));
    ASSERT_TRUE(fixture.preferences.SetToolbarCommands(std::nullopt));
    EXPECT_EQ(fixture.preferences.Effective(fixture.studio).toolbarCommands,
        fixture.studio.toolbarCommands);
}

TEST(EditorPreferencesTests, BlocksCanShowHighOrLowLevel)
{
    Fixture fixture;
    EXPECT_EQ(fixture.preferences.Effective(fixture.studio).blockDepth, "high");
    EXPECT_FALSE(fixture.preferences.SetBlockDepth("raw"));
    ASSERT_TRUE(fixture.preferences.SetBlockDepth("low"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.Effective(fixture.studio).blockDepth, "low");
    reloaded.ResetCodeAndBlocks();
    EXPECT_EQ(reloaded.Effective(fixture.studio).blockDepth, "high");
}

TEST(EditorPreferencesTests, BlockLookStaysThroughACodeReset)
{
    Fixture fixture;
    EXPECT_EQ(fixture.preferences.BlockLook(), "") << "blocks follow the editor theme";
    EXPECT_FALSE(fixture.preferences.SetBlockLook("neon"));
    ASSERT_TRUE(fixture.preferences.SetBlockLook("puzzle"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.Effective(fixture.studio).blockLook, "puzzle");
    reloaded.ResetCodeAndBlocks();
    EXPECT_EQ(reloaded.BlockLook(), "puzzle");
    reloaded.ResetAll();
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
    EXPECT_FALSE(reloaded.Effective(fixture.studio).blockValuePanel);
    reloaded.ResetCodeAndBlocks();
    EXPECT_FALSE(reloaded.BlockValuePanel()) << "a code reset keeps it";
    reloaded.ResetAll();
    EXPECT_TRUE(reloaded.BlockValuePanel());
}

TEST(EditorPreferencesTests, NetworkCostFollowsTechnicalDetailsUntilChosen)
{
    Fixture fixture;
    // Only where it is expensive, until technical details are on.
    EXPECT_EQ(fixture.preferences.Effective(fixture.studio).networkCost, "expensive");
    ASSERT_TRUE(fixture.preferences.SetTechnicalDetails(true));
    EXPECT_EQ(fixture.preferences.Effective(fixture.studio).networkCost, "always");

    EXPECT_FALSE(fixture.preferences.SetNetworkCost("sometimes"));
    ASSERT_TRUE(fixture.preferences.SetNetworkCost("off"));
    EditorPreferencesService reloaded;
    reloaded.Init(fixture.settings);
    EXPECT_EQ(reloaded.Own().networkCost, "off");
    EXPECT_EQ(reloaded.Effective(fixture.studio).networkCost, "off");
    ASSERT_TRUE(reloaded.SetNetworkCost(""));
    EXPECT_EQ(reloaded.Effective(fixture.studio).networkCost, "always");

    fixture.settings.SetString(EditorPreferencesService::NetworkCostSettingKey, "loud");
    EditorPreferencesService guarded;
    guarded.Init(fixture.settings);
    EXPECT_EQ(guarded.Own().networkCost, "");
}
} // namespace SagaEditor
