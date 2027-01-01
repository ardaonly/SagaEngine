// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsEffects.cs
/// @brief com.saga.graphics: what particles and decals are made of.

namespace SagaEngine.Scripting;

/// <summary>
/// A source of particles such as fire, smoke, sparks, rain or dust, worked out
/// on the player's graphics card. Part of the com.saga.graphics package; give
/// it to <see cref="ScriptGraphics.Emit(GameObject, ParticleEmitter)"/> or
/// <see cref="ScriptGraphics.Burst(GameObject, ParticleEmitter, int)"/>.
/// Changing it later does nothing to particles that already fly.
/// </summary>
public sealed class ParticleEmitter
{
    internal const int Settings = 26;

    /// <summary>Particles born a second.</summary>
    public float Rate { get; set; } = 20f;

    /// <summary>Seconds a particle lives.</summary>
    public float Lifetime { get; set; } = 2f;

    /// <summary>Seconds new particles are born for; 0 is until it is stopped.</summary>
    public float Duration { get; set; }

    /// <summary>The most alive at once, up to 16384. The oldest make room.</summary>
    public int MaxParticles { get; set; } = 1024;

    /// <summary>How much each particle differs in life, speed and size, from 0 to 1.</summary>
    public float Variance { get; set; } = 0.25f;

    /// <summary>From the object's position to where particles are born, turned with the object.</summary>
    public Vector3 Offset { get; set; } = Vector3.Zero;

    /// <summary>Where they fly, turned with the object.</summary>
    public Vector3 Direction { get; set; } = Vector3.Up;

    /// <summary>Degrees they stray from <see cref="Direction"/>: 0 is a straight jet and 180 all around.</summary>
    public float Spread { get; set; } = 20f;

    /// <summary>Meters a second at birth.</summary>
    public float Speed { get; set; } = 1f;

    /// <summary>The share of their speed the air takes each second; 0 is none.</summary>
    public float Drag { get; set; }

    /// <summary>What pulls on them in the world, in meters a second each second: gravity is (0, -9.8, 0).</summary>
    public Vector3 Acceleration { get; set; } = Vector3.Zero;

    /// <summary>Meters across at birth.</summary>
    public float Size { get; set; } = 0.2f;

    /// <summary>Meters across at the end; null for as at birth.</summary>
    public float? EndSize { get; set; }

    public Color Color { get; set; } = Color.White;

    /// <summary>The color they turn into; null fades <see cref="Color"/> out.</summary>
    public Color? EndColor { get; set; }

    /// <summary>Times as bright as its colors. Above 1 they glow.</summary>
    public float Brightness { get; set; } = 1f;

    /// <summary>Adds their light to what is behind, as fire and sparks do, in place of covering it.</summary>
    public bool Additive { get; set; }

    /// <summary>Whether the scene's light falls on them; null for all that are not <see cref="Additive"/>.</summary>
    public bool? Lit { get; set; }

    /// <summary>
    /// An object whose picture gives each particle its shape, where the
    /// picture is see-through; the object may be invisible. Without one they
    /// are soft and round.
    /// </summary>
    public GameObject? Picture { get; set; }

    /// <summary>In the order of the native ScriptEmitterSetting.</summary>
    internal void Write(Span<float> values)
    {
        var end = EndColor ?? Color with { A = 0 };
        ReadOnlySpan<float> all =
        [
            Direction.X, Direction.Y, Direction.Z, Spread, Rate, Lifetime, Variance, Duration, MaxParticles,
            Speed, Drag, Acceleration.X, Acceleration.Y, Acceleration.Z, Size, EndSize ?? Size,
            Color.R * Brightness, Color.G * Brightness, Color.B * Brightness, Color.A,
            end.R * Brightness, end.G * Brightness, end.B * Brightness, end.A,
            Additive ? 1 : 0, Lit ?? !Additive ? 1 : 0,
        ];
        all.CopyTo(values);
    }
}

/// <summary>
/// A picture laid over the surfaces of a place, such as a bullet hole, a
/// stain, a footprint or a sign. Part of the com.saga.graphics package; give it
/// to <see cref="ScriptGraphics.PlaceDecal(RaycastHit, Decal)"/>.
/// </summary>
public sealed class Decal
{
    internal const int Settings = 15;

    /// <summary>Its color, or what its picture is multiplied by; the alpha is how much it covers.</summary>
    public Color Color { get; set; } = Color.White;

    /// <summary>An object whose picture it shows; the object may be invisible. Without one it is a round spot.</summary>
    public GameObject? Picture { get; set; }

    /// <summary>Meters across.</summary>
    public float Width { get; set; } = 1f;

    public float Height { get; set; } = 1f;

    /// <summary>
    /// Meters it reaches through the surface, half to each side. Everything
    /// solid in there is covered, so keep it small near things that move.
    /// </summary>
    public float Depth { get; set; } = 0.4f;

    /// <summary>Degrees it is turned on the surface, against the clock.</summary>
    public float Turn { get; set; }

    /// <summary>How rough the surface is under it, from 0, wet, to 1, chalk; null leaves it.</summary>
    public float? Roughness { get; set; }

    /// <summary>How much of a metal the surface is under it, from 0 to 1; null leaves it.</summary>
    public float? Metallic { get; set; }

    /// <summary>Seconds it stays; 0 is until it is removed or the scene ends.</summary>
    public float Seconds { get; set; }

    /// <summary>The last seconds of it, in which it fades out.</summary>
    public float FadeSeconds { get; set; } = 1f;

    /// <summary>In the order of the native ScriptDecalSetting.</summary>
    internal void Write(Span<float> values, Vector3 normal)
    {
        ReadOnlySpan<float> all =
        [
            normal.X, normal.Y, normal.Z, Width, Height, Depth, Turn, Color.R, Color.G, Color.B, Color.A,
            Roughness ?? -1, Metallic ?? -1, Seconds, FadeSeconds,
        ];
        all.CopyTo(values);
    }
}
