// SPDX-License-Identifier: MPL-2.0
/// @file UiHighLevel.cs
/// @brief com.saga.ui high level: titles, corner lines, values, bars, buttons, a menu, a countdown and a talk box.
///
/// Every block asks for something on the game screen; the Kit's Screen object
/// draws it, once a frame, on the UI package's screen that Saga adds to the
/// project the first time a behavior uses one of these blocks. So a game
/// shows its score, a health bar or a start button without writing RmlUi.
///
/// What a block shows is for the screen of the machine it runs on. The blocks
/// that end in "to {player}" let the server show something on one player's
/// screen, and "say on every screen" from the Multiplayer package reaches all.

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
    public const int Bars = ScreenBoard.BarCount;

    /// <summary>How many buttons the screen has room for.</summary>
    public const int Buttons = ScreenBoard.ButtonCount;

    /// <summary>The message every behavior receives when a countdown reaches zero.</summary>
    public const string CountdownOver = "countdown over";

    /// <summary>The message every behavior receives when the last line of a talk is closed.</summary>
    public const string TalkOver = "talk over";

    private readonly SagaScript script;
    private readonly Dictionary<string, string> written = new(StringComparer.Ordinal);
    private readonly Dictionary<string, double> filled = new(StringComparer.Ordinal);
    private bool warnedFull;
    private bool warnedServerOnly;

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
    public void ShowTitle(string text) => Board.SetPiece(ScreenBoard.Title, text);

    /// <summary>Shows <paramref name="text"/> in smaller words under the title.</summary>
    [SagaBlock("show the subtitle {text}", Category = "Looks",
        Description = "Shows smaller words under the title.")]
    public void ShowSubtitle(string text) => Board.SetPiece(ScreenBoard.Subtitle, text);

    /// <summary>Takes the title and the subtitle away.</summary>
    [SagaBlock("hide the title", Category = "Looks", Description = "Takes the title and the subtitle away.")]
    public void HideTitle()
    {
        Board.SetPiece(ScreenBoard.Title, "");
        Board.SetPiece(ScreenBoard.Subtitle, "");
    }

    /// <summary>Shows <paramref name="text"/> in the top left corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "top left",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowTopLeft(string text) => Board.SetPiece(ScreenBoard.TopLeft, text);

    /// <summary>Shows <paramref name="text"/> in the top right corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "top right",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowTopRight(string text) => Board.SetPiece(ScreenBoard.TopRight, text);

    /// <summary>Shows <paramref name="text"/> in the bottom left corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "bottom left",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowBottomLeft(string text) => Board.SetPiece(ScreenBoard.BottomLeft, text);

    /// <summary>Shows <paramref name="text"/> in the bottom right corner; empty text clears it.</summary>
    [SagaBlock("show {text} at the {~}", Category = "Looks", Family = "corner", Choice = "bottom right",
        Description = "Shows a line in a corner of the screen. Empty words clear it.")]
    public void ShowBottomRight(string text) => Board.SetPiece(ScreenBoard.BottomRight, text);

    // ── Values ──────────────────────────────────────────────────────────────

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the top left corner, such as "Coins: 5".</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "top left",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueTopLeft(string name, float value) => Board.SetPiece(ScreenBoard.TopLeft, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the top right corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "top right",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueTopRight(string name, float value) => Board.SetPiece(ScreenBoard.TopRight, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the bottom left corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "bottom left",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueBottomLeft(string name, float value) =>
        Board.SetPiece(ScreenBoard.BottomLeft, Line(name, value));

    /// <summary>Shows "<paramref name="name"/>: <paramref name="value"/>" in the bottom right corner.</summary>
    [SagaBlock("show {name} {value} at the {~}", Category = "Looks", Family = "value", Choice = "bottom right",
        Description = "Shows a name and a number in a corner, such as Coins: 5.")]
    public void ShowValueBottomRight(string name, float value) =>
        Board.SetPiece(ScreenBoard.BottomRight, Line(name, value));

    // ── Colors and sizes ────────────────────────────────────────────────────

    /// <summary>
    /// Colors the title: the closest of white, yellow, red, green, blue and
    /// black to <paramref name="color"/>.
    /// </summary>
    [SagaBlock("set the {~} color to {color}", Category = "Looks", Family = "color", Choice = "title",
        Description = "Colors the words: white, yellow, red, green, blue or black, whichever is closest.")]
    public void SetTitleColor(Color color) => Board.SetColor(ScreenBoard.Title, ScreenBoard.Closest(color));

    /// <summary>Colors the subtitle, like <see cref="SetTitleColor"/>.</summary>
    [SagaBlock("set the {~} color to {color}", Category = "Looks", Family = "color", Choice = "subtitle",
        Description = "Colors the words: white, yellow, red, green, blue or black, whichever is closest.")]
    public void SetSubtitleColor(Color color) => Board.SetColor(ScreenBoard.Subtitle, ScreenBoard.Closest(color));

    /// <summary>Colors the lines in all four corners, like <see cref="SetTitleColor"/>.</summary>
    [SagaBlock("set the {~} color to {color}", Category = "Looks", Family = "color", Choice = "corner lines",
        Description = "Colors the words: white, yellow, red, green, blue or black, whichever is closest.")]
    public void SetCornerColor(Color color)
    {
        var closest = ScreenBoard.Closest(color);
        for (var piece = ScreenBoard.TopLeft; piece <= ScreenBoard.BottomRight; ++piece) Board.SetColor(piece, closest);
    }

    /// <summary>Colors the fill of every bar, like <see cref="SetTitleColor"/>.</summary>
    [SagaBlock("set the {~} color to {color}", Category = "Looks", Family = "color", Choice = "bars",
        Description = "Colors the fill: white, yellow, red, green, blue or black, whichever is closest.")]
    public void SetBarColor(Color color) => Board.SetBarColor(ScreenBoard.Closest(color));

    /// <summary>
    /// Sizes the title in percent of its usual size: up to 85 is small, from
    /// 115 large, and normal between.
    /// </summary>
    [SagaBlock("set the {~} size to {percent} percent", Category = "Looks", Family = "size", Choice = "title",
        Description = "100 is the usual size; under 85 is small and over 115 large.")]
    public void SetTitleSize(float percent) => Board.SetSize(ScreenBoard.Title, ScreenBoard.SizeOf(percent));

    /// <summary>Sizes the subtitle, like <see cref="SetTitleSize"/>.</summary>
    [SagaBlock("set the {~} size to {percent} percent", Category = "Looks", Family = "size", Choice = "subtitle",
        Description = "100 is the usual size; under 85 is small and over 115 large.")]
    public void SetSubtitleSize(float percent) => Board.SetSize(ScreenBoard.Subtitle, ScreenBoard.SizeOf(percent));

    /// <summary>Sizes the lines in all four corners, like <see cref="SetTitleSize"/>.</summary>
    [SagaBlock("set the {~} size to {percent} percent", Category = "Looks", Family = "size", Choice = "corner lines",
        Description = "100 is the usual size; under 85 is small and over 115 large.")]
    public void SetCornerSize(float percent)
    {
        var size = ScreenBoard.SizeOf(percent);
        for (var piece = ScreenBoard.TopLeft; piece <= ScreenBoard.BottomRight; ++piece) Board.SetSize(piece, size);
    }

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

    // ── Countdown ───────────────────────────────────────────────────────────

    /// <summary>
    /// Counts down from <paramref name="seconds"/> at the top of the screen, as
    /// minutes and seconds. At zero every behavior receives "countdown over".
    /// </summary>
    [SagaBlock("start a countdown from {seconds} seconds", Category = "Looks",
        Description = "Counts down at the top of the screen. At zero, \"when I receive countdown over\" runs.")]
    public void StartCountdown(float seconds)
    {
        if (!float.IsFinite(seconds) || !(seconds > 0f)) return;
        Board.StartCountdown(Environment.TickCount64 + (long)(Math.Min(seconds, 86400f) * 1000f));
    }

    /// <summary>Stops the countdown and takes it off the screen, without "countdown over".</summary>
    [SagaBlock("stop the countdown", Category = "Looks",
        Description = "Stops the countdown and takes it off the screen.")]
    public void StopCountdown() => Board.StopCountdown();

    /// <summary>True while a countdown runs.</summary>
    [SagaBlock("if the countdown is running", Category = "Looks",
        Description = "Runs the blocks inside while a countdown runs.")]
    public bool IsCountingDown() => Board.CountdownLeft(Environment.TickCount64) > 0;

    /// <summary>True while a countdown runs with fewer than <paramref name="seconds"/> seconds left.</summary>
    [SagaBlock("if the countdown has less than {seconds} seconds left", Category = "Looks",
        Description = "Runs the blocks inside near the end of a countdown, such as to hurry the player.")]
    public bool CountdownUnder(float seconds)
    {
        var left = Board.CountdownLeft(Environment.TickCount64);
        return left > 0 && left < seconds * 1000f;
    }

    // ── Talk box ────────────────────────────────────────────────────────────

    /// <summary>
    /// Adds a line to the talk box at the bottom of the screen:
    /// <paramref name="name"/> says <paramref name="text"/>. Lines show one at a
    /// time, in order; "go to the next line" shows the next.
    /// </summary>
    [SagaBlock("{name} says {text}", Category = "Looks",
        Description = "Adds a line to the talk box. Lines show one at a time; go to the next line shows the next.")]
    public void Talk(string name, string text) => Board.AddLine(name ?? "", text ?? "");

    /// <summary>
    /// Shows the next line of the talk box. After the last one the box closes
    /// and every behavior receives "talk over".
    /// </summary>
    [SagaBlock("go to the next line", Category = "Looks",
        Description = "Shows the next line of the talk. After the last one, \"when I receive talk over\" runs.")]
    public void NextLine()
    {
        if (Board.NextLine()) script.Session.Messages.Send(TalkOver);
    }

    /// <summary>Closes the talk box and forgets its lines, without "talk over".</summary>
    [SagaBlock("end the talk", Category = "Looks", Description = "Closes the talk box and forgets its lines.")]
    public void EndTalk() => Board.EndTalk();

    /// <summary>True while the talk box shows a line.</summary>
    [SagaBlock("if someone is talking", Category = "Looks",
        Description = "Runs the blocks inside while the talk box shows a line.")]
    public bool IsTalking() => Board.Talking;

    // ── One player's screen ─────────────────────────────────────────────────

    /// <summary>
    /// Shows <paramref name="text"/> in the middle of <paramref name="player"/>'s
    /// screen for <paramref name="seconds"/>. On the server it reaches that
    /// player's machine; offline it shows here.
    /// </summary>
    [SagaBlock("show {text} to {player} for {seconds} seconds", Category = "Looks",
        Description = "Shows the words on that player's screen only. Only the server can do this.")]
    public void MessageTo(string text, Player player, float seconds = 3)
    {
        if (Here(player)) Message(text, seconds);
        else if (ServerOnly("MessageTo")) NetHub.Instance.SendUi(player.Id, ScreenBoard.UiMessage, text ?? "", "", seconds);
    }

    /// <summary>Shows the title <paramref name="text"/> on <paramref name="player"/>'s screen only.</summary>
    [SagaBlock("show the title {text} to {player}", Category = "Looks",
        Description = "Shows the title on that player's screen only. Only the server can do this.")]
    public void ShowTitleTo(string text, Player player)
    {
        if (Here(player)) ShowTitle(text);
        else if (ServerOnly("ShowTitleTo")) NetHub.Instance.SendUi(player.Id, ScreenBoard.UiTitle, text ?? "", "", 0);
    }

    /// <summary>Shows the bar <paramref name="name"/> on <paramref name="player"/>'s screen only.</summary>
    [SagaBlock("show the bar {name} at {percent} percent to {player}", Category = "Looks",
        Description = "Shows the bar on that player's screen only, such as their own health. Only the server can do this.")]
    public void ShowBarTo(string name, float percent, Player player)
    {
        if (Here(player)) ShowBar(name, percent);
        else if (ServerOnly("ShowBarTo")) NetHub.Instance.SendUi(player.Id, ScreenBoard.UiBar, "", name ?? "", percent);
    }

    /// <summary>Clears <paramref name="player"/>'s screen of what these blocks showed.</summary>
    [SagaBlock("clear the screen of {player}", Category = "Looks",
        Description = "Takes everything these blocks showed off that player's screen. Only the server can do this.")]
    public void ClearFor(Player player)
    {
        if (Here(player)) Clear();
        else if (ServerOnly("ClearFor")) NetHub.Instance.SendUi(player.Id, ScreenBoard.UiClear, "", "", 0);
    }

    /// <summary>Takes everything these blocks showed off the screen: words, bars, buttons, the menu and the talk.</summary>
    [SagaBlock("clear the screen", Category = "Looks",
        Description = "Takes the title, the corner lines, the bars, the buttons, the menu, the countdown and the talk away.")]
    public void Clear() => Board.Clear();

    private string[]? screenButtons;
    internal void RefreshPausedScreen()
    {
        if (screenButtons is { } buttons) ShowHere(buttons);
    }

    // ── The Screen object ───────────────────────────────────────────────────

    /// <summary>
    /// Writes what the blocks asked for to this object's screen, where the UI
    /// package's screen shows it. The Kit's Screen object calls this once a
    /// frame; Saga writes the controls of the screen's buttons in, in the order
    /// of their places on the screen.
    /// </summary>
    [SagaBlock(Hidden = true)]
    public void ShowHere(params string[] buttons)
    {
        screenButtons = buttons;
        var board = Board;
        var now = Environment.TickCount64;
        if (board.FinishCountdown(now)) script.Session.Messages.Send(CountdownOver);
        var screen = script.Context.Screen;
        Text(screen, ScreenBoard.ShownKey, "shown");
        lock (board.Sync)
        {
            for (var piece = 0; piece < ScreenBoard.StyledPieces.Length; ++piece)
                for (var color = 0; color < ScreenBoard.Colors.Length; ++color)
                    for (var size = 0; size < ScreenBoard.Sizes.Length; ++size)
                        Text(screen, ScreenBoard.PieceKey(piece, color, size),
                            board.PieceColors[piece] == color && board.PieceSizes[piece] == size ? board.Pieces[piece] : "");
            for (var bar = 0; bar < Bars; ++bar)
            {
                var shown = bar < board.BarList.Count;
                var (name, percent) = shown ? board.BarList[bar] : ("", 0f);
                Text(screen, ScreenBoard.TextBarKey(bar), shown ? TextBar(name, percent) : "");
                Text(screen, ScreenBoard.BarShownKey(bar), shown ? "shown" : "hidden");
                Text(screen, ScreenBoard.BarNameKey(bar), name);
                for (var color = 0; color < ScreenBoard.Colors.Length; ++color)
                    Fill(screen, ScreenBoard.BarFillKey(bar, color), shown && board.BarColor == color ? percent / 100.0 : 0.0);
            }
            for (var slot = 0; slot < Buttons; ++slot)
            {
                var control = slot < buttons.Length ? buttons[slot] : "";
                Text(screen, ScreenBoard.ButtonKey(slot), control.Length > 0 && board.ButtonShown(control) ? "shown" : "hidden");
            }
            Text(screen, ScreenBoard.MenuKey, board.MenuOpen ? "shown" : "hidden");
            Text(screen, ScreenBoard.MenuTitleKey, board.MenuTitle);
            var line = board.CurrentLine;
            Text(screen, ScreenBoard.TalkKey, line is null ? "hidden" : "shown");
            Text(screen, ScreenBoard.TalkNameKey, line?.Name ?? "");
            Text(screen, ScreenBoard.TalkTextKey, line?.Text ?? "");
        }
        Text(screen, ScreenBoard.CountdownKey, Clock(board.CountdownLeft(now)));
    }

    /// <summary>Writes a text only when it changed, so an unchanged screen costs no engine call.</summary>
    private void Text(ScriptScreen screen, string key, string value)
    {
        if (written.TryGetValue(key, out var last) && last == value) return;
        if (screen.Text(key, value)) written[key] = value;
    }

    private void Fill(ScriptScreen screen, string key, double value)
    {
        if (filled.TryGetValue(key, out var last) && last == value) return;
        if (screen.Bar(key, value)) filled[key] = value;
    }

    private bool Here(Player? player) =>
        player is null || player.IsLocal || NetHub.Instance.Role == NetRole.Offline;

    private static string Line(string name, float value) =>
        (string.IsNullOrWhiteSpace(name) ? "" : name + ": ") + Number(value);

    private static string Number(float value) =>
        !float.IsFinite(value) ? "" :
        MathF.Abs(value - MathF.Round(value)) < 0.005f
            ? MathF.Round(value).ToString("0", CultureInfo.InvariantCulture)
            : value.ToString("0.##", CultureInfo.InvariantCulture);

    /// <summary>"Health ██████░░░░": ten blocks, as many full as the bar is full.</summary>
    private static string TextBar(string name, float percent)
    {
        var full = Math.Clamp((int)MathF.Round(percent / 10f), 0, 10);
        return name + "  " + new string('\u2588', full) + new string('\u2591', 10 - full);
    }

    /// <summary>"1:05" for the milliseconds left, or empty when no countdown runs.</summary>
    private static string Clock(long left)
    {
        if (left <= 0) return "";
        var seconds = (left + 999) / 1000;
        return (seconds / 60).ToString(CultureInfo.InvariantCulture) + ":" +
            (seconds % 60).ToString("00", CultureInfo.InvariantCulture);
    }

    private void Full(string what, int room)
    {
        if (warnedFull) return;
        warnedFull = true;
        script.Context.Log.Warn($"The screen has room for {room} {what}. Hide one before showing another.");
    }

    private bool ServerOnly(string command)
    {
        if (NetHub.Instance.Role == NetRole.Server) return true;
        if (!warnedServerOnly)
        {
            warnedServerOnly = true;
            script.Context.Log.Warn($"Ui.{command} shows on another player's screen only from the server.");
        }
        return false;
    }
}

/// <summary>What the UI package's blocks asked the screen to show, shared by the behaviors of one game.</summary>
internal sealed class ScreenBoard
{
    internal const int BarCount = 3;
    internal const int ButtonCount = 4;

    /// <summary>The pieces with a color and a size, in the order of their keys.</summary>
    internal static readonly string[] StyledPieces =
        ["title", "subtitle", "top-left", "top-right", "bottom-left", "bottom-right"];
    internal const int Title = 0, Subtitle = 1, TopLeft = 2, TopRight = 3, BottomLeft = 4, BottomRight = 5;

    /// <summary>The colors the screen has, with what each looks like, for the closest match.</summary>
    internal static readonly (string Name, float R, float G, float B)[] Colors =
    [
        ("white", 1f, 1f, 1f), ("yellow", 1f, 0.82f, 0.25f), ("red", 1f, 0.3f, 0.3f),
        ("green", 0.3f, 0.86f, 0.42f), ("blue", 0.36f, 0.58f, 1f), ("black", 0.07f, 0.07f, 0.07f),
    ];
    internal const int White = 0, Green = 3;

    internal static readonly string[] Sizes = ["small", "normal", "large"];
    internal const int Normal = 1;

    // The screen state the Screen object writes; the editor binds the UI package's screen to these.
    internal const string ShownKey = "saga.ui";
    internal const string CountdownKey = "saga.ui.countdown";
    internal const string MenuKey = "saga.ui.menu";
    internal const string MenuTitleKey = "saga.ui.menu.title";
    internal const string TalkKey = "saga.ui.talk";
    internal const string TalkNameKey = "saga.ui.talk.name";
    internal const string TalkTextKey = "saga.ui.talk.text";
    internal static string PieceKey(int piece, int color, int size) =>
        "saga.ui." + StyledPieces[piece] + "." + Colors[color].Name + "." + Sizes[size];
    internal static string TextBarKey(int bar) => "saga.ui.bar-" + (bar + 1);
    internal static string BarShownKey(int bar) => "saga.ui.bar-" + (bar + 1) + ".shown";
    internal static string BarNameKey(int bar) => "saga.ui.bar-" + (bar + 1) + ".name";
    internal static string BarFillKey(int bar, int color) => "saga.ui.bar-" + (bar + 1) + "." + Colors[color].Name;
    internal static string ButtonKey(int slot) => "saga.ui.button-" + (slot + 1);

    // What the server sends to one player's screen.
    internal const byte UiMessage = 0, UiTitle = 1, UiBar = 2, UiClear = 3;

    internal readonly object Sync = new();
    internal readonly string[] Pieces = ["", "", "", "", "", ""];
    internal readonly int[] PieceColors = [White, White, White, White, White, White];
    internal readonly int[] PieceSizes = [Normal, Normal, Normal, Normal, Normal, Normal];
    internal readonly List<(string Name, float Percent)> BarList = new();
    internal int BarColor = Green;
    private readonly List<(string Control, bool Shown)> buttonList = new();
    internal string MenuTitle = "";
    internal bool MenuOpen;
    private readonly Queue<TalkLine> lines = new();
    private long countdownEnd;

    internal sealed record TalkLine(string Name, string Text);

    /// <summary>The closest of the screen's colors to <paramref name="color"/>.</summary>
    internal static int Closest(Color color)
    {
        var best = 0;
        var distance = float.MaxValue;
        for (var index = 0; index < Colors.Length; ++index)
        {
            var (_, r, g, b) = Colors[index];
            var d = (r - color.R) * (r - color.R) + (g - color.G) * (g - color.G) + (b - color.B) * (b - color.B);
            if (d < distance)
            {
                distance = d;
                best = index;
            }
        }
        return best;
    }

    /// <summary>Small up to 85 percent, large from 115, normal between.</summary>
    internal static int SizeOf(float percent) =>
        !float.IsFinite(percent) ? Normal : percent <= 85f ? 0 : percent >= 115f ? 2 : Normal;

    internal void SetPiece(int piece, string? text)
    {
        lock (Sync) Pieces[piece] = text ?? "";
    }

    internal void SetColor(int piece, int color)
    {
        lock (Sync) PieceColors[piece] = color;
    }

    internal void SetSize(int piece, int size)
    {
        lock (Sync) PieceSizes[piece] = size;
    }

    internal void SetBarColor(int color)
    {
        lock (Sync) BarColor = color;
    }

    internal bool SetBar(string name, float percent)
    {
        lock (Sync)
        {
            var index = BarList.FindIndex(bar => bar.Name == name);
            if (index >= 0) BarList[index] = (name, percent);
            else if (BarList.Count >= BarCount) return false;
            else BarList.Add((name, percent));
            return true;
        }
    }

    internal void RemoveBar(string name)
    {
        lock (Sync) BarList.RemoveAll(bar => bar.Name == name);
    }

    internal bool SetButton(string control, bool shown)
    {
        lock (Sync)
        {
            var index = buttonList.FindIndex(button => button.Control == control);
            var count = buttonList.Count(button => button.Shown);
            if (index < 0)
            {
                if (!shown) return true;
                if (count >= ButtonCount) return false;
                buttonList.Add((control, true));
                return true;
            }
            if (shown && !buttonList[index].Shown && count >= ButtonCount) return false;
            buttonList[index] = (control, shown);
            return true;
        }
    }

    /// <summary>Called under <see cref="Sync"/>.</summary>
    internal bool ButtonShown(string control) => buttonList.Any(button => button.Control == control && button.Shown);

    internal void SetMenu(bool open, string title)
    {
        lock (Sync)
        {
            MenuOpen = open;
            MenuTitle = title;
        }
    }

    internal void StartCountdown(long end) => Interlocked.Exchange(ref countdownEnd, end);

    internal void StopCountdown() => Interlocked.Exchange(ref countdownEnd, 0);

    /// <summary>Milliseconds the countdown has left, or 0 when none runs.</summary>
    internal long CountdownLeft(long now)
    {
        var end = Interlocked.Read(ref countdownEnd);
        return end == 0 ? 0 : Math.Max(end - now, 0);
    }

    /// <summary>True once, on the first look after the countdown reached zero.</summary>
    internal bool FinishCountdown(long now)
    {
        var end = Interlocked.Read(ref countdownEnd);
        return end != 0 && now >= end && Interlocked.CompareExchange(ref countdownEnd, 0, end) == end;
    }

    internal void AddLine(string name, string text)
    {
        lock (Sync) lines.Enqueue(new TalkLine(name, text));
    }

    /// <summary>Called under <see cref="Sync"/>.</summary>
    internal TalkLine? CurrentLine => lines.Count > 0 ? lines.Peek() : null;

    internal bool Talking
    {
        get
        {
            lock (Sync) return lines.Count > 0;
        }
    }

    /// <summary>Moves to the next line. True when that closed the last one.</summary>
    internal bool NextLine()
    {
        lock (Sync)
        {
            if (lines.Count == 0) return false;
            lines.Dequeue();
            return lines.Count == 0;
        }
    }

    internal void EndTalk()
    {
        lock (Sync) lines.Clear();
    }

    internal void Clear()
    {
        lock (Sync)
        {
            for (var piece = 0; piece < Pieces.Length; ++piece) Pieces[piece] = "";
            BarList.Clear();
            for (var index = 0; index < buttonList.Count; ++index) buttonList[index] = (buttonList[index].Control, false);
            MenuOpen = false;
            MenuTitle = "";
            lines.Clear();
        }
        StopCountdown();
    }
}
