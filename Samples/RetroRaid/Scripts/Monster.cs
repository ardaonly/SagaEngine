// SPDX-License-Identifier: MIT

using SagaEngine.Scripting;

namespace RetroRaid;

/// <summary>
/// A monster that waits until it sees the raider, then walks after it and
/// attacks: up close with a bite, or from afar with a shot when its
/// <see cref="AttackRange"/> is long. Each object picks its own settings, so
/// one script makes every kind of monster, and a new episode makes new ones
/// by changing numbers and colors, not code.
/// </summary>
public sealed class Monster : SagaBehavior
{
    [SagaSetting(Min = 1, Max = 1000)]
    public int Health = 30;

    [SagaSetting("m/s", Min = 0, Max = 12)]
    public float Speed = 3.5f;

    /// <summary>How far away the monster notices the raider, when nothing is in between.</summary>
    [SagaSetting("m", Min = 1, Max = 80)]
    public float SightRange = 22f;

    /// <summary>How close it must be to attack. Above 3 m the attack is a shot.</summary>
    [SagaSetting("m", Min = 1, Max = 60)]
    public float AttackRange = 1.8f;

    [SagaSetting(Min = 0, Max = 200)]
    public int Damage = 8;

    [SagaSetting("s", Min = 0.1, Max = 10)]
    public float AttackInterval = 1.1f;

    /// <summary>The chance that a shot from afar hits.</summary>
    [SagaSetting(Min = 0, Max = 1)]
    public float Aim = 0.55f;

    /// <summary>The sound events this monster uses, as "&lt;prefix&gt;.wake" and so on.</summary>
    [SagaSetting]
    public string Voice = "monster";

    private const float EyeHeight = 0.6f;
    private const float PainSeconds = 0.18f;

    private GameObject raider = null!;
    private Color color;
    private bool awake;
    private bool dead;
    private float attackTimer;
    private float painTimer;
    private float sightTimer;
    private float deathTimer;

    public bool Dead => dead;

    public override void OnStart()
    {
        raider = World.Find("raider");
        color = Self.Color;
        attackTimer = AttackInterval;
    }

    /// <summary>A hit from the raider: it wakes up, flashes and may die.</summary>
    public void Hurt(int amount, Raider by)
    {
        if (dead) return;
        Health -= amount;
        awake = true;
        painTimer = PainSeconds;
        Self.Color = new Color(1f, 0.25f, 0.2f, 1f);
        if (Health > 0)
        {
            Self.PlaySound(Voice + ".pain");
            return;
        }
        dead = true;
        by.CountKill();
        Self.PlaySound(Voice + ".die");
    }

    public override void OnUpdate(float deltaTime)
    {
        if (dead)
        {
            Collapse(deltaTime);
            return;
        }
        if (painTimer > 0f)
        {
            painTimer -= deltaTime;
            if (painTimer <= 0f) Self.Color = color;
        }
        var target = raider.Behavior<Raider>();
        if (target is null || target.Dead)
        {
            Walk(0f, 0f);
            return;
        }
        var distance = Self.DistanceTo(raider);
        if (!awake)
        {
            // Looking costs a ray, so a sleeping monster looks a few times a second.
            sightTimer -= deltaTime;
            if (sightTimer <= 0f)
            {
                sightTimer = 0.25f;
                if (distance <= SightRange && CanSee())
                {
                    awake = true;
                    Self.PlaySound(Voice + ".wake");
                }
            }
            Walk(0f, 0f);
            return;
        }
        var here = Self.WorldPosition;
        var there = raider.WorldPosition;
        Self.LookAt(new Vector3(there.X, here.Y, there.Z));
        attackTimer -= deltaTime;
        if (distance > AttackRange)
            Chase(raider, distance);
        else
            Walk(0f, 0f);
        if (distance <= AttackRange && attackTimer <= 0f && CanSee())
        {
            attackTimer = AttackInterval;
            Attack(target);
        }
    }

    private void Chase(GameObject goal, float distance)
    {
        var offset = goal.WorldPosition - Self.WorldPosition;
        var flat = new Vector3(offset.X, 0f, offset.Z);
        var length = flat.Length;
        if (length < 0.01f) return;
        var step = flat / length * Speed;
        Walk(step.X, step.Z);
    }

    private void Attack(Raider target)
    {
        var ranged = AttackRange > 3f;
        Self.PlaySound(Voice + (ranged ? ".shot" : ".bite"));
        if (!ranged || Random.Chance(Aim)) target.Hurt(Damage);
    }

    /// <summary>Whether the first thing between this monster's eyes and the raider is the raider.</summary>
    private bool CanSee()
    {
        var eye = Self.WorldPosition + new Vector3(0f, EyeHeight, 0f);
        var offset = raider.WorldPosition - eye;
        var length = offset.Length;
        if (length < 0.01f) return true;
        return World.Raycast(eye, offset / length, length + 1f, Self, out var hit) && hit.Object.Is(raider);
    }

    /// <summary>A dead monster sinks into a flat heap and stops blocking the way.</summary>
    private void Collapse(float deltaTime)
    {
        deathTimer += deltaTime;
        var scale = Self.Scale;
        Self.Scale = scale with { Y = MathF.Max(0.15f, scale.Y - deltaTime * 4f) };
        if (deathTimer > 0.4f) Self.Active = false;
    }
}
