// SPDX-License-Identifier: MPL-2.0
/// @file BehaviorBlocksCanvasStacks.cpp
/// @brief The block canvas: rebuilding the event stacks, and stacks that are
///        not under an event.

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

/// Sets the zoom for what is built while it lives.
class ZoomScope
{
public:
    explicit ZoomScope(double zoom) : saved_(gBlockZoom) { gBlockZoom = zoom; }
    ~ZoomScope() { gBlockZoom = saved_; }
    ZoomScope(const ZoomScope&) = delete;
    ZoomScope& operator=(const ZoomScope&) = delete;

private:
    double saved_;
};

/// What a stack on the canvas shows (see Print), kept on its widget so the
/// next build can tell whether it changed.
constexpr const char* kStackPrint = "sagaStackPrint";

} // namespace

void BehaviorBlocksCanvas::Rebuild()
{
    const int scroll = eventsScroll_->verticalScrollBar()->value();
    const int across = eventsScroll_->horizontalScrollBar()->value();
    // Nothing is painted until the new blocks are in place and the view is
    // back where it was, so a change never shows a half-built canvas.
    if (frozen_++ == 0) setUpdatesEnabled(false);
    ApplyChrome();
    BuildChips();
    BuildPalette();
    FillEventPicker();
    // The stacks are built at the canvas's zoom; the palette and the panels keep their size.
    const ZoomScope zoom(zoom_);
    // A stack that shows what it showed before is kept as it is; only the
    // stacks that changed are built again.
    std::map<QString, QWidget*> kept;
    while (auto* item = eventsLayout_->takeAt(0))
    {
        auto* widget = item->widget();
        if (auto* child = item->layout()) ClearLayout(child);
        delete item;
        if (!widget) continue;
        if (widget->property(kStackPrint).isValid())
        {
            kept[widget->objectName()] = widget;
            continue;
        }
        widget->hide();
        widget->setParent(nullptr);
        widget->deleteLater();
    }
    eventsLayout_->setContentsMargins(Z(22), Z(22), Z(22), Z(22));
    eventsLayout_->setSpacing(Z(18));
    const auto chrome = ChromeFor(theme_);
    // What every stack is drawn with besides its own blocks.
    std::string around = libraryPrint_;
    Print(around, static_cast<long long>(theme_));
    Print(around, static_cast<long long>(depth_));
    Print(around, static_cast<long long>(codePlacement_));
    Print(around, static_cast<long long>(std::lround(zoom_ * 1000)));
    Print(around, sideList_);
    Print(around, valuePanelEnabled_);
    Print(around, twoD_);
    Print(around, static_cast<bool>(stackLetGoOutside_));
    Print(around, static_cast<bool>(watch_));
    for (const auto& key : watched_) Print(around, key);
    Print(around, "|numbers");
    for (const auto& name : gameNumbers_) Print(around, name);
    const auto stack = [&](const QString& name, const std::string& print, const std::string& id,
                           const std::function<QWidget*()>& build)
    {
        QWidget* section = nullptr;
        const bool touched = std::any_of(touched_.begin(), touched_.end(), [&id](const std::string& edited)
        { return edited == id || edited.starts_with(id + "/"); });
        if (const auto found = kept.find(name); found != kept.end())
        {
            if (!touched && found->second->property(kStackPrint).toByteArray() == QByteArray::fromStdString(print))
                section = found->second;
            else
            {
                found->second->hide();
                found->second->setParent(nullptr);
                found->second->deleteLater();
            }
            kept.erase(found);
        }
        if (section)
        {
            // Where the creator left it, at the zoom it is drawn at.
            if (const auto place = positions_.find(id); place != positions_.end())
                section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
            else section->setProperty(kFreePosition, QVariant());
        }
        else
        {
            section = build();
            section->setProperty(kStackPrint, QByteArray::fromStdString(print));
        }
        eventsLayout_->addWidget(section);
    };
    BuildObjectScripts();
    for (const auto& type : projection_.behaviors)
    {
        const bool words = !ShowsCode();
        auto* title = new QLabel(words ? ReadableName(type.type) : QString::fromStdString(type.type), events_);
        if (title->text() != QString::fromStdString(type.type))
            title->setToolTip(QStringLiteral("In C#: %1").arg(QString::fromStdString(type.type)));
        title->setFont(SansFont(18, 700));
        eventsLayout_->addWidget(title);
        BuildVariables(type, eventsLayout_);
        for (const auto& event : type.events)
        {
            auto print = around;
            Print(print, event);
            stack(QString::fromStdString("saga.blocks.event." + event.id), print, event.id,
                [&] { return BuildEvent(event); });
        }
        // A loose stack's menu lists the type's events to put it under.
        std::string events = around;
        for (const auto& event : type.events)
        {
            Print(events, event.id);
            Print(events, event.event);
            Print(events, event.label);
        }
        for (const auto& loose : type.loose)
        {
            auto print = events;
            Print(print, loose);
            stack(QString::fromStdString("saga.blocks.loose." + loose.id), print, loose.id,
                [&] { return BuildLoose(type, loose); });
        }
        if (!type.missingEvents.empty())
        {
            auto* add = new QToolButton(events_);
            add->setObjectName(QStringLiteral("SagaBlocksTextButton"));
            add->setProperty("action", QString::fromStdString("saga.blocks.add-event." + type.type));
            add->setAccessibleName(QStringLiteral("Add event"));
            add->setText(QStringLiteral("+ Add event"));
            add->setFont(SansFont(12, 500));
            add->setPopupMode(QToolButton::InstantPopup);
            add->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
            auto* menu = new QMenu(add);
            for (const auto& missing : type.missingEvents)
            {
                auto* action = menu->addAction(EventLabel(missing));
                action->setObjectName(QString::fromStdString("saga.blocks.add-event." + type.type + "." + missing));
                QObject::connect(action, &QAction::triggered, this, [this, name = type.type, missing]
                {
                    QTimer::singleShot(0, this, [this, name, missing]
                    { (void)Apply({.kind = "addEvent", .typeName = name, .event = missing}); });
                });
            }
            add->setMenu(menu);
            eventsLayout_->addWidget(add);
        }
        auto* function = new QToolButton(events_);
        function->setObjectName(QStringLiteral("SagaBlocksTextButton"));
        function->setProperty("action", QString::fromStdString("saga.blocks.add-function." + type.type));
        function->setAccessibleName(QStringLiteral("Add function"));
        function->setText(QStringLiteral("+ Add function"));
        function->setFont(SansFont(12, 500));
        QObject::connect(function, &QToolButton::clicked, this, [this, function, name = type.type]
        {
            bool accepted = false;
            const auto text = QInputDialog::getText(function, QStringLiteral("Add function"),
                QStringLiteral("Name of the new function, such as AddScore:"), QLineEdit::Normal, {}, &accepted)
                                  .trimmed();
            if (!accepted || text.isEmpty()) return;
            QTimer::singleShot(0, this, [this, name, text]
            { (void)Apply({.kind = "addFunction", .typeName = name, .name = text.toStdString()}); });
        });
        eventsLayout_->addWidget(function);
    }
    // An object can have many scripts: each one is a C#
    // file of its own, so two "When the game starts" never get in each
    // other's way.
    if (newScript_)
    {
        auto* script = new QToolButton(events_);
        script->setObjectName(QStringLiteral("SagaBlocksTextButton"));
        script->setProperty("action", QStringLiteral("saga.blocks.new-script"));
        script->setAccessibleName(QStringLiteral("New script"));
        script->setText(QStringLiteral("+ New script"));
        script->setToolTip(QStringLiteral("Give this object another script. Each script is a C# file of its own."));
        script->setFont(SansFont(12, 500));
        QObject::connect(script, &QToolButton::clicked, this, [this]
        {
            // Making the script opens it, which draws this canvas again.
            QTimer::singleShot(0, this, [this]
            {
                if (!newScript_) return;
                const auto failure = newScript_();
                if (!failure.empty()) SetStatus(QString::fromStdString(failure));
            });
        });
        eventsLayout_->addWidget(script);
    }
    (void)chrome;
    for (auto& [name, section] : kept)
    {
        section->hide();
        section->setParent(nullptr);
        section->deleteLater();
    }
    touched_.clear();
    if (!selected_.empty() && !FindBehaviorBlock(projection_, selected_))
    {
        bool known = false;
        for (const auto& type : projection_.behaviors)
        {
            for (const auto& event : type.events) known |= event.id == selected_;
            for (const auto& stack : type.loose) known |= stack.id == selected_;
            for (const auto& variable : type.variables) known |= variable.id == selected_;
        }
        if (!known) selected_.clear();
    }
    hovered_.clear();
    ShowSelection();
    QTimer::singleShot(0, this, [this, scroll, across]
    {
        // While the wheel still turns the picture stands in front; the view
        // finds its point under the pointer once the wheel rests.
        const bool zooming = zoomPicture_ && zoomRest_->isActive();
        if (zoomAnchor_ && !zooming)
        {
            // After a zoom the point that was under the pointer comes back under it.
            const auto [content, at] = *zoomAnchor_;
            zoomAnchor_.reset();
            events_->adjustSize();
            eventsScroll_->horizontalScrollBar()->setValue(static_cast<int>(std::lround(content.x() * zoom_)) - at.x());
            eventsScroll_->verticalScrollBar()->setValue(static_cast<int>(std::lround(content.y() * zoom_)) - at.y());
        }
        else
        {
            eventsScroll_->verticalScrollBar()->setValue(scroll);
            eventsScroll_->horizontalScrollBar()->setValue(across);
        }
        // The picture shown while zooming gives way to the blocks at their new size.
        if (zoomPicture_ && !zoomRest_->isActive())
        {
            zoomPicture_->hide();
            zoomPicture_->deleteLater();
            zoomPicture_ = nullptr;
        }
        // Painted once, with the blocks in place and the view where it was.
        if (--frozen_ == 0) setUpdatesEnabled(true);
        // The value panel follows its number into the new blocks, or closes.
        if (valuePanel_ && valuePanel_->isVisible())
        {
            const bool editing = valuePanel_->findChild<QDoubleSpinBox*>()->hasFocus() ||
                valuePanel_->findChild<QSlider*>()->isSliderDown();
            if (!sideList_) HideValuePanel();
            else if (editing) PlaceValuePanel();
            else ShowValuePanel(valueOwner_, valueSlot_);
        }
    });
}

QWidget* BehaviorBlocksCanvas::BuildEvent(const BehaviorBlockEvent& event)
{
    const auto chrome = ChromeFor(theme_);
    auto* section = new QWidget(events_);
    section->setObjectName(QString::fromStdString("saga.blocks.event." + event.id));
    // Places are kept at the blocks' own size and drawn at the zoom.
    if (const auto place = positions_.find(event.id); place != positions_.end())
        section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
    auto* layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(chrome.gap);
    const auto look = LookFor(theme_, kEvents, Part::Hat);
    auto* hat = new BlockFrame(section, look, chrome.accent, {}, [this, parent = event.id](const QMimeData& mime)
    { DropAt(parent, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
    hat->setObjectName(QStringLiteral("SagaBlockHat"));
    hat->setProperty("blockId", QString::fromStdString(event.id));
    hat->setToolTip(QStringLiteral("Click, then click palette blocks to add them here. Double-click to see the C#."));
    auto* row = new QHBoxLayout(hat);
    row->setContentsMargins(look.padLeft, 0, look.padRight, look.notch ? 6 : 0);
    row->setSpacing(0);
    if (look.handle.isValid())
    {
        row->addWidget(new HandleDots(hat, look.handle));
        row->addSpacing(7);
    }
    const auto* picture = BlockIcons::ForEvent(event.event);
    AddMarker(row, hat, look, kEvents, picture, ShowsCode());
    AddIcon(row, hat, picture, PictureColor(look, picture, ShowsCode()));
    // Low depth names the C# method the stack is, such as OnUpdate.
    const auto& hatText = ShowsCode() && !event.event.empty() ? event.event : event.label;
    AddTokens(row, hat, {{ShowsCode() || event.kind == "function" ? "fn" : "w", hatText, -1}}, event.id, {}, kEvents, true, false);
    hat->clicked = [this, id = event.id] { Select(id); };
    hat->hovered = [this, hat](bool entered) { Hover(hat, entered); };
    // Dragging the hat moves the whole stack. Let go on an object outside
    // the canvas, it copies the stack there and goes back where it was.
    auto start = std::make_shared<std::optional<QPoint>>();
    std::string code;
    for (const auto& block : event.blocks)
        code += (code.empty() ? "" : "\n") + (block.text.empty() ? block.code : block.text);
    hat->EnableMoving(
        [this, section, start](QPoint delta)
        {
            if (!*start) *start = section->pos();
            const auto shift = [this, section](QPoint by)
            {
                const QPoint place(std::max(0, section->x() + by.x()), std::max(0, section->y() + by.y()));
                section->setProperty(kFreePosition, place);
                section->move(place);
                section->raise();
                // The canvas grows as the stack goes past its end, so there is always room further out.
                eventsLayout_->invalidate();
            };
            shift(delta);
            ScrollNearEdges(shift);
        },
        [this, section, start, id = event.id, method = event.event, code]
        {
            StopScrollingNearEdges();
            const auto from = std::exchange(*start, std::nullopt);
            const auto global = QCursor::pos();
            if (stackLetGoOutside_ && from && !method.empty() && !code.empty() &&
                !QRect(mapToGlobal(QPoint(0, 0)), size()).contains(global))
            {
                section->setProperty(kFreePosition, *from);
                section->move(*from);
                eventsLayout_->invalidate();
                const auto told = stackLetGoOutside_(global, method, code);
                if (!told.empty()) SetStatus(QString::fromStdString(told));
                return;
            }
            positions_[id] = QPoint(static_cast<int>(std::lround(section->x() / zoom_)),
                static_cast<int>(std::lround(section->y() / zoom_)));
            section->setProperty(kFreePosition, section->pos());
            eventsLayout_->invalidate();
            if (positionsChanged_) positionsChanged_(positions_);
        });
    hat->doubleClicked = [this, id = event.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    hat->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(hat, &QWidget::customContextMenuRequested, hat,
        [this, hat, id = event.id,
            count = static_cast<int>(event.blocks.size())](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(hat);
            auto* paste = menu.addAction(QStringLiteral("Paste at the end"));
            paste->setEnabled(!QApplication::clipboard()->text().trimmed().isEmpty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            const auto* chosen = menu.exec(hat->mapToGlobal(point));
            if (chosen == paste) QTimer::singleShot(0, this, [this, id, count] { (void)PasteClipboard(id, count); });
            else if (chosen == show && lineActivated_) lineActivated_(line);
        });
    layout->addWidget(hat, 0, Qt::AlignLeft);
    for (const auto& block : event.blocks) layout->addWidget(BuildBlock(block), 0, Qt::AlignLeft);
    layout->addWidget(new DropZone(section, event.blocks.empty(), chrome.accent, chrome.muted,
        [this, parent = event.id, count = static_cast<int>(event.blocks.size())](const QMimeData& mime)
        { DropAt(parent, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    return section;
}

QWidget* BehaviorBlocksCanvas::BuildLoose(const BehaviorBlocksType& type, const BehaviorBlockEvent& stack)
{
    const auto chrome = ChromeFor(theme_);
    auto* section = new QWidget(events_);
    section->setObjectName(QString::fromStdString("saga.blocks.loose." + stack.id));
    section->setProperty("looseStack", QString::fromStdString(stack.id));
    if (const auto place = positions_.find(stack.id); place != positions_.end())
        section->setProperty(kFreePosition, QPoint(Z(place->second.x()), Z(place->second.y())));
    auto* layout = new QVBoxLayout(section);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(chrome.gap);

    // No hat: a quiet line over the blocks says why they do not run, and
    // holding it moves the stack, as an event's hat moves its stack.
    auto look = LookFor(theme_, kCode, Part::Middle);
    look.fill = Qt::transparent;
    look.border = QColor();
    look.radius = {};
    look.minHeight = Z(20);
    auto* handle = new BlockFrame(section, look, chrome.accent, {}, [this, parent = stack.id](const QMimeData& mime)
    { DropAt(parent, 0, mime.data(kTemplateMime), mime.data(kBlockMime)); });
    handle->setObjectName(QStringLiteral("SagaBlocksLooseHandle"));
    handle->setProperty("blockId", QString::fromStdString(stack.id));
    handle->setToolTip(QStringLiteral(
        "These blocks have no event on top, so they do not run. They wait in the C# file as // comment lines. "
        "Drag them onto an event to run them."));
    auto* row = new QHBoxLayout(handle);
    row->setContentsMargins(Z(2), 0, Z(8), 0);
    row->setSpacing(Z(6));
    row->addWidget(new HandleDots(handle, chrome.muted));
    auto* caption = new QLabel(QStringLiteral("Not run: no event on top"), handle);
    caption->setObjectName(QStringLiteral("SagaBlocksLooseCaption"));
    caption->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto font = SansFont(11, 500);
    font.setItalic(true);
    caption->setFont(font);
    caption->setStyleSheet(QStringLiteral("color: %1;").arg(chrome.muted.name()));
    row->addWidget(caption);
    handle->clicked = [this, id = stack.id] { Select(id); };
    handle->doubleClicked = [this, id = stack.id] { if (lineActivated_) lineActivated_(LinesOf(id).first); };
    handle->EnableMoving(
        [this, section](QPoint delta)
        {
            const auto shift = [this, section](QPoint by)
            {
                const QPoint place(std::max(0, section->x() + by.x()), std::max(0, section->y() + by.y()));
                section->setProperty(kFreePosition, place);
                section->move(place);
                section->raise();
                eventsLayout_->invalidate();
            };
            shift(delta);
            ScrollNearEdges(shift);
        },
        [this, section, id = stack.id]
        {
            StopScrollingNearEdges();
            // Let go over an event: the blocks go under it and run.
            section->hide();
            const auto* under = QApplication::widgetAt(QCursor::pos());
            section->show();
            for (; under && under != events_; under = under->parentWidget())
                if (under->objectName().startsWith(QStringLiteral("saga.blocks.event.")))
                {
                    const auto eventId = under->objectName().mid(18).toStdString();
                    QTimer::singleShot(0, this, [this, id, eventId] { (void)AttachLoose(id, eventId); });
                    return;
                }
            positions_[id] = QPoint(static_cast<int>(std::lround(section->x() / zoom_)),
                static_cast<int>(std::lround(section->y() / zoom_)));
            section->setProperty(kFreePosition, section->pos());
            eventsLayout_->invalidate();
            if (positionsChanged_) positionsChanged_(positions_);
        });
    handle->setContextMenuPolicy(Qt::CustomContextMenu);
    QObject::connect(handle, &QWidget::customContextMenuRequested, handle,
        [this, handle, id = stack.id, events = type.events](const QPoint& point)
        {
            const auto line = LinesOf(id).first;
            Select(id);
            QMenu menu(handle);
            auto* under = menu.addMenu(QStringLiteral("Put under"));
            under->setObjectName(QStringLiteral("saga.blocks.loose.put-under"));
            std::map<QAction*, std::string> targets;
            for (const auto& event : events)
                targets[under->addAction(ShowsCode() ? QString::fromStdString(event.event) : QString::fromStdString(event.label))] =
                    event.id;
            under->setEnabled(!targets.empty());
            auto* show = menu.addAction(QStringLiteral("Show in C#"));
            menu.addSeparator();
            auto* remove = menu.addAction(QStringLiteral("Delete these blocks"));
            const auto* chosen = menu.exec(handle->mapToGlobal(point));
            if (chosen == show && lineActivated_) lineActivated_(line);
            else if (chosen == remove)
                QTimer::singleShot(0, this, [this, id] { (void)Apply({.kind = "delete", .blockId = id}); });
            else
                for (const auto& [action, eventId] : targets)
                    if (action == chosen)
                        QTimer::singleShot(0, this, [this, id, eventId = eventId] { (void)AttachLoose(id, eventId); });
        });
    layout->addWidget(handle, 0, Qt::AlignLeft);

    looseBuilding_ = true;
    for (const auto& block : stack.blocks) layout->addWidget(BuildBlock(block), 0, Qt::AlignLeft);
    looseBuilding_ = false;
    layout->addWidget(new DropZone(section, stack.blocks.empty(), chrome.accent, chrome.muted,
        [this, parent = stack.id, count = static_cast<int>(stack.blocks.size())](const QMimeData& mime)
        { DropAt(parent, count, mime.data(kTemplateMime), mime.data(kBlockMime)); }), 0, Qt::AlignLeft);
    // The blocks look as they will once they run, a little faded.
    auto* fade = new QGraphicsOpacityEffect(section);
    fade->setOpacity(0.72);
    section->setGraphicsEffect(fade);
    return section;
}

bool BehaviorBlocksCanvas::AttachLoose(const std::string& stackId, const std::string& eventId)
{
    for (const auto& type : projection_.behaviors)
        for (const auto& event : type.events)
            if (event.id == eventId)
                return Apply({.kind = "move", .blockId = stackId, .parentId = eventId,
                    .index = static_cast<int>(event.blocks.size())});
    return false;
}

void BehaviorBlocksCanvas::DropEvent(const std::string& typeName, const std::string& event, QPoint at)
{
    // The new event's stack starts where its hat was let go.
    positions_[typeName + "/" + event] = QPoint(static_cast<int>(std::lround(std::max(0, at.x()) / zoom_)),
        static_cast<int>(std::lround(std::max(0, at.y()) / zoom_)));
    if (positionsChanged_) positionsChanged_(positions_);
    (void)Apply({.kind = "addEvent", .typeName = typeName, .event = event});
}

void BehaviorBlocksCanvas::DropLoose(const QMimeData& mime, QPoint at)
{
    if (projection_.behaviors.empty()) return;
    // The block lands where its picture was let go, not at the pointer.
    at -= ReadPoint(mime, kHoldMime);
    if (mime.hasFormat(QString::fromLatin1(kEventMime)))
    {
        const auto parts = QString::fromUtf8(mime.data(QString::fromLatin1(kEventMime))).split(QLatin1Char('\n'));
        if (parts.size() == 2) DropEvent(parts[0].toStdString(), parts[1].toStdString(), at);
        return;
    }
    const auto blockId = mime.data(kBlockMime).toStdString();
    // A block keeps to its own behavior; a palette block goes to the first one.
    const auto typeName = blockId.empty() ? projection_.behaviors.front().type : blockId.substr(0, blockId.find('/'));
    const auto* type = &projection_.behaviors.front();
    for (const auto& item : projection_.behaviors)
        if (item.type == typeName) type = &item;
    // A loose stack let go on the empty canvas only moves there.
    if (blockId.find("/@loose/") != std::string::npos && std::count(blockId.begin(), blockId.end(), '/') == 2) return;
    int number = 0;
    for (const auto& stack : type->loose)
        number = std::max(number, std::atoi(stack.id.substr(stack.id.rfind('/') + 1).c_str()));
    // The new stack is drawn where the block was let go.
    positions_[type->type + "/@loose/" + std::to_string(number + 1)] =
        QPoint(static_cast<int>(std::lround(std::max(0, at.x()) / zoom_)),
            static_cast<int>(std::lround(std::max(0, at.y()) / zoom_)));
    if (positionsChanged_) positionsChanged_(positions_);
    DropAt(type->type + "/@loose/+", 0, mime.data(kTemplateMime), mime.data(kBlockMime));
}

} // namespace SagaEditor
