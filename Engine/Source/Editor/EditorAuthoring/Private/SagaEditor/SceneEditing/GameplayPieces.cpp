// SPDX-License-Identifier: MPL-2.0
/// @file GameplayPieces.cpp
/// @brief The built-in ready-made game pieces and the C# each one runs.

#include "SagaEditor/SceneEditing/GameplayPieces.h"

#include "SagaEditor/Scripting/NewBehavior.h"

#include <nlohmann/json.hpp>

#include <algorithm>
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
/// Turns its object all the time. Change 90 to spin faster or slower.
/// </summary>
public sealed class SpinningObject : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 90 * deltaTime, 0);
    }
}
)cs";

constexpr const char* kFloating = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Floats up and down: up for a second, then back down for a second.
/// </summary>
public sealed class FloatingObject : SagaBehavior
{
    private float speed = 0.5f;

    public override void OnUpdate(float deltaTime)
    {
        Self.Move(0, speed * deltaTime, 0);
        if (Every(1))
        {
            speed = -speed;
        }
    }
}
)cs";

constexpr const char* kPlatform = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Slides back and forth: three meters one way, then three meters back.
/// </summary>
public sealed class MovingPlatform : SagaBehavior
{
    private float speed = 1.5f;

    public override void OnUpdate(float deltaTime)
    {
        Self.Move(speed * deltaTime, 0, 0);
        if (Every(2))
        {
            speed = -speed;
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
    public override void OnStart()
    {
        Self.Color = Color.Gold;
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 180 * deltaTime, 0);
        if (IsNear("player", 1))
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
/// Slides up out of the way while the player is within 3 meters of where
/// it stands closed, and back down once the player walks away.
/// </summary>
public sealed class OpeningDoor : SagaBehavior
{
    private Vector3 closed;

    public override void OnStart()
    {
        closed = Self.Position;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        var open = player.IsValid && Vector3.Distance(player.Position, closed) < 3;
        var raised = Self.Position.Y - closed.Y;
        if (open && raised < 2.5f)
        {
            Self.Move(0, 3 * deltaTime, 0);
        }
        if (!open && raised > 0)
        {
            Self.Move(0, -3 * deltaTime, 0);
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
    private float speed = 5;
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
        Self.Move(move.X * speed * deltaTime, 0, -move.Y * speed * deltaTime);
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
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
        Piece("moving-platform", "Moving Platform", "Slides three meters back and forth.",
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

std::optional<std::string> InputMapWithMoveAction(std::string_view inputMapJson)
{
    nlohmann::json map;
    try { map = nlohmann::json::parse(inputMapJson); }
    catch (const nlohmann::json::exception&) { return std::nullopt; }
    if (!map.is_object() || !map.contains("actions") || !map["actions"].is_array())
        return std::nullopt;
    // Keys another action already uses stay with it: one key, one action.
    std::set<std::pair<std::string, std::string>> taken;
    for (const auto& action : map["actions"])
    {
        if (!action.is_object()) continue;
        if (action.value("actionId", std::string{}) == "Move") return std::nullopt;
        if (action.contains("context") || !action.contains("bindings") || !action["bindings"].is_array())
            continue;
        for (const auto& binding : action["bindings"])
            if (binding.is_object())
                taken.emplace(binding.value("device", std::string{}), binding.value("control", std::string{}));
    }
    auto bindings = nlohmann::json::array();
    const auto key = [&](const char* control, const char* direction)
    {
        if (taken.contains({"Keyboard", control})) return;
        bindings.push_back({{"control", control}, {"device", "Keyboard"},
            {"displayName", std::string("Keyboard ") + control}, {"direction", direction}});
    };
    key("W", "PositiveY"); key("S", "NegativeY"); key("A", "NegativeX"); key("D", "PositiveX");
    key("Up", "PositiveY"); key("Down", "NegativeY"); key("Left", "NegativeX"); key("Right", "PositiveX");
    if (!taken.contains({"Gamepad", "LeftStick"}))
        bindings.push_back({{"control", "LeftStick"}, {"device", "Gamepad"}, {"displayName", "Gamepad LeftStick"},
            {"processor", {{"deadZone", 0.16}, {"saturation", 0.96}, {"exponent", 1.25}}}});
    if (bindings.empty()) return std::nullopt;
    map["actions"].push_back({
        {"actionId", "Move"},
        {"valueType", "Axis2D"},
        {"bindings", std::move(bindings)},
        {"displayName", "Move"},
        {"runtimeRole", "Gameplay"},
    });
    return map.dump(2) + "\n";
}

} // namespace SagaEditor
