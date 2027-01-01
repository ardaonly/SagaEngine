// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptCamera? camera;
    private ScriptCameraRig? cameraRig;

    /// <summary>The game's camera: follow, shake, zoom and look (com.saga.camera high level).</summary>
    protected ScriptCamera Camera => camera ??= new ScriptCamera(this);

    /// <summary>The camera's exact settings (com.saga.camera low level).</summary>
    protected ScriptCameraRig CameraRig => cameraRig ??= new ScriptCameraRig(this);

    internal void WalkFromCamera(float x, float z, float jumpHeight) => Walk(x, z, jumpHeight);
}
