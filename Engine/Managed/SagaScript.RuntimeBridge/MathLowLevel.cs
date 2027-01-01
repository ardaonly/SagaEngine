// SPDX-License-Identifier: MPL-2.0
// The Math package's building blocks (com.saga.math low level): curves
// through points, stable hashes and the state of a random stream.
namespace SagaEngine.Scripting;

/// <summary>Bezier curves: a smooth bend from one point to another, shaped by control points.</summary>
public static class Bezier
{
    /// <summary>A point on the curve from <paramref name="a"/> to <paramref name="b"/> bent toward <paramref name="control"/>.</summary>
    public static Vector3 Point(Vector3 a, Vector3 control, Vector3 b, float t)
    {
        t = Ease.Clamp01(t);
        var u = 1f - t;
        return a * (u * u) + control * (2f * u * t) + b * (t * t);
    }

    /// <summary>A point on the curve from <paramref name="a"/> to <paramref name="d"/> with two control points.</summary>
    public static Vector3 Point(Vector3 a, Vector3 b, Vector3 c, Vector3 d, float t)
    {
        t = Ease.Clamp01(t);
        var u = 1f - t;
        return a * (u * u * u) + b * (3f * u * u * t) + c * (3f * u * t * t) + d * (t * t * t);
    }

    /// <summary>Which way, and how fast, the cubic curve moves at <paramref name="t"/>.</summary>
    public static Vector3 Tangent(Vector3 a, Vector3 b, Vector3 c, Vector3 d, float t)
    {
        t = Ease.Clamp01(t);
        var u = 1f - t;
        return (b - a) * (3f * u * u) + (c - b) * (6f * u * t) + (d - c) * (3f * t * t);
    }
}

/// <summary>
/// A smooth path that passes through every point, for a rail, a patrol
/// route or a camera fly-through. Distances are in meters along the path.
/// </summary>
public sealed class Spline
{
    private const int SamplesPerSegment = 32;
    private readonly Vector3[] points;
    private readonly float[] distances;

    /// <summary>A path through at least two points. A closed path joins the last point back to the first.</summary>
    public Spline(IReadOnlyList<Vector3> points, bool closed = false)
    {
        if (points is null || points.Count < 2)
            throw new ArgumentException("A spline needs at least two points.", nameof(points));
        this.points = points.ToArray();
        Closed = closed;
        distances = new float[Segments * SamplesPerSegment + 1];
        var previous = this.points[0];
        for (var sample = 1; sample < distances.Length; ++sample)
        {
            var next = Point((float)sample / (distances.Length - 1));
            distances[sample] = distances[sample - 1] + Vector3.Distance(previous, next);
            previous = next;
        }
    }

    /// <summary>How many points the path goes through.</summary>
    public int Count => points.Length;

    /// <summary>Whether the path joins its end back to its start.</summary>
    public bool Closed { get; }

    /// <summary>The path's length in meters, measured closely enough for movement.</summary>
    public float Length => distances[^1];

    /// <summary>A point by how far along the path it is, from 0 at the start to 1 at the end.</summary>
    public Vector3 Point(float t)
    {
        t = Closed ? Numbers.Wrap(t, 0f, 1f) : Ease.Clamp01(t);
        var scaled = t * Segments;
        var segment = Math.Min((int)scaled, Segments - 1);
        return CatmullRom(At(segment - 1), At(segment), At(segment + 1), At(segment + 2), scaled - segment);
    }

    /// <summary>The point <paramref name="distance"/> meters along the path. A closed path goes round again.</summary>
    public Vector3 PointAtDistance(float distance) => Point(ParameterAt(distance));

    /// <summary>The direction of travel, length 1, <paramref name="distance"/> meters along the path.</summary>
    public Vector3 DirectionAtDistance(float distance)
    {
        var t = ParameterAt(distance);
        const float step = 0.0005f;
        var from = Closed ? t - step : MathF.Max(0f, t - step);
        var to = Closed ? t + step : MathF.Min(1f, t + step);
        return (Point(to) - Point(from)).Normalized;
    }

    /// <summary>The Catmull-Rom curve from <paramref name="p1"/> to <paramref name="p2"/>, shaped by the points around them.</summary>
    public static Vector3 CatmullRom(Vector3 p0, Vector3 p1, Vector3 p2, Vector3 p3, float t)
    {
        t = Ease.Clamp01(t);
        var t2 = t * t;
        var t3 = t2 * t;
        return (p1 * 2f + (p2 - p0) * t + (p0 * 2f - p1 * 5f + p2 * 4f - p3) * t2 +
                (p1 * 3f - p0 - p2 * 3f + p3) * t3) * 0.5f;
    }

    private int Segments => Closed ? points.Length : points.Length - 1;

    private Vector3 At(int index) => Closed
        ? points[(index % points.Length + points.Length) % points.Length]
        : points[Math.Clamp(index, 0, points.Length - 1)];

    private float ParameterAt(float distance)
    {
        var length = Length;
        if (!(length > 0f)) return 0f;
        distance = Closed ? Numbers.Wrap(distance, 0f, length) : Math.Clamp(distance, 0f, length);
        var index = Array.BinarySearch(distances, distance);
        if (index >= 0) return (float)index / (distances.Length - 1);
        var upper = Math.Min(~index, distances.Length - 1);
        var lower = Math.Max(upper - 1, 0);
        var span = distances[upper] - distances[lower];
        var within = span > 0f ? (distance - distances[lower]) / span : 0f;
        return (lower + within) / (distances.Length - 1);
    }
}

/// <summary>
/// Stable hashes: the same numbers always give the same result, on every
/// machine. Use them to decide things per tile or per cell without storing
/// them. Add a seed as one more number to get a different pattern.
/// </summary>
public static class Hash
{
    /// <summary>A hash of one whole number.</summary>
    public static uint Of(int x) => Seeded(0, x);

    /// <summary>A hash of a grid cell.</summary>
    public static uint Of(int x, int y) => Seeded(0, x, y);

    /// <summary>A hash of a cell in space.</summary>
    public static uint Of(int x, int y, int z) => Seeded(0, x, y, z);

    /// <summary>A hash of some text, such as a name.</summary>
    public static uint Of(string text)
    {
        var hash = 2166136261u;
        foreach (var character in text ?? "")
            hash = unchecked((hash ^ character) * 16777619u);
        return Mix(hash);
    }

    /// <summary>A number from 0 up to, not including, 1 for a grid cell.</summary>
    public static float Unit(int x, int y) => (Of(x, y) >> 8) * (1f / (1 << 24));

    internal static uint Seeded(int seed, int x) =>
        Mix(unchecked((uint)x * 0x27D4EB2Du) ^ Mix(unchecked((uint)seed + 0x165667B1u)));

    internal static uint Seeded(int seed, int x, int y) =>
        Mix(unchecked((uint)y * 0x9E3779B1u) ^ Seeded(seed, x));

    internal static uint Seeded(int seed, int x, int y, int z) =>
        Mix(unchecked((uint)z * 0x85EBCA77u) ^ Seeded(seed, x, y));

    private static uint Mix(uint hash)
    {
        unchecked
        {
            hash ^= hash >> 16;
            hash *= 0x7FEB352Du;
            hash ^= hash >> 15;
            hash *= 0x846CA68Bu;
            hash ^= hash >> 16;
            return hash;
        }
    }
}

/// <summary>
/// Smooth noise with a seed of its own: each seed is a different map that
/// stays the same every time. <see cref="Noise"/> is the field with seed 0.
/// </summary>
public sealed class NoiseField(int seed)
{
    /// <summary>The seed this field was made with.</summary>
    public int Seed { get; } = seed;

    /// <summary>Noise along a line, from -1 to 1.</summary>
    public float Perlin(float x)
    {
        var cell = (int)MathF.Floor(x);
        var offset = x - cell;
        var a = Gradient1(Hash.Seeded(Seed, cell)) * offset;
        var b = Gradient1(Hash.Seeded(Seed, cell + 1)) * (offset - 1f);
        return Math.Clamp(Mix(a, b, Fade(offset)) * 2f, -1f, 1f);
    }

    /// <summary>Noise over a flat map, from -1 to 1.</summary>
    public float Perlin(float x, float y)
    {
        var cellX = (int)MathF.Floor(x);
        var cellY = (int)MathF.Floor(y);
        var offsetX = x - cellX;
        var offsetY = y - cellY;
        var fadeX = Fade(offsetX);
        var bottom = Mix(Gradient2(Hash.Seeded(Seed, cellX, cellY), offsetX, offsetY),
            Gradient2(Hash.Seeded(Seed, cellX + 1, cellY), offsetX - 1f, offsetY), fadeX);
        var top = Mix(Gradient2(Hash.Seeded(Seed, cellX, cellY + 1), offsetX, offsetY - 1f),
            Gradient2(Hash.Seeded(Seed, cellX + 1, cellY + 1), offsetX - 1f, offsetY - 1f), fadeX);
        return Math.Clamp(Mix(bottom, top, Fade(offsetY)) * 1.4142135f, -1f, 1f);
    }

    /// <summary>Noise through space, from -1 to 1.</summary>
    public float Perlin(float x, float y, float z)
    {
        var cellX = (int)MathF.Floor(x);
        var cellY = (int)MathF.Floor(y);
        var cellZ = (int)MathF.Floor(z);
        var fx = x - cellX;
        var fy = y - cellY;
        var fz = z - cellZ;
        float Corner(int dx, int dy, int dz) =>
            Gradient3(Hash.Seeded(Seed, cellX + dx, cellY + dy, cellZ + dz), fx - dx, fy - dy, fz - dz);
        var u = Fade(fx);
        var v = Fade(fy);
        var near = Mix(Mix(Corner(0, 0, 0), Corner(1, 0, 0), u), Mix(Corner(0, 1, 0), Corner(1, 1, 0), u), v);
        var far = Mix(Mix(Corner(0, 0, 1), Corner(1, 0, 1), u), Mix(Corner(0, 1, 1), Corner(1, 1, 1), u), v);
        return Math.Clamp(Mix(near, far, Fade(fz)), -1f, 1f);
    }

    /// <summary>Four layers of noise, each twice as fine and half as strong as the last.</summary>
    public float Fractal(float x, float y, int octaves = 4) => Fractal(x, y, octaves, 2f, 0.5f);

    /// <summary>
    /// Layers of noise with full control: each layer is
    /// <paramref name="lacunarity"/> times finer and <paramref name="gain"/>
    /// times as strong. From -1 to 1.
    /// </summary>
    public float Fractal(float x, float y, int octaves, float lacunarity, float gain)
    {
        octaves = Math.Clamp(octaves, 1, 12);
        var sum = 0f;
        var strength = 1f;
        var total = 0f;
        var scale = 1f;
        for (var layer = 0; layer < octaves; ++layer)
        {
            // Each layer moves off the grid so their cells do not line up.
            sum += Perlin(x * scale + layer * 19.19f, y * scale + layer * 7.31f) * strength;
            total += strength;
            strength *= gain;
            scale *= lacunarity;
        }
        return total > 0f ? Math.Clamp(sum / total, -1f, 1f) : 0f;
    }

    private static float Fade(float t) => t * t * t * (t * (t * 6f - 15f) + 10f);

    private static float Mix(float a, float b, float t) => a + (b - a) * t;

    private static float Gradient1(uint hash) => (hash >> 8) * (2f / (1 << 24)) - 1f;

    private static float Gradient2(uint hash, float x, float y) => 0.70710677f * ((hash & 7) switch
    {
        0 => x + y, 1 => x - y, 2 => -x + y, 3 => -x - y,
        4 => x * 1.4142135f, 5 => -x * 1.4142135f, 6 => y * 1.4142135f, _ => -y * 1.4142135f,
    });

    // The twelve cube edge directions, as in improved Perlin noise.
    private static float Gradient3(uint hash, float x, float y, float z) => (hash % 12) switch
    {
        0 => x + y, 1 => -x + y, 2 => x - y, 3 => -x - y,
        4 => x + z, 5 => -x + z, 6 => x - z, 7 => -x - z,
        8 => y + z, 9 => -y + z, 10 => y - z, _ => -y - z,
    };
}
