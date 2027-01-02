// SPDX-License-Identifier: MPL-2.0
#include "BlockNamePicker.h"

#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/Panels/BehaviorBlocksCanvasLook.h"
#include "SoundPreview.h"

#include <QCoreApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QScreen>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <utility>

namespace SagaEditor
{
using namespace BehaviorBlocksCanvasDetail;

namespace
{
constexpr int kNameRole = Qt::UserRole;       ///< What the box would hold.
constexpr int kSearchRole = Qt::UserRole + 1; ///< What the search looks in.
constexpr int kPictureSize = 120;

/// "Front Door" and, quieter, "front-door": what a creator looks for first.
QString RowText(BlockNameKind kind, const BlockName& name)
{
    const auto text = QString::fromStdString(name.name);
    const auto label = QString::fromStdString(name.label);
    const auto note = QString::fromStdString(name.note);
    QString row = kind == BlockNameKind::Object && !label.isEmpty() ? label : text;
    const auto second = !note.isEmpty() ? note : label.isEmpty() ? QString{} : row == label ? text : label;
    return second.isEmpty() ? row : row + QStringLiteral("   \u00B7   ") + second;
}

QString NothingText(BlockNameKind kind)
{
    switch (kind)
    {
    case BlockNameKind::Object: return QStringLiteral("The open scene has no objects yet.");
    case BlockNameKind::Animation: return QStringLiteral("No sprite in the open scene has an animation yet.");
    case BlockNameKind::Sound: return QStringLiteral("Drop a sound file on the scene to add your own.");
    default: return QStringLiteral("There is nothing to choose yet.");
    }
}
} // namespace

BlockNamePicker::BlockNamePicker(BlockTheme theme, BlockNameKind kind, BlockNameSource source,
                                 const std::string& current, std::function<void(const std::string&)> picked,
                                 QWidget* parent)
    : QFrame(parent, Qt::Popup), kind_(kind), source_(std::move(source)), picked_(std::move(picked))
{
    setObjectName(QStringLiteral("SagaBlocksNamePicker"));
    setAttribute(Qt::WA_DeleteOnClose);
    const auto word = QString::fromLatin1(BlockNameWord(kind));
    setAccessibleName(QStringLiteral("Choose a name: %1").arg(word));
    const auto chrome = ChromeFor(theme);
    setStyleSheet(QStringLiteral(
        "QFrame#SagaBlocksNamePicker { background: %1; border: 1px solid %2; }"
        " QLineEdit { background: %1; color: %3; border: none; border-bottom: 1px solid %2; padding: 8px 10px; }"
        " QListWidget { background: %1; color: %3; border: none; outline: none; }"
        " QListWidget::item { padding: 5px 10px; border: none; }"
        " QListWidget::item:selected { background: %2; color: %3; }"
        " QLabel { color: %4; background: transparent; border: none; }"
        " QToolButton { background: transparent; border: none; }")
        .arg(chrome.panel.name(), chrome.border.name(), chrome.text.name(), chrome.muted.name()));
    ink_ = chrome.text.name();
    auto* column = new QVBoxLayout(this);
    column->setContentsMargins(1, 1, 1, 1);
    column->setSpacing(0);
    search_ = new QLineEdit(this);
    search_->setObjectName(QStringLiteral("SagaBlocksNameSearch"));
    search_->setAccessibleName(QStringLiteral("Search"));
    search_->setPlaceholderText(QStringLiteral("Search"));
    search_->setFont(SansFont(13, 400));
    search_->installEventFilter(this);
    column->addWidget(search_);
    list_ = new QListWidget(this);
    list_->setObjectName(QStringLiteral("SagaBlocksNameList"));
    list_->setAccessibleName(QStringLiteral("Names"));
    list_->setFont(SansFont(13, 400));
    list_->setFocusPolicy(Qt::NoFocus);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    list_->setTextElideMode(Qt::ElideRight);
    column->addWidget(list_, 1);
    picture_ = new QLabel(this);
    picture_->setObjectName(QStringLiteral("SagaBlocksNamePicture"));
    picture_->setAlignment(Qt::AlignCenter);
    picture_->setFixedHeight(kPictureSize + 16);
    picture_->hide();
    column->addWidget(picture_);
    note_ = new QLabel(this);
    note_->setObjectName(QStringLiteral("SagaBlocksNameNote"));
    note_->setFont(SansFont(12, 400));
    note_->setTextFormat(Qt::PlainText);
    note_->setWordWrap(true);
    note_->setContentsMargins(10, 8, 10, 8);
    note_->hide();
    column->addWidget(note_);

    Fill(current);
    setFixedWidth(300);
    int rows = 0;
    for (int row = 0; row < std::min(list_->count(), 9); ++row) rows += list_->sizeHintForRow(row);
    list_->setFixedHeight(std::max(rows + 2, 2));

    QObject::connect(search_, &QLineEdit::textChanged, this, [this](const QString& text) { Filter(text); });
    QObject::connect(list_, &QListWidget::currentRowChanged, this, [this](int row) { Preview(row); });
    QObject::connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { Pick(item); });
    if (kind_ != BlockNameKind::Sound)
    {
        // The pointer shows what it is over; a sound waits for its button.
        list_->setMouseTracking(true);
        QObject::connect(list_, &QListWidget::itemEntered, this,
            [this](QListWidgetItem* item) { list_->setCurrentItem(item); });
    }
    QObject::connect(&clock_, &QTimer::timeout, this, [this]
    {
        const auto& clip = names_[static_cast<std::size_t>(previewed_)];
        if (frame_ + 1 < clip.frames.size()) ++frame_;
        else if (clip.frames.size() > 1) frame_ = 0;
        ShowFrame();
    });
}

BlockNamePicker::~BlockNamePicker()
{
    clock_.stop();
    if (kind_ == BlockNameKind::Object && source_.pointAt) source_.pointAt({});
}

void BlockNamePicker::Fill(const std::string& current)
{
    if (source_.names) names_ = source_.names(kind_);
    std::erase_if(names_, [](const BlockName& name) { return !name.offered; });
    int chosen = -1;
    for (const auto& name : names_)
    {
        const auto text = RowText(kind_, name);
        auto* item = new QListWidgetItem(list_);
        item->setData(kNameRole, QString::fromStdString(name.name));
        item->setData(kSearchRole, text);
        item->setData(Qt::AccessibleTextRole, text);
        if (kind_ == BlockNameKind::Sound) AddListenButton(item, name);
        else item->setText(text);
        if (name.name == current) chosen = list_->row(item);
    }
    if (chosen >= 0)
    {
        list_->setCurrentRow(chosen);
        list_->scrollToItem(list_->item(chosen), QAbstractItemView::PositionAtCenter);
    }
    if (names_.empty())
    {
        note_->setText(NothingText(kind_));
        note_->show();
    }
}

void BlockNamePicker::AddListenButton(QListWidgetItem* item, const BlockName& name)
{
    auto* row = new QWidget(list_);
    auto* across = new QHBoxLayout(row);
    across->setContentsMargins(6, 2, 10, 2);
    across->setSpacing(6);
    auto* listen = new QToolButton(row);
    listen->setObjectName(QStringLiteral("SagaBlocksNameListen"));
    listen->setProperty("sagaName", QString::fromStdString(name.name));
    listen->setIcon(MakeEditorIcon(EditorIcon::Play));
    listen->setFocusPolicy(Qt::NoFocus);
    listen->setCursor(Qt::PointingHandCursor);
    listen->setToolTip(QStringLiteral("Listen"));
    listen->setAccessibleName(QStringLiteral("Listen to %1").arg(QString::fromStdString(name.name)));
    QObject::connect(listen, &QToolButton::clicked, this, [this, item, sound = name.name]
    {
        list_->setCurrentItem(item);
        Listen(sound);
    });
    across->addWidget(listen);
    auto* text = new QLabel(RowText(kind_, name), row);
    text->setTextFormat(Qt::PlainText);
    text->setFont(list_->font());
    // The label lets a click through to its row, which picks it.
    text->setAttribute(Qt::WA_TransparentForMouseEvents);
    text->setStyleSheet(QStringLiteral("color: %1;").arg(ink_));
    across->addWidget(text, 1);
    item->setSizeHint(QSize(0, std::max(30, row->sizeHint().height())));
    list_->setItemWidget(item, row);
}

void BlockNamePicker::Filter(const QString& text)
{
    int first = -1;
    for (int row = 0; row < list_->count(); ++row)
    {
        auto* item = list_->item(row);
        const bool match = item->data(kSearchRole).toString().contains(text.trimmed(), Qt::CaseInsensitive);
        item->setHidden(!match);
        if (match && first < 0) first = row;
    }
    list_->setCurrentRow(first);
    if (names_.empty()) return;
    note_->setVisible(first < 0);
    if (first < 0)
        note_->setText(QStringLiteral("No %1 has this in its name.").arg(QString::fromLatin1(BlockNameWord(kind_))));
}

void BlockNamePicker::Preview(int row)
{
    clock_.stop();
    frames_.clear();
    frame_ = 0;
    previewed_ = row;
    if (row < 0 || row >= static_cast<int>(names_.size()))
    {
        previewed_ = -1;
        if (kind_ == BlockNameKind::Object && source_.pointAt) source_.pointAt({});
        picture_->clear();
        return;
    }
    const auto& name = names_[static_cast<std::size_t>(row)];
    if (kind_ == BlockNameKind::Object && source_.pointAt) source_.pointAt(name.name);
    if (kind_ != BlockNameKind::Animation || !source_.picture || name.frames.empty()) return;
    frames_.resize(name.frames.size());
    ShowFrame();
    if (name.frames.size() > 1 && name.framesPerSecond > 0)
        clock_.start(std::max(8, static_cast<int>(1000.0 / name.framesPerSecond)));
}

void BlockNamePicker::ShowFrame()
{
    if (previewed_ < 0 || frame_ >= frames_.size()) return;
    auto& shown = frames_[frame_];
    if (shown.isNull())
        shown = source_.picture(names_[static_cast<std::size_t>(previewed_)].frames[frame_], kPictureSize);
    if (shown.isNull())
    {
        // Its pictures can't be read: the name is still there to pick.
        clock_.stop();
        picture_->clear();
        return;
    }
    picture_->setPixmap(shown);
    if (!picture_->isVisibleTo(this))
    {
        picture_->show();
        adjustSize();
    }
}

void BlockNamePicker::Listen(const std::string& name)
{
    if (sound_ && sound_->Playing() == name)
    {
        sound_->Stop();
        return;
    }
    const auto bank = source_.soundBank ? source_.soundBank(name) : std::nullopt;
    if (!bank)
    {
        ShowSounds(QStringLiteral("This sound's file could not be found."));
        return;
    }
    if (!sound_)
    {
        sound_ = std::make_unique<SoundPreview>();
        sound_->SetChanged([this](const QString& problem) { ShowSounds(problem); });
    }
    sound_->Play(*bank, name);
}

void BlockNamePicker::ShowSounds(const QString& problem)
{
    const auto playing = sound_ ? QString::fromStdString(sound_->Playing()) : QString{};
    for (auto* listen : list_->findChildren<QToolButton*>(QStringLiteral("SagaBlocksNameListen")))
    {
        const bool on = !playing.isEmpty() && listen->property("sagaName").toString() == playing;
        listen->setIcon(MakeEditorIcon(on ? EditorIcon::Stop : EditorIcon::Play));
        listen->setToolTip(on ? QStringLiteral("Stop") : QStringLiteral("Listen"));
    }
    note_->setText(problem);
    note_->setVisible(!problem.isEmpty());
    adjustSize();
}

void BlockNamePicker::Pick(QListWidgetItem* item)
{
    if (!item || item->isHidden() || !picked_) return;
    const auto picked = std::exchange(picked_, {});
    const auto name = item->data(kNameRole).toString().toStdString();
    close();
    picked(name);
}

void BlockNamePicker::ShowUnder(const QWidget& box)
{
    adjustSize();
    QPoint at = box.mapToGlobal(QPoint(0, box.height() + 4));
    if (const auto* screen = box.screen())
    {
        // An animation's picture makes the list taller once it is shown.
        const int needed = height() + (kind_ == BlockNameKind::Animation ? kPictureSize + 16 : 0);
        const auto area = screen->availableGeometry();
        if (at.y() + needed > area.bottom()) at.setY(std::max(area.top(), box.mapToGlobal(QPoint()).y() - needed - 4));
        at.setX(std::clamp(at.x(), area.left(), std::max(area.left(), area.right() - width())));
    }
    move(at);
    show();
    search_->setFocus();
    Preview(list_->currentRow());
}

bool BlockNamePicker::event(QEvent* event)
{
    // The blocks behind the list have a shortcut on Escape that reaches their
    // children too; without this it runs and the list stays open.
    if (event->type() == QEvent::ShortcutOverride && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
    {
        event->accept();
        return true;
    }
    return QFrame::event(event);
}

bool BlockNamePicker::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == search_ && event->type() == QEvent::KeyPress)
    {
        const auto* key = static_cast<QKeyEvent*>(event);
        switch (key->key())
        {
        case Qt::Key_Up:
        case Qt::Key_Down:
        case Qt::Key_PageUp:
        case Qt::Key_PageDown:
            QCoreApplication::sendEvent(list_, event);
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            Pick(list_->currentItem());
            return true;
        default: break;
        }
    }
    return QFrame::eventFilter(watched, event);
}

void BlockNamePicker::keyPressEvent(QKeyEvent* event)
{
    if (event->key() == Qt::Key_Escape) close();
    else QFrame::keyPressEvent(event);
}

} // namespace SagaEditor
