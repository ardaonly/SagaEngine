// SPDX-License-Identifier: MPL-2.0
/// @file UiLowLevel.cs
/// @brief com.saga.ui low level: a project's own RmlUi screens, opened, closed and filled from C#.
///
/// A project can make its own screens: RmlUi documents named in its screen
/// file, Content/UI/runtime.ui.json, each shown while a state key has the
/// value "shown", with its texts and bars bound to other keys of the same
/// object. These calls write those keys, in the words of the screen file, and
/// need the same constant names in quotes that it uses.

namespace SagaEngine.Scripting;

/// <summary>
/// The project's own screens, reached from a behavior as <c>Screens</c>. Part
/// of the com.saga.ui package's low level. A button on a screen presses the
/// control its binding names, so "when … is pressed" hears a click.
/// </summary>
public sealed class ScriptScreens
{
    private readonly SagaScript script;

    internal ScriptScreens(SagaScript script)
    {
        this.script = script;
    }

    private ScriptScreen Screen => script.Context.Screen;

    /// <summary>
    /// Shows the screen whose visibility is bound to <paramref name="key"/> with
    /// the value "shown" in the screen file.
    /// </summary>
    [SagaBlock("show the screen {key}", Category = "Looks", Level = BlockLevel.Low,
        Description = "Shows a screen of the project's screen file: its key becomes \"shown\".")]
    public void Show(string key) => Screen.Text(key, "shown");

    /// <summary>Hides the screen whose visibility is bound to <paramref name="key"/>.</summary>
    [SagaBlock("hide the screen {key}", Category = "Looks", Level = BlockLevel.Low,
        Description = "Hides a screen of the project's screen file: its key becomes \"hidden\".")]
    public void Hide(string key) => Screen.Text(key, "hidden");

    /// <summary>True while this object's <paramref name="key"/> is "shown".</summary>
    [SagaBlock("if the screen {key} is shown", Category = "Looks", Level = BlockLevel.Low,
        Description = "Runs the blocks inside while that screen's key is \"shown\".")]
    public bool IsShown(string key) =>
        script.Context.State.TryGetString(key, out var value) && value == "shown";

    /// <summary>Writes <paramref name="text"/> under <paramref name="key"/>, for a text binding.</summary>
    [SagaBlock("set the screen text {key} to {text}", Category = "Looks", Level = BlockLevel.Low,
        Description = "Writes words for a text the screen file binds to that key.")]
    public void SetText(string key, string text) => Screen.Text(key, text ?? "");

    /// <summary>Writes <paramref name="value"/> under <paramref name="key"/>, for a text binding of a number.</summary>
    [SagaBlock("set the screen number {key} to {value}", Category = "Looks", Level = BlockLevel.Low,
        Description = "Writes a number for a text the screen file binds to that key as Double.")]
    public void SetNumber(string key, double value) => Screen.Number(key, value);

    /// <summary>
    /// Fills the bar bound to <paramref name="key"/> to <paramref name="percent"/>
    /// percent, for a progress binding.
    /// </summary>
    [SagaBlock("fill the screen bar {key} to {percent} percent", Category = "Looks", Level = BlockLevel.Low,
        Description = "Fills a bar the screen file binds to that key, from 0 to 100 percent.")]
    public void Fill(string key, double percent) =>
        Screen.Bar(key, double.IsFinite(percent) ? Math.Clamp(percent, 0, 100) / 100 : 0);
}
