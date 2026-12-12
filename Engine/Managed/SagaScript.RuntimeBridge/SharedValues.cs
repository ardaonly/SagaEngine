// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>
/// Numbers every behavior in the running game can read and change, such as a
/// score, the number of coins left or the current level. A value that was never
/// set reads as 0. They live only while the game runs: they are not saved and
/// not sent to other players.
/// </summary>
public sealed class SharedValues
{
    private readonly Dictionary<string, float> values = new(StringComparer.Ordinal);
    private readonly object sync = new();

    /// <summary>The value called <paramref name="name"/>, or 0 when it was never set.</summary>
    public float Get(string name)
    {
        lock (sync)
        {
            return values.TryGetValue(name, out var value) ? value : 0f;
        }
    }

    /// <summary>Whether the value called <paramref name="name"/> is <paramref name="value"/> or more.</summary>
    public bool AtLeast(string name, float value) => Get(name) >= value;

    /// <summary>Sets the value called <paramref name="name"/>.</summary>
    public void Set(string name, float value)
    {
        lock (sync)
        {
            values[name] = value;
        }
    }

    /// <summary>Adds <paramref name="amount"/> to the value called <paramref name="name"/>; a negative amount takes away.</summary>
    public void Change(string name, float amount)
    {
        lock (sync)
        {
            values[name] = (values.TryGetValue(name, out var value) ? value : 0f) + amount;
        }
    }
}

/// <summary>
/// Messages one behavior sends and every behavior of the same game receives
/// once. A behavior receives the messages sent after it was created: those sent
/// earlier in the frame by behaviors that ran before it, and the rest on its
/// next frame.
/// </summary>
internal sealed class MessageBoard
{
    // Messages that every behavior had the chance to read are dropped in
    // batches, so a game that sends every frame does not grow without end.
    private const int Keep = 4096;

    private readonly List<string> messages = new();
    private readonly object sync = new();
    private long first;

    /// <summary>The number of the next message to be sent.</summary>
    public long End
    {
        get
        {
            lock (sync)
            {
                return first + messages.Count;
            }
        }
    }

    public void Send(string message)
    {
        lock (sync)
        {
            messages.Add(message);
            if (messages.Count <= Keep * 2) return;
            messages.RemoveRange(0, Keep);
            first += Keep;
        }
    }

    /// <summary>Whether <paramref name="message"/> was sent as one of the messages numbered [from, to).</summary>
    public bool Contains(string message, long from, long to)
    {
        lock (sync)
        {
            for (var number = Math.Max(from, first); number < to && number < first + messages.Count; ++number)
            {
                if (string.Equals(messages[(int)(number - first)], message, StringComparison.Ordinal)) return true;
            }
            return false;
        }
    }
}

/// <summary>What the behaviors of one running game share: values and messages.</summary>
internal sealed class GameSession
{
    public SharedValues Values { get; } = new();
    public MessageBoard Messages { get; } = new();
}
