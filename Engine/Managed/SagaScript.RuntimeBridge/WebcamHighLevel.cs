// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptWebcam? webcam;

    /// <summary>The player's physical webcam (com.saga.webcam), independent of the scene camera.</summary>
    protected ScriptWebcam Webcam => webcam ??= new ScriptWebcam(this);
}

/// <summary>
/// A local preview and coarse readings from the player's webcam. Only the
/// engine sees the image. All behaviors in this scene share the same device.
/// </summary>
public sealed class ScriptWebcam
{
    private readonly SagaScript script;
    internal ScriptWebcam(SagaScript script) => this.script = script;

    private float Ask(GraphicsOperation op, params ReadOnlySpan<float> values) =>
        ScriptGraphics.Ask(script, op, 0, 0, null, values);

    [SagaBlock("ask to use the player's webcam", Category = "Detect",
        Description = "Ask once for this session. The player can press F9 to stop webcam access.")]
    public void Enable() => Ask(GraphicsOperation.WebcamEnable);

    [SagaBlock("turn off the webcam", Category = "Detect")]
    public void Disable() => Ask(GraphicsOperation.WebcamDisable);

    [SagaBlock("if the webcam is ready", Category = "Detect",
        Description = "True after the first live image arrives, while the game has focus.")]
    public bool IsReady() => Ask(GraphicsOperation.WebcamReady) != 0;

    [SagaBlock("if the webcam is unavailable", Category = "Detect")]
    public bool IsUnavailable() => Ask(GraphicsOperation.WebcamUnavailable) != 0;

    /// <summary>Mean brightness from 0 to 100. Zero before the first frame.</summary>
    public float Brightness => Ask(GraphicsOperation.WebcamBrightness);

    /// <summary>Percentage of the image that changed noticeably between frames.</summary>
    public float Motion => Ask(GraphicsOperation.WebcamMotion);

    [SagaBlock("if webcam motion is above {percent} percent", Category = "Detect")]
    public bool MotionAbove(float percent = 5) => percent >= 0 && Motion > percent;

    [SagaBlock("if motion on the left of the webcam is above {percent} percent", Category = "Detect")]
    public bool MotionOnLeft(float percent = 5) => percent >= 0 && Ask(GraphicsOperation.WebcamLeft) > percent;

    [SagaBlock("if motion on the right of the webcam is above {percent} percent", Category = "Detect")]
    public bool MotionOnRight(float percent = 5) => percent >= 0 && Ask(GraphicsOperation.WebcamRight) > percent;

    [SagaBlock("if webcam brightness is below {percent} percent", Category = "Detect")]
    public bool IsDark(float percent = 20) => IsReady() && Brightness < percent;

    [SagaBlock("show webcam at x {x} y {y} width {width} percent", Category = "Looks",
        Description = "Position from the top left in screen percentages. Ask for access first.")]
    public void Show(float x = 75, float y = 5, float width = 20)
    {
        if (float.IsFinite(x) && float.IsFinite(y) && float.IsFinite(width) && width > 0)
            Ask(GraphicsOperation.WebcamShow, x, y, width);
    }

    [SagaBlock("hide the webcam preview", Category = "Looks",
        Description = "Motion and brightness stay on. Turn off the webcam to end capture.")]
    public void Hide() => Ask(GraphicsOperation.WebcamHide);

    [SagaBlock("mirror the webcam image {on}", Category = "Looks",
        Description = "On by default. Left and right motion follow the displayed image.")]
    public void SetMirrored(bool on = true) => Ask(GraphicsOperation.WebcamMirror, on ? 1 : 0);
}
