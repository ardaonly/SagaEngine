// SPDX-License-Identifier: MPL-2.0
/// @file GameplayPieces.cpp
/// @brief The built-in ready-made game pieces and the C# each one runs.

#include "SagaEditor/SceneEditing/GameplayPieces.h"

#include "SagaEditor/Scripting/NewBehavior.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <utility>

namespace SagaEditor
{
namespace
{
// The scripts use only the engine's high-level C# and need no package:
// they move objects themselves, so they work without physics. Coins and
// doors look for the object whose id is "player", which is what the Player
// piece gets when it is the scene's first player.

constexpr const char* kSpinning = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Turns its object all the time.
/// </summary>
public sealed class SpinningObject : SagaBehavior
{
    /// <summary>How far it turns each second.</summary>
    [SagaSetting("deg/s", Min = 0, Max = 720)]
    public float TurnSpeed = 90;

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, TurnSpeed * deltaTime, 0);
    }
}
)cs";

constexpr const char* kFloating = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Floats up and down: up for a second, then back down for a second.
/// </summary>
public sealed class FloatingObject : SagaBehavior
{
    /// <summary>How fast it rises and sinks.</summary>
    [SagaSetting("m/s", Min = 0, Max = 5)]
    public float Speed = 0.5f;

    private float direction = 1;

    public override void OnUpdate(float deltaTime)
    {
        Self.Move(0, direction * Speed * deltaTime, 0);
        if (Every(1))
        {
            direction = -direction;
        }
    }
}
)cs";

constexpr const char* kPlatform = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Slides back and forth: two seconds one way, then two seconds back.
/// </summary>
public sealed class MovingPlatform : SagaBehavior
{
    /// <summary>How fast it slides; it goes twice this far each way.</summary>
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 1.5f;

    private float direction = 1;

    public override void OnUpdate(float deltaTime)
    {
        Self.Move(direction * Speed * deltaTime, 0, 0);
        if (Every(2))
        {
            direction = -direction;
        }
    }
}
)cs";

constexpr const char* kCoin = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A gold coin that spins. When the player comes within a meter, it adds
/// one to the shared "coins" count and disappears.
/// </summary>
public sealed class CollectibleCoin : SagaBehavior
{
    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    public override void OnStart()
    {
        Self.Color = Color.Gold;
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 180 * deltaTime, 0);
        if (IsNear("player", PickupDistance))
        {
            Shared.Change("coins", 1);
            Log.Info("Coins: " + Shared.Get("coins"));
            Self.Destroy();
        }
    }
}
)cs";

constexpr const char* kDoor = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Slides up out of the way while the player is near where it stands
/// closed, and back down once the player walks away.
/// </summary>
public sealed class OpeningDoor : SagaBehavior
{
    /// <summary>Measured from where the door stands closed.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float OpeningDistance = 3;

    /// <summary>How far up the door slides.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float LiftHeight = 2.5f;

    /// <summary>How fast the door opens and closes.</summary>
    [SagaSetting("m/s", Min = 0.5, Max = 10)]
    public float Speed = 3;

    private Vector3 closed;

    public override void OnStart()
    {
        closed = Self.Position;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        var open = player.IsValid && Vector3.Distance(player.Position, closed) < OpeningDistance;
        var raised = Self.Position.Y - closed.Y;
        if (open && raised < LiftHeight)
        {
            Self.Move(0, Speed * deltaTime, 0);
        }
        if (!open && raised > 0)
        {
            Self.Move(0, -Speed * deltaTime, 0);
        }
    }
}
)cs";

constexpr const char* kPlayer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The player: W A S D or the arrow keys move it, and the main camera
/// follows. Coins and doors react to the object called "player".
/// </summary>
public sealed class PlayerControls : SagaBehavior
{
    /// <summary>How fast the player walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 5;

    private GameObject? view;
    private Vector3 viewOffset;

    public override void OnStart()
    {
        Self.Color = Color.Blue;
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        var move = Input.Vector("Move");
        Self.Move(move.X * MoveSpeed * deltaTime, 0, -move.Y * MoveSpeed * deltaTime);
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
)cs";

// Lava and the chaser send the player back to the last checkpoint it
// reached, or to where it stood when Play started. They share these
// values with the checkpoints, so the pieces work together as they are.

constexpr const char* kCheckpoint = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A post that turns green when the player reaches it. From then on, lava
/// and chasers send the player back here instead of to the start. Only the
/// checkpoint reached last stays green.
/// </summary>
public sealed class Checkpoint : SagaBehavior
{
    /// <summary>How close the player comes to reach it.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float ReachDistance = 1.5f;

    private bool reached;
    private Vector3 saved;

    public override void OnStart()
    {
        Self.Color = Color.Gray;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (!reached && player.IsValid && IsNear("player", ReachDistance))
        {
            reached = true;
            saved = player.Position;
            Shared.Set("checkpoint.x", saved.X);
            Shared.Set("checkpoint.y", saved.Y);
            Shared.Set("checkpoint.z", saved.Z);
            Shared.Set("checkpoint.set", 1);
            Self.Color = Color.Green;
            Log.Info("Checkpoint!");
        }
        // Another checkpoint was reached after this one.
        if (reached && (Shared.Get("checkpoint.x") != saved.X || Shared.Get("checkpoint.z") != saved.Z))
        {
            reached = false;
            Self.Color = Color.Gray;
        }
    }
}
)cs";

constexpr const char* kLava = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A glowing floor the player must not step on. Walking onto it sends the
/// player back to the last checkpoint, or to where it started, and adds
/// one to the shared "falls" count. Scale it to cover more ground.
/// </summary>
public sealed class LavaFloor : SagaBehavior
{
    private bool glow;

    public override void OnStart()
    {
        Self.Color = Color.Orange;
        var player = World.Find("player");
        if (player.IsValid && Shared.Get("start.set") == 0)
        {
            Shared.Set("start.x", player.Position.X);
            Shared.Set("start.y", player.Position.Y);
            Shared.Set("start.z", player.Position.Z);
            Shared.Set("start.set", 1);
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Every(0.5f))
        {
            glow = !glow;
            Self.Color = glow ? Color.Red : Color.Orange;
        }
        var player = World.Find("player");
        if (!player.IsValid)
        {
            return;
        }
        var size = Self.Scale;
        var here = Self.Position;
        var feet = player.Position;
        var over = MathF.Abs(feet.X - here.X) < size.X / 2 + 0.3f &&
                   MathF.Abs(feet.Z - here.Z) < size.Z / 2 + 0.3f;
        if (over && feet.Y < here.Y + size.Y / 2 + 1)
        {
            if (Shared.Get("checkpoint.set") > 0)
            {
                player.Position = new Vector3(Shared.Get("checkpoint.x"), Shared.Get("checkpoint.y"), Shared.Get("checkpoint.z"));
            }
            else
            {
                player.Position = new Vector3(Shared.Get("start.x"), Shared.Get("start.y"), Shared.Get("start.z"));
            }
            Shared.Change("falls", 1);
            Log.Info("Ouch! Falls: " + Shared.Get("falls"));
        }
    }
}
)cs";

constexpr const char* kChaser = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A red enemy that chases the player once it comes near and goes home
/// when the player gets away. Catching the player sends it back to the
/// last checkpoint, or to where it started.
/// </summary>
public sealed class ChasingEnemy : SagaBehavior
{
    /// <summary>How close the player comes before the chase starts.</summary>
    [SagaSetting("m", Min = 0, Max = 30)]
    public float ChaseDistance = 8;

    /// <summary>How fast it runs.</summary>
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 2.5f;

    private Vector3 home;

    public override void OnStart()
    {
        Self.Color = Color.Red;
        home = Self.Position;
        var player = World.Find("player");
        if (player.IsValid && Shared.Get("start.set") == 0)
        {
            Shared.Set("start.x", player.Position.X);
            Shared.Set("start.y", player.Position.Y);
            Shared.Set("start.z", player.Position.Z);
            Shared.Set("start.set", 1);
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (!player.IsValid)
        {
            return;
        }
        if (IsNear("player", ChaseDistance))
        {
            Face("player");
            Chase("player", Speed);
        }
        else
        {
            Self.MoveTowards(home.X, home.Y, home.Z, Speed * deltaTime);
        }
        if (IsNear("player", 1))
        {
            if (Shared.Get("checkpoint.set") > 0)
            {
                player.Position = new Vector3(Shared.Get("checkpoint.x"), Shared.Get("checkpoint.y"), Shared.Get("checkpoint.z"));
            }
            else
            {
                player.Position = new Vector3(Shared.Get("start.x"), Shared.Get("start.y"), Shared.Get("start.z"));
            }
            Self.Position = home;
            Log.Info("Caught!");
        }
    }
}
)cs";

constexpr const char* kGoal = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The finish: a white flag that turns green and spins when the player
/// reaches it, and sends the "goal" message that other behaviors can wait
/// for with Received("goal").
/// </summary>
public sealed class GoalFlag : SagaBehavior
{
    /// <summary>How close the player comes to finish.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float ReachDistance = 1.5f;

    private bool reached;

    public override void OnStart()
    {
        Self.Color = Color.White;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!reached && IsNear("player", ReachDistance))
        {
            reached = true;
            Self.Color = Color.Green;
            Broadcast("goal");
            Log.Info("You made it! Coins: " + Shared.Get("coins"));
        }
        if (reached)
        {
            Self.Rotate(0, 180 * deltaTime, 0);
        }
    }
}
)cs";

constexpr const char* kJumpPad = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A springy pad: stepping on it throws the player about two meters up,
/// and the player lands where it jumped.
/// </summary>
public sealed class JumpPad : SagaBehavior
{
    /// <summary>How hard it throws the player up; higher jumps higher.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float JumpSpeed = 6;

    private float lift;
    private float ground;
    private bool flying;

    public override void OnStart()
    {
        Self.Color = Color.Green;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (!player.IsValid)
        {
            return;
        }
        if (!flying && IsNear("player", 1.2f))
        {
            flying = true;
            lift = JumpSpeed;
            ground = player.Position.Y;
        }
        if (flying)
        {
            player.Move(0, lift * deltaTime, 0);
            lift -= 9 * deltaTime;
            if (lift < 0 && player.Position.Y <= ground)
            {
                var landed = player.Position;
                player.Position = new Vector3(landed.X, ground, landed.Z);
                flying = false;
            }
        }
    }
}
)cs";

constexpr const char* kSpeedPad = R"cs(using SagaEngine.Scripting;

/// <summary>
/// An arrow pad that pushes the player about six meters the way the pad
/// faces. Turn the pad to choose the direction.
/// </summary>
public sealed class SpeedPad : SagaBehavior
{
    /// <summary>How fast it pushes the player.</summary>
    [SagaSetting("m/s", Min = 0, Max = 30)]
    public float PushSpeed = 10;

    private float pushing;

    public override void OnStart()
    {
        Self.Color = Color.Yellow;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (!player.IsValid)
        {
            return;
        }
        if (pushing <= 0 && IsNear("player", 1.2f))
        {
            pushing = 0.6f;
        }
        if (pushing > 0)
        {
            pushing -= deltaTime;
            player.Move(Self.Forward * (PushSpeed * deltaTime));
        }
    }
}
)cs";

std::string Shape(double height, double sx, double sy, double sz)
{
    return nlohmann::json::array({
        {{"type", "Transform"}, {"position", {0, height, 0}}, {"rotation", {0, 0, 0, 1}},
         {"scale", {sx, sy, sz}}},
        {{"type", "MeshRenderer"}, {"meshAssetId", "saga.primitive.cube.mesh"},
         {"materialAssetId", "saga.primitive.cube.material"}},
    }).dump();
}

GameplayPiece Piece(std::string id, std::string name, std::string description,
                    std::string shapeJson, std::string_view className, const char* source,
                    bool steered = false)
{
    // "{entity}" becomes the new object's id when the scene adds it.
    const auto plan = PlanNewBehavior(className, "{entity}");
    auto components = nlohmann::json::parse(shapeJson);
    components.push_back(nlohmann::json::parse(NewBehaviorAttachmentJson(plan)));
    return {std::move(id), std::move(name), std::move(description), components.dump(),
            plan.fileName, source, steered};
}
} // namespace

const std::vector<GameplayPiece>& BuiltinGameplayPieces()
{
    static const std::vector<GameplayPiece> pieces{
        Piece("player", "Player", "Moves with W A S D or the arrow keys, and the camera follows it.",
              Shape(0.8, 0.8, 1.6, 0.8), "PlayerControls", kPlayer, true),
        Piece("coin", "Coin", "Spins, and the player collects it by walking into it.",
              Shape(1, 0.6, 0.6, 0.15), "CollectibleCoin", kCoin),
        Piece("door", "Door", "Slides open when the player comes near, and closes again.",
              Shape(1.5, 2, 3, 0.3), "OpeningDoor", kDoor),
        Piece("checkpoint", "Checkpoint", "Turns green when the player reaches it; lava and chasers send the player back here.",
              Shape(1, 0.2, 2, 0.2), "Checkpoint", kCheckpoint),
        Piece("goal", "Goal Flag", "The finish: turns green and sends \"goal\" when the player reaches it.",
              Shape(1.5, 0.15, 3, 0.15), "GoalFlag", kGoal),
        Piece("lava", "Lava", "Sends the player back to the last checkpoint when it steps on it.",
              Shape(0.05, 4, 0.1, 4), "LavaFloor", kLava),
        Piece("chaser", "Chaser", "An enemy that chases the player when it comes close.",
              Shape(0.6, 1, 1.2, 1), "ChasingEnemy", kChaser),
        Piece("jump-pad", "Jump Pad", "Throws the player up when it steps on it.",
              Shape(0.05, 1.5, 0.1, 1.5), "JumpPad", kJumpPad),
        Piece("speed-pad", "Speed Pad", "Pushes the player the way the pad faces.",
              Shape(0.05, 1.5, 0.1, 1.5), "SpeedPad", kSpeedPad),
        Piece("moving-platform", "Moving Platform", "Slides back and forth.",
              Shape(0.5, 3, 0.3, 3), "MovingPlatform", kPlatform),
        Piece("spinning-cube", "Spinning Cube", "Turns around all the time.",
              Shape(0.5, 1, 1, 1), "SpinningObject", kSpinning),
        Piece("floating-cube", "Floating Cube", "Floats up and down.",
              Shape(1, 1, 1, 1), "FloatingObject", kFloating),
    };
    return pieces;
}

const GameplayPiece* FindGameplayPiece(std::string_view id)
{
    const auto& pieces = BuiltinGameplayPieces();
    const auto found = std::find_if(pieces.begin(), pieces.end(),
        [id](const GameplayPiece& piece) { return piece.id == id; });
    return found == pieces.end() ? nullptr : &*found;
}

std::string ExpectedControlKind(const std::string_view actionId)
{
    return actionId == "Move" || actionId == "Look" ? "Axis2D" : "Button";
}

std::string ControlKindProblem(const std::string_view actionId, const std::string_view mapKind,
                               const std::string_view partKind)
{
    const auto said = [](std::string_view kind)
    {
        return kind == "Axis2D" ? std::string("a direction (Axis2D)")
             : kind == "Axis1D" ? std::string("an amount (Axis1D)") : std::string("a button");
    };
    return "The project's controls already have \"" + std::string(actionId) + "\" as " + said(mapKind) +
        ", but this part reads it as " + said(partKind) + ", so in Play it reads as " +
        (partKind == "Button" ? "not pressed" : "zero") + ". Change \"" + std::string(actionId) +
        "\" to " + std::string(partKind) + " in the controls file.";
}

std::optional<std::string> InputMapWithActions(std::string_view inputMapJson,
                                               const std::vector<std::string>& actionIds,
                                               std::vector<std::string>* added,
                                               std::vector<std::string>* problems)
{
    nlohmann::json map;
    try { map = nlohmann::json::parse(inputMapJson); }
    catch (const nlohmann::json::exception&) { return std::nullopt; }
    if (!map.is_object() || !map.contains("actions") || !map["actions"].is_array())
        return std::nullopt;
    // Keys another action already uses stay with it: one key, one action.
    std::set<std::pair<std::string, std::string>> taken;
    std::set<std::string> present;
    std::map<std::string, std::string> kinds;
    for (const auto& action : map["actions"])
    {
        if (!action.is_object()) continue;
        present.insert(action.value("actionId", std::string{}));
        kinds[action.value("actionId", std::string{})] = action.value("valueType", std::string{"Button"});
        if (action.contains("context") || !action.contains("bindings") || !action["bindings"].is_array())
            continue;
        for (const auto& binding : action["bindings"])
            if (binding.is_object())
                taken.emplace(binding.value("device", std::string{}), binding.value("control", std::string{}));
    }
    bool changed = false;
    const auto known = [](const std::string& id)
    { return id == "Move" || id == "Jump" || id == "Look" || id == "Use" || id == "Restart"; };
    for (const auto& id : actionIds)
    {
        if (present.contains(id))
        {
            // A control of the same name but another kind reads as nothing.
            if (problems && known(id) && kinds[id] != ExpectedControlKind(id))
                problems->push_back(ControlKindProblem(id, kinds[id], ExpectedControlKind(id)));
            continue;
        }
        auto bindings = nlohmann::json::array();
        const auto bind = [&](const char* device, const char* control, const char* direction = nullptr)
        {
            if (taken.contains({device, control})) return;
            nlohmann::json binding{{"control", control}, {"device", device},
                                   {"displayName", std::string(device) + " " + control}};
            if (direction) binding["direction"] = direction;
            bindings.push_back(std::move(binding));
            taken.emplace(device, control);
        };
        nlohmann::json action{{"actionId", id}, {"displayName", id}, {"runtimeRole", "Gameplay"}};
        if (id == "Move")
        {
            action["valueType"] = "Axis2D";
            bind("Keyboard", "W", "PositiveY"); bind("Keyboard", "S", "NegativeY");
            bind("Keyboard", "A", "NegativeX"); bind("Keyboard", "D", "PositiveX");
            bind("Keyboard", "Up", "PositiveY"); bind("Keyboard", "Down", "NegativeY");
            bind("Keyboard", "Left", "NegativeX"); bind("Keyboard", "Right", "PositiveX");
            if (!taken.contains({"Gamepad", "LeftStick"}))
            {
                bindings.push_back({{"control", "LeftStick"}, {"device", "Gamepad"}, {"displayName", "Gamepad LeftStick"},
                    {"processor", {{"deadZone", 0.16}, {"saturation", 0.96}, {"exponent", 1.25}}}});
                taken.emplace("Gamepad", "LeftStick");
            }
        }
        else if (id == "Jump")
        {
            bind("Keyboard", "Space");
            bind("Gamepad", "South");
        }
        else if (id == "Look")
        {
            action["valueType"] = "Axis2D";
            bind("Mouse", "Motion");
        }
        else if (id == "Use")
        {
            bind("Keyboard", "E");
            bind("Gamepad", "West");
        }
        else if (id == "Restart")
        {
            bind("Keyboard", "R");
            bind("Gamepad", "Select");
        }
        else continue;
        if (bindings.empty())
        {
            if (problems)
                problems->push_back("Every key \"" + id + "\" would use already belongs to another control, "
                    "so \"" + id + "\" was not added and this part can't use it. Give \"" + id +
                    "\" a free key in the controls file.");
            continue;
        }
        action["bindings"] = std::move(bindings);
        map["actions"].push_back(std::move(action));
        if (added) added->push_back(id);
        changed = true;
    }
    if (!changed) return std::nullopt;
    return map.dump(2) + "\n";
}

std::optional<std::string> InputMapWithMoveAction(std::string_view inputMapJson)
{
    return InputMapWithActions(inputMapJson, {"Move"});
}

PlayControlsHint PlayControlsFromInputMap(std::string_view inputMapJson)
{
    nlohmann::json map;
    try { map = nlohmann::json::parse(inputMapJson); }
    catch (const nlohmann::json::exception&) { return {}; }
    if (!map.is_object() || !map.contains("actions") || !map["actions"].is_array()) return {};
    const auto keysOf = [](const nlohmann::json& action)
    {
        std::vector<std::string> keys;
        if (!action.contains("bindings") || !action["bindings"].is_array()) return keys;
        for (const auto& binding : action["bindings"])
            if (binding.is_object() && binding.value("device", std::string{}) == "Keyboard")
            {
                const auto control = binding.value("control", std::string{});
                if (!control.empty() && std::find(keys.begin(), keys.end(), control) == keys.end())
                    keys.push_back(control);
            }
        return keys;
    };
    const auto lower = [](std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(),
            [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    };
    const auto has = [](const std::vector<std::string>& keys, std::initializer_list<const char*> wanted)
    {
        return std::all_of(wanted.begin(), wanted.end(), [&keys](const char* key)
            { return std::find(keys.begin(), keys.end(), key) != keys.end(); });
    };
    for (const auto& action : map["actions"])
    {
        if (!action.is_object() || lower(action.value("actionId", std::string{})) != "move") continue;
        const auto keys = keysOf(action);
        if (keys.empty()) break;
        const bool arrows = has(keys, {"Up", "Down", "Left", "Right"});
        if (has(keys, {"W", "A", "S", "D"}))
            return {{"W", "A", "S", "D"}, arrows ? "or arrow keys to move" : "to move"};
        if (arrows) return {{"Arrow keys"}, "to move"};
        return {std::vector<std::string>(keys.begin(), keys.begin() + std::min<std::size_t>(keys.size(), 4)),
                "to move"};
    }
    for (const auto& action : map["actions"])
    {
        if (!action.is_object()) continue;
        const auto keys = keysOf(action);
        if (keys.empty()) continue;
        auto name = action.value("displayName", action.value("actionId", std::string{}));
        return {std::vector<std::string>(keys.begin(), keys.begin() + std::min<std::size_t>(keys.size(), 2)),
                "to " + lower(name)};
    }
    return {};
}

} // namespace SagaEditor
