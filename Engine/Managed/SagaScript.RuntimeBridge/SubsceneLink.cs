// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

// Mirrors ScriptSubsceneOperation in ISagaScriptHost.
internal enum SubsceneOperation { Inside, Open, Close, IsOpen, SetSpeed }

/// <summary>
/// The only thing a scene and the scene that plays inside it share: messages
/// and game numbers go through here. The engine opens and steps the scene; the
/// two games keep their own objects, numbers and messages. Everything runs on
/// the script thread, one game at a time, so nothing here locks.
/// </summary>
internal sealed class SubsceneLink(long id, string name, GameSession outer)
{
    private static readonly Dictionary<long, SubsceneLink> Links = new();

    private GameSession? inner;
    private readonly List<string> messages = new();
    private readonly Dictionary<string, float> firstValues = new(StringComparer.Ordinal);

    public long Id { get; } = id;
    public string Name { get; } = name;

    /// <summary>The speed it was given, kept while it is paused.</summary>
    public float Speed { get; set; } = 1;

    public static SubsceneLink Create(long id, string name, GameSession outer) =>
        Links[id] = new SubsceneLink(id, name, outer);

    /// <summary>
    /// Called before a game's first behavior is made: finds out whether the game
    /// is a scene inside another and hands it the numbers it was given to start with.
    /// </summary>
    public static void Join(GameSession session, NativeScriptHost? host)
    {
        if (session.OutsideKnown) return;
        session.OutsideKnown = true;
        if (host is null || !host.Subscene(SubsceneOperation.Inside, 0, "", 0, out var answer) || answer < 1) return;
        session.PlaysInside = true;
        if (!Links.TryGetValue((long)answer, out var link)) return;
        link.inner = session;
        session.Outside = link;
        foreach (var (key, value) in link.firstValues) session.Values.Set(key, value);
        link.firstValues.Clear();
        // Starting the scene inside again goes back to these numbers, not to zero.
        session.Values.RememberSceneStart();
    }

    /// <summary>Forgets a game that was unloaded, and what played inside it.</summary>
    public static void Forget(GameSession session)
    {
        foreach (var link in Links.Values.Where(item =>
                     ReferenceEquals(item.inner, session) || ReferenceEquals(item.Outer, session)).ToArray())
            link.Drop();
    }

    private GameSession Outer { get; } = outer;

    public void Drop()
    {
        inner = null;
        Links.Remove(Id);
    }

    /// <summary>Kept until the scene's next frame, so a message sent before it began is not lost.</summary>
    public void SendIn(string message) => messages.Add(message);

    /// <summary>Called at the start of each frame of the scene inside: its behaviors receive the messages in it.</summary>
    public void Deliver()
    {
        if (messages.Count == 0 || inner is null) return;
        foreach (var message in messages) inner.Messages.Send(message);
        messages.Clear();
    }

    /// <summary>What the scene inside says stands apart from the outer game's own messages.</summary>
    public void SendOut(string message) => Outer.Messages.Send(Said(Name, message));

    public static string Said(string name, string message) => "@saga/subscene\n" + name + "\n" + message;

    public void SetValue(string key, float value)
    {
        if (inner is null) firstValues[key] = value;
        else inner.Values.Set(key, value);
    }

    public float GetValue(string key) => inner?.Values.Get(key) ?? firstValues.GetValueOrDefault(key);
}
