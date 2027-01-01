// SPDX-License-Identifier: MPL-2.0
/// @file KitLibrary.cpp
/// @brief The Library's larger set of ready-made parts, and whole small
///        games to start from.

#include "SagaEditor/Kit/KitLibrary.h"
#include "SagaEditor/Kit/KitLibraryPlayerScripts.h"
#include "SagaEditor/Kit/KitLibraryWorldScripts.h"
#include "SagaEditor/Kit/KitLibraryGameScripts.h"

#include "SagaEditor/SceneEditing/GameplayPieces.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Scripting/NewBehavior.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>
#include <string_view>
#include <utility>
namespace SagaEditor
{
using namespace KitLibraryDetail;

namespace
{
using Json = nlohmann::json;

struct NamedScript
{
    const char* className;
    const char* source;
};

constexpr NamedScript kScripts[] = {
    {"JumpingPlayer", kJumpingPlayer},
    {"FirstPersonPlayer", kFirstPersonPlayer},
    {"SideScrollerPlayer", kSideScrollerPlayer},
    {"Platformer2DPlayer", kPlatformer2DPlayer},
    {"TopDown2DPlayer", kTopDown2DPlayer},
    {"SceneDoor", kSceneDoor},
    {"BigStar", kBigStar},
    {"ExtraLife", kExtraLife},
    {"KeyPickup", kKeyPickup},
    {"SpeedBoost", kSpeedBoost},
    {"ShieldPickup", kShieldPickup},
    {"TimeBonus", kTimeBonus},
    {"MysteryGift", kMysteryGift},
    {"RespawningCoin", kRespawningCoin},
    {"TreasureChest", kTreasureChest},
    {"LockedDoor", kLockedDoor},
    {"SteppingSwitch", kSteppingSwitch},
    {"PressurePlate", kPressurePlate},
    {"CoopPlate", kCoopPlate},
    {"CoopDoor", kCoopDoor},
    {"SwitchDoor", kSwitchDoor},
    {"CoinGate", kCoinGate},
    {"Teleporter", kTeleporter},
    {"Elevator", kElevator},
    {"SpikeTrap", kSpikeTrap},
    {"SpinningBar", kSpinningBar},
    {"PatrollingEnemy", kPatrollingEnemy},
    {"LaserGate", kLaserGate},
    {"FallZone", kFallZone},
    {"Crusher", kCrusher},
    {"FallingPlatform", kFallingPlatform},
    {"ConveyorBelt", kConveyorBelt},
    {"BlinkingPlatform", kBlinkingPlatform},
    {"OrbitingPlatform", kOrbitingPlatform},
    {"SpawnPoint", kSpawnPoint},
    {"FinishLine", kFinishLine},
    {"RoundTimer", kRoundTimer},
    {"CoinGoal", kCoinGoal},
    {"Lives", kLives},
    {"RestartKey", kRestartKey},
    {"GameRules", kGameRules},
    {"GameScreen", kGameScreen},
    {"Racer", kRacer},
    {"RaceFinish", kRaceFinish},
    {"DayNightCycle", kDayNightCycle},
    {"BackgroundMusic", kBackgroundMusic},
    {"TitleScreen", kTitleScreen},
    {"FlickeringLight", kFlickeringLight},
};

const char* ScriptSource(std::string_view className)
{
    for (const auto& script : kScripts)
        if (className == script.className) return script.source;
    return nullptr;
}

/// A Transform, turned `turnDegrees` around the up axis.
Json Place(double x, double y, double z, double sx = 1, double sy = 1, double sz = 1, double turnDegrees = 0)
{
    const double half = turnDegrees * 3.14159265358979323846 / 360.0;
    return {{"type", "Transform"}, {"position", {x, y, z}}, {"rotation", {0, std::sin(half), 0, std::cos(half)}},
            {"scale", {sx, sy, sz}}};
}

Json Cube()
{
    return {{"type", "MeshRenderer"}, {"meshAssetId", "saga.primitive.cube.mesh"},
            {"materialAssetId", "saga.primitive.cube.material"}};
}

/// A collider as big as the object: walking players stand on it and walls stop them.
Json Solid(const char* shape = "Box")
{
    return {{"type", "Collider"}, {"shape", shape}, {"size", {1, 1, 1}}, {"center", {0, 0, 0}},
            {"isTrigger", false}, {"layer", 0}, {"friction", 0.6}, {"restitution", 0}};
}

Json Runs(std::string_view className)
{
    return Json::parse(NewBehaviorAttachmentJson(PlanNewBehavior(className, "{entity}")));
}

Json Components(std::initializer_list<Json> components)
{
    Json all = Json::array();
    for (const auto& component : components) all.push_back(component);
    return all;
}

struct PartText
{
    const char* id;
    const char* name;
    const char* subcategory;
    const char* tagline;
    const char* description;
    const char* keywords;
};

KitItem Part(const PartText& text, Json components, const char* className, const char* objectName = nullptr,
             const char* category = "gameplay")
{
    KitItem item;
    item.key = std::string("saga/") + text.id;
    item.displayName = text.name;
    item.description = text.description;
    item.tagline = text.tagline;
    item.category = category;
    item.subcategory = text.subcategory;
    item.keywords = text.keywords;
    if (className)
    {
        components.push_back(Runs(className));
        const auto plan = PlanNewBehavior(className, "{entity}");
        if (const char* source = ScriptSource(className)) item.scripts.push_back({plan.fileName, source});
    }
    item.objects.push_back({objectName ? objectName : text.name, components.dump(), std::nullopt});
    return item;
}

/// A collider that only notices what passes through it, for a finish or a zone.
Json Trigger()
{
    return {{"type", "Collider"}, {"shape", "Box"}, {"size", {1, 1, 1}}, {"center", {0, 0, 0}},
            {"isTrigger", true}, {"layer", 0}, {"friction", 0.6}, {"restitution", 0}};
}

/// Goes in the Player Template: every player who joins gets a copy of it,
/// as their character, at a player start.
KitItem ForEveryPlayer(KitItem item)
{
    for (auto& object : item.objects)
        if (!object.parent)
        {
            object.kind = "Character";
            object.place = "PlayerTemplate";
        }
    return item;
}

/// A 2D picture: the engine's white square in the given color, in the middle layer.
Json Picture(double r, double g, double b)
{
    return {{"type", "Sprite"}, {"spriteAssetId", "saga.primitive.sprite-square"}, {"color", {r, g, b, 1}},
            {"flipX", false}, {"flipY", false}, {"layer", "Middle"}, {"order", 1}};
}

/// The screen darkens as the game leaves the scene and clears as it arrives.
Json Fade()
{
    return {{"type", "SceneFade"}, {"fadeOut", 0.35}, {"fadeIn", 0.35}, {"color", {0, 0, 0}}};
}

/// A picture seen from above: lower on the screen is in front.
Json PictureFromAbove(double r, double g, double b)
{
    auto look = Picture(r, g, b);
    look["sortByY"] = true;
    return look;
}

/// Nothing falls in the scene: a world seen from above.
Json NoGravity()
{
    return {{"type", "Gravity2D"}, {"gravity", {0, 0}}};
}

/// Offered only in a 2D scene.
KitItem OnlyIn2D(KitItem item)
{
    item.fits3D = false;
    return item;
}

KitItem Tinted(KitItem item, float r, float g, float b)
{
    item.cardTint = {r, g, b};
    return item;
}

KitItem Wearing(KitItem item, const char* look)
{
    item.look = look;
    return item;
}

KitItem Reading(KitItem item, std::initializer_list<const char*> controls, bool move = true)
{
    item.steeredWithMove = move;
    for (const char* control : controls) item.controls.push_back(control);
    return item;
}

std::vector<KitItem> BuildParts()
{
    std::vector<KitItem> parts;
    const auto add = [&parts](KitItem item) { parts.push_back(std::move(item)); };

    // ─── Players ────────────────────────────────────────────────────────
    add(Wearing(Reading(Part({"jumping-player", "Jumping Player", "players", "Walks and jumps",
        "Walks with W A S D, jumps with Space and falls off edges; the camera follows it.",
        "platformer obby character hero jump gravity walk controls spawn"},
        Components({Place(0, 1, 0, 0.8, 1.6, 0.8), Cube(), Solid("Capsule")}), "JumpingPlayer", "Player"),
        {"Jump"}), "saga.pearl"));
    add(Reading(Part({"first-person-player", "First Person Player", "players", "Looks with the mouse",
        "Seen through its own eyes: the mouse looks around, W A S D walks and Space jumps.",
        "fps first person shooter mouse look camera character controls"},
        Components({Place(0, 1, 0, 0.8, 1.8, 0.8), Cube(), Solid("Capsule")}), "FirstPersonPlayer", "Player"),
        {"Jump", "Look"}));
    add(Wearing(Reading(Part({"side-scroller-player", "Side-Scroller Player", "players", "Runs and jumps sideways",
        "Runs left and right with A and D, jumps with Space; for a level seen from the side.",
        "2d platformer side scroller character jump run controls"},
        Components({Place(0, 1, 0, 0.8, 1.6, 0.8), Cube(), Solid("Capsule")}), "SideScrollerPlayer", "Player"),
        {"Jump"}), "saga.ace"));

    add(OnlyIn2D(Reading(Part({"platformer-2d-player", "2D Platformer Player", "players", "Runs and jumps in 2D",
        "A side-view player made for 2D: runs with A and D, jumps with Space, a shorter hop when Space is let go early, "
        "and starts at the door it came in by.",
        "2d platformer sprite character jump run coyote double jump controls door"},
        Components({Place(0, 1, 0, 0.8, 1.2, 1), Picture(0.25, 0.55, 0.95), Solid("Capsule")}),
        "Platformer2DPlayer", "Player"), {"Jump"})));

    add(OnlyIn2D(Reading(Part({"top-down-2d-player", "Top-Down 2D Player", "players", "Walks every way, seen from above",
        "A player for a 2D world seen from above: walks in eight directions with W A S D, E plays its attack, "
        "who is lower on the screen stands in front, and nothing falls.",
        "2d top down topdown rpg zelda adventure sprite character walk eight directions attack controls door"},
        Components({Place(0, 0, 0, 0.8, 0.8, 1), PictureFromAbove(0.95, 0.6, 0.25), Solid("Capsule"), NoGravity()}),
        "TopDown2DPlayer", "Player"), {"Use"})));

    add(Reading(ForEveryPlayer(Part({"racer", "Racer", "players", "Every player's own runner",
        "Goes in the Player Template, so each player who joins races their own copy from a player start; "
        "W A S D runs and Space jumps.",
        "multiplayer players race runner character template every player copy"},
        Components({Place(0, 1, 0, 0.8, 1.6, 0.8), Cube(), Solid("Capsule")}), "Racer", "Racer")), {"Jump"}));

    // ─── Pickups ────────────────────────────────────────────────────────
    add(Wearing(Part({"big-star", "Big Star", "pickups", "Worth five coins",
        "The nearest player earns five coins for themselves and the shared total.",
        "star collectible pickup score bonus coins"},
        Components({Place(0, 1, 0, 0.8, 0.8, 0.2), Cube()}), "BigStar"), "saga.star"));
    add(Wearing(Part({"extra-life", "Extra Life", "pickups", "One more life",
        "A beating heart that gives the player one more life.",
        "heart life health 1up pickup"},
        Components({Place(0, 1, 0, 0.6, 0.6, 0.3), Cube()}), "ExtraLife"), "saga.heart"));
    add(Wearing(Part({"key", "Key", "pickups", "Opens a locked door",
        "Only the player who picks it up can spend it on a Locked Door or a Treasure Chest.",
        "key unlock door chest pickup"},
        Components({Place(0, 1, 0, 0.3, 0.7, 0.1), Cube()}), "KeyPickup"), "saga.key"));
    add(Wearing(Part({"speed-boost", "Speed Boost", "pickups", "Faster for a while",
        "A lightning bolt that makes the player faster for five seconds.",
        "speed boost fast run power up lightning bolt"},
        Components({Place(0, 1, 0, 0.4, 0.8, 0.15), Cube()}), "SpeedBoost"), "mix.bolt"));
    add(Wearing(Part({"shield", "Shield", "pickups", "Safe for a while",
        "Protects only the player who picks it up from lava, spikes and enemies.",
        "shield protect invincible power up safe"},
        Components({Place(0, 1, 0, 0.7, 0.8, 0.15), Cube()}), "ShieldPickup"), "mix.shield"));
    add(Wearing(Part({"extra-time", "Extra Time", "pickups", "More seconds",
        "An hourglass that adds ten seconds to a Round Timer.",
        "time bonus hourglass clock seconds timer"},
        Components({Place(0, 1, 0, 0.4, 0.7, 0.4), Cube()}), "TimeBonus"), "mix.hourglass"));
    add(Wearing(Part({"mystery-gift", "Mystery Gift", "pickups", "A random surprise",
        "A gift box that gives a few coins, a big pile of them or an extra life.",
        "gift present box random surprise loot reward"},
        Components({Place(0, 0.5, 0, 0.8, 0.8, 0.8), Cube()}), "MysteryGift"), "mix.gift"));
    add(Wearing(Part({"respawning-coin", "Respawning Coin", "pickups", "Comes back",
        "The nearest player takes the coin. It reappears after a few seconds.",
        "coin money collectible respawn regrow farm"},
        Components({Place(0, 1, 0, 0.6, 0.6, 0.15), Cube()}), "RespawningCoin"), "saga.coin"));
    add(Wearing(Part({"treasure-chest", "Treasure Chest", "pickups", "Opens with a key",
        "The player who spends a key gets the coins.",
        "treasure chest loot reward key coins"},
        Components({Place(0, 0.4, 0, 1.2, 0.8, 0.8), Cube(), Solid()}), "TreasureChest"), "saga.chest"));

    // ─── Doors and switches ─────────────────────────────────────────────
    add(Tinted(Part({"locked-door", "Locked Door", "doors", "Opens with a key",
        "Bring your own key to open the door for everyone.",
        "door locked key gate unlock"},
        Components({Place(0, 1.5, 0, 2, 3, 0.3), Cube(), Solid()}), "LockedDoor"), 0.62f, 0.35f, 0.9f));
    add(Wearing(Part({"switch", "Switch", "doors", "Step on to flip",
        "Stepping on it turns its channel on or off; Switch Doors on the channel open while it is on.",
        "switch toggle lever button channel puzzle"},
        Components({Place(0, 0.1, 0, 0.8, 0.2, 0.8), Cube()}), "SteppingSwitch"), "mix.toggle"));
    add(Wearing(Part({"pressure-plate", "Pressure Plate", "doors", "On while stood on",
        "On only while the player stands on it; Switch Doors on its channel stay open meanwhile.",
        "pressure plate button floor switch channel puzzle"},
        Components({Place(0, 0.05, 0, 1.2, 0.1, 1.2), Cube()}), "PressurePlate"), "mix.plate"));
    auto coopPlate = Wearing(Part({"coop-plate", "Co-op Plate", "doors", "Stand here together",
        "Turns green when a player stands on it. Choose it in the Co-op Door settings.",
        "co-op coop multiplayer pressure plate button team puzzle"},
        Components({Place(0, 0.05, 0, 1.6, 0.1, 1.6), Cube()}), "CoopPlate"), "mix.plate");
    coopPlate.fits2D = false;
    add(std::move(coopPlate));
    auto coopDoor = Tinted(Part({"coop-door", "Co-op Door", "doors", "Two players open it",
        "Choose two Co-op Plates in Settings. Different players stand on them to open the door for good.",
        "co-op coop multiplayer door gate two players pressure plates team puzzle"},
        Components({Place(0, 1.5, 0, 3, 3, 0.3), Cube(), Solid()}), "CoopDoor"), 0.3f, 0.5f, 0.95f);
    coopDoor.fits2D = false;
    add(std::move(coopDoor));
    add(Tinted(Part({"switch-door", "Switch Door", "doors", "Opened from afar",
        "Slides open while a Switch or Pressure Plate on its channel is on.",
        "door gate switch channel remote puzzle"},
        Components({Place(0, 1.5, 0, 2, 3, 0.3), Cube(), Solid()}), "SwitchDoor"), 0.3f, 0.5f, 0.95f));
    add(Tinted(Part({"coin-gate", "Coin Gate", "doors", "Opens for coins",
        "Stays shut until the player has ten coins, then sinks into the ground.",
        "gate door coins pay toll barrier"},
        Components({Place(0, 1.5, 0, 4, 3, 0.4), Cube(), Solid()}), "CoinGate"), 1.0f, 0.78f, 0.25f));
    add(Wearing(Part({"teleporter", "Teleporter", "doors", "Sends the player away",
        "Steps the player to the Teleport Exit, or to any object you name.",
        "teleport portal warp jump door"},
        Components({Place(0, 0.1, 0, 1.2, 0.2, 1.2), Cube()}), "Teleporter"), "mix.portal"));
    add(Wearing(Part({"teleport-exit", "Teleport Exit", "doors", "Where teleports land",
        "Where a Teleporter sends the player.",
        "teleport exit portal arrive destination marker"},
        Components({Place(0, 0.05, 0, 1, 0.1, 1), Cube()}), nullptr), "mix.pin"));
    add(Tinted(Part({"elevator", "Elevator", "doors", "Lifts the player",
        "Rises when the player steps on, waits at the top and comes back down.",
        "elevator lift platform up down"},
        Components({Place(0, 0.25, 0, 3, 0.5, 3), Cube(), Solid()}), "Elevator"), 0.7f, 0.75f, 0.8f));
    add(Tinted(Part({"scene-door", "Scene Door", "doors", "Leads to another scene",
        "Walk in to go to another scene of the game, 2D or 3D, arriving at the object named there, "
        "such as its door back; the screen fades on the way.",
        "scene door level house portal 2d 3d go to scene enter exit fade"},
        Components({Place(0, 1, 0, 1, 2, 0.4), Cube(), Fade()}), "SceneDoor"), 0.62f, 0.42f, 0.25f));

    // ─── Hazards and enemies ────────────────────────────────────────────
    add(Tinted(Part({"spike-trap", "Spike Trap", "hazards", "Pops up and down",
        "Spikes that keep popping up; touching them while up sends the player back.",
        "spikes trap danger kill hazard floor"},
        Components({Place(0, 0.15, 0, 2, 0.3, 2), Cube()}), "SpikeTrap"), 0.85f, 0.25f, 0.25f));
    add(Tinted(Part({"spinning-bar", "Spinning Bar", "hazards", "Sweeps around",
        "A long bar that sweeps around; getting hit sends the player back.",
        "spinner sweeper bar obstacle obby danger rotate"},
        Components({Place(0, 0.6, 0, 0.3, 0.3, 8), Cube()}), "SpinningBar"), 0.95f, 0.3f, 0.25f));
    add(Wearing(Part({"patrolling-enemy", "Patrolling Enemy", "hazards", "Walks back and forth",
        "An enemy that walks back and forth; touching it sends the player back.",
        "enemy patrol guard monster npc walk danger"},
        Components({Place(0, 0.5, 0, 1, 1, 1), Cube()}), "PatrollingEnemy"), "saga.crab"));
    add(Tinted(Part({"laser-gate", "Laser Gate", "hazards", "Blinks on and off",
        "A laser that switches on and off; crossing it while on sends the player back.",
        "laser beam gate trap danger timing"},
        Components({Place(0, 1, 0, 4, 2, 0.1), Cube()}), "LaserGate"), 1.0f, 0.15f, 0.2f));
    add(Tinted(Part({"fall-zone", "Fall Zone", "hazards", "Catches falls",
        "An invisible floor under the course; a player who falls below it goes back.",
        "void kill zone fall death respawn reset"},
        Components({Place(0, -10, 0, 100, 0.2, 100), Cube()}), "FallZone"), 0.55f, 0.2f, 0.75f));
    add(Tinted(Part({"crusher", "Crusher", "hazards", "Slams down",
        "A heavy block that rises slowly and slams down on whoever is below.",
        "crusher thwomp smash press trap danger"},
        Components({Place(0, 1, 0, 2, 1, 2), Cube(), Solid()}), "Crusher"), 0.45f, 0.45f, 0.5f));

    // ─── Moving parts ───────────────────────────────────────────────────
    add(Tinted(Part({"falling-platform", "Falling Platform", "movement", "Drops when stood on",
        "Shakes and drops away soon after the player steps on it, then comes back.",
        "falling platform crumble collapse obby"},
        Components({Place(0, 0.25, 0, 3, 0.5, 3), Cube(), Solid()}), "FallingPlatform"), 1.0f, 0.6f, 0.2f));
    add(Tinted(Part({"conveyor-belt", "Conveyor Belt", "movement", "Carries the player",
        "A moving floor that carries the player the way it faces.",
        "conveyor belt treadmill push move floor"},
        Components({Place(0, 0.1, 0, 2, 0.2, 6), Cube(), Solid()}), "ConveyorBelt"), 0.35f, 0.35f, 0.4f));
    add(Tinted(Part({"blinking-platform", "Blinking Platform", "movement", "Comes and goes",
        "A platform that is there for a while, then vanishes for a while.",
        "blink disappear vanish timed platform obby"},
        Components({Place(0, 0.25, 0, 3, 0.5, 3), Cube(), Solid()}), "BlinkingPlatform"), 0.62f, 0.35f, 0.9f));
    add(Tinted(Part({"orbiting-platform", "Orbiting Platform", "movement", "Goes around",
        "A platform that travels around a circle.",
        "orbit circle round moving platform carousel"},
        Components({Place(0, 0.25, 0, 2.5, 0.5, 2.5), Cube(), Solid()}), "OrbitingPlatform"), 0.3f, 0.75f, 0.5f));

    // ─── Checkpoints and goals ──────────────────────────────────────────
    add(Tinted(Part({"spawn-point", "Spawn Point", "goals", "Where play starts",
        "Puts the player here when Play starts, and back here until a checkpoint is reached.",
        "spawn start begin respawn location pad"},
        Components({Place(0, 0.05, 0, 2, 0.1, 2), Cube()}), "SpawnPoint"), 0.35f, 0.65f, 1.0f));
    add(Tinted(Part({"finish-line", "Finish Line", "goals", "Times the race",
        "The end of a race: says how long the run took and keeps the best time.",
        "finish line race end win timer lap"},
        Components({Place(0, 0.05, 0, 6, 0.1, 1), Cube()}), "FinishLine"), 0.95f, 0.95f, 0.95f));

    add(Tinted(Part({"race-finish", "Race Finish", "goals", "First one home wins",
        "The end of a race for several players: keeps the race's clock and counts who is home, "
        "the same for every player, and turns green for the winner.",
        "finish race multiplayer win first players clock"},
        Components({Place(0, 1.1, 0, 6, 2, 0.5), Cube(), Trigger()}), "RaceFinish", "Finish"), 0.95f, 0.95f, 0.95f));

    // ─── Game rules ─────────────────────────────────────────────────────
    add(Tinted(Part({"game", "Game", "rules", "Rules every player shares",
        "Holds the rules of the whole game and the numbers every player sees, such as a score. "
        "It has no shape and runs on the server.",
        "game rules server score shared multiplayer every player variable"},
        Components({Place(0, 0, 0)}), "GameRules"), 0.45f, 0.5f, 0.6f));
    add(Tinted(Part({"game-screen", "Screen", "rules", "Shows the score",
        "Shows the coins, lives and time the Kit's parts keep, and what the game says, on the game screen. "
        "Saga adds it with the first Kit part that needs it.",
        "screen hud score text message say show display coins lives time ui"},
        Components({Place(0, 0, 0)}), "GameScreen"), 0.45f, 0.5f, 0.6f));
    add(Wearing(Part({"round-timer", "Round Timer", "rules", "Time limit",
        "Gives the round a time limit, then starts the scene again; hides in Play.",
        "timer countdown clock time limit round"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "RoundTimer"), "mix.timer"));
    add(Wearing(Part({"coin-goal", "Coin Goal", "rules", "Win by collecting",
        "Wins the game once the player has ten coins; hides in Play.",
        "win goal coins target collect score"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "CoinGoal"), "mix.trophy"));
    add(Wearing(Part({"lives", "Lives", "rules", "Three tries",
        "Three lives each. Losing the last one restarts only that player in multiplayer.",
        "lives health game over tries hearts"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "Lives"), "mix.medal"));
    add(Wearing(Reading(Part({"restart-key", "Restart Key", "rules", "R to retry",
        "Starts the scene again when the player presses R; hides in Play.",
        "restart reset retry reload key"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "RestartKey"), {"Restart"}, false), "mix.replay"));
    add(Wearing(Part({"music", "Background Music", "rules", "Plays music",
        "Plays music round and round while the game runs, on into the next scene; hides in Play.",
        "music song tune background loop sound audio"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "BackgroundMusic"), "mix.audio"));
    add(Wearing(Reading(Part({"title-screen", "Title Screen", "rules", "Press Space to play",
        "Shows the game's name until the player presses Space, then goes to the scene where the game "
        "begins; put it in a scene of its own and hides in Play.",
        "title screen start menu main menu press start intro splash"},
        Components({Place(0, 0.5, 0, 0.6, 0.6, 0.6), Cube()}), "TitleScreen"), {"Jump"}, false), "mix.play"));

    // ─── Lighting ───────────────────────────────────────────────────────
    if (const auto* sun = FindSceneObjectPreset("light"))
    {
        auto components = Json::parse(sun->componentsJson);
        for (auto& component : components)
            if (component.value("type", std::string{}) == "Transform")
                component = Place(0, 10, 0, 1, 1, 1);
        add(Part({"day-night-sun", "Day and Night", "lighting", "The sun goes around",
            "A sun that crosses the sky, so the scene passes from morning through night.",
            "day night cycle sun sky time lighting"},
            components, "DayNightCycle", "Sun", "effects"));
    }
    add(Part({"flickering-lamp", "Flickering Lamp", "lighting", "Flickers like a candle",
        "A warm lamp light that flickers and now and then blinks off.",
        "lamp light candle torch flicker spooky horror"},
        Components({Place(0, 2.5, 0),
                    Json{{"type", "PointLight"}, {"color", {1, 0.86, 0.6}}, {"intensity", 6}, {"range", 10}}}),
        "FlickeringLight", "Lamp", "effects"));

    // ─── Solid shapes ───────────────────────────────────────────────────
    add(Tinted(Part({"baseplate", "Baseplate", "shapes", "Solid ground",
        "A big solid floor that walking players stand on.",
        "baseplate ground floor base terrain solid"},
        Components({Place(0, -0.5, 0, 64, 1, 64), Cube(), Solid()}), nullptr, nullptr, "basics"), 0.55f, 0.6f, 0.55f));
    add(Part({"solid-block", "Solid Block", "shapes", "Players stand on it",
        "A block that walking players stand on and bump into.",
        "block wall brick platform solid part"},
        Components({Place(0, 0.5, 0, 2, 1, 2), Cube(), Solid()}), nullptr, nullptr, "basics"));
    return parts;
}

// ─── Templates ─────────────────────────────────────────────────────────

/// Finds a ready-made part by id among the Add menu's pieces and the
/// Library's parts.
struct Source
{
    std::string componentsJson;
    std::string objectName;
    std::vector<KitScript> scripts;
};

Source SourceOf(const std::vector<KitItem>& parts, std::string_view id)
{
    if (const auto* piece = FindGameplayPiece(id))
        return {piece->componentsJson, piece->displayName, {{piece->scriptFileName, piece->scriptSource}}};
    for (const auto& part : parts)
        if (part.key == "saga/" + std::string(id) && !part.objects.empty())
            return {part.objects.front().componentsJson, part.objects.front().name, part.scripts};
    return {};
}

class TemplateBuilder
{
public:
    TemplateBuilder(const std::vector<KitItem>& parts, const PartText& text) : parts_(parts)
    {
        item_.key = std::string("saga/") + text.id;
        item_.displayName = text.name;
        item_.description = text.description;
        item_.tagline = text.tagline;
        item_.category = "templates";
        item_.keywords = text.keywords;
        item_.objects.push_back({text.name, Json::array({Place(0, 0, 0)}).dump(), std::nullopt});
    }

    /// A copy of the part `id`, standing at x, y, z with its own size, or
    /// the part's size when `scale` is empty.
    TemplateBuilder& Add(std::string_view id, double x, double y, double z,
                         std::optional<std::array<double, 3>> scale = std::nullopt, double turn = 0,
                         const char* name = nullptr)
    {
        const auto source = SourceOf(parts_, id);
        auto components = Json::parse(source.componentsJson, nullptr, false);
        if (!components.is_array()) return *this;
        for (auto& component : components)
            if (component.value("type", std::string{}) == "Transform")
            {
                const auto size = component.value("scale", Json::array({1, 1, 1}));
                component = scale ? Place(x, y, z, (*scale)[0], (*scale)[1], (*scale)[2], turn)
                                  : Place(x, y, z, size[0].get<double>(), size[1].get<double>(),
                                          size[2].get<double>(), turn);
            }
        item_.objects.push_back({name ? name : source.objectName, components.dump(), std::size_t{0}});
        for (const auto& script : source.scripts)
            if (std::none_of(item_.scripts.begin(), item_.scripts.end(),
                             [&script](const KitScript& kept) { return kept.fileName == script.fileName; }))
                item_.scripts.push_back(script);
        return *this;
    }

    /// A copy of the part `id` in the Player Template, outside the template's
    /// object: each player who joins gets their own, at a player start.
    TemplateBuilder& ForEveryPlayer(std::string_view id, double x, double y, double z)
    {
        Add(id, x, y, z);
        auto& object = item_.objects.back();
        object.parent.reset();
        object.kind = "Character";
        object.place = "PlayerTemplate";
        return *this;
    }

    /// Where a joining player's character starts; players take them in turn.
    TemplateBuilder& Start(const char* name, double x, double y, double z)
    {
        item_.objects.push_back({name, Components({Place(x, y, z)}).dump(), std::size_t{0}, "PlayerStart", {}});
        return *this;
    }

    /// A solid block: ground, a wall or a platform.
    TemplateBuilder& Block(const char* name, double x, double y, double z, double sx, double sy, double sz)
    {
        item_.objects.push_back({name, Components({Place(x, y, z, sx, sy, sz), Cube(), Solid()}).dump(), std::size_t{0}});
        return *this;
    }

    TemplateBuilder& Controls(std::initializer_list<const char*> controls, bool move = true)
    {
        item_.steeredWithMove = item_.steeredWithMove || move;
        for (const char* control : controls)
            if (std::find(item_.controls.begin(), item_.controls.end(), control) == item_.controls.end())
                item_.controls.push_back(control);
        return *this;
    }

    /// The Saga Assets model its card shows; the parts keep their own shapes.
    TemplateBuilder& Card(const char* look)
    {
        item_.look = look;
        return *this;
    }

    KitItem Done(float r, float g, float b, bool fits2D = false)
    {
        item_.cardTint = {r, g, b};
        item_.fits2D = fits2D;
        return std::move(item_);
    }

private:
    const std::vector<KitItem>& parts_;
    KitItem item_;
};

using Size = std::array<double, 3>;

std::vector<KitItem> BuildTemplates(const std::vector<KitItem>& parts)
{
    std::vector<KitItem> templates;

    // An obstacle course: jump from platform to platform over lava.
    TemplateBuilder obby(parts, {"template-obby", "Obstacle Course", "", "Jump to the flag",
        "A course of platforms over lava, with a checkpoint, moving parts and a finish flag.",
        "obby obstacle course parkour platformer template starter"});
    obby.Block("Start Pad", 0, -0.5, 0, 8, 1, 8)
        .Add("jumping-player", 0, 1, 0)
        .Add("lava", 0, -0.9, 22, Size{14, 0.1, 40})
        .Block("Step", 0, -0.5, 7, 3, 1, 3)
        .Block("Step", 3, 0, 11, 3, 1, 3)
        .Add("moving-platform", -1, 0.5, 16, Size{3, 0.3, 3})
        .Add("spinning-bar", 0, 1, 22, Size{0.3, 0.3, 7})
        .Block("Middle Pad", 0, 0, 22, 6, 1, 6)
        .Add("checkpoint", 2, 1.5, 22)
        .Add("falling-platform", 0, 0.5, 28)
        .Add("jump-pad", 0, 0.55, 32)
        .Block("Ledge", 0, 0, 32, 3, 1, 3)
        .Add("blinking-platform", 0, 1.5, 37)
        .Block("Finish Pad", 0, 1.5, 43, 8, 1, 8)
        .Add("coin", -2, 3, 43)
        .Add("coin", 2, 3, 43)
        .Add("goal", 0, 3.5, 45)
        .Add("fall-zone", 0, -8, 22, Size{80, 0.2, 80})
        .Add("restart-key", 5, 1, 0)
        .Controls({"Jump", "Restart"});
    obby.Card("saga.flag");
    templates.push_back(obby.Done(0.95f, 0.5f, 0.2f));

    // Collect the coins before time runs out.
    TemplateBuilder collect(parts, {"template-coin-collect", "Coin Collector", "", "Grab coins in time",
        "Collect ten coins before the timer runs out, while a chaser hunts you.",
        "coins collect timer score race against time template starter"});
    collect.Block("Ground", 0, -0.5, 0, 30, 1, 30)
        .Add("player", 0, 0.8, 0);
    for (int index = 0; index < 12; ++index)
    {
        const double angle = index * 3.14159265358979323846 / 6.0;
        const double radius = index % 2 ? 6.0 : 11.0;
        collect.Add("coin", std::cos(angle) * radius, 1, std::sin(angle) * radius);
    }
    collect.Add("big-star", 0, 1, 12)
        .Add("extra-time", -12, 1, 0)
        .Add("chaser", 10, 0.6, -10)
        .Add("round-timer", -13, 0.5, -13)
        .Add("coin-goal", 13, 0.5, -13)
        .Controls({});
    collect.Card("saga.coin");
    templates.push_back(collect.Done(1.0f, 0.78f, 0.25f));

    // A race for two or more players, each running their own racer.
    TemplateBuilder duel(parts, {"template-race-for-two", "Race for Two", "", "First one home wins",
        "Two or more players race their own runners from the start to the finish; everyone sees the same "
        "clock, and the first one home wins.",
        "multiplayer race two players versus duel finish template starter"});
    duel.Block("Track", 0, -0.5, 30, 10, 1, 64)
        .Start("Player Start 1", -2, 0.1, 0)
        .Start("Player Start 2", 2, 0.1, 0)
        .Block("Hurdle", 0, 0.4, 14, 10, 0.8, 0.6)
        .Block("Hurdle", 0, 0.6, 28, 10, 1.2, 0.6)
        .Block("Step", -3, 0.5, 40, 4, 1, 4)
        .Block("Step", 3, 1, 46, 4, 2, 4)
        .Add("race-finish", 0, 1.1, 58)
        .Add("game", 0, 0, -6)
        .ForEveryPlayer("racer", 0, 1, 0)
        .Controls({"Jump"});
    duel.Card("mix.trophy");
    templates.push_back(duel.Done(0.35f, 0.75f, 0.95f));

    // Survive in a walled arena.
    TemplateBuilder arena(parts, {"template-arena", "Survival Arena", "", "Outlast the enemies",
        "A walled arena with chasers, spikes and pickups: survive the round with three lives.",
        "arena survival enemies battle fight lives template starter"});
    arena.Block("Arena Floor", 0, -0.5, 0, 32, 1, 32)
        .Block("Wall", 0, 1, 16, 32, 3, 0.5).Block("Wall", 0, 1, -16, 32, 3, 0.5)
        .Block("Wall", 16, 1, 0, 0.5, 3, 32).Block("Wall", -16, 1, 0, 0.5, 3, 32)
        .Add("jumping-player", 0, 1, 0)
        .Add("chaser", 10, 0.6, 10).Add("chaser", -10, 0.6, 10).Add("chaser", 10, 0.6, -10)
        .Add("patrolling-enemy", -12, 0.5, -6, std::nullopt, 0)
        .Add("spike-trap", 5, 0.15, 0).Add("spike-trap", -5, 0.15, 0).Add("spike-trap", 0, 0.15, -6)
        .Add("spinning-bar", 0, 0.6, 8, Size{0.3, 0.3, 9})
        .Add("shield", -8, 1, -8).Add("extra-life", 8, 1, -8)
        .Add("coin", 0, 1, 12).Add("coin", -12, 1, 0).Add("coin", 12, 1, 0)
        .Add("lives", -14, 0.5, 14)
        .Add("round-timer", 14, 0.5, 14)
        .Controls({"Jump"});
    arena.Card("mix.shield");
    templates.push_back(arena.Done(0.85f, 0.25f, 0.25f));

    // A running race against the clock.
    TemplateBuilder race(parts, {"template-race", "Race Track", "", "Beat the best time",
        "A track with speed pads, jumps and checkpoints that times every run to the finish.",
        "race track running speed time trial finish template starter"});
    race.Block("Track", 0, -0.5, 30, 8, 1, 70)
        .Add("jumping-player", 0, 1, 0)
        .Add("speed-pad", 0, 0.05, 6, std::nullopt, 180)
        .Add("conveyor-belt", 0, 0.1, 14, Size{4, 0.2, 6}, 180)
        .Add("checkpoint", 3.5, 1, 20)
        .Add("jump-pad", 0, 0.05, 26)
        .Add("lava", 0, -0.4, 31, Size{8, 0.1, 4})
        .Add("speed-pad", -2, 0.05, 38, std::nullopt, 180).Add("speed-pad", 2, 0.05, 38, std::nullopt, 180)
        .Add("laser-gate", 0, 1, 46, Size{8, 2, 0.1})
        .Add("checkpoint", -3.5, 1, 50)
        .Add("big-star", 0, 1, 56)
        .Add("finish-line", 0, 0.05, 63, Size{8, 0.1, 1})
        .Add("fall-zone", 0, -8, 30, Size{60, 0.2, 100})
        .Add("restart-key", 5, 1, 0)
        .Controls({"Jump", "Restart"});
    race.Card("mix.trophy");
    templates.push_back(race.Done(0.3f, 0.6f, 1.0f));

    // A level seen from the side.
    TemplateBuilder side(parts, {"template-platformer-2d", "Side-Scrolling Level", "", "Run and jump right",
        "A side-view level: run right over gaps and enemies, collect coins and reach the flag.",
        "2d platformer side scroller level mario run jump template starter"});
    side.Block("Ground", 6, -0.5, 0, 18, 1, 4)
        .Add("side-scroller-player", 0, 1, 0)
        .Add("coin", 4, 1.5, 0).Add("coin", 5, 1.5, 0).Add("coin", 6, 1.5, 0)
        .Block("Platform", 18, 1, 0, 4, 1, 4)
        .Add("patrolling-enemy", 10, 0.5, 0, std::nullopt, -90)
        .Add("moving-platform", 24, 2, 0, Size{3, 0.3, 3})
        .Block("Platform", 31, 2.5, 0, 4, 1, 4)
        .Add("checkpoint", 31, 4, 0)
        .Add("coin", 30, 4, 0).Add("coin", 32, 4, 0)
        .Add("falling-platform", 36, 2.5, 0)
        .Add("spike-trap", 41, 0.15, 0)
        .Block("Ground", 44, -0.5, 0, 14, 1, 4)
        .Add("big-star", 46, 2, 0)
        .Add("goal", 50, 1.5, 0)
        .Controls({"Jump"});
    side.Card("saga.ace");
    templates.push_back(side.Done(0.3f, 0.75f, 0.45f, true));

    // A small maze seen through the player's eyes.
    TemplateBuilder maze(parts, {"template-first-person", "First Person Maze", "", "Find the way out",
        "A maze seen through your own eyes: find the key, open the door and reach the flag.",
        "fps first person maze explore key door template starter"});
    maze.Block("Floor", 0, -0.5, 0, 24, 1, 24)
        .Block("Wall", 0, 1.5, 12, 24, 3, 0.5).Block("Wall", 0, 1.5, -12, 24, 3, 0.5)
        .Block("Wall", 12, 1.5, 0, 0.5, 3, 24).Block("Wall", -12, 1.5, 0, 0.5, 3, 24)
        .Block("Wall", -4, 1.5, -4, 0.5, 3, 16).Block("Wall", 4, 1.5, 4, 0.5, 3, 16)
        .Block("Wall", 2, 1.5, -4, 4, 3, 0.5).Block("Wall", -6, 1.5, 6, 4, 3, 0.5)
        .Add("first-person-player", -8, 1, -8)
        .Add("key", 8, 1, -8)
        .Add("locked-door", 8, 1.5, 6, Size{4, 3, 0.3})
        .Add("coin", -8, 1, 0).Add("coin", 0, 1, -8).Add("coin", 0, 1, 8)
        .Add("flickering-lamp", 0, 2.5, 0)
        .Add("goal", 8, 1.5, 10)
        .Controls({"Jump", "Look"});
    maze.Card("mix.torch");
    templates.push_back(maze.Done(0.45f, 0.45f, 0.55f));
    return templates;
}

} // namespace

const std::vector<KitItem>& KitLibraryParts()
{
    static const std::vector<KitItem> parts = BuildParts();
    return parts;
}

const std::vector<KitItem>& KitTemplates()
{
    static const std::vector<KitItem> templates = BuildTemplates(KitLibraryParts());
    return templates;
}

} // namespace SagaEditor
