// SPDX-License-Identifier: MPL-2.0
using SagaEngine.Scripting;

namespace Game;

public sealed class PlayerScript : SagaScript
{
    public override void OnCreate()
    {
        Record("OnCreate");
    }

    public override void OnStart()
    {
        Record("OnStart");
    }

    public override void OnUpdate(float deltaTime)
    {
        Record("OnUpdate:" + deltaTime.ToString("R", System.Globalization.CultureInfo.InvariantCulture));
    }

    public override void OnDestroy()
    {
        Record("OnDestroy");
    }

    private static void Record(string line)
    {
        var path = Environment.GetEnvironmentVariable("SAGA_CSHARP_HOST_TEST_LOG");
        if (!string.IsNullOrWhiteSpace(path))
        {
            File.AppendAllText(path, line + Environment.NewLine);
        }
    }
}

public sealed class ThrowingScript : SagaScript
{
    public override void OnStart()
    {
        throw new InvalidOperationException("script boom");
    }
}

public sealed class NotASagaScript
{
}

public sealed class ContextProbeScript : SagaScript
{
    public override void OnCreate()
    {
        Context.Log.Info("Context:OnCreate:" + (Context is not null));
    }

    public override void OnStart()
    {
        Context.Log.Info("Context:OnStart:" + (Context is not null));
    }

    public override void OnUpdate(float deltaTime)
    {
        Context.Log.Info("Context:OnUpdate:" + (Context is not null) + ":" + Format(deltaTime));
    }

    public override void OnDestroy()
    {
        Context.Log.Info("Context:OnDestroy:" + (Context is not null));
    }

    private static string Format(float value)
    {
        return value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
    }
}

public sealed class ContextLogScript : SagaScript
{
    public override void OnStart()
    {
        Context.Log.Info("ContextLog:OnStart");
    }
}

public sealed class RetainedContextScript : SagaScript
{
    private static ScriptContext? retained;

    public override void OnCreate()
    {
        retained = Context;
    }

    public static void LogThroughRetainedContext()
    {
        retained?.Log.Info("RetainedContext:UnexpectedLog");
    }
}

public sealed class RetainedContextProbeScript : SagaScript
{
    public override void OnStart()
    {
        Context.Log.Info("RetainedContext:ProbeStarted");
        RetainedContextScript.LogThroughRetainedContext();
    }
}

public sealed class WorldMutationScript : SagaScript
{
    private GameObject? entity;

    public override void OnStart()
    {
        if (!Context.World.TryCreateEntity("spawned", out var created))
        {
            Context.Log.Error("WorldMutation:CreateFailed");
            return;
        }

        entity = created;
        if (!entity.TrySetPosition(1.0F, 2.0F, 3.0F))
        {
            Context.Log.Error("WorldMutation:SetFailed");
            return;
        }

        if (entity.TryGetPosition(out var position))
        {
            Context.Log.Info("WorldMutation:Start:" + Format(position.X));
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (entity is null || !entity.TryGetPosition(out var position))
        {
            Context.Log.Error("WorldMutation:UpdateReadFailed");
            return;
        }

        entity.TrySetPosition(position.X + deltaTime, position.Y, position.Z);
        Context.Log.Info("WorldMutation:Update:" + Format(deltaTime));
    }

    private static string Format(float value)
    {
        return value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
    }
}

public sealed class SelfMutationScript : SagaScript
{
    public override void OnStart()
    {
        if (Context.Self.TrySetPosition(4.0F, 5.0F, 6.0F) &&
            Context.Self.TryGetPosition(out var position))
        {
            Context.Log.Info("SelfMutation:Start:" + Format(position.X));
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!Context.Self.TryGetPosition(out var position))
        {
            Context.Log.Error("SelfMutation:ReadFailed");
            return;
        }

        Context.Self.TrySetPosition(position.X + deltaTime, position.Y, position.Z);
        Context.Log.Info("SelfMutation:Update:" + Format(deltaTime));
    }

    private static string Format(float value)
    {
        return value.ToString("R", System.Globalization.CultureInfo.InvariantCulture);
    }
}

public sealed class MissingCapabilityScript : SagaScript
{
    public override void OnStart()
    {
        var created = Context.World.TryCreateEntity("denied", out _);
        Context.Log.Info("MissingCapability:CreateEntity:" + created);
    }
}

public sealed class InvalidSelfScript : SagaScript
{
    public override void OnStart()
    {
        var updated = Context.Self.TrySetPosition(1.0F, 2.0F, 3.0F);
        Context.Log.Info("InvalidSelf:SetPosition:" + updated);
    }
}

public sealed class UiNamedActionScript : SagaScript
{
    public bool PublishHud(UiNamedActionContext action) =>
        Screen.Text("hud.caption", action.Text) &&
        Context.Screen.Flag("hud.ready", true) &&
        Screen.Number("hud.score", 42) &&
        Screen.Number("hud.time", 1.5) &&
        Screen.Bar("hud.energy", 0.25) &&
        !Screen.Bar("hud.energy", -0.1) && !Screen.Bar("hud.energy", 1.1) &&
        !Screen.Bar("hud.energy", double.NaN) &&
        !Screen.Number("hud.time", double.PositiveInfinity) &&
        !Screen.Text("hud.caption", "bad\0value") &&
        !Screen.Text("hud.caption\0other", "bad");

    public void RecordUiAction(UiNamedActionContext action)
    {
        Context.Log.Info(
            "UiAction:" +
            action.ActionId + ":" +
            action.ScreenId + ":" +
            action.ElementId + ":" +
            action.EventType + ":" +
            action.Text);
    }

    public bool BoolUiAction(UiNamedActionContext action)
    {
        Context.Log.Info("UiBool:" + action.ActionId + ":" + action.Text);
        return true;
    }

    public bool RejectUiAction(UiNamedActionContext action)
    {
        Context.Log.Info("UiReject:" + action.ActionId);
        return false;
    }

    public void ThrowUiAction(UiNamedActionContext action)
    {
        throw new InvalidOperationException("ui action boom: " + action.ActionId);
    }

    public void InvalidUiAction()
    {
    }
}

/// <summary>
/// Measures managed allocations of the per-frame script API. A typical frame
/// must allocate nothing, or the garbage collector pauses the game.
/// </summary>
public sealed class AllocationProbeScript : SagaScript
{
    private const int Iterations = 1000;

    public override void OnUpdate(float deltaTime)
    {
        Exercise();
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var iteration = 0; iteration < Iterations; ++iteration)
        {
            Exercise();
        }

        var allocated = GC.GetAllocatedBytesForCurrentThread() - before;
        Context.Log.Info("Allocated:" + allocated.ToString(System.Globalization.CultureInfo.InvariantCulture));
        Breakdown();
    }

    private void Measure(string name, Action action)
    {
        action();
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var i = 0; i < 100; ++i) action();
        Context.Log.Info("Breakdown:" + name + "=" + (GC.GetAllocatedBytesForCurrentThread() - before));
    }

    private void Breakdown()
    {
        Measure("self", () => { _ = Context.Self; });
        Measure("getpos", () => { _ = Context.Self.TryGetPosition(out _); });
        Measure("setpos", () => { Context.Self.TrySetPosition(0, 0, 0); });
        Measure("setint", () => Context.State.TrySetInt32("probe.counter.value", 1));
        Measure("getint", () => Context.State.TryGetInt32("probe.counter.value", out _));
        Measure("addint", () => Context.State.TryAddInt32("probe.counter.value", 1, out _));
        Measure("setbool", () => Context.State.TrySetBool("probe.flag.enabled", true));
        Measure("getbool", () => Context.State.TryGetBool("probe.flag.enabled", out _));
        Measure("setdbl", () => Context.State.TrySetDouble("probe.speed.current", 2.5));
        Measure("getdbl", () => Context.State.TryGetDouble("probe.speed.current", out _));
        Measure("pressed", () => Context.Input.IsPressed("probe.action.jump"));
        Measure("value", () => Context.Input.TryGetValue("probe.axis.horizontal", out _));
        Measure("config", () => Context.Configuration.TryGetInt32("speed", out _));
        Measure("highlevel", ExerciseHighLevel);
    }

    private void Exercise()
    {
        var self = Context.Self;
        if (self.TryGetPosition(out var position)) self.TrySetPosition(position.X + 1.0F, position.Y, position.Z);
        Context.State.TrySetInt32("probe.counter.value", 1);
        Context.State.TryGetInt32("probe.counter.value", out _);
        Context.State.TryAddInt32("probe.counter.value", 1, out _);
        Context.State.TrySetBool("probe.flag.enabled", true);
        Context.State.TryGetBool("probe.flag.enabled", out _);
        Context.State.TrySetDouble("probe.speed.current", 2.5);
        Context.State.TryGetDouble("probe.speed.current", out _);
        Context.Input.IsPressed("probe.action.jump");
        Context.Input.TryGetValue("probe.axis.horizontal", out _);
        Context.Configuration.TryGetInt32("speed", out _);
        ExerciseHighLevel();
    }

    private void ExerciseHighLevel()
    {
        Self.Position += Vector3.Up * 0.5f;
        Self.Move(0.1f, 0, 0);
        Self.Rotate(0, 1, 0);
        _ = Self.Rotation;
        Self.Scale = Self.Scale;
        Self.Color = Color.Lerp(Self.Color, Color.Gold, 0.5f);
        Self.Visible = !Self.Visible;
        _ = Time.Elapsed + Time.Delta;
        _ = Random.Range(0, 10) + Random.Range(0f, 1f);
        _ = Input.Value("probe.axis.horizontal");
        _ = World.Find("missing-entity");
    }
}

/// <summary>Reads and writes its own position every frame, the most common behavior shape.</summary>
public sealed class MoverBenchmarkScript : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        var self = Context.Self;
        if (self.TryGetPosition(out var position)) self.TrySetPosition(position.X + deltaTime, position.Y, position.Z);
    }
}

/// <summary>Does nothing, so its benchmark measures only the cost of dispatching an update.</summary>
public sealed class EmptyBenchmarkScript : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
    }
}

/// <summary>The same move as MoverBenchmarkScript, written with the high-level API.</summary>
public sealed class HighLevelMoverBenchmarkScript : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Self.Position += Vector3.Right * deltaTime;
    }
}

/// <summary>Marks the objects a system moves; it has no update of its own.</summary>
public sealed class QueryTargetBehavior : SagaBehavior
{
}

/// <summary>Moves every QueryTargetBehavior object up one unit per second in one pass.</summary>
public sealed class QueryMoverSystem : SagaSystem
{
    public override void OnUpdate(float deltaTime)
    {
        var targets = World.Query<QueryTargetBehavior>();
        var positions = targets.Positions();
        for (var index = 0; index < positions.Length; ++index)
            positions[index] += Vector3.Up * deltaTime;
        targets.SetPositions(positions);
        Log.Info("query:" + targets.Count);
    }
}

/// <summary>The benchmark move for every QueryTargetBehavior object, as one system.</summary>
public sealed class QueryMoverBenchmarkSystem : SagaSystem
{
    public override void OnUpdate(float deltaTime)
    {
        var targets = World.Query<QueryTargetBehavior>();
        var positions = targets.Positions();
        var step = Vector3.Right * deltaTime;
        for (var index = 0; index < positions.Length; ++index)
            positions[index] += step;
        targets.SetPositions(positions);
    }
}

/// <summary>Logs the average cost of each common API call, measured inside managed code.</summary>
public sealed class CallCostProbeScript : SagaScript
{
    private const int Iterations = 20000;

    public override void OnUpdate(float deltaTime)
    {
        var self = Context.Self;
        Report("Self.Position get", () => _ = self.Position);
        Report("Self.Position set", () => self.Position = default);
        Report("Self.TryGetPosition", () => self.TryGetPosition(out _));
        Report("State.TrySetInt32", () => Context.State.TrySetInt32("probe.counter.value", 1));
        Report("State.TryGetInt32", () => Context.State.TryGetInt32("probe.counter.value", out _));
        Report("Input.IsPressed", () => Context.Input.IsPressed("probe.action.jump"));
        Report("Configuration.TryGetInt32", () => Context.Configuration.TryGetInt32("speed", out _));
    }

    private void Report(string name, Action action)
    {
        // Run long enough for tiered JIT to replace the first quick code with
        // optimized code, so the number is the steady-state cost of a running game.
        var warmup = System.Diagnostics.Stopwatch.StartNew();
        while (warmup.ElapsedMilliseconds < 400) action();
        // Best of several rounds, for the same reason as the native benchmark.
        var nanoseconds = double.MaxValue;
        for (var round = 0; round < 5; ++round)
        {
            var stopwatch = System.Diagnostics.Stopwatch.StartNew();
            for (var i = 0; i < Iterations; ++i) action();
            nanoseconds = Math.Min(nanoseconds, stopwatch.Elapsed.TotalMilliseconds * 1.0e6 / Iterations);
        }
        Context.Log.Info("Cost:" + name + "=" +
            nanoseconds.ToString("F1", System.Globalization.CultureInfo.InvariantCulture));
    }
}

/// <summary>Uses the high-level API the way a creator would.</summary>
public sealed class HighLevelApiScript : SagaBehavior
{
    public override void OnUpdate(float dt)
    {
        Self.Position += Vector3.Up * 2;
        Self.Move(1, 0, 0);
        Self.Rotate(0, 45, 0);
        Self.Scale = new Vector3(2, 3, 4);
        Self.Color = Color.Gold;
        Self.Visible = Time.Frame < 2;

        var extra = World.Spawn("extra");
        extra.Position = new Vector3(5, 0, 0);
        extra.Destroy();

        var rotation = Self.Rotation;
        Log.Info(string.Create(System.Globalization.CultureInfo.InvariantCulture,
            $"frame:{Time.Frame} elapsed:{Time.Elapsed:F3} yaw:{rotation.Y:F1} random:{Random.Range(0, 1000000)}"));
    }
}

// ─── One small game, two depths ─────────────────────────────────────────────
// Coins rise in waves; a coin that reaches one meter is collected and starts
// again from the ground. The high-level version is one behavior per coin and
// reads like the game; the low-level version is one system that moves every
// coin in a single pass. Both give the same positions, bit for bit.

/// <summary>High level: each coin moves itself.</summary>
public sealed class RisingCoin : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        var position = Self.Position;
        position += Vector3.Up * (MathF.Cos(Time.Elapsed * 2f) + 1f) * deltaTime;
        if (position.Y > 1f)
        {
            position = new Vector3(position.X, 0, position.Z);
            Log.Info("collected");
        }
        Self.Position = position;
    }
}

/// <summary>Low level: marks a coin; the system below moves it.</summary>
public sealed class CoinMarker : SagaBehavior
{
}

/// <summary>Low level: every coin in one query, one read and one write a frame.</summary>
public sealed class RisingCoinSystem : SagaSystem
{
    public override void OnUpdate(float deltaTime)
    {
        var coins = World.Query<CoinMarker>();
        var positions = coins.Positions();
        var rise = (MathF.Cos(Time.Elapsed * 2f) + 1f) * deltaTime;
        var collected = 0;
        for (var index = 0; index < positions.Length; ++index)
        {
            var position = positions[index];
            position = new Vector3(position.X, position.Y + rise, position.Z);
            if (position.Y > 1f)
            {
                position = new Vector3(position.X, 0, position.Z);
                ++collected;
            }
            positions[index] = position;
        }
        coins.SetPositions(positions);
        if (collected > 0) Log.Info("collected:" + collected.ToString(System.Globalization.CultureInfo.InvariantCulture));
    }
}

// ─── Physics and lights ─────────────────────────────────────────────────────

/// <summary>Drives its own body, looks ahead with a ray and dims a lamp.</summary>
public sealed class PhysicsAndLightScript : SagaBehavior
{
    public override void OnUpdate(float deltaTime)
    {
        Self.Velocity = new Vector3(1, 2, 3);
        Self.AngularVelocity = new Vector3(0, 180, 0);
        Self.AddForce(0, 10, 0);
        Self.AddImpulse(new Vector3(0, 0, 4));
        Self.AddTorque(new Vector3(1, 0, 0));

        var lamp = World.Find("lamp");
        lamp.LightColor = new Color(1f, 0.5f, 0.25f, 1f);
        lamp.LightIntensity = 3f;
        lamp.LightRange = 12f;
        lamp.SpotAngle = 60f;

        var spin = Self.AngularVelocity;
        var ahead = Self.Raycast(new Vector3(1, 0, 0), 50f, out var hit);
        var missed = !World.Raycast(Vector3.Zero, Vector3.Up, 50f, out _);
        Log.Info(string.Create(System.Globalization.CultureInfo.InvariantCulture,
            $"velocity:{Self.Velocity.Y:F1} spin:{spin.Y:F0} ahead:{ahead} wall:{(ahead ? hit.Object.Position.X : -1f):F0} " +
            $"distance:{hit.Distance:F1} normal:{hit.Normal.X:F0} missed:{missed} " +
            $"range:{lamp.LightRange:F0} angle:{lamp.SpotAngle:F0} intensity:{lamp.LightIntensity:F0}"));
    }
}

public sealed class ReplayProbe : SagaBehavior
{
    private int frame;

    public override void OnStart()
    {
        if (!Replay.StartRecording()) throw new InvalidOperationException("Cannot start the take");
    }

    public override void OnUpdate(float deltaTime)
    {
        switch (++frame)
        {
        case 1:
            Self.Position = new Vector3(8, 0, 0);
            Self.Scale = new Vector3(3, 1, 1);
            Self.Rotation = new Vector3(0, 90, 0);
            break;
        case 2:
            if (!Replay.StopRecording() || Replay.Play("Runner") || !Replay.Play("Ghost"))
                throw new InvalidOperationException("Invalid target handling");
            break;
        case 3:
            if (!Replay.Pause() || !Replay.Seek(0.25f) || Replay.Seek(2) || !Replay.IsPaused)
                throw new InvalidOperationException("Invalid seek");
            break;
        case 4:
            if (!Replay.Resume()) throw new InvalidOperationException("Cannot resume");
            break;
        case 6:
            if (!Replay.AtEnd()) throw new InvalidOperationException("Expected last pose");
            Replay.Clear();
            if (Replay.HasRecording || Replay.Play("Ghost")) throw new InvalidOperationException("Stale take");
            break;
        }
    }
}

/// <summary>Plays both sides of a scene inside another, whichever it finds itself on.</summary>
public sealed class SubsceneProbeScript : SagaScript
{
    private string Side => Subscene.IsInside() ? "inside" : "outside";

    public override void OnStart()
    {
        if (Subscene.IsInside())
        {
            Log.Info($"inside difficulty:{Shared.Get("difficulty")} score:{Shared.Get("score")}");
            Log.Info("inside opened:" + Subscene.Open("deeper", "Level3"));
            return;
        }
        Shared.Set("score", 5);
        Log.Info("outside opened:" + Subscene.Open("arcade", "Level2"));
        Subscene.SetValue("arcade", "difficulty", 3);
        Subscene.Send("arcade", "coin");
        Subscene.SetSpeed("arcade", 0.5f);
        Subscene.Pause("arcade");
        Subscene.Resume("arcade");
    }

    public override void OnUpdate(float deltaTime)
    {
        Log.Info($"{Side} finds itself:{ReferenceEquals(Self.Behavior<SubsceneProbeScript>(), this)}");
        if (Received("coin"))
        {
            Log.Info(Side + " got the coin");
            Shared.Set("score", 40);
            Subscene.SendOut("over");
        }
        if (!Subscene.Heard("arcade", "over")) return;
        Subscene.CopyValue("arcade", "score", "arcade score");
        Log.Info($"outside heard over: arcade {Shared.Get("arcade score")}, own {Shared.Get("score")}, " +
            $"as its own message {Received("over")}");
        Subscene.Close("arcade");
        Log.Info("outside still open:" + Subscene.IsOpen("arcade"));
    }
}

public sealed class AnimationProbeScript : SagaScript
{
    public override void OnStart()
    {
        Log.Info($"plays:{Animation.Play("Run", 2)} blends:{Animation.BlendTo("Idle", 0.25f)}");
        Log.Info($"once:{Animation.PlayOnce("Attack")} swims:{Animation.Play("Swim")} swims:{Animation.Play("Swim")}");
        Animation.Pause();
        Animation.Resume();
        Animation.SetSpeed(0);
        Log.Info($"too fast:{Animation.Play("Run", 11)} too long:{Animation.BlendTo("Run", 6)}");
        Log.Info($"progress:{Animation.Progress() == 0.5f} past:{Animation.IsPast(50)} not past:{Animation.IsPast(51)}");
        Log.Info($"ended:{Animation.Ended("Attack")} again:{Animation.Ended("Attack")}");
        Animation.Stop();
    }
}
