// SPDX-License-Identifier: MPL-2.0
/// @file UiHighLevel.cs
/// @brief com.saga.ui high level: titles, corner lines, values, bars, buttons and a menu, without a UI file.
///
/// Every block asks for something on the game screen; the Kit's Screen object
/// draws it, once a frame, on the UI package's screen that Saga adds to the
/// project the first time a behavior uses one of these blocks. So a game
/// shows its score, a health bar or a start button without writing RmlUi.
///
/// What a block shows is for the screen of the machine it runs on. In a game
/// with several players, a behavior that runs on the server shows nothing on
/// the players' screens; "say on every screen" from the Multiplayer package
/// does that.

using System.Globalization;

namespace SagaEngine.Scripting;

/// <summary>
/// The game screen in plain words, reached from a behavior as <c>Ui</c>. Part
/// of the com.saga.ui package. A button shows a control of the project, such
/// as Jump: clicking it presses that control, so "when Jump is pressed" runs.
/// </summary>
public sealed class ScriptUi
{
    /// <summary>How many bars the screen has room for.</summary>
    public const int Bars = 3;

    /// <summary>How many buttons the screen has room for.</summary>
    public const int Buttons = 4;

    private readonly SagaScript script;
    private long shownRevision = -1;
    private bool warnedFull;

    internal ScriptUi(SagaScript script)
    {
        this.script = script;
    }

    private ScreenBoard Board => script.Session.Board;

    // ── Words ───────────────────────────────────────────────────────────────

    /// <summary>
    /// Shows <paramref name="text"/> large in the middle of the screen for
    /// <paramref name="seconds"/>, then it goes. The same place as the say block.
    /// </summary>
    [SagaBlock("show {text} on screen for {seconds} seconds", Category = "Looks",
        Description = "Shows the words in the middle of the screen for that long, like say.")]
    public void Message(string text, float seconds = 3) => script.Session.Say(text ?? "", seconds);

    /// <summary>Shows <paramref name="text"/> as a big title near the top of the screen, until it is hidden.</summary>
    [SagaBlock("show the title {text}", Category = "Looks",
        Description = "Shows big words near the top of the screen, such as the level's name.")]
    public void ShowTitle(string text) => Board.Set(ref Board.Title, text);

    /// <summary>Shows <paramref name="text"/> in smaller words under the title.</summary>
    [SagaBlock("show the subtitle {text}", Category = "Looks",
        Description = "Shows smaller words under the title.")]
    public void ShowSubtitle(string text) => Board.Set(ref Board.Subtitle, text);

    /// <summary>Takes the title and the subtitle away.</summary>
    [SagaBlock("hide the title", Category = "Looks", Description = "Takes the title and the subtitle away.")]
    public void HideTitle()
    {
        Board.Set(ref Board.Title, "");
        Board.Set(ref Board.Subtitle, "");
    }

    /// <summary>Shows <paramref name="text"/> in the top left corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "top left",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowTopLeft(string text) => Board.SetCorner(0, text);

    /// <summary>Shows <paramref name="text"/> in the top right corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "top right",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowTopRight(string text) => Board.SetCorner(1, text);

    /// <summary>Shows <paramref name="text"/> in the bottom left corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "bottom left",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowBottomLeft(string text) => Board.SetCorner(2, text);

    /// <summary>Shows <paramref name="text"/> in the bottom right corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "bottom right",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowBottomRight(string text) => Board.SetCorner(3, text);

    // ── Values ──────────────────────────────────────────────────────────────

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the top left corner, such as "Coins: 5".</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "top left",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueTopLeft(string name, float value) => Board.SetCorner(0, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the top right corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "top right",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueTopRight(string name, float value) => Board.SetCorner(1, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the bottom left corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "bottom left",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueBottomLeft(string name, float value) => Board.SetCorner(2, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the bottom right corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "bottom right",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueBottomRight(string name, float value) => Board.SetCorner(3, Line(name, value));

    // ── Bars ────────────────────────────────────────────────────────────────

    /// <summary>
    /// Shows a bar named <paramref name="name"/> filled to <paramref name="percent"/>
    /// percent, such as health; the same name changes the same bar. The screen
    /// has room for three.
    /// </summary>
    [SagaBlock("show the bar {name} at {percent} percent", Category = "Looks",
        Description = "Shows a bar, such as health, filled that far. The same name changes the same bar.")]
    public void ShowBar(string name, float percent)
    {
        if (string.IsNullOrWhiteSpace(name) || !float.IsFinite(percent)) return;
        if (!Board.SetBar(name, Math.Clamp(percent, 0f, 100f))) Full("bars", Bars);
    }

    /// <summary>Takes the bar named <paramref name="name"/> away.</summary>
    [SagaBlock("hide the bar {name}", Category = "Looks", Description = "Takes the bar with that name away.")]
    public void HideBar(string name) => Board.RemoveBar(name);

    // ── Buttons and the menu ────────────────────────────────────────────────

    /// <summary>
    /// Shows a button for the control <paramref name="control"/>, such as Jump.
    /// Clicking it presses the control, so "when Jump is pressed" runs. The
    /// screen has room for four; the project's controls need a button by that name.
    /// </summary>
    [SagaBlock("{~} the button {control}", Category = "Looks", Family = "button", Choice = "show",
        Description = "Shows a button for a control, such as Jump. Clicking it presses the control.")]
    public void ShowButton(string control)
    {
        if (string.IsNullOrWhiteSpace(control)) return;
        if (!Board.SetButton(control, true)) Full("buttons", Buttons);
    }

    /// <summary>Hides the button for the control <paramref name="control"/>.</summary>
    [SagaBlock("{~} the button {control}", Category = "Looks", Family = "button", Choice = "hide",
        Description = "Hides the button for that control.")]
    public void HideButton(string control)
    {
        if (!string.IsNullOrWhiteSpace(control)) Board.SetButton(control, false);
    }

    /// <summary>
    /// Dims the game behind a card titled <paramref name="title"/>, such as
    /// "Paused". The buttons shown sit on the card.
    /// </summary>
    [SagaBlock("open the menu {title}", Category = "Looks",
        Description = "Dims the game behind a card with that title. Show buttons on it for the choices.")]
    public void OpenMenu(string title) => Board.SetMenu(true, title ?? "");

    /// <summary>Closes the menu.</summary>
    [SagaBlock("close the menu", Category = "Looks", Description = "Closes the menu.")]
    public void CloseMenu() => Board.SetMenu(false, Board.MenuTitle);

    /// <summary>True while the menu is open.</summary>
    [SagaBlock("if the menu is open", Category = "Looks",
        Description = "Runs the blocks inside while the menu is open.")]
    public bool IsMenuOpen() => Board.MenuOpen;

    /// <summary>Takes everything these blocks showed off the screen: words, bars, buttons and the menu.</summary>
    [SagaBlock("clear the screen", Category = "Looks",
        Description = "Takes the title, the corner lines, the bars, the buttons and the menu away.")]
    public void Clear() => Board.Clear();

    // ── The Screen object ───────────────────────────────────────────────────

    /// <summary>
    /// Writes what the blocks asked for to this object's screen, where the UI
    /// package's screen shows it. The Kit's Screen object calls this once a frame.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void ShowHere()
    {
        var board = Board;
        var revision = board.Revision;
        if (revision == shownRevision) return;
        shownRevision = revision;
        var screen = script.Context.Screen;
        screen.Text(ScreenBoard.ShownKey, "shown");
        lock (board.Sync)
        {
            screen.Text(ScreenBoard.TitleKey, board.Title);
            screen.Text(ScreenBoard.SubtitleKey, board.Subtitle);
            for (var corner = 0; corner < ScreenBoard.CornerKeys.Length; ++corner)
                screen.Text(ScreenBoard.CornerKeys[corner], board.Corners[corner]);
            for (var bar = 0; bar < Bars; ++bar)
                screen.Text(ScreenBoard.BarKeys[bar], bar < board.BarList.Count ? BarText(board.BarList[bar]) : "");
            foreach (var (control, shown) in board.ButtonList)
                screen.Text(ScreenBoard.ButtonKeyPrefix + control, shown ? "shown" : "hidden");
            screen.Text(ScreenBoard.MenuKey, board.MenuOpen ? "shown" : "hidden");
            screen.Text(ScreenBoard.MenuTitleKey, board.MenuTitle);
        }
    }

    private static string Line(string name, float value) =>
        (string.IsNullOrWhiteSpace(name) ? "" : name + ": ") + Number(value);

    private static string Number(float value) =>
        !float.IsFinite(value) ? "" :
        MathF.Abs(value - MathF.Round(value)) < 0.005f
            ? MathF.Round(value).ToString("0", CultureInfo.InvariantCulture)
            : value.ToString("0.##", CultureInfo.InvariantCulture);

    /// <summary>"Health ██████░░░░": ten blocks, as many full as the bar is full.</summary>
    private static string BarText((string Name, float Percent) bar)
    {
        var full = (int)MathF.Round(bar.Percent / 10f);
        return bar.Name + "  " + new string('\u2588', full) + new string('\u2591', 10 - full);
    }

    private void Full(string what, int room)
    {
        if (warnedFull) return;
        warnedFull = true;
        script.Context.Log.Warn($"The screen has room for {room} {what}. Hide one before showing another.");
    }
}

/// <summary>What the UI package's blocks asked the screen to show, shared by the behaviors of one game.</summary>
internal sealed class ScreenBoard
{
    // The screen state the Screen object writes; the editor binds the UI package's screen to these.
    internal const string ShownKey = "saga.ui";
    internal const string TitleKey = "saga.ui.title";
    internal const string SubtitleKey = "saga.ui.subtitle";
    internal static readonly string[] CornerKeys =
        ["saga.ui.top-left", "saga.ui.top-right", "saga.ui.bottom-left", "saga.ui.bottom-right"];
    internal static readonly string[] BarKeys = ["saga.ui.bar-1", "saga.ui.bar-2", "saga.ui.bar-3"];
    internal const string ButtonKeyPrefix = "saga.ui.button.";
    internal const string MenuKey = "saga.ui.menu";
    internal const string MenuTitleKey = "saga.ui.menu.title";

    internal readonly object Sync = new();
    internal string Title = "";
    internal string Subtitle = "";
    internal readonly string[] Corners = ["", "", "", ""];
    internal readonly List<(string Name, float Percent)> BarList = new();
    internal readonly List<(string Control, bool Shown)> ButtonList = new();
    internal string MenuTitle = "";
    internal bool MenuOpen;
    private long revision;

    /// <summary>Counts the changes, so the Screen object writes only after one.</summary>
    internal long Revision => Interlocked.Read(ref revision);

    internal void Set(ref string field, string? text)
    {
        lock (Sync)
        {
            text ??= "";
            if (field == text) return;
            field = text;
            Interlocked.Increment(ref revision);
        }
    }

    internal void SetCorner(int corner, string? text) => Set(ref Corners[corner], text);

    internal bool SetBar(string name, float percent)
    {
        lock (Sync)
        {
            var index = BarList.FindIndex(bar => bar.Name == name);
            if (index < 0)
            {
                if (BarList.Count >= ScriptUi.Bars) return false;
                BarList.Add((name, percent));
            }
            else if (BarList[index].Percent == percent) return true;
            else BarList[index] = (name, percent);
            Interlocked.Increment(ref revision);
            return true;
        }
    }

    internal void RemoveBar(string name)
    {
        lock (Sync)
        {
            if (BarList.RemoveAll(bar => bar.Name == name) > 0) Interlocked.Increment(ref revision);
        }
    }

    internal bool SetButton(string control, bool shown)
    {
        lock (Sync)
        {
            var index = ButtonList.FindIndex(button => button.Control == control);
            if (index < 0)
            {
                if (!shown) return true;
                if (ButtonList.Count(button => button.Shown) >= ScriptUi.Buttons) return false;
                ButtonList.Add((control, true));
            }
            else if (ButtonList[index].Shown == shown) return true;
            else
            {
                if (shown && ButtonList.Count(button => button.Shown) >= ScriptUi.Buttons) return false;
                ButtonList[index] = (control, shown);
            }
            Interlocked.Increment(ref revision);
            return true;
        }
    }

    internal void SetMenu(bool open, string title)
    {
        lock (Sync)
        {
            if (MenuOpen == open && MenuTitle == title) return;
            MenuOpen = open;
            MenuTitle = title;
            Interlocked.Increment(ref revision);
        }
    }

    internal void Clear()
    {
        lock (Sync)
        {
            Title = "";
            Subtitle = "";
            for (var corner = 0; corner < Corners.Length; ++corner) Corners[corner] = "";
            BarList.Clear();
            for (var index = 0; index < ButtonList.Count; ++index) ButtonList[index] = (ButtonList[index].Control, false);
            MenuOpen = false;
            MenuTitle = "";
            Interlocked.Increment(ref revision);
        }
    }
}
