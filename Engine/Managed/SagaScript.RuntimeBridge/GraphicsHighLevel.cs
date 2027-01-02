// SPDX-License-Identifier: MPL-2.0
/// @file GraphicsHighLevel.cs
/// @brief com.saga.graphics high level: the scene's look, focus, surfaces, effects and the player's settings.
///
/// The engine keeps what was asked for and works the look out once a frame:
/// the scene's own, then the profile, then the volumes the camera is in, then
/// the focus. The player's quality decides what of it their computer draws.

namespace SagaEngine.Scripting;

/// <summary>What a script asks of the graphics; matches the native ScriptGraphicsOperation.</summary>
internal enum GraphicsOperation
{
    Apply = 0,
    Change = 1,
    Clear = 2,
    AddVolume = 3,
    WeighVolume = 4,
    RemoveVolume = 5,
    Focus = 6,
    StopFocus = 7,
    SetPlayer = 8,
    GetPlayer = 9,
    Emission = 10,
    Surface = 11,
    ClearSurface = 12,
    LampShadows = 13,
    Emit = 14,
    StopEmitting = 15,
    PlaceDecal = 16,
    RemoveDecal = 17,
    AddLightArea = 18,
    RemoveLightArea = 19,
    RefreshLight = 20,
    RefreshLightEvery = 21,
    // Webcam has a separate capability. Frames stay inside the runtime.
    WebcamEnable = 22,
    WebcamDisable = 23,
    WebcamReady = 24,
    WebcamUnavailable = 25,
    WebcamBrightness = 26,
    WebcamMotion = 27,
    WebcamLeft = 28,
    WebcamRight = 29,
    WebcamShow = 30,
    WebcamHide = 31,
    WebcamMirror = 32,
    // Slot zero reads the main window. Positive slots belong to this scene.
    WindowOpen = 33,
    WindowClose = 34,
    WindowIsOpen = 35,
    WindowReady = 36,
    WindowCamera = 37,
    WindowMove = 38,
    WindowResize = 39,
    WindowBorderless = 40,
    WindowOpacity = 41,
    WindowX = 42,
    WindowY = 43,
    WindowWidth = 44,
    WindowHeight = 45,
    WindowHasPosition = 46,
    WindowFocused = 47,
    WindowIsBorderless = 48,
    WindowGetOpacity = 49,
    WindowAvailable = 50,
}

/// <summary>A part of an object's surface; matches the native ScriptSurfacePart.</summary>
internal enum SurfacePart
{
    All = -1,
    Emission = 0,
    Metallic = 1,
    Roughness = 2,
    ClearCoat = 3,
    ClearCoatRoughness = 4,
}

/// <summary>The player's own settings; matches the native ScriptPlayerGraphics.</summary>
internal enum PlayerGraphics
{
    Quality = 0,
    RenderScale = 1,
    VSync = 2,
    Fullscreen = 3,
    Recommended = 4,
}

/// <summary>How much the computer works on each frame.</summary>
public enum GraphicsQuality
{
    /// <summary>For very old computers: no shadows and no screen effects.</summary>
    Low = 0,
    /// <summary>For graphics built into the processor.</summary>
    Medium = 1,
    High = 2,
    /// <summary>For fast graphics cards.</summary>
    Ultra = 3,
}

/// <summary>
/// How a 3D scene looks and how the player's computer draws it, reached from a
/// behavior as <c>Graphics</c>. Part of the com.saga.graphics package. Each
/// player has their own; a new scene starts with its own look again, and the
/// player's settings stay.
/// </summary>
public sealed class ScriptGraphics
{
    private readonly SagaScript script;

    internal ScriptGraphics(SagaScript script)
    {
        this.script = script;
    }

    internal static float Ask(SagaScript script, GraphicsOperation operation, long entity, int volume,
        GraphicsProfile? look, params ReadOnlySpan<float> numbers) =>
        script.Context.Self.Host is { } host &&
        host.Graphics(operation, entity, volume, look?.Values, look?.Weights, numbers, out var answer) ? answer : 0;

    private float Ask(GraphicsOperation operation, GraphicsProfile? look, params ReadOnlySpan<float> numbers) =>
        Ask(script, operation, 0, 0, look, numbers);

    /// <summary>
    /// Gives the scene the look <paramref name="profile"/>, over
    /// <paramref name="seconds"/>. It replaces the profile before it; what it
    /// does not set is the scene's own. Changing the profile later does
    /// nothing until it is applied again.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void Apply(GraphicsProfile profile, float seconds = 0f)
    {
        ArgumentNullException.ThrowIfNull(profile);
        Ask(GraphicsOperation.Apply, profile, seconds);
    }

    private void Change(GraphicsProfile profile, float seconds) => Ask(GraphicsOperation.Change, profile, seconds);

    /// <summary>Goes back to the scene's own look. Volumes and the focus stay.</summary>
    [SagaBlock("go back to the scene's own look over {seconds} seconds", Category = "Looks",
        Description = "Ends every change to the fog, sky, light and colors.")]
    public void Clear(float seconds = 1f) => Ask(GraphicsOperation.Clear, null, seconds);

    /// <summary>
    /// Gives the place that <paramref name="area"/> fills its own look, such
    /// as a cave or the water of a lake. It counts while the camera is inside,
    /// and starts to show <paramref name="blendDistance"/> meters outside. The
    /// area is the object's collider, its trigger or its one meter box, with
    /// its scale. Where several overlap, the highest
    /// <paramref name="priority"/> wins. It goes with the object and sleeps
    /// while the object is switched off. Returns the volume's number, or 0.
    /// </summary>
    public int AddVolume(GameObject area, GraphicsProfile profile, float blendDistance = 2f, float priority = 0f)
    {
        ArgumentNullException.ThrowIfNull(profile);
        return area.IsValid && blendDistance >= 0
            ? (int)Ask(script, GraphicsOperation.AddVolume, area.EntityHandle, 0, profile, blendDistance, priority, 1)
            : 0;
    }

    /// <summary>Ends a volume at once; false when there is none with this number.</summary>
    public bool RemoveVolume(int volume) =>
        volume > 0 && Ask(script, GraphicsOperation.RemoveVolume, 0, volume, null) != 0;

    /// <summary>
    /// Fills the scene with fog through which one sees about
    /// <paramref name="meters"/> meters.
    /// </summary>
    [SagaBlock("fill the scene with {color} fog, seeing {meters} meters, over {seconds} seconds", Category = "Looks",
        Description = "Things further away disappear in the fog.")]
    public void SetFog(Color color, float meters = 40f, float seconds = 1f)
    {
        if (!(meters > 0) || !float.IsFinite(meters)) return;
        // Three times the density's distance leaves one part in twenty.
        Change(new GraphicsProfile
        {
            Fog = { Color = color, Density = 3f / meters, StartDistance = 0, MaxOpacity = 1 },
        }, seconds);
    }

    /// <summary>Clears the fog away, also the scene's own light haze.</summary>
    [SagaBlock("clear the fog away over {seconds} seconds", Category = "Looks",
        Description = "Also the light haze every scene has far away.")]
    public void RemoveFog(float seconds = 1f) =>
        Change(new GraphicsProfile { Fog = { Density = 0 } }, seconds);

    /// <summary>Colors the sky, from straight up down to the horizon.</summary>
    [SagaBlock("color the sky {top} above and {horizon} at the horizon over {seconds} seconds", Category = "Looks",
        Description = "Fog without a color of its own takes the horizon's.")]
    public void SetSky(Color top, Color horizon, float seconds = 1f) =>
        Change(new GraphicsProfile { Sky = { Top = top, Horizon = horizon } }, seconds);

    /// <summary>Sets the light that reaches everything, also in the shade.</summary>
    [SagaBlock("light the shade in {color} at {percent} percent over {seconds} seconds", Category = "Looks",
        Description = "The light that reaches everything. 0 percent leaves the shade black.")]
    public void SetAmbientLight(Color color, float percent = 100f, float seconds = 1f) =>
        Change(new GraphicsProfile { Ambient = { Sky = color, Ground = color, Strength = percent / 100f } }, seconds);

    /// <summary>Makes the picture brighter, or darker below 0. Each stop is twice as much light.</summary>
    [SagaBlock("make the picture {stops} stops brighter over {seconds} seconds", Category = "Looks",
        Description = "Each stop is twice as much light. Below 0 is darker, and 0 is as the scene has it.")]
    public void SetExposure(float stops = 1f, float seconds = 1f) =>
        Change(new GraphicsProfile { Exposure = { Compensation = stops } }, seconds);

    /// <summary>Makes the colors warmer above 6500 kelvin and cooler below it.</summary>
    [SagaBlock("set the color temperature to {kelvin} kelvin over {seconds} seconds", Category = "Looks",
        Description = "6500 changes nothing. 8000 is warm like a sunset and 5000 cool like moonlight.")]
    public void SetTemperature(float kelvin = 6500f, float seconds = 1f) =>
        Change(new GraphicsProfile { Color = { Temperature = kelvin } }, seconds);

    /// <summary>Sets how colorful the picture is; 0 is gray and 100 as drawn.</summary>
    [SagaBlock("set the {~} to {percent} percent over {seconds} seconds", Category = "Looks",
        Family = "picture", Choice = "color strength", Description = "0 is gray, 100 is as drawn and more is more colorful.")]
    public void SetSaturation(float percent = 100f, float seconds = 1f) =>
        Change(new GraphicsProfile { Color = { Saturation = percent / 100f } }, seconds);

    /// <summary>Sets how far apart dark and bright are; 100 is as drawn.</summary>
    [SagaBlock("set the {~} to {percent} percent over {seconds} seconds", Category = "Looks",
        Family = "picture", Choice = "contrast", Description = "100 is as drawn. More makes the dark darker and the bright brighter.")]
    public void SetContrast(float percent = 100f, float seconds = 1f) =>
        Change(new GraphicsProfile { Color = { Contrast = percent / 100f } }, seconds);

    /// <summary>Sets the glow around bright things; scenes start at 4 percent.</summary>
    [SagaBlock("set the {~} to {percent} percent over {seconds} seconds", Category = "Looks",
        Family = "picture", Choice = "glow", Description = "The glow around bright things. Scenes start at 4 percent.")]
    public void SetBloom(float percent = 10f, float seconds = 1f) =>
        Change(new GraphicsProfile { Bloom = { Intensity = percent / 100f } }, seconds);

    /// <summary>Sets how dark the corners of the picture are.</summary>
    [SagaBlock("set the {~} to {percent} percent over {seconds} seconds", Category = "Looks",
        Family = "picture", Choice = "dark corners", Description = "0 is none. Good when the hero is nearly out of health.")]
    public void SetVignette(float percent = 40f, float seconds = 1f) =>
        Change(new GraphicsProfile { Lens = { Vignette = percent / 100f } }, seconds);

    /// <summary>Sets how much fast movement blurs; films use 50.</summary>
    [SagaBlock("set the {~} to {percent} percent over {seconds} seconds", Category = "Looks",
        Family = "picture", Choice = "motion blur", Description = "0 is none and films use 50.")]
    public void SetMotionBlur(float percent = 50f, float seconds = 1f) =>
        Change(new GraphicsProfile { Motion = { Blur = percent / 100f } }, seconds);

    /// <summary>
    /// Keeps the object with the scene id <paramref name="target"/> sharp and
    /// blurs what is nearer or further away, as a film camera does. It follows
    /// the object, and going over from one to the next pulls the focus.
    /// </summary>
    [SagaBlock("focus the camera on {target} with the lens at f/{fStop} over {seconds} seconds", Category = "Looks",
        Description = "Blurs what is nearer or further away. A smaller f blurs more.")]
    public void FocusOn(string target, float fStop = 2.8f, float seconds = 0.5f) =>
        FocusOn(script.Context.World.Find(target), fStop, seconds);

    /// <summary>Keeps <paramref name="target"/> sharp, such as this object or a copy made while the game runs.</summary>
    [SagaBlock(Hidden = true)]
    public void FocusOn(GameObject target, float fStop = 2.8f, float seconds = 0.5f)
    {
        if (target.IsValid && fStop > 0)
            Ask(script, GraphicsOperation.Focus, target.EntityHandle, 0, null, fStop, seconds);
    }

    /// <summary>Makes everything sharp again.</summary>
    [SagaBlock("stop focusing over {seconds} seconds", Category = "Looks",
        Description = "Everything is sharp again.")]
    public void StopFocus(float seconds = 0.5f) => Ask(GraphicsOperation.StopFocus, null, seconds);

    private GameObject Self => script.Context.Self;

    private void Surface(GameObject thing, GraphicsOperation operation, params ReadOnlySpan<float> numbers)
    {
        if (thing.IsValid) Ask(script, operation, thing.EntityHandle, 0, null, numbers);
    }

    private void Part(GameObject thing, SurfacePart part, float? value, float seconds)
    {
        if (value is { } number) Surface(thing, GraphicsOperation.Surface, (float)part, number, seconds);
    }

    /// <summary>
    /// Makes one object give off light of its own, <paramref name="strength"/>
    /// times as bright as <paramref name="color"/>. Other objects with the same
    /// material stay as they are. Above about 1 it glows; it does not light
    /// what is around it, which a lamp does.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void SetEmission(GameObject thing, Color color, float strength = 4f, float seconds = 0f) =>
        Surface(thing, GraphicsOperation.Emission, color.R * strength, color.G * strength, color.B * strength, seconds);

    /// <summary>Ends what <see cref="SetEmission"/> began.</summary>
    [SagaBlock(Hidden = true)]
    public void ClearEmission(GameObject thing, float seconds = 0f) =>
        Surface(thing, GraphicsOperation.ClearSurface, (float)SurfacePart.Emission, seconds);

    /// <summary>
    /// Changes what one object is made of: <paramref name="metallic"/> is 0
    /// for stone, wood and plastic and 1 for bare metal, and
    /// <paramref name="roughness"/> goes from 0, a mirror, to 1, chalk. What is
    /// left out stays as it is.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void SetSurface(GameObject thing, float? metallic = null, float? roughness = null, float seconds = 0f)
    {
        Part(thing, SurfacePart.Metallic, metallic, seconds);
        Part(thing, SurfacePart.Roughness, roughness, seconds);
    }

    /// <summary>
    /// Lays a clear varnish over one object, as on car paint or wet stone:
    /// <paramref name="amount"/> 0 is none and 1 a full coat.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void SetClearCoat(GameObject thing, float amount, float? roughness = null, float seconds = 0f)
    {
        Part(thing, SurfacePart.ClearCoat, amount, seconds);
        Part(thing, SurfacePart.ClearCoatRoughness, roughness, seconds);
    }

    /// <summary>Gives one object the surface of its own material back, and ends its glow.</summary>
    [SagaBlock(Hidden = true)]
    public void ClearSurface(GameObject thing, float seconds = 0f) =>
        Surface(thing, GraphicsOperation.ClearSurface, (float)SurfacePart.All, seconds);

    /// <summary>
    /// Lets a point or spot light cast shadows. Each costs time, a point light
    /// six times as much as a spot light; where the player's quality has room
    /// for fewer, the ones nearest to the camera cast. Low quality has none.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void SetShadows(GameObject lamp, bool on = true) =>
        Surface(lamp, GraphicsOperation.LampShadows, on ? 1 : 0);

    /// <summary>Makes this object glow; see <see cref="SetEmission"/>.</summary>
    [SagaBlock("glow {color} with strength {strength} over {seconds} seconds", Category = "Looks",
        Description = "Only this object glows, not others with its material. It lights nothing around it; a lamp does.")]
    public void Glow(Color color, float strength = 4f, float seconds = 0.3f) =>
        SetEmission(Self, color, strength, seconds);

    /// <summary>Ends this object's glow.</summary>
    [SagaBlock("stop glowing over {seconds} seconds", Category = "Looks",
        Description = "The object looks as its material again.")]
    public void StopGlowing(float seconds = 0.3f) => ClearEmission(Self, seconds);

    /// <summary>Makes this object look like metal; 100 is bare metal.</summary>
    [SagaBlock("make me {percent} percent {~} over {seconds} seconds", Category = "Looks",
        Family = "surface", Choice = "metal", Description = "0 is stone, wood or plastic and 100 bare metal.")]
    public void SetMetal(float percent = 100f, float seconds = 0f) =>
        SetSurface(Self, metallic: percent / 100f, seconds: seconds);

    /// <summary>Sets how rough this object is; 0 shines like a mirror.</summary>
    [SagaBlock("make me {percent} percent {~} over {seconds} seconds", Category = "Looks",
        Family = "surface", Choice = "rough", Description = "0 shines like a mirror and 100 is dull like chalk.")]
    public void SetRoughness(float percent = 50f, float seconds = 0f) =>
        SetSurface(Self, roughness: percent / 100f, seconds: seconds);

    /// <summary>Lays a clear varnish over this object.</summary>
    [SagaBlock("make me {percent} percent {~} over {seconds} seconds", Category = "Looks",
        Family = "surface", Choice = "varnished", Description = "A clear coat, as on car paint or wet stone.")]
    public void SetVarnish(float percent = 100f, float seconds = 0f) =>
        SetClearCoat(Self, percent / 100f, seconds: seconds);

    /// <summary>Gives this object the surface of its own material back.</summary>
    [SagaBlock("go back to my own surface over {seconds} seconds", Category = "Looks",
        Description = "Ends the glow and every change to metal, roughness and varnish.")]
    public void ResetSurface(float seconds = 0.3f) => ClearSurface(Self, seconds);

    /// <summary>Lets this lamp cast shadows; see <see cref="SetShadows"/>.</summary>
    [SagaBlock("my lamp casts shadows: {on}", Category = "Looks",
        Description = "For a point or spot light. Each one costs time, so give it to the few that matter.")]
    public void CastShadows(bool on = true) => SetShadows(Self, on);

    private int Emit(GameObject? source, Vector3 place, bool stays, ParticleEmitter emitter, int burst)
    {
        ArgumentNullException.ThrowIfNull(emitter);
        Span<float> values = stackalloc float[ParticleEmitter.Settings];
        emitter.Write(values);
        if (burst > 0)
        {
            // All of them within a few frames.
            const float seconds = 0.05f;
            values[4] = burst / seconds;
            values[7] = seconds;
            values[8] = burst;
        }
        var at = place + emitter.Offset;
        return Effect(GraphicsOperation.Emit, source, emitter.Picture, values, at.X, at.Y, at.Z, stays ? 1 : 0);
    }

    private int Effect(GraphicsOperation operation, GameObject? thing, GameObject? picture,
        ReadOnlySpan<float> values, params ReadOnlySpan<float> numbers) =>
        script.Context.Self.Host is { } host &&
        host.Graphics(operation, thing is { IsValid: true } ? thing.EntityHandle : 0,
            picture is { IsValid: true } ? checked((int)picture.EntityHandle) : 0, values, default, numbers, out var answer)
            ? (int)answer : 0;

    /// <summary>
    /// Lets particles come out of an object and follows it. They stop when
    /// the object is gone or <see cref="StopEmitting(int, bool)"/> is called,
    /// and the ones that fly live on. Call it once, not on every frame.
    /// Returns the emitter's number, or 0.
    /// </summary>
    public int Emit(GameObject source, ParticleEmitter emitter) =>
        source.IsValid ? Emit(source, Vector3.Zero, false, emitter, 0) : 0;

    /// <summary>Lets particles come out of a place in the world.</summary>
    public int Emit(Vector3 position, ParticleEmitter emitter) => Emit(null, position, true, emitter, 0);

    /// <summary>
    /// Throws out <paramref name="count"/> particles at once where an object
    /// is now, such as for a hit or an explosion. They stay when the object is
    /// destroyed right after. The emitter's rate and duration do not count.
    /// </summary>
    public int Burst(GameObject source, ParticleEmitter emitter, int count) =>
        source.IsValid && count > 0 ? Emit(source, Vector3.Zero, true, emitter, count) : 0;

    /// <summary>Throws out particles at once at a place in the world.</summary>
    public int Burst(Vector3 position, ParticleEmitter emitter, int count) =>
        count > 0 ? Emit(null, position, true, emitter, count) : 0;

    /// <summary>
    /// Ends an emitter. The particles that fly live on, or go
    /// <paramref name="atOnce"/>. False when there is none with this number.
    /// </summary>
    public bool StopEmitting(int emitter, bool atOnce = false) => emitter > 0 &&
        Ask(script, GraphicsOperation.StopEmitting, 0, emitter, null, atOnce ? 1 : 0) != 0;

    /// <summary>Ends every emitter that follows an object.</summary>
    [SagaBlock(Hidden = true)]
    public void StopEmitting(GameObject source, bool atOnce = false) =>
        Surface(source, GraphicsOperation.StopEmitting, atOnce ? 1 : 0);

    /// <summary>
    /// Lays a decal where a ray hit, such as a bullet hole. It moves with the
    /// object that was hit and goes when that is destroyed. Returns the
    /// decal's number, or 0.
    /// </summary>
    public int PlaceDecal(RaycastHit hit, Decal decal) => Place(hit.Object, hit.Point, hit.Normal, decal);

    /// <summary>
    /// Lays a decal on the surfaces around <paramref name="point"/>, where
    /// <paramref name="normal"/> points away from the surface:
    /// <see cref="Vector3.Up"/> for a floor.
    /// </summary>
    public int PlaceDecal(Vector3 point, Vector3 normal, Decal decal) => Place(null, point, normal, decal);

    private int Place(GameObject? on, Vector3 point, Vector3 normal, Decal decal, bool under = false)
    {
        ArgumentNullException.ThrowIfNull(decal);
        Span<float> values = stackalloc float[Decal.Settings];
        decal.Write(values, normal);
        return Effect(GraphicsOperation.PlaceDecal, on, decal.Picture, values,
            point.X, point.Y, point.Z, under ? 1 : 0);
    }

    /// <summary>Fades a decal out; false when there is none with this number.</summary>
    public bool RemoveDecal(int decal, float seconds = 0f) =>
        decal > 0 && Ask(script, GraphicsOperation.RemoveDecal, 0, decal, null, seconds) != 0;

    /// <summary>
    /// Lets this object give off particles; it replaces what it gave off
    /// before. <see cref="Emit(GameObject, ParticleEmitter)"/> sets all of it.
    /// </summary>
    [SagaBlock("give off {perSecond} {color} particles a second, {size} meters big and {speed} meters a second fast",
        Category = "Looks", Description = "Use it once, such as when the game starts. They fly up from me and fade out.")]
    public void StartParticles(Color color, float perSecond = 30f, float size = 0.2f, float speed = 1f)
    {
        StopEmitting(Self);
        Emit(Self, new ParticleEmitter { Color = color, Rate = perSecond, Size = size, Speed = speed });
    }

    /// <summary>Ends what <see cref="StartParticles"/> began.</summary>
    [SagaBlock("stop giving off particles", Category = "Looks",
        Description = "The ones that fly live on for a moment.")]
    public void StopParticles() => StopEmitting(Self);

    /// <summary>Throws particles out to all sides at once.</summary>
    [SagaBlock("burst into {count} {color} particles, {size} meters big and {speed} meters a second fast",
        Category = "Looks", Description = "Good for a hit, a coin or an explosion, also right before I am destroyed.")]
    public void BurstParticles(Color color, float count = 40f, float size = 0.15f, float speed = 4f) =>
        Burst(Self, new ParticleEmitter
        {
            Color = color, Size = size, Speed = speed, Lifetime = 1, Spread = 180, Drag = 1,
            Acceleration = new Vector3(0, -5, 0),
        }, (int)Math.Clamp(count, 0, 16384));

    /// <summary>Leaves a round mark on the ground below this object.</summary>
    [SagaBlock("leave a {color} mark {size} meters wide under me for {seconds} seconds", Category = "Looks",
        Description = "A round spot on the ground, such as a burn or a puddle. 0 seconds leaves it until the scene ends.")]
    public void LeaveMark(Color color, float size = 1f, float seconds = 10f) =>
        Place(Self, Vector3.Zero, Vector3.Up, new Decal
        {
            Color = color, Width = size, Height = size, Depth = 1, Seconds = seconds,
        }, under: true);

    /// <summary>Fades every decal out.</summary>
    [SagaBlock("wipe all marks away over {seconds} seconds", Category = "Looks",
        Description = "Every mark and decal in the scene.")]
    public void ClearDecals(float seconds = 1f) => Ask(GraphicsOperation.RemoveDecal, null, seconds);

    private int AddLightArea(GameObject area, bool indirect, float blendDistance) =>
        area.IsValid && blendDistance >= 0
            ? (int)Ask(script, GraphicsOperation.AddLightArea, area.EntityHandle, 0, null, indirect ? 1 : 0, blendDistance)
            : 0;

    /// <summary>
    /// Lets shiny things in the place that <paramref name="area"/> fills
    /// reflect that place and not only the sky. The place is found as
    /// <see cref="AddVolume"/> finds it, and is used along the world's axes
    /// also when the object is turned, so let it fit the walls. One place
    /// counts at a time: the smallest the camera is in, or else the nearest.
    /// Things that move are left out. Returns its number, or 0.
    /// </summary>
    public int AddReflections(GameObject area, float blendDistance = 1f) => AddLightArea(area, false, blendDistance);

    /// <summary>
    /// Lets light bounce in the place that <paramref name="area"/> fills: a
    /// red wall tints the floor beside it, glowing things light what is
    /// around them, and it gets dark where no light comes in. It takes the
    /// place of the sky's light there. Places count as for
    /// <see cref="AddReflections"/>. Returns its number, or 0.
    /// </summary>
    public int AddIndirectLight(GameObject area, float blendDistance = 1f) => AddLightArea(area, true, blendDistance);

    /// <summary>Ends reflections or indirect light; false when there are none with this number.</summary>
    public bool RemoveLightArea(int area) =>
        area > 0 && Ask(script, GraphicsOperation.RemoveLightArea, 0, area, null) != 0;

    /// <summary>Ends the reflections and indirect light of an object's place.</summary>
    [SagaBlock(Hidden = true)]
    public void RemoveLightArea(GameObject area) => Surface(area, GraphicsOperation.RemoveLightArea);

    /// <summary>
    /// Draws the reflections and indirect light again. They follow the light
    /// by themselves; use this after things moved or changed, such as a door
    /// that opened. Not on every frame.
    /// </summary>
    [SagaBlock("draw reflections and indirect light again", Category = "Looks",
        Description = "After things moved, such as a door that opened. A change of light is followed by itself.")]
    public void RefreshLight() => Ask(GraphicsOperation.RefreshLight, null);

    /// <summary>Gives the place this object fills reflections; see <see cref="AddReflections"/>.</summary>
    [SagaBlock("give the place I fill its own {~}", Category = "Looks", Family = "light area", Choice = "reflections",
        Description = "Shiny things there reflect the place, not only the sky. For a big see-through box around a room.")]
    public void ReflectMyPlace() => AddReflections(Self);

    /// <summary>Gives the place this object fills indirect light; see <see cref="AddIndirectLight"/>.</summary>
    [SagaBlock("give the place I fill its own {~}", Category = "Looks", Family = "light area", Choice = "indirect light",
        Description = "Light bounces off walls and floors, and it gets dark where no light comes in.")]
    public void LightMyPlace() => AddIndirectLight(Self);

    /// <summary>Ends what <see cref="ReflectMyPlace"/> and <see cref="LightMyPlace"/> began.</summary>
    [SagaBlock("take reflections and indirect light from the place I fill", Category = "Looks",
        Description = "The sky lights it again.")]
    public void ClearMyPlace() => RemoveLightArea(Self);

    private float Read(PlayerGraphics setting) => Ask(GraphicsOperation.GetPlayer, null, (float)setting);

    private void Write(PlayerGraphics setting, float value) =>
        Ask(GraphicsOperation.SetPlayer, null, (float)setting, value);

    /// <summary>
    /// How much the player's computer works on each frame. Like the other
    /// settings of the player it changes at once and is kept for the next time
    /// the game runs, so change it only when the player asks.
    /// </summary>
    public GraphicsQuality Quality
    {
        get => (GraphicsQuality)(int)Read(PlayerGraphics.Quality);
        set => Write(PlayerGraphics.Quality, (float)value);
    }

    /// <summary>How sharp the scene is drawn, from 0.5 to 1 of the window's size. Less is faster; text stays sharp.</summary>
    public float RenderScale
    {
        get => Read(PlayerGraphics.RenderScale) / 100f;
        set => Write(PlayerGraphics.RenderScale, value * 100f);
    }

    /// <summary>Whether frames wait for the screen, so the picture never tears.</summary>
    public bool VSync
    {
        get => Read(PlayerGraphics.VSync) != 0;
        set => Write(PlayerGraphics.VSync, value ? 1 : 0);
    }

    /// <summary>Whether the game fills the whole screen.</summary>
    public bool Fullscreen
    {
        get => Read(PlayerGraphics.Fullscreen) != 0;
        set => Write(PlayerGraphics.Fullscreen, value ? 1 : 0);
    }

    private const string QualityHint = "For a settings menu. It changes at once and is kept for the next time.";

    /// <summary>For very old computers.</summary>
    [SagaBlock("set the graphics quality to {~}", Category = "Looks", Family = "graphics quality", Choice = "low",
        Description = QualityHint)]
    public void UseLowQuality() => Quality = GraphicsQuality.Low;

    /// <summary>For graphics built into the processor.</summary>
    [SagaBlock("set the graphics quality to {~}", Category = "Looks", Family = "graphics quality", Choice = "medium",
        Description = QualityHint)]
    public void UseMediumQuality() => Quality = GraphicsQuality.Medium;

    /// <summary>All effects.</summary>
    [SagaBlock("set the graphics quality to {~}", Category = "Looks", Family = "graphics quality", Choice = "high",
        Description = QualityHint)]
    public void UseHighQuality() => Quality = GraphicsQuality.High;

    /// <summary>For fast graphics cards.</summary>
    [SagaBlock("set the graphics quality to {~}", Category = "Looks", Family = "graphics quality", Choice = "ultra",
        Description = QualityHint)]
    public void UseUltraQuality() => Quality = GraphicsQuality.Ultra;

    /// <summary>What this computer draws best.</summary>
    [SagaBlock("set the graphics quality to {~}", Category = "Looks", Family = "graphics quality",
        Choice = "what fits this computer", Description = QualityHint)]
    public void UseRecommendedQuality() => Quality = (GraphicsQuality)(int)Read(PlayerGraphics.Recommended);

    /// <summary>Sets <see cref="RenderScale"/> in percent, 50 to 100.</summary>
    [SagaBlock("draw the scene at {percent} percent of the screen's size", Category = "Looks",
        Description = "50 to 100. Less is faster and less sharp; text stays sharp.")]
    public void SetRenderScale(float percent = 100f) => RenderScale = percent / 100f;

    /// <summary>Sets <see cref="VSync"/>.</summary>
    [SagaBlock("wait for the screen between frames: {on}", Category = "Looks",
        Description = "On, the picture never tears. Off, the game draws as many frames as it can.")]
    public void SetVSync(bool on = true) => VSync = on;

    /// <summary>Sets <see cref="Fullscreen"/>.</summary>
    [SagaBlock("fill the whole screen: {on}", Category = "Looks",
        Description = "Off shows the game in a window.")]
    public void SetFullscreen(bool on = true) => Fullscreen = on;
}
