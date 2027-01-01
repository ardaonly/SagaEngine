// SPDX-License-Identifier: MPL-2.0
/// @file PhysicsHighLevel.cs
/// @brief com.saga.physics high level: jump, launch, push, pull, spin, brake, explode, gravity, freeze and questions.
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
    [SagaBlock("push {~} with strength {strength}", Category = "Physics", Family = "push", Choice = "forward",
        Description = "Adds speed the way this object faces. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushForward(float strength) => PushAlong(Self.Forward, strength, "PushForward");

    /// <summary>Pushes the object away from the way it faces.</summary>
    [SagaBlock("push {~} with strength {strength}", Category = "Physics", Family = "push", Choice = "back",
        Description = "Adds speed away from the way this object faces. Needs a RigidBody.",
        Faster = "Bodies.SetVelocity")]
    public void PushBack(float strength) => PushAlong(Self.Forward * -1f, strength, "PushBack");

    /// <summary>Pushes the object to its own left.</summary>
    [SagaBlock("push {~} with strength {strength}", Category = "Physics", Family = "push", Choice = "left",
        Description = "Adds speed to this object's left. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushLeft(float strength) => PushAlong(RightOf(Self) * -1f, strength, "PushLeft");

    /// <summary>Pushes the object to its own right.</summary>
    [SagaBlock("push {~} with strength {strength}", Category = "Physics", Family = "push", Choice = "right",
        Description = "Adds speed to this object's right. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushRight(float strength) => PushAlong(RightOf(Self), strength, "PushRight");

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

    /// <summary>
    /// Takes <paramref name="percent"/> percent of the object's speed and spin
    /// away: 100 stops it, 10 each frame brakes it smoothly.
    /// </summary>
    [SagaBlock("slow down by {percent} percent", Category = "Physics",
        Description = "Takes that share of the speed and spin away. Needs a RigidBody.")]
    public void SlowDown(float percent)
    {
        if (!float.IsFinite(percent) || !(percent > 0f) || !OwnedHere(Self) || !HasBody("SlowDown")) return;
        var keep = 1f - Math.Min(percent, 100f) / 100f;
        Self.Velocity *= keep;
        Self.AngularVelocity *= keep;
    }

    /// <summary>
    /// Sets how strongly gravity pulls this object, in percent of the scene's
    /// gravity: 100 is normal, 50 falls slowly, 0 floats, 200 falls hard.
    /// </summary>
    [SagaBlock("fall with {percent} percent gravity", Category = "Physics",
        Description = "100 is normal, 50 falls slowly, 0 floats. Needs a RigidBody.",
        Faster = "Bodies.SetGravityScale")]
    public void SetGravity(float percent)
    {
        if (!float.IsFinite(percent) || percent < 0f || !OwnedHere(Self) || !HasBody("SetGravity")) return;
        Host?.TrySetBodySetting(Self.EntityHandle, BodySetting.GravityScale, percent / 100.0);
    }

    /// <summary>True when the object moves faster than <paramref name="speed"/> meters per second.</summary>
    [SagaBlock("if moving faster than {speed}", Category = "Physics",
        Description = "Runs the blocks inside while this object is faster than that, in meters per second.")]
    public bool IsFasterThan(float speed) => float.IsFinite(speed) && Self.Velocity.Length > speed;

    /// <summary>True when the object goes down through the air: not on the ground, and falling.</summary>
    [SagaBlock("if falling", Category = "Physics",
        Description = "Runs the blocks inside while this object falls through the air.")]
    public bool IsFalling() => Self.Velocity.Y < -0.5f && !IsOnGround();

    /// <summary>True when the object barely moves: under 5 centimeters a second.</summary>
    [SagaBlock("if standing still", Category = "Physics",
        Description = "Runs the blocks inside while this object does not move.")]
    public bool IsStill() => Self.Velocity.Length < 0.05f;

    /// <summary>True when the object is frozen with Freeze.</summary>
    [SagaBlock("if frozen", Category = "Physics",
        Description = "Runs the blocks inside while this object is frozen.")]
    public bool IsFrozen() =>
        Host is not null && Host.TryGetBodySetting(Self.EntityHandle, BodySetting.Frozen, out var frozen) &&
        frozen != 0.0;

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
    /// Pushes the object away from the object named <paramref name="target"/>,
    /// adding <paramref name="strength"/> meters per second of speed.
    /// </summary>
    [SagaBlock("push away from {target} with strength {strength}", Category = "Physics",
        Description = "Adds speed away from another object. Needs a RigidBody.", Faster = "Bodies.SetVelocity")]
    public void PushAwayFrom(string target, float strength) => PushTowards(target, -strength);

    /// <summary>
    /// Throws every body within <paramref name="radius"/> meters away from
    /// this object. Close bodies fly at <paramref name="strength"/> meters per
    /// second, bodies at the edge barely move; this object itself stays put.
    /// </summary>
    [SagaBlock("explode here with radius {radius} and strength {strength}", Category = "Physics",
        Description = "Throws the bodies around this object away from it, harder the closer they are.",
        Faster = "Bodies.FindNear and Bodies.AddImpulse")]
    public void Explode(float radius, float strength) => Blast(radius, strength, outward: true);

    /// <summary>
    /// Pulls every body within <paramref name="radius"/> meters toward this
    /// object, the opposite of explode: close bodies at <paramref name="strength"/>
    /// meters per second, bodies at the edge barely.
    /// </summary>
    [SagaBlock("pull bodies within {radius} meters toward me with strength {strength}", Category = "Physics",
        Description = "Draws the bodies around this object toward it, like a magnet.",
        Faster = "Bodies.FindNear and Bodies.AddImpulse")]
    public void Pull(float radius, float strength) => Blast(radius, strength, outward: false);

    private void Blast(float radius, float strength, bool outward)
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
            // A little lift keeps bodies on the ground from only sliding; a pull draws them straight in.
            speeds[index] += outward
                ? (direction + Vector3.Up * 0.3f).Normalized * (strength * falloff)
                : direction * (-strength * falloff);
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

    private void PushAlong(Vector3 direction, float strength, string command)
    {
        if (!float.IsFinite(strength) || strength == 0f || !OwnedHere(Self) || !HasBody(command)) return;
        Self.Velocity += direction * strength;
    }

    /// <summary>The object's own right, level with the ground: the way it faces turned a quarter.</summary>
    private static Vector3 RightOf(GameObject body)
    {
        var right = Vector3.Cross(body.Forward, Vector3.Up);
        return right.Length < 1e-4f ? Vector3.Right : right.Normalized;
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
