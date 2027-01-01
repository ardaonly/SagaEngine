// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsProfile.cs
/// @brief com.saga.graphics: a look for a 3D scene, of which only what is set counts.

namespace SagaEngine.Scripting;

/// <summary>The numbers of a look, in order; colors take three. Matches the native ScriptLookSetting.</summary>
internal enum LookSetting
{
    SkyTop = 0,
    SkyHorizon = 3,
    SkyGround = 6,
    SunSize = 9,
    SunBrightness = 10,
    AmbientSky = 11,
    AmbientGround = 14,
    AmbientStrength = 17,
    FogColor = 18,
    FogDensity = 21,
    FogHeightFalloff = 22,
    FogHeight = 23,
    FogStart = 24,
    FogMaxOpacity = 25,
    FogSunGlow = 26,
    ExposureAutomatic = 27,
    ExposureCompensation = 28,
    ExposureDarkest = 29,
    ExposureBrightest = 30,
    ExposureToDark = 31,
    ExposureToBright = 32,
    Temperature = 33,
    Tint = 34,
    Saturation = 35,
    Contrast = 36,
    Highlights = 37,
    Shadows = 40,
    Midtones = 43,
    Bloom = 46,
    Vignette = 47,
    Grain = 48,
    ColorFringe = 49,
    FocusDistance = 50,
    FocusFStop = 51,
    MotionBlur = 52,
}

/// <summary>
/// How a 3D scene looks: its sky, ambient light, fog, exposure, colors, bloom,
/// lens, focus and motion blur. What is not set, or set to null, stays as the
/// scene has it. Part of the com.saga.graphics package; give it to
/// <see cref="ScriptGraphics.Apply"/> or <see cref="ScriptGraphics.AddVolume"/>.
/// </summary>
public sealed class GraphicsProfile
{
    internal const int Settings = 53;

    internal readonly float[] Values = new float[Settings];

    /// <summary>How much of each setting is asked for: 0 for not at all, 1 for all of it.</summary>
    internal readonly float[] Weights = new float[Settings];

    public GraphicsProfile()
    {
        Sky = new SkyLook(this);
        Ambient = new AmbientLook(this);
        Fog = new FogLook(this);
        Exposure = new ExposureLook(this);
        Color = new ColorLook(this);
        Bloom = new BloomLook(this);
        Lens = new LensLook(this);
        Focus = new FocusLook(this);
        Motion = new MotionLook(this);
    }

    /// <summary>The sky and the sun's disk in it.</summary>
    public SkyLook Sky { get; }

    /// <summary>The light that reaches everything, also in the shade.</summary>
    public AmbientLook Ambient { get; }

    /// <summary>Fog that thickens with distance and thins out with height.</summary>
    public FogLook Fog { get; }

    /// <summary>How bright the picture is and how the eye gets used to light and dark.</summary>
    public ExposureLook Exposure { get; }

    /// <summary>Color grading: white balance, saturation, contrast and a color for each range of brightness.</summary>
    public ColorLook Color { get; }

    /// <summary>The glow around bright things.</summary>
    public BloomLook Bloom { get; }

    /// <summary>What the camera's lens and film add.</summary>
    public LensLook Lens { get; }

    /// <summary>What is sharp, and how blurred the rest is.</summary>
    public FocusLook Focus { get; }

    /// <summary>The blur of fast movement.</summary>
    public MotionLook Motion { get; }

    /// <summary>A copy to change without changing this one.</summary>
    public GraphicsProfile Copy()
    {
        var copy = new GraphicsProfile();
        Values.CopyTo(copy.Values, 0);
        Weights.CopyTo(copy.Weights, 0);
        return copy;
    }

    /// <summary>
    /// The look between two others: <paramref name="from"/> at 0 and
    /// <paramref name="to"/> at 1, such as day and night by the time of day.
    /// What only one of them sets fades in over the scene's own.
    /// </summary>
    public static GraphicsProfile Lerp(GraphicsProfile from, GraphicsProfile to, float amount)
    {
        ArgumentNullException.ThrowIfNull(from);
        ArgumentNullException.ThrowIfNull(to);
        var share = float.IsFinite(amount) ? Math.Clamp(amount, 0f, 1f) : 0f;
        var result = new GraphicsProfile();
        for (var index = 0; index < Settings; index++)
        {
            var left = from.Weights[index] * (1 - share);
            var right = to.Weights[index] * share;
            var weight = left + right;
            if (weight <= 0) continue;
            result.Weights[index] = weight;
            result.Values[index] = left <= 0 ? to.Values[index] : right <= 0 ? from.Values[index]
                : Between(index, from.Values[index], to.Values[index], right / weight);
        }
        return result;
    }

    // Warmth and the lens are seen as steps, not as plain numbers; the engine
    // blends them the same way.
    private static float Between(int index, float from, float to, float share)
    {
        switch ((LookSetting)index)
        {
            case LookSetting.Temperature when from > 0 && to > 0:
                return 1 / (1 / from + (1 / to - 1 / from) * share);
            case LookSetting.FocusDistance or LookSetting.FocusFStop when from > 0 && to > 0:
                return from * MathF.Pow(to / from, share);
            default:
                return from + (to - from) * share;
        }
    }

    internal float? Get(LookSetting setting) => Weights[(int)setting] > 0 ? Values[(int)setting] : null;

    internal void Set(LookSetting setting, float? value)
    {
        if (value is { } number && !float.IsFinite(number))
            throw new ArgumentOutOfRangeException(nameof(value), $"{setting} of a graphics profile has to be a number.");
        Values[(int)setting] = value ?? 0;
        Weights[(int)setting] = value is null ? 0 : 1;
    }

    internal Color? GetColor(LookSetting setting) => Weights[(int)setting] > 0
        ? new Color(Values[(int)setting], Values[(int)setting + 1], Values[(int)setting + 2]) : null;

    internal void SetColor(LookSetting setting, Color? color)
    {
        Set(setting, color?.R);
        Set(setting + 1, color?.G);
        Set(setting + 2, color?.B);
    }
}

/// <summary>The sky of a <see cref="GraphicsProfile"/>. Colors may go above 1 for a brighter sky.</summary>
public sealed class SkyLook
{
    private readonly GraphicsProfile look;
    internal SkyLook(GraphicsProfile look) => this.look = look;

    /// <summary>The color straight up.</summary>
    public Color? Top { get => look.GetColor(LookSetting.SkyTop); set => look.SetColor(LookSetting.SkyTop, value); }

    /// <summary>The color where the sky meets the ground. Fog takes it too, unless it has its own.</summary>
    public Color? Horizon { get => look.GetColor(LookSetting.SkyHorizon); set => look.SetColor(LookSetting.SkyHorizon, value); }

    /// <summary>The color below the horizon.</summary>
    public Color? Ground { get => look.GetColor(LookSetting.SkyGround); set => look.SetColor(LookSetting.SkyGround, value); }

    /// <summary>How many degrees wide the sun's disk is, 0 to 60. The real sun is half a degree; 0 hides it.</summary>
    public float? SunSize { get => look.Get(LookSetting.SunSize); set => look.Set(LookSetting.SunSize, value); }

    /// <summary>How bright the sun's disk is; 8 as made. It doesn't change the sun's light on the scene.</summary>
    public float? SunBrightness { get => look.Get(LookSetting.SunBrightness); set => look.Set(LookSetting.SunBrightness, value); }
}

/// <summary>The ambient light of a <see cref="GraphicsProfile"/>.</summary>
public sealed class AmbientLook
{
    private readonly GraphicsProfile look;
    internal AmbientLook(GraphicsProfile look) => this.look = look;

    /// <summary>The light that comes from above.</summary>
    public Color? Sky { get => look.GetColor(LookSetting.AmbientSky); set => look.SetColor(LookSetting.AmbientSky, value); }

    /// <summary>The light that comes back from the ground.</summary>
    public Color? Ground { get => look.GetColor(LookSetting.AmbientGround); set => look.SetColor(LookSetting.AmbientGround, value); }

    /// <summary>How strong both are; 0 leaves the shade black.</summary>
    public float? Strength { get => look.Get(LookSetting.AmbientStrength); set => look.Set(LookSetting.AmbientStrength, value); }
}

/// <summary>The fog of a <see cref="GraphicsProfile"/>.</summary>
public sealed class FogLook
{
    private readonly GraphicsProfile look;
    internal FogLook(GraphicsProfile look) => this.look = look;

    /// <summary>The fog's color; the sky's at the horizon when not set.</summary>
    public Color? Color { get => look.GetColor(LookSetting.FogColor); set => look.SetColor(LookSetting.FogColor, value); }

    /// <summary>How much of the view each meter of fog takes. 0.008 is light haze, 0.1 a thick fog and 0 none.</summary>
    public float? Density { get => look.Get(LookSetting.FogDensity); set => look.Set(LookSetting.FogDensity, value); }

    /// <summary>How fast the fog thins out above <see cref="Height"/>; 0 is the same at every height.</summary>
    public float? HeightFalloff { get => look.Get(LookSetting.FogHeightFalloff); set => look.Set(LookSetting.FogHeightFalloff, value); }

    /// <summary>The height, in meters, at which the fog has its full density.</summary>
    public float? Height { get => look.Get(LookSetting.FogHeight); set => look.Set(LookSetting.FogHeight, value); }

    /// <summary>How many meters around the camera stay clear.</summary>
    public float? StartDistance { get => look.Get(LookSetting.FogStart); set => look.Set(LookSetting.FogStart, value); }

    /// <summary>The most the fog hides, from 0 to 1. Below 1, far things still show through.</summary>
    public float? MaxOpacity { get => look.Get(LookSetting.FogMaxOpacity); set => look.Set(LookSetting.FogMaxOpacity, value); }

    /// <summary>How much the fog glows toward the sun, from 0 to 0.9.</summary>
    public float? SunGlow { get => look.Get(LookSetting.FogSunGlow); set => look.Set(LookSetting.FogSunGlow, value); }
}

/// <summary>The exposure of a <see cref="GraphicsProfile"/>.</summary>
public sealed class ExposureLook
{
    private readonly GraphicsProfile look;
    internal ExposureLook(GraphicsProfile look) => this.look = look;

    /// <summary>Stops brighter than the scene, or darker below 0. Each stop is twice as much light.</summary>
    public float? Compensation { get => look.Get(LookSetting.ExposureCompensation); set => look.Set(LookSetting.ExposureCompensation, value); }

    /// <summary>Whether the picture gets used to light and dark by itself, as an eye does.</summary>
    public bool? Automatic
    {
        get => look.Get(LookSetting.ExposureAutomatic) is { } on ? on >= 0.5f : null;
        set => look.Set(LookSetting.ExposureAutomatic, value is { } on ? (on ? 1 : 0) : null);
    }

    /// <summary>The darkest place it gets used to, in EV. Raise it to keep the dark dark.</summary>
    public float? Darkest { get => look.Get(LookSetting.ExposureDarkest); set => look.Set(LookSetting.ExposureDarkest, value); }

    /// <summary>The brightest place it gets used to, in EV. Lower it to keep bright places blinding.</summary>
    public float? Brightest { get => look.Get(LookSetting.ExposureBrightest); set => look.Set(LookSetting.ExposureBrightest, value); }

    /// <summary>How fast it gets used to a darker place, in stops a second.</summary>
    public float? SpeedToDark { get => look.Get(LookSetting.ExposureToDark); set => look.Set(LookSetting.ExposureToDark, value); }

    /// <summary>How fast it gets used to a brighter place, in stops a second.</summary>
    public float? SpeedToBright { get => look.Get(LookSetting.ExposureToBright); set => look.Set(LookSetting.ExposureToBright, value); }
}

/// <summary>The color grading of a <see cref="GraphicsProfile"/>.</summary>
public sealed class ColorLook
{
    private readonly GraphicsProfile look;
    internal ColorLook(GraphicsProfile look) => this.look = look;

    /// <summary>White balance in kelvin, 1500 to 15000: 6500 changes nothing, more is warmer and less is cooler.</summary>
    public float? Temperature { get => look.Get(LookSetting.Temperature); set => look.Set(LookSetting.Temperature, value); }

    /// <summary>From -1, greener, to 1, more magenta.</summary>
    public float? Tint { get => look.Get(LookSetting.Tint); set => look.Set(LookSetting.Tint, value); }

    /// <summary>0 is gray, 1 as drawn and more is more colorful.</summary>
    public float? Saturation { get => look.Get(LookSetting.Saturation); set => look.Set(LookSetting.Saturation, value); }

    /// <summary>1 is as drawn; more makes the dark darker and the bright brighter.</summary>
    public float? Contrast { get => look.Get(LookSetting.Contrast); set => look.Set(LookSetting.Contrast, value); }

    /// <summary>Multiplies each color, mostly seen in bright places; white changes nothing.</summary>
    public Color? Highlights { get => look.GetColor(LookSetting.Highlights); set => look.SetColor(LookSetting.Highlights, value); }

    /// <summary>Bends each color, mostly seen between dark and bright: above 1 darker, below 1 brighter; white changes nothing.</summary>
    public Color? Midtones { get => look.GetColor(LookSetting.Midtones); set => look.SetColor(LookSetting.Midtones, value); }

    /// <summary>Adds to each color, mostly seen in dark places; black changes nothing. Small numbers such as 0.02 are enough.</summary>
    public Color? Shadows { get => look.GetColor(LookSetting.Shadows); set => look.SetColor(LookSetting.Shadows, value); }
}

/// <summary>The bloom of a <see cref="GraphicsProfile"/>.</summary>
public sealed class BloomLook
{
    private readonly GraphicsProfile look;
    internal BloomLook(GraphicsProfile look) => this.look = look;

    /// <summary>From 0 to 1; 0.04 as made.</summary>
    public float? Intensity { get => look.Get(LookSetting.Bloom); set => look.Set(LookSetting.Bloom, value); }
}

/// <summary>The lens of a <see cref="GraphicsProfile"/>.</summary>
public sealed class LensLook
{
    private readonly GraphicsProfile look;
    internal LensLook(GraphicsProfile look) => this.look = look;

    /// <summary>How dark the corners are, from 0 to 1.</summary>
    public float? Vignette { get => look.Get(LookSetting.Vignette); set => look.Set(LookSetting.Vignette, value); }

    /// <summary>Film grain, from 0 to 1.</summary>
    public float? Grain { get => look.Get(LookSetting.Grain); set => look.Set(LookSetting.Grain, value); }

    /// <summary>Colored edges toward the corners, from 0 to 1.</summary>
    public float? ColorFringe { get => look.Get(LookSetting.ColorFringe); set => look.Set(LookSetting.ColorFringe, value); }
}

/// <summary>The focus of a <see cref="GraphicsProfile"/>. <see cref="ScriptGraphics.FocusOn(GameObject, float, float)"/> wins over it.</summary>
public sealed class FocusLook
{
    private readonly GraphicsProfile look;
    internal FocusLook(GraphicsProfile look) => this.look = look;

    /// <summary>How many meters away things are sharp.</summary>
    public float? Distance { get => look.Get(LookSetting.FocusDistance); set => look.Set(LookSetting.FocusDistance, value); }

    /// <summary>The lens opening: 1.4 blurs the rest a lot, 8 a little, and 32 keeps everything sharp.</summary>
    public float? FStop { get => look.Get(LookSetting.FocusFStop); set => look.Set(LookSetting.FocusFStop, value); }
}

/// <summary>The motion blur of a <see cref="GraphicsProfile"/>.</summary>
public sealed class MotionLook
{
    private readonly GraphicsProfile look;
    internal MotionLook(GraphicsProfile look) => this.look = look;

    /// <summary>How much of each frame the shutter is open, from 0, no blur, to 1. Films use 0.5.</summary>
    public float? Blur { get => look.Get(LookSetting.MotionBlur); set => look.Set(LookSetting.MotionBlur, value); }
}
