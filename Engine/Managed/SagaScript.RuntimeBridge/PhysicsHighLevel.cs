// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsHighLevel.cs
/// @brief com.saga.physics high level: jump, launch, push, spin, stop, explode, ground, speed, gravity, freeze.
///
/// Each call reads like a sentence and does one whole thing: "jump 2 meters"
/// works out the speed, checks the ground and works for a RigidBody and for a
/// walking character alike. That costs a few engine calls per use, which is
/// nothing for one object. For hundreds of objects a frame, the low level
/// (ScriptBodies, reached as Bodies) does the same work in one call.
///
/// Changes happen only where the object is run for real: offline always, in a
/// multiplayer game on the machine that owns the object, so a push is never
/// applied twice. Questions such as "on the ground?" work everywhere.

namespace SagaEngine.Scripting;

/// <summary>
/// Physics in plain words, reached from a behavior as <c>Physics</c>. Part of
/// the com.saga.physics package; the object needs a RigidBody and a Collider,
/// except for jumping and the ground check, which also work for an object
/// that walks with Walk or WalkWithInput.
/// </summary>
public sealed class ScriptPhysics
{
    /// <summary>Gravity of the scene, in meters per second squared, before a body's own scale.</summary>
    public const float SceneGravity = 9.81f;

    private readonly SagaScript script;
    private float walkGravity = -1f;
    private long[] overlap = new long[32];
    private Vector3[] velocities = new Vector3[32];
    private bool warnedNoBody;

    internal ScriptPhysics(SagaScript script)
    {
        this.script = script;
    }

    private GameObject Self => script.Context.Self;

    private NativeScriptHost? Host => Self.Host;

    /// <summary>
    /// Jumps <paramref name="meters"/> high when the object stands on the
    /// ground; in the air it does nothing, so pressing jump twice does not fly.
    /// </summary>
    [SagaBlock("jump {meters} meters high", Category = "Physics",
        Description = "Jumps that high when standing on the ground. Works for a RigidBody and for a walking character.",
        Faster = "Bodies.SetVelocity")]
    public void Jump(float meters)
    {
        if (!(meters > 0f) || !float.IsFinite(meters) || !OwnedHere(Self)) return;
        var host = Host;
        if (host is not null && host.TryGetBodySetting(Self.EntityHandle, BodySetting.GravityScale, out var scale))
        {
            if (!IsOnGround()) return;
            var gravity = SceneGravity * (float)Math.Abs(scale);
            if (!(gravity > 0f)) return;
            var velocity = Self.Velocity;
            Self.Velocity = velocity with { Y = MathF.Sqrt(2f * gravity * meters) };
            return;
        }
        // A walking character: the next Walk call carries it up.
        script.JumpWalk(meters);
    }

    /// <summary>
    /// Throws the object straight up at <paramref name="strength"/> meters per
    /// second, on the ground or in the air, whatever it weighs.
    /// </summary>
    [SagaBlock("launch up with strength {strength}", Category = "Physics",
        Description = "Throws this object upward, even in the air. Needs a RigidBody.",
        Faster = "Bodies.SetVelocity")]
    public void Launch(float strength)
    {
        if (!float.IsFinite(strength) || strength == 0f || !OwnedHere(Self) || !HasBody("Launch")) return;
        var velocity = Self.Velocity;
        Self.Velocity = velocity with { Y = velocity.Y + strength };
    }

    /// <summary>
    /// Pushes the object the way it faces, adding <paramref name="strength"/>
    /// meters per second of speed.
    /// </summary>
    [SagaBlock("push forward with strength {strength}", Category = "Physics",
        Description = "Adds speed the way this object faces. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushForward(float strength)
    {
        if (!float.IsFinite(strength) || strength == 0f || !OwnedHere(Self) || !HasBody("PushForward")) return;
        Self.Velocity += Self.Forward * strength;
    }

    /// <summary>
    /// Sets the object turning around its up axis at <paramref name="degreesPerSecond"/>;
    /// a negative value spins the other way and 0 stops the turn.
    /// </summary>
    [SagaBlock("spin at {degreesPerSecond} degrees a second", Category = "Physics",
        Description = "Sets this object turning around its up axis. Needs a RigidBody.",
        Faster = "Bodies.SetAngularVelocity")]
    public void Spin(float degreesPerSecond)
    {
        if (!float.IsFinite(degreesPerSecond) || !OwnedHere(Self) || !HasBody("Spin")) return;
        Self.AngularVelocity = Self.AngularVelocity with { Y = degreesPerSecond };
    }

    /// <summary>Stops the object moving and turning; gravity still pulls it afterwards.</summary>
    [SagaBlock("stop moving", Category = "Physics",
        Description = "Takes away all speed and spin. Unlike freeze, it can fall again at once.")]
    public void Stop()
    {
        if (!OwnedHere(Self) || !HasBody("Stop")) return;
        Self.Velocity = Vector3.Zero;
        Self.AngularVelocity = Vector3.Zero;
    }

    /// <summary>True when the object moves faster than <paramref name="speed"/> meters per second.</summary>
    [SagaBlock("if moving faster than {speed}", Category = "Physics",
        Description = "Runs the blocks inside while this object is faster than that, in meters per second.")]
    public bool IsFasterThan(float speed) => float.IsFinite(speed) && Self.Velocity.Length > speed;

    /// <summary>
    /// Pushes the object toward the object named <paramref name="target"/>,
    /// adding <paramref name="strength"/> meters per second of speed whatever
    /// the object weighs.
    /// </summary>
    [SagaBlock("push toward {target} with strength {strength}", Category = "Physics",
        Description = "Adds speed toward another object. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushTowards(string target, float strength)
    {
        if (!float.IsFinite(strength) || strength == 0f || !OwnedHere(Self) || !HasBody("PushTowards")) return;
        var other = script.Context.World.Find(target);
        if (!other.IsValid || other.Is(Self)) return;
        var direction = other.WorldPosition - Self.WorldPosition;
        if (direction.Length < 1e-4f) return;
        Self.Velocity += direction.Normalized * strength;
    }

    /// <summary>
    /// Throws every body within <paramref name="radius"/> meters away from
    /// this object. Close bodies fly at <paramref name="strength"/> meters per
    /// second, bodies at the edge barely move; this object itself stays put.
    /// </summary>
    [SagaBlock("explode here with radius {radius} and strength {strength}", Category = "Physics",
        Description = "Throws the bodies around this object away from it, harder the closer they are.",
        Faster = "Bodies.FindNear and Bodies.AddImpulse")]
    public void Explode(float radius, float strength)
    {
        var host = Host;
        if (host is null || !(radius > 0f) || !float.IsFinite(radius) || !float.IsFinite(strength) || strength == 0f)
            return;
        var centre = Self.WorldPosition;
        var total = host.OverlapSphere(centre, radius, PhysicsLayers.All, Self.EntityHandle, overlap);
        if (total > overlap.Length)
        {
            overlap = new long[Math.Max(total, overlap.Length * 2)];
            total = host.OverlapSphere(centre, radius, PhysicsLayers.All, Self.EntityHandle, overlap);
        }
        if (total <= 0) return;
        var count = Math.Min(total, overlap.Length);
        // Only bodies this machine runs are pushed; the owner's machine pushes the rest.
        var kept = 0;
        for (var index = 0; index < count; ++index)
            if (OwnedHere(overlap[index])) overlap[kept++] = overlap[index];
        if (kept == 0) return;
        if (velocities.Length < kept) velocities = new Vector3[Math.Max(kept, velocities.Length * 2)];
        var bodies = overlap.AsSpan(0, kept);
        var speeds = velocities.AsSpan(0, kept);
        if (host.PhysicsRead(bodies, angular: false, speeds) < 0) return;
        for (var index = 0; index < kept; ++index)
        {
            host.TryGetWorldPosition(bodies[index], out var position);
            var away = position - centre;
            var distance = away.Length;
            var direction = distance > 1e-4f ? away / distance : Vector3.Up;
            var falloff = Math.Clamp(1f - distance / radius, 0f, 1f);
            // A little lift keeps bodies on the ground from only sliding.
            speeds[index] += (direction + Vector3.Up * 0.3f).Normalized * (strength * falloff);
        }
        host.PhysicsApply(bodies, PhysicsBatchKind.SetVelocity, speeds, uniform: false);
    }

    /// <summary>
    /// True when the object stands on something: for a RigidBody, a surface
    /// right under it; for a walking character, where its last walk ended.
    /// </summary>
    [SagaBlock("if on the ground", Category = "Physics",
        Description = "Runs the blocks inside when this object stands on something.")]
    public bool IsOnGround()
    {
        var host = Host;
        if (host is not null && host.TryGetBodySetting(Self.EntityHandle, BodySetting.Grounded, out var grounded))
            return grounded != 0.0;
        return script.WalkGrounded;
    }

    /// <summary>Turns gravity on or off for this object; off, it floats where it is pushed.</summary>
    [SagaBlock("use gravity {on}", Category = "Physics",
        Description = "Off, the object floats; on, it falls again.")]
    public void UseGravity(bool on)
    {
        if (!OwnedHere(Self)) return;
        var host = Host;
        if (host is not null && host.TryGetBodySetting(Self.EntityHandle, BodySetting.GravityScale, out var scale))
        {
            if (on == (scale != 0.0)) return;
            host.TrySetBodySetting(Self.EntityHandle, BodySetting.GravityScale, on ? 1.0 : 0.0);
            return;
        }
        // A walking character keeps the gravity it had before it was turned off.
        if (!on && script.WalkGravity != 0f)
        {
            walkGravity = script.WalkGravity;
            script.WalkGravity = 0f;
        }
        else if (on && script.WalkGravity == 0f)
        {
            script.WalkGravity = walkGravity > 0f ? walkGravity : 20f;
        }
    }

    /// <summary>Stops the object where it is: nothing pushes it and it does not fall, until Unfreeze.</summary>
    [SagaBlock("{~} me", Category = "Physics", Family = "freeze", Choice = "freeze",
        Description = "Holds this object still until unfreeze.")]
    public void Freeze()
    {
        if (OwnedHere(Self) && HasBody("Freeze")) Host?.TrySetBodySetting(Self.EntityHandle, BodySetting.Frozen, 1.0);
    }

    /// <summary>Lets a frozen object move and fall again.</summary>
    [SagaBlock("{~} me", Category = "Physics", Family = "freeze", Choice = "unfreeze",
        Description = "Lets a frozen object move and fall again.")]
    public void Unfreeze()
    {
        if (OwnedHere(Self) && HasBody("Unfreeze")) Host?.TrySetBodySetting(Self.EntityHandle, BodySetting.Frozen, 0.0);
    }

    /// <summary>
    /// True when the object has a RigidBody. Without one, physics has nothing
    /// to move, so say so once in the console rather than doing nothing silently.
    /// </summary>
    private bool HasBody(string command)
    {
        var host = Host;
        if (host is not null && host.TryGetBodySetting(Self.EntityHandle, BodySetting.GravityScale, out _))
            return true;
        if (!warnedNoBody)
        {
            warnedNoBody = true;
            script.Context.Log.Warn($"Physics.{command} needs a RigidBody and a Collider on this object. " +
                "Add them in Properties, or the command does nothing.");
        }
        return false;
    }

    /// <summary>Whether this machine runs the object, so a change to it is not made twice.</summary>
    internal static bool OwnedHere(GameObject body) => OwnedHere(body.EntityHandle);

    internal static bool OwnedHere(long entity)
    {
        var hub = NetHub.Instance;
        return hub.Role == NetRole.Offline || hub.OwnerOf(entity) == hub.LocalPlayerId;
    }
}
