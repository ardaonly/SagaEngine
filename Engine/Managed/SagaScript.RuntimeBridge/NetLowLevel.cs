// SPDX-License-Identifier: MPL-2.0
/// @file NetLowLevel.cs
/// @brief com.saga.net low level: raw messages, byte writers and readers, ownership.
///
/// Everything a behavior needs to build its own protocol: send bytes on a
/// channel, read them back, hand an object to a player. The high level
/// (players, [Rpc.*], [Sync]) in NetHighLevel.cs is built on these calls.

using System.Buffers.Binary;
using System.Text;

namespace SagaEngine.Scripting;

/// <summary>Which machine this process is in a multiplayer game.</summary>
public enum NetRole
{
    /// <summary>Single player: this process runs everything.</summary>
    Offline = 0,

    /// <summary>The server: runs the rules and decides the score.</summary>
    Server = 1,

    /// <summary>One player's machine, joined to a server.</summary>
    Client = 2,
}

/// <summary>A value that knows how to write itself into a message and read itself back.</summary>
/// <remarks>Needs a public constructor without parameters to be used as an RPC argument.</remarks>
public interface INetSerializable
{
    void Write(NetWriter writer);
    void Read(NetReader reader);
}

/// <summary>Builds a message. Numbers are little endian; text is UTF-8 with a length in front.</summary>
public sealed class NetWriter
{
    private byte[] buffer;

    public NetWriter(int capacity = 64)
    {
        buffer = new byte[Math.Max(capacity, 16)];
    }

    /// <summary>Bytes written so far.</summary>
    public int Length { get; private set; }

    /// <summary>The written bytes; valid until the next write.</summary>
    public ReadOnlySpan<byte> Bytes => buffer.AsSpan(0, Length);

    /// <summary>Starts again from an empty message, keeping the buffer.</summary>
    public void Clear() => Length = 0;

    public byte[] ToArray() => Bytes.ToArray();

    public void Write(bool value) => Write((byte)(value ? 1 : 0));

    public void Write(byte value)
    {
        Grow(1);
        buffer[Length++] = value;
    }

    public void Write(int value)
    {
        Grow(4);
        BinaryPrimitives.WriteInt32LittleEndian(buffer.AsSpan(Length), value);
        Length += 4;
    }

    public void Write(uint value)
    {
        Grow(4);
        BinaryPrimitives.WriteUInt32LittleEndian(buffer.AsSpan(Length), value);
        Length += 4;
    }

    public void Write(long value)
    {
        Grow(8);
        BinaryPrimitives.WriteInt64LittleEndian(buffer.AsSpan(Length), value);
        Length += 8;
    }

    public void Write(float value)
    {
        Grow(4);
        BinaryPrimitives.WriteSingleLittleEndian(buffer.AsSpan(Length), value);
        Length += 4;
    }

    public void Write(double value)
    {
        Grow(8);
        BinaryPrimitives.WriteDoubleLittleEndian(buffer.AsSpan(Length), value);
        Length += 8;
    }

    public void Write(string? value)
    {
        value ??= string.Empty;
        var count = Encoding.UTF8.GetByteCount(value);
        if (count > ushort.MaxValue) throw new ArgumentException("Text is too long for one message.", nameof(value));
        Grow(2 + count);
        BinaryPrimitives.WriteUInt16LittleEndian(buffer.AsSpan(Length), (ushort)count);
        Length += 2;
        Length += Encoding.UTF8.GetBytes(value, buffer.AsSpan(Length));
    }

    public void Write(Vector3 value)
    {
        Write(value.X);
        Write(value.Y);
        Write(value.Z);
    }

    public void Write(Color value)
    {
        Write(value.R);
        Write(value.G);
        Write(value.B);
        Write(value.A);
    }

    /// <summary>Writes the object so every machine finds the same one. Works for objects in the scene.</summary>
    public void Write(GameObject value) => Write(value.EntityHandle);

    public void Write(INetSerializable value) => value.Write(this);

    /// <summary>Writes the bytes with their length in front.</summary>
    public void Write(ReadOnlySpan<byte> bytes)
    {
        Write(bytes.Length);
        WriteRaw(bytes);
    }

    /// <summary>Writes the bytes as they are, without a length.</summary>
    public void WriteRaw(ReadOnlySpan<byte> bytes)
    {
        Grow(bytes.Length);
        bytes.CopyTo(buffer.AsSpan(Length));
        Length += bytes.Length;
    }

    private void Grow(int more)
    {
        if (Length + more <= buffer.Length) return;
        Array.Resize(ref buffer, Math.Max(buffer.Length * 2, Length + more));
    }
}

/// <summary>Reads a message written by <see cref="NetWriter"/>, in the same order.</summary>
/// <remarks>Reading past the end throws <see cref="InvalidDataException"/>; the message is then dropped.</remarks>
public sealed class NetReader
{
    private readonly byte[] buffer;
    private readonly int end;

    public NetReader(byte[] bytes) : this(bytes, 0, bytes.Length)
    {
    }

    public NetReader(byte[] bytes, int offset, int count)
    {
        if ((uint)offset > (uint)bytes.Length || (uint)count > (uint)(bytes.Length - offset))
            throw new ArgumentOutOfRangeException(nameof(count));
        buffer = bytes;
        Position = offset;
        end = offset + count;
    }

    /// <summary>The player who sent the message; 0 when the server sent it.</summary>
    public uint From { get; internal set; }

    /// <summary>The channel the message came on.</summary>
    public int Channel { get; internal set; }

    public int Position { get; private set; }

    /// <summary>Bytes left to read.</summary>
    public int Remaining => end - Position;

    public bool ReadBool() => ReadByte() != 0;

    public byte ReadByte() => Take(1)[0];

    public int ReadInt32() => BinaryPrimitives.ReadInt32LittleEndian(Take(4));

    public uint ReadUInt32() => BinaryPrimitives.ReadUInt32LittleEndian(Take(4));

    public long ReadInt64() => BinaryPrimitives.ReadInt64LittleEndian(Take(8));

    public float ReadSingle() => BinaryPrimitives.ReadSingleLittleEndian(Take(4));

    public double ReadDouble() => BinaryPrimitives.ReadDoubleLittleEndian(Take(8));

    public string ReadString()
    {
        var count = BinaryPrimitives.ReadUInt16LittleEndian(Take(2));
        return Encoding.UTF8.GetString(Take(count));
    }

    public Vector3 ReadVector3() => new(ReadSingle(), ReadSingle(), ReadSingle());

    public Color ReadColor() => new(ReadSingle(), ReadSingle(), ReadSingle(), ReadSingle());

    /// <summary>The handle written by <see cref="NetWriter.Write(GameObject)"/>.</summary>
    public long ReadEntityHandle() => ReadInt64();

    public T Read<T>() where T : INetSerializable, new()
    {
        var value = new T();
        value.Read(this);
        return value;
    }

    /// <summary>Bytes written with their length in front.</summary>
    public byte[] ReadBytes()
    {
        var count = ReadInt32();
        if (count < 0) throw new InvalidDataException("Negative length in message.");
        return Take(count).ToArray();
    }

    /// <summary>Everything not read yet.</summary>
    public ReadOnlySpan<byte> ReadRemaining() => Take(Remaining);

    private ReadOnlySpan<byte> Take(int count)
    {
        if (count < 0 || count > Remaining)
            throw new InvalidDataException("The message ended before everything was read.");
        var span = buffer.AsSpan(Position, count);
        Position += count;
        return span;
    }
}

/// <summary>
/// Raw networking for one behavior, as <c>Net</c>. Messages go player → server
/// or server → player; a player reaches other players through the server.
/// Offline nothing is sent and no message arrives.
/// </summary>
public sealed class ScriptNet
{
    /// <summary>The server's id as a message target or sender.</summary>
    public const uint Server = 0;

    /// <summary>Send target for every player (server only).</summary>
    public const uint Everyone = 0xFFFFFFFE;

    /// <summary>First channel a game may use; 0 and 1 carry RPCs and [Sync] values.</summary>
    public const int FirstChannel = 2;

    /// <summary>Channels run from 0 to <c>ChannelCount - 1</c>.</summary>
    public const int ChannelCount = 1024;

    /// <summary>Largest message, in bytes.</summary>
    public const int MaxMessageBytes = 1100;

    private readonly SagaScript owner;

    internal ScriptNet(SagaScript owner)
    {
        this.owner = owner;
    }

    private NetHub Hub => NetHub.Instance;

    public NetRole Role => Hub.Role;

    public bool IsServer => Role == NetRole.Server;

    public bool IsClient => Role == NetRole.Client;

    public bool IsOffline => Role == NetRole.Offline;

    /// <summary>This machine's player id: 0 on the server and offline.</summary>
    public uint LocalPlayer => Hub.LocalPlayerId;

    /// <summary>How many times messages were read since the game started; one per frame.</summary>
    public long Tick => Hub.Tick;

    /// <summary>The ids of everyone playing.</summary>
    public IReadOnlyList<uint> Players => Hub.PlayerIds;

    public string PlayerName(uint player) => Hub.FindPlayer(player)?.Name ?? string.Empty;

    /// <summary>The player who moves the object; 0 when the server does.</summary>
    public uint OwnerOf(GameObject target) => Hub.OwnerOf(target.EntityHandle);

    /// <summary>Hands the object to a player, or back to the server with 0. Server only.</summary>
    public bool SetOwner(GameObject target, uint player) => Hub.SetOwner(target.EntityHandle, player);

    /// <summary>
    /// Sends bytes on a channel from <see cref="FirstChannel"/> up. A player can only
    /// send to <see cref="Server"/>; the server sends to one player or <see cref="Everyone"/>.
    /// Reliable messages arrive once and in order; unreliable ones may not arrive.
    /// </summary>
    public bool Send(uint to, int channel, ReadOnlySpan<byte> bytes, bool reliable = true)
    {
        CheckChannel(channel);
        return Hub.Send(to, channel, bytes, reliable, owner);
    }

    public bool Send(uint to, int channel, NetWriter message, bool reliable = true) =>
        Send(to, channel, message.Bytes, reliable);

    /// <summary>
    /// Calls <paramref name="handler"/> for every message on the channel, once per
    /// message, before the behavior's next update. The handler stays until the
    /// behavior is removed.
    /// </summary>
    public void Listen(int channel, Action<NetReader> handler)
    {
        CheckChannel(channel);
        Hub.Listen(owner, channel, handler);
    }

    /// <summary>Round trip time to the player in milliseconds, or to the server on a player's machine.</summary>
    public float RoundTripMs(uint player = Server) => Hub.RoundTripMs(player);

    private static void CheckChannel(int channel)
    {
        if (channel < FirstChannel || channel >= ChannelCount)
            throw new ArgumentOutOfRangeException(nameof(channel),
                $"Game channels run from {FirstChannel} to {ChannelCount - 1}.");
    }
}
