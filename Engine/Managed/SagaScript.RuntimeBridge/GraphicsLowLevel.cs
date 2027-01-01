// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsLowLevel.cs
/// @brief com.saga.graphics low level: single settings of the renderer.

namespace SagaEngine.Scripting;

/// <summary>
/// Exact control of the renderer, reached from a behavior as <c>Renderer</c>.
/// Part of the com.saga.graphics package. A volume is the number that
/// <see cref="ScriptGraphics.AddVolume"/> gave.
/// </summary>
public sealed class ScriptRenderer
{
    private readonly SagaScript script;

    internal ScriptRenderer(SagaScript script)
    {
        this.script = script;
    }

    /// <summary>
    /// Changes only what <paramref name="profile"/> sets and leaves every
    /// earlier change as it is, over <paramref name="seconds"/>.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void Change(GraphicsProfile profile, float seconds = 0f)
    {
        ArgumentNullException.ThrowIfNull(profile);
        ScriptGraphics.Ask(script, GraphicsOperation.Change, 0, 0, profile, seconds);
    }

    /// <summary>The quality that fits the player's graphics card.</summary>
    public GraphicsQuality RecommendedQuality => (GraphicsQuality)(int)ScriptGraphics.Ask(
        script, GraphicsOperation.GetPlayer, 0, 0, null, (float)PlayerGraphics.Recommended);

    /// <summary>Sets how much of a volume shows, such as to fade it in; false when it is gone.</summary>
    [SagaBlock("renderer: show {weight} of volume {volume}", Category = "Looks", Level = BlockLevel.Low,
        Code = "Renderer.SetVolumeWeight({volume}, {weight});", Description = "0 is nothing and 1 all of it.")]
    public bool SetVolumeWeight(int volume, float weight) => volume > 0 &&
        ScriptGraphics.Ask(script, GraphicsOperation.WeighVolume, 0, volume, null, weight) != 0;

    /// <summary>Sets the fog exactly.</summary>
    [SagaBlock("renderer: fog {density} thick from {start} meters, thinning {falloff} a meter up", Category = "Looks",
        Level = BlockLevel.Low, Code = "Renderer.SetFog({density}, {start}, {falloff}, 1);",
        Description = "0.008 is light haze and 0.1 thick fog.")]
    public void SetFog(float density, float start = 15f, float falloff = 0f, float seconds = 0f) =>
        Change(new GraphicsProfile { Fog = { Density = density, StartDistance = start, HeightFalloff = falloff } }, seconds);

    /// <summary>Sets the sun's disk in the sky; its light on the scene stays.</summary>
    [SagaBlock("renderer: sun {degrees} degrees wide and {brightness} bright", Category = "Looks",
        Level = BlockLevel.Low, Code = "Renderer.SetSunDisk({degrees}, {brightness}, 1);",
        Description = "The disk in the sky, not its light. 0 degrees hides it.")]
    public void SetSunDisk(float degrees = 3.6f, float brightness = 8f, float seconds = 0f) =>
        Change(new GraphicsProfile { Sky = { SunSize = degrees, SunBrightness = brightness } }, seconds);

    /// <summary>Sets the darkest and brightest place the picture gets used to, in EV.</summary>
    [SagaBlock("renderer: adapt between {darkest} and {brightest} EV", Category = "Looks",
        Level = BlockLevel.Low, Code = "Renderer.SetExposureRange({darkest}, {brightest}, 1);",
        Description = "A higher darkest value keeps dark places dark.")]
    public void SetExposureRange(float darkest, float brightest, float seconds = 0f) =>
        Change(new GraphicsProfile { Exposure = { Darkest = darkest, Brightest = brightest } }, seconds);

    /// <summary>Keeps what is <paramref name="meters"/> meters away sharp; it replaces the focus on an object.</summary>
    [SagaBlock("renderer: focus {meters} meters away at f/{fStop}", Category = "Looks", Level = BlockLevel.Low,
        Code = "Renderer.FocusAt({meters}, {fStop}, 0.5f);", Description = "A smaller f blurs the rest more.")]
    public void FocusAt(float meters, float fStop = 2.8f, float seconds = 0f)
    {
        if (meters > 0 && fStop > 0)
            ScriptGraphics.Ask(script, GraphicsOperation.Focus, 0, 0, null, fStop, seconds, meters);
    }

    /// <summary>
    /// Draws reflections and indirect light again every
    /// <paramref name="seconds"/>, such as for a place where much moves; 0 is
    /// only when the light changes. Each time costs the graphics card work.
    /// </summary>
    [SagaBlock("renderer: draw reflections and indirect light again every {seconds} seconds", Category = "Looks",
        Level = BlockLevel.Low, Code = "Renderer.SetLightRefresh({seconds});",
        Description = "0 is only when the light changes. Each time costs the graphics card work.")]
    public void SetLightRefresh(float seconds) =>
        ScriptGraphics.Ask(script, GraphicsOperation.RefreshLightEvery, 0, 0, null, seconds);

    /// <summary>Sets film grain and the colored edges of a cheap lens, from 0 to 1.</summary>
    [SagaBlock("renderer: film grain {grain} and colored edges {colorFringe}", Category = "Looks",
        Level = BlockLevel.Low, Code = "Renderer.SetFilm({grain}, {colorFringe}, 1);",
        Description = "0 is none and 1 the most.")]
    public void SetFilm(float grain, float colorFringe = 0f, float seconds = 0f) =>
        Change(new GraphicsProfile { Lens = { Grain = grain, ColorFringe = colorFringe } }, seconds);
}
