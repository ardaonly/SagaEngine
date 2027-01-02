# Windows

Choose **Packages → Windows → Add to project** to open extra desktop views
of the scene. Each view has its own camera and window. All views share the
same objects, physics and game clock.

## Watch a second camera

Place a second camera in the scene. Give it the scene ID `gate-camera` and
point it at a door. Leave the player's camera as the main camera.

Under **When the game starts**, add **open window** with 1, 480 and 320.
Then add **show camera** with `gate-camera` and 1. Press **Play** and move the
door. Both views show the change. Close the extra window to keep playing
in the main one.

```csharp
using SagaEngine.Scripting;

public sealed class GateMonitor : SagaBehavior
{
    public override void OnStart()
    {
        Windows.Open(1, 480, 320);
        Windows.SetCamera(1, "gate-camera");
    }

    public override void OnUpdate(float dt)
    {
        if (Input.IsPressed("E"))
        {
            if (Windows.IsOpen(1)) Windows.Close(1);
            else
            {
                Windows.Open(1, 480, 320);
                Windows.SetCamera(1, "gate-camera");
            }
        }
    }
}
```

The **Looks** blocks change a view. **Detect** has conditions and values
you can put in other blocks. The module is `windows.highlevel`.

## Choose a view

- Window 0 is the main game. You can read it. The commands below change
  windows 1, 2 and 3. All behaviors in a scene use the same numbers.
- `Windows.Open(1, 640, 360)` requests a view of the main camera. Opening
  an existing view leaves it as it is. `Windows.IsOpen(1)` includes a pending
  request. Check `Windows.IsReady(1)` on a later frame for a real window.
- `Windows.SetCamera(1, "gate-camera")` uses a scene object's position and
  rotation. A camera also supplies the lens. Write its scene ID in quotes.
  `Windows.UseMainCamera(1)` follows the main camera again. A deleted camera
  also returns the view to the main camera.
- `Windows.Close(1)` releases the view. Switching scenes closes all extra
  windows. The player can also close one by hand.
- Input, game menus and the webcam preview stay in the main window. Click
  the main window to play again. Each extra view needs its own graphics
  resources, so start with one small view.

## Use the desktop

Window changes take effect at a frame boundary. Read back what the desktop
accepted on the next update. Sizes and positions use desktop units, which
can be larger than individual pixels on a high-resolution display.

| Call | What it does |
| --- | --- |
| `Windows.Resize(1, 640, 360)` | Request a client width and height from 1 to 8192 each. |
| `Windows.Width(1)`, `Windows.Height(1)` | Read the actual size. |
| `Windows.Move(1, 100, 80)` | Request a position from the top left of the desktop. |
| `Windows.HasPosition(1)` | Check before using `Windows.X(1)` and `Windows.Y(1)`. Another monitor can have negative coordinates. |
| `Windows.SetBorderless(1, true)` | Ask to hide the frame. Check with `Windows.IsBorderless(1)`. |
| `Windows.SetOpacity(1, 0.7f)` | Request opacity from 0 to 1 for the whole window. Read it with `Windows.Opacity(1)`. |
| `Windows.IsFocused(1)` | Check whether this window has keyboard focus. |

The package uses Saga's SDL desktop backend. The current game builds target
Windows and Linux. The macOS window code uses a Metal view, but Saga does
not yet ship a macOS game build. On Wayland the renderer needs XWayland.
Saga selects X11 when both displays are available unless you set an SDL video
driver yourself. Some desktops keep windows opaque or retain their frames.
Give players another way to progress when a desktop feature is unavailable.

Each player opens views locally. On a headless server `Windows.IsAvailable()`
is false and no windows open. If the display cannot create another view,
the request closes and the game reports a warning.
