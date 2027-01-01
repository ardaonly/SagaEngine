// SPDX-License-Identifier: MPL-2.0
/// @file NetHub.cs
/// @brief The one place in a game process that talks to the network session.
///
/// Reads joins, leaves and messages once per frame, keeps the player list,
/// decides which behaviors run on this machine, and carries RPCs (channel 0)
/// and [Sync] values (channel 1), and the game numbers every behavior shares
/// (channel 1 too, under entity 0). Everything runs on the script thread under
/// the bridge's lock, so nothing here locks.

using System.Collections.Concurrent;
using System.Reflection;

namespace SagaEngine.Scripting;

internal sealed class NetHub
{
    internal const int RpcChannel = 0;
    internal const int SyncChannel = 1;
    private const int MaxEventsPerFrame = 4096;
    private const float SyncInterval = 1f / 20f;

    /// <summary>
    /// The hub of the game whose behaviors run now. A scene inside another is a
    /// game of its own whose objects have the same handles, so each has a hub.
    /// </summary>
    public static NetHub Instance { get; private set; } = new();
    /// <summary>Called by the bridge before it runs anything of a game.</summary>
    public static void Enter(GameSession session) => Instance = session.Hub;

    private readonly List<SagaScript> scripts = new();
    private readonly Dictionary<(long Entity, string Type), SagaScript> byEntityType = new();
    private readonly Dictionary<int, List<(SagaScript Script, Action<NetReader> Handler)>> listeners = new();
    private readonly List<Player> players = new();
    private readonly List<SagaScript> characters = new();
    private readonly Dictionary<long, IPlayerZone> zones = new();
    internal IPlayerZone? Zone(long entity) => zones.GetValueOrDefault(entity);
    private readonly Dictionary<SagaScript, SyncState> syncStates = new(ReferenceEqualityComparer.Instance);
    // Server only: the last [Sync] values each player sent, for players who join later.
    private readonly Dictionary<(long Entity, string Type), byte[]> relayedSync = new();
    private readonly NetWriter writer = new(256);

    private NativeScriptHost? host;
    private bool infoRead;
    private bool offlinePlayerAnnounced;
    private static long batch;
    private long pumpedBatch = -1;
    private byte[] receiveBuffer = new byte[2048];
    private (SagaScript Script, string Method)? incoming;

    public NetRole Role { get; private set; }

    internal NetRole CurrentRole
    {
        get { EnsureInfo(); return Role; }
    }

    public uint LocalPlayerId { get; private set; }

    public long Tick { get; private set; }

    public Player? LocalPlayer { get; private set; }

    public Player? CurrentCaller { get; private set; }

    public IReadOnlyList<Player> Players => players;

    public IReadOnlyList<uint> PlayerIds => players.Select(player => player.Id).ToArray();

    // ─── Scripts ────────────────────────────────────────────────────────────

    public void Register(SagaScript script)
    {
        host ??= script.Context.Host;
        scripts.Add(script);
        if (script is IPlayerZone zone) zones[script.Context.Self.EntityHandle] = zone;
        if (script.GetType().IsDefined(typeof(PlayerCharacterAttribute), inherit: true))
            characters.Add(script);
        byEntityType[(script.Context.Self.EntityHandle, TypeKey(script.GetType()))] = script;
    }

    public void Unregister(SagaScript script)
    {
        script.ReleaseShield();
        scripts.Remove(script);
        characters.Remove(script);
        if (script is IPlayerZone && ReferenceEquals(Zone(script.Context.Self.EntityHandle), script))
            zones.Remove(script.Context.Self.EntityHandle);
        var key = (script.Context.Self.EntityHandle, TypeKey(script.GetType()));
        if (byEntityType.TryGetValue(key, out var known) && ReferenceEquals(known, script))
            byEntityType.Remove(key);
        foreach (var list in listeners.Values) list.RemoveAll(item => ReferenceEquals(item.Script, script));
        syncStates.Remove(script);
    }

    /// <summary>Forgets the behaviors of a package that was unloaded.</summary>
    public void ForgetSession(GameSession session)
    {
        foreach (var script in scripts.Where(item => ReferenceEquals(item.Session, session)).ToArray())
            Unregister(script);
        if (scripts.Count == 0) Reset();
    }

    /// <summary>Starts over when no game is loaded, so the next one meets a clean state.</summary>
    private void Reset()
    {
        byEntityType.Clear();
        listeners.Clear();
        players.Clear();
        characters.Clear();
        zones.Clear();
        syncStates.Clear();
        relayedSync.Clear();
        host = null;
        infoRead = false;
        offlinePlayerAnnounced = false;
        pumpedBatch = -1;
        incoming = null;
        Role = NetRole.Offline;
        LocalPlayerId = 0;
        Tick = 0;
        LocalPlayer = null;
        CurrentCaller = null;
    }

    public SagaScript? Find(long entity, Type type) =>
        byEntityType.TryGetValue((entity, TypeKey(type)), out var script) ? script : null;

    /// <summary>Called by the bridge before each batch of updates.</summary>
    public static void BeginBatch() => ++batch;

    // ─── Where behaviors run ────────────────────────────────────────────────

    private enum Side : byte { Owner, Client, Server }

    private static readonly ConcurrentDictionary<Type, Side> sides = new();

    private static Side SideOf(Type type) => sides.GetOrAdd(type, static t =>
        t.IsDefined(typeof(ClientAttribute), inherit: true) ? Side.Client
        : t.IsDefined(typeof(ServerAttribute), inherit: true) ? Side.Server
        : Side.Owner);

    /// <summary>Whether the behavior's updates and events run in this process.</summary>
    public bool ShouldRun(SagaScript script)
    {
        EnsureInfo();
        if (Role == NetRole.Offline) return true;
        return SideOf(script.GetType()) switch
        {
            Side.Client => Role == NetRole.Client,
            Side.Server => Role == NetRole.Server,
            _ => OwnerOf(script.Context.Self.EntityHandle) == LocalPlayerId,
        };
    }

    /// <summary>Whether this process decides the behavior's [Sync] values.</summary>
    public bool IsAuthority(SagaScript script)
    {
        EnsureInfo();
        if (Role == NetRole.Offline) return true;
        return SideOf(script.GetType()) switch
        {
            Side.Client => false,
            Side.Server => Role == NetRole.Server,
            _ => OwnerOf(script.Context.Self.EntityHandle) == LocalPlayerId,
        };
    }

    // ─── Low level ──────────────────────────────────────────────────────────

    public uint OwnerOf(long entity)
    {
        EnsureInfo();
        if (Role == NetRole.Offline || entity == 0 || host is null) return 0;
        return host.NetOwner(entity);
    }

    public bool SetOwner(long entity, uint player)
    {
        EnsureInfo();
        return Role == NetRole.Server && host is not null && host.NetSetOwner(entity, player);
    }

    /// <summary>
    /// Sends through the sending behavior's own context when it is known, so the
    /// runtime can count the bytes against that behavior (the editor's network cost).
    /// </summary>
    public bool Send(uint to, int channel, ReadOnlySpan<byte> bytes, bool reliable, SagaScript? from = null)
    {
        EnsureInfo();
        if (Role == NetRole.Offline || host is null || bytes.Length > ScriptNet.MaxMessageBytes) return false;
        if (Role == NetRole.Client && to != ScriptNet.Server) return false;
        return (from?.Context.Host ?? host).NetSend(to, channel, bytes, reliable);
    }

    public void Listen(SagaScript script, int channel, Action<NetReader> handler)
    {
        if (!listeners.TryGetValue(channel, out var list)) listeners[channel] = list = new();
        list.Add((script, handler));
    }

    public float RoundTripMs(uint player)
    {
        EnsureInfo();
        return Role == NetRole.Offline || host is null ? 0f : host.NetRoundTrip(player);
    }

    // ─── Players ────────────────────────────────────────────────────────────

    public Player? FindPlayer(uint id)
    {
        foreach (var player in players)
            if (player.Id == id) return player;
        return null;
    }

    // Unlike FindCharacter's historical fallback to the first owned script,
    // pickups and zones need actual characters. Check ownership again after a handoff.
    internal GameObject? ActiveCharacterCandidate(Player player)
    {
        if (player.AssignedCharacter is { } assigned)
            return Role == NetRole.Offline || OwnerOf(assigned.EntityHandle) == player.Id ? assigned : null;
        foreach (var script in characters)
        {
            var target = script.Context.Self;
            if (Role == NetRole.Offline || OwnerOf(target.EntityHandle) == player.Id) return target;
        }
        return null;
    }

    public GameObject? FindCharacter(uint player)
    {
        if (Role == NetRole.Offline) return null;
        foreach (var script in scripts)
        {
            var self = script.Context.Self;
            if (self.EntityHandle != 0 && OwnerOf(self.EntityHandle) == player) return self;
        }
        return null;
    }

    // ─── Each frame ─────────────────────────────────────────────────────────

    /// <summary>Reads what arrived since the last frame and calls the behaviors that wait for it.</summary>
    public void Pump(NativeScriptHost? current)
    {
        if (current is not null) host = current;
        if (pumpedBatch == batch) return;
        pumpedBatch = batch;
        ++Tick;
        EnsureInfo();
        if (Role == NetRole.Offline)
        {
            if (!offlinePlayerAnnounced && LocalPlayer is not null)
            {
                offlinePlayerAnnounced = true;
                Announce(LocalPlayer, joined: true);
            }
            return;
        }
        if (host is null) return;

        for (var count = 0; count < MaxEventsPerFrame; ++count)
        {
            if (!host.NetNextEvent(receiveBuffer, out var kind, out var from, out var channel, out _,
                    out var length, out var tooSmall))
            {
                if (!tooSmall) break;
                receiveBuffer = new byte[Math.Max(length, receiveBuffer.Length * 2)];
                continue;
            }
            switch (kind)
            {
            case 1:
                PlayerJoined(from);
                break;
            case 2:
                PlayerLeft(from);
                break;
            case 3:
                Receive(from, channel, receiveBuffer.AsSpan(0, length).ToArray());
                break;
            }
        }
    }

    /// <summary>Sends the behavior's [Sync] values if they changed.</summary>
    public void AfterUpdate(SagaScript script)
    {
        SendValues(script.Session);
        if (Role == NetRole.Offline) return;
        var members = SyncMembers.Of(script.GetType());
        if (members.Length == 0 || !IsAuthority(script)) return;
        if (!syncStates.TryGetValue(script, out var state)) syncStates[script] = state = new SyncState();
        var now = script.ElapsedSeconds;
        if (state.LastSent is not null && now - state.SentAt < SyncInterval) return;

        writer.Clear();
        WriteSyncHeader(writer, script);
        var headerLength = writer.Length;
        foreach (var member in members) NetValues.Write(writer, member.Type, member.Get(script));
        var payload = writer.Bytes[headerLength..];
        if (state.LastSent is not null && payload.SequenceEqual(new ReadOnlySpan<byte>(state.LastSent))) return;
        state.LastSent = payload.ToArray();
        state.SentAt = now;
        Send(Role == NetRole.Server ? ScriptNet.Everyone : ScriptNet.Server, SyncChannel, writer.Bytes, true,
            script);
    }

    private void EnsureInfo()
    {
        if (infoRead || host is null) return;
        if (!host.NetInfo(out var role, out var local)) return;
        infoRead = true;
        Role = role switch { 1 => NetRole.Server, 2 => NetRole.Client, _ => NetRole.Offline };
        LocalPlayerId = Role == NetRole.Client ? local : 0;
        if (Role == NetRole.Offline)
        {
            // Offline this process is the only player, so the same game code works.
            LocalPlayer = new Player(1, "Player 1", isLocal: true);
            players.Add(LocalPlayer);
        }
    }

    private void PlayerJoined(uint id)
    {
        if (FindPlayer(id) is not null) return;
        var player = new Player(id, host?.NetPlayerName(id) ?? string.Empty,
            isLocal: Role == NetRole.Client && id == LocalPlayerId);
        players.Add(player);
        if (player.IsLocal) LocalPlayer = player;
        if (Role == NetRole.Server)
        {
            SendSyncTo(id);
            if (scripts.Count > 0)
            {
                var session = scripts[0].Session;
                if (session.LivesPerRun > 0) session.Values.TryAward("lives", id, session.LivesPerRun);
                SendValuesTo(id, session.Values.All());
            }
        }
        Announce(player, joined: true);
    }

    private void PlayerLeft(uint id)
    {
        var player = FindPlayer(id);
        if (player is null) return;
        players.Remove(player);
        player.Run = null;
        if (Role == NetRole.Server && scripts.Count > 0)
            scripts[0].Session.Values.ForgetPlayerRun(id);
        if (Role == NetRole.Server)
            foreach (var key in relayedSync.Keys.Where(key => OwnerOf(key.Entity) == 0).ToArray())
                relayedSync.Remove(key);
        Announce(player, joined: false);
    }

    private void Announce(Player player, bool joined)
    {
        foreach (var script in scripts.ToArray())
        {
            if (!ShouldRun(script)) continue;
            try
            {
                script.EnsureStarted();
                if (joined) script.OnPlayerJoined(player);
                else script.OnPlayerLeft(player);
            }
            catch (Exception ex)
            {
                Report(script, (joined ? "OnPlayerJoined" : "OnPlayerLeft") + " failed", ex);
            }
        }
    }

    private void Receive(uint from, int channel, byte[] bytes)
    {
        try
        {
            if (channel == RpcChannel) ReceiveRpc(from, bytes);
            else if (channel == SyncChannel) ReceiveSync(from, bytes);
            else if (listeners.TryGetValue(channel, out var list))
            {
                foreach (var (script, handler) in list.ToArray())
                {
                    try
                    {
                        handler(new NetReader(bytes) { From = from, Channel = channel });
                    }
                    catch (Exception ex)
                    {
                        Report(script, $"Message on channel {channel} failed", ex);
                    }
                }
            }
        }
        catch (InvalidDataException ex)
        {
            Log(ScriptLogLevel.Warn, $"Dropped a message from player {from} on channel {channel}: {ex.Message}");
        }
        catch (Exception ex) when (ex is ArgumentException or InvalidCastException or NotSupportedException or
                                       MemberAccessException or TargetException)
        {
            Log(ScriptLogLevel.Error,
                $"A message from player {from} on channel {channel} failed: {ex.GetType().Name}: {ex.Message}");
        }
    }

    // ─── RPC ────────────────────────────────────────────────────────────────
    // Message: target, entity, behavior type, method, caller, arguments.

    public bool Relay(SagaScript behavior, string method, object?[] args)
    {
        EnsureInfo();
        var info = RpcMethod.Of(behavior.GetType(), method) ?? throw new InvalidOperationException(
            $"{behavior.GetType().Name}.{method} needs [Rpc.Server], [Rpc.Owner] or [Rpc.All] to use Rpc.Relay.");
        if (incoming is { } call && ReferenceEquals(call.Script, behavior) && call.Method == method)
        {
            incoming = null;
            return false;
        }
        if (args.Length != info.Parameters.Length)
            throw new ArgumentException(
                $"Rpc.Relay in {method} passes {args.Length} values; the method takes {info.Parameters.Length}.");

        if (Role == NetRole.Offline)
        {
            CurrentCaller = LocalPlayer;
            return false;
        }
        var entity = behavior.Context.Self.EntityHandle;
        switch (info.Target)
        {
        case RpcTarget.Server:
            if (Role == NetRole.Server)
            {
                CurrentCaller = null;
                return false;
            }
            SendRpc(ScriptNet.Server, info, entity, behavior, 0, args);
            return true;
        case RpcTarget.Owner:
            var owner = OwnerOf(entity);
            if (owner == LocalPlayerId)
            {
                CurrentCaller = Role == NetRole.Server ? null : LocalPlayer;
                return false;
            }
            SendRpc(Role == NetRole.Server ? owner : ScriptNet.Server, info, entity, behavior, 0, args);
            return true;
        default:
            SendRpc(Role == NetRole.Server ? ScriptNet.Everyone : ScriptNet.Server, info, entity, behavior, 0, args);
            CurrentCaller = Role == NetRole.Server ? null : LocalPlayer;
            return false;
        }
    }

    private void SendRpc(uint to, RpcMethod info, long entity, SagaScript behavior, uint caller, object?[] args)
    {
        writer.Clear();
        writer.Write((byte)info.Target);
        writer.Write(entity);
        writer.Write(TypeKey(behavior.GetType()));
        writer.Write(info.Name);
        writer.Write(caller);
        for (var index = 0; index < args.Length; ++index)
            NetValues.Write(writer, info.Parameters[index], args[index]);
        if (!Send(to, RpcChannel, writer.Bytes, info.Reliable, behavior))
            Log(ScriptLogLevel.Warn, $"{behavior.GetType().Name}.{info.Name} could not be sent.");
    }

    private void ReceiveRpc(uint from, byte[] bytes)
    {
        var reader = new NetReader(bytes);
        var target = (RpcTarget)reader.ReadByte();
        var entity = reader.ReadInt64();
        var typeName = reader.ReadString();
        var method = reader.ReadString();
        var caller = reader.ReadUInt32();
        var argumentsStart = reader.Position;
        if (!byEntityType.TryGetValue((entity, typeName), out var script))
        {
            Log(ScriptLogLevel.Warn, $"RPC {method} arrived for a behavior {typeName} this game does not have.");
            return;
        }
        var info = RpcMethod.Of(script.GetType(), method);
        if (info is null || info.Target != target)
        {
            Log(ScriptLogLevel.Warn, $"RPC {typeName}.{method} is not an RPC of that kind here.");
            return;
        }
        var args = new object?[info.Parameters.Length];
        for (var index = 0; index < args.Length; ++index)
            args[index] = NetValues.Read(reader, info.Parameters[index], host);

        if (Role == NetRole.Client)
        {
            Invoke(script, info, args, caller == 0 ? null : FindPlayer(caller));
            return;
        }

        // On the server every message comes from a player.
        if (!info.AnyPlayer && OwnerOf(entity) != from)
        {
            Log(ScriptLogLevel.Warn,
                $"Player {from} called {typeName}.{method} on an object they do not own; it was ignored.");
            return;
        }
        var callerPlayer = FindPlayer(from);
        switch (target)
        {
        case RpcTarget.Server:
            Invoke(script, info, args, callerPlayer);
            break;
        case RpcTarget.Owner:
            var owner = OwnerOf(entity);
            if (owner == 0) Invoke(script, info, args, callerPlayer);
            else Forward(script, owner, info, entity, typeName, from, bytes.AsSpan(argumentsStart));
            break;
        default:
            Invoke(script, info, args, callerPlayer);
            foreach (var player in players)
                if (player.Id != from)
                    Forward(script, player.Id, info, entity, typeName, from, bytes.AsSpan(argumentsStart));
            break;
        }
    }

    private void Forward(SagaScript script, uint to, RpcMethod info, long entity, string typeName, uint caller,
        ReadOnlySpan<byte> arguments)
    {
        writer.Clear();
        writer.Write((byte)info.Target);
        writer.Write(entity);
        writer.Write(typeName);
        writer.Write(info.Name);
        writer.Write(caller);
        writer.WriteRaw(arguments);
        Send(to, RpcChannel, writer.Bytes, info.Reliable, script);
    }

    private void Invoke(SagaScript script, RpcMethod info, object?[] args, Player? caller)
    {
        incoming = (script, info.Name);
        CurrentCaller = caller;
        try
        {
            info.Method.Invoke(script, args);
        }
        catch (TargetInvocationException ex)
        {
            Report(script, $"RPC {info.Name} failed", ex.InnerException ?? ex);
        }
        finally
        {
            incoming = null;
        }
    }

    // ─── [Sync] ─────────────────────────────────────────────────────────────
    // Message: entity, behavior type, then each [Sync] member in declaration order.

    private static void WriteSyncHeader(NetWriter message, SagaScript script)
    {
        message.Write(script.Context.Self.EntityHandle);
        message.Write(TypeKey(script.GetType()));
    }

    private void ReceiveSync(uint from, byte[] bytes)
    {
        var reader = new NetReader(bytes);
        var entity = reader.ReadInt64();
        var typeName = reader.ReadString();
        if (entity == 0)
        {
            ReceiveValues(from, typeName, reader);
            return;
        }
        if (!byEntityType.TryGetValue((entity, typeName), out var script)) return;
        if (Role == NetRole.Server)
        {
            // Only the owner of a player-run behavior may change its values.
            if (SideOf(script.GetType()) != Side.Owner || from == 0 || OwnerOf(entity) != from) return;
            ApplySync(script, reader);
            relayedSync[(entity, typeName)] = bytes;
            foreach (var player in players)
                if (player.Id != from) Send(player.Id, SyncChannel, bytes, true, script);
            return;
        }
        if (IsAuthority(script)) return;
        ApplySync(script, reader);
    }

    private void ApplySync(SagaScript script, NetReader reader)
    {
        var members = SyncMembers.Of(script.GetType());
        var values = new object?[members.Length];
        for (var index = 0; index < members.Length; ++index)
            values[index] = NetValues.Read(reader, members[index].Type, host);
        try
        {
            for (var index = 0; index < members.Length; ++index) members[index].Set(script, values[index]);
        }
        catch (Exception ex)
        {
            Report(script, "Setting a [Sync] value failed", ex);
        }
    }

    /// <summary>Gives a player who just joined every [Sync] value they missed.</summary>
    private void SendSyncTo(uint player)
    {
        foreach (var (script, state) in syncStates)
        {
            if (state.LastSent is null || !IsAuthority(script)) continue;
            writer.Clear();
            WriteSyncHeader(writer, script);
            writer.WriteRaw(state.LastSent);
            Send(player, SyncChannel, writer.Bytes, true, script);
        }
        foreach (var (key, bytes) in relayedSync)
            Send(player, SyncChannel, bytes, true, byEntityType.GetValueOrDefault(key));
    }

    // ─── Game numbers ───────────────────────────────────────────────────────
    // Message: entity 0, "@values" (server to players: name, value…),
    // "@changes" (a player to the server: name, added, value…), "@message"
    // (the server to players, or a player to the server: text), "@say"
    // (the server to players: text, seconds) or "@ui" (the server to one
    // player: what, text, name, number).

    private const string ValuesKey = "@values";
    private const string ChangesKey = "@changes";
    private const string MessageKey = "@message";
    private const string SayKey = "@say";

    /// <summary>Sends a message from the server to every player's machine: entity 0, "@message", the text.</summary>
    public bool SendToPlayers(string message)
    {
        EnsureInfo();
        if (Role != NetRole.Server) return false;
        writer.Clear();
        writer.Write(0L);
        writer.Write(MessageKey);
        writer.Write(message);
        return Send(ScriptNet.Everyone, SyncChannel, writer.Bytes, true);
    }

    /// <summary>Sends a message from a player's machine to the server: entity 0, "@message", the text.</summary>
    public bool SendToServer(string message)
    {
        EnsureInfo();
        if (Role != NetRole.Client) return false;
        writer.Clear();
        writer.Write(0L);
        writer.Write(MessageKey);
        writer.Write(message);
        return Send(ScriptNet.Server, SyncChannel, writer.Bytes, true);
    }

    private const string UiKey = "@ui";

    /// <summary>
    /// Shows something on one player's screen with the UI package: entity 0,
    /// "@ui", what (message, title, bar or clear), the text, the bar's name, a number.
    /// </summary>
    public bool SendUi(uint player, byte what, string text, string name, float number)
    {
        EnsureInfo();
        if (Role != NetRole.Server || player == ScriptNet.Server) return false;
        writer.Clear();
        writer.Write(0L);
        writer.Write(UiKey);
        writer.Write(what);
        writer.Write(text);
        writer.Write(name);
        writer.Write(number);
        return Send(player, SyncChannel, writer.Bytes, true);
    }

    /// <summary>Shows words on every player's screen: entity 0, "@say", the text, the seconds.</summary>
    public bool SayToPlayers(string message, float seconds)
    {
        EnsureInfo();
        if (Role != NetRole.Server) return false;
        writer.Clear();
        writer.Write(0L);
        writer.Write(SayKey);
        writer.Write(message ?? "");
        writer.Write(seconds);
        return Send(ScriptNet.Everyone, SyncChannel, writer.Bytes, true);
    }

    /// <summary>Sends what changed in the game numbers, once a frame.</summary>
    private void SendValues(GameSession session)
    {
        if (session.ValuesSentBatch == batch) return;
        session.ValuesSentBatch = batch;
        EnsureInfo();
        switch (Role)
        {
        case NetRole.Server:
            var changed = session.Values.TakeChanged();
            if (changed.Count > 0) SendValuesTo(ScriptNet.Everyone, changed);
            break;
        case NetRole.Client:
            var changes = session.Values.TakeRequests();
            SendInParts(ScriptNet.Server, ChangesKey, changes, (message, item) =>
            {
                message.Write(item.Name);
                message.Write(item.Add);
                message.Write(item.Value);
            }, item => item.Name);
            break;
        default:
            session.Values.TakeChanged();
            break;
        }
    }

    private void SendValuesTo(uint to, List<(string Name, float Value)> values) =>
        SendInParts(to, ValuesKey, values, (message, item) =>
        {
            message.Write(item.Name);
            message.Write(item.Value);
        }, item => item.Name);

    /// <summary>Sends the items in as few messages as fit under the message size.</summary>
    private void SendInParts<T>(uint to, string kind, List<T> items, Action<NetWriter, T> write,
        Func<T, string> nameOf)
    {
        var count = 0;
        foreach (var item in items)
        {
            // A name, its length and at most a flag and a number.
            var size = System.Text.Encoding.UTF8.GetByteCount(nameOf(item)) + 4 + 1 + 4;
            if (size + 64 > ScriptNet.MaxMessageBytes)
            {
                Log(ScriptLogLevel.Warn, $"The game number '{nameOf(item)[..32]}…' has too long a name to send.");
                continue;
            }
            if (count > 0 && writer.Length + size > ScriptNet.MaxMessageBytes)
            {
                Send(to, SyncChannel, writer.Bytes, true);
                count = 0;
            }
            if (count == 0)
            {
                writer.Clear();
                writer.Write(0L);
                writer.Write(kind);
            }
            write(writer, item);
            ++count;
        }
        if (count > 0) Send(to, SyncChannel, writer.Bytes, true);
    }

    private void ReceiveValues(uint from, string kind, NetReader reader)
    {
        if (scripts.Count == 0) return;
        var session = scripts[0].Session;
        // The server sends messages and words to everyone; a player sends messages to the server only.
        if (kind == MessageKey && (Role == NetRole.Client ? from == ScriptNet.Server : Role == NetRole.Server && from != 0))
        {
            var message = reader.ReadString();
            if (message.Length > 0) session.Messages.Send(message);
            return;
        }
        if (kind == UiKey)
        {
            if (Role != NetRole.Client || from != ScriptNet.Server) return;
            var what = reader.ReadByte();
            var text = reader.ReadString();
            var name = reader.ReadString();
            var number = reader.ReadSingle();
            var board = session.Board;
            switch (what)
            {
            case ScreenBoard.UiMessage:
                session.Say(text, number);
                break;
            case ScreenBoard.UiTitle:
                board.SetPiece(ScreenBoard.Title, text);
                break;
            case ScreenBoard.UiBar:
                if (name.Length > 0 && float.IsFinite(number)) board.SetBar(name, Math.Clamp(number, 0f, 100f));
                break;
            case ScreenBoard.UiClear:
                board.Clear();
                break;
            }
            return;
        }
        if (kind == SayKey)
        {
            if (Role != NetRole.Client || from != ScriptNet.Server) return;
            var words = reader.ReadString();
            session.Say(words, reader.ReadSingle());
            return;
        }
        var values = session.Values;
        if (kind == ValuesKey && Role == NetRole.Client && from == ScriptNet.Server)
        {
            while (reader.Remaining > 0) values.Receive(reader.ReadString(), reader.ReadSingle());
        }
        else if (kind == ChangesKey && Role == NetRole.Server && from != 0)
        {
            while (reader.Remaining > 0)
            {
                var name = reader.ReadString();
                var add = reader.ReadBool();
                var value = reader.ReadSingle();
                if (float.IsFinite(value)) values.Request(name, add, value);
            }
        }
    }

    // ─── Helpers ────────────────────────────────────────────────────────────

    private static string TypeKey(Type type) => type.FullName ?? type.Name;

    private void Report(SagaScript script, string what, Exception ex) =>
        Log(ScriptLogLevel.Error, $"{script.GetType().Name}: {what}: {ex.GetType().Name}: {ex.Message}");

    private void Log(ScriptLogLevel level, string message) => host?.Log(level, message);

    private sealed class SyncState
    {
        public byte[]? LastSent;
        public float SentAt;
    }
}

/// <summary>A method marked [Rpc.Server], [Rpc.Owner] or [Rpc.All].</summary>
internal sealed class RpcMethod
{
    private static readonly ConcurrentDictionary<(Type, string), RpcMethod?> cache = new();

    private RpcMethod(MethodInfo method, Rpc.RpcAttribute attribute)
    {
        Method = method;
        Name = method.Name;
        Target = attribute.Target;
        Reliable = attribute.Reliable;
        AnyPlayer = attribute.AnyPlayer;
        Parameters = method.GetParameters().Select(parameter => parameter.ParameterType).ToArray();
        foreach (var type in Parameters) NetValues.Check(type, $"{method.DeclaringType?.Name}.{Name}");
    }

    public MethodInfo Method { get; }
    public string Name { get; }
    public RpcTarget Target { get; }
    public bool Reliable { get; }
    public bool AnyPlayer { get; }
    public Type[] Parameters { get; }

    public static RpcMethod? Of(Type type, string name) => cache.GetOrAdd((type, name), static key =>
    {
        const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic;
        for (var current = key.Item1; current is not null; current = current.BaseType)
        {
            foreach (var method in current.GetMethods(flags | BindingFlags.DeclaredOnly))
            {
                if (method.Name != key.Item2) continue;
                var attribute = method.GetCustomAttribute<Rpc.RpcAttribute>(inherit: true);
                if (attribute is not null) return new RpcMethod(method, attribute);
            }
        }
        return null;
    });
}

/// <summary>The [Sync] fields and properties of a behavior type, in a fixed order.</summary>
internal sealed class SyncMembers
{
    private static readonly ConcurrentDictionary<Type, SyncMembers[]> cache = new();

    private readonly FieldInfo? field;
    private readonly PropertyInfo? property;

    private SyncMembers(FieldInfo? field, PropertyInfo? property, Type type)
    {
        this.field = field;
        this.property = property;
        Type = type;
    }

    public Type Type { get; }

    public object? Get(SagaScript script) => field is not null ? field.GetValue(script) : property!.GetValue(script);

    public void Set(SagaScript script, object? value)
    {
        if (field is not null) field.SetValue(script, value);
        else property!.SetValue(script, value);
    }

    public static SyncMembers[] Of(Type type) => cache.GetOrAdd(type, static t =>
    {
        const BindingFlags flags = BindingFlags.Instance | BindingFlags.Public | BindingFlags.NonPublic |
            BindingFlags.DeclaredOnly;
        var members = new List<SyncMembers>();
        var chain = new Stack<Type>();
        for (var current = t; current is not null && current != typeof(SagaScript); current = current.BaseType)
            chain.Push(current);
        // Base classes first, then by name, so every machine reads them in the same order.
        foreach (var current in chain)
        {
            foreach (var field in current.GetFields(flags).Where(item => item.IsDefined(typeof(SyncAttribute)))
                         .OrderBy(item => item.Name, StringComparer.Ordinal))
            {
                NetValues.Check(field.FieldType, $"[Sync] {t.Name}.{field.Name}");
                members.Add(new SyncMembers(field, null, field.FieldType));
            }
            foreach (var property in current.GetProperties(flags)
                         .Where(item => item.IsDefined(typeof(SyncAttribute)))
                         .OrderBy(item => item.Name, StringComparer.Ordinal))
            {
                if (!property.CanRead || !property.CanWrite)
                    throw new NotSupportedException($"[Sync] {t.Name}.{property.Name} needs a getter and a setter.");
                NetValues.Check(property.PropertyType, $"[Sync] {t.Name}.{property.Name}");
                members.Add(new SyncMembers(null, property, property.PropertyType));
            }
        }
        return members.ToArray();
    });
}

/// <summary>Writes and reads the value types RPC arguments and [Sync] members may have.</summary>
internal static class NetValues
{
    public static void Check(Type type, string where)
    {
        if (!Supported(type))
            throw new NotSupportedException(
                $"{where} uses {type.Name}, which cannot be sent. Use a number, text, true or false, " +
                "Vector3, Color, GameObject, Player, an enum, byte[] or an INetSerializable type.");
    }

    private static bool Supported(Type type) =>
        type == typeof(bool) || type == typeof(byte) || type == typeof(int) || type == typeof(uint) ||
        type == typeof(long) || type == typeof(float) || type == typeof(double) || type == typeof(string) ||
        type == typeof(Vector3) || type == typeof(Color) || type == typeof(GameObject) ||
        type == typeof(Player) || type == typeof(byte[]) || type.IsEnum ||
        (typeof(INetSerializable).IsAssignableFrom(type) && !type.IsAbstract &&
            (type.IsValueType || type.GetConstructor(Type.EmptyTypes) is not null));

    public static void Write(NetWriter writer, Type type, object? value)
    {
        if (type == typeof(bool)) writer.Write((bool)value!);
        else if (type == typeof(byte)) writer.Write((byte)value!);
        else if (type == typeof(int)) writer.Write((int)value!);
        else if (type == typeof(uint)) writer.Write((uint)value!);
        else if (type == typeof(long)) writer.Write((long)value!);
        else if (type == typeof(float)) writer.Write((float)value!);
        else if (type == typeof(double)) writer.Write((double)value!);
        else if (type == typeof(string)) writer.Write((string?)value);
        else if (type == typeof(Vector3)) writer.Write((Vector3)value!);
        else if (type == typeof(Color)) writer.Write((Color)value!);
        else if (type == typeof(GameObject)) writer.Write(((GameObject?)value)?.EntityHandle ?? 0L);
        else if (type == typeof(Player)) writer.Write(((Player?)value)?.Id ?? 0u);
        else if (type == typeof(byte[])) writer.Write(((byte[]?)value ?? Array.Empty<byte>()).AsSpan());
        else if (type.IsEnum) writer.Write(Convert.ToInt64(value));
        else if (value is INetSerializable serializable)
        {
            writer.Write(true);
            serializable.Write(writer);
        }
        else writer.Write(false);
    }

    public static object? Read(NetReader reader, Type type, NativeScriptHost? host)
    {
        if (type == typeof(bool)) return reader.ReadBool();
        if (type == typeof(byte)) return reader.ReadByte();
        if (type == typeof(int)) return reader.ReadInt32();
        if (type == typeof(uint)) return reader.ReadUInt32();
        if (type == typeof(long)) return reader.ReadInt64();
        if (type == typeof(float)) return reader.ReadSingle();
        if (type == typeof(double)) return reader.ReadDouble();
        if (type == typeof(string)) return reader.ReadString();
        if (type == typeof(Vector3)) return reader.ReadVector3();
        if (type == typeof(Color)) return reader.ReadColor();
        if (type == typeof(GameObject))
        {
            var handle = reader.ReadInt64();
            return handle == 0 ? null : new GameObject(host, handle);
        }
        if (type == typeof(Player)) return NetHub.Instance.FindPlayer(reader.ReadUInt32());
        if (type == typeof(byte[])) return reader.ReadBytes();
        if (type.IsEnum) return Enum.ToObject(type, reader.ReadInt64());
        if (!reader.ReadBool()) return type.IsValueType ? Activator.CreateInstance(type) : null;
        var value = (INetSerializable)Activator.CreateInstance(type)!;
        value.Read(reader);
        return value;
    }
}
