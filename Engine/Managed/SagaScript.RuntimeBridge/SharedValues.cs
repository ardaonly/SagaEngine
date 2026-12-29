// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>
/// Numbers every behavior in the running game can read and change, such as a
/// score, the number of coins left or the current level. A value that was never
/// set reads as 0. They live only while the game runs and are not saved.
/// </summary>
/// <remarks>
/// In a multiplayer game they are the same for every player: the server keeps
/// them and sends each change to everyone. A change made on a player's machine
/// shows there at once and goes to the server, which passes it on, so a player
/// who takes a coin adds to the score everyone sees. Two players adding at the
/// same moment both count, because a change is sent as the amount added.
/// </remarks>
public sealed class SharedValues
{
    private readonly Dictionary<string, float> values = new(StringComparer.Ordinal);
    private readonly object sync = new();
    // What changed since the hub last sent: names for the server, requests for a player.
    private readonly HashSet<string> changed = new(StringComparer.Ordinal);
    private readonly List<(string Name, bool Add, float Value)> requests = new();

    /// <summary>The value called <paramref name="name"/>, or 0 when it was never set.</summary>
    public float Get(string name)
    {
        lock (sync)
        {
            return values.TryGetValue(name, out var value) ? value : 0f;
        }
    }

    // These scores travel with the other game numbers, including on late joins.
    // Only the server awards them. A client's ordinary Change/Set requests
    // must never be able to overwrite a player's earned score.
    private const string ScorePrefix = "@saga/score/";
    private static string ScoreKey(string name, uint id) => $"{ScorePrefix}{id}/{name}";

    /// <summary>One player's game number, including coins, available keys and falls.</summary>
    public float GetForPlayer(string name, uint playerId) => Get(ScoreKey(name, playerId));

    // Keep the two values in the same snapshot. The shared counter remains
    // available to existing goals and shops that use Shared.Get("coins").
    internal bool TryAward(string name, uint id, float amount)
    {
        if (name.StartsWith(ScorePrefix, StringComparison.Ordinal)) return false;
        var key = ScoreKey(name, id);
        lock (sync)
        {
            var personal = values.GetValueOrDefault(key) + amount;
            var total = values.GetValueOrDefault(name) + amount;
            if (!float.IsFinite(personal) || !float.IsFinite(total)) return false;
            values[key] = personal;
            values[name] = total;
            changed.Add(key);
            changed.Add(name);
            return true;
        }
    }

    internal void SetForPlayer(string name, uint id, float value)
    {
        var key = ScoreKey(name, id);
        lock (sync)
        {
            if (values.GetValueOrDefault(key) == value) return;
            values[key] = value;
            changed.Add(key);
        }
    }

    // A shared counter remains useful for displays. Only a solo game can
    // spend from it directly, including keys created by older scripts.
    internal bool TrySpendKey(uint id, bool solo, int coins)
    {
        lock (sync)
        {
            var keys = GetForPlayer("keys", id);
            var total = values.GetValueOrDefault("keys");
            if (!((solo ? total : keys) >= 1) || coins < 0) return false;
            if (coins > 0 && !TryAward("coins", id, coins)) return false;
            SetForPlayer("keys", id, MathF.Max(0, keys - 1));
            values["keys"] = MathF.Max(0, total - 1);
            changed.Add("keys");
            return true;
        }
    }

    // Reusing a connection id must not restore the previous player's inventory.
    internal void ForgetPlayerRun(uint id)
    {
        lock (sync)
        {
            foreach (var name in new[] { "keys", "lives" })
            {
                var held = GetForPlayer(name, id);
                if (held <= 0) continue;
                values[name] = MathF.Max(0, values.GetValueOrDefault(name) - held);
                changed.Add(name);
                SetForPlayer(name, id, 0);
            }
            foreach (var name in new[] { "falls", "shield", "checkpoint.set",
                                         "checkpoint.x", "checkpoint.y", "checkpoint.z" })
                SetForPlayer(name, id, 0);
        }
    }

    /// <summary>Whether the value called <paramref name="name"/> is <paramref name="value"/> or more.</summary>
    public bool AtLeast(string name, float value) => Get(name) >= value;

    /// <summary>Sets the value called <paramref name="name"/>.</summary>
    public void Set(string name, float value)
    {
        if (name.StartsWith(ScorePrefix, StringComparison.Ordinal)) return;
        lock (sync)
        {
            values[name] = value;
            changed.Add(name);
            requests.Add((name, false, value));
        }
    }

    /// <summary>Adds <paramref name="amount"/> to the value called <paramref name="name"/>; a negative amount takes away.</summary>
    public void Change(string name, float amount)
    {
        if (name.StartsWith(ScorePrefix, StringComparison.Ordinal)) return;
        lock (sync)
        {
            values[name] = (values.TryGetValue(name, out var value) ? value : 0f) + amount;
            changed.Add(name);
            requests.Add((name, true, amount));
        }
    }

    /// <summary>The values that changed since the last call, for the server to send.</summary>
    internal List<(string Name, float Value)> TakeChanged()
    {
        lock (sync)
        {
            var list = changed.Select(name => (name, values[name])).ToList();
            changed.Clear();
            requests.Clear();
            return list;
        }
    }

    /// <summary>The changes made since the last call, for a player's machine to send to the server.</summary>
    internal List<(string Name, bool Add, float Value)> TakeRequests()
    {
        lock (sync)
        {
            var list = requests.ToList();
            changed.Clear();
            requests.Clear();
            return list;
        }
    }

    /// <summary>Every value, for a player who just joined.</summary>
    internal List<(string Name, float Value)> All()
    {
        lock (sync)
        {
            return values.Select(item => (item.Key, item.Value)).ToList();
        }
    }

    /// <summary>A value the server sent: it replaces this machine's own.</summary>
    internal void Receive(string name, float value)
    {
        lock (sync)
        {
            values[name] = value;
        }
    }

    /// <summary>A player's change, on the server: it counts and goes on to everyone.</summary>
    internal void Request(string name, bool add, float value)
    {
        if (name.StartsWith(ScorePrefix, StringComparison.Ordinal)) return;
        lock (sync)
        {
            values[name] = add ? (values.TryGetValue(name, out var old) ? old : 0f) + value : value;
            changed.Add(name);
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
    internal uint LastTiedCollector { get; set; }
    internal int LivesPerRun { get; set; }
    public MessageBoard Messages { get; } = new();

    /// <summary>The frame whose game number changes the network hub already sent.</summary>
    public long ValuesSentBatch { get; set; } = -1;
}
