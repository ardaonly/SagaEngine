// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Scripting/BehaviorSettings.h"
#include "SagaEditor/SceneEditing/GameplayPieces.h"

#include <gtest/gtest.h>

#include <string>

using namespace SagaEditor;

namespace
{
constexpr const char* kDoor = R"cs(using SagaEngine.Scripting;

/// <summary>Slides up while the player is near.</summary>
public sealed class OpeningDoor : SagaBehavior
{
    /// <summary>How close the player comes before the door opens.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;

    [SagaSetting("m", Min = 0, Max = 10)]
    public float LiftHeight = 2.5f;

    [SagaSetting("m/s")] public float Speed = 3;

    [SagaSetting] public int Uses = 2;

    [SagaSetting] public string Greeting = "Hi \"you\"";

    public float NotASetting = 7;
    private Vector3 closed;
}
)cs";
} // namespace

TEST(BehaviorSettingsTests, ReadsEachSettingWithItsUnitRangeAndDefault)
{
    const auto settings = ReadBehaviorSettings(kDoor);
    ASSERT_EQ(settings.size(), 5u);
    EXPECT_EQ(settings[0].name, "OpeningDistance");
    EXPECT_EQ(settings[0].label, "Opening distance");
    EXPECT_EQ(settings[0].type, "float");
    EXPECT_EQ(settings[0].unit, "m");
    ASSERT_TRUE(settings[0].min && settings[0].max);
    EXPECT_DOUBLE_EQ(*settings[0].min, 0.0);
    EXPECT_DOUBLE_EQ(*settings[0].max, 10.0);
    EXPECT_DOUBLE_EQ(settings[0].DefaultNumber().value_or(-1), 3.0);
    EXPECT_EQ(settings[0].description, "How close the player comes before the door opens.");
    EXPECT_DOUBLE_EQ(settings[1].DefaultNumber().value_or(-1), 2.5);
    EXPECT_TRUE(settings[1].description.empty()) << "the class summary is not the field's";
    EXPECT_EQ(settings[2].name, "Speed") << "the attribute may share the field's line";
    EXPECT_EQ(settings[2].unit, "m/s");
    EXPECT_FALSE(settings[2].min.has_value());
    EXPECT_EQ(settings[3].type, "int");
    EXPECT_TRUE(settings[3].unit.empty());
    EXPECT_EQ(settings[4].type, "string");
    EXPECT_EQ(settings[4].DefaultString(), "Hi \"you\"");
    EXPECT_FALSE(settings[4].DefaultNumber().has_value());
    // Each setting knows the line of its field, so the editor can show it in the C#.
    EXPECT_EQ(settings[0].line, 8u);
    EXPECT_EQ(settings[1].line, 11u);
    EXPECT_EQ(settings[2].line, 13u) << "the attribute's own line";
}

TEST(BehaviorSettingsTests, WritesLiteralsAsCSharpDoes)
{
    EXPECT_EQ(BehaviorSettingLiteral("float", 3.0), "3");
    EXPECT_EQ(BehaviorSettingLiteral("float", 2.5), "2.5f");
    EXPECT_EQ(BehaviorSettingLiteral("double", 0.25), "0.25");
    EXPECT_EQ(BehaviorSettingLiteral("int", 4.6), "5");
    EXPECT_EQ(BehaviorSettingLiteral("string", "say \"hi\""), "\"say \\\"hi\\\"\"");
}

TEST(BehaviorSettingsTests, ChangesOnlyTheNamedDefault)
{
    const auto changed = WithBehaviorSettingDefault(kDoor, "Speed", "4.5f");
    ASSERT_TRUE(changed.has_value());
    EXPECT_NE(changed->find("public float Speed = 4.5f;"), std::string::npos) << *changed;
    EXPECT_NE(changed->find("public float OpeningDistance = 3;"), std::string::npos);
    const auto settings = ReadBehaviorSettings(*changed);
    ASSERT_EQ(settings.size(), 5u);
    EXPECT_DOUBLE_EQ(settings[2].DefaultNumber().value_or(-1), 4.5);
    EXPECT_FALSE(WithBehaviorSettingDefault(kDoor, "Missing", "1").has_value());
    EXPECT_FALSE(WithBehaviorSettingDefault(kDoor, "Spee", "1").has_value()) << "whole names only";
}

TEST(BehaviorSettingsTests, KitPiecesOfferTheirNumbersAsSettings)
{
    const auto* door = FindGameplayPiece("door");
    ASSERT_NE(door, nullptr);
    const auto settings = ReadBehaviorSettings(door->scriptSource);
    ASSERT_EQ(settings.size(), 3u);
    EXPECT_EQ(settings[0].label, "Opening distance");
    EXPECT_EQ(settings[1].label, "Lift height");
    EXPECT_EQ(settings[2].label, "Speed");
    EXPECT_EQ(settings[2].unit, "m/s");
    // Every piece that moves or reacts at a distance has something to tune.
    for (const char* id : {"player", "coin", "checkpoint", "goal", "chaser", "jump-pad",
                           "speed-pad", "moving-platform", "spinning-cube", "floating-cube"})
    {
        const auto* piece = FindGameplayPiece(id);
        ASSERT_NE(piece, nullptr) << id;
        EXPECT_FALSE(ReadBehaviorSettings(piece->scriptSource).empty()) << id;
    }
}
