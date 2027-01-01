// SPDX-License-Identifier: MPL-2.0

#include "SagaEditorQt/Panels/BehaviorBlocksCanvas.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasWidgets.h"

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/Style/CSharpHighlighter.h"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QContextMenuEvent>
#include <QCompleter>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDoubleSpinBox>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QCursor>
#include <QFrame>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSet>
#include <QShortcut>
#include <QSlider>
#include <QSplitter>
#include <QSyntaxHighlighter>
#include <QTextBlock>
#include <QTextEdit>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <tuple>
#include <vector>
namespace SagaEditor
{
using namespace BehaviorBlocksCanvasDetail;

namespace
{

/// A block on the canvas: drawn in its look, dragged to move it, and a
/// place to drop a block before it (or inside it, for a container).
/// The words over the C# that the blocks write.
/// The method picker over the blocks, drawn as the design's "OnUpdate"
/// with a small arrow after it rather than as a boxed field.
class MethodPicker final : public QComboBox
{
public:
    using QComboBox::QComboBox;

    QSize sizeHint() const override
    {
        auto font = this->font();
        font.setWeight(QFont::DemiBold);
        const QFontMetrics metrics(font);
        int widest = 0;
        for (int index = 0; index < count(); ++index)
            widest = std::max(widest, metrics.horizontalAdvance(itemText(index)));
        return {widest + 30, metrics.height() + 10};
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || hasFocus())
            painter.fillRect(rect(), palette().color(QPalette::Window));
        auto font = this->font();
        font.setWeight(QFont::DemiBold);
        painter.setFont(font);
        painter.setPen(palette().color(QPalette::Text));
        const QRect text = rect().adjusted(6, 0, -18, 0);
        painter.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, currentText());
        const QPointF at(rect().right() - 10.0, rect().center().y() + 0.5);
        painter.setPen(Qt::NoPen);
        painter.setBrush(palette().color(QPalette::Text));
        painter.drawPolygon(QPolygonF{at + QPointF(-4, -2), at + QPointF(4, -2), at + QPointF(0, 3)});
    }
};

/// The C# beside the blocks, with its line numbers in a narrow column on
/// the left, as a code editor shows them.
class NumberedCode final : public QPlainTextEdit
{
public:
    explicit NumberedCode(QWidget* parent) : QPlainTextEdit(parent), gutter_(new Gutter(this))
    {
        gutter_->setObjectName(QStringLiteral("SagaBlocksCodeLineNumbers"));
        QObject::connect(this, &QPlainTextEdit::blockCountChanged, this, [this](int) { Fit(); });
        QObject::connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy)
        {
            if (dy) gutter_->scroll(0, dy);
            else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
            if (rect.contains(viewport()->rect())) Fit();
        });
        Fit();
    }

    [[nodiscard]] int GutterWidth() const
    {
        int digits = 2;
        for (int count = std::max(1, blockCount()); count >= 100; count /= 10) ++digits;
        return 14 + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits;
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QPlainTextEdit::resizeEvent(event);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }

private:
    struct Gutter final : QWidget
    {
        explicit Gutter(NumberedCode* code) : QWidget(code), code(code) {}
        void paintEvent(QPaintEvent* event) override { code->PaintGutter(event->rect()); }
        NumberedCode* code;
    };

    void Fit()
    {
        setViewportMargins(GutterWidth(), 0, 0, 0);
        const auto area = contentsRect();
        gutter_->setGeometry(area.left(), area.top(), GutterWidth(), area.height());
    }

    void PaintGutter(const QRect& area)
    {
        QPainter painter(gutter_);
        auto number = palette().color(QPalette::Text);
        number.setAlpha(110);
        painter.setPen(number);
        painter.setFont(font());
        const int right = gutter_->width() - 8;
        auto block = firstVisibleBlock();
        int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
        while (block.isValid() && top <= area.bottom())
        {
            const int height = qRound(blockBoundingRect(block).height());
            if (block.isVisible() && top + height >= area.top())
                painter.drawText(0, top, right, height, Qt::AlignRight | Qt::AlignVCenter,
                                 QString::number(block.blockNumber() + 1));
            block = block.next();
            top += height;
        }
    }

    Gutter* gutter_;
};

QFrame* Rule(QWidget* parent, const QColor& color, bool vertical = false)
{
    auto* rule = new QFrame(parent);
    rule->setObjectName(QStringLiteral("SagaBlocksRule"));
    if (vertical) rule->setFixedWidth(1);
    else rule->setFixedHeight(1);
    rule->setStyleSheet(QStringLiteral("background: %1; border: none;").arg(color.name()));
    return rule;
}

/// The palette's blocks and the value blocks: every stack is drawn with them.
std::string LibraryPrint(const BehaviorBlocksProjection& projection)
{
    std::string out;
    Print(out, static_cast<long long>(projection.palette.size()));
    for (const auto& entry : projection.palette)
    {
        for (const auto* text : {&entry.templateId, &entry.category, &entry.label, &entry.code, &entry.library,
                 &entry.level, &entry.description, &entry.ownerType, &entry.faster, &entry.family, &entry.choice})
            Print(out, *text);
        Print(out, entry.container);
        Print(out, entry.bodies);
        Print(out, entry.inputs);
        Print(out, entry.words);
        Print(out, entry.tokens);
    }
    Print(out, static_cast<long long>(projection.values.size()));
    for (const auto& value : projection.values)
    {
        for (const auto* text : {&value.templateId, &value.category, &value.label, &value.code}) Print(out, *text);
        Print(out, value.condition);
        for (const auto& [kind, text] : value.words)
        {
            Print(out, kind);
            Print(out, text);
        }
    }
    return out;
}
/// Everything a projection shows on the canvas, without its C# lines.
std::string ProjectionPrint(const BehaviorBlocksProjection& projection)
{
    std::string out = LibraryPrint(projection);
    Print(out, projection.documentId);
    Print(out, projection.diagnostic);
    for (const auto& line : projection.libraryDiagnostics) Print(out, line);
    Print(out, static_cast<long long>(projection.behaviors.size()));
    for (const auto& type : projection.behaviors)
    {
        Print(out, type.type);
        for (const auto& event : type.events) Print(out, event);
        Print(out, "|loose");
        for (const auto& stack : type.loose) Print(out, stack);
        Print(out, "|missing");
        for (const auto& missing : type.missingEvents) Print(out, missing);
        Print(out, "|numbers");
        for (const auto& number : type.gameNumbers) Print(out, number);
        Print(out, "|variables");
        for (const auto& variable : type.variables)
        {
            Print(out, variable.id);
            Print(out, variable.name);
            Print(out, variable.type);
            Print(out, variable.constant);
            Print(out, variable.inputs);
        }
    }
    return out;
}

} // namespace

BehaviorBlocksCanvas::BehaviorBlocksCanvas(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("SagaBehaviorBlocksCanvas"));
    theme_ = IsDarkTheme() ? BlockTheme::CodeLine : BlockTheme::SwissLabel;
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    auto* toolbar = new QWidget(this);
    auto* toolbarLayout = new QHBoxLayout(toolbar);
    toolbarLayout->setContentsMargins(14, 8, 14, 8);
    status_ = new QLabel(toolbar);
    status_->setObjectName(QStringLiteral("SagaBlocksStatus"));
    status_->setWordWrap(true);
    themeSelector_ = new QComboBox(toolbar);
    themeSelector_->setObjectName(QStringLiteral("SagaBlocksTheme"));
    themeSelector_->setAccessibleName(QStringLiteral("Block look"));
    themeSelector_->addItem(QStringLiteral("Swiss label"));
    themeSelector_->addItem(QStringLiteral("Code line"));
    themeSelector_->addItem(QStringLiteral("Soft puzzle"));
    themeSelector_->setCurrentIndex(static_cast<int>(theme_));
    // The look is chosen once in Customize Editor > Appearance; the
    // selector stays as the canvas's record of it, out of the way.
    themeSelector_->setVisible(false);
    toolbarLayout->addWidget(status_, 1);
    paletteToggle_ = new QToolButton(toolbar);
    paletteToggle_->setObjectName(QStringLiteral("SagaBlocksPaletteToggle"));
    paletteToggle_->setText(QStringLiteral("Add a block"));
    paletteToggle_->setToolTip(QStringLiteral("Show the blocks you can add"));
    paletteToggle_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    paletteToggle_->setIcon(MakeEditorIcon(EditorIcon::Add, EditorIconSurface::Theme, EditorIconColor::Mono));
    paletteToggle_->setCheckable(true);
    paletteToggle_->setAutoRaise(true);
    paletteToggle_->setVisible(false);
    toolbarLayout->insertWidget(0, paletteToggle_);
    // Beside the C#, the method picker the design shows as "OnUpdate", and
    // a note that the blocks are the file's own code, written back to it.
    eventPicker_ = new MethodPicker(toolbar);
    eventPicker_->setAttribute(Qt::WA_Hover);
    eventPicker_->setObjectName(QStringLiteral("SagaBlocksEventPicker"));
    eventPicker_->setAccessibleName(QStringLiteral("Method"));
    eventPicker_->setToolTip(QStringLiteral("Show the blocks of one method"));
    eventPicker_->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    eventPicker_->setVisible(false);
    toolbarLayout->insertWidget(1, eventPicker_);
    QObject::connect(eventPicker_, &QComboBox::activated, this, [this](int index)
    { ShowEvent(eventPicker_->itemData(index).toString().toStdString()); });
    toolbarLayout->addStretch(0);
    sourceLinked_ = new QLabel(QStringLiteral("Source linked"), toolbar);
    sourceLinked_->setObjectName(QStringLiteral("SagaBlocksSourceLinked"));
    sourceLinked_->setVisible(false);
    toolbarLayout->addWidget(sourceLinked_);
    QObject::connect(paletteToggle_, &QToolButton::toggled, this, [this](bool shown) { SetPaletteShown(shown); });
    layout->addWidget(toolbar);
    QObject::connect(themeSelector_, &QComboBox::currentIndexChanged, this, [this](int index)
    {
        SetTheme(static_cast<BlockTheme>(index));
        if (themeChanged_) themeChanged_(theme_);
    });

    layout->addWidget(Rule(this, ChromeFor(theme_).border));
    chips_ = new QWidget(this);
    chips_->setObjectName(QStringLiteral("SagaBlocksChips"));
    chips_->setAttribute(Qt::WA_StyledBackground);
    chipsLayout_ = new WrapLayout(chips_);
    chipsLayout_->setContentsMargins(14, 10, 14, 10);
    chipsLayout_->setSpacing(6);
    layout->addWidget(chips_);
    chipsRule_ = Rule(this, ChromeFor(theme_).border);
    layout->addWidget(chipsRule_);

    auto* splitter = new QSplitter(Qt::Vertical, this);
    split_ = splitter;
    splitter->setObjectName(QStringLiteral("SagaBlocksSplit"));
    splitter->setChildrenCollapsible(false);
    auto* body = new QWidget(splitter);
    auto* bodyLayout = new QHBoxLayout(body);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    auto* paletteColumn = new QWidget(body);
    paletteColumn_ = paletteColumn;
    paletteColumn->setFixedWidth(300);
    auto* paletteColumnLayout = new QVBoxLayout(paletteColumn);
    paletteColumnLayout->setContentsMargins(0, 0, 0, 0);
    paletteColumnLayout->setSpacing(0);
    paletteSearch_ = new QLineEdit(paletteColumn);
    paletteSearch_->setObjectName(QStringLiteral("SagaBlocksSearch"));
    paletteSearch_->setAccessibleName(QStringLiteral("Find a block"));
    paletteSearch_->setPlaceholderText(QStringLiteral("Find a block, such as move or score"));
    paletteSearch_->setClearButtonEnabled(true);
    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(14, 12, 10, 0);
    searchRow->addWidget(paletteSearch_);
    paletteColumnLayout->addLayout(searchRow);
    QObject::connect(paletteSearch_, &QLineEdit::textChanged, this,
        [this](const QString& text) { SetPaletteFilter(text); });
    paletteScroll_ = new QScrollArea(paletteColumn);
    paletteScroll_->setWidgetResizable(true);
    paletteScroll_->setFrameShape(QFrame::NoFrame);
    paletteScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    palette_ = new QWidget(paletteScroll_);
    palette_->setObjectName(QStringLiteral("SagaBlocksPalette"));
    palette_->setAttribute(Qt::WA_StyledBackground);
    paletteLayout_ = new QVBoxLayout(palette_);
    paletteLayout_->setContentsMargins(14, 14, 10, 14);
    paletteLayout_->setSpacing(6);
    paletteLayout_->setAlignment(Qt::AlignTop);
    paletteScroll_->setWidget(palette_);
    // The side list: the categories beside the blocks.
    categoryList_ = new QWidget(paletteColumn);
    categoryList_->setObjectName(QStringLiteral("SagaBlocksCategoryList"));
    categoryList_->setAttribute(Qt::WA_StyledBackground);
    categoryList_->setFixedWidth(144);
    categoryListLayout_ = new QVBoxLayout(categoryList_);
    categoryListLayout_->setContentsMargins(0, 8, 0, 8);
    categoryListLayout_->setSpacing(0);
    categoryListLayout_->setAlignment(Qt::AlignTop);
    // In a short drawer under the scene the list scrolls rather than
    // squeezing its rows.
    categoryScroll_ = new QScrollArea(paletteColumn);
    categoryScroll_->setObjectName(QStringLiteral("SagaBlocksCategoryScroll"));
    categoryScroll_->setWidgetResizable(true);
    categoryScroll_->setFrameShape(QFrame::NoFrame);
    categoryScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    categoryScroll_->setFixedWidth(144);
    categoryScroll_->setWidget(categoryList_);
    categoryScroll_->setVisible(false);
    addPackage_ = new QToolButton(paletteColumn);
    addPackage_->setObjectName(QStringLiteral("SagaBlocksAddPackage"));
    addPackage_->setText(QStringLiteral("Add package"));
    addPackage_->setToolTip(QStringLiteral("Get more blocks from a package"));
    addPackage_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addPackage_->setAutoRaise(true);
    addPackage_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    addPackage_->setIcon(MakeEditorIcon(EditorIcon::Package, EditorIconSurface::Theme, EditorIconColor::Category));
    addPackage_->setVisible(false);
    QObject::connect(addPackage_, &QToolButton::clicked, this, [this] { if (openPackages_) openPackages_(); });
    eventsScroll_ = new QScrollArea(body);
    eventsScroll_->setObjectName(QStringLiteral("SagaBlocksEventsScroll"));
    eventsScroll_->setWidgetResizable(true);
    eventsScroll_->setFrameShape(QFrame::NoFrame);
    auto* canvas = new DotCanvas(eventsScroll_);
    canvas->clicked = [this] { Select({}); };
    canvas->tidyUp = [this] { TidyUp(); };
    // A block let go on the empty canvas waits there as a stack of its own,
    // kept in the C# as comment lines so it does not run.
    canvas->dropped = [this](const QMimeData& mime, QPoint at) { DropLoose(mime, at); };
    // Dragging the empty canvas scrolls it, as a sheet of paper moves under a hand.
    canvas->panned = [this](QPoint delta)
    {
        eventsScroll_->horizontalScrollBar()->setValue(eventsScroll_->horizontalScrollBar()->value() - delta.x());
        eventsScroll_->verticalScrollBar()->setValue(eventsScroll_->verticalScrollBar()->value() - delta.y());
    };
    events_ = canvas;
    events_->setObjectName(QStringLiteral("SagaBlocksEvents"));
    eventsLayout_ = new FreeStackLayout(events_);
    eventsLayout_->setContentsMargins(22, 22, 22, 22);
    eventsLayout_->setSpacing(18);
    eventsScroll_->setWidget(events_);
    // The zoom under the canvas: smaller, the size it has, larger.
    zoomBar_ = new QWidget(eventsScroll_);
    zoomBar_->setObjectName(QStringLiteral("SagaBlocksZoom"));
    zoomBar_->setAttribute(Qt::WA_StyledBackground);
    auto* zoomLayout = new QHBoxLayout(zoomBar_);
    zoomLayout->setContentsMargins(2, 2, 2, 2);
    zoomLayout->setSpacing(0);
    const auto zoomButton = [this, zoomLayout](const char* name, const QString& text, const QString& tip)
    {
        auto* button = new QToolButton(zoomBar_);
        button->setObjectName(QString::fromLatin1(name));
        button->setText(text);
        button->setToolTip(tip);
        button->setAccessibleName(tip);
        button->setAutoRaise(true);
        button->setFocusPolicy(Qt::NoFocus);
        zoomLayout->addWidget(button);
        return button;
    };
    auto* zoomOut = zoomButton("saga.blocks.zoom-out", QStringLiteral("\u2212"),
        QStringLiteral("Smaller blocks (Ctrl and the wheel)"));
    zoomLabel_ = zoomButton("saga.blocks.zoom-reset", QStringLiteral("100%"), QStringLiteral("Back to their own size"));
    zoomLabel_->setMinimumWidth(48);
    auto* zoomIn = zoomButton("saga.blocks.zoom-in", QStringLiteral("+"), QStringLiteral("Larger blocks (Ctrl and the wheel)"));
    QObject::connect(zoomOut, &QToolButton::clicked, this, [this] { SetZoom(zoom_ - kZoomStep); });
    QObject::connect(zoomLabel_, &QToolButton::clicked, this, [this] { SetZoom(1.0); });
    QObject::connect(zoomIn, &QToolButton::clicked, this, [this] { SetZoom(zoom_ + kZoomStep); });
    // The value panel stays beside its number as the blocks scroll or the page resizes.
    for (auto* bar : {eventsScroll_->verticalScrollBar(), eventsScroll_->horizontalScrollBar()})
        QObject::connect(bar, &QScrollBar::valueChanged, this, [this] { PlaceValuePanel(); });
    eventsScroll_->viewport()->installEventFilter(this);
    auto* paletteRow = new QHBoxLayout;
    paletteRow->setContentsMargins(0, 0, 0, 0);
    paletteRow->setSpacing(0);
    paletteRow->addWidget(categoryScroll_);
    paletteRow->addWidget(paletteScroll_, 1);
    paletteColumnLayout->addLayout(paletteRow, 1);
    paletteColumnLayout->addWidget(addPackage_);
    bodyLayout->addWidget(paletteColumn);
    bodyLayout->addWidget(Rule(body, ChromeFor(theme_).border, true));
    bodyLayout->addWidget(eventsScroll_, 1);

    footer_ = new QWidget(splitter);
    footer_->setObjectName(QStringLiteral("SagaBlocksFooter"));
    footer_->setAttribute(Qt::WA_StyledBackground);
    auto* footerLayout = new QVBoxLayout(footer_);
    footerLayout->setContentsMargins(22, 12, 22, 12);
    footerLayout->setSpacing(8);
    auto* footerTitles = new QHBoxLayout;
    footerTitle_ = new QLabel(footer_);
    footerTitle_->setObjectName(QStringLiteral("SagaBlocksFooterTitle"));
    footerNote_ = new QLabel(footer_);
    footerNote_->setObjectName(QStringLiteral("SagaBlocksFooterNote"));
    // Long names give way to the code rather than squeezing the blocks.
    footerTitle_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    footerNote_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    footerTitles->addWidget(footerTitle_, 1);
    footerLayout->addLayout(footerTitles);
    // Under the title, the note says which lines the chosen block wrote.
    footerNote_->setVisible(false);
    footerLayout->addWidget(footerNote_);
    code_ = new NumberedCode(footer_);
    code_->setObjectName(QStringLiteral("SagaBlocksCode"));
    code_->setAccessibleName(QStringLiteral("The C# these blocks are"));
    code_->setReadOnly(true);
    code_->setLineWrapMode(QPlainTextEdit::NoWrap);
    code_->setFrameShape(QFrame::NoFrame);
    code_->setFont(MonoFont(12));
    code_->setToolTip(QStringLiteral("Click a block to see the lines it writes, or click a line to find its block. "
                                     "Edit the C# in the C# tab."));
    highlighter_ = new CSharpCodeHighlighter(code_->document());
    footerLayout->addWidget(code_, 1);
    QObject::connect(code_, &QPlainTextEdit::cursorPositionChanged, this, [this]
    {
        if (!movingCodeCursor_) SelectAtLine(code_->textCursor().blockNumber() + 1);
    });
    splitter->addWidget(body);
    splitter->addWidget(footer_);
    // The blocks keep the room; the C# footer gives way first and can be
    // dragged shut when space is short.
    body->setMinimumHeight(180);
    splitter->setCollapsible(0, false);
    splitter->setCollapsible(1, true);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 1);
    splitter->setSizes({520, 200});
    layout->addWidget(splitter, 1);

    auto* remove = new QShortcut(QKeySequence::Delete, this);
    remove->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(remove, &QShortcut::activated, this, [this]
    {
        if (selected_.empty() || selected_.find('/') == std::string::npos) return;
        const auto id = selected_;
        // Events are deleted in C#; blocks and variables here.
        if (!FindBehaviorBlock(projection_, id) && id.find("/@fields/") == std::string::npos) return;
        Select({});
        (void)Apply({.kind = "delete", .blockId = id});
    });
    auto* copy = new QShortcut(QKeySequence::Copy, this);
    copy->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(copy, &QShortcut::activated, this, [this]
    { if (FindBehaviorBlock(projection_, selected_)) CopyBlock(selected_); });
    auto* paste = new QShortcut(QKeySequence::Paste, this);
    paste->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(paste, &QShortcut::activated, this, [this] { (void)PasteClipboard(); });
    auto* duplicate = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_D), this);
    duplicate->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(duplicate, &QShortcut::activated, this, [this]
    {
        if (!FindBehaviorBlock(projection_, selected_)) return;
        (void)Apply({.kind = "duplicate", .blockId = selected_});
    });
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    QObject::connect(escape, &QShortcut::activated, this, [this] { Select({}); });

    SetStatus(QStringLiteral("Open a C# behavior to see its blocks."));
    Rebuild();
}

void BehaviorBlocksCanvas::Present(BehaviorBlocksProjection projection)
{
    projection_ = std::move(projection);
    if (!projection_.Succeeded()) SetStatus(QString::fromStdString(projection_.diagnostic));
    else if (projection_.behaviors.empty()) SetStatus(QStringLiteral("This file has no behavior class."));
    else if (!projection_.libraryDiagnostics.empty())
        // A [SagaBlock] method that cannot become a block says why, so its author can fix it.
        SetStatus(QStringLiteral("%1 block definition(s) could not be shown. %2")
                      .arg(projection_.libraryDiagnostics.size())
                      .arg(QString::fromStdString(projection_.libraryDiagnostics.front())));
    else SetStatus({});
    // The same blocks again, as when the scene or the language service
    // changed and the C# did not: the canvas stays as it is drawn, so
    // nothing flickers and nothing moves under the pointer.
    auto shown = ProjectionPrint(projection_);
    if (shownPrint_ && *shownPrint_ == shown)
    {
        ShowCodeLines();
        return;
    }
    shownPrint_ = std::move(shown);
    libraryPrint_ = LibraryPrint(projection_);
    Rebuild();
}

void BehaviorBlocksCanvas::SetSource(const QString& fileName, const QString& text)
{
    sourceName_ = fileName;
    footerTitle_->setText(FooterTitle(fileName));
    FillEventPicker();
    footerTitle_->setToolTip(footerTitle_->text());
    if (code_->toPlainText() != text)
    {
        movingCodeCursor_ = true;
        const auto scroll = code_->verticalScrollBar()->value();
        code_->setPlainText(text);
        code_->verticalScrollBar()->setValue(scroll);
        movingCodeCursor_ = false;
    }
    ShowSelection();
}

void BehaviorBlocksCanvas::SetStatus(const QString& status)
{
    status_->setText(status);
    status_->setStyleSheet(QStringLiteral("color: %1;").arg(ChromeFor(theme_).muted.name()));
    status_->setVisible(!status.isEmpty());
}

void BehaviorBlocksCanvas::SetOperationHandler(OperationHandler handler) { handler_ = std::move(handler); }

void BehaviorBlocksCanvas::SetLineActivated(std::function<void(std::uint32_t)> callback)
{
    lineActivated_ = std::move(callback);
}

void BehaviorBlocksCanvas::SetThemeChanged(std::function<void(BlockTheme)> callback)
{
    themeChanged_ = std::move(callback);
}

void BehaviorBlocksCanvas::SetTheme(BlockTheme theme)
{
    if (theme_ == theme && themeSelector_->currentIndex() == static_cast<int>(theme)) return;
    theme_ = theme;
    const QSignalBlocker blocker(themeSelector_);
    themeSelector_->setCurrentIndex(static_cast<int>(theme));
    Rebuild();
}

void BehaviorBlocksCanvas::FollowEditorTheme()
{
    SetTheme(IsDarkTheme() ? BlockTheme::CodeLine : BlockTheme::SwissLabel);
}

void BehaviorBlocksCanvas::SetPaletteCategory(const std::string& category)
{
    paletteCategory_ = category;
    for (QWidget* holder : {chips_, categoryList_})
        for (auto* chip : holder->findChildren<QToolButton*>())
        {
            const QSignalBlocker blocker(chip);
            chip->setChecked(chip->property("category").toString().toStdString() == category);
        }
    BuildPalette();
}

void BehaviorBlocksCanvas::SetPaletteSideList(bool sideList)
{
    if (sideList_ == sideList) return;
    sideList_ = sideList;
    chips_->setVisible(!sideList && paletteShown_);
    chipsRule_->setVisible(!sideList && paletteShown_);
    if (sideList) SetPaletteShown(true);
    paletteToggle_->setVisible(!sideList && codePlacement_ == BlockCodePlacement::Beside);
    FillEventPicker();
    categoryList_->setVisible(sideList);
    categoryScroll_->setVisible(sideList);
    paletteColumn_->setFixedWidth(sideList ? 420 : 300);
    addPackage_->setVisible(sideList && openPackages_);
    paletteSearch_->setPlaceholderText(sideList ? QStringLiteral("Search blocks")
                                                : QStringLiteral("Find a block, such as move or score"));
    // The list always has one category open, the events first.
    if (sideList && paletteCategory_.empty()) paletteCategory_ = kCategoryIds[kEvents];
    Rebuild();
}

void BehaviorBlocksCanvas::SetPaletteShown(bool shown)
{
    paletteShown_ = shown;
    paletteColumn_->setVisible(shown);
    chips_->setVisible(shown && !sideList_);
    chipsRule_->setVisible(shown && !sideList_);
    if (paletteToggle_->isChecked() != shown)
    {
        const QSignalBlocker quiet(paletteToggle_);
        paletteToggle_->setChecked(shown);
    }
    if (shown && paletteToggle_->isVisible()) paletteSearch_->setFocus();
}

void BehaviorBlocksCanvas::FillEventPicker()
{
    if (!eventPicker_ || !sourceLinked_) return;
    const bool beside = codePlacement_ == BlockCodePlacement::Beside && !sideList_;
    const QSignalBlocker quiet(eventPicker_);
    eventPicker_->clear();
    for (const auto& type : projection_.behaviors)
        for (const auto& event : type.events)
            eventPicker_->addItem(QString::fromStdString(event.event.empty() ? event.label : event.event),
                                  QString::fromStdString(event.id));
    eventPicker_->setVisible(beside && eventPicker_->count() > 0);
    sourceLinked_->setVisible(beside && !sourceName_.isEmpty() && eventPicker_->count() > 0);
    sourceLinked_->setToolTip(QStringLiteral("These blocks are the code of %1, and every change is written back to it.")
                                  .arg(sourceName_));
    sourceLinked_->setStyleSheet(QStringLiteral("color: %1;").arg(ChromeFor(theme_).accent.name()));
    FollowEventPicker();
}

void BehaviorBlocksCanvas::FollowEventPicker()
{
    if (!eventPicker_) return;
    // The picker names the method of the chosen block, else keeps its own choice.
    for (int index = 0; index < eventPicker_->count(); ++index)
    {
        const auto id = eventPicker_->itemData(index).toString().toStdString();
        if (!selected_.empty() && (selected_ == id || selected_.rfind(id + "/", 0) == 0))
        {
            const QSignalBlocker quiet(eventPicker_);
            eventPicker_->setCurrentIndex(index);
            return;
        }
    }
}

QString BehaviorBlocksCanvas::ShownEvent() const
{
    return eventPicker_ && !eventPicker_->isHidden() ? eventPicker_->currentText() : QString();
}

void BehaviorBlocksCanvas::ShowEvent(const std::string& eventId)
{
    if (eventId.empty()) return;
    Select(eventId);
    if (auto* section = events_->findChild<QWidget*>(QString::fromStdString("saga.blocks.event." + eventId)))
        eventsScroll_->ensureWidgetVisible(section, 24, 24);
}

void BehaviorBlocksCanvas::SetOpenPackages(std::function<void()> open)
{
    openPackages_ = std::move(open);
    addPackage_->setVisible(sideList_ && openPackages_);
}

void BehaviorBlocksCanvas::Select(const std::string& blockId)
{
    if (blockId.empty()) HideValuePanel();
    if (blockId != codeSlotOwner_)
    {
        codeSlotOwner_.clear();
        codeSlotIndex_ = -1;
    }
    const bool changed = selected_ != blockId;
    selected_ = blockId;
    ShowSelection();
    if (!changed || selected_.empty())
        return;
    // A line clicked in the C# finds its block even when it is scrolled away.
    QTimer::singleShot(0, this, [this, id = QString::fromStdString(selected_)]
    {
        if (selected_ != id.toStdString()) return;
        for (auto* frame : events_->findChildren<QFrame*>())
            if (frame->property("blockId").toString() == id && frame->isVisible())
            {
                const auto corner = frame->mapTo(events_, QPoint(0, 0));
                auto* bar = eventsScroll_->verticalScrollBar();
                const int top = corner.y();
                const int room = eventsScroll_->viewport()->height();
                if (top < bar->value()) bar->setValue(top - 24);
                else if (top + frame->height() > bar->value() + room)
                    bar->setValue(std::min(top - 24, top + frame->height() - room + 24));
                // Sideways only for a stack dragged out of view; its left edge comes first.
                auto* across = eventsScroll_->horizontalScrollBar();
                const int left = corner.x();
                const int width = eventsScroll_->viewport()->width();
                if (left < across->value() || left + 120 > across->value() + width)
                    across->setValue(std::max(0, left - 24));
                return;
            }
    });
}

void BehaviorBlocksCanvas::Hover(QWidget* frame, bool entered)
{
    std::string id = entered ? frame->property("blockId").toString().toStdString() : std::string{};
    if (!entered)
    {
        // Leaving an inner block goes back to the block around it.
        if (frame->property("blockId").toString().toStdString() != hovered_) return;
        for (auto* outer = frame->parentWidget(); outer && outer != events_; outer = outer->parentWidget())
            if (outer->property("blockId").isValid() && outer->underMouse())
            {
                id = outer->property("blockId").toString().toStdString();
                break;
            }
    }
    if (id == hovered_) return;
    hovered_ = std::move(id);
    ShowCodeLines();
}

bool BehaviorBlocksCanvas::Apply(const BehaviorBlockOperation& operation)
{
    if (!handler_)
    {
        SetStatus(QStringLiteral("Open a C# behavior first."));
        return false;
    }
    // What the gesture changed is drawn again from the C# that comes back,
    // even when it comes back the same, as when the edit was refused.
    for (const auto* id : {&operation.blockId, &operation.parentId})
        if (!id->empty()) touched_.push_back(*id);
    shownPrint_.reset();
    const auto failure = handler_(operation);
    if (failure.empty())
    {
        SetStatus({});
        return true;
    }
    SetStatus(QString::fromStdString(failure));
    status_->setStyleSheet(QStringLiteral("color: %1; font-weight: 600;").arg(ChromeFor(theme_).error.name()));
    return false;
}

std::pair<std::string, std::optional<int>> BehaviorBlocksCanvas::InsertionPoint() const
{
    std::string parent;
    std::optional<int> index;
    if (!selected_.empty())
    {
        if (const auto* block = FindBehaviorBlock(projection_, selected_))
        {
            if (block->container && !block->bodies.empty()) parent = block->bodies.front().id;
            else
            {
                parent = ParentOf(block->id);
                index = IndexOf(block->id) + 1;
            }
        }
        else
        {
            for (const auto& type : projection_.behaviors)
                for (const auto& event : type.events)
                    if (event.id == selected_) parent = event.id;
        }
    }
    if (parent.empty())
        for (const auto& type : projection_.behaviors)
            if (!type.events.empty()) { parent = type.events.front().id; break; }
    return {parent, index};
}

bool BehaviorBlocksCanvas::AddFromPalette(const std::string& templateId, const std::string& parentId)
{
    auto parent = parentId;
    std::optional<int> index;
    if (parent.empty()) std::tie(parent, index) = InsertionPoint();
    if (parent.empty())
    {
        SetStatus(QStringLiteral("Add an event first, such as Forever."));
        return false;
    }
    BehaviorBlockOperation operation{.kind = "insert", .parentId = parent, .templateId = templateId};
    operation.index = index;
    const bool applied = Apply(operation);
    // The next palette block goes after this one.
    if (applied && index) selected_ = parent + "/" + std::to_string(*index);
    return applied;
}

void BehaviorBlocksCanvas::RenameBlock(const std::string& blockId, const std::string& current)
{
    bool accepted = false;
    const auto text = QInputDialog::getText(this, QStringLiteral("Rename variable"),
        QStringLiteral("New name for %1:").arg(QString::fromStdString(current)), QLineEdit::Normal,
        QString::fromStdString(current), &accepted)
                          .trimmed();
    if (!accepted || text.isEmpty() || text.toStdString() == current) return;
    QTimer::singleShot(0, this, [this, blockId, name = text.toStdString()]
    { (void)Apply({.kind = "rename", .blockId = blockId, .name = name}); });
}

void BehaviorBlocksCanvas::ExtractBlock(const std::string& blockId)
{
    bool accepted = false;
    const auto text = QInputDialog::getText(this, QStringLiteral("Move into a function"),
        QStringLiteral("Name of the new function, such as OpenDoor:"), QLineEdit::Normal, {}, &accepted)
                          .trimmed();
    if (!accepted || text.isEmpty()) return;
    QTimer::singleShot(0, this, [this, blockId, name = text.toStdString()]
    { (void)Apply({.kind = "extract", .blockId = blockId, .name = name}); });
}

void BehaviorBlocksCanvas::CopyBlock(const std::string& blockId)
{
    const auto* block = FindBehaviorBlock(projection_, blockId);
    if (!block) return;
    QApplication::clipboard()->setText(QString::fromStdString(block->text.empty() ? block->code : block->text));
    SetStatus(QStringLiteral("Copied. Paste it with Ctrl+V into any event, here or in another behavior."));
}

bool BehaviorBlocksCanvas::PasteClipboard(const std::string& parentId, std::optional<int> index)
{
    const auto text = QApplication::clipboard()->text().trimmed();
    if (text.isEmpty())
    {
        SetStatus(QStringLiteral("Copy a block or some C# first."));
        return false;
    }
    auto parent = parentId;
    if (parent.empty()) std::tie(parent, index) = InsertionPoint();
    if (parent.empty())
    {
        SetStatus(QStringLiteral("Add an event first, such as Forever."));
        return false;
    }
    BehaviorBlockOperation operation{.kind = "paste", .parentId = parent, .value = text.toStdString()};
    operation.index = index;
    const bool applied = Apply(operation);
    if (applied && index) selected_ = parent + "/" + std::to_string(*index);
    return applied;
}

void BehaviorBlocksCanvas::EditNote(const std::string& blockId, const std::string& current)
{
    bool accepted = false;
    const auto title = current.empty() ? QStringLiteral("Add note") : QStringLiteral("Edit note");
    const auto text = QInputDialog::getMultiLineText(this, title,
        QStringLiteral("A note for this block. It is written in the C# as // lines above it;"
                       " leave it empty to remove it."),
        QString::fromStdString(current), &accepted);
    if (!accepted || text.toStdString() == current) return;
    QTimer::singleShot(0, this, [this, blockId, value = text.toStdString()]
    { (void)Apply({.kind = "setNote", .blockId = blockId, .value = value}); });
}

void BehaviorBlocksCanvas::SetStackPositions(std::map<std::string, QPoint> positions)
{
    // Shown by the next Present, which then draws the stacks again even
    // when its blocks are the ones already drawn.
    positions_ = std::move(positions);
    shownPrint_.reset();
}

void BehaviorBlocksCanvas::SetStackPositionsChanged(
    std::function<void(const std::map<std::string, QPoint>&)> callback)
{
    positionsChanged_ = std::move(callback);
}

void BehaviorBlocksCanvas::TidyUp()
{
    if (positions_.empty()) return;
    positions_.clear();
    Rebuild();
    if (positionsChanged_) positionsChanged_(positions_);
}

void BehaviorBlocksCanvas::SetPaletteFilter(const QString& text)
{
    const auto filter = text.trimmed();
    if (filter == paletteFilter_) return;
    paletteFilter_ = filter;
    if (paletteSearch_ && paletteSearch_->text().trimmed() != filter)
    {
        const QSignalBlocker blocker(paletteSearch_);
        paletteSearch_->setText(filter);
    }
    BuildPalette();
}

void BehaviorBlocksCanvas::DropAt(const std::string& parentId, int index, const QByteArray& templateId,
    const QByteArray& blockId)
{
    if (!templateId.isEmpty())
        (void)Apply({.kind = "insert", .parentId = parentId, .templateId = templateId.toStdString(), .index = index});
    else if (!blockId.isEmpty())
        (void)Apply({.kind = "move", .blockId = blockId.toStdString(), .parentId = parentId, .index = index});
}

} // namespace SagaEditor
