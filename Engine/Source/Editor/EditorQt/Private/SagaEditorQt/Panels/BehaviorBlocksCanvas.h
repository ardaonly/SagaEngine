// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/VisualBlocks/BlockNames.h"

#include <QPixmap>
#include <QPoint>
#include <QPointF>
#include <QWidget>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class QComboBox;
class QFrame;
class QHBoxLayout;
class QLayout;
class QLabel;
class QLineEdit;
class QMimeData;
class QPlainTextEdit;
class QScrollArea;
class QSplitter;
class QToolButton;
class QVBoxLayout;

namespace SagaEditor
{

/// Three looks for the same blocks, each with its own fixed colors.
/// Swiss label: white blocks, thin lines, square corners and a small
/// category square. Code line (dark): each block reads like its line of C#.
/// Soft puzzle: rounded blocks filled with a light category color.
enum class BlockTheme : std::uint8_t { SwissLabel, CodeLine, SoftPuzzle };

/// Where the C# the blocks are is shown: not at all (blocks only), under the
/// blocks, or beside them so each block and its code read side by side.
enum class BlockCodePlacement : std::uint8_t { Hidden, Below, Beside };

/// How far down the palette goes. High: everyday blocks first, the blocks
/// that show the exact engine call wait under "More control". Mixed: both,
/// in category order. Low: the exact engine calls first in each category.
enum class BlockDepth : std::uint8_t { High, Mixed, Low };

/// Where a box that names a scene, a sound, an object or an animation gets
/// its list, and what shows a name before it is picked. A part left empty
/// has no preview; without `names` such a box is typed in only.
struct BlockNameSource
{
    std::function<std::vector<BlockName>(BlockNameKind)> names;
    /// The bank file that holds a sound.
    std::function<std::optional<std::filesystem::path>(const std::string& sound)> soundBank;
    /// Marks an object in the scene; an empty id takes the mark away.
    std::function<void(const std::string& objectId)> pointAt;
    /// One of an animation's pictures, no larger than `size` pixels.
    std::function<QPixmap(const std::string& frame, int size)> picture;
};

/// The block canvas of one C# document: category chips, a palette, each
/// behavior's variables and events with their blocks, and the C# the blocks
/// are. It never edits C# itself: every change is handed to the operation
/// handler as a block operation.
class BehaviorBlocksCanvas final : public QWidget
{
public:
    /// Returns empty when the edit was applied, otherwise why it was refused.
    using OperationHandler = std::function<std::string(const BehaviorBlockOperation&)>;

    explicit BehaviorBlocksCanvas(QWidget* parent = nullptr);

    void Present(BehaviorBlocksProjection projection);
    /// The C# file the blocks come from, shown under the blocks.
    void SetSource(const QString& fileName, const QString& text);
    void SetStatus(const QString& status);
    void SetOperationHandler(OperationHandler handler);
    /// Called with the 1-based C# line of a block the creator asks to see.
    void SetLineActivated(std::function<void(std::uint32_t)> callback);
    /// Called when the creator picks another look.
    void SetThemeChanged(std::function<void(BlockTheme)> callback);
    void SetTheme(BlockTheme theme);
    /// Swiss label on a light editor theme, code line on a dark one.
    void FollowEditorTheme();
    [[nodiscard]] BlockTheme Theme() const noexcept { return theme_; }
    void SetCodePlacement(BlockCodePlacement placement);
    [[nodiscard]] BlockCodePlacement CodePlacement() const noexcept { return codePlacement_; }
    void SetDepth(BlockDepth depth);
    [[nodiscard]] BlockDepth Depth() const noexcept { return depth_; }
    /// Low depth draws each block as its C#; every other depth as its
    /// sentence. The look (theme) only gives them their colors and shapes.
    [[nodiscard]] bool ShowsCode() const noexcept { return depth_ == BlockDepth::Low; }
    /// Shows only one palette category; empty shows them all.
    void SetPaletteCategory(const std::string& category);
    /// Selects a block; palette blocks are then added after it (or inside it).
    void Select(const std::string& blockId);
    /// Selects the block, variable or event that holds a C# line (1-based).
    void SelectAtLine(int line);
    [[nodiscard]] const std::string& Selected() const noexcept { return selected_; }
    /// Where the chosen block is in its C#, as "Door.cs / OnUpdate / Line 7".
    /// Empty when nothing is chosen.
    [[nodiscard]] QString ChosenPlace() const;
    /// Where in the C# the value being typed in a block's box is: its first
    /// character and its length. Nothing when its place can not be told for
    /// sure, such as a value written twice where the block has it once.
    [[nodiscard]] std::optional<std::pair<int, int>> ChosenValueSpan() const;
    /// Runs one operation the way a gesture on the canvas would.
    bool Apply(const BehaviorBlockOperation& operation);
    /// Adds a palette block after the selected block, at the end of the
    /// first event, or at the end of `parentId`.
    bool AddFromPalette(const std::string& templateId, const std::string& parentId = {});

    /// Asks for a new name, then renames a field or a let block's variable everywhere it is used.
    void RenameBlock(const std::string& blockId, const std::string& current);
    /// Asks for a name, then moves a block into a new function and leaves a call in its place.
    void ExtractBlock(const std::string& blockId);
    /// Puts a block's C# (its note included) on the clipboard.
    void CopyBlock(const std::string& blockId);
    /// Pastes the clipboard's C# as blocks: at `index` of `parentId`, or
    /// where a palette block would go when no parent is given.
    bool PasteClipboard(const std::string& parentId = {}, std::optional<int> index = {});
    /// Asks for a block's note (the // lines above it in C#); an empty note removes it.
    void EditNote(const std::string& blockId, const std::string& current);
    /// Shows only palette blocks whose words, description or C# contain `text`.
    void SetPaletteFilter(const QString& text);
    /// The side list: the search over the categories, listed beside the
    /// blocks one category at a time, and a + on each block.
    /// Off, the categories are chips over the canvas.
    void SetPaletteSideList(bool sideList);
    [[nodiscard]] bool PaletteSideList() const noexcept { return sideList_; }
    /// With the C# beside the blocks, the palette waits behind "Add a block"
    /// so the blocks and their code share the width; this opens or closes it.
    void SetPaletteShown(bool shown);
    /// Beside its C#: the method the blocks show, as "OnUpdate", and the
    /// method of the chosen block. Empty when there is none.
    [[nodiscard]] QString ShownEvent() const;
    /// Brings a method's blocks into view and chooses its hat block.
    void ShowEvent(const std::string& eventId);
    [[nodiscard]] bool PaletteShown() const noexcept { return paletteShown_; }
    /// Shows "Add package" under the side list's blocks; empty hides it.
    void SetOpenPackages(std::function<void()> open);
    /// "+ New script": gives the object another script, a C# file of its
    /// own. Returns why it could not, or empty. No handler, no button.
    void SetNewScriptHandler(std::function<std::string()> handler);
    /// The scripts of the selected object, shown above the blocks: picking
    /// one opens it. The open one is marked; with none, nothing is shown.
    /// With `remove`, each has a bin that takes it off the object; it
    /// returns why it could not, or empty.
    void SetObjectScripts(std::vector<std::string> names, int current,
        std::function<void(std::size_t)> open, std::function<std::string(std::size_t)> remove = {});
    /// "Make a variable" for every player: makes a game number, which every
    /// behavior and every player shares. Returns why it could not, or empty.
    /// Without a handler it is made in the open behavior.
    void SetGameNumberMaker(std::function<std::string(const std::string& name)> make);
    /// Game numbers the game already has, such as those its Game object
    /// starts; each behavior's list shows them beside the ones it uses.
    void SetGameNumbers(std::vector<std::string> names);
    /// The eye beside a number variable shows it on the values panel while
    /// playing, or takes it off. Gets the behavior type, the name, whether
    /// it is a game number and whether to show it; returns why it could
    /// not, or empty. No handler, no eyes.
    struct Watch
    {
        std::string type;
        std::string name;
        bool gameNumber = false;
        bool show = true;
        bool whole = false; ///< An int: written to the screen as a whole number.
    };
    void SetWatcher(std::function<std::string(const Watch&)> watch);
    /// The values the panel shows: "Door/speed" for a variable of Door,
    /// "@game/score" for a game number. Their eyes are open.
    void SetWatched(std::vector<std::string> keys);
    /// An event's stack let go outside the canvas, such as on an object in
    /// Objects: gets where on the screen, the event's method (OnUpdate) and
    /// its blocks' C#, and copies them there. Returns what to tell the
    /// creator; empty when nothing took the stack. The stack stays put.
    void SetStackLetGoOutside(
        std::function<std::string(QPoint global, const std::string& event, const std::string& code)> copy);

    /// Where boxes that name something get their lists. Set it before Present.
    void SetNameSource(BlockNameSource source);
    /// Looks again whether the names in the boxes are in the project, as
    /// after an object or a scene was renamed. Only blocks whose answer
    /// changed are drawn again.
    void RefreshNames();

    /// Where the creator dragged each event's stack of blocks on the canvas,
    /// by event id. Events without a place stay in the column on the left.
    /// The next Present shows them; call it before Present when a file opens.
    void SetStackPositions(std::map<std::string, QPoint> positions);
    [[nodiscard]] const std::map<std::string, QPoint>& StackPositions() const noexcept { return positions_; }
    /// Called after the creator drags a stack to a new place or tidies the canvas.
    void SetStackPositionsChanged(std::function<void(const std::map<std::string, QPoint>&)> callback);
    /// Puts every stack back in the column on the left.
    void TidyUp();

    /// How large the blocks on the canvas are drawn, from 0.5 to 1.5; 1 is
    /// their own size. The - and + under the canvas, and Ctrl with the
    /// wheel, change it a tenth at a time. Dragging the empty canvas moves
    /// the view, and Shift with the wheel scrolls it sideways.
    void SetZoom(double zoom);
    [[nodiscard]] double Zoom() const noexcept { return zoom_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void Rebuild();
    /// Zooms so the canvas point at `at` (in the view) stays where it is.
    void ZoomAt(double zoom, QPoint at);
    void PlaceZoomBar();
    void ApplyChrome();
    void BuildChips();
    void BuildPalette();
    void BuildVariables(const BehaviorBlocksType& type, QLayout* layout);
    QWidget* BuildEvent(const BehaviorBlockEvent& event);
    QWidget* BuildBlock(const BehaviorBlock& block);
    /// A stack of blocks with no event: a quiet line that moves it, and its blocks.
    QWidget* BuildLoose(const BehaviorBlocksType& type, const BehaviorBlockEvent& stack);
    /// Puts a loose stack's blocks at the end of an event, where they run.
    bool AttachLoose(const std::string& stackId, const std::string& eventId);
    /// A block let go on the empty canvas: a new loose stack where it was let go.
    void DropLoose(const QMimeData& mime, QPoint at);
    QWidget* BuildBody(const BehaviorBlock& block, const BehaviorBlockBody& body, QWidget* parent);
    /// The word a block of a family is picked by, with the others in a list.
    QWidget* BuildChoice(const std::string& ownerId, const QString& text, int category, bool hat, bool editable,
        QWidget* parent, int mark = 0);
    QWidget* BuildSlot(const std::string& ownerId, const BehaviorBlockSlot& slot, int index, int category,
        QWidget* parent);
    /// The boxes whose name the project does not have, by NameKey.
    [[nodiscard]] std::map<std::string, BlockNameProblem> NameProblems() const;
    [[nodiscard]] static std::string NameKey(const std::string& ownerId, int slot, int part = -1);
    /// What follows the box of a name: its list, and when the name is wrong
    /// the one that was most likely meant.
    QWidget* BuildNameTools(BlockNameKind kind, const std::string& key, QLineEdit* line, const QString& colorStyle,
        QWidget* parent);
    /// A small picture before a block's words, such as a flag; none in C#.
    void AddIcon(QLayout* row, QWidget* owner, const char* path, const QColor& color);
    void AddTokens(QLayout* row, QWidget* owner, const std::vector<BehaviorBlockToken>& tokens,
        const std::string& ownerId, const std::vector<BehaviorBlockSlot>& inputs, int category, bool hat,
        bool editable);
    void ShowSelection();
    /// Marks the C# lines of the chosen block, and lightly those of the block under the pointer.
    void ShowCodeLines();
    /// The first and last C# line (1-based) of a block, event or variable; {0, 0} if none.
    [[nodiscard]] std::pair<std::uint32_t, std::uint32_t> LinesOf(const std::string& id) const;
    void Hover(QWidget* frame, bool entered);
    /// Where a new block goes: after the selected block, inside a selected
    /// container or event, or at the end of the first event.
    [[nodiscard]] std::pair<std::string, std::optional<int>> InsertionPoint() const;
    void DropAt(const std::string& parentId, int index, const QByteArray& templateId, const QByteArray& blockId);

    BehaviorBlocksProjection projection_;
    OperationHandler handler_;
    std::function<void(std::uint32_t)> lineActivated_;
    std::function<void(BlockTheme)> themeChanged_;
    BlockTheme theme_ = BlockTheme::SwissLabel;
    BlockCodePlacement codePlacement_ = BlockCodePlacement::Below;
    BlockDepth depth_ = BlockDepth::Mixed;
    bool moreControlOpen_ = false;
    bool sideList_ = false;
    bool paletteShown_ = true;
    QToolButton* paletteToggle_ = nullptr;
    QComboBox* eventPicker_ = nullptr; ///< Beside its C#: which method the blocks show first.
    QLabel* sourceLinked_ = nullptr;   ///< Beside its C#: the blocks are the file's own code.
    void FillEventPicker();
    void FollowEventPicker();
    std::function<void()> openPackages_;
    std::function<std::string()> newScript_;
    std::vector<std::string> objectScripts_;
    int currentObjectScript_ = -1;
    std::function<void(std::size_t)> openObjectScript_;
    std::function<std::string(std::size_t)> removeObjectScript_;
    std::function<std::string(const std::string&)> makeGameNumber_;
    std::vector<std::string> gameNumbers_;
    BlockNameSource nameSource_;
    std::map<std::string, BlockNameProblem> nameProblems_;
    std::function<std::string(const Watch&)> watch_;
    std::vector<std::string> watched_;
    QToolButton* WatchButton(QWidget* parent, const std::string& type, const std::string& name, bool gameNumber,
                             bool whole = false);
    std::function<std::string(QPoint, const std::string&, const std::string&)> stackLetGoOutside_;
    void BuildObjectScripts();
    QWidget* paletteColumn_ = nullptr;
    QWidget* categoryList_ = nullptr;
    /// Scrolls the side list when the blocks sit in a short drawer.
    QScrollArea* categoryScroll_ = nullptr;
    QVBoxLayout* categoryListLayout_ = nullptr;
    QToolButton* addPackage_ = nullptr;
    QWidget* chipsRule_ = nullptr;
    std::string codeSlotOwner_; ///< The block whose value box was last typed in.
    int codeSlotIndex_ = -1;
    std::string paletteCategory_;
    QString paletteFilter_;
    QLineEdit* paletteSearch_ = nullptr;
    std::string selected_;
    std::string hovered_;
    QString sourceName_;
    QComboBox* themeSelector_ = nullptr;
    QLabel* status_ = nullptr;
    QWidget* chips_ = nullptr;
    QLayout* chipsLayout_ = nullptr;
    QScrollArea* paletteScroll_ = nullptr;
    QWidget* palette_ = nullptr;
    QVBoxLayout* paletteLayout_ = nullptr;
    QScrollArea* eventsScroll_ = nullptr;
    QWidget* events_ = nullptr;
    QLayout* eventsLayout_ = nullptr;
    std::map<std::string, QPoint> positions_;
    /// What the canvas shows now (see Present), so the same blocks are not built twice.
    std::optional<std::string> shownPrint_;
    std::string libraryPrint_; ///< The palette and value blocks every stack is drawn with.
    std::string chipsKey_;     ///< What the category chips were last built for.
    std::string paletteKey_;   ///< What the palette was last built for.
    std::vector<std::string> touched_; ///< Blocks and stacks edited since the stacks were last built.
    int frozen_ = 0;           ///< Builds whose view is not back in place yet; nothing paints meanwhile.
    bool looseBuilding_ = false; ///< The blocks being built belong to a loose stack.
    double zoom_ = 1.0;
    QWidget* zoomBar_ = nullptr;
    QToolButton* zoomLabel_ = nullptr;
    /// After a zoom: the canvas point (at the old size) that was under the
    /// pointer, and where the pointer was in the view.
    std::optional<std::pair<QPointF, QPoint>> zoomAnchor_;
    /// Ctrl and the wheel: the view grows or shrinks at once as a picture
    /// of the blocks, and the blocks are built at the new size once the
    /// wheel rests.
    void ZoomPreview(double zoom, QPoint at);
    void SettleZoom();
    QWidget* zoomPicture_ = nullptr;
    class QTimer* zoomRest_ = nullptr;
    double pictureZoom_ = 1.0; ///< The zoom the picture was taken at.
    int wheelTurn_ = 0;        ///< Wheel turned short of a whole step, as from a touchpad.
    /// While a block or a stack is dragged near an edge of the view, the
    /// view scrolls that way; `follow` gets how far, for a stack that moves
    /// with the pointer.
    void ScrollNearEdges(std::function<void(QPoint)> follow);
    void StopScrollingNearEdges();
    class QTimer* edgeScroll_ = nullptr;
    std::function<void(QPoint)> edgeFollow_;
    /// An event's hat let go on the empty canvas: the event starts there.
    void DropEvent(const std::string& typeName, const std::string& event, QPoint at);
    std::function<void(const std::map<std::string, QPoint>&)> positionsChanged_;
    QWidget* footer_ = nullptr;
    QSplitter* split_ = nullptr;
    QLabel* footerTitle_ = nullptr;
    QLabel* footerNote_ = nullptr;
    QPlainTextEdit* code_ = nullptr;
    class CSharpCodeHighlighter* highlighter_ = nullptr;
    bool movingCodeCursor_ = false;
};

} // namespace SagaEditor
