// SPDX-License-Identifier: MPL-2.0
// High-level value types and helpers used directly by behaviors: vectors,
// colors, time and random numbers. Everything here is a value type or lives on
// the behavior, so using it allocates nothing.
using System.Globalization;

namespace SagaEngine.Scripting;

/// <summary>A point or direction in the world, in meters.</summary>
public readonly record struct Vector3(float X, float Y, float Z)
{
    public static Vector3 Zero => new(0, 0, 0);
    public static Vector3 One => new(1, 1, 1);
    public static Vector3 Up => new(0, 1, 0);
    public static Vector3 Down => new(0, -1, 0);
    public static Vector3 Right => new(1, 0, 0);
    public static Vector3 Left => new(-1, 0, 0);
    /// <summary>Saga's forward is -Z, like the camera.</summary>
    public static Vector3 Forward => new(0, 0, -1);
    public static Vector3 Back => new(0, 0, 1);

    public float Length => MathF.Sqrt(X * X + Y * Y + Z * Z);

    /// <summary>Same direction with length 1, or zero when the vector is zero.</summary>
    public Vector3 Normalized
    {
        get
        {
            var length = Length;
            return length > 1e-6f ? this / length : Zero;
        }
    }

    public static Vector3 operator +(Vector3 a, Vector3 b) => new(a.X + b.X, a.Y + b.Y, a.Z + b.Z);
    public static Vector3 operator -(Vector3 a, Vector3 b) => new(a.X - b.X, a.Y - b.Y, a.Z - b.Z);
    public static Vector3 operator -(Vector3 a) => new(-a.X, -a.Y, -a.Z);
    public static Vector3 operator *(Vector3 a, float scale) => new(a.X * scale, a.Y * scale, a.Z * scale);
    public static Vector3 operator *(float scale, Vector3 a) => a * scale;
    public static Vector3 operator /(Vector3 a, float scale) => new(a.X / scale, a.Y / scale, a.Z / scale);

    public static float Distance(Vector3 a, Vector3 b) => (a - b).Length;
    public static float Dot(Vector3 a, Vector3 b) => a.X * b.X + a.Y * b.Y + a.Z * b.Z;
    public static Vector3 Cross(Vector3 a, Vector3 b) =>
        new(a.Y * b.Z - a.Z * b.Y, a.Z * b.X - a.X * b.Z, a.X * b.Y - a.Y * b.X);

    /// <summary>Point between <paramref name="a"/> and <paramref name="b"/>; t is clamped to 0..1.</summary>
    public static Vector3 Lerp(Vector3 a, Vector3 b, float t) => a + (b - a) * Math.Clamp(t, 0f, 1f);

    public override string ToString() => string.Create(CultureInfo.InvariantCulture, $"({X}, {Y}, {Z})");
}

/// <summary>What a raycast hit: the object, where, the surface direction there and how far away.</summary>
public readonly record struct RaycastHit(GameObject Object, Vector3 Point, Vector3 Normal, float Distance);

/// <summary>Where a walk took an object and what it bumped into on the way.</summary>
public readonly record struct CharacterMove(Vector3 Position, bool Grounded, Vector3 GroundNormal,
    bool HitWall, bool HitCeiling)
{
    /// <summary>A solid prevented the character from escaping an overlap on this move.</summary>
    public bool Crushed { get; init; }
}

/// <summary>A color with red, green, blue and alpha from 0 to 1.</summary>
public readonly record struct Color(float R, float G, float B, float A = 1f)
{
    public static Color White => new(1, 1, 1);
    public static Color Black => new(0, 0, 0);
    public static Color Gray => new(0.5f, 0.5f, 0.5f);
    public static Color Red => new(0.9f, 0.16f, 0.16f);
    public static Color Orange => new(1f, 0.55f, 0.1f);
    public static Color Yellow => new(1f, 0.88f, 0.2f);
    public static Color Gold => new(1f, 0.76f, 0.2f);
    public static Color Green => new(0.2f, 0.75f, 0.3f);
    public static Color Blue => new(0.2f, 0.45f, 0.95f);
    public static Color Purple => new(0.6f, 0.3f, 0.85f);
    public static Color Pink => new(1f, 0.45f, 0.7f);
    public static Color Clear => new(1, 1, 1, 0);

    /// <summary>Reads "#RRGGBB" or "#RRGGBBAA". Returns white when the text is not a color.</summary>
    public static Color FromHex(string hex)
    {
        var digits = hex.AsSpan().TrimStart('#');
        if ((digits.Length != 6 && digits.Length != 8) ||
            !uint.TryParse(digits, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var value))
            return White;
        if (digits.Length == 6) value = (value << 8) | 0xFF;
        return new Color(((value >> 24) & 0xFF) / 255f, ((value >> 16) & 0xFF) / 255f,
            ((value >> 8) & 0xFF) / 255f, (value & 0xFF) / 255f);
    }

    /// <summary>Color between <paramref name="a"/> and <paramref name="b"/>; t is clamped to 0..1.</summary>
    public static Color Lerp(Color a, Color b, float t)
    {
        t = Math.Clamp(t, 0f, 1f);
        return new Color(a.R + (b.R - a.R) * t, a.G + (b.G - a.G) * t,
            a.B + (b.B - a.B) * t, a.A + (b.A - a.A) * t);
    }
}

/// <summary>Time as seen by one behavior.</summary>
public sealed class SagaTime
{
    /// <summary>Seconds since the previous update.</summary>
    public float Delta { get; private set; }

    /// <summary>Seconds since this behavior started.</summary>
    public float Elapsed { get; private set; }

    internal void Pause() => Delta = 0f;

    /// <summary>Updates this behavior has run.</summary>
    public long Frame { get; private set; }

    internal void Advance(float deltaTime)
    {
        Delta = deltaTime;
        Elapsed += deltaTime;
        ++Frame;
    }
}

/// <summary>
/// Random numbers that repeat: the same behavior on the same object gets the
/// same sequence every time the game runs.
/// </summary>
public sealed class SagaRandom
{
    private ulong state;

    internal SagaRandom(ulong seed) => Reseed(seed);

    /// <summary>Starts the sequence again from <paramref name="seed"/>.</summary>
    [SagaBlock(Level = BlockLevel.Low)]
    public void Reseed(ulong seed) => state = seed == 0 ? 0x9E3779B97F4A7C15UL : seed;

    /// <summary>A number from 0 up to, not including, 1.</summary>
    public float Value => (Next() >> 40) * (1f / (1 << 24));

    /// <summary>A whole number from <paramref name="min"/> up to, not including, <paramref name="max"/>.</summary>
    public int Range(int min, int max) =>
        max <= min ? min : min + (int)((Next() >> 32) % (ulong)((long)max - min));

    /// <summary>A number from <paramref name="min"/> to <paramref name="max"/>.</summary>
    public float Range(float min, float max) => min + (max - min) * Value;

    /// <summary>True with the given chance, from 0 (never) to 1 (always).</summary>
    public bool Chance(float probability) => Value < probability;

    /// <summary>One of the given items.</summary>
    public T Pick<T>(ReadOnlySpan<T> items) => items.IsEmpty ? default! : items[Range(0, items.Length)];

    // SplitMix64: small, fast and good enough for gameplay.
    private ulong Next()
    {
        var z = state += 0x9E3779B97F4A7C15UL;
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
        return z ^ (z >> 31);
    }

    internal static ulong SeedFrom(string identity, long entityHandle)
    {
        // FNV-1a over the identity: stable across runs, unlike string.GetHashCode.
        var hash = 14695981039346656037UL;
        foreach (var character in identity)
        {
            hash ^= character;
            hash *= 1099511628211UL;
        }
        return hash ^ (ulong)entityHandle * 0x9E3779B97F4A7C15UL;
    }
}

internal static class Rotations
{
    private const float DegreesToRadians = MathF.PI / 180f;
    private const float RadiansToDegrees = 180f / MathF.PI;

    /// <summary>Euler angles in degrees, applied in Y, X, Z order, to a quaternion.</summary>
    public static (float X, float Y, float Z, float W) FromEuler(Vector3 degrees)
    {
        var (sx, cx) = MathF.SinCos(degrees.X * DegreesToRadians * 0.5f);
        var (sy, cy) = MathF.SinCos(degrees.Y * DegreesToRadians * 0.5f);
        var (sz, cz) = MathF.SinCos(degrees.Z * DegreesToRadians * 0.5f);
        return (
            cy * sx * cz + sy * cx * sz,
            sy * cx * cz - cy * sx * sz,
            cy * cx * sz - sy * sx * cz,
            cy * cx * cz + sy * sx * sz);
    }

    /// <summary>The inverse of <see cref="FromEuler"/>.</summary>
    public static Vector3 ToEuler(float x, float y, float z, float w)
    {
        var sinX = 2f * (w * x - y * z);
        var angleX = MathF.Abs(sinX) >= 1f ? MathF.CopySign(MathF.PI / 2f, sinX) : MathF.Asin(sinX);
        var angleY = MathF.Atan2(2f * (w * y + x * z), 1f - 2f * (x * x + y * y));
        var angleZ = MathF.Atan2(2f * (w * z + x * y), 1f - 2f * (x * x + z * z));
        return new Vector3(angleX * RadiansToDegrees, angleY * RadiansToDegrees, angleZ * RadiansToDegrees);
    }

    public static (float X, float Y, float Z, float W) Multiply(
        (float X, float Y, float Z, float W) a, (float X, float Y, float Z, float W) b) =>
        (a.W * b.X + a.X * b.W + a.Y * b.Z - a.Z * b.Y,
         a.W * b.Y - a.X * b.Z + a.Y * b.W + a.Z * b.X,
         a.W * b.Z + a.X * b.Y - a.Y * b.X + a.Z * b.W,
         a.W * b.W - a.X * b.X - a.Y * b.Y - a.Z * b.Z);
}
