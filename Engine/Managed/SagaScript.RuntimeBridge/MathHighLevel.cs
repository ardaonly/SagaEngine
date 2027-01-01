// SPDX-License-Identifier: MPL-2.0
// The Math package's everyday helpers (com.saga.math high level): easing
// curves, number and angle helpers, seeded random streams and smooth noise.
// Other packages build on these, and scripts can call them directly.
namespace SagaEngine.Scripting;

/// <summary>
/// Easing curves. Each takes how far something is, from 0 to 1, and gives
/// back how far it should look: a start that speeds up, a stop that slows
/// down, a bounce. Values outside 0..1 are clamped.
/// </summary>
public static class Ease
{
    private const float Back = 1.70158f;

    /// <summary>The same speed all the way.</summary>
    public static float Linear(float t) => Clamp01(t);

    /// <summary>Starts slowly and speeds up.</summary>
    public static float InQuad(float t) { t = Clamp01(t); return t * t; }

    /// <summary>Starts fast and slows down at the end.</summary>
    public static float OutQuad(float t) { t = Clamp01(t); return 1f - (1f - t) * (1f - t); }

    /// <summary>Slow at both ends, fast in the middle.</summary>
    public static float InOutQuad(float t)
    {
        t = Clamp01(t);
        return t < 0.5f ? 2f * t * t : 1f - MathF.Pow(-2f * t + 2f, 2f) / 2f;
    }

    /// <summary>Like <see cref="InQuad"/>, a little stronger.</summary>
    public static float InCubic(float t) { t = Clamp01(t); return t * t * t; }

    /// <summary>Like <see cref="OutQuad"/>, a little stronger.</summary>
    public static float OutCubic(float t) { t = Clamp01(t); return 1f - MathF.Pow(1f - t, 3f); }

    /// <summary>Like <see cref="InOutQuad"/>, a little stronger.</summary>
    public static float InOutCubic(float t)
    {
        t = Clamp01(t);
        return t < 0.5f ? 4f * t * t * t : 1f - MathF.Pow(-2f * t + 2f, 3f) / 2f;
    }

    /// <summary>A gentle start.</summary>
    public static float InSine(float t) => 1f - MathF.Cos(Clamp01(t) * MathF.PI / 2f);

    /// <summary>A gentle stop.</summary>
    public static float OutSine(float t) => MathF.Sin(Clamp01(t) * MathF.PI / 2f);

    /// <summary>A gentle start and stop.</summary>
    public static float InOutSine(float t) => -(MathF.Cos(MathF.PI * Clamp01(t)) - 1f) / 2f;

    /// <summary>Pulls back a little before it goes.</summary>
    public static float InBack(float t)
    {
        t = Clamp01(t);
        return (Back + 1f) * t * t * t - Back * t * t;
    }

    /// <summary>Goes a little past the end, then settles.</summary>
    public static float OutBack(float t)
    {
        t = Clamp01(t) - 1f;
        return 1f + (Back + 1f) * t * t * t + Back * t * t;
    }

    /// <summary>Pulls back at the start and overshoots at the end.</summary>
    public static float InOutBack(float t)
    {
        t = Clamp01(t);
        const float c = Back * 1.525f;
        return t < 0.5f
            ? MathF.Pow(2f * t, 2f) * ((c + 1f) * 2f * t - c) / 2f
            : (MathF.Pow(2f * t - 2f, 2f) * ((c + 1f) * (t * 2f - 2f) + c) + 2f) / 2f;
    }

    /// <summary>Springs past the end and wobbles into place.</summary>
    public static float OutElastic(float t)
    {
        t = Clamp01(t);
        if (t is 0f or 1f) return t;
        return MathF.Pow(2f, -10f * t) * MathF.Sin((t * 10f - 0.75f) * (2f * MathF.PI / 3f)) + 1f;
    }

    /// <summary>Lands and bounces a few times, like a dropped ball.</summary>
    public static float OutBounce(float t)
    {
        t = Clamp01(t);
        const float n = 7.5625f;
        const float d = 2.75f;
        if (t < 1f / d) return n * t * t;
        if (t < 2f / d) { t -= 1.5f / d; return n * t * t + 0.75f; }
        if (t < 2.5f / d) { t -= 2.25f / d; return n * t * t + 0.9375f; }
        t -= 2.625f / d;
        return n * t * t + 0.984375f;
    }

    /// <summary>A smooth S curve with no speed at either end.</summary>
    public static float SmoothStep(float t) { t = Clamp01(t); return t * t * (3f - 2f * t); }

    internal static float Clamp01(float t) => float.IsNaN(t) ? 0f : Math.Clamp(t, 0f, 1f);
}

/// <summary>Small number helpers that games reach for again and again.</summary>
public static class Numbers
{
    /// <summary>The point <paramref name="t"/> of the way from <paramref name="a"/> to <paramref name="b"/>; t is clamped to 0..1.</summary>
    public static float Lerp(float a, float b, float t) => a + (b - a) * Ease.Clamp01(t);

    /// <summary>How far <paramref name="value"/> is from <paramref name="a"/> to <paramref name="b"/>, from 0 to 1.</summary>
    public static float InverseLerp(float a, float b, float value) =>
        a == b ? 0f : Ease.Clamp01((value - a) / (b - a));

    /// <summary>
    /// Moves a value from one range to another: 50 health out of 0..100 is
    /// 0.5 on a 0..1 bar. The result stays inside the new range.
    /// </summary>
    public static float Remap(float value, float fromMin, float fromMax, float toMin, float toMax) =>
        Lerp(toMin, toMax, InverseLerp(fromMin, fromMax, value));

    /// <summary>Steps <paramref name="current"/> toward <paramref name="target"/> by at most <paramref name="maxStep"/>, never past it.</summary>
    public static float MoveTowards(float current, float target, float maxStep)
    {
        var step = MathF.Abs(maxStep);
        return MathF.Abs(target - current) <= step ? target : current + MathF.CopySign(step, target - current);
    }

    /// <summary>
    /// Follows a moving target smoothly, the same at any frame rate. A higher
    /// <paramref name="sharpness"/> catches up faster; 10 closes most of the
    /// gap in a third of a second.
    /// </summary>
    public static float Approach(float current, float target, float sharpness, float deltaTime) =>
        sharpness <= 0f || deltaTime <= 0f ? current
            : target + (current - target) * MathF.Exp(-sharpness * deltaTime);

    /// <summary>Keeps a value inside <paramref name="min"/>..<paramref name="max"/> by wrapping around, like a clock.</summary>
    public static float Wrap(float value, float min, float max)
    {
        var size = max - min;
        if (!(size > 0f)) return min;
        var wrapped = (value - min) % size;
        return (wrapped < 0f ? wrapped + size : wrapped) + min;
    }

    /// <summary>Goes from 0 up to <paramref name="length"/> and back down again as <paramref name="value"/> grows.</summary>
    public static float PingPong(float value, float length)
    {
        if (!(length > 0f)) return 0f;
        var wrapped = Wrap(value, 0f, length * 2f);
        return length - MathF.Abs(wrapped - length);
    }

    /// <summary>The nearest multiple of <paramref name="step"/>, for grids and whole numbers of coins.</summary>
    public static float Snap(float value, float step) =>
        step > 0f ? MathF.Round(value / step, MidpointRounding.AwayFromZero) * step : value;

    /// <summary>Whether two numbers are close enough to count as the same.</summary>
    public static bool NearlyEqual(float a, float b, float tolerance = 0.0001f) =>
        MathF.Abs(a - b) <= MathF.Max(tolerance, tolerance * MathF.Max(MathF.Abs(a), MathF.Abs(b)));
}

/// <summary>
/// Angles in degrees that wrap around: turning from 350 to 10 is 20 degrees,
/// not 340. A yaw of 0 faces Saga's forward (-Z) and 90 faces left, as
/// object rotations do.
/// </summary>
public static class Angles
{
    private const float ToRadians = MathF.PI / 180f;

    /// <summary>The same angle between -180 (not included) and 180.</summary>
    public static float Wrap(float degrees)
    {
        var wrapped = degrees % 360f;
        if (wrapped > 180f) wrapped -= 360f;
        if (wrapped <= -180f) wrapped += 360f;
        return wrapped;
    }

    /// <summary>The shortest turn from <paramref name="from"/> to <paramref name="to"/>, from -180 to 180.</summary>
    public static float Delta(float from, float to) => Wrap(to - from);

    /// <summary>Turns toward <paramref name="target"/> by at most <paramref name="maxStep"/> degrees, the short way.</summary>
    public static float MoveTowards(float current, float target, float maxStep)
    {
        var delta = Delta(current, target);
        var step = MathF.Abs(maxStep);
        return MathF.Abs(delta) <= step ? current + delta : current + MathF.CopySign(step, delta);
    }

    /// <summary>The angle <paramref name="t"/> of the way from one to the other, the short way; t is clamped to 0..1.</summary>
    public static float Lerp(float from, float to, float t) => from + Delta(from, to) * Ease.Clamp01(t);

    /// <summary>A flat direction of length 1 for a yaw, to move or aim along.</summary>
    public static Vector3 ToDirection(float yawDegrees)
    {
        var (sin, cos) = MathF.SinCos(yawDegrees * ToRadians);
        return new Vector3(-sin, 0f, -cos);
    }

    /// <summary>The yaw that faces along <paramref name="direction"/>, ignoring height. Zero for no direction.</summary>
    public static float FromDirection(Vector3 direction) =>
        direction.X * direction.X + direction.Z * direction.Z < 1e-12f
            ? 0f
            : MathF.Atan2(-direction.X, -direction.Z) / ToRadians;
}

/// <summary>
/// Random numbers from a seed you choose, the same on every machine and in
/// every run: one seed always builds the same level. Separate parts of a
/// game take a <see cref="Fork"/> each, so adding a draw in one part never
/// changes another.
/// </summary>
public sealed class RandomStream
{
    private readonly ulong seed;
    private ulong state;

    /// <summary>A stream that starts from <paramref name="seed"/>.</summary>
    public RandomStream(ulong seed)
    {
        this.seed = seed;
        state = seed;
    }

    /// <summary>A stream that starts from a whole number, such as a world seed.</summary>
    public RandomStream(long seed) : this(unchecked((ulong)seed)) { }

    /// <summary>A stream that starts from a word or a level name, such as "forest-3".</summary>
    public RandomStream(string seed) : this(Fnv(seed ?? "")) { }

    /// <summary>A number from 0 up to, not including, 1.</summary>
    public float Value => (Next() >> 40) * (1f / (1 << 24));

    /// <summary>A whole number from <paramref name="min"/> up to, not including, <paramref name="max"/>.</summary>
    public int Range(int min, int max) =>
        max <= min ? min : min + (int)((Next() >> 32) % (ulong)((long)max - min));

    /// <summary>A number from <paramref name="min"/> to <paramref name="max"/>.</summary>
    public float Range(float min, float max) => min + (max - min) * Value;

    /// <summary>True with the given chance, from 0 (never) to 1 (always).</summary>
    public bool Chance(float probability) => Value < probability;

    /// <summary>One of the items, each as likely as the others. Default for an empty list.</summary>
    public T Pick<T>(IReadOnlyList<T> items) =>
        items is null || items.Count == 0 ? default! : items[Range(0, items.Count)];

    /// <summary>
    /// One of the items, picked by weight: an item with weight 3 comes three
    /// times as often as one with weight 1. Weights of zero or less never come.
    /// </summary>
    public T PickWeighted<T>(IReadOnlyList<T> items, IReadOnlyList<float> weights)
    {
        if (items is null || weights is null) return default!;
        var count = Math.Min(items.Count, weights.Count);
        var total = 0f;
        for (var index = 0; index < count; ++index)
            if (weights[index] > 0f && float.IsFinite(weights[index])) total += weights[index];
        if (!(total > 0f)) return default!;
        var roll = Value * total;
        var last = -1;
        for (var index = 0; index < count; ++index)
        {
            if (!(weights[index] > 0f) || !float.IsFinite(weights[index])) continue;
            last = index;
            roll -= weights[index];
            if (roll < 0f) return items[index];
        }
        return items[last];
    }

    /// <summary>Puts the items in a random order, in place.</summary>
    public void Shuffle<T>(IList<T> items)
    {
        if (items is null) return;
        for (var index = items.Count - 1; index > 0; --index)
        {
            var other = Range(0, index + 1);
            (items[index], items[other]) = (items[other], items[index]);
        }
    }

    /// <summary>A point on the ground inside a circle around zero, spread evenly.</summary>
    public Vector3 InsideCircle(float radius)
    {
        var distance = radius * MathF.Sqrt(Value);
        var (sin, cos) = MathF.SinCos(Value * 2f * MathF.PI);
        return new Vector3(cos * distance, 0f, sin * distance);
    }

    /// <summary>A point on a ball's surface around zero, spread evenly.</summary>
    public Vector3 OnSphere(float radius)
    {
        var height = Range(-1f, 1f);
        var ring = MathF.Sqrt(MathF.Max(0f, 1f - height * height));
        var (sin, cos) = MathF.SinCos(Value * 2f * MathF.PI);
        return new Vector3(cos * ring * radius, height * radius, sin * ring * radius);
    }

    /// <summary>
    /// A separate stream for one part of the game, such as "rooms" or "loot".
    /// It depends only on this stream's seed and the name, not on what was drawn.
    /// </summary>
    public RandomStream Fork(string name) => new(seed ^ Mix(Fnv(name ?? "")));

    /// <summary>Where the stream is now. Store it to carry on later from the same place (com.saga.math low level).</summary>
    public ulong State
    {
        get => state;
        set => state = value;
    }

    // SplitMix64, as behavior Random uses.
    private ulong Next()
    {
        var z = state += 0x9E3779B97F4A7C15UL;
        return Mix(z);
    }

    private static ulong Mix(ulong z)
    {
        z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9UL;
        z = (z ^ (z >> 27)) * 0x94D049BB133111EBUL;
        return z ^ (z >> 31);
    }

    // FNV-1a over UTF-16 code units: stable across runs, unlike string.GetHashCode.
    internal static ulong Fnv(string text)
    {
        var hash = 14695981039346656037UL;
        foreach (var character in text)
        {
            hash ^= character;
            hash *= 1099511628211UL;
        }
        return hash;
    }
}

/// <summary>
/// Smooth noise: numbers that change gently from place to place, for hills,
/// clouds, a flickering torch or a camera that drifts. The same place always
/// gives the same number, from -1 to 1. For a second, different map, use a
/// <see cref="NoiseField"/> with a seed of its own.
/// </summary>
public static class Noise
{
    private static readonly NoiseField Default = new(0);

    /// <summary>Noise along a line, such as time.</summary>
    public static float Perlin(float x) => Default.Perlin(x);

    /// <summary>Noise over a flat map.</summary>
    public static float Perlin(float x, float y) => Default.Perlin(x, y);

    /// <summary>Noise through space, or a flat map that changes over time.</summary>
    public static float Perlin(float x, float y, float z) => Default.Perlin(x, y, z);

    /// <summary>
    /// Several layers of noise, each finer and fainter than the last, for
    /// natural looking ground and clouds. Four octaves suit most maps.
    /// </summary>
    public static float Fractal(float x, float y, int octaves = 4) => Default.Fractal(x, y, octaves);
}
