// SPDX-License-Identifier: MIT

using System.Collections.Generic;
using System.Linq;
using SagaEngine.Scripting;

namespace RetroRaid;

/// <summary>
/// The player: a first-person raider who walks, turns, shoots and opens
/// doors. The camera is the child object <c>raider-eyes</c>, so it follows
/// the raider and turns with it. Shots are rays from the eyes: the first
/// object a ray hits takes the damage when it has a <see cref="Monster"/>
/// behavior. Everything here is ordinary Saga C#; the engine knows nothing
/// about shooters.
/// </summary>
public sealed class Raider : SagaBehavior
{
    [SagaSetting("m/s", Min = 1, Max = 15)]
    public float WalkSpeed = 7f;

    /// <summary>How fast the arrow keys or a stick turn the raider.</summary>
    [SagaSetting("deg/s", Min = 30, Max = 360)]
    public float TurnSpeed = 150f;

    /// <summary>Degrees the view turns for each pixel the mouse moves.</summary>
    [SagaSetting("deg", Min = 0.01, Max = 1)]
    public float MouseSensitivity = 0.12f;

    [SagaSetting(Min = 1, Max = 400)]
    public int MaxHealth = 100;

    [SagaSetting(Min = 0, Max = 400)]
    public int StartAmmo = 40;

    [SagaSetting(Min = 1, Max = 200)]
    public int ShotDamage = 12;

    [SagaSetting("s", Min = 0.05, Max = 2)]
    public float ShotInterval = 0.28f;

    /// <summary>The scene a shot after dying starts again: this level's own scene.</summary>
    [SagaSetting]
    public string Level = "Bunker";

    /// <summary>Shown when the raider dies.</summary>
    [SagaSetting]
    public string DeathMessage = "You died. Fire to try again.";

    private const float ShotRange = 80f;
    private const float UseRange = 2.2f;
    private const float FlashSeconds = 0.06f;
    private const float MaxPitch = 70f;

    private readonly HashSet<string> keys = new(StringComparer.Ordinal);
    private GameObject eyes = null!;
    private GameObject flash = null!;
    private float yaw;
    private float pitch;
    private float shotTimer;
    private float flashTimer;
    private float hurtTimer;
    private float messageTimer;
    private float deadTimer;
    private string message = "";
    private string? shownHealth;
    private string? shownAmmo;
    private string? shownKeys;
    private string? shownMessage;
    private string? shownView;

    public int Health { get; private set; }
    public int Armor { get; private set; }
    public int Ammo { get; private set; }
    public int Kills { get; private set; }
    public bool Dead => Health <= 0;

    public override void OnStart()
    {
        eyes = World.Find("raider-eyes");
        flash = World.Find("raider-flash");
        Health = MaxHealth;
        Ammo = StartAmmo;
        yaw = Self.Rotation.Y;
        if (flash.IsValid) flash.LightIntensity = 0f;
        Input.LockCursor(true);
        Say("Find the exit switch.");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (Input.IsPressed("Exit"))
        {
            Context.Runtime.RequestExit();
            return;
        }
        Tick(deltaTime);
        if (Dead)
        {
            deadTimer += deltaTime;
            // The view sinks to the floor; a shot after a moment starts the level again.
            if (eyes.IsValid) eyes.Position = eyes.Position with { Y = MathF.Max(0.25f, eyes.Position.Y - deltaTime) };
            if (deadTimer > 1f && Input.IsPressed("Fire")) World.LoadScene(Level);
            Publish();
            return;
        }
        Look(deltaTime);
        Stride();
        if (Input.IsHeld("Fire") && shotTimer <= 0f) Shoot();
        if (Input.IsPressed("Use")) Use();
        Publish();
    }

    /// <summary>Takes damage; armor soaks up a third of it while it lasts.</summary>
    public void Hurt(int amount)
    {
        if (Dead || amount <= 0) return;
        var soaked = Math.Min(Armor, amount / 3);
        Armor -= soaked;
        Health = Math.Max(0, Health - (amount - soaked));
        hurtTimer = 0.25f;
        Self.PlaySound("raider.hurt");
        if (Dead)
        {
            Self.PlaySound("raider.die");
            Say(DeathMessage, 1000f);
        }
    }

    /// <summary>Gives health up to the most the raider can have; false when already full.</summary>
    public bool Heal(int amount)
    {
        if (Dead || Health >= MaxHealth) return false;
        Health = Math.Min(MaxHealth, Health + amount);
        return true;
    }

    public bool GiveArmor(int amount)
    {
        if (Dead || Armor >= 100) return false;
        Armor = Math.Min(100, Armor + amount);
        return true;
    }

    public bool GiveAmmo(int amount)
    {
        if (Dead || Ammo >= 200) return false;
        Ammo = Math.Min(200, Ammo + amount);
        return true;
    }

    public bool GiveKey(string key)
    {
        if (Dead || string.IsNullOrEmpty(key)) return false;
        return keys.Add(key);
    }

    public bool HasKey(string key) => string.IsNullOrEmpty(key) || keys.Contains(key);

    public void CountKill() => Kills++;

    /// <summary>Shows <paramref name="text"/> in the middle of the screen for a few seconds.</summary>
    public new void Say(string text, float seconds = 3f)
    {
        message = text;
        messageTimer = seconds;
    }

    private void Tick(float deltaTime)
    {
        shotTimer -= deltaTime;
        hurtTimer -= deltaTime;
        messageTimer -= deltaTime;
        if (messageTimer <= 0f) message = "";
        if (flashTimer > 0f)
        {
            flashTimer -= deltaTime;
            if (flashTimer <= 0f && flash.IsValid) flash.LightIntensity = 0f;
        }
    }

    private void Look(float deltaTime)
    {
        // The arrow keys and a stick turn at a steady speed; the mouse turns
        // by how far it moved this frame, so it needs no deltaTime.
        var mouse = Input.Vector("Look");
        yaw -= Input.Value("Turn") * TurnSpeed * deltaTime + mouse.X * MouseSensitivity;
        pitch = Math.Clamp(pitch + mouse.Y * MouseSensitivity, -MaxPitch, MaxPitch);
        Self.Rotation = new Vector3(0f, yaw, 0f);
        if (eyes.IsValid) eyes.Rotation = new Vector3(pitch, 0f, 0f);
    }

    private void Stride()
    {
        var move = Input.Vector("Move");
        var radians = yaw * MathF.PI / 180f;
        var forward = new Vector3(-MathF.Sin(radians), 0f, -MathF.Cos(radians));
        var right = new Vector3(MathF.Cos(radians), 0f, -MathF.Sin(radians));
        var velocity = (forward * move.Y + right * move.X) * WalkSpeed;
        Walk(velocity.X, velocity.Z);
    }

    private void Shoot()
    {
        shotTimer = ShotInterval;
        if (Ammo <= 0)
        {
            Self.PlaySound("raider.empty");
            Say("Out of ammo.", 1.5f);
            return;
        }
        Ammo--;
        Self.PlaySound("raider.shot");
        if (flash.IsValid)
        {
            flash.LightIntensity = 40f;
            flashTimer = FlashSeconds;
        }
        var origin = eyes.IsValid ? eyes.WorldPosition : Self.WorldPosition;
        var direction = eyes.IsValid ? eyes.Forward : Self.Forward;
        if (!World.Raycast(origin, direction, ShotRange, Self, out var hit)) return;
        var monster = hit.Object.Behavior<Monster>();
        if (monster is not null) monster.Hurt(ShotDamage + Random.Range(0, ShotDamage / 2), this);
    }

    private void Use()
    {
        var origin = eyes.IsValid ? eyes.WorldPosition : Self.WorldPosition;
        var direction = eyes.IsValid ? eyes.Forward : Self.Forward;
        if (!World.Raycast(origin, direction, UseRange, Self, out var hit)) return;
        if (hit.Object.Behavior<Door>() is { } door) door.Use(this);
        else if (hit.Object.Behavior<ExitSwitch>() is { } exit) exit.Use(this);
    }

    private void Publish()
    {
        // Screen keys are written out where they are used, so the HUD's bindings can be checked.
        // The HUD shows while raid.view has a value.
        var view = Dead ? "Dead" : "Playing";
        if (view != shownView && Screen.Text("raid.view", view)) shownView = view;
        var health = hurtTimer > 0f ? $"{Health} !" : $"{Health}";
        if (health != shownHealth && Screen.Text("raid.health", health)) shownHealth = health;
        var ammo = $"{Ammo}";
        if (ammo != shownAmmo && Screen.Text("raid.ammo", ammo)) shownAmmo = ammo;
        var held = keys.Count == 0 ? "-" : string.Join(" ", keys.Order(StringComparer.Ordinal));
        var line = Armor > 0 ? $"{held}   armor {Armor}" : held;
        if (line != shownKeys && Screen.Text("raid.keys", line)) shownKeys = line;
        if (message != shownMessage && Screen.Text("raid.message", message)) shownMessage = message;
    }
}
