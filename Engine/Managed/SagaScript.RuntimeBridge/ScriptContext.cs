// SPDX-License-Identifier: MPL-2.0
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace SagaEngine.Scripting;

public readonly struct ScriptVector3
{
    public ScriptVector3(float x, float y, float z)
    {
        X = x;
        Y = y;
        Z = z;
    }

    public float X { get; }
    public float Y { get; }
    public float Z { get; }
}

public sealed class ScriptContext
{
    internal ScriptContext(NativeScriptHost? host, long selfEntityHandle)
    {
        Host = host;
        Configuration = new ScriptConfigurationPort(host);
        Input = new ScriptInputPort(host);
        Runtime = new ScriptRuntimePort(host);
        World = new ScriptWorld(host);
        State = new ScriptStatePort(host);
        Self = new GameObject(host, selfEntityHandle);
        Log = new ScriptLogger(host);
        Sound = new ScriptSound(host);
    }

    public ScriptWorld World { get; }
    public ScriptStatePort State { get; }
    public ScriptScreen Screen => new(State);
    public ScriptConfigurationPort Configuration { get; }
    public ScriptInputPort Input { get; }
    public ScriptRuntimePort Runtime { get; }
    public GameObject Self { get; }
    public ScriptLogger Log { get; }
    public ScriptSound Sound { get; }

    internal NativeScriptHost? Host { get; }

    internal static ScriptContext CreateUnavailable()
    {
        return new ScriptContext(null, 0);
    }
}

public enum LogicalInputState
{
    Pressed = 0,
    Held = 1,
    Released = 2,
}

/// <summary>Read-only, per-instance authored configuration.</summary>
public sealed class ScriptConfigurationPort
{
    internal ScriptConfigurationPort(NativeScriptHost? host) { Host = host; }

    public bool TryGetInt32(string key, out int value)
    {
        value = 0;
        return Host is not null && Host.TryGetConfigurationInt32(key, out value);
    }

    public bool TryGetDouble(string key, out double value)
    {
        value = 0;
        return Host is not null && Host.TryGetConfigurationDouble(key, out value);
    }

    public bool TryGetString(string key, out string value)
    {
        value = string.Empty;
        return Host is not null && Host.TryGetConfigurationString(key, out value);
    }

    private NativeScriptHost? Host { get; }
}

public enum InputProfileStatus
{
    Unavailable, Ok, Waiting, Cancelled, UnknownBinding, InvalidControl, Conflict,
    InvalidProfile, StorageError, Busy
}

internal enum InputProfileOperation
{
    Active, Select, Binding, Rebind, ResetBinding, ResetProfile, BeginCapture, CancelCapture, Status
}

/// <summary>Logical input snapshot selected by the verified input artifact.</summary>
public sealed class ScriptInputPort
{
    internal ScriptInputPort(NativeScriptHost? host) { Host = host; }

    private (InputProfileStatus Status, string Value) Profile(InputProfileOperation operation,
        string action = "", string device = "", string original = "", string value = "") =>
        Host?.InputProfile(operation, action, device, original, value) ?? (InputProfileStatus.Unavailable, "");

    public string ActiveProfile() => Profile(InputProfileOperation.Active).Value;
    public InputProfileStatus SelectProfile(string name) =>
        Profile(InputProfileOperation.Select, value: name).Status;
    public InputProfileStatus ResetProfile() => Profile(InputProfileOperation.ResetProfile).Status;

    // Original is the authored control, e.g. "W" always identifies the forward slot in WASD.
    public string GetBinding(string actionId, string device, string original) =>
        Profile(InputProfileOperation.Binding, actionId, device, original).Value;
    public InputProfileStatus Rebind(string actionId, string device, string original, string replacement) =>
        Profile(InputProfileOperation.Rebind, actionId, device, original, replacement).Status;
    public InputProfileStatus ResetBinding(string actionId, string device, string original) =>
        Profile(InputProfileOperation.ResetBinding, actionId, device, original).Status;
    public InputProfileStatus BeginRebind(string actionId, string device, string original) =>
        Profile(InputProfileOperation.BeginCapture, actionId, device, original).Status;
    public InputProfileStatus CancelRebind() => Profile(InputProfileOperation.CancelCapture).Status;
    public InputProfileStatus RebindStatus() => Profile(InputProfileOperation.Status).Status;

    // Changes affect routing from the next poll. The current snapshot stays stable.
    public bool PushContext(string contextId) => Host?.InputOperation(contextId, 3) == true;
    public bool PopContext(string contextId) => Host?.InputOperation(contextId, 4) == true;
    public bool IsContextActive(string contextId) => Host?.InputOperation(contextId, 5) == true;

    /// <summary>
    /// Holds the mouse cursor in the game window and hides it, so moving the
    /// mouse turns the view instead of leaving the window: an action bound to
    /// Mouse Motion then reports how far it moved. False lets it go again. The
    /// game lets go by itself while its window is in the background.
    /// </summary>
    public bool LockCursor(bool locked = true) =>
        Host?.InputOperation("cursor", locked ? 6 : 7) == locked;

    /// <summary>Whether a script asked to hold the mouse cursor in the window.</summary>
    public bool IsCursorLocked() => Host?.InputOperation("cursor", 8) == true;

    /// <summary>
    /// The object the player clicked this frame with the left mouse button:
    /// the nearest one with a collider under the cursor, or under the middle
    /// of the view while the cursor is locked. Invalid when nothing was
    /// clicked. A behavior on the object itself can use OnClick instead.
    /// </summary>
    public GameObject Clicked() =>
        Host is not null && Host.ClickedEntity() is var entity and not 0
            ? new GameObject(Host, entity) : GameObject.Invalid;

    public bool IsPressed(string actionId) => Query(actionId, LogicalInputState.Pressed);
    public bool IsHeld(string actionId) => Query(actionId, LogicalInputState.Held);
    public bool IsReleased(string actionId) => Query(actionId, LogicalInputState.Released);

    /// <summary>How far an axis action such as "move" is pushed, usually -1 to 1; 0 when unknown.</summary>
    public float Value(string actionId) =>
        TryGetValue(actionId, out var value) ? (float)value : 0f;

    public System.Numerics.Vector2 Vector(string actionId) =>
        TryGetVector(actionId, out var value) ? value : default;

    public bool TryGetVector(string actionId, out System.Numerics.Vector2 value)
    {
        value = default;
        return Host is not null && Host.TryGetInputVector(actionId, out value);
    }

    public bool TryGetValue(string actionId, out double value)
    {
        value = 0;
        return Host is not null && Host.TryGetInputValue(actionId, out value);
    }

    private bool Query(string actionId, LogicalInputState state) =>
        Host is not null && Host.QueryInput(actionId, state);

    private NativeScriptHost? Host { get; }
}

/// <summary>Generic process-level runtime requests; gameplay policy remains managed.</summary>
public sealed class ScriptRuntimePort
{
    internal ScriptRuntimePort(NativeScriptHost? host) { Host = host; }
    [SagaBlock("end the game", Category = "Control", Code = "Context.Runtime.RequestExit();",
        Description = "Asks the runtime to close the game after this frame.")]
    public bool RequestExit() => Host is not null && Host.RequestExit();
    private NativeScriptHost? Host { get; }
}

public sealed class ScriptStatePort
{
    internal ScriptStatePort(NativeScriptHost? host) { Host = host; }

    public bool IsAvailable => Host is not null && Host.StatePortAvailable();

    public bool TryGetBool(string key, out bool value)
    {
        value = false;
        return Host is not null && Host.TryGetBool(key, out value);
    }

    public bool TryGetInt32(string key, out int value)
    {
        value = 0;
        return Host is not null && Host.TryGetInt32(key, out value);
    }

    public bool TryGetDouble(string key, out double value)
    {
        value = 0;
        return Host is not null && Host.TryGetDouble(key, out value);
    }

    public bool TryGetString(string key, out string value)
    {
        value = string.Empty;
        return Host is not null && Host.TryGetString(key, out value);
    }

    public bool TryAddInt32(string key, int delta, out int value)
    {
        value = 0;
        return Host is not null && Host.TryAddInt32(key, delta, out value);
    }

    [SagaBlock("show {~} {value} on the screen as {key}", Category = "Variables", Level = BlockLevel.Low,
        Family = "screen", Choice = "yes or no", Code = "Context.State.TrySetBool({key}, {value});",
        Description = "Gives this object's screen a yes or no value under that name. It goes when the object is removed.")]
    public bool TrySetBool(string key, bool value) =>
        Host is not null && Host.TrySetBool(key, value);

    [SagaBlock("show {~} {value} on the screen as {key}", Category = "Variables", Level = BlockLevel.Low,
        Family = "screen", Choice = "number", Code = "Context.State.TrySetInt32({key}, {value});",
        Description = "Gives this object's screen a whole number under that name. It goes when the object is removed.")]
    public bool TrySetInt32(string key, int value) =>
        Host is not null && Host.TrySetInt32(key, value);

    public bool TrySetDouble(string key, double value) =>
        Host is not null && Host.TrySetDouble(key, value);

    [SagaBlock("show {~} {value} on the screen as {key}", Category = "Variables", Level = BlockLevel.Low,
        Family = "screen", Choice = "text", Code = "Context.State.TrySetString({key}, {value});",
        Description = "Gives this object's screen a piece of text under that name. It goes when the object is removed.")]
    public bool TrySetString(string key, string value) =>
        Host is not null && Host.TrySetString(key, value);

    private NativeScriptHost? Host { get; }
}

internal static class SceneEntries
{
    /// <summary>"Cave Door" gives "cave-door": the scene id the editor gives an object of that name.</summary>
    public static string IdFromName(string name)
    {
        var id = new System.Text.StringBuilder();
        foreach (var character in name)
        {
            if (char.IsAsciiLetterOrDigit(character)) id.Append(char.ToLowerInvariant(character));
            else if (id.Length > 0 && id[^1] != '-') id.Append('-');
        }
        while (id.Length > 0 && id[^1] == '-') id.Length--;
        return id.ToString();
    }
}

public sealed class ScriptWorld
{
    internal ScriptWorld(NativeScriptHost? host)
    {
        Host = host;
    }

    /// <summary>The game the behavior that asks belongs to, for its numbers when the scene changes.</summary>
    internal GameSession? Session { get; set; }

    public bool TryCreateEntity(string name, out GameObject entity)
    {
        entity = GameObject.Invalid;
        if (Host is null)
        {
            return false;
        }

        if (!Host.TryCreateEntity(name, out var handle))
        {
            return false;
        }

        entity = new GameObject(Host, handle);
        return true;
    }

    /// <summary>
    /// The object with the given scene id, or an invalid object when there is
    /// none. Found objects are remembered, so calling this every frame is cheap.
    /// </summary>
    public GameObject Find(string stableEntityId)
    {
        // A remembered object may have been removed since.
        if (found.TryGetValue(stableEntityId, out var cached))
        {
            if (cached.Exists) return cached;
            found.Remove(stableEntityId);
        }
        if (!TryFindEntity(stableEntityId, out var entity)) return entity;
        found[stableEntityId] = entity;
        return entity;
    }

    /// <summary>Creates a new empty object with the given name.</summary>
    public GameObject Spawn(string name)
    {
        TryCreateEntity(name, out var entity);
        return entity;
    }

    /// <summary>
    /// A copy of the object with the scene id <paramref name="stableEntityId"/>
    /// and its children: same place, look, collider, body and behavior, whose
    /// OnStart runs before the next frame. Invalid when there is no such object.
    /// </summary>
    public GameObject Clone(string stableEntityId) => Find(stableEntityId).Clone();

    /// <summary>
    /// Switches the game to another scene of the project once this frame's
    /// update is done. <paramref name="scene"/> is the scene file's name
    /// without its ending ("Level2"), the scene id, or the name the scene was
    /// made with, letter case and spaces aside ("Level 2"). Every object of the old
    /// scene goes away; Shared values, such as a score, stay. Naming the
    /// scene that is running starts it again. In multiplayer only the server
    /// can do this, and every player moves along. False, with a line in the
    /// log, when there is no such scene; the game keeps running.
    /// </summary>
    public bool LoadScene(string scene) => LoadScene(scene, "");

    /// <summary>
    /// Like LoadScene, and the next scene learns where it was entered from:
    /// <paramref name="entry"/> is the name or the scene id of an object
    /// there, such as a door, and a player that calls ArriveAtEntry starts
    /// at it. A side-view level's door can lead into a 3D house this way,
    /// and the house's door back out to the same place in the level.
    /// </summary>
    public bool LoadScene(string scene, string entry)
    {
        if (Host is null || !Host.LoadScene(scene)) return false;
        if (Session is not null)
        {
            Session.SceneEntry = entry ?? "";
            Session.SceneBegins();
        }
        return true;
    }

    /// <summary>
    /// The entry the last scene change named, such as "Cave Door", or empty
    /// when the game started here or the scene was loaded without one. It
    /// stays the same when the scene starts again.
    /// </summary>
    public string SceneEntry => Session?.SceneEntry ?? "";

    /// <summary>
    /// Puts <paramref name="who"/>, usually the player, where the object
    /// named by SceneEntry stands. False, and nothing moves, when the scene
    /// was entered without one or has no such object; the player then keeps
    /// the place the scene gave it.
    /// </summary>
    public bool ArriveAtEntry(GameObject who)
    {
        var entry = SceneEntry;
        if (string.IsNullOrEmpty(entry) || !who.IsValid) return false;
        var at = Find(entry);
        if (!at.IsValid) at = Find(SceneEntries.IdFromName(entry));
        if (!at.IsValid) return false;
        who.Position = at.Position;
        return true;
    }

    /// <summary>
    /// Starts the scene that is running again, once this frame's update is
    /// done: every object is back where the scene puts it, and the Shared
    /// values go back to what they were when the scene began, so the coins of
    /// the last try are gone. Values whose name starts with "best", such as
    /// "best.time", stay. A game over or a "try again" button uses this. In
    /// multiplayer only the server can do it, and every player starts again
    /// with it.
    /// </summary>
    public bool RestartScene()
    {
        if (Host is null || !Host.LoadScene("")) return false;
        Session?.SceneRestarts();
        return true;
    }

    /// <summary>
    /// Casts a ray from <paramref name="origin"/> along <paramref name="direction"/>
    /// and finds the closest object with a Collider within <paramref name="maxDistance"/>
    /// meters. Trigger colliders are skipped. Returns false when nothing is hit.
    /// </summary>
    public bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, out RaycastHit hit) =>
        Raycast(origin, direction, maxDistance, GameObject.Invalid, out hit);

    /// <summary>Like Raycast, but passes through <paramref name="ignore"/>.</summary>
    public bool Raycast(Vector3 origin, Vector3 direction, float maxDistance, GameObject ignore,
        out RaycastHit hit)
    {
        hit = default;
        if (Host is null ||
            !Host.TryRaycast(origin, direction, maxDistance, ignore.EntityHandle,
                out var entity, out var point, out var normal, out var distance))
            return false;
        hit = new RaycastHit(new GameObject(Host, entity), point, normal, distance);
        return true;
    }

    private readonly Dictionary<string, GameObject> found = new(StringComparer.Ordinal);
    private readonly Dictionary<(Type, Type?), EntityQuery> queries = new();

    /// <summary>Finds objects carrying a behavior or an engine component.</summary>
    public EntityQuery Query<T>() where T : IQueryTerm => Refresh(typeof(T), null);

    /// <summary>All objects matching both terms, for example Query&lt;Enemy, TransformComponent&gt;().</summary>
    public EntityQuery Query<T, TComponent>()
        where T : IQueryTerm where TComponent : struct, IScriptComponent =>
        Refresh(typeof(T), typeof(TComponent));

    private EntityQuery Refresh(Type first, Type? second)
    {
        var key = (first, second);
        if (!queries.TryGetValue(key, out var query))
        {
            query = new EntityQuery(Host, first, second);
            queries.Add(key, query);
        }
        query.Refresh();
        return query;
    }

    public bool TryFindEntity(string stableEntityId, out GameObject entity)
    {
        entity = GameObject.Invalid;
        if (Host is null || !Host.TryFindEntity(stableEntityId, out var handle))
        {
            return false;
        }
        entity = new GameObject(Host, handle);
        return true;
    }

    private NativeScriptHost? Host { get; }
}

/// <summary>
/// An object in the world. The plain properties (Position, Rotation, Visible...)
/// are the high-level API: a failure, such as a missing permission or a
/// destroyed object, never throws; the value falls back to its default and
/// Saga reports the problem. The Try methods are the low-level form.
/// </summary>
public sealed class GameObject
{
    internal GameObject(NativeScriptHost? host, long handle)
    {
        Host = host;
        Handle = handle;
    }

    public bool IsValid => Handle != 0 && Host?.MatchesEntity(Handle, 0) == true;

    private Dictionary<(Type, Type?, HierarchyQueryFlags), EntityQuery>? hierarchyQueries;

    /// <summary>Searches all descendants. Set includeSelf to also check this object.</summary>
    public EntityQuery QueryInChildren<T>(bool includeSelf = false) where T : IQueryTerm =>
        RefreshHierarchy(typeof(T), null, includeSelf, HierarchyQueryFlags.None);

    /// <summary>Searches the same hierarchy for objects matching both terms.</summary>
    public EntityQuery QueryInChildren<T, TComponent>(bool includeSelf = false)
        where T : IQueryTerm where TComponent : struct, IScriptComponent =>
        RefreshHierarchy(typeof(T), typeof(TComponent), includeSelf, HierarchyQueryFlags.None);

    /// <summary>Matching ancestors from the closest parent to the root. Optionally start with this object.</summary>
    public EntityQuery QueryInParents<T>(bool includeSelf = false) where T : IQueryTerm =>
        RefreshHierarchy(typeof(T), null, includeSelf, HierarchyQueryFlags.Parents);

    /// <summary>Ancestors matching both terms, nearest first.</summary>
    public EntityQuery QueryInParents<T, TComponent>(bool includeSelf = false)
        where T : IQueryTerm where TComponent : struct, IScriptComponent =>
        RefreshHierarchy(typeof(T), typeof(TComponent), includeSelf, HierarchyQueryFlags.Parents);

    /// <summary>The nearest matching ancestor, or an invalid object when none matches.</summary>
    public GameObject FindInParents<T>(bool includeSelf = false) where T : IQueryTerm =>
        QueryInParents<T>(includeSelf).FirstOrInvalid;

    /// <summary>The nearest ancestor matching both terms, or an invalid object.</summary>
    public GameObject FindInParents<T, TComponent>(bool includeSelf = false)
        where T : IQueryTerm where TComponent : struct, IScriptComponent =>
        QueryInParents<T, TComponent>(includeSelf).FirstOrInvalid;

    private EntityQuery RefreshHierarchy(Type first, Type? second, bool includeSelf, HierarchyQueryFlags flags)
    {
        if (Host is null || Handle <= 0) return new EntityQuery(null, first, second);
        if (includeSelf) flags |= HierarchyQueryFlags.IncludeSelf;
        hierarchyQueries ??= new();
        var key = (first, second, flags);
        if (!hierarchyQueries.TryGetValue(key, out var query))
        {
            query = new EntityQuery(Host, first, second);
            hierarchyQueries.Add(key, query);
        }
        query.Refresh(Handle, flags);
        return query;
    }

    public bool Has<T>() where T : struct, IScriptComponent =>
        Handle != 0 && Host?.MatchesEntity(Handle, ComponentFilter.Mask(typeof(T))) == true;

    /// <summary>
    /// The behavior of type <typeparamref name="T"/> on this object, or null. Use it to
    /// read another behavior's values, such as a game mode's [Sync] timer.
    /// </summary>
    public T? Behavior<T>() where T : SagaScript => NetHub.Instance.Find(Handle, typeof(T)) as T;

    /// <summary>Live parent or an invalid object for a root.</summary>
    public GameObject Parent => Host is not null && Host.TryGetParent(Handle, out var parent)
        ? new GameObject(Host, parent) : Invalid;

    /// <summary>Position in meters after applying all parent transforms.</summary>
    public Vector3 WorldPosition => Host is not null && Host.TryGetWorldPosition(Handle, out var value)
        ? value : default;

    /// <summary>Local position in meters. For a root this is also its world position.</summary>
    public Vector3 Position
    {
        get => TryGetPosition(out var value) ? new Vector3(value.X, value.Y, value.Z) : default;
        set => TrySetPosition(value.X, value.Y, value.Z);
    }

    /// <summary>Rotation as angles in degrees around X, Y and Z.</summary>
    public Vector3 Rotation
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.Rotation, out var x, out var y, out var z, out var w)
                ? Rotations.ToEuler(x, y, z, w)
                : default;
        set
        {
            var q = Rotations.FromEuler(value);
            Host?.TrySetEntityVector(Handle, EntityVectorProperty.Rotation, q.X, q.Y, q.Z, q.W);
        }
    }

    /// <summary>Size multiplier on each axis; (1, 1, 1) is the authored size.</summary>
    public Vector3 Scale
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.Scale, out var x, out var y, out var z, out _)
                ? new Vector3(x, y, z)
                : Vector3.One;
        set => Host?.TrySetEntityVector(Handle, EntityVectorProperty.Scale, value.X, value.Y, value.Z, 0f);
    }

    /// <summary>Local visibility. Hiding an object leaves its behaviors running.</summary>
    public bool Visible
    {
        get => Host is not null && Host.TryGetEntityVisible(Handle, out var visible) && visible;
        set => Host?.TrySetEntityVisible(Handle, value);
    }

    /// <summary>Color mixed with the object's material; white leaves it unchanged.</summary>
    public Color Color
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.Color, out var r, out var g, out var b, out var a)
                ? new Color(r, g, b, a)
                : Color.White;
        set => Host?.TrySetEntityVector(Handle, EntityVectorProperty.Color, value.R, value.G, value.B, value.A);
    }

    /// <summary>True when this object and all its ancestors are active.</summary>
    public bool ActiveInHierarchy => Host?.IsActiveInHierarchy(Handle) == true;

    /// <summary>True when the entire chain is active and visible.</summary>
    public bool VisibleInHierarchy => Host?.IsVisibleInHierarchy(Handle) == true;

    /// <summary>Local activity, preserved when a parent is switched off.</summary>
    public bool Active
    {
        get => TryGetActive(out var active) && active;
        set => TrySetActive(value);
    }

    // ── Physics: the object needs a RigidBody and a Collider ──────────────

    /// <summary>Speed and direction in meters per second.</summary>
    public Vector3 Velocity
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.Velocity, out var x, out var y, out var z, out _)
                ? new Vector3(x, y, z)
                : default;
        set => Host?.TrySetEntityVector(Handle, EntityVectorProperty.Velocity, value.X, value.Y, value.Z, 0f);
    }

    /// <summary>Spin in degrees per second around the X, Y and Z axes.</summary>
    public Vector3 AngularVelocity
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.AngularVelocity, out var x, out var y, out var z, out _)
                ? new Vector3(x, y, z) * (180f / MathF.PI)
                : default;
        set
        {
            var radians = value * (MathF.PI / 180f);
            Host?.TrySetEntityVector(Handle, EntityVectorProperty.AngularVelocity, radians.X, radians.Y, radians.Z, 0f);
        }
    }

    /// <summary>Pushes the object with a steady force in newtons, for this frame.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void AddForce(Vector3 force) =>
        Host?.TrySetEntityVector(Handle, EntityVectorProperty.Force, force.X, force.Y, force.Z, 0f);

    /// <summary>Pushes the object with a steady force in newtons, for this frame.</summary>
    [SagaBlock("push me steadily right {x} up {y} back {z}")]
    public void AddForce(float x, float y, float z) => AddForce(new Vector3(x, y, z));

    /// <summary>Gives the object a sudden push, such as a jump or a hit, in newton-seconds.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void AddImpulse(Vector3 impulse) =>
        Host?.TrySetEntityVector(Handle, EntityVectorProperty.Impulse, impulse.X, impulse.Y, impulse.Z, 0f);

    /// <summary>Gives the object a sudden push, such as a jump or a hit, in newton-seconds.</summary>
    [SagaBlock("give me a push right {x} up {y} back {z}")]
    public void AddImpulse(float x, float y, float z) => AddImpulse(new Vector3(x, y, z));

    /// <summary>Twists the object around the X, Y and Z axes, in newton-meters, for this frame.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void AddTorque(Vector3 torque) =>
        Host?.TrySetEntityVector(Handle, EntityVectorProperty.Torque, torque.X, torque.Y, torque.Z, 0f);

    /// <summary>
    /// Walks the object by <paramref name="displacement"/> like a character:
    /// it slides along walls, climbs gentle slopes and stops at steep ones,
    /// and its feet stay on the ground below. Solid colliders stop it,
    /// triggers do not. A removed object stays where it was, and the result's
    /// position is then zero.
    /// </summary>
    public CharacterMove Walk(Vector3 displacement)
    {
        if (Host is not null && Host.TryMoveCharacter(Handle, displacement, out var move)) return move;
        return new CharacterMove(Vector3.Zero, false, Vector3.Up, false, false);
    }

    /// <summary>Walks the object by x, y, z meters like <see cref="Walk(Vector3)"/>.</summary>
    public CharacterMove Walk(float x, float y, float z) => Walk(new Vector3(x, y, z));

    /// <summary>
    /// Casts a ray from this object along <paramref name="direction"/> and finds
    /// the closest other object with a Collider; this object is passed through.
    /// </summary>
    public bool Raycast(Vector3 direction, float maxDistance, out RaycastHit hit)
    {
        hit = default;
        if (Host is null || !TryGetPosition(out var p) ||
            !Host.TryRaycast(new Vector3(p.X, p.Y, p.Z), direction, maxDistance, Handle,
                out var entity, out var point, out var normal, out var distance))
            return false;
        hit = new RaycastHit(new GameObject(Host, entity), point, normal, distance);
        return true;
    }

    // ── Light: the object needs a Directional, Point or Spot light ─────────

    /// <summary>Color of the light the object gives off.</summary>
    public Color LightColor
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.LightColor, out var r, out var g, out var b, out _)
                ? new Color(r, g, b, 1f)
                : Color.White;
        set
        {
            if (Host is null ||
                !Host.TryGetEntityVector(Handle, EntityVectorProperty.LightColor, out _, out _, out _, out var intensity))
                return;
            Host.TrySetEntityVector(Handle, EntityVectorProperty.LightColor, value.R, value.G, value.B, intensity);
        }
    }

    /// <summary>Brightness of the light; 0 turns it off.</summary>
    public float LightIntensity
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.LightColor, out _, out _, out _, out var intensity)
                ? intensity
                : 0f;
        set
        {
            if (Host is null ||
                !Host.TryGetEntityVector(Handle, EntityVectorProperty.LightColor, out var r, out var g, out var b, out _))
                return;
            Host.TrySetEntityVector(Handle, EntityVectorProperty.LightColor, r, g, b, value);
        }
    }

    /// <summary>How far a point or spot light reaches, in meters.</summary>
    public float LightRange
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.LightShape, out var range, out _, out _, out _)
                ? range
                : 0f;
        set
        {
            if (Host is null ||
                !Host.TryGetEntityVector(Handle, EntityVectorProperty.LightShape, out _, out var inner, out var outer, out _))
                return;
            Host.TrySetEntityVector(Handle, EntityVectorProperty.LightShape, value, inner, outer, 0f);
        }
    }

    /// <summary>
    /// Full width of a spot light's beam in degrees. The bright core keeps its
    /// share of the beam.
    /// </summary>
    public float SpotAngle
    {
        get => Host is not null &&
            Host.TryGetEntityVector(Handle, EntityVectorProperty.LightShape, out _, out _, out var outer, out _)
                ? outer
                : 0f;
        set
        {
            if (Host is null ||
                !Host.TryGetEntityVector(Handle, EntityVectorProperty.LightShape, out var range, out var inner, out var outer, out _) ||
                outer <= 0f)
                return;
            Host.TrySetEntityVector(Handle, EntityVectorProperty.LightShape, range, inner * (value / outer), value, 0f);
        }
    }

    /// <summary>Moves the object by the given distance in world space.</summary>
    public void Move(float x, float y, float z) => Move(new Vector3(x, y, z));

    /// <summary>Moves the object by <paramref name="offset"/> in world space.</summary>
    public void Move(Vector3 offset)
    {
        if (TryGetPosition(out var p)) TrySetPosition(p.X + offset.X, p.Y + offset.Y, p.Z + offset.Z);
    }

    /// <summary>Turns the object by the given degrees around its own axes.</summary>
    public void Rotate(float x, float y, float z)
    {
        if (Host is null ||
            !Host.TryGetEntityVector(Handle, EntityVectorProperty.Rotation, out var qx, out var qy, out var qz, out var qw))
            return;
        var q = Rotations.Multiply((qx, qy, qz, qw), Rotations.FromEuler(new Vector3(x, y, z)));
        Host.TrySetEntityVector(Handle, EntityVectorProperty.Rotation, q.X, q.Y, q.Z, q.W);
    }

    /// <summary>Removes the object from the game.</summary>
    public void Destroy() => Host?.TryDestroyEntity(Handle);

    /// <summary>The direction the object faces, as a unit vector in world space.</summary>
    public Vector3 Forward
    {
        get
        {
            // The stored rotation turns (0, 0, -1) straight away, without a
            // trip through Euler angles: the same direction, several times faster.
            if (Host is null ||
                !Host.TryGetEntityVector(Handle, EntityVectorProperty.Rotation, out var x, out var y, out var z, out var w))
                return new Vector3(0, 0, -1);
            var length = x * x + y * y + z * z + w * w;
            if (length <= 0f) return new Vector3(0, 0, -1);
            var scale = 2f / length;
            return new Vector3(-(x * z + w * y) * scale, -(y * z - w * x) * scale, (x * x + y * y) * scale - 1f);
        }
    }

    /// <summary>Turns the object so it faces the point (x, y, z), keeping it upright.</summary>
    [SagaBlock("look at the point right {x} up {y} back {z}")]
    public void LookAt(float x, float y, float z) => LookAt(new Vector3(x, y, z));

    /// <summary>Turns the object so it faces <paramref name="target"/>, keeping it upright.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void LookAt(Vector3 target)
    {
        if (!TryGetPosition(out var p)) return;
        var dx = target.X - p.X;
        var dy = target.Y - p.Y;
        var dz = target.Z - p.Z;
        var flat = MathF.Sqrt(dx * dx + dz * dz);
        if (flat < 1e-6f && MathF.Abs(dy) < 1e-6f) return;
        const float toDegrees = 180f / MathF.PI;
        var current = Rotation;
        Rotation = new Vector3(MathF.Atan2(dy, flat) * toDegrees,
            flat < 1e-6f ? current.Y : MathF.Atan2(-dx, -dz) * toDegrees, 0f);
    }

    /// <summary>Moves toward (x, y, z) by at most <paramref name="maxDistance"/> and stops on arrival.</summary>
    [SagaBlock("move toward right {x} up {y} back {z} at most {maxDistance} meters")]
    public void MoveTowards(float x, float y, float z, float maxDistance)
    {
        if (!TryGetPosition(out var p)) return;
        var offset = new Vector3(x - p.X, y - p.Y, z - p.Z);
        var distance = offset.Length;
        if (distance <= maxDistance || distance < 1e-6f)
        {
            TrySetPosition(x, y, z);
            return;
        }
        var step = offset * (MathF.Max(maxDistance, 0f) / distance);
        TrySetPosition(p.X + step.X, p.Y + step.Y, p.Z + step.Z);
    }

    /// <summary>Meters between this object and <paramref name="other"/>; infinity when either is gone.</summary>
    public float DistanceTo(GameObject other)
    {
        if (!other.IsValid || !other.Exists || !TryGetPosition(out var p) || !other.TryGetPosition(out var q))
            return float.PositiveInfinity;
        return Vector3.Distance(new Vector3(p.X, p.Y, p.Z), new Vector3(q.X, q.Y, q.Z));
    }

    /// <summary>Whether <paramref name="other"/> is a different object within <paramref name="distance"/> meters of this one.</summary>
    public bool IsNear(GameObject other, float distance) =>
        other.IsValid && other.Handle != Handle && DistanceTo(other) <= distance;

    /// <summary>Writes the position straight to the engine and reports whether it worked.</summary>
    /// <remarks>Go to (<c>Self.Position = …</c>) makes this same call, so it has no block of its own.</remarks>
    public bool TrySetPosition(float x, float y, float z)
    {
        return Host is not null && Host.TrySetPosition(Handle, x, y, z);
    }

    public bool TryGetPosition(out ScriptVector3 position)
    {
        position = default;
        if (Host is null)
        {
            return false;
        }

        return Host.TryGetPosition(Handle, out position);
    }

    public bool TrySetActive(bool active) =>
        Host is not null && Host.TrySetEntityActive(Handle, active);

    /// <summary>Requests use of a replicated object. True means sent. The server decides the outcome.</summary>
    [SagaBlock("ask to use this object", Category = "Multiplayer",
        Description = "Asks the server to use this object. Wait for the replicated change.")]
    public bool RequestUse() => Handle != 0 && Host is not null && Host.RequestUse(Handle);

    /// <summary>
    /// Plays the sound event <paramref name="soundEvent"/> from one of the
    /// project's sound banks at this object, so it is louder nearby and comes
    /// from its side. A sound that keeps playing follows the object. Returns
    /// the playing sound, which <see cref="ScriptSound.Stop"/> can stop, or 0
    /// when there is no such event or the game has no sound.
    /// </summary>
    public int PlaySound(string soundEvent) =>
        Handle != 0 && Host is not null &&
        Host.Sound(SoundOperation.PlayAt, soundEvent, Handle, 0, out var play) ? play : 0;

    /// <summary>
    /// Plays the clip <paramref name="clip"/> of this object's sprite
    /// or character animation, such as "attack", at <paramref name="speed"/> (1
    /// plays it as made, 2 twice as fast). A clip that does not loop plays once, then
    /// the animation chooses its clip again, by how the object moves when it
    /// follows motion. A clip that loops plays until
    /// <see cref="StopAnimation"/>. Playing the clip that already plays only
    /// changes its speed, so this can be called every update. False when the
    /// object has no such clip.
    /// </summary>
    public bool PlayAnimation(string clip, float speed = 1F) =>
        Handle != 0 && Host is not null && speed > 0F && speed <= 10F &&
        Host.Animation(AnimationOperation.Play, Handle, clip, speed, out var played) && played != 0;

    /// <summary>Lets the animation choose its clip again after <see cref="PlayAnimation"/>.</summary>
    public void StopAnimation()
    {
        if (Handle != 0 && Host is not null) Host.Animation(AnimationOperation.Stop, Handle, "", 1, out _);
    }

    /// <summary>Whether <paramref name="clip"/> is the clip this object shows now.</summary>
    public bool IsPlayingAnimation(string clip) =>
        Handle != 0 && Host is not null &&
        Host.Animation(AnimationOperation.IsPlaying, Handle, clip, 1, out var playing) && playing != 0;

    /// <summary>The frame of the clip this object shows now, from 1; 0 before one shows.</summary>
    public int AnimationFrame =>
        Handle != 0 && Host is not null &&
        Host.Animation(AnimationOperation.Frame, Handle, "", 1, out var frame) ? frame : 0;

    /// <summary>
    /// True once each time this object's animation showed a frame marked with
    /// the event <paramref name="name"/>, such as "hit" on the frame a sword
    /// lands. Ask in every update: an event nobody asks for is forgotten
    /// after a while.
    /// </summary>
    public bool AnimationEvent(string name) =>
        Handle != 0 && Host is not null &&
        Host.Animation(AnimationOperation.TakeEvent, Handle, name, 1, out var happened) && happened != 0;

    public bool TryGetActive(out bool active)
    {
        active = false;
        return Host is not null && Host.TryGetEntityActive(Handle, out active);
    }

    /// <summary>
    /// False once the object has been removed, whoever removed it. Unlike
    /// IsValid, this asks the engine.
    /// </summary>
    public bool Exists => IsValid && Host!.EntityExists(Handle);

    /// <summary>
    /// A copy of this object and its children, with the same position, look,
    /// collider, body and behavior. The copy's behavior starts (OnCreate,
    /// OnStart) before the next frame. Invalid when this object is gone.
    /// </summary>
    public GameObject Clone() =>
        IsValid && Host!.TryCloneEntity(Handle, out var copy) ? new GameObject(Host, copy) : Invalid;

    /// <summary>True when both name the same object in the scene.</summary>
    public bool Is(GameObject other) => IsValid && other is not null && Handle == other.Handle;

    /// <summary>
    /// True when this is the object with the scene id <paramref name="stableEntityId"/>;
    /// in OnTouch: <c>if (other.Is("Coin"))</c>.
    /// </summary>
    public bool Is(string stableEntityId) =>
        IsValid && Host!.TryFindEntity(stableEntityId, out var handle) && handle == Handle;

    /// <summary>
    /// Whether this object's collider touches <paramref name="other"/>'s:
    /// they overlap or their surfaces meet, whatever moves them.
    /// </summary>
    public bool IsTouching(GameObject other)
    {
        if (!IsValid || other is null || !other.IsValid || other.Handle == Handle || !other.Exists) return false;
        Span<long> buffer = stackalloc long[32];
        var count = TouchingHandles(ref buffer);
        for (var i = 0; i < count; ++i)
            if (buffer[i] == other.Handle) return true;
        return false;
    }

    /// <summary>The objects whose colliders touch this object's collider now.</summary>
    public IReadOnlyList<GameObject> Touching()
    {
        Span<long> buffer = stackalloc long[32];
        var count = TouchingHandles(ref buffer);
        var objects = new GameObject[count];
        for (var i = 0; i < count; ++i) objects[i] = new GameObject(Host, buffer[i]);
        return objects;
    }

    /// <summary>
    /// Fills <paramref name="buffer"/> with the handles this object touches,
    /// growing it when needed, and returns how many there are; 0 on failure.
    /// </summary>
    internal int TouchingHandles(ref Span<long> buffer)
    {
        if (Host is null || Handle == 0) return 0;
        var total = Host.GetTouching(Handle, buffer);
        if (total > buffer.Length)
        {
            buffer = new long[total];
            total = Host.GetTouching(Handle, buffer);
        }
        return System.Math.Clamp(total, 0, buffer.Length);
    }

    internal GameObject Other(long handle) => new(Host, handle);

    internal static GameObject Invalid { get; } = new(null, 0);

    internal long EntityHandle => Handle;

    internal NativeScriptHost? Host { get; }
    private long Handle { get; }
}

public sealed class ScriptLogger
{
    internal ScriptLogger(NativeScriptHost? host)
    {
        Host = host;
    }

    public void Info(string message)
    {
        Host?.Log(ScriptLogLevel.Info, message);
    }

    /// <summary>Writes a warning to the console.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void Warn(string message)
    {
        Host?.Log(ScriptLogLevel.Warn, message);
    }

    /// <summary>Writes an error to the console.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void Error(string message)
    {
        Host?.Log(ScriptLogLevel.Error, message);
    }

    private NativeScriptHost? Host { get; }
}

internal enum ScriptLogLevel
{
    Info = 0,
    Warn = 1,
    Error = 2,
}

internal static class NativeCallbackStatus
{
    public const int Ok = 0;
}

[StructLayout(LayoutKind.Sequential)]
public unsafe struct NativeCallbackTable
{
    // Calls marked SuppressGCTransition are the per-frame hot path: transform,
    // state, input and configuration. Their native side is short, never blocks
    // and never calls back into managed code, so the runtime can skip the
    // managed-to-native mode switch, which costs more than the call itself.
    // Log, entity creation, lookup and destruction, activation, exit and the
    // batch calls keep the full transition because their native side may do
    // arbitrary work or run long.
    public int Version;
    public delegate* unmanaged[Cdecl]<long, int, byte*, int> Log;
    public delegate* unmanaged[Cdecl]<long, byte*, long*, int> CreateEntity;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float, float, float, int> SetPosition;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, float*, float*, float*, int> GetPosition;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int*, int> GetStateBool;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int, int*, int> AddStateInt32;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int, int> SetStateBool;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, byte*, int> SetStateString;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, int> StatePortAvailable;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int*, int> GetConfigurationInt32;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, double*, int> GetConfigurationDouble;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, byte*, int, int> GetConfigurationString;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int, int*, int> QueryInput;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, double*, int> GetInputValue;
    public delegate* unmanaged[Cdecl]<long, byte*, long*, int> FindEntity;
    public delegate* unmanaged[Cdecl]<long, long, int, int> SetEntityActive;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int*, int> GetEntityActive;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int*, int> GetStateInt32;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, double*, int> GetStateDouble;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, byte*, int, int> GetStateString;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int, int> SetStateInt32;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, double, int> SetStateDouble;
    public delegate* unmanaged[Cdecl]<long, int> RequestExit;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int, float, float, float, float, int> SetEntityVector;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int, float*, int> GetEntityVector;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int, int> SetEntityVisible;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, int*, int> GetEntityVisible;
    public delegate* unmanaged[Cdecl]<long, long, int> DestroyEntity;
    public delegate* unmanaged[Cdecl]<long, byte*, int, long, int, long*, int, int*, int> QueryEntities;
    public delegate* unmanaged[Cdecl]<long, long*, int, float*, int> GetEntityPositions;
    public delegate* unmanaged[Cdecl]<long, long*, int, float*, int> SetEntityPositions;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, float*, float, long, long*, float*, int> Raycast;

    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, float*, int> GetInputVector;
    // Profile changes can perform file I/O, so this callback needs a normal GC transition.
    public delegate* unmanaged[Cdecl]<long, int, byte*, byte*, byte*, byte*, byte*, int, int*, int> InputProfile;

    public delegate* unmanaged[Cdecl]<long, long, int, int> MatchesEntity;
    public delegate* unmanaged[Cdecl]<long, long, long*, int> GetParent;
    public delegate* unmanaged[Cdecl]<long, long, float*, float*, float*, int> GetWorldPosition;

    public delegate* unmanaged[Cdecl]<long, long, long*, int, int*, int> GetTouching;
    public delegate* unmanaged[Cdecl]<long, long, long*, int> CloneEntity;
    public delegate* unmanaged[Cdecl]<long, long, int*, int> EntityExists;
    public delegate* unmanaged[Cdecl]<long, long, float, float, float, float*, int*, int> MoveCharacter;

    public delegate* unmanaged[Cdecl]<long, long, int> RequestUse;
    // Multiplayer. Without a network session the game is single player:
    // offline role, no players, nothing sent and no events.
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, int*, uint*, int> NetInfo;
    public delegate* unmanaged[Cdecl]<long, uint*, int, int*, int> NetPlayers;
    public delegate* unmanaged[Cdecl]<long, uint, byte*, int, int> NetPlayerName;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, long, uint*, int> NetOwner;
    public delegate* unmanaged[Cdecl]<long, long, uint, int> NetSetOwner;
    public delegate* unmanaged[Cdecl]<long, uint, int, byte*, int, int, int> NetSend;
    public delegate* unmanaged[Cdecl]<long, int*, uint*, int*, int*, byte*, int, int*, int> NetNextEvent;
    public delegate* unmanaged[Cdecl, SuppressGCTransition]<long, uint, float*, int> NetRoundTrip;

    // Physics package (com.saga.physics). One call serves many bodies, so
    // these keep the full transition: their native side loops.
    public delegate* unmanaged[Cdecl]<long, long*, int, int, float*, int, int*, int> PhysicsApplyBatch;
    public delegate* unmanaged[Cdecl]<long, long*, int, int, float*, int*, int> PhysicsReadBatch;
    public delegate* unmanaged[Cdecl]<long, long, int, int, double*, int> PhysicsBodySetting;
    public delegate* unmanaged[Cdecl]<long, long, int, float*, int> PhysicsForceAtPoint;
    public delegate* unmanaged[Cdecl]<long, float*, uint, long, long*, int, int*, int> PhysicsOverlapSphere;
    public delegate* unmanaged[Cdecl]<long, float*, int, float, uint, long, long*, float*, int*, int> PhysicsRaycastBatch;

    public delegate* unmanaged[Cdecl]<long, int, double, float*, int, int> ReplayPose;
    public delegate* unmanaged[Cdecl]<long, long, int*, int> GetActiveInHierarchy;
    public delegate* unmanaged[Cdecl]<long, long, int*, int> GetVisibleInHierarchy;
    public delegate* unmanaged[Cdecl]<long, byte*, int> LoadScene;

    // Version 19: a sound event by name (operation, entity, play id, result).
    public delegate* unmanaged[Cdecl]<long, byte*, int, long, int, int*, int> Sound;

    // Version 20: the object clicked this frame, or 0.
    public delegate* unmanaged[Cdecl]<long, long*, int> Clicked;

    // Version 21: an object's sprite animation (entity, operation, clip or
    // event name, speed, result).
    public delegate* unmanaged[Cdecl]<long, long, int, byte*, double, int*, int> Animation;

    // Version 22: a request to the camera (entity or 0, operation, four
    // numbers in, four out).
    public delegate* unmanaged[Cdecl]<long, long, int, float*, float*, int> Camera;

    // Version 23: a request to the sound mix (entity or 0, operation, sound,
    // event, eight numbers in, one out).
    public delegate* unmanaged[Cdecl]<long, long, int, int, byte*, float*, double*, int> Mix;

    // Version 24: change or read the scene clock.
    public delegate* unmanaged[Cdecl]<long, int, double, double*, int> Clock;

    // Version 25: a request to the graphics (entity or 0, operation, volume,
    // four numbers in, a look's values and weights with how many there are,
    // four numbers out).
    public delegate* unmanaged[Cdecl]<long, long, int, int, float*, float*, float*, int, float*, int> Graphics;

    // Version 26: a request about the scenes inside this one (operation, id of
    // an open scene, scene name, argument, answer).
    public delegate* unmanaged[Cdecl]<long, int, long, byte*, double, double*, int> Subscene;

    // Version 27: source, count, visual-only, first handle and subtree width.
    public delegate* unmanaged[Cdecl]<long, long, int, int, long*, int*, int> CloneBatch;

    /// <summary>Layout version shared with the native host.</summary>
    public const int CurrentVersion = 27;
}

/// <summary>What a batch physics call does; matches the native PhysicsBatchKind.</summary>
internal enum PhysicsBatchKind
{
    SetVelocity = 0,
    SetAngularVelocity = 1,
    Force = 2,
    Impulse = 3,
    Torque = 4,
}

/// <summary>Body settings; matches the native ScriptBodySetting.</summary>
internal enum BodySetting
{
    GravityScale = 0,
    Frozen = 1,
    Asleep = 2,
    Layers = 3,
    CollidesWith = 4,
    Mass = 5,
    Grounded = 6,
}

/// <summary>Four-float entity properties; matches the native EntityVectorProperty.</summary>
internal enum EntityVectorProperty
{
    Rotation = 1,
    Scale = 2,
    Color = 3,
    Velocity = 4,
    AngularVelocity = 5,
    Force = 6,
    Impulse = 7,
    Torque = 8,
    LightColor = 9,
    LightShape = 10,
}

/// <summary>
/// A string passed to native code as null-terminated UTF-8. Short strings are
/// encoded into caller stack memory and long ones into a pooled buffer, so a
/// call allocates no managed memory.
/// </summary>
internal ref struct Utf8Argument
{
    public const int StackBytes = 256;

    private byte[]? rented;

    public Utf8Argument(string? value, Span<byte> scratch)
    {
        value ??= string.Empty;
        var needed = Encoding.UTF8.GetMaxByteCount(value.Length) + 1;
        if (needed > scratch.Length)
        {
            needed = Encoding.UTF8.GetByteCount(value) + 1;
        }

        Span<byte> target;
        if (needed <= scratch.Length)
        {
            target = scratch;
        }
        else
        {
            rented = System.Buffers.ArrayPool<byte>.Shared.Rent(needed);
            target = rented;
        }

        var count = Encoding.UTF8.GetBytes(value, target);
        target[count] = 0;
        Bytes = target[..(count + 1)];
    }

    public Span<byte> Bytes { get; }

    public void Dispose()
    {
        if (rented is not null)
        {
            System.Buffers.ArrayPool<byte>.Shared.Return(rented);
            rented = null;
        }
    }
}

internal unsafe sealed class NativeScriptHost
{
    private const int StringResultBytes = 4096;

    public NativeScriptHost(long contextHandle, NativeCallbackTable callbacks)
    {
        ContextHandle = contextHandle;
        Callbacks = callbacks;
    }

    public bool TryCreateEntity(string name, out long entityHandle)
    {
        entityHandle = 0;
        if (Callbacks.CreateEntity == null)
        {
            return false;
        }

        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(name, scratch);
        var handle = 0L;
        fixed (byte* namePointer = argument.Bytes)
        {
            var status = Callbacks.CreateEntity(ContextHandle, namePointer, &handle);
            entityHandle = handle;
            return status == NativeCallbackStatus.Ok && entityHandle != 0;
        }
    }

    public bool TryFindEntity(string stableEntityId, out long entityHandle)
    {
        entityHandle = 0;
        if (Callbacks.FindEntity == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(stableEntityId, scratch);
        var handle = 0L;
        fixed (byte* pointer = argument.Bytes)
        {
            var status = Callbacks.FindEntity(ContextHandle, pointer, &handle);
            entityHandle = handle;
            return status == NativeCallbackStatus.Ok && entityHandle != 0;
        }
    }

    public bool TrySetPosition(long entityHandle, float x, float y, float z)
    {
        return Callbacks.SetPosition != null &&
            Callbacks.SetPosition(ContextHandle, entityHandle, x, y, z) ==
                NativeCallbackStatus.Ok;
    }

    public bool TryGetPosition(long entityHandle, out ScriptVector3 position)
    {
        position = default;
        if (Callbacks.GetPosition == null)
        {
            return false;
        }

        var x = 0.0F;
        var y = 0.0F;
        var z = 0.0F;
        var status = Callbacks.GetPosition(ContextHandle, entityHandle, &x, &y, &z);
        if (status != NativeCallbackStatus.Ok)
        {
            return false;
        }

        position = new ScriptVector3(x, y, z);
        return true;
    }

    public bool TryGetBool(string key, out bool value)
    {
        value = false;
        if (Callbacks.GetStateBool == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        var raw = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            var status = Callbacks.GetStateBool(ContextHandle, pointer, &raw);
            value = raw != 0;
            return status == NativeCallbackStatus.Ok;
        }
    }

    public bool TryGetInt32(string key, out int value) =>
        TryGetInt32(Callbacks.GetStateInt32, key, out value);

    public bool TryGetDouble(string key, out double value) =>
        TryGetDouble(Callbacks.GetStateDouble, key, out value);

    public bool TryGetString(string key, out string value) =>
        TryGetString(Callbacks.GetStateString, key, out value);

    public bool StatePortAvailable() =>
        Callbacks.StatePortAvailable != null && Callbacks.StatePortAvailable(ContextHandle) != 0;

    public bool TryAddInt32(string key, int delta, out int value)
    {
        value = 0;
        if (Callbacks.AddStateInt32 == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        var updated = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            var status = Callbacks.AddStateInt32(ContextHandle, pointer, delta, &updated);
            value = updated;
            return status == NativeCallbackStatus.Ok;
        }
    }

    public bool TrySetBool(string key, bool value)
    {
        if (Callbacks.SetStateBool == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        fixed (byte* pointer = argument.Bytes)
        {
            return Callbacks.SetStateBool(ContextHandle, pointer, value ? 1 : 0) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TrySetInt32(string key, int value)
    {
        if (Callbacks.SetStateInt32 == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        fixed (byte* pointer = argument.Bytes)
        {
            return Callbacks.SetStateInt32(ContextHandle, pointer, value) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TrySetDouble(string key, double value)
    {
        if (Callbacks.SetStateDouble == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        fixed (byte* pointer = argument.Bytes)
        {
            return Callbacks.SetStateDouble(ContextHandle, pointer, value) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TrySetString(string key, string value)
    {
        if (Callbacks.SetStateString == null) return false;
        Span<byte> keyScratch = stackalloc byte[Utf8Argument.StackBytes];
        Span<byte> valueScratch = stackalloc byte[Utf8Argument.StackBytes];
        using var keyArgument = new Utf8Argument(key, keyScratch);
        using var valueArgument = new Utf8Argument(value, valueScratch);
        fixed (byte* keyPointer = keyArgument.Bytes)
        fixed (byte* valuePointer = valueArgument.Bytes)
        {
            return Callbacks.SetStateString(ContextHandle, keyPointer, valuePointer) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TryGetConfigurationInt32(string key, out int value) =>
        TryGetInt32(Callbacks.GetConfigurationInt32, key, out value);

    public bool TryGetConfigurationDouble(string key, out double value) =>
        TryGetDouble(Callbacks.GetConfigurationDouble, key, out value);

    public bool TryGetConfigurationString(string key, out string value) =>
        TryGetString(Callbacks.GetConfigurationString, key, out value);

    public bool QueryInput(string actionId, LogicalInputState state) =>
        InputOperation(actionId, (int)state);

    internal bool InputOperation(string actionId, int operation)
    {
        if (Callbacks.QueryInput == null || string.IsNullOrEmpty(actionId) || actionId.Contains('\0'))
            return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(actionId, scratch);
        var result = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            return Callbacks.QueryInput(
                ContextHandle, pointer, operation, &result) == NativeCallbackStatus.Ok &&
                result != 0;
        }
    }

    public bool TryGetInputValue(string actionId, out double value)
    {
        value = default;
        return !string.IsNullOrEmpty(actionId) && !actionId.Contains('\0') &&
            TryGetDouble(Callbacks.GetInputValue, actionId, out value);
    }

    public (InputProfileStatus, string) InputProfile(InputProfileOperation op, string action,
        string device, string original, string value)
    {
        static bool Invalid(string s) => s is null || s.Length > 1024 || s.Contains('\0');
        if (Callbacks.InputProfile == null || Invalid(action) || Invalid(device) || Invalid(original) || Invalid(value))
            return (InputProfileStatus.Unavailable, "");
        using var a = new Utf8Argument(action, stackalloc byte[Utf8Argument.StackBytes]);
        using var d = new Utf8Argument(device, stackalloc byte[Utf8Argument.StackBytes]);
        using var o = new Utf8Argument(original, stackalloc byte[Utf8Argument.StackBytes]);
        using var v = new Utf8Argument(value, stackalloc byte[Utf8Argument.StackBytes]);
        byte* output = stackalloc byte[128];
        int status;
        fixed (byte* pa = a.Bytes, pd = d.Bytes, po = o.Bytes, pv = v.Bytes)
        {
            if (Callbacks.InputProfile(ContextHandle, (int)op, pa, pd, po, pv, output, 128, &status)
                != NativeCallbackStatus.Ok) return (InputProfileStatus.Unavailable, "");
        }
        return ((InputProfileStatus)status, Marshal.PtrToStringUTF8((nint)output) ?? "");
    }

    public bool TryGetInputVector(string actionId, out System.Numerics.Vector2 result)
    {
        result = default;
        if (Callbacks.GetInputVector == null || string.IsNullOrEmpty(actionId) || actionId.Contains('\0'))
            return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(actionId, scratch);
        float* values = stackalloc float[2];
        fixed (byte* pointer = argument.Bytes)
        {
            if (Callbacks.GetInputVector(ContextHandle, pointer, values) != NativeCallbackStatus.Ok)
                return false;
        }
        result = new(values[0], values[1]);
        return true;
    }

    public bool TrySetEntityActive(long entityHandle, bool active) =>
        Callbacks.SetEntityActive != null &&
        Callbacks.SetEntityActive(ContextHandle, entityHandle, active ? 1 : 0) ==
            NativeCallbackStatus.Ok;

    public bool TryGetEntityActive(long entityHandle, out bool active)
    {
        active = false;
        if (Callbacks.GetEntityActive == null) return false;
        var result = 0;
        var status = Callbacks.GetEntityActive(ContextHandle, entityHandle, &result);
        active = result != 0;
        return status == NativeCallbackStatus.Ok;
    }

    public bool IsActiveInHierarchy(long entity)
    {
        int value = 0;
        return Callbacks.GetActiveInHierarchy != null &&
            Callbacks.GetActiveInHierarchy(ContextHandle, entity, &value) == NativeCallbackStatus.Ok &&
            value != 0;
    }

    public bool IsVisibleInHierarchy(long entity)
    {
        int value = 0;
        return Callbacks.GetVisibleInHierarchy != null &&
            Callbacks.GetVisibleInHierarchy(ContextHandle, entity, &value) == NativeCallbackStatus.Ok &&
            value != 0;
    }

    public bool TrySetEntityVector(long entityHandle, EntityVectorProperty property,
        float x, float y, float z, float w) =>
        Callbacks.SetEntityVector != null &&
        Callbacks.SetEntityVector(ContextHandle, entityHandle, (int)property, x, y, z, w) ==
            NativeCallbackStatus.Ok;

    public bool TryGetEntityVector(long entityHandle, EntityVectorProperty property,
        out float x, out float y, out float z, out float w)
    {
        x = y = z = w = 0;
        if (Callbacks.GetEntityVector == null) return false;
        var values = stackalloc float[4];
        var status = Callbacks.GetEntityVector(ContextHandle, entityHandle, (int)property, values);
        if (status != NativeCallbackStatus.Ok) return false;
        x = values[0];
        y = values[1];
        z = values[2];
        w = values[3];
        return true;
    }

    /// <summary>Closest collider along the ray; false on a miss or a failure.</summary>
    public bool TryRaycast(Vector3 origin, Vector3 direction, float maxDistance, long ignoreEntity,
        out long hitEntity, out Vector3 point, out Vector3 normal, out float distance)
    {
        hitEntity = 0;
        point = normal = default;
        distance = 0;
        if (Callbacks.Raycast == null) return false;
        var ray = stackalloc float[6] { origin.X, origin.Y, origin.Z, direction.X, direction.Y, direction.Z };
        var values = stackalloc float[7];
        var entity = 0L;
        if (Callbacks.Raycast(ContextHandle, ray, maxDistance, ignoreEntity, &entity, values) !=
                NativeCallbackStatus.Ok || entity == 0)
            return false;
        hitEntity = entity;
        point = new Vector3(values[0], values[1], values[2]);
        normal = new Vector3(values[3], values[4], values[5]);
        distance = values[6];
        return true;
    }

    public bool TrySetEntityVisible(long entityHandle, bool visible) =>
        Callbacks.SetEntityVisible != null &&
        Callbacks.SetEntityVisible(ContextHandle, entityHandle, visible ? 1 : 0) ==
            NativeCallbackStatus.Ok;

    public bool TryGetEntityVisible(long entityHandle, out bool visible)
    {
        visible = false;
        if (Callbacks.GetEntityVisible == null) return false;
        var result = 0;
        var status = Callbacks.GetEntityVisible(ContextHandle, entityHandle, &result);
        visible = result != 0;
        return status == NativeCallbackStatus.Ok;
    }

    public bool MatchesEntity(long entity, int mask) =>
        Callbacks.MatchesEntity != null &&
        Callbacks.MatchesEntity(ContextHandle, entity, mask) == NativeCallbackStatus.Ok;

    public bool TryGetParent(long entity, out long parent) =>
        TryReadParent(entity, out parent) && parent != 0;

    internal bool TryReadParent(long entity, out long parent)
    {
        long handle = 0;
        var ok = Callbacks.GetParent != null &&
            Callbacks.GetParent(ContextHandle, entity, &handle) == NativeCallbackStatus.Ok;
        parent = handle;
        return ok;
    }

    public bool TryGetWorldPosition(long entity, out Vector3 position)
    {
        float x = 0, y = 0, z = 0;
        var ok = Callbacks.GetWorldPosition != null &&
            Callbacks.GetWorldPosition(ContextHandle, entity, &x, &y, &z) == NativeCallbackStatus.Ok;
        position = new Vector3(x, y, z);
        return ok;
    }

    public bool TryCloneBatch(long source, int count, bool visual, out long first, out int width)
    {
        long handle = 0;
        int stride = 0;
        bool ok = Callbacks.CloneBatch != null &&
            Callbacks.CloneBatch(ContextHandle, source, count, visual ? 1 : 0, &handle, &stride)
                == NativeCallbackStatus.Ok;
        first = handle;
        width = stride;
        return ok && handle > 0 && stride is > 0 and <= 512;
    }

    public bool TryCloneEntity(long entityHandle, out long copyHandle)
    {
        copyHandle = 0;
        if (Callbacks.CloneEntity == null) return false;
        var copy = 0L;
        var status = Callbacks.CloneEntity(ContextHandle, entityHandle, &copy);
        copyHandle = copy;
        return status == NativeCallbackStatus.Ok && copy != 0;
    }

    public bool TryMoveCharacter(long entityHandle, Vector3 displacement, out CharacterMove move)
    {
        move = default;
        if (Callbacks.MoveCharacter == null) return false;
        var values = stackalloc float[6];
        var flags = 0;
        if (Callbacks.MoveCharacter(ContextHandle, entityHandle, displacement.X, displacement.Y, displacement.Z,
                values, &flags) != NativeCallbackStatus.Ok)
            return false;
        move = new CharacterMove(new Vector3(values[0], values[1], values[2]), (flags & 1) != 0,
            new Vector3(values[3], values[4], values[5]), (flags & 2) != 0, (flags & 4) != 0)
            { Crushed = (flags & 8) != 0 };
        return true;
    }

    /// <summary>Whether the entity still exists; true when the host cannot tell.</summary>
    public bool EntityExists(long entityHandle)
    {
        if (Callbacks.EntityExists == null) return true;
        var exists = 0;
        return Callbacks.EntityExists(ContextHandle, entityHandle, &exists) != NativeCallbackStatus.Ok ||
            exists != 0;
    }

    public int GetTouching(long entityHandle, Span<long> entities)
    {
        if (Callbacks.GetTouching == null) return -1;
        var total = 0;
        fixed (long* buffer = entities)
        {
            return Callbacks.GetTouching(ContextHandle, entityHandle, buffer, entities.Length, &total) ==
                NativeCallbackStatus.Ok ? total : -1;
        }
    }

    public int QueryEntities(byte[]? classNameUtf8, int mask, long root, HierarchyQueryFlags flags, Span<long> entities)
    {
        if (Callbacks.QueryEntities == null) return -1;
        var total = 0;
        fixed (byte* name = classNameUtf8)
        fixed (long* buffer = entities)
        {
            return Callbacks.QueryEntities(ContextHandle, name, mask, root, (int)flags,
                buffer, entities.Length, &total) ==
                NativeCallbackStatus.Ok ? total : -1;
        }
    }

    public bool TryGetEntityPositions(ReadOnlySpan<long> entities, Span<Vector3> positions)
    {
        if (Callbacks.GetEntityPositions == null || positions.Length < entities.Length) return false;
        fixed (long* handles = entities)
        fixed (Vector3* values = positions)
        {
            return Callbacks.GetEntityPositions(ContextHandle, handles, entities.Length, (float*)values) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TrySetEntityPositions(ReadOnlySpan<long> entities, ReadOnlySpan<Vector3> positions)
    {
        if (Callbacks.SetEntityPositions == null || positions.Length < entities.Length) return false;
        fixed (long* handles = entities)
        fixed (Vector3* values = positions)
        {
            return Callbacks.SetEntityPositions(ContextHandle, handles, entities.Length, (float*)values) ==
                NativeCallbackStatus.Ok;
        }
    }

    public bool TryDestroyEntity(long entityHandle) =>
        Callbacks.DestroyEntity != null &&
        Callbacks.DestroyEntity(ContextHandle, entityHandle) == NativeCallbackStatus.Ok;

    public bool RequestUse(long target) =>
        Callbacks.RequestUse != null &&
        Callbacks.RequestUse(ContextHandle, target) == NativeCallbackStatus.Ok;

    public bool Clock(ClockOperation operation, double value, out double result)
    {
        double answer = 0;
        var ok = Callbacks.Clock != null &&
            Callbacks.Clock(ContextHandle, (int)operation, value, &answer) == NativeCallbackStatus.Ok;
        result = answer;
        return ok;
    }

    public bool RequestExit() =>
        Callbacks.RequestExit != null &&
        Callbacks.RequestExit(ContextHandle) == NativeCallbackStatus.Ok;

    /// <summary>
    /// Plays, stops or asks about a sound; <paramref name="soundEvent"/> is used by
    /// the play operations only. Returns the native result, such as a play id.
    /// </summary>
    public bool Sound(SoundOperation operation, string soundEvent, long entity, int play, out int result)
    {
        result = 0;
        if (Callbacks.Sound == null || soundEvent is null || soundEvent.Length > 256 ||
            soundEvent.Contains('\0'))
            return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(soundEvent, scratch);
        var value = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            if (Callbacks.Sound(ContextHandle, pointer, (int)operation, entity, play, &value) !=
                NativeCallbackStatus.Ok)
                return false;
        }
        result = value;
        return true;
    }

    /// <summary>
    /// Plays, stops or asks about an object's sprite animation. Returns the
    /// native result: 1 or 0, or the frame for <see cref="AnimationOperation.Frame"/>.
    /// </summary>
    public bool Animation(AnimationOperation operation, long entity, string name, double speed, out int result)
    {
        result = 0;
        if (Callbacks.Animation == null || name is null || name.Length > 256 || name.Contains('\0'))
            return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(name, scratch);
        var value = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            if (Callbacks.Animation(ContextHandle, entity, (int)operation, pointer, speed, &value) !=
                NativeCallbackStatus.Ok)
                return false;
        }
        result = value;
        return true;
    }

    /// <summary>One request to the camera; false when the engine did not take it.</summary>
    public bool Camera(CameraOperation operation, long entity, float a, float b, float c, out CameraAnswer answer)
    {
        answer = new CameraAnswer(0, 0, 0, 1);
        if (Callbacks.Camera == null) return false;
        var values = stackalloc float[4] { a, b, c, 0 };
        var result = stackalloc float[4];
        if (Callbacks.Camera(ContextHandle, entity, (int)operation, values, result) != NativeCallbackStatus.Ok)
            return false;
        answer = new CameraAnswer(result[0], result[1], result[2], result[3]);
        return true;
    }

    /// <summary>One request to the sound mix; false when the engine did not take it.</summary>
    public bool Mix(MixOperation operation, long entity, int sound, string soundEvent,
        ReadOnlySpan<float> numbers, out double result)
    {
        result = 0;
        if (Callbacks.Mix == null || soundEvent is null || soundEvent.Length > 256 || soundEvent.Contains('\0'))
            return false;
        var values = stackalloc float[8];
        for (var index = 0; index < 8; index++) values[index] = index < numbers.Length ? numbers[index] : 0;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(soundEvent, scratch);
        double value = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            if (Callbacks.Mix(ContextHandle, entity, (int)operation, sound, pointer, values, &value) !=
                NativeCallbackStatus.Ok)
                return false;
        }
        result = value;
        return true;
    }

    /// <summary>One request to the graphics; false when the engine did not take it.</summary>
    public bool Graphics(GraphicsOperation operation, long entity, int volume, ReadOnlySpan<float> values,
        ReadOnlySpan<float> weights, ReadOnlySpan<float> numbers, out float answer)
    {
        answer = 0;
        if (Callbacks.Graphics == null) return false;
        var input = stackalloc float[4];
        for (var index = 0; index < 4; index++) input[index] = index < numbers.Length ? numbers[index] : 0;
        var output = stackalloc float[4];
        fixed (float* value = values)
        fixed (float* weight = weights)
        {
            if (Callbacks.Graphics(ContextHandle, entity, (int)operation, volume, input, value, weight,
                    values.Length, output) != NativeCallbackStatus.Ok)
                return false;
        }
        answer = output[0];
        return true;
    }

    /// <summary>One request about the scenes inside this one; false when the engine did not take it.</summary>
    public bool Subscene(SubsceneOperation operation, long id, string scene, double value, out double answer)
    {
        answer = 0;
        if (Callbacks.Subscene == null || scene is null || scene.Length > 256 || scene.Contains('\0')) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(scene, scratch);
        double result = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            if (Callbacks.Subscene(ContextHandle, (int)operation, id, pointer, value, &result) !=
                NativeCallbackStatus.Ok)
                return false;
        }
        answer = result;
        return true;
    }

    /// <summary>The object clicked this frame, or 0; 0 also when the host has no clicks.</summary>
    public long ClickedEntity()
    {
        if (Callbacks.Clicked == null) return 0;
        long entity = 0;
        return Callbacks.Clicked(ContextHandle, &entity) == NativeCallbackStatus.Ok ? entity : 0;
    }

    public bool LoadScene(string scene)
    {
        if (Callbacks.LoadScene == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(scene, scratch);
        fixed (byte* pointer = argument.Bytes)
        {
            return Callbacks.LoadScene(ContextHandle, pointer) == NativeCallbackStatus.Ok;
        }
    }

    public void Log(ScriptLogLevel level, string message)
    {
        if (Callbacks.Log == null)
        {
            return;
        }

        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(message, scratch);
        fixed (byte* messagePointer = argument.Bytes)
        {
            _ = Callbacks.Log(ContextHandle, (int)level, messagePointer);
        }
    }

    private bool TryGetInt32(
        delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, int*, int> callback,
        string key,
        out int value)
    {
        value = 0;
        if (callback == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        var result = 0;
        fixed (byte* pointer = argument.Bytes)
        {
            var status = callback(ContextHandle, pointer, &result);
            value = result;
            return status == NativeCallbackStatus.Ok;
        }
    }

    private bool TryGetDouble(
        delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, double*, int> callback,
        string key,
        out double value)
    {
        value = 0;
        if (callback == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        var result = 0.0;
        fixed (byte* pointer = argument.Bytes)
        {
            var status = callback(ContextHandle, pointer, &result);
            value = result;
            return status == NativeCallbackStatus.Ok;
        }
    }

    /// <remarks>The returned string is the one allocation a string read must make.</remarks>
    private bool TryGetString(
        delegate* unmanaged[Cdecl, SuppressGCTransition]<long, byte*, byte*, int, int> callback,
        string key,
        out string value)
    {
        value = string.Empty;
        if (callback == null) return false;
        Span<byte> scratch = stackalloc byte[Utf8Argument.StackBytes];
        using var argument = new Utf8Argument(key, scratch);
        var valueBuffer = System.Buffers.ArrayPool<byte>.Shared.Rent(StringResultBytes);
        try
        {
            fixed (byte* keyPointer = argument.Bytes)
            fixed (byte* valuePointer = valueBuffer)
            {
                if (callback(ContextHandle, keyPointer, valuePointer, StringResultBytes) !=
                    NativeCallbackStatus.Ok) return false;
            }
            var length = Array.IndexOf(valueBuffer, (byte)0, 0, StringResultBytes);
            if (length < 0) return false;
            value = Encoding.UTF8.GetString(valueBuffer, 0, length);
            return true;
        }
        finally
        {
            System.Buffers.ArrayPool<byte>.Shared.Return(valueBuffer);
        }
    }

    internal bool ReplayPose(ReplayOperation operation, double milliseconds, Span<float> pose)
    {
        if (Callbacks.ReplayPose == null) return false;
        fixed (float* data = pose)
            return Callbacks.ReplayPose(ContextHandle, (int)operation, milliseconds, data, pose.Length)
                == NativeCallbackStatus.Ok;
    }

    // ─── Multiplayer ────────────────────────────────────────────────────────

    /// <summary>
    /// Role and local player id; offline with player 0 when the host has no network.
    /// Returns false when the host could not answer yet.
    /// </summary>
    public bool NetInfo(out int role, out uint localPlayer)
    {
        role = 0;
        localPlayer = 0;
        if (Callbacks.NetInfo == null) return true;
        var r = 0;
        var local = 0u;
        if (Callbacks.NetInfo(ContextHandle, &r, &local) != NativeCallbackStatus.Ok) return false;
        role = r;
        localPlayer = local;
        return true;
    }

    /// <summary>Writes the ids of everyone playing into <paramref name="ids"/>; returns how many there are.</summary>
    public int NetPlayers(Span<uint> ids)
    {
        if (Callbacks.NetPlayers == null) return 0;
        var count = 0;
        fixed (uint* buffer = ids)
        {
            return Callbacks.NetPlayers(ContextHandle, buffer, ids.Length, &count) == NativeCallbackStatus.Ok
                ? count : 0;
        }
    }

    public string NetPlayerName(uint player)
    {
        if (Callbacks.NetPlayerName == null) return string.Empty;
        Span<byte> buffer = stackalloc byte[128];
        fixed (byte* pointer = buffer)
        {
            if (Callbacks.NetPlayerName(ContextHandle, player, pointer, buffer.Length) != NativeCallbackStatus.Ok)
                return string.Empty;
        }
        var length = buffer.IndexOf((byte)0);
        return Encoding.UTF8.GetString(length < 0 ? buffer : buffer[..length]);
    }

    public uint NetOwner(long entityHandle)
    {
        if (Callbacks.NetOwner == null) return 0;
        var owner = 0u;
        return Callbacks.NetOwner(ContextHandle, entityHandle, &owner) == NativeCallbackStatus.Ok ? owner : 0;
    }

    public bool NetSetOwner(long entityHandle, uint player) =>
        Callbacks.NetSetOwner != null &&
        Callbacks.NetSetOwner(ContextHandle, entityHandle, player) == NativeCallbackStatus.Ok;

    public bool NetSend(uint to, int channel, ReadOnlySpan<byte> bytes, bool reliable)
    {
        if (Callbacks.NetSend == null) return false;
        fixed (byte* pointer = bytes)
        {
            return Callbacks.NetSend(ContextHandle, to, channel, pointer, bytes.Length, reliable ? 1 : 0) ==
                NativeCallbackStatus.Ok;
        }
    }

    /// <summary>
    /// Takes the next join, leave or message. Returns false when there is none.
    /// A message that does not fit <paramref name="buffer"/> waits; <paramref name="length"/>
    /// then says how big it is and the call returns false with <paramref name="tooSmall"/> set.
    /// </summary>
    public bool NetNextEvent(Span<byte> buffer, out int kind, out uint player, out int channel,
        out bool reliable, out int length, out bool tooSmall)
    {
        kind = 0;
        player = 0;
        channel = 0;
        reliable = false;
        length = 0;
        tooSmall = false;
        if (Callbacks.NetNextEvent == null) return false;
        int k = 0, c = 0, r = 0, n = 0;
        uint p = 0;
        int status;
        fixed (byte* pointer = buffer)
        {
            status = Callbacks.NetNextEvent(ContextHandle, &k, &p, &c, &r, pointer, buffer.Length, &n);
        }
        length = n;
        if (status != NativeCallbackStatus.Ok)
        {
            tooSmall = n > buffer.Length;
            return false;
        }
        kind = k;
        player = p;
        channel = c;
        reliable = r != 0;
        return k != 0;
    }

    public float NetRoundTrip(uint player)
    {
        if (Callbacks.NetRoundTrip == null) return 0f;
        var ms = 0f;
        return Callbacks.NetRoundTrip(ContextHandle, player, &ms) == NativeCallbackStatus.Ok ? ms : 0f;
    }

    // ── Physics package ────────────────────────────────────────────────────

    /// <summary>
    /// Applies one vector to each body, or <paramref name="vectors"/>[i] to
    /// body i; how many bodies took it, -1 when the call failed.
    /// </summary>
    public int PhysicsApply(ReadOnlySpan<long> entities, PhysicsBatchKind kind, ReadOnlySpan<Vector3> vectors,
        bool uniform)
    {
        if (Callbacks.PhysicsApplyBatch == null || vectors.Length < (uniform ? 1 : entities.Length)) return -1;
        var applied = 0;
        fixed (long* handles = entities)
        fixed (Vector3* values = vectors)
        {
            return Callbacks.PhysicsApplyBatch(ContextHandle, handles, entities.Length, (int)kind, (float*)values,
                uniform ? 1 : 0, &applied) == NativeCallbackStatus.Ok ? applied : -1;
        }
    }

    /// <summary>Velocities (angular: radians per second) of the bodies; how many had a body, -1 on failure.</summary>
    public int PhysicsRead(ReadOnlySpan<long> entities, bool angular, Span<Vector3> values)
    {
        if (Callbacks.PhysicsReadBatch == null || values.Length < entities.Length) return -1;
        var found = 0;
        fixed (long* handles = entities)
        fixed (Vector3* output = values)
        {
            return Callbacks.PhysicsReadBatch(ContextHandle, handles, entities.Length, angular ? 1 : 0,
                (float*)output, &found) == NativeCallbackStatus.Ok ? found : -1;
        }
    }

    public bool TryGetBodySetting(long entity, BodySetting setting, out double value)
    {
        value = 0;
        if (Callbacks.PhysicsBodySetting == null) return false;
        var result = 0.0;
        var ok = Callbacks.PhysicsBodySetting(ContextHandle, entity, (int)setting, 0, &result) ==
            NativeCallbackStatus.Ok;
        value = result;
        return ok;
    }

    public bool TrySetBodySetting(long entity, BodySetting setting, double value) =>
        Callbacks.PhysicsBodySetting != null &&
        Callbacks.PhysicsBodySetting(ContextHandle, entity, (int)setting, 1, &value) == NativeCallbackStatus.Ok;

    public bool TryApplyAtPoint(long entity, bool impulse, Vector3 vector, Vector3 point)
    {
        if (Callbacks.PhysicsForceAtPoint == null) return false;
        var values = stackalloc float[6] { vector.X, vector.Y, vector.Z, point.X, point.Y, point.Z };
        return Callbacks.PhysicsForceAtPoint(ContextHandle, entity, impulse ? 1 : 0, values) ==
            NativeCallbackStatus.Ok;
    }

    /// <summary>Bodies overlapping the sphere, written up to the span's length; how many there are, -1 on failure.</summary>
    public int OverlapSphere(Vector3 centre, float radius, uint layers, long ignore, Span<long> entities)
    {
        if (Callbacks.PhysicsOverlapSphere == null) return -1;
        var sphere = stackalloc float[4] { centre.X, centre.Y, centre.Z, radius };
        var total = 0;
        fixed (long* output = entities)
        {
            return Callbacks.PhysicsOverlapSphere(ContextHandle, sphere, layers, ignore, output, entities.Length,
                &total) == NativeCallbackStatus.Ok ? total : -1;
        }
    }

    /// <summary>
    /// One ray per origin; writes per ray the entity hit (0 for a miss) and
    /// seven floats (point, normal, distance). How many hit, -1 on failure.
    /// </summary>
    public int RaycastBatch(ReadOnlySpan<Vector3> origins, ReadOnlySpan<Vector3> directions, float maxDistance,
        uint layers, long ignore, Span<long> hitEntities, Span<float> hitValues)
    {
        var count = origins.Length;
        if (Callbacks.PhysicsRaycastBatch == null || directions.Length < count || hitEntities.Length < count ||
            hitValues.Length < 7 * count)
            return -1;
        var rented = count <= 64 ? null : System.Buffers.ArrayPool<float>.Shared.Rent(6 * count);
        var rays = rented is null ? stackalloc float[6 * count] : rented.AsSpan(0, 6 * count);
        try
        {
            for (var index = 0; index < count; ++index)
            {
                var o = origins[index];
                var d = directions[index];
                rays[6 * index] = o.X;
                rays[6 * index + 1] = o.Y;
                rays[6 * index + 2] = o.Z;
                rays[6 * index + 3] = d.X;
                rays[6 * index + 4] = d.Y;
                rays[6 * index + 5] = d.Z;
            }
            var hits = 0;
            fixed (float* input = rays)
            fixed (long* entities = hitEntities)
            fixed (float* values = hitValues)
            {
                return Callbacks.PhysicsRaycastBatch(ContextHandle, input, count, maxDistance, layers, ignore,
                    entities, values, &hits) == NativeCallbackStatus.Ok ? hits : -1;
            }
        }
        finally
        {
            if (rented is not null) System.Buffers.ArrayPool<float>.Shared.Return(rented);
        }
    }

    // Fields, not auto-properties: a property getter would copy the whole
    // callback table on every engine call.
    private readonly long ContextHandle;
    private readonly NativeCallbackTable Callbacks;
}
