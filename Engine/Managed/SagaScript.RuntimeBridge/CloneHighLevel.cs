// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptClone? clone;
    protected ScriptClone Clone => clone ??= new ScriptClone(this);

    public virtual void OnCloneStart() { }
    public virtual void OnCloneCreated() { }
    public virtual void OnCloneRemoved() { }
    public virtual void OnCloneGroupEmpty() { }
    public virtual void OnCloneSignal() { }

    internal void BindClone()
    {
        if (Session.Clones?.Find(Context.Self.EntityHandle) is not null) _ = Clone;
    }

    private void StartBody()
    {
        if (clone?.IsClone == true) OnCloneStart();
        else OnStart();
    }

    internal void ReleaseClones() => clone?.Detach();
}

/// <summary>Families of independent bodies, visual followers and recorded echoes.</summary>
public sealed partial class ScriptClone
{
    private readonly SagaScript script;
    private readonly CloneScene scene;
    private readonly CloneFamily family;
    private readonly CloneMember? self;
    private readonly List<CloneMember> owned = new();
    private readonly Queue<(CloneMember Item, bool Created)> events = new();
    private readonly Dictionary<string, float> seeds = new(StringComparer.Ordinal);
    private readonly HashSet<string> empty = new(StringComparer.Ordinal);
    private long received;
    private bool detached;
    private double elapsed, deleteAt = double.PositiveInfinity;
    private GameObject Body => script.Context.Self;
    private NativeScriptHost? Host => script.Context.Host;
    private GameObject Object(long handle) => new(Host, handle);

    internal ScriptClone(SagaScript owner)
    {
        script = owner;
        scene = owner.Session.Clones ??= new CloneScene();
        self = scene.Find(Body.EntityHandle);
        family = self?.Family ?? new CloneFamily(Body.EntityHandle);
    }

    public bool IsClone => self != null;
    public int Number => self?.Number ?? 0;
    public int Slot => self?.Slot ?? 0;
    public int Generation => self?.Generation ?? 0;
    public string Group => self?.Group ?? "";
    public GameObject Original => Object(self?.Original ?? Body.EntityHandle);
    public GameObject Source => Object(self?.Source ?? Body.EntityHandle);
    public bool IsControlled => family.Control == Body.EntityHandle;
    public string LastError { get; private set; } = "";
    public GameObject Last { get; private set; } = GameObject.Invalid;
    public int EventNumber { get; private set; }
    public string EventGroup { get; private set; } = "";
    public string LastSignal { get; private set; } = "";

    private static bool Valid(string name) => !string.IsNullOrWhiteSpace(name) && name.Length <= 64;
    private bool Refuse(string why)
    {
        if (LastError != why) script.Context.Log.Warn("Clone: " + why);
        LastError = why;
        return false;
    }

    private bool Make(GameObject source, int count, string group, CloneKind kind, float radius = 0)
    {
        if (detached || Host is not { } host || !Body.IsValid || !source.IsValid)
            return Refuse("The source or its owner is missing.");
        if (NetHub.Instance.CurrentRole != NetRole.Offline)
            return Refuse("Clone groups currently run in offline games.");
        if (!Valid(group) || count is < 1 or > 16 || !float.IsFinite(radius) || radius < 0)
            return Refuse("Use a group name, 1 to 16 members and a non-negative radius.");
        if (Generation >= family.Depth)
            return Refuse("The family reached its generation limit.");
        if (!scene.Fits(host, family, kind, count))
            return Refuse("This group would exceed the family or scene limit.");
        if (!host.TryCloneBatch(source.EntityHandle, count, kind != CloneKind.Body, out var first, out var width))
            return Refuse("The scene cannot fit this whole group in the current step.");

        LastError = "";
        empty.Remove(group);
        int offset = 0;
        foreach (var item in owned)
            if (!item.Removed && item.Group == group) offset = Math.Max(offset, item.Slot);
        var centre = radius > 0 ? source.Position : default;
        for (int i = 0; i < count; ++i)
        {
            var body = Object(first + i * width);
            var item = new CloneMember(body, width, kind, group, family,
                source.EntityHandle, self?.Original ?? source.EntityHandle, Generation + 1, offset + i + 1);
            foreach (var entry in seeds) item.Values.Add(entry.Key, entry.Value);
            scene.Add(item);
            owned.Add(item);
            body.Active = true;
            body.Visible = true;
            if (radius > 0) body.Position = centre + Plane(MathF.Tau * i / count, radius);
            Last = body;
            events.Enqueue((item, true));
        }
        return true;
    }

    [SagaBlock("make one clone of myself", Category = "Game",
        Description = "Starts my copy at When I start as a clone. Its default group is clones.")]
    public void Create() => Make(Body, 1, "clones", CloneKind.Body);

    [SagaBlock("make {count} clones of myself in {group}", Category = "Game")]
    public void CreateMany(int count = 3, string group = "clones") => Make(Body, count, group, CloneKind.Body);

    [SagaBlock("make {count} clones of {target} in {group}", Category = "Game")]
    public void Spawn(string target = "Bee", int count = 3, string group = "clones") =>
        Make(script.Context.World.Find(target), count, group, CloneKind.Body);

    [SagaBlock("make {count} clones in a ring of radius {radius} in {group}", Category = "Game")]
    public void CreateRing(int count = 6, float radius = 2, string group = "clones") =>
        Make(Body, count, group, CloneKind.Body, radius);

    [SagaBlock("allow up to {depth} generations of clones", Category = "Control",
        Description = "Only the original can change the limit. 1 prevents clones from cloning themselves.")]
    public void AllowGenerations(int depth = 2)
    {
        if (IsClone || depth is < 1 or > 3) { Refuse("Only an original can set a depth from 1 to 3."); return; }
        family.Depth = depth;
    }

    [SagaBlock("if I am a clone", Category = "Control")]
    public bool AmClone() => IsClone;

    [SagaBlock("if I belong to clone group {group}", Category = "Control")]
    public bool InGroup(string group = "clones") => IsClone && Group == group;

    [SagaBlock("if clone group {group} is empty", Category = "Control")]
    public bool IsEmpty(string group = "clones") => Count(group) == 0;

    [SagaBlock("if I am clone number {number}", Category = "Control")]
    public bool IsNumber(int number = 1) => IsClone && Number == number;

    public int Count(string group)
    {
        int count = 0;
        foreach (var item in owned)
            if (item.Group == group && Alive(item)) ++count;
        return count;
    }

    private bool Alive(CloneMember item) => !item.Removed && Host?.EntityExists(item.Root) == true;

    private void Remove(CloneMember item)
    {
        if (Alive(item) && Host?.TryDestroyEntity(item.Root) != true) return;
        scene.Forget(item);
    }

    [SagaBlock("delete this clone", Category = "Control",
        Description = "Removes the clone and all its parts. The original is safe.")]
    public void DeleteSelf()
    {
        if (self != null) Remove(self);
    }

    [SagaBlock("delete this clone after {seconds} seconds", Category = "Control")]
    public void DeleteAfter(float seconds = 3)
    {
        if (self == null || !float.IsFinite(seconds) || seconds < 0) return;
        if (seconds == 0) DeleteSelf();
        else deleteAt = elapsed + seconds;
    }

    [SagaBlock("delete group {group} after {seconds} seconds", Category = "Control")]
    public void Expire(string group = "clones", float seconds = 3)
    {
        if (!float.IsFinite(seconds) || seconds < 0) return;
        if (seconds == 0) { Clear(group); return; }
        foreach (var item in owned)
            if (item.Group == group) item.Expires = item.Age + seconds;
    }

    [SagaBlock("delete all my clones in {group}", Category = "Control")]
    public void Clear(string group = "clones")
    {
        foreach (var item in owned)
            if (item.Group == group) Remove(item);
    }

    [SagaBlock("give future clones {key} equal to {value}", Category = "Variables")]
    public void Seed(string key = "health", float value = 10)
    {
        if (Valid(key) && float.IsFinite(value) && (seeds.Count < 32 || seeds.ContainsKey(key))) seeds[key] = value;
    }

    [SagaBlock("set my clone value {key} to {value}", Category = "Variables")]
    public void SetValue(string key = "health", float value = 1)
    {
        if (self != null && Valid(key) && float.IsFinite(value) &&
            (self.Values.Count < 32 || self.Values.ContainsKey(key))) self.Values[key] = value;
    }

    public float Value(string key) => self != null && Valid(key) ? self.Values.GetValueOrDefault(key) : 0;

    [SagaBlock("if my clone value {key} is at least {value}", Category = "Control")]
    public bool HasAtLeast(string key = "health", float value = 1) => Value(key) >= value;

    [SagaBlock("send {message} to {group} with {gap} seconds between members", Category = "Game")]
    public void Send(string group = "clones", string message = "flash", float gap = 0.1f)
    {
        if (!Valid(message) || !float.IsFinite(gap) || gap < 0 || gap > 60) return;
        int i = 0;
        foreach (var item in owned)
        {
            if (item.Kind != CloneKind.Body || item.Group != group || !Alive(item)) continue;
            if (item.Pending.Count < 32) item.Pending.Enqueue((item.Age + gap * i, message));
            ++i;
        }
    }

    [SagaBlock("if the clone signal is {message}", Category = "Control")]
    public bool SignalIs(string message = "flash") => LastSignal == message;

    [SagaBlock("if the clone event is for {group}", Category = "Control")]
    public bool EventIs(string group = "clones") => EventGroup == group;

    [SagaBlock("if I have control", Category = "Control",
        Description = "Put input inside this condition on the original and its clones.")]
    public bool HasControl() => IsControlled;

    [SagaBlock("pass control to the next clone in {group}", Category = "Game")]
    public void TakeNext(string group = "clones")
    {
        long next = family.Owner;
        bool take = family.Control == family.Owner;
        foreach (var item in owned)
        {
            if (!Alive(item) || item.Group != group || item.Kind != CloneKind.Body) continue;
            if (take) { next = item.Root; break; }
            if (item.Root == family.Control) take = true;
        }
        if (!IsClone) family.Control = next;
    }

    [SagaBlock("return control to the original", Category = "Game")]
    public void ReturnControl() => family.Control = family.Owner;

    internal bool BeginStep(float delta)
    {
        elapsed += delta;
        if (self != null)
        {
            if (elapsed + 1e-6 >= deleteAt) DeleteSelf();
            if (!Alive(self)) return false;
            if (received != self.SignalId)
            {
                received = self.SignalId;
                LastSignal = self.Signal;
                script.OnCloneSignal();
            }
        }
        for (int i = owned.Count - 1; i >= 0; --i)
        {
            var item = owned[i];
            item.Age += delta;
            if (item.Age + 1e-6 >= item.Expires) Remove(item);
            if (!Alive(item))
            {
                scene.Forget(item);
                owned.RemoveAt(i);
                events.Enqueue((item, false));
                if (Count(item.Group) == 0) empty.Add(item.Group);
                continue;
            }
            // A sensor or a branch inside OnUpdate sees this tick's pose.
            if (item.Kind == CloneKind.Echo) ShowEcho(item, item.Body);
            if (item.Pending.TryPeek(out var call) && call.At <= item.Age + 1e-6)
            {
                item.Signal = item.Pending.Dequeue().Message;
                ++item.SignalId;
            }
        }
        // Dispatch a fixed snapshot. Event handlers may create more groups.
        for (int n = events.Count; n > 0; --n)
        {
            var (item, created) = events.Dequeue();
            if (created && !Alive(item)) continue;
            EventGroup = item.Group;
            EventNumber = item.Number;
            if (created) script.OnCloneCreated();
            else script.OnCloneRemoved();
        }
        if (empty.Count > 0)
        {
            var groups = empty.ToArray();
            empty.Clear();
            foreach (var group in groups)
            {
                if (Count(group) > 0) continue;
                EventGroup = group;
                EventNumber = 0;
                script.OnCloneGroupEmpty();
            }
        }
        return self == null || !self.Removed;
    }

    internal void Detach()
    {
        detached = true;
        foreach (var item in owned)
            if (item.Kind != CloneKind.Body) Remove(item);
        if (self != null && Host?.EntityExists(self.Root) == false) scene.Forget(self);
        owned.Clear();
        events.Clear();
        tape = null;
    }
}
