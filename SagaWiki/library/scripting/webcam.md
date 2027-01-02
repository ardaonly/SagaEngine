# Webcam

Choose **Packages → Webcam → Add to project**. Webcam uses the player's
physical camera with permission. [Camera](camera.md) controls the view of
the game world. You can use either package independently or both together.

## Wave to reveal a ghost

Put a ghost in the scene. Give it a behavior with these blocks.

1. Under **When the game starts**, add **ask to use the player's webcam**
   from **Detect**.
2. Add **show webcam at x 75 y 5 width 20 percent** from **Looks**.
3. Under **Forever**, add **if motion on the left of the webcam is above
   5 percent**. Show the ghost inside it.

Press Play and allow access. Wave in the left half of the preview. If
small movements go unnoticed, try 2 percent. The C# version below makes
the ghost disappear again after one second. Space works even if the player
declines access.

```csharp
using SagaEngine.Scripting;

public sealed class WaveGhost : SagaBehavior
{
    private float remaining;

    public override void OnStart()
    {
        Webcam.Enable();
        Webcam.Show(75, 5, 20);
    }

    public override void OnUpdate(float dt)
    {
        if (Webcam.MotionOnLeft(5) || Input.IsPressed("Space"))
            remaining = 1;
        Self.Visible = remaining > 0;
        remaining -= dt;
    }
}
```

## Read the image

The `webcam.highlevel` module adds conditions and values to **Detect**.
Check them in **Forever**. The first frame establishes a baseline and reports
zero motion. A change in lighting can also register as movement.

| C# | Meaning |
| --- | --- |
| `Webcam.IsReady()` | A live image has arrived. Check on a later frame after calling `Enable()`. |
| `Webcam.IsUnavailable()` | Access was declined or revoked, the device failed, or the game is running without an interactive window. |
| `Webcam.Motion` | Percentage of pixels whose brightness changed noticeably since the previous frame. |
| `Webcam.MotionAbove(5)` | More than 5 percent of the image changed. |
| `Webcam.MotionOnLeft(5)`, `Webcam.MotionOnRight(5)` | More than 5 percent of that half changed. The sides match the preview. |
| `Webcam.Brightness` | Average brightness from 0 to 100. Both readings are zero before the first frame. |
| `Webcam.IsDark(20)` | A live image is available and its brightness is below 20 percent. Try covering the lens. |

## Control the preview

The **Looks** blocks share one preview in the main window. `Webcam.Show(x, y, width)`
uses screen percentages measured from the top left. The preview keeps its
aspect ratio and fits inside the window. `Webcam.SetMirrored(false)` turns
off the default mirror and switches the motion zones to match.

`Webcam.Hide()` hides the preview while readings continue. Use
`Webcam.Disable()` to close the device and clear the image. Leaving the
scene also closes it. The next scene must call `Webcam.Enable()` again.

## Player controls

Saga asks once per session. The green camera and **F9** indicator stays
visible during capture. **F9** stops access for the rest of the session,
including after a scene change. Switching away from the game closes the
camera. Returning starts with a fresh frame.

The package keeps images local. Scripts get measurements and preview
controls. The package never writes or sends video. [Microphone](microphone.md)
has its own permission. Webcam uses a compatible YUY2 video stream on Windows
or YUYV on Linux. Provide a key or button for players without a compatible
camera.
