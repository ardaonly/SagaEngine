// SPDX-License-Identifier: MPL-2.0
using System.Collections.Concurrent;
using System.Reflection;
using System.Runtime.CompilerServices;

namespace SagaEngine.Scripting;

/// <summary>
/// A behavior that defines a player detection area around its object.
/// The argument is the offset in world meters from the object to the character.
/// </summary>
public interface IPlayerZone
{
    bool ContainsPlayer(Vector3 offset);
}

public abstract partial class SagaScript : IQueryTerm
{
    public ScriptContext Context
    {
        get => context;
        internal set
        {
            context = value;
            context.World.Session = session;
        }
    }

    private ScriptContext context = ScriptContext.CreateUnavailable();

    /// <summary>Time as seen by this behavior.</summary>
    protected SagaTime Time { get; } = new();

    /// <summary>Random numbers that repeat each run for this behavior on this object.</summary>
    protected SagaRandom Random =>
        random ??= new SagaRandom(SagaRandom.SeedFrom(GetType().FullName ?? "", Context.Self.EntityHandle));

    /// <summary>The object this behavior is attached to.</summary>
    protected GameObject Self => Context.Self;

    /// <summary>Logical input actions such as "jump".</summary>
    protected ScriptInputPort Input => Context.Input;

    /// <summary>Publish values for this behavior's runtime UI bindings.</summary>
    protected ScriptScreen Screen => Context.Screen;

    /// <summary>Other objects in the scene.</summary>
    protected ScriptWorld World => Context.World;

    /// <summary>Messages shown in Saga's output.</summary>
    protected ScriptLogger Log => Context.Log;

    /// <summary>Sounds from the project's sound banks, by event name.</summary>
    protected ScriptSound Sound => Context.Sound;

    /// <summary>Numbers every behavior in the game can read and change, such as a score.</summary>
    protected SharedValues Shared => Session.Values;

    /// <summary>Keep progress between runs of this game (com.saga.save high level).</summary>
    protected ScriptSave Save => Session.Save;

    /// <summary>Versioned JSON values and background saves (com.saga.save low level).</summary>
    protected ScriptSaveData SaveData => Session.Save.Data;

    /// <summary>The players and which machine this is (com.saga.net high level).</summary>
    protected ScriptGame Game => ScriptGame.Instance;

    /// <summary>Raw messages and ownership (com.saga.net low level).</summary>
    protected ScriptNet Net => net ??= new ScriptNet(this);

    /// <summary>Jump, push, explode, gravity and freeze in plain words (com.saga.physics high level).</summary>
    protected ScriptPhysics Physics => physics ??= new ScriptPhysics(this);

    /// <summary>Many bodies in one engine call, layers and sleep (com.saga.physics low level).</summary>
    protected ScriptBodies Bodies => bodies ??= new ScriptBodies(this);

    /// <summary>Titles, corner lines, values, bars, buttons and a menu on the game screen (com.saga.ui).</summary>
    protected ScriptUi Ui => ui ??= new ScriptUi(this);

    /// <summary>The project's own RmlUi screens, opened, closed and filled (com.saga.ui low level).</summary>
    protected ScriptScreens Screens => screens ??= new ScriptScreens(this);
    /// <summary>Record this object's motion and present it on a separate scene object.</summary>
    protected ScriptReplay Replay => replay ??= new ScriptReplay(Context);
    internal void ReleaseReplay() => replay?.Stop();

    /// <summary>
    /// True when this machine moves this object: the owning player's machine, or the
    /// server for objects no player owns. Always true offline.
    /// </summary>
    protected bool IsOwner
    {
        get
        {
            var hub = NetHub.Instance;
            return hub.Role == NetRole.Offline || hub.OwnerOf(Self.EntityHandle) == hub.LocalPlayerId;
        }
    }

    /// <summary>The player who owns this object, or null when the server does.</summary>
    protected Player? Owner => Game.OwnerOf(Self);

    /// <summary>
    /// True on the machine that moves this object. Put a player's controls
    /// inside it, so each player moves only their own character.
    /// </summary>
    [SagaBlock("if this is mine", Category = "Game",
        Description = "Runs the blocks inside only on the machine that moves this object, such as its player's.")]
    protected bool IsMine() => IsOwner;

    /// <summary>
    /// Hands the object named <paramref name="character"/> to the player, who then
    /// moves it from their own machine. Only the server and single player do this.
    /// </summary>
    [SagaBlock("give {player} the character {character}", Category = "Game",
        Description = "The player moves this object from now on.")]
    protected void GiveCharacter(Player player, string character)
    {
        if (!Game.IsServer) return;
        var target = World.Find(character);
        if (target.IsValid) player.Character = target;
    }

    /// <summary>
    /// Gives this object back to the server, which then moves it: for a car a
    /// player got out of, or a ball nobody holds. Only the server does this.
    /// </summary>
    [SagaBlock("give this object back to the server", Category = "Game",
        Description = "No player moves this object any more; the server does. Only the server can do this.")]
    protected void GiveBackToServer()
    {
        if (!ServerOnly("GiveBackToServer")) return;
        NetHub.Instance.SetOwner(Self.EntityHandle, 0);
    }

    /// <summary>True when a player moves this object, not the server.</summary>
    [SagaBlock("if a player moves this object", Category = "Game",
        Description = "Runs the blocks inside while some player has this object, such as their character.")]
    protected bool IsPlayerMoved() => NetHub.Instance.OwnerOf(Self.EntityHandle) != 0;

    /// <summary>
    /// Sends <paramref name="message"/> to the behaviors on every machine, the
    /// server's included, where "when I receive" picks it up. Only the server
    /// sends to everyone, so no player can start something on the others' machines.
    /// </summary>
    [SagaBlock("send {message} to every player", Category = "Game",
        Description = "Every machine receives the message, as with broadcast. Only the server can do this.")]
    protected void SendToEveryone(string message)
    {
        if (string.IsNullOrEmpty(message) || !ServerOnly("SendToEveryone")) return;
        Broadcast(message);
        NetHub.Instance.SendToPlayers(message);
    }

    /// <summary>
    /// Sends <paramref name="message"/> from a player's machine to the server,
    /// where "when I receive" picks it up: a player asks, the server decides.
    /// On the server and offline it arrives here at once.
    /// </summary>
    [SagaBlock("send {message} to the server", Category = "Game",
        Description = "The server receives the message, as with broadcast. Use it to ask the server to do something.")]
    protected void SendToServer(string message)
    {
        if (string.IsNullOrEmpty(message)) return;
        if (Game.IsServer) Broadcast(message);
        else NetHub.Instance.SendToServer(message);
    }

    /// <summary>
    /// Shows <paramref name="message"/> in the middle of every player's screen
    /// for <paramref name="seconds"/>, such as "Round 2!". Only the server does this.
    /// </summary>
    [SagaBlock("say {message} on every screen", Category = "Game",
        Description = "Every player sees the words, as with say. Only the server can do this.")]
    protected void SayToEveryone(string message, float seconds = 3)
    {
        if (!ServerOnly("SayToEveryone")) return;
        Say(message, seconds);
        NetHub.Instance.SayToPlayers(message, seconds);
    }

    private bool warnedServerOnly;

    /// <summary>True on the server and offline; on a player's machine say once why nothing happens.</summary>
    private bool ServerOnly(string command)
    {
        if (Game.IsServer) return true;
        if (!warnedServerOnly)
        {
            warnedServerOnly = true;
            Log.Warn($"{command} only works on the server. Put it inside \"if this is the server\", " +
                "or send the server a message and let it do this.");
        }
        return false;
    }

    /// <summary>
    /// True once every <paramref name="seconds"/> of game time, counted from the
    /// first time this line runs. Use it as the condition of an if inside
    /// OnUpdate: <c>if (Every(2)) { ... }</c> runs its blocks every two seconds.
    /// Each place it is written keeps its own clock.
    /// </summary>
    protected bool Every(float seconds, [CallerMemberName] string member = "", [CallerLineNumber] int line = 0)
    {
        var key = (member, line);
        var now = Time.Elapsed;
        if (!clocks.TryGetValue(key, out var next))
        {
            clocks[key] = now + MathF.Max(seconds, 0f);
            return false;
        }
        if (now < next) return false;
        // A long frame fires once, not once for every interval it skipped.
        next += MathF.Max(seconds, 0f);
        clocks[key] = next <= now ? now + MathF.Max(seconds, 0f) : next;
        return true;
    }

    /// <summary>
    /// True once, on the first frame at least <paramref name="seconds"/> after
    /// this line first ran, and false before and after:
    /// <c>if (After(3)) { ... }</c> runs its blocks a single time.
    /// </summary>
    protected bool After(float seconds, [CallerMemberName] string member = "", [CallerLineNumber] int line = 0)
    {
        var key = (member, line);
        var now = Time.Elapsed;
        if (!clocks.TryGetValue(key, out var due))
        {
            clocks[key] = now + MathF.Max(seconds, 0f);
            return false;
        }
        if (float.IsPositiveInfinity(due) || now < due) return false;
        clocks[key] = float.PositiveInfinity;
        return true;
    }

    /// <summary>Sends <paramref name="message"/> to every behavior in the game, this one included.</summary>
    protected void Broadcast(string message) => Session.Messages.Send(message);

    /// <summary>
    /// Shows <paramref name="message"/> to the player in the middle of the game
    /// screen for <paramref name="seconds"/>, such as "You win!", and writes it
    /// in Saga's output too. The scene needs the Kit's Screen object, which
    /// Saga adds with the first Kit part or say block. A new message replaces
    /// the one shown.
    /// </summary>
    [SagaBlock("say {message}", Category = "Looks",
        Description = "Shows the words on the game screen for a few seconds.")]
    protected void Say(string message, float seconds = 3)
    {
        Session.Say(message, seconds);
        if (!string.IsNullOrEmpty(message)) Log.Info(message);
    }

    /// <summary>What the game says on screen now, or empty when it says nothing: the Screen object shows it.</summary>
    protected string Said => Session.Saying;

    /// <summary>
    /// Plays the sound named <paramref name="sound"/> for the player, such as
    /// one of Saga's own: "saga.coin", "saga.jump", "saga.hurt", "saga.win",
    /// "saga.lose", "saga.click", "saga.pop", "saga.key", "saga.step",
    /// "saga.whoosh" or the tune "saga.music". A sound file dropped into the scene plays by its file's
    /// name. Saga adds its own sounds to the project when a Kit part or a
    /// block plays one.
    /// </summary>
    [SagaBlock("play the sound {sound}", Category = "Looks",
        Description = "Plays a sound, such as saga.coin, or a sound file you dropped into the scene.")]
    protected void PlaySound(string sound = "saga.coin") => Sound.Play(sound);

    /// <summary>
    /// Puts this object where the scene was entered: at the object a door in
    /// the last scene named with World.LoadScene(scene, entry). False, and it
    /// stays where it is, when the scene was entered without one.
    /// </summary>
    protected bool ArriveAtEntry() => World.ArriveAtEntry(Self);

    /// <summary>
    /// True when <paramref name="message"/> was sent since this behavior last
    /// looked: each message is received once by each behavior, during OnUpdate.
    /// </summary>
    protected bool Received(string message) => Session.Messages.Contains(message, messagesFrom, messagesTo);

    /// <summary>
    /// Whether this object is within <paramref name="distance"/> meters of the
    /// object with the scene id <paramref name="target"/>: Saga's way of asking
    /// "am I touching it?". False when there is no such object.
    /// </summary>
    protected bool IsNear(string target, float distance) => Self.IsNear(World.Find(target), distance);

    /// <summary>
    /// Awards one pickup to the closest active player in range. Updates both
    /// Shared.Get(name) and Shared.GetForPlayer(name, player.Id). Only the server
    /// or a solo game can award points. Hide or remove the pickup on success.
    /// </summary>
    protected bool TryAwardNearestPlayer(string name, float amount, float distance)
    {
        if (string.IsNullOrWhiteSpace(name) || !float.IsFinite(amount) || amount <= 0) return false;
        var winner = NearestPlayer(distance, false, out _, out var tied);
        if (winner is null || !Shared.TryAward(name, winner.Id, amount)) return false;
        if (tied) Session.LastTiedCollector = winner.Id;
        Log.Info($"{winner.Name} +{amount} {name} (total: {Shared.Get(name)})");
        return true;
    }

    private Player? NearestPlayer(float distance, bool needsKey, out bool nearby, out bool tied)
    {
        nearby = tied = false;
        if (!Game.IsServer || !float.IsFinite(distance) || distance < 0 || Context.Host is not { } host ||
            !host.TryGetWorldPosition(Self.EntityHandle, out var origin)) return null;

        Player? winner = null;
        var nearest = distance;
        var players = Game.Players;
        for (var i = 0; i < players.Count; ++i)
        {
            var player = players[i];
            if (!TryPlayerPosition(host, player, out var position)) continue;

            var meters = Vector3.Distance(origin, position);
            if (!float.IsFinite(meters) || meters > nearest) continue;
            nearby = true;
            if (needsKey && !(Game.IsMultiplayer ? Shared.GetForPlayer("keys", player.Id) >= 1
                                                 : Shared.AtLeast("keys", 1))) continue;
            if (winner is not null && meters == nearest)
            {
                // Rotate exact ties in player id order, independent of join order.
                tied = true;
                var last = Session.LastTiedCollector;
                var candidate = (Wrap: player.Id <= last, player.Id);
                if (candidate.CompareTo((winner.Id <= last, winner.Id)) >= 0) continue;
            }
            else tied = false;
            nearest = meters;
            winner = player;
        }
        return winner;
    }

    // Use the querying behavior's permissions, even for a character assigned by another script.
    private bool TryPlayerPosition(NativeScriptHost host, Player player, out Vector3 position) =>
        TryPlayerPosition(host, player, out position, out _);

    private bool TryPlayerPosition(NativeScriptHost host, Player player, out Vector3 position, out long handle)
    {
        position = default;
        var target = NetHub.Instance.ActiveCharacterCandidate(player);
        if (target is null && !Game.IsMultiplayer) target = World.Find("player");
        handle = target?.EntityHandle ?? 0;
        return handle != 0 && handle != Self.EntityHandle && host.MatchesEntity(handle, 0) &&
            host.IsActiveInHierarchy(handle) && host.TryGetWorldPosition(handle, out position);
    }

    /// <summary>Whether a player stands in this behavior's zone, on the server or offline.</summary>
    protected bool IsZoneOccupied() =>
        Game.IsServer && this is IPlayerZone zone && Context.Host is { } host &&
        host.TryGetWorldPosition(Self.EntityHandle, out var center) &&
        PlayersInZones(host, zone, center, null, default, false);

    /// <summary>
    /// Checks two scene zones at the same instant. With requireBoth, two different
    /// players must cover the zones. With either, the second link is optional.
    /// A missing, inactive or duplicated target cannot satisfy the rule.
    /// </summary>
    protected bool AreZonesOccupied(string first, string second, bool requireBoth)
    {
        if (!Game.IsServer || Context.Host is not { } host || string.IsNullOrWhiteSpace(first)) return false;
        var a = World.Find(first);
        if (!a.IsValid || !a.ActiveInHierarchy || NetHub.Instance.Zone(a.EntityHandle) is not { } zoneA ||
            !host.TryGetWorldPosition(a.EntityHandle, out var centerA)) return false;
        if (!requireBoth && string.IsNullOrWhiteSpace(second))
            return PlayersInZones(host, zoneA, centerA, null, default, false);
        if (string.IsNullOrWhiteSpace(second) || first == second) return false;
        var b = World.Find(second);
        if (!b.IsValid || b.Is(a) || !b.ActiveInHierarchy || NetHub.Instance.Zone(b.EntityHandle) is not { } zoneB ||
            !host.TryGetWorldPosition(b.EntityHandle, out var centerB)) return false;
        return PlayersInZones(host, zoneA, centerA, zoneB, centerB, requireBoth);
    }

    private bool PlayersInZones(NativeScriptHost host, IPlayerZone a, Vector3 centerA,
        IPlayerZone? b, Vector3 centerB, bool requireBoth)
    {
        // The roster has one entry per player. A character touching both
        // zones contributes to both coverage flags, but counts only once.
        bool coveredA = false, coveredB = false;
        int occupants = 0;
        var players = Game.Players;
        for (var i = 0; i < players.Count; ++i)
        {
            if (!TryPlayerPosition(host, players[i], out var position)) continue;
            var onA = a.ContainsPlayer(position - centerA);
            var onB = b is not null && b.ContainsPlayer(position - centerB);
            if (!onA && !onB) continue;
            if (!requireBoth) return true;
            coveredA |= onA;
            coveredB |= onB;
            if (++occupants >= 2 && coveredA && coveredB) return true;
        }
        return false;
    }

    /// <summary>Meters from this object to the object with the scene id <paramref name="target"/>; infinity when there is none.</summary>
    protected float DistanceTo(string target) => Self.DistanceTo(World.Find(target));

    /// <summary>
    /// Moves this object toward the object with the scene id
    /// <paramref name="target"/> at <paramref name="metersPerSecond"/>, and
    /// stops on arrival. Call it every frame.
    /// </summary>
    protected void Chase(string target, float metersPerSecond)
    {
        var other = World.Find(target);
        if (!other.IsValid) return;
        var p = other.Position;
        Self.MoveTowards(p.X, p.Y, p.Z, metersPerSecond * Time.Delta);
    }

    /// <summary>Turns this object to face the object with the scene id <paramref name="target"/>, keeping it upright.</summary>
    protected void Face(string target)
    {
        var other = World.Find(target);
        if (other.IsValid) Self.LookAt(other.Position);
    }

    /// <summary>
    /// Whether this object's collider touches the collider of the object with
    /// the scene id <paramref name="target"/>. False when there is no such object.
    /// </summary>
    protected bool IsTouching(string target) => Self.IsTouching(World.Find(target));

    /// <summary>
    /// Makes a copy of the object with the scene id <paramref name="target"/>,
    /// shown and active even when the original is a hidden template, and
    /// returns it. The copy's behavior starts before the next frame.
    /// </summary>
    protected GameObject Copy(string target)
    {
        var copy = World.Clone(target);
        if (!copy.IsValid) return copy;
        copy.Active = true;
        copy.Visible = true;
        return copy;
    }

    /// <summary>Makes a copy of <paramref name="target"/> like Copy, and puts it at x, y, z.</summary>
    protected GameObject CopyAt(string target, float x, float y, float z)
    {
        var copy = Copy(target);
        if (copy.IsValid) copy.Position = new Vector3(x, y, z);
        return copy;
    }

    /// <summary>Gravity a walking object falls with, in meters per second squared.</summary>
    protected float Gravity { get; set; } = 20f;

    /// <summary>Whether this object stood on the ground after its last walk.</summary>
    protected bool IsOnGround => walk.Grounded;

    /// <summary>
    /// Walks this object like a player character, called every frame: the
    /// two-axis input action <paramref name="moveAction"/> moves it at
    /// <paramref name="metersPerSecond"/> (up is forward), pressing
    /// <paramref name="jumpAction"/> on the ground jumps
    /// <paramref name="jumpHeight"/> meters, and it falls when nothing holds
    /// it up. Walls, slopes and steps are handled; see <see cref="GameObject.Walk(Vector3)"/>.
    /// </summary>
    protected void WalkWithInput(float metersPerSecond = 5f, float jumpHeight = 1.2f,
        string moveAction = "Move", string jumpAction = "Jump")
    {
        var input = Input.Vector(moveAction);
        Walk(input.X * metersPerSecond, -input.Y * metersPerSecond,
            jumpHeight > 0f && walk.Grounded && Input.IsPressed(jumpAction) ? jumpHeight : 0f);
    }

    /// <summary>
    /// Walks this object for one frame at <paramref name="x"/> and
    /// <paramref name="z"/> meters per second along the ground, with gravity;
    /// a positive <paramref name="jumpHeight"/> on the ground jumps that high.
    /// </summary>
    protected void Walk(float x, float z, float jumpHeight = 0f)
    {
        var dt = Time.Delta;
        if (!(dt > 0f)) return;
        if (walk.Grounded && verticalSpeed < 0f) verticalSpeed = 0f;
        if (jumpHeight > 0f && walk.Grounded) verticalSpeed = MathF.Sqrt(2f * Gravity * jumpHeight);
        verticalSpeed -= Gravity * dt;
        walk = Self.Walk(x * dt, verticalSpeed * dt, z * dt);
        if (walk.HitCeiling && verticalSpeed > 0f) verticalSpeed = 0f;
        if (walk.Grounded && verticalSpeed < 0f) verticalSpeed = 0f;
    }

    // ─── com.saga.physics reaches the walking character through these ─────

    internal bool WalkGrounded => walk.Grounded;

    internal float WalkGravity
    {
        get => Gravity;
        set => Gravity = value;
    }

    /// <summary>Starts a jump of <paramref name="meters"/> that the next Walk carries out.</summary>
    internal void JumpWalk(float meters)
    {
        if (walk.Grounded && Gravity > 0f) verticalSpeed = MathF.Sqrt(2f * Gravity * meters);
    }

    /// <summary>
    /// Called by the runtime once per frame: advances Time, calls OnTouch and
    /// OnTouchEnd for touches that began or ended, OnClick for a click on this
    /// object, then runs OnUpdate.
    /// </summary>
    internal void RunUpdate(float deltaTime)
    {
        var hub = NetHub.Instance;
        hub.Pump(Context.Host);
        // In a multiplayer game a behavior runs on one machine; the others only see its results.
        if (!hub.ShouldRun(this)) return;
        EnsureStarted();
        // Zero is the native scheduler's menu-only pass. Keep network
        // events live without running gameplay, touch, tweens or replay.
        if (deltaTime == 0f)
        {
            Time.Pause();
            OnPausedUpdate();
            ui?.RefreshPausedScreen();
            Session.CheckAutoSave();
            hub.AfterUpdate(this);
            return;
        }
        if (clone is not null && !clone.BeginStep(deltaTime)) return;
        Time.Advance(deltaTime);
        // An update observes the sampled pose. Tweens it starts get their first step next frame.
        tween?.Advance(deltaTime);
        messagesFrom = messagesTo;
        messagesTo = Session.Messages.End;
        var replayVersion = replay?.Version;
        if (HandlesTouches(GetType())) DispatchTouches();
        if (HandlesClicks(GetType()) && Context.Host?.ClickedEntity() is var clicked &&
            clicked != 0 && clicked == Self.EntityHandle)
            OnClick();
        OnUpdate(deltaTime);
        clone?.EndStep();
        Session.CheckAutoSave();
        // A command issued this update already placed its initial pose.
        if (replay is not null && replay.Version == replayVersion) replay.Advance(deltaTime);
        hub.AfterUpdate(this);
    }

    private bool settingsApplied;

    /// <summary>
    /// Puts the object's own setting values into the behavior's [SagaSetting]
    /// fields, once, before OnCreate or OnStart runs.
    /// </summary>
    internal void ApplySettingsOnce()
    {
        if (settingsApplied) return;
        settingsApplied = true;
        SagaSettings.Apply(this);
    }

    /// <summary>
    /// Runs OnStart, or, in a multiplayer game, keeps it for the first frame the
    /// behavior runs on this machine.
    /// </summary>
    internal void RunStart()
    {
        if (!NetHub.Instance.ShouldRun(this))
        {
            startPending = true;
            return;
        }
        startPending = false;
        StartBody();
    }

    internal void EnsureStarted()
    {
        if (!startPending) return;
        startPending = false;
        StartBody();
    }

    internal float ElapsedSeconds => Time.Elapsed;

    /// <summary>Compares what this object touches now with the last frame.</summary>
    private void DispatchTouches()
    {
        Span<long> buffer = stackalloc long[32];
        var count = Self.TouchingHandles(ref buffer);
        var now = count == 0 ? Array.Empty<long>() : buffer[..count].ToArray();
        Array.Sort(now);
        var before = touching;
        touching = now;
        foreach (var handle in now)
            if (Array.BinarySearch(before, handle) < 0) OnTouch(Self.Other(handle));
        foreach (var handle in before)
            if (Array.BinarySearch(now, handle) < 0) OnTouchEnd(Self.Other(handle));
    }

    /// <summary>Whether the behavior type overrides OnTouch or OnTouchEnd; asked once per type.</summary>
    private static bool HandlesTouches(Type type) => touchTypes.GetOrAdd(type, static t =>
        Overrides(t, nameof(OnTouch)) || Overrides(t, nameof(OnTouchEnd)));

    /// <summary>Whether the behavior type overrides OnClick; asked once per type.</summary>
    private static bool HandlesClicks(Type type) => clickTypes.GetOrAdd(type, static t =>
        t.GetMethod(nameof(OnClick), BindingFlags.Instance | BindingFlags.Public, Type.EmptyTypes)
            ?.DeclaringType != typeof(SagaScript));

    private static bool Overrides(Type type, string name) =>
        type.GetMethod(name, BindingFlags.Instance | BindingFlags.Public, [typeof(GameObject)])
            ?.DeclaringType != typeof(SagaScript);

    /// <summary>The game this behavior belongs to; a behavior starts receiving messages from here on.</summary>
    internal GameSession Session
    {
        get => session;
        set
        {
            session = value;
            value.BehaviorCreated();
            messagesFrom = messagesTo = value.Messages.End;
            Context.World.Session = value;
        }
    }

    private readonly Dictionary<(string Member, int Line), float> clocks = new();
    private GameSession session = new();
    private long messagesFrom;
    private long messagesTo;
    private SagaRandom? random;
    private long[] touching = [];
    private CharacterMove walk;
    private float verticalSpeed;
    private bool startPending;
    private ScriptNet? net;
    private ScriptPhysics? physics;
    private ScriptBodies? bodies;
    private ScriptUi? ui;
    private ScriptScreens? screens;
    private ScriptReplay? replay;
    private static readonly ConcurrentDictionary<Type, bool> touchTypes = new();
    private static readonly ConcurrentDictionary<Type, bool> clickTypes = new();

    public virtual void OnCreate()
    {
    }

    public virtual void OnStart()
    {
    }

    public virtual void OnUpdate(float deltaTime)
    {
    }

    public virtual void OnDestroy()
    {
    }

    /// <summary>
    /// Called when this object's collider starts touching <paramref name="other"/>'s,
    /// once per touch, just before OnUpdate.
    /// </summary>
    public virtual void OnTouch(GameObject other)
    {
    }

    /// <summary>Called when this object stops touching <paramref name="other"/>.</summary>
    public virtual void OnTouchEnd(GameObject other)
    {
    }

    /// <summary>
    /// Called when the player clicks this object with the left mouse button,
    /// once per click, just before OnUpdate. The object needs a collider; the
    /// nearest one under the cursor gets the click, so a wall in front hides
    /// what is behind it. While the cursor is locked the middle of the view aims.
    /// </summary>
    public virtual void OnClick()
    {
    }

    /// <summary>
    /// Called when someone joins, on the machines where this behavior runs. Offline it
    /// is called once, for the local player, so a game can give out characters here.
    /// </summary>
    public virtual void OnPlayerJoined(Player player)
    {
    }

    /// <summary>Called when someone leaves; the server takes their character back.</summary>
    public virtual void OnPlayerLeft(Player player)
    {
    }
}

/// <summary>High-level project behavior base; runtime loading remains owned by SagaScript.</summary>
public abstract class SagaBehavior : SagaScript
{
}

/// <summary>
/// A behavior that works on sets of live objects. World.Query accepts a behavior
/// type or built-in component filters and uses the same world as Self.
/// </summary>
public abstract class SagaSystem : SagaBehavior
{
}

/// <summary>
/// Declares the stable logical identity of a project behavior module. The value
/// is authored source metadata and must not be derived from the CLR type name or
/// source path.
/// </summary>
[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = false)]
public sealed class SagaBehaviorModuleAttribute : Attribute
{
    public SagaBehaviorModuleAttribute(string moduleId)
    {
        ModuleId = moduleId;
    }

    public string ModuleId { get; }
}

/// <summary>Declares a logical project action handled by a behavior method.</summary>
[AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
public sealed class SagaActionAttribute : Attribute
{
    public SagaActionAttribute(string actionId)
    {
        ActionId = actionId;
    }

    public string ActionId { get; }
}

public enum UiNamedActionEventType
{
    Click = 0,
    Submit = 1,
    TextChanged = 2,
    FocusGained = 3,
    FocusLost = 4,
}

public sealed class UiNamedActionContext
{
    public UiNamedActionContext(
        string actionId,
        string screenId,
        string elementId,
        UiNamedActionEventType eventType,
        string text)
    {
        ActionId = actionId;
        ScreenId = screenId;
        ElementId = elementId;
        EventType = eventType;
        Text = text;
    }

    public string ActionId { get; }
    public string ScreenId { get; }
    public string ElementId { get; }
    public UiNamedActionEventType EventType { get; }
    public string Text { get; }
}
