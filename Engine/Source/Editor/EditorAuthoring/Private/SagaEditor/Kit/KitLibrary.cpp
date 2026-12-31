// SPDX-License-Identifier: MPL-2.0
/// @file KitLibrary.cpp
/// @brief The Library's larger set of ready-made parts, and whole small
///        games to start from.

#include "SagaEditor/Kit/KitLibrary.h"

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
namespace
{
using Json = nlohmann::json;

// Every part finds the player by its scene id "player", which the first
// object called Player gets. Parts share what they count through shared
// values: "coins", "keys", "lives", "falls", "time.left", "shield",
// "boost", and the checkpoint and start positions that Lava, Checkpoint
// and the dangers below use. "goal" is sent when a game is won.

constexpr const char* kJumpingPlayer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A player that walks with W A S D or the arrow keys, jumps with Space and
/// falls when nothing holds it up; the main camera follows. Falling far
/// below the scene sends it back to the last checkpoint, or to the start.
/// </summary>
public sealed class JumpingPlayer : SagaBehavior
{
    /// <summary>How fast the player walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 6;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 1.6f;

    /// <summary>Below this height the player has fallen off the course.</summary>
    [SagaSetting("m", Min = -100, Max = 0)]
    public float FallHeight = -20;

    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;

    public override void OnStart()
    {
        start = Self.Position;
        Shared.Set("start.x", start.X);
        Shared.Set("start.y", start.Y);
        Shared.Set("start.z", start.Z);
        Shared.Set("start.set", 1);
        Shared.Set("boost.read", 1);
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (JumpHeight > 0 && IsOnGround && Input.IsPressed("Jump")) PlaySound("saga.jump");
        WalkWithInput(MoveSpeed * (Shared.Get("boost") > 0 ? 1.8f : 1), JumpHeight);
        if (Self.Position.Y < FallHeight)
        {
            if (Shared.Get("checkpoint.set") > 0)
            {
                Self.Position = new Vector3(Shared.Get("checkpoint.x"), Shared.Get("checkpoint.y"), Shared.Get("checkpoint.z"));
            }
            else
            {
                Self.Position = start;
            }
            Shared.Change("falls", 1);
        }
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
)cs";

constexpr const char* kFirstPersonPlayer = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A player seen through its own eyes: the mouse looks around, W A S D
/// walks the way it looks and Space jumps. The main camera sits at its
/// eyes. Press Escape to free the mouse.
/// </summary>
public sealed class FirstPersonPlayer : SagaBehavior
{
    /// <summary>How fast the player walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 5;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 1.2f;

    /// <summary>How far the view turns for each step of the mouse.</summary>
    [SagaSetting("deg", Min = 0.01, Max = 1)]
    public float MouseSensitivity = 0.15f;

    /// <summary>How high the eyes are above the player's middle.</summary>
    [SagaSetting("m", Min = 0, Max = 2)]
    public float EyeHeight = 0.6f;

    private GameObject? view;
    private float yaw;
    private float pitch;

    public override void OnStart()
    {
        Shared.Set("start.x", Self.Position.X);
        Shared.Set("start.y", Self.Position.Y);
        Shared.Set("start.z", Self.Position.Z);
        Shared.Set("start.set", 1);
        Shared.Set("boost.read", 1);
        yaw = Self.Rotation.Y;
        view = World.Find("main-camera");
        Input.LockCursor(true);
    }

    public override void OnUpdate(float deltaTime)
    {
        var mouse = Input.Vector("Look");
        yaw -= mouse.X * MouseSensitivity;
        pitch = Math.Clamp(pitch + mouse.Y * MouseSensitivity, -80f, 80f);
        Self.Rotation = new Vector3(0, yaw, 0);

        var move = Input.Vector("Move");
        var radians = yaw * MathF.PI / 180f;
        var forward = new Vector3(-MathF.Sin(radians), 0, -MathF.Cos(radians));
        var right = new Vector3(MathF.Cos(radians), 0, -MathF.Sin(radians));
        var speed = MoveSpeed * (Shared.Get("boost") > 0 ? 1.8f : 1);
        var velocity = (forward * move.Y + right * move.X) * speed;
        var jump = IsOnGround && Input.IsPressed("Jump");
        if (jump) PlaySound("saga.jump");
        Walk(velocity.X, velocity.Z, jump ? JumpHeight : 0);

        if (view is { IsValid: true })
        {
            view.Position = Self.Position + new Vector3(0, EyeHeight, 0);
            view.Rotation = new Vector3(pitch, yaw, 0);
        }
    }
}
)cs";

constexpr const char* kSideScrollerPlayer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A player for a side view: A and D or the arrow keys run left and right,
/// Space jumps, and the camera follows. Falling far below the level sends
/// it back to the last checkpoint, or to the start.
/// </summary>
public sealed class SideScrollerPlayer : SagaBehavior
{
    /// <summary>How fast the player runs.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float RunSpeed = 6;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 2.2f;

    /// <summary>Below this height the player has fallen out of the level.</summary>
    [SagaSetting("m", Min = -100, Max = 0)]
    public float FallHeight = -12;

    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;

    public override void OnStart()
    {
        start = Self.Position;
        Shared.Set("start.x", start.X);
        Shared.Set("start.y", start.Y);
        Shared.Set("start.z", start.Z);
        Shared.Set("start.set", 1);
        Shared.Set("boost.read", 1);
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        var run = Input.Vector("Move").X * RunSpeed * (Shared.Get("boost") > 0 ? 1.8f : 1);
        var jump = IsOnGround && Input.IsPressed("Jump");
        if (jump) PlaySound("saga.jump");
        Walk(run, 0, jump ? JumpHeight : 0);
        if (Self.Position.Y < FallHeight)
        {
            if (Shared.Get("checkpoint.set") > 0)
            {
                Self.Position = new Vector3(Shared.Get("checkpoint.x"), Shared.Get("checkpoint.y"), Shared.Get("checkpoint.z"));
            }
            else
            {
                Self.Position = start;
            }
            Shared.Change("falls", 1);
        }
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
)cs";

constexpr const char* kPlatformer2DPlayer = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A player for a 2D platformer: A and D or the arrow keys run, Space jumps.
/// It speeds up and slows down smoothly, a jump still works a moment after
/// running off a ledge and when Space is pressed just before landing, and
/// letting go of Space early makes a shorter hop. Coming in by a Scene Door,
/// it starts at the door it came through. The camera follows it, and falling
/// below the level sends it back to where it started.
/// </summary>
public sealed class Platformer2DPlayer : SagaBehavior
{
    /// <summary>How fast the player runs.</summary>
    [SagaSetting("m/s", Min = 1, Max = 30)]
    public float RunSpeed = 7;

    /// <summary>How quickly it gets up to speed and stops again.</summary>
    [SagaSetting("m/s", Min = 1, Max = 200)]
    public float Acceleration = 60;

    /// <summary>How high a full jump goes.</summary>
    [SagaSetting("m", Min = 0.2f, Max = 12)]
    public float JumpHeight = 3;

    /// <summary>How many more jumps it has in the air: 1 for a double jump.</summary>
    [SagaSetting(Min = 0, Max = 3)]
    public int AirJumps = 0;

    /// <summary>How long after leaving a ledge a jump still works.</summary>
    [SagaSetting("s", Min = 0, Max = 0.5f)]
    public float LedgeTime = 0.1f;

    /// <summary>How long before landing a press of Space still jumps.</summary>
    [SagaSetting("s", Min = 0, Max = 0.5f)]
    public float EarlyJumpTime = 0.12f;

    /// <summary>Below this height the player has fallen out of the level.</summary>
    [SagaSetting("m", Min = -200, Max = 0)]
    public float FallHeight = -20;

    private const float FallGravity = 1.7f;
    private const float MaxFallSpeed = 30;
    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;
    private float speedX;
    private float speedY;
    private float sinceGround = 10;
    private float sinceJumpPress = 10;
    private int airJumpsLeft;
    private bool grounded;
    private bool rising;

    public override void OnStart()
    {
        ArriveAtEntry();
        start = Self.Position;
        // A new scene starts again from its own start, not from another
        // scene's checkpoint.
        Shared.Set("start.x", start.X);
        Shared.Set("start.y", start.Y);
        Shared.Set("start.z", start.Z);
        Shared.Set("start.set", 1);
        Shared.Set("checkpoint.set", 0);
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = new Vector3(0, view.Position.Y - Self.Position.Y, view.Position.Z - Self.Position.Z);
            view.Position = Self.Position + viewOffset;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!(deltaTime > 0)) return;
        var target = Input.Vector("Move").X * RunSpeed;
        var step = Acceleration * deltaTime;
        speedX = MathF.Abs(target - speedX) <= step ? target : speedX + MathF.Sign(target - speedX) * step;

        sinceJumpPress = Input.IsPressed("Jump") ? 0 : sinceJumpPress + deltaTime;
        sinceGround = grounded ? 0 : sinceGround + deltaTime;
        if (grounded) airJumpsLeft = AirJumps;
        var gravity = Gravity;
        var jumpSpeed = MathF.Sqrt(2 * gravity * JumpHeight);
        if (sinceJumpPress <= EarlyJumpTime)
        {
            if (sinceGround <= LedgeTime)
            {
                speedY = jumpSpeed;
                sinceGround = 10;
                sinceJumpPress = 10;
                rising = true;
                PlaySound("saga.jump");
            }
            else if (airJumpsLeft > 0)
            {
                speedY = jumpSpeed;
                airJumpsLeft--;
                sinceJumpPress = 10;
                rising = true;
                PlaySound("saga.jump");
            }
        }
        // Letting go of Space on the way up ends the jump early.
        if (rising && speedY > 0 && !Input.IsHeld("Jump"))
        {
            speedY *= 0.45f;
            rising = false;
        }
        speedY -= gravity * (speedY < 0 ? FallGravity : 1) * deltaTime;
        speedY = MathF.Max(speedY, -MaxFallSpeed);

        var moved = Self.Walk(speedX * deltaTime, speedY * deltaTime, 0);
        grounded = moved.Grounded;
        if (moved.HitCeiling && speedY > 0) speedY = 0;
        if (grounded && speedY < 0)
        {
            speedY = 0;
            rising = false;
        }

        if (Self.Position.Y < FallHeight)
        {
            Self.Position = start;
            speedX = 0;
            speedY = 0;
            Shared.Change("falls", 1);
        }
        // A camera with a 2D camera setting of its own follows by that instead.
        if (view is { IsValid: true })
        {
            view.Position = Vector3.Lerp(view.Position, Self.Position + viewOffset, MathF.Min(1, 8 * deltaTime));
        }
    }
}
)cs";

constexpr const char* kTopDown2DPlayer = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A player for a 2D game seen from above: W A S D or the arrow keys walk in
/// eight directions, as fast one way as another, speeding up and stopping
/// smoothly, and walls stop it as it slides along them. E plays its "attack"
/// animation when it has one. Coming in by a Scene Door, it starts at the
/// door it came through, and the camera follows it. Nothing falls: the scene
/// gets 2D gravity of 0, 0 with it.
/// </summary>
public sealed class TopDown2DPlayer : SagaBehavior
{
    /// <summary>How fast the player walks.</summary>
    [SagaSetting("m/s", Min = 1, Max = 30)]
    public float WalkSpeed = 5;

    /// <summary>How quickly it gets up to speed and stops again.</summary>
    [SagaSetting("m/s", Min = 1, Max = 200)]
    public float Acceleration = 40;

    private GameObject? view;
    private Vector3 viewOffset;
    private float speedX;
    private float speedY;

    public override void OnStart()
    {
        ArriveAtEntry();
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = new Vector3(view.Position.X - Self.Position.X, view.Position.Y - Self.Position.Y,
                view.Position.Z - Self.Position.Z);
            view.Position = Self.Position + viewOffset;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!(deltaTime > 0)) return;
        var move = Input.Vector("Move");
        var targetX = move.X;
        var targetY = move.Y;
        // Going corner to corner is no faster than going straight.
        var length = MathF.Sqrt(targetX * targetX + targetY * targetY);
        if (length > 1)
        {
            targetX /= length;
            targetY /= length;
        }
        var step = Acceleration * deltaTime;
        speedX = Approach(speedX, targetX * WalkSpeed, step);
        speedY = Approach(speedY, targetY * WalkSpeed, step);

        var moved = Self.Walk(speedX * deltaTime, speedY * deltaTime, 0);
        if (moved.HitWall)
        {
            speedX *= 0.5f;
            speedY *= 0.5f;
        }
        if (Input.IsPressed("Use")) Self.PlayAnimation("attack");

        // A camera with a 2D camera setting of its own follows by that instead.
        if (view is { IsValid: true })
        {
            view.Position = Vector3.Lerp(view.Position, Self.Position + viewOffset, MathF.Min(1, 8 * deltaTime));
        }
    }

    private static float Approach(float value, float target, float step) =>
        MathF.Abs(target - value) <= step ? target : value + MathF.Sign(target - value) * step;
}
)cs";

constexpr const char* kSceneDoor = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A door to another scene of the game, 2D or 3D: when the player walks into
/// it, the game goes to To Scene, and the player arrives there at the object
/// called Arrive At, such as that scene's door back here. The screen fades
/// on the way. Empty Arrive At puts the player where the scene starts it.
/// </summary>
public sealed class SceneDoor : SagaBehavior
{
    /// <summary>The scene the door leads to, by its name, such as House or Level 2.</summary>
    [SagaSetting]
    public string ToScene = "House";

    /// <summary>The name of the object the player arrives at there.</summary>
    [SagaSetting]
    public string ArriveAt = "";

    /// <summary>How close the player comes to go through.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float EnterDistance = 1;

    private bool looked;
    private bool ready;

    public override void OnUpdate(float deltaTime)
    {
        var near = IsNear("player", EnterDistance);
        // A player who arrives at this door goes through only after
        // stepping away from it, so it does not go straight back.
        if (!looked)
        {
            looked = true;
            ready = !near;
            return;
        }
        if (!near)
        {
            ready = true;
            return;
        }
        if (!ready || string.IsNullOrEmpty(ToScene)) return;
        ready = false;
        PlaySound("saga.whoosh");
        World.LoadScene(ToScene, ArriveAt);
    }
}
)cs";

constexpr const char* kBigStar = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The nearest player takes the star. Its worth counts towards both the
/// player's points and the shared "coins" total.
/// </summary>
[Server]
public sealed class BigStar : SagaBehavior
{
    /// <summary>How many coins it counts for.</summary>
    [SagaSetting(Min = 1, Max = 100)]
    public int Worth = 5;

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1.2f;

    private bool taken;

    public override void OnStart()
    {
        Self.Color = Color.Yellow;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (taken) return;
        Self.Rotate(0, 120 * deltaTime, 0);
        if (TryAwardNearestPlayer("coins", Worth, PickupDistance))
        {
            taken = true;
            PlaySound("saga.coin");
            Self.Destroy();
        }
    }
}
)cs";

constexpr const char* kExtraLife = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A heart gives the player who takes it one more try.
/// </summary>
[Server]
public sealed class ExtraLife : SagaBehavior
{
    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    private float time;
    private bool taken;

    public override void OnStart()
    {
        Self.Color = Color.Pink;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (taken) return;
        time += deltaTime;
        Self.Rotate(0, 90 * deltaTime, 0);
        var beat = 1 + 0.1f * System.MathF.Sin(time * 6);
        Self.Scale = new Vector3(beat, beat, beat);
        if (!TryAwardNearestPlayer("lives", 1, PickupDistance)) return;
        taken = true;
        PlaySound("saga.pop");
        Self.Destroy();
    }
}
)cs";

constexpr const char* kKeyPickup = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The nearest player gets this key. Only they can spend it at a door or chest.
/// </summary>
[Server]
public sealed class KeyPickup : SagaBehavior
{
    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    private bool taken;

    public override void OnStart()
    {
        Self.Color = Color.Blue;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (taken) return;
        Self.Rotate(0, 90 * deltaTime, 0);
        if (!TryAwardNearestPlayer("keys", 1, PickupDistance)) return;
        taken = true;
        PlaySound("saga.key");
        Self.Destroy();
    }
}
)cs";

constexpr const char* kSpeedBoost = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A lightning bolt that makes the player faster for a few seconds. The
/// Jumping, Side-Scroller and First Person players read the shared "boost"
/// value; any other player is pushed along the way it moves.
/// </summary>
public sealed class SpeedBoost : SagaBehavior
{
    /// <summary>How long the boost lasts.</summary>
    [SagaSetting("s", Min = 1, Max = 30)]
    public float Seconds = 5;

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    private float left;
    private Vector3 last;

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
        if (left <= 0)
        {
            Self.Rotate(0, 180 * deltaTime, 0);
            if (Self.Visible && IsNear("player", PickupDistance))
            {
                left = Seconds;
                last = player.Position;
                Self.Visible = false;
                Shared.Set("boost", 1);
                PlaySound("saga.pop");
                Say("Speed boost!");
            }
            return;
        }
        left -= deltaTime;
        // A player that doesn't read "boost" itself gets the push here.
        var step = player.Position - last;
        if (Shared.Get("boost.read") == 0 && step.Length < 1)
        {
            player.Move(new Vector3(step.X, 0, step.Z) * 0.8f);
        }
        last = player.Position;
        if (left <= 0)
        {
            Shared.Set("boost", 0);
            Self.Destroy();
        }
    }
}
)cs";

constexpr const char* kShieldPickup = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Protects the player who picked it up from lava, spikes and enemies.
/// </summary>
[Server]
public sealed class ShieldPickup : SagaBehavior
{
    /// <summary>How long the shield lasts.</summary>
    [SagaSetting("s", Min = 1, Max = 60)]
    public float Seconds = 8;

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    private float left;
    private bool spent;

    public override void OnStart()
    {
        Self.Color = Color.Blue;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (spent) return;
        if (left <= 0)
        {
            Self.Rotate(0, 90 * deltaTime, 0);
            if (Self.Visible && Seconds > 0 && TryShieldNearestPlayer(PickupDistance))
            {
                left = Seconds;
                Self.Visible = false;
                PlaySound("saga.pop");
                Say("Shield on for " + Seconds + " seconds!");
            }
            return;
        }
        left -= deltaTime;
        if (left <= 0)
        {
            spent = true;
            ReleaseShield();
            Say("Shield off.");
            Self.Destroy();
        }
    }
}
)cs";

constexpr const char* kTimeBonus = R"cs(using SagaEngine.Scripting;

/// <summary>
/// An hourglass that gives the round more time: it adds seconds to the
/// shared "time.left" that a Round Timer counts down.
/// </summary>
public sealed class TimeBonus : SagaBehavior
{
    /// <summary>How many seconds it adds.</summary>
    [SagaSetting("s", Min = 1, Max = 120)]
    public float Seconds = 10;

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 0, 90 * deltaTime);
        if (IsNear("player", PickupDistance))
        {
            Shared.Change("time.left", Seconds);
            PlaySound("saga.pop");
            Say("+" + Seconds + " seconds!");
            Self.Destroy();
        }
    }
}
)cs";

constexpr const char* kMysteryGift = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A gift box with a surprise: opening it gives a few coins, a big pile of
/// coins or an extra life, picked at random.
/// </summary>
[Server]
public sealed class MysteryGift : SagaBehavior
{
    /// <summary>How close the player comes to open it.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float OpenDistance = 1.2f;

    private float time;
    private bool taken;
    private float baseY;

    public override void OnStart()
    {
        baseY = Self.Position.Y;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (taken) return;
        time += deltaTime;
        var here = Self.Position;
        Self.Position = new Vector3(here.X, baseY + 0.15f * System.MathF.Abs(System.MathF.Sin(time * 3)), here.Z);
        if (NearestCharacter(OpenDistance) is null) return;
        var heart = Random.Chance(0.2f);
        var amount = heart ? 1 : Random.Chance(0.25f) ? 20 : Random.Range(2, 8);
        if (!TryAwardNearestPlayer(heart ? "lives" : "coins", amount, OpenDistance)) return;
        taken = true;
        PlaySound(heart ? "saga.pop" : "saga.coin");
        Self.Destroy();
    }
}
)cs";

constexpr const char* kRespawningCoin = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The nearest player earns one coin. After the cooldown, anyone can
/// collect it again in the same place.
/// </summary>
[Server]
public sealed class RespawningCoin : SagaBehavior
{
    /// <summary>How long it stays away.</summary>
    [SagaSetting("s", Min = 1, Max = 120)]
    public float ComeBackAfter = 8;

    /// <summary>How close the player comes to pick it up.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float PickupDistance = 1;

    private float away;

    public override void OnStart()
    {
        Self.Color = Color.Gold;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (away > 0)
        {
            away -= deltaTime;
            if (away <= 0)
            {
                Self.Visible = true;
            }
            return;
        }
        Self.Rotate(0, 180 * deltaTime, 0);
        if (TryAwardNearestPlayer("coins", 1, PickupDistance))
        {
            Self.Visible = false;
            away = ComeBackAfter;
        }
    }
}
)cs";

constexpr const char* kTreasureChest = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A chest that opens with a key: when the player comes near holding one,
/// it uses the key up, gives a pile of coins and sends "treasure".
/// </summary>
[Server]
public sealed class TreasureChest : SagaBehavior
{
    /// <summary>How many coins are inside.</summary>
    [SagaSetting(Min = 1, Max = 500)]
    public int Coins = 25;

    /// <summary>How close the player comes to open it.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float OpenDistance = 1.5f;

    private bool open;
    private bool told;

    public override void OnUpdate(float deltaTime)
    {
        if (open) return;
        if (!TryUsePlayerKey(OpenDistance, out var nearby, Coins))
        {
            if (nearby && !told)
            {
                PlaySound("saga.click");
                Say("The chest is locked. Bring a key!");
            }
            told = nearby;
            return;
        }
        open = true;
        Self.Rotate(-30, 0, 0);
        Broadcast("treasure");
        PlaySound("saga.coin");
        Say("Treasure! Coins: " + Shared.Get("coins"));
    }
}
)cs";

constexpr const char* kLockedDoor = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A door that needs a key: when the player comes near holding one, it
/// uses the key up and slides open for good.
/// </summary>
[Server]
public sealed class LockedDoor : SagaBehavior
{
    /// <summary>How close the player comes to unlock it.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float UnlockDistance = 2.5f;

    /// <summary>How fast it slides up once unlocked.</summary>
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float OpenSpeed = 2;

    private bool unlocked;
    private bool told;
    private float closedY;

    public override void OnStart()
    {
        closedY = Self.Position.Y;
        Self.Color = Color.Purple;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (unlocked)
        {
            var here = Self.Position;
            var target = closedY + Self.Scale.Y;
            if (here.Y < target) Self.MoveTowards(here.X, target, here.Z, OpenSpeed * deltaTime);
            return;
        }
        if (TryUsePlayerKey(UnlockDistance, out var nearby))
        {
            unlocked = true;
            Self.Color = Color.Green;
            PlaySound("saga.whoosh");
            Say("Unlocked!");
        }
        else if (!nearby) told = false;
        else if (!told)
        {
            told = true;
            PlaySound("saga.click");
            Say("Locked. Bring a key!");
        }
    }
}
)cs";

constexpr const char* kSteppingSwitch = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A switch the player flips by stepping on it: each visit turns its
/// channel on or off. Switch Doors on the same channel open while it is on.
/// </summary>
public sealed class SteppingSwitch : SagaBehavior
{
    /// <summary>The name that links it to Switch Doors; give each pair its own.</summary>
    [SagaSetting]
    public string Channel = "switch";

    /// <summary>How close the player comes to flip it.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float StepDistance = 1;

    private bool standing;

    public override void OnStart()
    {
        Self.Color = Shared.Get(Channel) > 0 ? Color.Green : Color.Red;
    }

    public override void OnUpdate(float deltaTime)
    {
        var near = IsNear("player", StepDistance);
        if (near && !standing)
        {
            var on = Shared.Get(Channel) <= 0;
            Shared.Set(Channel, on ? 1 : 0);
            Log.Info(Channel + (on ? " on" : " off"));
        }
        standing = near;
        Self.Color = Shared.Get(Channel) > 0 ? Color.Green : Color.Red;
    }
}
)cs";

constexpr const char* kPressurePlate = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A plate that is on only while the player stands on it. Switch Doors on
/// the same channel stay open as long as someone stands there.
/// </summary>
public sealed class PressurePlate : SagaBehavior
{
    /// <summary>The name that links it to Switch Doors.</summary>
    [SagaSetting]
    public string Channel = "plate";

    /// <summary>How close the player stands to press it.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float StepDistance = 1;

    private float restY;

    public override void OnStart()
    {
        restY = Self.Position.Y;
    }

    public override void OnUpdate(float deltaTime)
    {
        var pressed = IsNear("player", StepDistance);
        Shared.Set(Channel, pressed ? 1 : 0);
        var here = Self.Position;
        Self.Position = new Vector3(here.X, pressed ? restY - 0.04f : restY, here.Z);
        Self.Color = pressed ? Color.Green : Color.Gray;
    }
}
)cs";

constexpr const char* kCoopPlate = R"cs(using SagaEngine.Scripting;

/// <summary>Turns green while a player stands on it. Link it from a Co-op Door.</summary>
[Server]
public sealed class CoopPlate : SagaBehavior, IPlayerZone
{
    /// <summary>How far from the middle a player can stand.</summary>
    [SagaSetting("m", Min = 0.1, Max = 5)]
    public float Radius = 0.9f;

    // The Racer's position is the middle of its two-meter capsule.
    public bool ContainsPlayer(Vector3 offset)
    {
        return offset.Y >= -0.2f && offset.Y <= 1.2f &&
            offset.X * offset.X + offset.Z * offset.Z <= Radius * Radius;
    }

    private bool? pressed;

    public override void OnUpdate(float deltaTime)
    {
        var occupied = IsZoneOccupied();
        if (pressed == occupied) return;
        pressed = occupied;
        Self.Color = occupied ? Color.Green : Color.Blue;
    }
}
)cs";

constexpr const char* kCoopDoor = R"cs(using SagaEngine.Scripting;

/// <summary>Link two Co-op Plates in Settings. Once open, both players can walk through.</summary>
[Server]
public sealed class CoopDoor : SagaBehavior
{
    /// <summary>The first Co-op Plate in this scene.</summary>
    [SagaSetting]
    public string FirstPlate = "";

    /// <summary>A different Co-op Plate. Optional when either plate is enough.</summary>
    [SagaSetting]
    public string SecondPlate = "";

    /// <summary>Two different players on both plates, or one player on either plate.</summary>
    [SagaSetting(Min = 1, Max = 2)]
    public int PlayersRequired = 2;

    /// <summary>How fast the door slides up.</summary>
    [SagaSetting("m/s", Min = 0.5, Max = 10)]
    public float Speed = 3;

    private bool open;
    private float raisedY;

    public override void OnStart()
    {
        raisedY = Self.Position.Y + Self.Scale.Y;
        Self.Color = Color.Blue;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!open)
        {
            if (!AreZonesOccupied(FirstPlate, SecondPlate, PlayersRequired != 1)) return;
            open = true;
            Self.Color = Color.Green;
        }
        var here = Self.Position;
        if (here.Y < raisedY) Self.MoveTowards(here.X, raisedY, here.Z, Speed * deltaTime);
    }
}
)cs";

constexpr const char* kSwitchDoor = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A door worked from somewhere else: it slides open while its channel is
/// on, set by a Switch or a Pressure Plate with the same channel, and
/// closes when it goes off.
/// </summary>
public sealed class SwitchDoor : SagaBehavior
{
    /// <summary>The channel of the Switch or Pressure Plate that opens it.</summary>
    [SagaSetting]
    public string Channel = "switch";

    /// <summary>How fast it slides.</summary>
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 3;

    private float closedY;

    public override void OnStart()
    {
        closedY = Self.Position.Y;
        Self.Color = Color.Blue;
    }

    public override void OnUpdate(float deltaTime)
    {
        var open = Shared.Get(Channel) > 0;
        var target = open ? closedY + Self.Scale.Y : closedY;
        var here = Self.Position;
        Self.MoveTowards(here.X, target, here.Z, Speed * deltaTime);
    }
}
)cs";

constexpr const char* kCoinGate = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A gate that stays shut until the player has collected enough coins,
/// then sinks into the ground.
/// </summary>
public sealed class CoinGate : SagaBehavior
{
    /// <summary>How many coins open it.</summary>
    [SagaSetting(Min = 1, Max = 500)]
    public int CoinsNeeded = 10;

    private float closedY;
    private bool opened;
    private bool told;

    public override void OnStart()
    {
        closedY = Self.Position.Y;
        Self.Color = Color.Gold;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!opened && Shared.Get("coins") >= CoinsNeeded)
        {
            opened = true;
            PlaySound("saga.whoosh");
            Say("The gate opens!");
        }
        if (opened)
        {
            if (Self.Position.Y > closedY - Self.Scale.Y)
            {
                Self.Move(0, -2 * deltaTime, 0);
            }
            return;
        }
        if (IsNear("player", 2.5f) && !told)
        {
            told = true;
            Say("Collect " + CoinsNeeded + " coins to open the gate. You have " + Shared.Get("coins") + ".");
        }
        else if (!IsNear("player", 2.5f))
        {
            told = false;
        }
    }
}
)cs";

constexpr const char* kTeleporter = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A portal that sends the player to another object: by default the one
/// called Teleport Exit. Put the exit anywhere, or set Destination to the
/// id of any object in the scene.
/// </summary>
public sealed class Teleporter : SagaBehavior
{
    /// <summary>The scene id of the object the player arrives at.</summary>
    [SagaSetting]
    public string Destination = "teleport-exit";

    /// <summary>How close the player comes to step in.</summary>
    [SagaSetting("m", Min = 0, Max = 5)]
    public float EnterDistance = 1;

    private float rest;

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, 60 * deltaTime, 0);
        if (rest > 0)
        {
            rest -= deltaTime;
            return;
        }
        var player = World.Find("player");
        var exit = World.Find(Destination);
        if (!player.IsValid || !IsNear("player", EnterDistance))
        {
            return;
        }
        if (!exit.IsValid)
        {
            Log.Info("This teleporter has nowhere to go: add a Teleport Exit.");
            rest = 3;
            return;
        }
        player.Position += exit.WorldPosition + new Vector3(0, 0.5f, 0) - player.WorldPosition;
        PlaySound("saga.whoosh");
        rest = 1;
    }
}
)cs";

constexpr const char* kElevator = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A lift: when the player steps on, it rises, waits at the top and comes
/// back down. The player rides along.
/// </summary>
public sealed class Elevator : SagaBehavior
{
    /// <summary>How far up it goes.</summary>
    [SagaSetting("m", Min = 1, Max = 50)]
    public float Height = 6;

    /// <summary>How fast it moves.</summary>
    [SagaSetting("m/s", Min = 0.5, Max = 10)]
    public float Speed = 2;

    /// <summary>How long it waits at the top.</summary>
    [SagaSetting("s", Min = 0, Max = 30)]
    public float WaitAtTop = 2;

    private float bottom;
    private float wait;
    private int state; // 0 waiting below, 1 going up, 2 at the top, 3 going down

    public override void OnStart()
    {
        bottom = Self.Position.Y;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        var riding = player.IsValid && IsNear("player", 1.5f + Self.Scale.X / 2) &&
                     player.Position.Y > Self.Position.Y;
        var step = Speed * deltaTime;
        if (state == 0 && riding)
        {
            state = 1;
        }
        else if (state == 1)
        {
            Self.Move(0, step, 0);
            if (riding)
            {
                player.Move(0, step, 0);
            }
            if (Self.Position.Y >= bottom + Height)
            {
                state = 2;
                wait = WaitAtTop;
            }
        }
        else if (state == 2)
        {
            wait -= deltaTime;
            if (wait <= 0)
            {
                state = 3;
            }
        }
        else if (state == 3)
        {
            Self.Move(0, -step, 0);
            if (Self.Position.Y <= bottom)
            {
                var here = Self.Position;
                Self.Position = new Vector3(here.X, bottom, here.Z);
                state = 0;
            }
        }
    }
}
)cs";

constexpr const char* kSpikeTrap = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// Spikes that pop up and sink back again and again. Standing on them
/// while they are up sends the player back to the last checkpoint.
/// </summary>
[Server]
public sealed class SpikeTrap : SagaBehavior, IPlayerHazard
{
    /// <summary>How long they stay up, and then down.</summary>
    [SagaSetting("s", Min = 0.2, Max = 10)]
    public float Seconds = 1.5f;

    private bool up;
    private float downY;

    public override void OnStart()
    {
        downY = Self.Position.Y;
        Self.Color = Color.Gray;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Every(Seconds))
        {
            up = !up;
            var here = Self.Position;
            Self.Position = new Vector3(here.X, up ? downY + Self.Scale.Y : downY, here.Z);
            Self.Color = up ? Color.Red : Color.Gray;
        }
        if (RespawnPlayersInZone() > 0)
        {
            PlaySound("saga.hurt");
            Say("Ouch, spikes!");
        }
    }

    public bool HitsPlayer(Vector3 offset)
    {
        if (!up) return false;
        var half = Self.Scale * 0.5f;
        return MathF.Abs(offset.X) < half.X + 0.3f && MathF.Abs(offset.Z) < half.Z + 0.3f &&
            offset.Y >= -half.Y - 1 && offset.Y < half.Y + 1;
    }
}
)cs";

constexpr const char* kSpinningBar = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A long bar that sweeps around its middle. Getting hit sends the player
/// back to the last checkpoint: jump over it or keep out of its way.
/// </summary>
[Server]
public sealed class SpinningBar : SagaBehavior, IPlayerHazard
{
    /// <summary>How fast it turns.</summary>
    [SagaSetting("deg/s", Min = 0, Max = 720)]
    public float TurnSpeed = 90;

    public override void OnStart()
    {
        Self.Color = Color.Red;
    }

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(0, TurnSpeed * deltaTime, 0);
        if (RespawnPlayersInZone() > 0)
        {
            PlaySound("saga.hurt");
            Say("Swept away!");
        }
    }

    public bool HitsPlayer(Vector3 offset)
    {
        var half = Self.Scale.Z / 2;
        var along = Self.Forward;
        var t = Math.Clamp(Vector3.Dot(offset, along), -half, half);
        var apart = offset - along * t;
        var flat = MathF.Sqrt(apart.X * apart.X + apart.Z * apart.Z);
        return flat < Self.Scale.X / 2 + 0.4f && MathF.Abs(apart.Y) < Self.Scale.Y / 2 + 0.8f;
    }
}
)cs";

constexpr const char* kPatrollingEnemy = R"cs(using SagaEngine.Scripting;

/// <summary>
/// An enemy that walks back and forth along the way it faces. Touching it
/// sends the player back to the last checkpoint.
/// </summary>
[Server]
public sealed class PatrollingEnemy : SagaBehavior, IPlayerHazard
{
    /// <summary>How far it walks each way.</summary>
    [SagaSetting("m", Min = 0, Max = 50)]
    public float Distance = 5;

    /// <summary>How fast it walks.</summary>
    [SagaSetting("m/s", Min = 0, Max = 10)]
    public float Speed = 2;

    private Vector3 home;
    private Vector3 along;
    private float walked;
    private float direction = 1;

    public override void OnStart()
    {
        home = Self.Position;
        along = Self.Forward;
    }

    public override void OnUpdate(float deltaTime)
    {
        walked += direction * Speed * deltaTime;
        if (walked > Distance || walked < 0)
        {
            direction = -direction;
            walked = System.Math.Clamp(walked, 0, Distance);
            Self.Rotate(0, 180, 0);
        }
        Self.Position = home + along * walked;
        if (RespawnPlayersInZone() > 0)
        {
            PlaySound("saga.hurt");
            Say("Caught!");
        }
    }

    public bool HitsPlayer(Vector3 offset)
    {
        return offset.Length <= 1;
    }
}
)cs";

constexpr const char* kLaserGate = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A laser that switches on and off. Crossing it while it is on sends the
/// player back to the last checkpoint: wait for it to go dark.
/// </summary>
[Server]
public sealed class LaserGate : SagaBehavior, IPlayerHazard
{
    /// <summary>How long it stays on.</summary>
    [SagaSetting("s", Min = 0.2, Max = 10)]
    public float OnSeconds = 2;

    /// <summary>How long it stays off.</summary>
    [SagaSetting("s", Min = 0.2, Max = 10)]
    public float OffSeconds = 1.5f;

    private bool on = true;
    private float left;

    public override void OnStart()
    {
        left = OnSeconds;
    }

    public override void OnUpdate(float deltaTime)
    {
        left -= deltaTime;
        if (left <= 0)
        {
            on = !on;
            left = on ? OnSeconds : OffSeconds;
            Self.Visible = on;
        }
        if (RespawnPlayersInZone() > 0)
        {
            PlaySound("saga.hurt");
            Say("Zapped!");
        }
    }

    public bool HitsPlayer(Vector3 offset)
    {
        if (!on) return false;
        var half = Self.Scale * 0.5f;
        return MathF.Abs(offset.X) < half.X + 0.3f && MathF.Abs(offset.Z) < half.Z + 0.3f &&
            MathF.Abs(offset.Y) < half.Y + 0.8f;
    }
}
)cs";

constexpr const char* kFallZone = R"cs(using SagaEngine.Scripting;

/// <summary>
/// An invisible floor under the course: a player that falls below it goes
/// back to the last checkpoint. It shows in the editor and hides in Play.
/// </summary>
[Server]
public sealed class FallZone : SagaBehavior, IPlayerHazard
{
    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (RespawnPlayersInZone(ignoreShield: true) > 0)
        {
            PlaySound("saga.hurt");
            Say("Fell off! Falls: " + Shared.Get("falls"));
        }
    }

    public bool HitsPlayer(Vector3 offset) => offset.Y < 0;
}
)cs";

constexpr const char* kCrusher = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A heavy block that rises slowly and slams down. Being under it when it
/// lands sends the player back to the last checkpoint.
/// </summary>
[Server]
public sealed class Crusher : SagaBehavior, IPlayerHazard
{
    /// <summary>How high it rises.</summary>
    [SagaSetting("m", Min = 1, Max = 20)]
    public float Height = 3;

    /// <summary>How long it waits at the top and at the bottom.</summary>
    [SagaSetting("s", Min = 0, Max = 10)]
    public float Wait = 1;

    private float groundY;
    private float wait;
    private bool rising = true;
    private bool landed;

    public override void OnStart()
    {
        groundY = Self.Position.Y;
        Self.Color = Color.Gray;
    }

    public override void OnUpdate(float deltaTime)
    {
        landed = false;
        MoveCrusher(deltaTime);
        if (RespawnPlayersInZone() > 0)
        {
            PlaySound("saga.hurt");
            Say("Crushed!");
        }
    }

    private void MoveCrusher(float deltaTime)
    {
        if (wait > 0)
        {
            wait -= deltaTime;
            return;
        }
        var here = Self.Position;
        if (rising)
        {
            Self.MoveTowards(here.X, groundY + Height, here.Z, 1.5f * deltaTime);
            if (Self.Position.Y >= groundY + Height - 0.01f)
            {
                rising = false;
                wait = Wait;
            }
            return;
        }
        Self.MoveTowards(here.X, groundY, here.Z, 12 * deltaTime);
        if (Self.Position.Y > groundY + 0.01f)
        {
            return;
        }
        rising = true;
        wait = Wait;
        landed = true;
    }

    public bool HitsPlayer(Vector3 offset)
    {
        if (!landed) return false;
        var half = Self.Scale * 0.5f;
        return MathF.Abs(offset.X) < half.X + 0.3f && MathF.Abs(offset.Z) < half.Z + 0.3f &&
            offset.Y >= -half.Y - 1 && offset.Y < half.Y + 1.5f;
    }
}
)cs";

constexpr const char* kFallingPlatform = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A platform that gives way: soon after the player steps on it, it shakes,
/// drops away and comes back a few seconds later.
/// </summary>
public sealed class FallingPlatform : SagaBehavior
{
    /// <summary>How long it holds once the player is on it.</summary>
    [SagaSetting("s", Min = 0.1, Max = 5)]
    public float HoldFor = 0.6f;

    /// <summary>How long it stays away before coming back.</summary>
    [SagaSetting("s", Min = 1, Max = 30)]
    public float ComeBackAfter = 3;

    private Vector3 home;
    private float timer;
    private int state; // 0 waiting, 1 shaking, 2 falling

    public override void OnStart()
    {
        home = Self.Position;
        Self.Color = Color.Orange;
    }

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (state == 0)
        {
            if (player.IsValid && IsNear("player", 1 + Self.Scale.X / 2) && player.Position.Y > home.Y)
            {
                state = 1;
                timer = HoldFor;
            }
            return;
        }
        timer -= deltaTime;
        if (state == 1)
        {
            Self.Position = home + new Vector3(Random.Range(-0.05f, 0.05f), 0, Random.Range(-0.05f, 0.05f));
            if (timer <= 0)
            {
                state = 2;
                timer = ComeBackAfter;
            }
            return;
        }
        Self.Move(0, -8 * deltaTime, 0);
        if (timer <= 0)
        {
            Self.Position = home;
            state = 0;
        }
    }
}
)cs";

constexpr const char* kConveyorBelt = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A moving floor that carries whoever stands on it the way it faces.
/// Turn it to change the direction; a negative speed runs it backward.
/// </summary>
public sealed class ConveyorBelt : SagaBehavior
{
    /// <summary>How fast it carries the player.</summary>
    [SagaSetting("m/s", Min = -10, Max = 10)]
    public float Speed = 3;

    public override void OnUpdate(float deltaTime)
    {
        var player = World.Find("player");
        if (!player.IsValid)
        {
            return;
        }
        var size = Self.Scale;
        var at = player.WorldPosition;
        var here = Self.WorldPosition;
        var offset = at - here;
        var forward = Self.Forward;
        var right = new Vector3(-forward.Z, 0, forward.X);
        var onTop = MathF.Abs(Vector3.Dot(offset, forward)) < size.Z / 2 &&
                    MathF.Abs(Vector3.Dot(offset, right)) < size.X / 2 &&
                    offset.Y > 0 && offset.Y < size.Y / 2 + 1.2f;
        if (onTop)
        {
            player.Move(forward * (Speed * deltaTime));
        }
    }
}
)cs";

constexpr const char* kBlinkingPlatform = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A platform that comes and goes: it is there for a few seconds, then
/// vanishes for a while. Give a row of them different start delays.
/// </summary>
public sealed class BlinkingPlatform : SagaBehavior
{
    /// <summary>How long it is there.</summary>
    [SagaSetting("s", Min = 0.2, Max = 10)]
    public float ThereFor = 2;

    /// <summary>How long it is gone.</summary>
    [SagaSetting("s", Min = 0.2, Max = 10)]
    public float GoneFor = 1.5f;

    /// <summary>Waits this long before its first blink.</summary>
    [SagaSetting("s", Min = 0, Max = 10)]
    public float StartDelay = 0;

    private Vector3 home;
    private float timer;
    private bool there = true;

    public override void OnStart()
    {
        home = Self.Position;
        timer = ThereFor + StartDelay;
        Self.Color = Color.Purple;
    }

    public override void OnUpdate(float deltaTime)
    {
        timer -= deltaTime;
        if (there && timer < 0.5f)
        {
            Self.Color = Every(0.1f) ? Color.White : Color.Purple;
        }
        if (timer > 0)
        {
            return;
        }
        there = !there;
        timer = there ? ThereFor : GoneFor;
        Self.Visible = there;
        Self.Color = Color.Purple;
        // Out of the way while gone, so nothing stands on it.
        Self.Position = there ? home : home + new Vector3(0, -500, 0);
    }
}
)cs";

constexpr const char* kOrbitingPlatform = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// A platform that travels around a circle, starting where it was put.
/// </summary>
public sealed class OrbitingPlatform : SagaBehavior
{
    /// <summary>How far from the middle of its circle it travels.</summary>
    [SagaSetting("m", Min = 0.5, Max = 30)]
    public float Radius = 3;

    /// <summary>How fast it goes around.</summary>
    [SagaSetting("deg/s", Min = -360, Max = 360)]
    public float TurnSpeed = 45;

    private Vector3 middle;
    private float angle;

    public override void OnStart()
    {
        middle = Self.Position - new Vector3(Radius, 0, 0);
    }

    public override void OnUpdate(float deltaTime)
    {
        angle += TurnSpeed * deltaTime * MathF.PI / 180f;
        Self.Position = middle + new Vector3(MathF.Cos(angle) * Radius, 0, MathF.Sin(angle) * Radius);
    }
}
)cs";

constexpr const char* kSpawnPoint = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Where the player starts: when Play begins the player is put here, and
/// dangers send it back here until it reaches a checkpoint. The pad hides
/// in Play.
/// </summary>
public sealed class SpawnPoint : SagaBehavior
{
    private bool placed;

    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        // Runs once, after the player has set its own start, so this one wins.
        var player = World.Find("player");
        if (placed || !player.IsValid)
        {
            return;
        }
        placed = true;
        var at = Self.WorldPosition + new Vector3(0, 1, 0);
        player.Position += at - player.WorldPosition;
        Shared.Set("start.x", player.Position.X);
        Shared.Set("start.y", player.Position.Y);
        Shared.Set("start.z", player.Position.Z);
        Shared.Set("start.set", 1);
    }
}
)cs";

constexpr const char* kFinishLine = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The end of a race: crossing it tells how long the run took, sends
/// "goal", and keeps the best time of this session in "best.time".
/// </summary>
public sealed class FinishLine : SagaBehavior
{
    /// <summary>How close the player comes to finish.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float ReachDistance = 2;

    private float time;
    private bool done;

    public override void OnStart()
    {
        Self.Color = Color.White;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (done)
        {
            return;
        }
        time += deltaTime;
        if (!IsNear("player", ReachDistance))
        {
            return;
        }
        done = true;
        Self.Color = Color.Green;
        var best = Shared.Get("best.time");
        if (best == 0 || time < best)
        {
            Shared.Set("best.time", time);
        }
        Broadcast("goal");
        EndRound();
        PlaySound("saga.win");
        Say("Finished in " + time.ToString("0.0") + " s! Best: " + Shared.Get("best.time").ToString("0.0") + " s");
    }
}
)cs";

constexpr const char* kRoundTimer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Gives the round a time limit, kept in the shared "time.left". When it
/// runs out it sends "time-up", tells the score and starts the scene again.
/// It hides in Play.
/// </summary>
public sealed class RoundTimer : SagaBehavior
{
    /// <summary>How long a round lasts.</summary>
    [SagaSetting("s", Min = 5, Max = 3600)]
    public float Seconds = 60;

    /// <summary>Starts the scene again this long after time is up; 0 never does.</summary>
    [SagaSetting("s", Min = 0, Max = 30)]
    public float RestartAfter = 4;

    private bool over;
    private float wait;
    private int shown = -1;

    public override void OnStart()
    {
        Self.Visible = false;
        Shared.Set("time.left", Seconds);
    }

    public override void OnUpdate(float deltaTime)
    {
        if (over)
        {
            wait -= deltaTime;
            if (RestartAfter > 0 && wait <= 0)
            {
                World.RestartScene();
            }
            return;
        }
        if (Received("goal") || IsRoundOver)
        {
            over = true;
            wait = RestartAfter;
            return;
        }
        Shared.Change("time.left", -deltaTime);
        var left = (int)System.MathF.Ceiling(Shared.Get("time.left"));
        if (left != shown && (left % 10 == 0 || left <= 5) && left > 0)
        {
            if (left <= 5) PlaySound("saga.click");
            Say(left + " seconds left");
        }
        shown = left;
        if (Shared.Get("time.left") <= 0)
        {
            over = true;
            wait = RestartAfter;
            Broadcast("time-up");
            EndRound();
            PlaySound("saga.lose");
            Say("Time's up! Coins: " + Shared.Get("coins"));
        }
    }
}
)cs";

constexpr const char* kCoinGoal = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Wins the game once the player has collected enough coins: it sends
/// "goal", which also stops a Round Timer. It hides in Play.
/// </summary>
public sealed class CoinGoal : SagaBehavior
{
    /// <summary>How many coins win.</summary>
    [SagaSetting(Min = 1, Max = 1000)]
    public int CoinsToWin = 10;

    private bool won;

    public override void OnStart()
    {
        Self.Visible = false;
        Say("Collect " + CoinsToWin + " coins!");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!won && Shared.Get("coins") >= CoinsToWin)
        {
            won = true;
            Broadcast("goal");
            EndRound();
            PlaySound("saga.win");
            Say("You win! " + CoinsToWin + " coins collected.");
        }
    }
}
)cs";

constexpr const char* kLives = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A danger costs one life. In multiplayer the last life sends just that
/// player back to their start with fresh lives. Solo play restarts the scene.
/// </summary>
[Server]
public sealed class Lives : SagaBehavior
{
    /// <summary>How many lives the player starts with.</summary>
    [SagaSetting(Min = 1, Max = 99)]
    public int StartLives = 3;

    private float seenFalls;
    private bool over;
    private bool individual;
    private float wait;

    public override void OnStart()
    {
        Self.Visible = false;
        individual = StartPlayerLives(StartLives);
        if (individual) return;
        Shared.Set("lives", StartLives);
        seenFalls = Shared.Get("falls");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (individual) return;
        if (over)
        {
            wait -= deltaTime;
            if (wait <= 0)
            {
                World.RestartScene();
            }
            return;
        }
        var falls = Shared.Get("falls");
        if (falls <= seenFalls)
        {
            return;
        }
        Shared.Change("lives", -(falls - seenFalls));
        seenFalls = falls;
        if (Shared.Get("lives") > 0)
        {
            Say("Lives left: " + Shared.Get("lives"));
            return;
        }
        over = true;
        wait = 3;
        Broadcast("game-over");
        EndRound();
        PlaySound("saga.lose");
        Say("Game over! Coins: " + Shared.Get("coins"));
    }
}
)cs";

constexpr const char* kGameRules = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The rules of the whole game. No player owns the Game object, so in a
/// game with many players this runs once, on the server. The game numbers
/// set here start the game, and every player reads the same ones.
/// </summary>
public sealed class GameRules : SagaBehavior
{
    public override void OnStart()
    {
    }
}
)cs";

constexpr const char* kGameScreen = R"cs(using System;
using SagaEngine.Scripting;

/// <summary>
/// What the player sees on the game screen while playing: the numbers the
/// Kit's parts keep, such as coins, lives and time, in the top left corner,
/// and what the game says, such as "You win!", in the middle. Saga adds a
/// line here for each Kit part that keeps a number.
/// </summary>
public sealed class GameScreen : SagaBehavior
{
    public override void OnStart()
    {
        Screen.Text("saga.values", "shown");
    }

    public override void OnUpdate(float deltaTime)
    {
        Screen.Text("saga.say", Said);
    }
}
)cs";

constexpr const char* kRacer = R"cs(using SagaEngine.Scripting;

/// <summary>
/// A racer for a game with several players: each player gets a copy of it
/// at a player start, and moves their own with W A S D and Space. The main
/// camera follows it on its player's screen. Falling off the track sends it
/// back to its own checkpoint or starting position.
/// </summary>
[PlayerCharacter]
public sealed class Racer : SagaBehavior
{
    /// <summary>How fast the racer runs.</summary>
    [SagaSetting("m/s", Min = 1, Max = 20)]
    public float MoveSpeed = 7;

    /// <summary>How high one jump goes.</summary>
    [SagaSetting("m", Min = 0, Max = 10)]
    public float JumpHeight = 1.6f;

    /// <summary>Below this height the racer has fallen off the track.</summary>
    [SagaSetting("m", Min = -100, Max = 0)]
    public float FallHeight = -20;

    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;
    private bool finished;

    public override void OnStart()
    {
        start = Self.Position;
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = view.Position - Self.Position;
        }
    }

    public override void OnTouch(GameObject other)
    {
        if (finished || !other.Is("finish"))
        {
            return;
        }
        finished = true;
        Say("You crossed the finish line after " + Shared.Get("race.time").ToString("0.0") + " s!");
    }

    public override void OnUpdate(float deltaTime)
    {
        WalkWithInput(MoveSpeed, JumpHeight);
        if (Self.Position.Y < FallHeight)
        {
            Self.Position = LastCheckpointOrStart(start);
        }
        if (view is { IsValid: true })
        {
            view.Position = Self.Position + viewOffset;
        }
    }
}
)cs";

constexpr const char* kRaceFinish = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The end of a race for several players. It keeps the race's clock in the
/// game number "race.time" and counts who is home in "race.finished", so
/// every player sees the same. The first racer to touch it wins the race:
/// it turns green and sends "race-won".
/// </summary>
public sealed class RaceFinish : SagaBehavior
{
    public override void OnStart()
    {
        Self.Color = Color.White;
        Shared.Set("race.time", 0);
        Shared.Set("race.finished", 0);
    }

    public override void OnTouch(GameObject other)
    {
        Shared.Change("race.finished", 1);
        if (Shared.Get("race.finished") == 1)
        {
            Self.Color = Color.Green;
            Broadcast("race-won");
            EndRound();
            Say("The race is won in " + Shared.Get("race.time").ToString("0.0") + " s!");
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Shared.Get("race.finished") == 0)
        {
            Shared.Change("race.time", deltaTime);
        }
    }
}
)cs";

constexpr const char* kRestartKey = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Starts the scene again when the player presses R, for a quick retry.
/// It hides in Play.
/// </summary>
public sealed class RestartKey : SagaBehavior
{
    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.IsPressed("Restart"))
        {
            World.RestartScene();
        }
    }
}
)cs";

constexpr const char* kBackgroundMusic = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Plays music while the game runs, round and round. The music goes on into
/// the next scene; a scene with other music switches to it there. It hides
/// in Play.
/// </summary>
public sealed class BackgroundMusic : SagaBehavior
{
    /// <summary>The sound to play, such as saga.music or a music file dropped into the scene.</summary>
    [SagaSetting]
    public string Music = "saga.music";

    private static int playing;
    private static string playingMusic = "";

    public override void OnStart()
    {
        Self.Visible = false;
        if (playingMusic == Music && Sound.IsPlaying(playing)) return;
        Sound.Stop(playing);
        playing = Sound.Play(Music);
        playingMusic = Music;
    }
}
)cs";

constexpr const char* kTitleScreen = R"cs(using SagaEngine.Scripting;

/// <summary>
/// The game's first screen: shows its name until the player presses Space,
/// then goes to the scene where the game begins. Put it in a scene of its
/// own and make that the start scene. It hides in Play.
/// </summary>
public sealed class TitleScreen : SagaBehavior
{
    /// <summary>The game's name, shown in the middle of the screen.</summary>
    [SagaSetting]
    public string Title = "My Game";

    /// <summary>The scene the game begins in, by its name, such as Level 1.</summary>
    [SagaSetting]
    public string ToScene = "Main";

    private bool going;

    public override void OnStart()
    {
        Self.Visible = false;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (going) return;
        if (Every(2)) Say(Title + ". Press Space to play!", 2.2f);
        if (!Input.IsPressed("Jump") || string.IsNullOrEmpty(ToScene)) return;
        going = true;
        PlaySound("saga.click");
        Say("", 0);
        World.LoadScene(ToScene);
    }
}
)cs";

constexpr const char* kDayNightCycle = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Turns the sun across the sky: the light it is on goes around once in a
/// day's length, so the scene passes from morning through night.
/// </summary>
public sealed class DayNightCycle : SagaBehavior
{
    /// <summary>How long one whole day takes.</summary>
    [SagaSetting("s", Min = 10, Max = 3600)]
    public float DayLength = 120;

    public override void OnUpdate(float deltaTime)
    {
        Self.Rotate(360 / DayLength * deltaTime, 0, 0);
    }
}
)cs";

constexpr const char* kFlickeringLight = R"cs(using SagaEngine.Scripting;

/// <summary>
/// Makes its light flicker like a candle or a broken lamp: it keeps going
/// dim and bright, and now and then blinks off.
/// </summary>
public sealed class FlickeringLight : SagaBehavior
{
    /// <summary>How often it changes, in times a second.</summary>
    [SagaSetting(Min = 1, Max = 30)]
    public float Speed = 8;

    private float brightest;

    public override void OnStart()
    {
        brightest = Self.LightIntensity;
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Every(1 / Speed))
        {
            var level = Random.Chance(0.08f) ? 0.05f : Random.Range(0.55f, 1f);
            Self.LightIntensity = brightest * level;
        }
    }
}
)cs";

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
