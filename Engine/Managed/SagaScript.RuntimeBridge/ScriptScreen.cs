// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

/// <summary>
/// Publishes typed values to the current behavior's state, including in headless play.
/// Use a constant state key declared in runtime.ui.json. A successful write does
/// not require a loaded document. Presentation is updated during the next UI layout.
/// </summary>
public readonly struct ScriptScreen
{
    private readonly ScriptStatePort? state;
    internal ScriptScreen(ScriptStatePort state) => this.state = state;

    private static bool ValidKey(string key) =>
        !string.IsNullOrWhiteSpace(key) && !key.Contains('\0');

    /// <summary>Publish literal text, including an empty string to clear a label.</summary>
    public bool Text(string key, string value) =>
        ValidKey(key) && value is not null && !value.Contains('\0') &&
        state?.TrySetString(key, value) == true;

    /// <summary>Keep integer values typed for the UI and other state readers.</summary>
    public bool Number(string key, int value) =>
        ValidKey(key) && state?.TrySetInt32(key, value) == true;

    /// <summary>Publish a finite decimal value.</summary>
    public bool Number(string key, double value) =>
        ValidKey(key) && double.IsFinite(value) && state?.TrySetDouble(key, value) == true;

    /// <summary>Publish a boolean for a bound field.</summary>
    public bool Flag(string key, bool value) =>
        ValidKey(key) && state?.TrySetBool(key, value) == true;

    /// <summary>Publish normalized progress. Reject values outside [0, 1] without changing state.</summary>
    public bool Bar(string key, double value) =>
        value is >= 0 and <= 1 && Number(key, value);
}
