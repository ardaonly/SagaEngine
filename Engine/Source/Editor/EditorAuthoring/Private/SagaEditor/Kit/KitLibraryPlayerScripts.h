// SPDX-License-Identifier: MPL-2.0
/// @file KitLibraryPlayerScripts.h
/// @brief The C# behind the Library's players, Scene Door and pickups.
///        Private to KitLibrary.cpp.

#pragma once

namespace SagaEditor::KitLibraryDetail
{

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

} // namespace SagaEditor::KitLibraryDetail
