// SPDX-License-Identifier: MPL-2.0
/// @file CameraHighLevel.cs
/// @brief com.saga.camera high level: follow, third and first person, shake, zoom and look.
///
/// A call only says what the camera should do. The runtime works the view out
/// once a frame after every behavior ran, so the camera never trails what it
/// follows, and a shake never moves the camera object itself.
///
/// Each player has their own camera. In a multiplayer game a call counts only
/// on the machine that runs the object, so a character that follows itself
/// does so on its own player's screen. A server without a screen shows nothing.

namespace SagaEngine.Scripting;

/// <summary>What a script asks of the camera; matches the native ScriptCameraOperation.</summary>
internal enum CameraOperation
{
    Follow = 0,
    ThirdPerson = 1,
    FirstPerson = 2,
    Stop = 3,
    Shake = 4,
    Zoom = 5,
    LookAt = 6,
    Turn = 7,
    Set = 8,
    Read = 9,
    Keep = 10,
}

/// <summary>The camera after a request: where it looks, how it follows and how close it is.</summary>
internal readonly record struct CameraAnswer(float Yaw, float Pitch, float Mode, float Zoom)
{
    public const float FirstPerson = 3;
}

/// <summary>
/// The game's camera in plain words, reached from a behavior as
/// <c>Camera</c>. Part of the com.saga.camera package; it moves the scene's
/// main camera, in 3D and in 2D.
/// </summary>
public sealed class ScriptCamera
{
    private readonly SagaScript script;

    internal ScriptCamera(SagaScript script)
    {
        this.script = script;
    }

    private GameObject Self => script.Context.Self;

    internal static bool Ask(GameObject self, CameraOperation operation, long entity, float a, float b, float c,
        out CameraAnswer answer)
    {
        answer = new CameraAnswer(0, 0, 0, 1);
        return self.Host is not null && ScriptPhysics.OwnedHere(self) &&
            self.Host.Camera(operation, entity, a, b, c, out answer);
    }

    private bool Ask(CameraOperation operation, long entity = 0, float a = 0, float b = 0, float c = 0) =>
        Ask(Self, operation, entity, a, b, c, out _);

    /// <summary>
    /// Follows this object smoothly and keeps the angle and distance the
    /// camera has in the scene. In a 2D scene with a Camera 2D, that
    /// component's own smoothing, dead zone and bounds stay in use. When
    /// another object follows later, such as a new copy of a lost player, the
    /// camera goes over to it and keeps the same distance.
    /// </summary>
    [SagaBlock("camera: follow me", Category = "Looks",
        Description = "The camera follows this object and keeps the angle and distance it has in the scene.")]
    public void Follow() => Ask(CameraOperation.Follow, Self.EntityHandle);

    /// <summary>
    /// Also keeps the object with the scene id <paramref name="target"/> in
    /// view while the camera follows with <see cref="Follow"/>: it looks at
    /// the middle and backs away until everything fits. Up to 16 objects.
    /// </summary>
    [SagaBlock("camera: keep {target} in view too", Category = "Looks",
        Description = "With camera: follow me, backs away until both fit. Good for two players or a boss.")]
    public void KeepInView(string target) => KeepInView(script.Context.World.Find(target));

    /// <summary>Also keeps <paramref name="other"/> in view, such as a copy made while the game runs.</summary>
    public void KeepInView(GameObject other) => Keep(other, true);

    /// <summary>Lets go of the object with the scene id <paramref name="target"/> again.</summary>
    [SagaBlock("camera: stop keeping {target} in view", Category = "Looks",
        Description = "The camera comes back to what it follows.")]
    public void StopKeepingInView(string target) => StopKeepingInView(script.Context.World.Find(target));

    /// <summary>Lets go of <paramref name="other"/> again.</summary>
    public void StopKeepingInView(GameObject other) => Keep(other, false);

    private void Keep(GameObject other, bool keep)
    {
        if (other.IsValid) Ask(CameraOperation.Keep, other.EntityHandle, keep ? 1 : 0);
    }

    /// <summary>
    /// Follows this object from <paramref name="distance"/> meters behind and
    /// <paramref name="height"/> meters up, and comes closer when a wall
    /// stands between. Turn it with <see cref="TurnWithInput"/>. In a 2D
    /// scene this is the same as <see cref="Follow"/>.
    /// </summary>
    [SagaBlock("camera: follow me from {distance} meters behind and {height} up", Category = "Looks",
        Description = "A third person camera. It comes closer when a wall is in the way.")]
    public void ThirdPerson(float distance = 5f, float height = 2f) =>
        Ask(CameraOperation.ThirdPerson, Self.EntityHandle, distance, height, Self.Rotation.Y);

    /// <summary>
    /// Looks through this object's eyes, <paramref name="eyeHeight"/> meters
    /// above its middle. <see cref="TurnWithInput"/> looks around and turns
    /// the object with it.
    /// </summary>
    [SagaBlock("camera: see through my eyes at {eyeHeight} meters", Category = "Looks",
        Description = "A first person camera, that many meters above this object's middle.")]
    public void FirstPerson(float eyeHeight = 0.6f) =>
        Ask(CameraOperation.FirstPerson, Self.EntityHandle, 0, eyeHeight, Self.Rotation.Y);

    /// <summary>Stops following; the camera stays where it is.</summary>
    [SagaBlock("camera: stop following", Category = "Looks",
        Description = "The camera stays where it is until something asks it to follow again.")]
    public void StopFollowing() => Ask(CameraOperation.Stop);

    /// <summary>
    /// Turns a third or first person camera with the mouse, or with any
    /// Axis2D input named <paramref name="lookAction"/>. Call it in every
    /// update. In first person the object turns to where the camera looks.
    /// </summary>
    [SagaBlock("camera: turn with the mouse at speed {speed}", Category = "Looks",
        Code = "Camera.TurnWithInput({speed});",
        Description = "Put it in Every frame. Needs a Look input that reads the mouse's motion.")]
    public void TurnWithInput(float speed = 0.15f, string lookAction = "Look")
    {
        if (!float.IsFinite(speed)) return;
        var look = script.Context.Input.Vector(lookAction);
        if (Ask(Self, CameraOperation.Turn, 0, -look.X * speed, look.Y * speed, 0, out var camera) &&
            camera.Mode == CameraAnswer.FirstPerson)
            Self.Rotation = new Vector3(0, camera.Yaw, 0);
    }

    /// <summary>
    /// Walks this object where the camera looks: up on the
    /// <paramref name="moveAction"/> input goes away from the camera. Otherwise
    /// like WalkWithInput, and in third person the object turns the way it goes.
    /// </summary>
    [SagaBlock("walk where the camera looks at {metersPerSecond} and jump {jumpHeight}", Category = "Motion",
        Code = "Camera.WalkWithInput({metersPerSecond}, {jumpHeight});",
        Description = "Walks with the move keys, up being away from the camera. Put it in Every frame.")]
    public void WalkWithInput(float metersPerSecond = 5f, float jumpHeight = 1.2f,
        string moveAction = "Move", string jumpAction = "Jump")
    {
        Ask(Self, CameraOperation.Read, 0, 0, 0, 0, out var camera);
        var input = script.Context.Input;
        var move = input.Vector(moveAction);
        var (sin, cos) = MathF.SinCos(camera.Yaw * MathF.PI / 180f);
        var x = move.X * cos - move.Y * sin;
        var z = -move.X * sin - move.Y * cos;
        if (camera.Mode != CameraAnswer.FirstPerson && x * x + z * z > 0.01f)
            Self.Rotation = new Vector3(0, MathF.Atan2(-x, -z) * 180f / MathF.PI, 0);
        script.WalkFromCamera(x * metersPerSecond, z * metersPerSecond,
            jumpHeight > 0f && script.WalkGrounded && input.IsPressed(jumpAction) ? jumpHeight : 0f);
    }

    /// <summary>
    /// Shakes the view for <paramref name="seconds"/>, fading out.
    /// <paramref name="strength"/> goes from 0 to 1. A player who asked for
    /// reduced motion sees no shake.
    /// </summary>
    [SagaBlock("camera: shake with strength {strength} for {seconds} seconds", Category = "Looks",
        Description = "Shakes the view and fades out. Strength goes from 0 to 1.")]
    public void Shake(float strength = 0.5f, float seconds = 0.4f) =>
        Ask(CameraOperation.Shake, 0, strength, seconds);

    /// <summary>
    /// Zooms to <paramref name="times"/> as close as the scene's camera over
    /// <paramref name="seconds"/>: 2 is twice as close and 1 is back to normal.
    /// </summary>
    [SagaBlock("camera: zoom to {times} times in {seconds} seconds", Category = "Looks",
        Description = "2 is twice as close, 0.5 shows twice as much and 1 is back to normal.")]
    public void Zoom(float times = 2f, float seconds = 0.3f) => Ask(CameraOperation.Zoom, 0, times, seconds);

    /// <summary>
    /// Looks at the object with the scene id <paramref name="target"/> for
    /// <paramref name="seconds"/>, then goes back to what it did. A 2D camera
    /// slides over to it.
    /// </summary>
    [SagaBlock("camera: look at {target} for {seconds} seconds", Category = "Looks",
        Description = "Shows that object, then goes back to what the camera did before.")]
    public void LookAt(string target, float seconds = 2f) => LookAt(script.Context.World.Find(target), seconds);

    /// <summary>Looks at <paramref name="other"/> for <paramref name="seconds"/>.</summary>
    public void LookAt(GameObject other, float seconds = 2f)
    {
        if (other.IsValid) Ask(CameraOperation.LookAt, other.EntityHandle, seconds);
    }
}
