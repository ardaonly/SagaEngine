// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptGraphics? graphics;
    private ScriptRenderer? renderer;

    /// <summary>The scene's look, focus and the player's graphics settings (com.saga.graphics high level).</summary>
    protected ScriptGraphics Graphics => graphics ??= new ScriptGraphics(this);

    /// <summary>Exact control of the renderer (com.saga.graphics low level).</summary>
    protected ScriptRenderer Renderer => renderer ??= new ScriptRenderer(this);
}
