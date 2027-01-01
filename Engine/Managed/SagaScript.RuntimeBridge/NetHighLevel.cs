// SPDX-License-Identifier: MPL-2.0
/// @file NetHighLevel.cs
/// @brief com.saga.net high level: players, where behaviors run, RPCs and [Sync] values.
///
/// The model follows s&box and Roblox: the server runs the rules, each player
/// moves their own character on their own machine, and the server checks the
/// moves. The same code runs offline, where this process is server and player
/// at once, so a multiplayer game is also a single-player game.

using System.ComponentModel;
using System.Runtime.CompilerServices;

namespace SagaEngine.Scripting;

/// <summary>
/// Marks a character behavior on a Player Template. A pickup can then find
/// the player's own copy without confusing it with other objects they own.
/// A character assigned through Player.Character takes precedence.
/// </summary>
[AttributeUsage(AttributeTargets.Class, Inherited = true)]
public sealed class PlayerCharacterAttribute : Attribute
{
}

/// <summary>Someone playing the game.</summary>
public sealed class Player
{
    private GameObject? character;
    internal GameObject? AssignedCharacter => character;
    internal PlayerRun? Run { get; set; }

    internal Player(uint id, string name, bool isLocal)
    {
        Id = id;
        Name = name;
        IsLocal = isLocal;
    }

    /// <summary>The player's number for this game; never 0, which is the server.</summary>
    public uint Id { get; }

    /// <summary>The name the player joined with.</summary>
    public string Name { get; }

    /// <summary>True on this player's own machine.</summary>
    public bool IsLocal { get; }

    /// <summary>
    /// The object this player moves. The server sets it to hand the object to the
    /// player; on other machines it is found from who owns which object.
    /// </summary>
    public GameObject? Character
    {
        get => character ?? NetHub.Instance.FindCharacter(Id);
        set
        {
            var hub = NetHub.Instance;
            if (hub.Role == NetRole.Client)
                throw new InvalidOperationException("Only the server hands characters to players.");
            if (character is not null && character.EntityHandle != value?.EntityHandle)
                hub.SetOwner(character.EntityHandle, 0);
            if (value is not null) hub.SetOwner(value.EntityHandle, Id);
            character = value;
        }
    }

    /// <summary>Round trip time to this player in milliseconds, as the server sees it.</summary>
    public float Ping => NetHub.Instance.RoundTripMs(Id);

    public override string ToString() => Name;
}

/// <summary>The game as a whole, as <c>Game</c>: who is playing and which machine this is.</summary>
public sealed class ScriptGame
{
    internal static readonly ScriptGame Instance = new();

    private ScriptGame()
    {
    }

    public NetRole Role => NetHub.Instance.Role;

    /// <summary>True when other machines take part.</summary>
    public bool IsMultiplayer => Role != NetRole.Offline;

    /// <summary>True where the rules run: on the server, and offline.</summary>
    public bool IsServer => Role != NetRole.Client;

    /// <summary>True where a person plays: on a player's machine, and offline.</summary>
    public bool IsClient => Role != NetRole.Server;

    /// <summary>Everyone playing, in the order they joined. Offline it is one local player.</summary>
    public IReadOnlyList<Player> Players => NetHub.Instance.Players;

    /// <summary>The player at this machine; null on the server.</summary>
    public Player? LocalPlayer => NetHub.Instance.LocalPlayer;

    public Player? FindPlayer(uint id) => NetHub.Instance.FindPlayer(id);

    /// <summary>The player who moves the object, or null when the server does.</summary>
    public Player? OwnerOf(GameObject target) =>
        NetHub.Instance.FindPlayer(NetHub.Instance.OwnerOf(target.EntityHandle));

    // The same questions as blocks. A block asks with a method, so each one
    // reads the property above and adds no behavior of its own.

    /// <summary>True where the rules run: on the server, and offline.</summary>
    [SagaBlock("if this is the server", Category = "Game",
        Description = "Runs the blocks inside where the game's rules run: the server, or a game played alone.")]
    public bool OnServer() => IsServer;

    /// <summary>True on a player's own machine, and offline.</summary>
    [SagaBlock("if this is a player's screen", Category = "Game",
        Description = "Runs the blocks inside where someone plays and watches, such as for sounds and score text.")]
    public bool OnPlayerScreen() => IsClient;

    /// <summary>True when other machines take part in the game.</summary>
    [SagaBlock("if playing online", Category = "Game",
        Description = "Runs the blocks inside when the game has a server and players on other machines.")]
    public bool Online() => IsMultiplayer;

    /// <summary>True when at least <paramref name="count"/> people are playing.</summary>
    [SagaBlock("if at least {count} players are here", Category = "Game",
        Description = "Runs the blocks inside once enough players have joined, for example to start a round.")]
    public bool HasPlayers(int count) => Players.Count >= count;

    /// <summary>True when fewer than <paramref name="count"/> people are playing.</summary>
    [SagaBlock("if fewer than {count} players are here", Category = "Game",
        Description = "Runs the blocks inside when too few players are left, for example to end a round.")]
    public bool HasFewerPlayers(int count) => Players.Count < count;
}

/// <summary>
/// Runs the behavior on every player's machine and never on the server: for
/// what only people see, such as a score display or a sound.
/// </summary>
/// <remarks>
/// Without <see cref="ClientAttribute"/> or <see cref="ServerAttribute"/> a
/// behavior runs where its object is owned: on the server, or on the machine of
/// the player the object was handed to. Offline every behavior runs.
/// </remarks>
[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = true)]
public sealed class ClientAttribute : Attribute
{
}

/// <summary>Runs the behavior only on the server, even on an object a player owns.</summary>
[AttributeUsage(AttributeTargets.Class, AllowMultiple = false, Inherited = true)]
public sealed class ServerAttribute : Attribute
{
}

/// <summary>
/// Keeps a field or property the same on every machine. The machine that runs the
/// behavior for real (the owner, or the server) sends changes; everyone else
/// receives them. Supported types are the ones an RPC argument may have.
/// </summary>
[AttributeUsage(AttributeTargets.Field | AttributeTargets.Property, AllowMultiple = false, Inherited = true)]
public sealed class SyncAttribute : Attribute
{
}

/// <summary>
/// Methods that run on another machine. Mark the method, then make its first
/// line <c>if (Rpc.Relay(this, …arguments)) return;</c>: on the machine that
/// should not run it the call is sent on and the method stops there.
/// </summary>
/// <example>
/// <code>
/// [Rpc.Server]
/// public void Collect(GameObject coin)
/// {
///     if (Rpc.Relay(this, coin)) return;
///     // Only the server gets here, so only the server decides the score.
/// }
/// </code>
/// </example>
public static class Rpc
{
    /// <summary>Common settings of the RPC attributes.</summary>
    public abstract class RpcAttribute : Attribute
    {
        /// <summary>False sends the call without waiting for it to arrive: for frequent, unimportant calls.</summary>
        public bool Reliable { get; init; } = true;

        /// <summary>
        /// Lets any player call it. By default only the player who owns the object may,
        /// so a player cannot act through someone else's character.
        /// </summary>
        public bool AnyPlayer { get; init; }

        internal abstract RpcTarget Target { get; }
    }

    /// <summary>Runs the method on the server.</summary>
    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
    public sealed class ServerAttribute : RpcAttribute
    {
        internal override RpcTarget Target => RpcTarget.Server;
    }

    /// <summary>Runs the method on the machine that owns the object: the player, or the server.</summary>
    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
    public sealed class OwnerAttribute : RpcAttribute
    {
        internal override RpcTarget Target => RpcTarget.Owner;
    }

    /// <summary>Runs the method on the server and every player's machine, including the caller's.</summary>
    [AttributeUsage(AttributeTargets.Method, AllowMultiple = false)]
    public sealed class AllAttribute : RpcAttribute
    {
        internal override RpcTarget Target => RpcTarget.All;
    }

    /// <summary>
    /// The player whose call is running now; null when the server made it.
    /// Offline it is the local player.
    /// </summary>
    public static Player? Caller => NetHub.Instance.CurrentCaller;

    /// <summary>
    /// Sends the call where it belongs. Returns true when this machine must not run
    /// the method body; returns false when it should, including offline.
    /// </summary>
    /// <remarks>
    /// Pass the method's own parameters, in order. <paramref name="here"/> is never
    /// passed: it only keeps a text argument from being taken as the method name.
    /// </remarks>
    public static bool Relay(SagaScript behavior, CallSite here = default,
        [CallerMemberName] string method = "") =>
        NetHub.Instance.Relay(behavior, method, []);

    public static bool Relay<T1>(SagaScript behavior, T1 a, CallSite here = default,
        [CallerMemberName] string method = "") =>
        NetHub.Instance.Relay(behavior, method, [a]);

    public static bool Relay<T1, T2>(SagaScript behavior, T1 a, T2 b, CallSite here = default,
        [CallerMemberName] string method = "") =>
        NetHub.Instance.Relay(behavior, method, [a, b]);

    public static bool Relay<T1, T2, T3>(SagaScript behavior, T1 a, T2 b, T3 c, CallSite here = default,
        [CallerMemberName] string method = "") =>
        NetHub.Instance.Relay(behavior, method, [a, b, c]);

    public static bool Relay<T1, T2, T3, T4>(SagaScript behavior, T1 a, T2 b, T3 c, T4 d,
        CallSite here = default, [CallerMemberName] string method = "") =>
        NetHub.Instance.Relay(behavior, method, [a, b, c, d]);

    /// <summary>Not passed by callers; see <see cref="Relay(SagaScript, CallSite, string)"/>.</summary>
    [EditorBrowsable(EditorBrowsableState.Never)]
    public readonly struct CallSite
    {
    }
}

internal enum RpcTarget : byte
{
    Server = 1,
    Owner = 2,
    All = 3,
}
