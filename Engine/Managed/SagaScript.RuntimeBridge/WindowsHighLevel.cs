// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptWindows? windows;
    protected ScriptWindows Windows => windows ??= new ScriptWindows(this);
}

/// <summary>Extra local views of this scene. Read the main window as 0 and open views 1 to 3.</summary>
public sealed class ScriptWindows
{
    private readonly SagaScript script;
    internal ScriptWindows(SagaScript script) => this.script = script;

    private float Ask(GraphicsOperation op, int window, float x = 0, float y = 0, long camera = 0) =>
        window is >= 0 and <= 3 ? ScriptGraphics.Ask(script, op, camera, window, null, x, y) : 0;

    [SagaBlock("if game windows are available", Category = "Detect")]
    public bool IsAvailable() => Ask(GraphicsOperation.WindowAvailable, 0) != 0;

    [SagaBlock("open window {window} width {width} height {height}", Category = "Looks",
        Description = "Open view 1, 2 or 3 of this scene. Check if it is ready on a later frame.")]
    public void Open(int window = 1, int width = 640, int height = 360) =>
        Ask(GraphicsOperation.WindowOpen, window, width, height);

    [SagaBlock("close window {window}", Category = "Looks")]
    public void Close(int window = 1) => Ask(GraphicsOperation.WindowClose, window);

    [SagaBlock("if window {window} is open", Category = "Detect",
        Description = "Includes a pending request. Closing this view by hand clears it.")]
    public bool IsOpen(int window = 1) => Ask(GraphicsOperation.WindowIsOpen, window) != 0;

    [SagaBlock("if window {window} is ready", Category = "Detect")]
    public bool IsReady(int window = 1) => Ask(GraphicsOperation.WindowReady, window) != 0;

    [SagaBlock("show camera {target} in window {window}", Category = "Looks",
        Description = "Use the position and orientation of a scene object. A camera supplies its lens too.")]
    public void SetCamera(int window = 1, string target = "Camera")
    {
        if (window is < 1 or > 3 || string.IsNullOrWhiteSpace(target)) return;
        var camera = script.Context.World.Find(target);
        if (camera.EntityHandle != 0) Ask(GraphicsOperation.WindowCamera, window, camera: camera.EntityHandle);
    }

    [SagaBlock("show the main camera in window {window}", Category = "Looks")]
    public void UseMainCamera(int window = 1) => Ask(GraphicsOperation.WindowCamera, window);

    [SagaBlock("move window {window} to desktop x {x} y {y}", Category = "Looks",
        Description = "The desktop may choose the position. Check if the window has a desktop position first.")]
    public void Move(int window = 1, int x = 100, int y = 100) => Ask(GraphicsOperation.WindowMove, window, x, y);

    [SagaBlock("resize window {window} to width {width} height {height}", Category = "Looks")]
    public void Resize(int window = 1, int width = 640, int height = 360) =>
        Ask(GraphicsOperation.WindowResize, window, width, height);

    [SagaBlock("make window {window} borderless {on}", Category = "Looks")]
    public void SetBorderless(int window = 1, bool on = true) =>
        Ask(GraphicsOperation.WindowBorderless, window, on ? 1 : 0);

    [SagaBlock("set window {window} opacity to {opacity}", Category = "Looks",
        Description = "From 0 (transparent) to 1 (opaque). Some desktops keep the view opaque.")]
    public void SetOpacity(int window = 1, float opacity = 0.8f)
    {
        if (opacity is >= 0 and <= 1) Ask(GraphicsOperation.WindowOpacity, window, opacity);
    }

    [SagaBlock("if window {window} has a desktop position", Category = "Detect")]
    public bool HasPosition(int window = 1) => Ask(GraphicsOperation.WindowHasPosition, window) != 0;

    [SagaBlock("if window {window} has focus", Category = "Detect")]
    public bool IsFocused(int window = 1) => Ask(GraphicsOperation.WindowFocused, window) != 0;

    [SagaBlock("if window {window} is borderless", Category = "Detect")]
    public bool IsBorderless(int window = 1) => Ask(GraphicsOperation.WindowIsBorderless, window) != 0;

    public int X(int window = 1) => (int)Ask(GraphicsOperation.WindowX, window);
    public int Y(int window = 1) => (int)Ask(GraphicsOperation.WindowY, window);
    public int Width(int window = 1) => (int)Ask(GraphicsOperation.WindowWidth, window);
    public int Height(int window = 1) => (int)Ask(GraphicsOperation.WindowHeight, window);
    public float Opacity(int window = 1) => Ask(GraphicsOperation.WindowGetOpacity, window);
}
