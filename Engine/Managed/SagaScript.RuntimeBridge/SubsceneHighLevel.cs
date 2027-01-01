// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptSubscene? subscene;

    /// <summary>Scenes that play inside this one (com.saga.subscene).</summary>
    protected ScriptSubscene Subscene => subscene ??= new ScriptSubscene(this);

    internal bool HeardFrom(string name, string message) => Received(SubsceneLink.Said(name, message));
}

/// <summary>
/// Plays another scene of the project inside the running one, such as a game on
/// an arcade machine. It has its own objects, physics, clock and game numbers;
/// the two scenes reach each other only with the messages and numbers sent here.
/// Going to another scene closes every scene inside. In a multiplayer game it
/// plays on this player's computer only.
/// </summary>
public sealed class ScriptSubscene
{
    private const int MaxNameLength = 64;

    private readonly SagaScript script;
    private readonly HashSet<string> said = new(StringComparer.Ordinal);

    internal ScriptSubscene(SagaScript script) => this.script = script;

    private GameSession Session => script.Session;

    // ─── From the scene outside ─────────────────────────────────────────────

    /// <summary>
    /// Starts <paramref name="scene"/> inside this one, once this frame is done.
    /// <paramref name="name"/> is what the other commands call it; a scene that
    /// is open under this name is closed first. At most four are open at once.
    /// False, with a line in the log, when it cannot open.
    /// </summary>
    [SagaBlock("open the scene {scene} inside as {name}", Category = "Game",
        Description = "Plays another scene of the project inside this one, with its own objects, physics and clock.")]
    public bool Open(string name, string scene)
    {
        if (string.IsNullOrWhiteSpace(name) || name.Length > MaxNameLength)
        {
            Warn($"Give the scene a name of 1 to {MaxNameLength} letters, such as Subscene.Open(\"arcade\", \"Level2\").");
            return false;
        }
        if (Session.PlaysInside)
        {
            Warn("A scene that plays inside another cannot open one of its own.");
            return false;
        }
        var old = Find(name);
        if (script.Context.Host is not { } host ||
            !host.Subscene(SubsceneOperation.Open, old?.Id ?? 0, scene ?? "", 0, out var id) || id < 1)
            return false;
        old?.Drop();
        var open = Session.Subscenes ??= new Dictionary<string, SubsceneLink>(StringComparer.Ordinal);
        open[name] = SubsceneLink.Create((long)id, name, Session);
        return true;
    }

    /// <summary>Ends the scene called <paramref name="name"/>. Nothing happens when it is not open.</summary>
    [SagaBlock("close the scene {name}", Category = "Game",
        Description = "Ends the scene inside. Its objects and game numbers are gone.")]
    public void Close(string name)
    {
        if (Find(name) is not { } link) return;
        Ask(SubsceneOperation.Close, link);
        Forget(link);
    }

    /// <summary>Whether a scene is open under this name. It closes by itself when it quits.</summary>
    [SagaBlock("if the scene {name} is open", Category = "Game",
        Description = "False before it is opened, after it is closed and once it has quit.")]
    public bool IsOpen(string name) => Find(name) is not null;

    /// <summary>How fast the scene plays: 1 is normal, 0.5 is half speed, 0 stands still, 4 is the most.</summary>
    [SagaBlock("set the speed of the scene {name} to {speed} times normal", Category = "Game",
        Description = "1 is normal, 0.5 is half speed, 0 stands still. Maximum 4. This scene keeps its own speed.")]
    public void SetSpeed(string name, float speed = 1)
    {
        if (!float.IsFinite(speed) || speed < 0 || speed > 4)
        {
            Warn("Use a speed from 0 to 4.");
            return;
        }
        if (Needed(name) is not { } link || !Ask(SubsceneOperation.SetSpeed, link, speed)) return;
        if (speed > 0) link.Speed = speed;
    }

    /// <summary>The scene stands still until it is resumed.</summary>
    [SagaBlock("{~} the scene {name}", Category = "Game", Family = "subscene-pause", Choice = "pause",
        Description = "Only the scene inside stands still.")]
    public void Pause(string name)
    {
        if (Needed(name) is { } link) Ask(SubsceneOperation.SetSpeed, link, 0);
    }

    /// <summary>The scene goes on at the speed it had.</summary>
    [SagaBlock("{~} the scene {name}", Category = "Game", Family = "subscene-pause", Choice = "resume",
        Description = "It goes on at the speed it had before the pause.")]
    public void Resume(string name)
    {
        if (Needed(name) is { } link) Ask(SubsceneOperation.SetSpeed, link, link.Speed);
    }

    /// <summary>
    /// Sends a message into the scene. Its behaviors receive it as one of their
    /// own, with Received, so the scene also works when it is played by itself.
    /// </summary>
    [SagaBlock("send {message} into the scene {name}", Category = "Game",
        Description = "Behaviors in the scene inside receive it like any message of their own.")]
    public void Send(string name, string message)
    {
        if (!string.IsNullOrEmpty(message)) Needed(name)?.SendIn(message);
    }

    /// <summary>
    /// True when the scene called <paramref name="name"/> sent
    /// <paramref name="message"/> out with SendOut since this behavior last looked.
    /// </summary>
    [SagaBlock("if the scene {name} sends {message}", Category = "Game",
        Description = "For a message the scene inside sent out, such as game-over.")]
    public bool Heard(string name, string message) =>
        !string.IsNullOrEmpty(name) && !string.IsNullOrEmpty(message) && script.HeardFrom(name, message);

    /// <summary>
    /// Sets a game number of the scene, which its behaviors read with
    /// Shared.Get. One set right after Open is there before the scene starts.
    /// </summary>
    [SagaBlock("set game number {number} of the scene {name} to {value}", Category = "Game",
        Description = "Set right after opening, the number is there before the scene starts.")]
    public void SetValue(string name, string number, float value)
    {
        if (!string.IsNullOrEmpty(number)) Needed(name)?.SetValue(number, value);
    }

    /// <summary>A game number of the scene, or 0 when it is not open.</summary>
    public float GetValue(string name, string number) =>
        string.IsNullOrEmpty(number) ? 0 : Find(name)?.GetValue(number) ?? 0;

    /// <summary>
    /// Copies a game number of the scene into one of this scene's own, such as
    /// the score of an arcade game. Nothing changes when the scene is not open.
    /// </summary>
    [SagaBlock("copy game number {number} of the scene {name} into {into}", Category = "Game",
        Description = "Copy it before closing the scene: its numbers go with it.")]
    public void CopyValue(string name, string number, string into)
    {
        if (string.IsNullOrEmpty(number) || string.IsNullOrEmpty(into)) return;
        if (Needed(name) is { } link) Session.Values.Set(into, link.GetValue(number));
    }

    // ─── From the scene inside ──────────────────────────────────────────────

    /// <summary>Whether this scene plays inside another, and not as the game itself.</summary>
    [SagaBlock("if this scene plays inside another", Category = "Game",
        Description = "False when the scene is the game itself.")]
    public bool IsInside() => Session.PlaysInside;

    /// <summary>
    /// Tells the scene outside something; it asks with Heard. Nothing happens
    /// when this scene is the game itself.
    /// </summary>
    [SagaBlock("send {message} out of this scene", Category = "Game",
        Description = "The scene outside hears it. Does nothing when this scene is played by itself.")]
    public void SendOut(string message)
    {
        if (!string.IsNullOrEmpty(message)) Session.Outside?.SendOut(message);
    }

    // ─── Finding an open scene ──────────────────────────────────────────────

    /// <summary>The open scene with this name; one that closed by itself is forgotten.</summary>
    private SubsceneLink? Find(string name)
    {
        if (name is null || Session.Subscenes is not { } open || !open.TryGetValue(name, out var link)) return null;
        if (script.Context.Host is { } host &&
            host.Subscene(SubsceneOperation.IsOpen, link.Id, "", 0, out var answer) && answer > 0)
            return link;
        Forget(link);
        return null;
    }

    private SubsceneLink? Needed(string name)
    {
        var link = Find(name);
        if (link is null) Warn($"No scene called \"{name}\" is open.");
        return link;
    }

    private bool Ask(SubsceneOperation operation, SubsceneLink link, double value = 0) =>
        script.Context.Host is { } host && host.Subscene(operation, link.Id, "", value, out _);

    private void Forget(SubsceneLink link)
    {
        link.Drop();
        Session.Subscenes?.Remove(link.Name);
    }

    // A behavior may ask every frame; say each thing once.
    private void Warn(string message)
    {
        if (said.Add(message)) script.Context.Log.Warn(message);
    }
}
