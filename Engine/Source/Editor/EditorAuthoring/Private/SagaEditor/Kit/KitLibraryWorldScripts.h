// SPDX-License-Identifier: MPL-2.0
/// @file KitLibraryWorldScripts.h
/// @brief The C# behind the Library's doors, switches, dangers and moving
///        platforms. Private to KitLibrary.cpp.

#pragma once

namespace SagaEditor::KitLibraryDetail
{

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

} // namespace SagaEditor::KitLibraryDetail
