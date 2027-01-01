// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasBlocks.cpp
/// @brief The block canvas: building one block, and matching blocks with the
///        lines of code they are.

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

/// The arm of a C-shaped block, or its foot.
struct StripLook
{
    QColor fill, border;
    Radii radius{};
    bool leftOnly = false;
};

StripLook ArmFor(BlockTheme theme, int category)
{
    switch (theme)
    {
    case BlockTheme::SoftPuzzle: return {Hex(kSoftFill[category]), QColor(), {}, false};
    // The arm and foot share the block's fill, so a container reads as one C.
    case BlockTheme::CodeLine: return {Hex("#22252A"), Hex("#30343B"), {}, true};
    case BlockTheme::SwissLabel: break;
    }
    return {Hex("#FFFFFF"), Hex("#CFCFCA"), {}, true};
}

StripLook FootFor(BlockTheme theme, int category)
{
    switch (theme)
    {
    case BlockTheme::SoftPuzzle: return {Hex(kSoftFill[category]), QColor(), {0, 8, 8, 8}, false};
    case BlockTheme::CodeLine: return {Hex("#22252A"), Hex("#30343B"), {0, 0, 4, 4}, false};
    case BlockTheme::SwissLabel: break;
    }
    return {Hex("#FFFFFF"), Hex("#CFCFCA"), {}, false};
}

/// The arm or foot of a C-shaped block.
class StripWidget final : public QWidget
{
public:
    StripWidget(QWidget* parent, StripLook look) : QWidget(parent), look_(std::move(look)) {}

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area(0, 0, width(), height());
        if (look_.leftOnly)
        {
            painter.fillRect(area, look_.fill);
            if (look_.border.isValid()) painter.fillRect(QRectF(0, 0, 1, height()), look_.border);
            return;
        }
        const auto path = RoundedPath(look_.border.isValid() ? area.adjusted(0.5, 0.5, -0.5, -0.5) : area, look_.radius);
        painter.fillPath(path, look_.fill);
        if (look_.border.isValid())
        {
            painter.setPen(QPen(look_.border, 1));
            painter.drawPath(path);
        }
    }

private:
    StripLook look_;
};

const BehaviorBlock* BlockAtLine(const std::vector<BehaviorBlock>& blocks, int line)
{
    for (const auto& block : blocks)
    {
        if (line < static_cast<int>(block.startLine) || line > static_cast<int>(block.endLine)) continue;
        for (const auto& body : block.bodies)
            if (const auto* inner = BlockAtLine(body.blocks, line)) return inner;
        return &block;
    }
    return nullptr;
}

/// The name a let block declares, read from its words.
std::string DeclaredName(const BehaviorBlock& block)
{
    for (const auto& token : block.words)
        if (token.kind == "var") return token.text;
    return {};
}

} // namespace

QWidget* BehaviorBlocksCanvas::BuildBlock(const BehaviorBlock& block)
{
    // A block of a loose stack shows its values but is changed once it is under an event.
    const bool loose = looseBuilding_;
    const auto chrome = ChromeFor(theme_);
    const int category = CategoryOf(block.category);
    auto* holder = new QWidget(events_);
    auto* holderLayout = new QVBoxLayout(holder);
    holderLayout->setContentsMargins(0, 0, 0, 0);
    holderLayout->setSpacing(0);

    const auto parent = ParentOf(block.id);
    const auto index = IndexOf(block.id);
    const bool container = block.container && !block.bodies.empty();
    const auto look = LookFor(theme_, category, container ? Part::Container : Part::Block);
    const auto firstBody = container ? block.bodies.front().id : std::string{};
    if (!block.note.empty())
    {
        // The // lines above the statement, shown as a note on the block.
        auto* note = new QLabel(QString::fromStdString(block.note), holder);
        note->setObjectName(QStringLiteral("SagaBlockNote"));
        note->setProperty("noteFor", QString::fromStdString(block.id));
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setMaximumWidth(Z(460));
        auto font = SansFont(12, 400);
        font.setItalic(true);
        note->setFont(font);
        note->setStyleSheet(
            QStringLiteral("color: %1; border-left: 2px solid %2; padding: 1px 8px; margin-bottom: 3px;")
                .arg(chrome.muted.name(), CategoryColor(theme_, category).name()));
        note->setToolTip(QStringLiteral(
            "A note: the // lines above this block in C#. Right-click the block to change it."));
        holderLayout->addWidget(note, 0, Qt::AlignLeft);
    }
    auto* frame = new BlockFrame(holder, look, chrome.accent, QString::fromStdString(block.id),
        [this, parent, index, firstBody](const QMimeData& mime)
        {
            // Dropped on a container: at the top of its first body. Otherwise: before this block.
            if (!firstBody.empty()) DropAt(firstBody, 0, mime.data(kTemplateMime), mime.data(kBlockMime));
            else DropAt(parent, index, mime.data(kTemplateMime), mime.data(kBlockMime));
        });
    frame->setObjectName(QStringLiteral("SagaBlock"));
    frame->setProperty("blockId", QString::fromStdString(block.id));
    frame->setToolTip(QString::fromStdString(block.code).section(QLatin1Char('\n'), 0, 0));
    auto* row = new QHBoxLayout(frame);
    row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
    row->setSpacing(0);
    if (look.handle.isValid())
    {
        row->addWidget(new HandleDots(frame, look.handle));
        row->addSpacing(7);
    }
    const auto* picture = BlockIcons::ForBlock(block.templateId, BlockIcons::FirstChoice(block.words));
    AddMarker(row, frame, look, category, picture, ShowsCode());
    AddIcon(row, frame, picture, PictureColor(look, picture, ShowsCode()));
    AddTokens(row, frame, ShowsCode() ? block.tokens : block.words, block.id, block.inputs,
        category, false, !loose);
    frame->clicked = [this, id = block.id] { Select(id); };
    frame->hovered = [this, frame](bool entered) { Hover(frame, entered); };
    frame->doubleClicked = [this, id = block.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    frame->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(frame, &QWidget::customContextMenuRequested, frame,
        [this, frame, id = block.id, parent, index, container, note = block.note, loose,
            declared = block.templateId == "variable.let" ? DeclaredName(block) : std::string{}](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(frame);
            if (loose)
            {
                // It does not run: it can be copied, seen in C# or thrown away.
                auto* copy = menu.addAction(QStringLiteral("Copy"));
                auto* show = menu.addAction(QStringLiteral("Show in C#"));
                menu.addSeparator();
                auto* remove = menu.addAction(QStringLiteral("Delete"));
                const auto* chosen = menu.exec(frame->mapToGlobal(point));
                if (chosen == copy) CopyBlock(id);
                else if (chosen == show && lineActivated_) lineActivated_(line);
                else if (chosen == remove)
                    QTimer::singleShot(0, this, [this, id] { (void)Apply({.kind = "delete", .blockId = id}); });
                return;
            }
            auto* up = menu.addAction(QStringLiteral("Move up"));
            up->setEnabled(index > 0);
            auto* down = menu.addAction(QStringLiteral("Move down"));
            auto* duplicate = menu.addAction(QStringLiteral("Duplicate"));
            auto* copy = menu.addAction(QStringLiteral("Copy"));
            auto* paste = menu.addAction(QStringLiteral("Paste after"));
            paste->setEnabled(!QApplication::clipboard()->text().trimmed().isEmpty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            menu.addSeparator();
            auto* editNote =
                menu.addAction(note.empty() ? QStringLiteral("Add note...") : QStringLiteral("Edit note..."));
            QAction* removeNote = note.empty() ? nullptr : menu.addAction(QStringLiteral("Remove note"));
            menu.addSeparator();
            auto* wrapIf = menu.addAction(QStringLiteral("Put inside if"));
            auto* wrapRepeat = menu.addAction(QStringLiteral("Put inside repeat"));
            auto* unwrap = menu.addAction(QStringLiteral("Take blocks out"));
            unwrap->setEnabled(container);
            auto* extract = menu.addAction(QStringLiteral("Move into a function..."));
            QAction* rename = nullptr;
            if (!declared.empty()) rename = menu.addAction(QStringLiteral("Rename variable..."));
            menu.addSeparator();
            auto* remove = menu.addAction(QStringLiteral("Delete"));
            const auto* chosen = menu.exec(frame->mapToGlobal(point));
            std::optional<BehaviorBlockOperation> operation;
            if (chosen == up) operation = BehaviorBlockOperation{.kind = "move", .blockId = id, .parentId = parent, .index = index - 1};
            else if (chosen == down) operation = BehaviorBlockOperation{.kind = "move", .blockId = id, .parentId = parent, .index = index + 1};
            else if (chosen == duplicate) operation = BehaviorBlockOperation{.kind = "duplicate", .blockId = id};
            else if (chosen == wrapIf) operation = BehaviorBlockOperation{.kind = "wrap", .blockId = id, .templateId = "control.if"};
            else if (chosen == wrapRepeat)
                operation = BehaviorBlockOperation{.kind = "wrap", .blockId = id, .templateId = "control.repeat"};
            else if (chosen == unwrap) operation = BehaviorBlockOperation{.kind = "unwrap", .blockId = id};
            else if (chosen == remove) operation = BehaviorBlockOperation{.kind = "delete", .blockId = id};
            else if (rename != nullptr && chosen == rename) RenameBlock(id, declared);
            else if (chosen == extract) ExtractBlock(id);
            else if (chosen == show && lineActivated_) lineActivated_(line);
            else if (chosen == copy) CopyBlock(id);
            else if (chosen == paste)
                QTimer::singleShot(0, this, [this, parent, index] { (void)PasteClipboard(parent, index + 1); });
            else if (chosen == editNote) EditNote(id, note);
            else if (removeNote != nullptr && chosen == removeNote)
                operation = BehaviorBlockOperation{.kind = "setNote", .blockId = id};
            if (operation) QTimer::singleShot(0, this, [this, operation = *operation] { (void)Apply(operation); });
        });
    holderLayout->addWidget(frame, 0, Qt::AlignLeft);
    if (!container) return holder;

    for (std::size_t bodyIndex = 0; bodyIndex < block.bodies.size(); ++bodyIndex)
    {
        const auto& body = block.bodies[bodyIndex];
        if (bodyIndex > 0)
        {
            const auto middleLook = LookFor(theme_, category, Part::Middle);
            auto* middle = new BlockFrame(holder, middleLook, chrome.accent, {},
                [this, id = body.id](const QMimeData& mime)
                { DropAt(id, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
            middle->setObjectName(QStringLiteral("SagaBlockMiddle"));
            middle->setProperty("blockId", QString::fromStdString(body.id));
            auto* middleRow = new QHBoxLayout(middle);
            middleRow->setContentsMargins(middleLook.padLeft, 0, middleLook.padRight, middleLook.notch ? 6 : 0);
            middleRow->setSpacing(0);
            AddTokens(middleRow, middle, {{"kw", body.label.empty() ? std::string("otherwise") : body.label, -1}}, body.id, {},
                category, false, false);
            middle->clicked = [this, id = body.id] { Select(id); };
            holderLayout->addWidget(middle, 0, Qt::AlignLeft);
        }
        holderLayout->addWidget(BuildBody(block, body, holder), 0, Qt::AlignLeft);
    }
    auto* foot = new StripWidget(holder, FootFor(theme_, category));
    foot->setFixedSize(Z(150), Z(14));
    holderLayout->addWidget(foot, 0, Qt::AlignLeft);
    return holder;
}

QWidget* BehaviorBlocksCanvas::BuildBody(const BehaviorBlock& block, const BehaviorBlockBody& body, QWidget* parent)
{
    const auto chrome = ChromeFor(theme_);
    const int category = CategoryOf(block.category);
    auto* row = new QWidget(parent);
    row->setObjectName(QString::fromStdString("saga.blocks.body." + body.id));
    auto* rowLayout = new QHBoxLayout(row);
    rowLayout->setContentsMargins(0, 0, 0, 0);
    rowLayout->setSpacing(0);
    auto* arm = new StripWidget(row, ArmFor(theme_, category));
    arm->setFixedWidth(Z(16));
    arm->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Minimum);
    rowLayout->addWidget(arm);
    auto* inner = new QWidget(row);
    auto* innerLayout = new QVBoxLayout(inner);
    innerLayout->setContentsMargins(chrome.inner);
    innerLayout->setSpacing(chrome.gap);
    for (const auto& child : body.blocks) innerLayout->addWidget(BuildBlock(child), 0, Qt::AlignLeft);
    innerLayout->addWidget(new DropZone(inner, body.blocks.empty(), chrome.accent, chrome.muted,
        [this, id = body.id, count = static_cast<int>(body.blocks.size())](const QMimeData& mime)
        { DropAt(id, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    rowLayout->addWidget(inner, 0, Qt::AlignLeft | Qt::AlignTop);
    return row;
}

void BehaviorBlocksCanvas::ShowSelection()
{
    for (auto* frame : findChildren<QFrame*>())
    {
        const auto id = frame->property("blockId");
        if (!id.isValid()) continue;
        const bool selected = !selected_.empty() && id.toString().toStdString() == selected_;
        if (frame->property("sagaSelected").toBool() == selected) continue;
        frame->setProperty("sagaSelected", selected);
        frame->update();
    }
    FollowEventPicker();
    ShowCodeLines();
    const auto first = LinesOf(selected_).first;
    if (first > 0 && static_cast<int>(first) <= code_->blockCount() && !code_->hasFocus())
    {
        movingCodeCursor_ = true;
        code_->setTextCursor(QTextCursor(code_->document()->findBlockByNumber(static_cast<int>(first) - 1)));
        code_->centerCursor();
        code_->horizontalScrollBar()->setValue(0);
        movingCodeCursor_ = false;
    }
}

std::pair<std::uint32_t, std::uint32_t> BehaviorBlocksCanvas::LinesOf(const std::string& id) const
{
    if (id.empty()) return {0, 0};
    if (const auto* block = FindBehaviorBlock(projection_, id))
        return {block->startLine, std::max(block->startLine, block->endLine)};
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& event : type.events)
            if (event.id == id) return {event.startLine, event.startLine};
        for (const auto& variable : type.variables)
            if (variable.id == id) return {variable.startLine, std::max(variable.startLine, variable.endLine)};
        // A loose stack: its marking line down to its last block's line.
        for (const auto& stack : type.loose)
            if (stack.id == id)
                return {stack.startLine,
                    stack.blocks.empty() ? stack.startLine : std::max(stack.startLine, stack.blocks.back().endLine)};
    }
    return {0, 0};
}

void BehaviorBlocksCanvas::ShowCodeLines()
{
    const auto chrome = ChromeFor(theme_);
    QList<QTextEdit::ExtraSelection> selections;
    const auto mark = [&](std::pair<std::uint32_t, std::uint32_t> lines, int alpha)
    {
        if (lines.first == 0) return;
        auto color = chrome.accent;
        color.setAlpha(alpha);
        for (auto line = lines.first; line <= lines.second && static_cast<int>(line) <= code_->blockCount(); ++line)
        {
            QTextEdit::ExtraSelection selection;
            selection.cursor = QTextCursor(code_->document()->findBlockByNumber(static_cast<int>(line) - 1));
            selection.format.setBackground(color);
            selection.format.setProperty(QTextFormat::FullWidthSelection, true);
            selections.push_back(selection);
        }
    };
    const auto chosen = LinesOf(selected_);
    const auto pointed = hovered_ == selected_ ? std::pair<std::uint32_t, std::uint32_t>{0, 0} : LinesOf(hovered_);
    // The pointed-at block is a lighter preview; the chosen one is plain to see.
    mark(pointed, chrome.dark ? 50 : 34);
    mark(chosen, chrome.dark ? 110 : 78);
    // The value being typed in a block is boxed in its line, so its source is plain.
    if (const auto span = ChosenValueSpan())
    {
        QTextEdit::ExtraSelection selection;
        selection.cursor = QTextCursor(code_->document());
        selection.cursor.setPosition(span->first);
        selection.cursor.setPosition(span->first + span->second, QTextCursor::KeepAnchor);
        selection.format.setBackground(chrome.accent);
        selection.format.setForeground(QColor(Qt::white));
        selections.push_back(selection);
    }
    code_->setExtraSelections(selections);

    if (chosen.first == 0 || static_cast<int>(chosen.first) > code_->blockCount())
    {
        footerNote_->clear();
        footerNote_->setVisible(false);
        return;
    }
    footerNote_->setText(chosen.first == chosen.second
        ? QStringLiteral("Line %1 comes from this block").arg(chosen.first)
        : QStringLiteral("Lines %1 to %2 come from this block").arg(chosen.first).arg(chosen.second));
    footerNote_->setToolTip(footerNote_->text());
    footerNote_->setVisible(true);
}

QString BehaviorBlocksCanvas::ChosenPlace() const
{
    const auto lines = LinesOf(selected_);
    if (selected_.empty() || lines.first == 0) return {};
    QString where;
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& event : type.events)
            if (selected_ == event.id || selected_.rfind(event.id + "/", 0) == 0)
                where = QString::fromStdString(event.event.empty() ? event.label : event.event);
        for (const auto& variable : type.variables)
            if (selected_ == variable.id) where = QString::fromStdString(variable.name);
    }
    QStringList parts;
    if (!sourceName_.isEmpty()) parts << sourceName_;
    if (!where.isEmpty()) parts << where;
    parts << QStringLiteral("Line %1").arg(lines.first);
    return parts.join(QStringLiteral(" / "));
}

std::optional<std::pair<int, int>> BehaviorBlocksCanvas::ChosenValueSpan() const
{
    if (codeSlotOwner_.empty() || codeSlotIndex_ < 0) return std::nullopt;
    // The value as the projection has it, and which of the block's equal values it is.
    const std::vector<BehaviorBlockSlot>* inputs = nullptr;
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    if (const auto* block = FindBehaviorBlock(projection_, codeSlotOwner_))
    {
        inputs = &block->inputs;
        first = block->startLine;
        // A container's own values are on its first line, not in its body.
        last = block->container ? block->startLine : std::max(block->startLine, block->endLine);
    }
    for (const auto& type : projection_.behaviors)
        for (const auto& variable : type.variables)
            if (variable.id == codeSlotOwner_)
            {
                inputs = &variable.inputs;
                first = variable.startLine;
                last = std::max(variable.startLine, variable.endLine);
            }
    if (!inputs || codeSlotIndex_ >= static_cast<int>(inputs->size()) || first == 0) return std::nullopt;
    const auto value = QString::fromStdString((*inputs)[static_cast<std::size_t>(codeSlotIndex_)].value).trimmed();
    if (value.isEmpty()) return std::nullopt;
    int ordinal = 0;
    int equal = 0;
    for (int index = 0; index < static_cast<int>(inputs->size()); ++index)
        if (QString::fromStdString((*inputs)[static_cast<std::size_t>(index)].value).trimmed() == value)
        {
            if (index < codeSlotIndex_) ++ordinal;
            ++equal;
        }
    // Every place the value stands alone in the block's lines.
    const auto alone = [](QChar c) { return !(c.isLetterOrNumber() || c == QLatin1Char('_') || c == QLatin1Char('.')); };
    std::vector<int> found;
    for (auto line = first; line <= last && static_cast<int>(line) <= code_->blockCount(); ++line)
    {
        const auto block = code_->document()->findBlockByNumber(static_cast<int>(line) - 1);
        const auto text = block.text();
        for (int at = text.indexOf(value); at >= 0; at = text.indexOf(value, at + 1))
        {
            const bool startsAlone = at == 0 || alone(text[at - 1]);
            const int end = at + static_cast<int>(value.size());
            const bool endsAlone = end >= text.size() || alone(text[end]);
            if (startsAlone && endsAlone) found.push_back(block.position() + at);
        }
    }
    // Only a safe match is shown: as many places in the code as the block has equal values.
    if (static_cast<int>(found.size()) != equal) return std::nullopt;
    return std::pair<int, int>{found[static_cast<std::size_t>(ordinal)], static_cast<int>(value.size())};
}

void BehaviorBlocksCanvas::SelectAtLine(int line)
{
    for (const auto& type : projection_.behaviors)
    {
        for (const auto& variable : type.variables)
            if (line >= static_cast<int>(variable.startLine) && line <= static_cast<int>(variable.endLine))
                return Select(variable.id);
        for (const auto& event : type.events)
            if (const auto* block = BlockAtLine(event.blocks, line)) return Select(block->id);
        for (const auto& event : type.events)
            if (line == static_cast<int>(event.startLine)) return Select(event.id);
    }
}

} // namespace SagaEditor
