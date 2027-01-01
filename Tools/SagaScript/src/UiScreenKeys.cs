// SPDX-License-Identifier: MPL-2.0
// UiScreenKeys.cs
// The screen state the UI package's Screen object writes (Ui.ShowHere in
// GameScreen.cs), so Play lets it write those keys. It matches ScreenBoard in
// Engine/Managed/SagaScript.RuntimeBridge/UiHighLevel.cs and the screen file
// the editor writes in ValuesPanel.cpp.

namespace SagaScript;

internal static class UiScreenKeys
{
    private static readonly string[] Pieces =
        ["title", "subtitle", "top-left", "top-right", "bottom-left", "bottom-right"];
    private static readonly string[] Colors = ["white", "yellow", "red", "green", "blue", "black"];
    private static readonly string[] Sizes = ["small", "normal", "large"];
    private const int Bars = 3;
    private const int Buttons = 4;

    /// <summary>Each key with the operation that writes it and its type.</summary>
    public static readonly (string Operation, string ValueType, string Key)[] Writes = Build();

    private static (string Operation, string ValueType, string Key)[] Build()
    {
        var writes = new List<(string, string, string)>();
        void Text(string key) => writes.Add(("SetString", "String", key));
        foreach (var key in new[] { "saga.ui", "saga.ui.countdown", "saga.ui.menu", "saga.ui.menu.title",
                     "saga.ui.talk", "saga.ui.talk.name", "saga.ui.talk.text" })
            Text(key);
        foreach (var piece in Pieces)
            foreach (var color in Colors)
                foreach (var size in Sizes)
                    Text("saga.ui." + piece + "." + color + "." + size);
        for (var bar = 1; bar <= Bars; ++bar)
        {
            Text("saga.ui.bar-" + bar);
            Text("saga.ui.bar-" + bar + ".shown");
            Text("saga.ui.bar-" + bar + ".name");
            foreach (var color in Colors) writes.Add(("SetDouble", "Double", "saga.ui.bar-" + bar + "." + color));
        }
        for (var button = 1; button <= Buttons; ++button) Text("saga.ui.button-" + button);
        return writes.ToArray();
    }
}
