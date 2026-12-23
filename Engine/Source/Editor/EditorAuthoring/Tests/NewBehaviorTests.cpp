// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Scripting/NewBehavior.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

using namespace SagaEditor;

TEST(NewBehaviorTests, TypedTextBecomesAReadableClassName)
{
    EXPECT_EQ(BehaviorClassNameFromText("door opener"), "DoorOpener");
    EXPECT_EQ(BehaviorClassNameFromText("Kap\xC4\xB1 a\xC3\xA7\xC4\xB1" "c\xC4\xB1"), "KapiAcici"); // Turkish letters
    EXPECT_EQ(BehaviorClassNameFromText("  coinSpin! "), "CoinSpin");
    EXPECT_EQ(BehaviorClassNameFromText("3d lift"), "Behavior3dLift");
    EXPECT_EQ(BehaviorClassNameFromText("!!"), "");
}

// The same cases the script tools use for BehaviorIdentity.FromClassName.
TEST(NewBehaviorTests, BehaviorIdFollowsTheScriptToolsRule)
{
    EXPECT_EQ(BehaviorIdFromClassName("StarterArena.DoorController"),
        "behavior://project/starter-arena.door-controller");
    EXPECT_EQ(BehaviorIdFromClassName("Coin"), "behavior://project/coin");
    EXPECT_EQ(BehaviorIdFromClassName("HUDController"), "behavior://project/hud-controller");
    EXPECT_EQ(BehaviorIdFromClassName("Level2Boss"), "behavior://project/level2-boss");
    EXPECT_EQ(BehaviorIdFromClassName("Game.my_door"), "behavior://project/game.my-door");
    EXPECT_EQ(BehaviorIdFromClassName(""), "");
}

TEST(NewBehaviorTests, PlanMakesTheFileTheIdAndASceneUniqueAttachment)
{
    const auto plan = PlanNewBehavior("kap\xC4\xB1 a\xC3\xA7\xC4\xB1" "c\xC4\xB1", "door-root");
    EXPECT_EQ(plan.className, "KapiAcici");
    EXPECT_EQ(plan.fileName, "KapiAcici.cs");
    EXPECT_EQ(plan.behaviorModuleId, "behavior://project/kapi-acici");
    EXPECT_EQ(plan.attachmentId, "attachment://door-root/kapi-acici");
    EXPECT_TRUE(PlanNewBehavior("??", "door-root").className.empty());

    const auto json = nlohmann::json::parse(NewBehaviorAttachmentJson(plan));
    EXPECT_EQ(json["type"], "BehaviorAttachment");
    EXPECT_EQ(json["behaviorModuleId"], plan.behaviorModuleId);
    EXPECT_EQ(json["attachmentId"], plan.attachmentId);
    EXPECT_EQ(json["enabled"], true);
    EXPECT_TRUE(json["requiredCapabilities"].empty());

    const auto source = NewBehaviorSource(plan.className);
    EXPECT_NE(source.find("public sealed class KapiAcici : SagaBehavior"), std::string::npos);
    EXPECT_EQ(source.find("SagaBehaviorModule"), std::string::npos);
}

// A behavior in a namespace gets its id from namespace and class, as the
// script tools give it, so the Inspector can find the file to open.
TEST(NewBehaviorTests, BehaviorIdsDeclaredInASourceFileIncludeTheNamespace)
{
    const std::string fileScoped =
        "using SagaEngine.Scripting;\n"
        "namespace StarterArena;\n"
        "// class NotThisOne : SagaBehavior\n"
        "public sealed class DoorController : SagaBehavior\n{\n}\n";
    EXPECT_EQ(BehaviorIdsDeclaredIn(fileScoped),
              std::vector<std::string>{"behavior://project/starter-arena.door-controller"});

    const std::string blockScoped =
        "namespace Game.Arena\n{\n"
        "    public class CoinSpin : SagaBehavior { }\n"
        "    internal sealed class Helper { }\n"
        "}\n";
    EXPECT_EQ(BehaviorIdsDeclaredIn(blockScoped),
              std::vector<std::string>{"behavior://project/game.arena.coin-spin"});

    EXPECT_EQ(BehaviorIdsDeclaredIn("public class Lift : SagaBehavior {}"),
              std::vector<std::string>{"behavior://project/lift"});
    EXPECT_TRUE(BehaviorIdsDeclaredIn("public class Plain {}").empty());
}

// The Code Box counts the objects a script runs on, whichever way the
// scene names it.
TEST(NewBehaviorTests, AScriptAnswersToItsAttributeItsClassesAndItsFileName)
{
    const std::string source =
        "[SagaBehaviorModule(\"behavior://project/lift-v2\")]\n"
        "public sealed class OpeningDoor : SagaBehavior\n{\n}\n";
    EXPECT_EQ(BehaviorIdsOfScript(source, "OpeningDoor"),
              (std::vector<std::string>{"behavior://project/lift-v2", "behavior://project/opening-door"}));
    EXPECT_EQ(BehaviorIdsOfScript("public class Plain {}", "Helpers"),
              std::vector<std::string>{"behavior://project/helpers"});
}
