// SPDX-License-Identifier: MPL-2.0
/// @file CameraLowLevel.cs
/// @brief com.saga.camera low level: the camera's numbers, for a feel of your own.

namespace SagaEngine.Scripting;

/// <summary>The camera's finer settings; matches the native ScriptCameraSetting.</summary>
internal enum CameraSetting
{
    Smoothing = 0,
    DeadZone = 1,
    FieldOfView = 2,
    PitchLimits = 3,
    Collision = 4,
    CollisionLayers = 5,
}

/// <summary>
/// Exact control of the camera, reached from a behavior as
/// <c>CameraRig</c>. Part of the com.saga.camera package. Settings last until
/// the scene ends. Every call returns false when the engine did not take it.
/// </summary>
public sealed class ScriptCameraRig
{
    private readonly SagaScript script;

    internal ScriptCameraRig(SagaScript script)
    {
        this.script = script;
    }

    private GameObject Self => script.Context.Self;

    private bool Set(CameraSetting setting, float value, float other = 0) =>
        ScriptCamera.Ask(Self, CameraOperation.Set, 0, (float)setting, value, other, out _);

    private CameraAnswer Now
    {
        get
        {
            ScriptCamera.Ask(Self, CameraOperation.Read, 0, 0, 0, 0, out var answer);
            return answer;
        }
    }

    /// <summary>Degrees the third or first person camera is turned around; 0 looks along -Z.</summary>
    public float Yaw => Now.Yaw;

    /// <summary>Degrees the third or first person camera looks up; negative looks down.</summary>
    public float Pitch => Now.Pitch;

    /// <summary>How many times closer than the scene's camera the view is now.</summary>
    public float CurrentZoom => Now.Zoom;

    /// <summary>Turns a third or first person camera by these degrees.</summary>
    [SagaBlock("camera: turn by {yaw} and tilt by {pitch} degrees", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.Turn({yaw}, {pitch});", Description = "Turns a third or first person camera.")]
    public bool Turn(float yaw, float pitch) =>
        ScriptCamera.Ask(Self, CameraOperation.Turn, 0, yaw, pitch, 0, out _);

    /// <summary>About how long the camera takes to catch up; 0 stays right with the object.</summary>
    [SagaBlock("camera: catch up in {seconds} seconds", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetSmoothing({seconds});", Description = "0 stays right with what it follows.")]
    public bool SetSmoothing(float seconds) => Set(CameraSetting.Smoothing, seconds);

    /// <summary>How far the object may move before the camera goes along.</summary>
    [SagaBlock("camera: let it move {meters} meters first", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetDeadZone({meters});",
        Description = "What the camera follows may move this far before the camera goes along.")]
    public bool SetDeadZone(float meters) => Set(CameraSetting.DeadZone, meters);

    /// <summary>How much a 3D camera sees up and down, 5 to 150 degrees; 0 is the scene's own.</summary>
    [SagaBlock("camera: see {degrees} degrees", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetFieldOfView({degrees});",
        Description = "The field of view of a 3D camera. 0 goes back to the scene's own.")]
    public bool SetFieldOfView(float degrees) => Set(CameraSetting.FieldOfView, degrees);

    /// <summary>How far down and up the camera tilts, from -89 to 89 degrees.</summary>
    [SagaBlock("camera: tilt between {lowest} and {highest} degrees", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetPitchLimits({lowest}, {highest});", Description = "Negative looks down.")]
    public bool SetPitchLimits(float lowest, float highest) => Set(CameraSetting.PitchLimits, lowest, highest);

    /// <summary>Whether a third person camera comes closer when a wall stands in the way.</summary>
    [SagaBlock("camera: stop at walls {on}", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetCollision({on});", Description = "Off lets the third person camera pass through walls.")]
    public bool SetCollision(bool on) => Set(CameraSetting.Collision, on ? 1 : 0);

    /// <summary>The physics layers that stop a third person camera; all of them at first.</summary>
    [SagaBlock("camera: stop only at layers {layers}", Category = "Looks", Level = BlockLevel.Low,
        Code = "CameraRig.SetCollisionLayers({layers});",
        Description = "Only bodies on these layers bring the third person camera closer.")]
    public bool SetCollisionLayers(uint layers) =>
        Set(CameraSetting.CollisionLayers, layers & 0xFFFF, layers >> 16);
}
