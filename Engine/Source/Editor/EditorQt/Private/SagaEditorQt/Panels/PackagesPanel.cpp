// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/PackagesPanel.h"

#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/Packages/PackagesPanelViewModel.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QStyledItemDelegate>
#include <QTabBar>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTextEdit>
#include <QToolButton>
#include <QTreeWidget>
#include <QHeaderView>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <iterator>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{
namespace
{
/// Use short labels for bundled packages and keep unknown IDs discoverable.
struct PackageLook final
{
    QString name;
    QString description;
    EditorIcon icon = EditorIcon::Package;
    QString kind; ///< What it is about, on the right of its row: "Physics".
    QString blocksIn; ///< The Code Box category its blocks show in, when not its kind.
};

PackageLook LookOf(const std::string& packageId)
{
    if (packageId == "com.saga.foldlight")
        return {QStringLiteral("Foldlight"),
            QStringLiteral("Mix models and sprites in one scene. Add Foldlight in Properties "
                           "to set model depth in 2D or face the camera in 3D."),
            EditorIcon::Package, QStringLiteral("Graphics")};
    if (packageId == "com.saga.physics")
        return {QStringLiteral("Physics"),
            QStringLiteral("Make things jump, fall, get pushed and explode."),
            EditorIcon::PackagePhysics, QStringLiteral("Physics")};
    if (packageId == "com.saga.microphone")
        return {QStringLiteral("Microphone"),
            QStringLiteral("React to a clap or let a monster repeat the player's last words."),
            EditorIcon::Sound, QStringLiteral("Audio"), QStringLiteral("Detect and Looks")};
    if (packageId == "com.saga.audio")
        return {QStringLiteral("Audio"),
            QStringLiteral("Music that fades from one tune to the next, volumes for a settings menu, "
                           "sounds heard from nearby and speech over quieter music."),
            EditorIcon::Sound, QStringLiteral("Audio"), QStringLiteral("Looks")};
    if (packageId == "com.saga.windows")
        return {QStringLiteral("Windows"),
            QStringLiteral("Open extra game windows, show different cameras and read each view's desktop position."),
            EditorIcon::Duplicate, QStringLiteral("Graphics"), QStringLiteral("Detect and Looks")};
    if (packageId == "com.saga.webcam")
        return {QStringLiteral("Webcam"),
            QStringLiteral("Show the player's webcam or react to movement and light."),
            EditorIcon::Visible, QStringLiteral("Input"), QStringLiteral("Detect and Looks")};
    if (packageId == "com.saga.camera")
        return {QStringLiteral("Camera"),
            QStringLiteral("Follow the player, shake, zoom and look at things. "
                           "Makes third and first person cameras that stay out of walls."),
            EditorIcon::Camera, QStringLiteral("Graphics"), QStringLiteral("Looks")};
    if (packageId == "com.saga.clone")
        return {QStringLiteral("Clone"),
            QStringLiteral("Make independent copies, form a swarm or leave an echo that repeats your last move. "
                           "For offline games."),
            EditorIcon::Duplicate, QStringLiteral("Gameplay"), QStringLiteral("Game and Motion")};
    if (packageId == "com.saga.time")
        return {QStringLiteral("Time"),
            QStringLiteral("Slow down, speed up, pause or freeze the game. Menus and sound keep working."),
            EditorIcon::Pause, QStringLiteral("Gameplay"), QStringLiteral("Control")};
    if (packageId == "com.saga.tween")
        return {QStringLiteral("Tween"),
            QStringLiteral("Move, turn, scale and fade objects over time. Smooth the motion, "
                           "play it back and forth or repeat it."),
            EditorIcon::Animation, QStringLiteral("Animation"), QStringLiteral("Motion and Looks")};
    if (packageId == "com.saga.animation")
        return {QStringLiteral("Animation"),
            QStringLiteral("Bring characters to life: play the animations their models came with, "
                           "change softly between them and know when one has ended."),
            EditorIcon::Character, QStringLiteral("Animation"), QStringLiteral("Looks")};
    if (packageId == "com.saga.subscene")
        return {QStringLiteral("Subscene"),
            QStringLiteral("Play another scene inside this one, such as a game on an arcade machine, and steer it "
                           "from outside with messages, numbers and a speed of its own."),
            EditorIcon::World, QStringLiteral("Gameplay"), QStringLiteral("Game")};
    if (packageId == "com.saga.graphics")
        return {QStringLiteral("Graphics"),
            QStringLiteral("Fog, sky, light, colors, focus and a look of its own for each place in a 3D scene. "
                           "Also the quality and full screen choices of a settings menu."),
            EditorIcon::Light, QStringLiteral("Graphics"), QStringLiteral("Looks")};
    if (packageId == "com.saga.math")
        return {QStringLiteral("Math"),
            QStringLiteral("Easing curves, smooth noise, random numbers from a seed and paths through points. "
                           "Other packages build on it, and C# scripts can use it directly."),
            EditorIcon::Package, QStringLiteral("Library")};
    if (packageId == "com.saga.http")
        return {QStringLiteral("HTTP"),
            QStringLiteral("Send requests and track replies by name. "
                           "Add JSON for documents or Save to upload and download files."),
            EditorIcon::Server, QStringLiteral("Network"), QStringLiteral("Game")};
    if (packageId == "com.saga.json")
        return {QStringLiteral("JSON"),
            QStringLiteral("Build and read JSON objects and lists for inventories, dialogue and levels. "
                           "Add Save & Load to keep them in files."),
            EditorIcon::Text, QStringLiteral("Data"), QStringLiteral("Variables")};
    if (packageId == "com.saga.save")
        return {QStringLiteral("Save & Load"),
            QStringLiteral("Keep progress in slots or save files by name. Write text, bytes "
                           "and, with the JSON package, whole JSON documents."),
            EditorIcon::Save, QStringLiteral("Gameplay"), QStringLiteral("Game")};
    if (packageId == "com.saga.net")
        return {QStringLiteral("Multiplayer"),
            QStringLiteral("Play with friends: players join, own things and "
                           "send each other messages."),
            EditorIcon::Client, QStringLiteral("Multiplayer"), QStringLiteral("Game")};
    if (packageId == "com.saga.ui")
        return {QStringLiteral("UI"),
            QStringLiteral("Show titles, scores, bars, buttons, a menu, a countdown and "
                           "a talk box on the game screen without making a UI file."),
            EditorIcon::UserInterface, QStringLiteral("UI"), QStringLiteral("Looks")};
    if (packageId == "com.saga.gameplay.foundation")
        return {QStringLiteral("Game basics"),
            QStringLiteral("Move, show, score and wait: the blocks every game "
                           "starts with."),
            EditorIcon::BlockBehavior, QStringLiteral("Gameplay")};
    // com.example.tools → "Tools".
    const auto dot = packageId.find_last_of('.');
    auto name = QString::fromStdString(
        dot == std::string::npos ? packageId : packageId.substr(dot + 1));
    if (!name.isEmpty()) name[0] = name[0].toUpper();
    return {name, QString::fromStdString(packageId), EditorIcon::Package, {}};
}

/// A code package names and describes itself; a built-in uses Saga's words.
PackageLook LookOf(const PackagesPanelRow& row)
{
    auto look = LookOf(row.packageId);
    if (row.trust == "ProjectLocalCode" && !row.displayName.empty())
    {
        look.name = QString::fromStdString(row.displayName);
        if (!row.description.empty()) look.description = QString::fromStdString(row.description);
    }
    return look;
}

/// The kind a row shows when the package has none of its own.
QString KindOf(const PackagesPanelRow& row, const PackageLook& look)
{
    if (!look.kind.isEmpty()) return look.kind;
    if (row.trust == "ProjectLocalData") return QStringLiteral("Data");
    if (row.trust == "ProjectLocalCode") return QStringLiteral("Code");
    return QStringLiteral("Package");
}

/// The picture a package has: its own icon, a folder for project data.
EditorIcon IconOf(const PackagesPanelRow& row, const PackageLook& look)
{
    if (look.icon == EditorIcon::Package && row.trust == "ProjectLocalData") return EditorIcon::Folder;
    return look.icon;
}

/// "ScriptPhysics.Jump" reads "Jump"; "Motion.MoveTo" reads "Move to".
QString BlockName(const std::string& apiId)
{
    const auto dot = apiId.find_last_of('.');
    const auto last = QString::fromStdString(dot == std::string::npos ? apiId : apiId.substr(dot + 1));
    QString words;
    for (int i = 0; i < last.size(); ++i)
    {
        const QChar c = last[i];
        if (i > 0 && c.isUpper() && !last[i - 1].isUpper()) words += ' ';
        words += words.isEmpty() ? c.toUpper() : (i > 0 && c.isUpper() ? c.toLower() : c);
    }
    return words;
}

/// What a declared capability lets the package do, in plain words.
QString AccessSentence(const std::string& capability)
{
    static const std::pair<const char*, const char*> kSentences[] = {
        {"Gameplay.State.ReadWrite", "Keeps and changes the game's shared values."},
        {"Gameplay.SaveFiles", "Reads, writes and deletes this game's local save files."},
        {"Gameplay.Json", "Creates and reads JSON in memory."},
        {"Gameplay.Math", "Works with numbers only and changes nothing in the game."},
        {"Runtime.Time", "Controls the game clock."},
        {"World.Audio.Mix", "Plays music and sounds and changes how loud they are."},
        {"World.Audio.Microphone", "Listens and replays a local clip with the player's permission."},
        {"Runtime.Windows", "Opens and controls extra views of this game on the local desktop."},
        {"Device.Webcam", "Uses the player's webcam locally with permission. F9 stops access."},
        {"World.Camera.Control", "Moves, turns, shakes and zooms the game's camera."},
        {"World.Graphics.Control", "Changes how the scene looks and the player's graphics settings."},
        {"World.Subscene.Control", "Plays other scenes of the project inside this one."},
        {"World.Transform.ReadWrite", "Changes an object's position, rotation or scale."},
        {"Gameplay.Transform.Write", "Changes an object's position, rotation or scale."},
        {"Gameplay.Transform.Read", "Reads where objects are."},
        {"World.Physics.ReadWrite", "Pushes objects and reads what they touch."},
        {"Physics", "Pushes objects and reads what they touch."},
        {"World.Appearance.ReadWrite", "Changes how objects look."},
        {"Gameplay.Input.Read", "Reads the player's keys and buttons."},
        {"Gameplay.Input.Context", "Switches which controls the player uses."},
        {"Gameplay.World.FindEntity", "Finds objects in the scene."},
        {"World.FindEntity", "Finds objects in the scene."},
        {"Gameplay.World.CreateEntity", "Adds objects to the scene."},
        {"World.CreateEntity", "Adds objects to the scene."},
        {"World.Clone", "Adds objects to the scene."},
        {"Gameplay.World.DestroyEntity", "Removes objects from the scene."},
        {"Gameplay.World.LoadScene", "Opens other scenes."},
        {"Gameplay.Entity.Active", "Turns objects on and off."},
        {"Gameplay.Inventory.Write", "Gives and takes the player's items."},
        {"Gameplay.Configuration.Read", "Reads the game's settings."},
        {"Net.Http", "Sends data to web services and reads replies over HTTP or HTTPS. With Save, this includes game files."},
        {"Net.Session", "Sends messages between players over the network."},
        // What a project code package may ask for beyond Saga's safe C# rules.
        {"files", "Reads and writes files on this computer."},
        {"network", "Talks to other computers over the network."},
        {"reflection", "Looks inside other code while the game runs."},
    };
    for (const auto& [id, sentence] : kSentences)
        if (capability == id) return QString::fromLatin1(sentence);
    return QString::fromStdString(capability);
}

/// True when a capability reaches past the game: the network or files.
bool ReachesOut(const std::string& capability)
{
    return capability.rfind("Net", 0) == 0 || capability.find("Network") != std::string::npos ||
           capability.find("File") != std::string::npos || capability == "files" ||
           capability == "network";
}

constexpr int kDescriptionRole = Qt::UserRole + 1;
constexpr int kKindRole = Qt::UserRole + 2;
constexpr int kGroupRole = Qt::UserRole + 3; ///< A group's title row, as "Built in".
constexpr int kTintRole = Qt::UserRole + 4;   ///< The colour behind a card's picture.
constexpr int kActionRole = Qt::UserRole + 5; ///< 0 nothing, 1 can be added, 2 in the project.
constexpr int kDeeperRole = Qt::UserRole + 6; ///< 0 no low level, 1 low level is there, 2 it is on.
constexpr int kEntryRole = Qt::UserRole + 8;  ///< Index into the model's entries.
constexpr int kArtRole = Qt::UserRole + 9;    ///< A built-in package's id, for its card's picture.

/// What a card or row says about the package's low level, if it has one.
QString DeeperTag(int deeper)
{
    if (deeper == 2) return QStringLiteral("Low level on");
    return deeper == 1 ? QStringLiteral("+ Low level") : QString();
}

/// Lays its items out left to right and wraps them, as blocks in a palette.
class FlowRows final : public QLayout
{
public:
    FlowRows(QWidget* parent, int gap) : QLayout(parent), gap_(gap) { setContentsMargins(0, 0, 0, 0); }
    ~FlowRows() override
    {
        while (auto* item = FlowRows::takeAt(0)) delete item;
    }
    void addItem(QLayoutItem* item) override { items_.push_back(item); }
    [[nodiscard]] int count() const override { return static_cast<int>(items_.size()); }
    [[nodiscard]] QLayoutItem* itemAt(int index) const override
    {
        return index >= 0 && index < count() ? items_[static_cast<std::size_t>(index)] : nullptr;
    }
    QLayoutItem* takeAt(int index) override
    {
        if (index < 0 || index >= count()) return nullptr;
        auto* item = items_[static_cast<std::size_t>(index)];
        items_.erase(items_.begin() + index);
        return item;
    }
    [[nodiscard]] Qt::Orientations expandingDirections() const override { return {}; }
    [[nodiscard]] bool hasHeightForWidth() const override { return true; }
    [[nodiscard]] int heightForWidth(int width) const override { return Arrange(QRect(0, 0, width, 0), false); }
    void setGeometry(const QRect& rect) override
    {
        QLayout::setGeometry(rect);
        (void)Arrange(rect, true);
    }
    [[nodiscard]] QSize sizeHint() const override { return minimumSize(); }
    [[nodiscard]] QSize minimumSize() const override
    {
        QSize size;
        for (auto* item : items_) size = size.expandedTo(item->minimumSize());
        return size;
    }

private:
    int Arrange(const QRect& rect, bool apply) const
    {
        int x = rect.x();
        int y = rect.y();
        int line = 0;
        for (auto* item : items_)
        {
            if (item->isEmpty()) continue;
            const QSize size = item->sizeHint();
            if (x > rect.x() && x + size.width() > rect.right() + 1)
            {
                x = rect.x();
                y += line + gap_;
                line = 0;
            }
            if (apply) item->setGeometry(QRect(QPoint(x, y), size));
            x += size.width() + gap_;
            line = std::max(line, size.height());
        }
        return y + line - rect.y();
    }

    std::vector<QLayoutItem*> items_;
    int gap_ = 6;
};

/// Where a package comes from, as technical details name its group.
bool BuiltIn(const PackagesPanelRow& row) { return row.trust == "TrustedEngineDistribution"; }

QString OriginName(const PackagesPanelRow& row)
{
    if (row.trust == "ProjectLocalData") return QStringLiteral("Project data");
    return BuiltIn(row) ? QStringLiteral("Built in") : QStringLiteral("Project dependency");
}

QColor Mix(const QColor& a, const QColor& b, qreal t)
{
    return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                            a.blueF() + (b.blueF() - a.blueF()) * t);
}

/// A block's category colours, the way the Code Box paints them: the
/// light theme's label colour and the dark theme's code colour. The
/// method's class names its category when it is one ("Motion.MoveTo");
/// otherwise the package's kind does.
std::pair<QColor, QColor> BlockColours(const std::string& apiId, const QString& kind)
{
    struct Category
    {
        const char* name;
        const char* label;
        const char* code;
    };
    static constexpr Category kCategories[] = {
        {"Events", "#D9930D", "#E2BE7A"},   {"Control", "#9333C4", "#C58AE5"}, {"Motion", "#1F63D6", "#67AEF5"},
        {"Looks", "#C23A4B", "#E07F88"},    {"Sensing", "#0B7FA6", "#56B7DB"}, {"Detect", "#0B7FA6", "#56B7DB"},
        {"Operators", "#4F46C8", "#9A94F0"}, {"Math", "#4F46C8", "#9A94F0"},  {"Game", "#3E8A2E", "#9BC57E"},
        {"Variables", "#B45B0A", "#D9A066"}, {"Lists", "#8A5A2B", "#C9A27A"},  {"Physics", "#0E8C8C", "#5FC7C2"}};
    const auto dot = apiId.find('.');
    const auto owner = apiId.substr(0, dot);
    for (const auto& category : kCategories)
        if (owner == category.name) return {QColor(category.label), QColor(category.code)};
    const auto byName = [&](const char* name)
    {
        for (const auto& category : kCategories)
            if (std::string_view(category.name) == name)
                return std::pair{QColor(category.label), QColor(category.code)};
        return std::pair{QColor("#77776F"), QColor("#8A91A0")};
    };
    if (kind == QLatin1String("Physics")) return byName("Physics");
    if (kind == QLatin1String("Multiplayer") || kind == QLatin1String("Gameplay")) return byName("Game");
    return {QColor("#77776F"), QColor("#8A91A0")};
}

/// A block as the Code Box draws it. In the light theme a white label
/// with a thin line, square corners and its category's small square; in
/// the dark theme a code line with its marker in the code colour.
class PackageBlockChip final : public QLabel
{
public:
    PackageBlockChip(const QString& text, std::pair<QColor, QColor> colours, QWidget* parent)
        : QLabel(text, parent), colours_(std::move(colours))
    {
        setObjectName(QStringLiteral("PackageBlock"));
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        const QFontMetrics metrics(LabelFont());
        return {metrics.horizontalAdvance(text()) + 42, std::max(34, metrics.height() + 18)};
    }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const bool dark = palette().color(QPalette::WindowText).lightness() > 128;
        const QRectF body = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        const QColor fill = dark ? QColor("#22252A") : QColor("#FFFFFF");
        const QColor border = dark ? QColor("#30343B") : QColor("#CFCFCA");
        const QColor ink = dark ? QColor("#C8CCD3") : QColor("#111111");
        if (dark)
        {
            painter.setRenderHint(QPainter::Antialiasing);
            QPainterPath shape;
            shape.addRoundedRect(body, 4, 4);
            painter.fillPath(shape, fill);
            painter.setPen(QPen(border, 1.0));
            painter.drawPath(shape);
        }
        else
        {
            painter.fillRect(body, fill);
            painter.setPen(QPen(border, 1.0));
            painter.drawRect(body);
        }
        const int marker = 8;
        painter.fillRect(QRect(12, (height() - marker) / 2, marker, marker), dark ? colours_.second : colours_.first);
        painter.setFont(LabelFont());
        painter.setPen(ink);
        painter.drawText(QRectF(28, 0, width() - 36, height()), Qt::AlignLeft | Qt::AlignVCenter, text());
    }

private:
    [[nodiscard]] QFont LabelFont() const
    {
        QFont label = font();
        const bool dark = palette().color(QPalette::WindowText).lightness() > 128;
        label.setWeight(dark ? QFont::Normal : QFont::DemiBold);
        return label;
    }

    std::pair<QColor, QColor> colours_;
};

/// A package row as in the editor design: its icon, its name over one line
/// of what it does, and its kind on the right.
class PackageRowDelegate final : public QStyledItemDelegate
{
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        if (index.data(kGroupRole).toBool()) return {option.rect.width(), option.fontMetrics.height() + 22};
        return {option.rect.width(), 2 * option.fontMetrics.height() + 26};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        const auto& palette = option.palette;
        const QColor text = palette.color(QPalette::WindowText);
        const QColor surface = palette.color(QPalette::Base);
        const QColor accent = palette.color(QPalette::Link);
        const QColor muted = Mix(text, surface, 0.45);
        const QRect row = option.rect;
        if (index.data(kGroupRole).toBool())
        {
            // A group's title, set like the page's other kickers.
            painter->fillRect(row, surface);
            QFont kicker = option.font;
            kicker.setPixelSize(11);
            kicker.setWeight(QFont::DemiBold);
            kicker.setLetterSpacing(QFont::AbsoluteSpacing, 0.6);
            painter->setFont(kicker);
            painter->setPen(muted);
            painter->drawText(row.adjusted(16, 10, -16, -2), Qt::AlignLeft | Qt::AlignVCenter,
                              index.data(Qt::DisplayRole).toString().toUpper());
            painter->restore();
            return;
        }
        const bool selected = option.state & QStyle::State_Selected;
        const QString deeper = DeeperTag(index.data(kDeeperRole).toInt());
        painter->fillRect(row, selected ? Mix(accent, surface, 0.88) : surface);
        if (selected) painter->fillRect(QRect(row.left(), row.top(), 3, row.height()), accent);
        painter->fillRect(QRect(row.left(), row.bottom(), row.width(), 1), Mix(text, surface, 0.88));
        const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
        icon.paint(painter, QRect(row.left() + 16, row.top() + 12, 22, 22), Qt::AlignCenter);

        QFont bold = option.font;
        bold.setWeight(QFont::DemiBold);
        const QFontMetrics boldMetrics(bold);
        const int left = row.left() + 52;
        const QString kind = index.data(kKindRole).toString();
        const int kindWidth = option.fontMetrics.horizontalAdvance(kind) + 16;
        const int width = row.right() - left - kindWidth;
        painter->setFont(bold);
        painter->setPen(text);
        const QString name = boldMetrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, width);
        painter->drawText(QRect(left, row.top() + 10, width, boldMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          name);
        painter->setFont(option.font);
        if (!deeper.isEmpty())
        {
            // The low level stays one word beside the name, as on the card.
            const int nameWidth = boldMetrics.horizontalAdvance(name) + 8;
            painter->setPen(index.data(kDeeperRole).toInt() == 2 ? accent : muted);
            painter->drawText(QRect(left + nameWidth, row.top() + 10, std::max(0, width - nameWidth),
                                    boldMetrics.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, deeper);
        }
        painter->setPen(muted);
        painter->drawText(QRect(left, row.top() + 12 + boldMetrics.height(), width, option.fontMetrics.height()),
                          Qt::AlignLeft | Qt::AlignVCenter,
                          option.fontMetrics.elidedText(index.data(kDescriptionRole).toString(), Qt::ElideRight,
                                                        width));
        painter->drawText(QRect(row.right() - kindWidth, row.top() + 10, kindWidth - 12, boldMetrics.height()),
                          Qt::AlignRight | Qt::AlignVCenter, kind);
        painter->restore();
    }
};

/// The colour a card's picture sits on, by what the package is about. A
/// package Saga doesn't know gets one of a few colours from its id, so two
/// such packages don't look the same.
QColor TintOf(const QString& kind, const std::string& packageId = {})
{
    if (kind == QLatin1String("Physics")) return QColor(0x3B, 0x82, 0xF6);
    if (kind == QLatin1String("Multiplayer")) return QColor(0x10, 0xB9, 0x81);
    if (kind == QLatin1String("Gameplay")) return QColor(0xF5, 0x9E, 0x0B);
    if (kind == QLatin1String("Data")) return QColor(0x14, 0xB8, 0xA6);
    static const QColor kOthers[] = {QColor(0x8B, 0x5C, 0xF6), QColor(0xEC, 0x48, 0x99), QColor(0xF9, 0x73, 0x16),
                                     QColor(0x06, 0xB6, 0xD4), QColor(0x84, 0xCC, 0x16), QColor(0x63, 0x66, 0xF1)};
    std::size_t hash = 0;
    for (const char c : packageId) hash = hash * 31 + static_cast<unsigned char>(c);
    return kOthers[hash % std::size(kOthers)];
}

/// One package as a card in the library, as a creator meets it: a
/// picture, its name, what it does and one button that adds it the easy
/// way. A built-in package's picture is its pixel art, drawn at twice its
/// size without smoothing; any other package gets its icon on its colour.
/// A package with a low level says so in a corner of the picture; the low
/// level itself opens beside the card. Corners are square and nothing
/// casts a shadow, as everywhere in Saga's theme. Pressing the button runs
/// `add` with the face row.
class PackageCardDelegate final : public QStyledItemDelegate
{
public:
    static constexpr int kWidth = 236;
    static constexpr int kHeight = 286;
    static constexpr int kPicture = 126;

    PackageCardDelegate(QObject* parent, std::function<void(int)> add)
        : QStyledItemDelegate(parent), add_(std::move(add)) {}

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override
    {
        return {kWidth, kHeight};
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override
    {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing);
        const auto& palette = option.palette;
        const QColor text = palette.color(QPalette::WindowText);
        const QColor surface = palette.color(QPalette::Base);
        const QColor accent = palette.color(QPalette::Link);
        const QColor muted = Mix(text, surface, 0.45);
        const bool selected = option.state & QStyle::State_Selected;
        const bool hovered = option.state & QStyle::State_MouseOver;
        const QRectF card = QRectF(option.rect).adjusted(8.5, 8.5, -8.5, -8.5);
        const QColor tint = index.data(kTintRole).value<QColor>();

        QPainterPath shape;
        shape.addRect(card);
        painter->fillPath(shape, surface);

        const QRectF picture(card.left(), card.top(), card.width(), kPicture);
        const QString artId = index.data(kArtRole).toString();
        const QImage art = artId.isEmpty() ? QImage()
            : EditorPackageArt(artId.toStdString(), surface.lightness() < 128);
        if (!art.isNull())
        {
            // The package's pixel art, each of its pixels two screen pixels.
            painter->save();
            painter->setClipRect(picture);
            painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
            const QSize size = art.size() * 2;
            const QPoint at(int(picture.center().x()) - size.width() / 2, int(picture.top()));
            painter->drawImage(QRect(at, size), art);
            painter->restore();
        }
        else
        {
            // The picture: the package's icon in a round badge on its own
            // colour, with a few blocks stacked behind it.
            painter->save();
            painter->setClipPath(shape);
            painter->fillRect(picture, Mix(tint, surface, 0.6));
            // Two short stacks of the package's blocks, drawn as the Code Box
            // draws them: a label with a thin line and its category's square.
            const QColor blockLine = Mix(tint, Qt::black, 0.15);
            const QColor blockMark = Mix(tint, Qt::black, 0.3);
            const auto block = [&](qreal x, qreal y, qreal width)
            {
                const QRectF label(x + 0.5, y + 0.5, width, 20);
                painter->fillRect(label, surface);
                painter->setPen(QPen(blockLine, 1.0));
                painter->drawRect(label);
                painter->fillRect(QRectF(x + 8, y + 7.5, 6, 6), blockMark);
                painter->fillRect(QRectF(x + 20, y + 9, width * 0.45, 3), Mix(text, surface, 0.75));
            };
            painter->setOpacity(hovered ? 0.85 : 0.7);
            block(picture.left() + 14, picture.bottom() - 56, 62);
            block(picture.left() + 14, picture.bottom() - 33, 86);
            block(picture.right() - 90, picture.top() + 38, 74);
            block(picture.right() - 90, picture.top() + 61, 54);
            painter->setOpacity(1.0);
            painter->restore();
            const QPointF centre = picture.center() + QPointF(0, 4);
            painter->setPen(Qt::NoPen);
            painter->setBrush(Mix(tint, Qt::black, 0.25));
            painter->setOpacity(0.18);
            painter->drawEllipse(centre + QPointF(0, 3), 35, 35);
            painter->setOpacity(1.0);
            painter->setBrush(surface);
            painter->drawEllipse(centre, 34, 34);
            painter->setPen(QPen(Mix(tint, surface, 0.35), 2.0));
            painter->setBrush(Qt::NoBrush);
            painter->drawEllipse(centre, 34, 34);
            const auto icon = index.data(Qt::DecorationRole).value<QIcon>();
            icon.paint(painter, QRect(int(centre.x()) - 20, int(centre.y()) - 20, 40, 40), Qt::AlignCenter);
        }

        // The low level, if the package has one, as a tag in the corner.
        const int deeper = index.data(kDeeperRole).toInt();
        QFont small = option.font;
        small.setPixelSize(11);
        small.setWeight(QFont::DemiBold);
        if (deeper != 0)
        {
            const QString tag = DeeperTag(deeper);
            const QFontMetrics metrics(small);
            const QRectF pill(picture.right() - 12 - metrics.horizontalAdvance(tag) - 16, picture.top() + 12,
                              metrics.horizontalAdvance(tag) + 16, metrics.height() + 6);
            QPainterPath round;
            round.addRect(pill);
            painter->fillPath(round, deeper == 2 ? Mix(tint, Qt::black, 0.15) : surface);
            painter->setFont(small);
            painter->setPen(deeper == 2 ? QColor(Qt::white) : muted);
            painter->drawText(pill, Qt::AlignCenter, tag);
        }

        painter->setPen(QPen(selected ? accent : Mix(text, surface, hovered ? 0.6 : 0.86), selected ? 2.0 : 1.0));
        painter->setBrush(Qt::NoBrush);
        painter->drawPath(shape);

        const int left = int(card.left()) + 14;
        const int width = int(card.width()) - 28;
        int y = int(picture.bottom()) + 12;
        QFont title = option.font;
        title.setWeight(QFont::DemiBold);
        title.setPixelSize(std::max(15, option.font.pixelSize() + 2));
        const QFontMetrics titleMetrics(title);
        painter->setFont(title);
        painter->setPen(text);
        painter->drawText(QRect(left, y, width, titleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                          titleMetrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, width));
        y += titleMetrics.height() + 4;
        painter->setFont(option.font);
        painter->setPen(muted);
        const int lineHeight = option.fontMetrics.height();
        painter->save();
        painter->setClipRect(QRect(left, y, width, 3 * lineHeight + 2));
        painter->drawText(QRect(left, y, width, 3 * lineHeight + 2), Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap,
                          index.data(kDescriptionRole).toString());
        painter->restore();

        const int action = index.data(kActionRole).toInt();
        if (action != 0)
        {
            QFont bold = option.font;
            bold.setWeight(QFont::DemiBold);
            const QRectF pill = Pill(option, action);
            QPainterPath round;
            round.addRect(pill);
            if (action == 1)
            {
                painter->fillPath(round, accent);
                painter->setPen(palette.color(QPalette::HighlightedText));
            }
            else
            {
                painter->fillPath(round, Mix(accent, surface, 0.86));
                painter->setPen(accent);
            }
            painter->setFont(bold);
            painter->drawText(pill, Qt::AlignCenter, PillText(action));
        }
        painter->restore();
    }

    bool editorEvent(QEvent* event, QAbstractItemModel* model, const QStyleOptionViewItem& option,
                     const QModelIndex& index) override
    {
        if (event->type() == QEvent::MouseButtonRelease && index.data(kActionRole).toInt() == 1)
        {
            const auto* mouse = static_cast<QMouseEvent*>(event);
            if (mouse->button() == Qt::LeftButton &&
                Pill(option, 1).contains(mouse->position()) && add_)
            {
                add_(index.data(Qt::UserRole).toInt());
                return true;
            }
        }
        return QStyledItemDelegate::editorEvent(event, model, option, index);
    }

private:
    static QString PillText(int action)
    {
        return action == 1 ? QStringLiteral("+  Add") : QStringLiteral("\u2713  In project");
    }

    static QRectF Pill(const QStyleOptionViewItem& option, int action)
    {
        QFont bold = option.font;
        bold.setWeight(QFont::DemiBold);
        const QFontMetrics metrics(bold);
        const QRectF card = QRectF(option.rect).adjusted(8.5, 8.5, -8.5, -8.5);
        const qreal height = metrics.height() + 12;
        const qreal width = metrics.horizontalAdvance(PillText(action)) + 32;
        return {card.left() + 14, card.bottom() - 14 - height, width, height};
    }

    std::function<void(int)> add_;
};

QString OperationName(PackageModuleOperation operation)
{
    return operation == PackageModuleOperation::Enable
        ? QStringLiteral("Enable") : QStringLiteral("Disable");
}

QString Lines(const std::vector<std::string>& values)
{
    QString result;
    for (const auto& value : values)
        result += QStringLiteral("• ") + QString::fromStdString(value) + '\n';
    return result.isEmpty() ? QStringLiteral("None\n") : result;
}

class PackageReviewDialog final : public QDialog
{
public:
    PackageReviewDialog(const PackageTransactionReview& review, bool canApply,
                        bool technical, QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("PackageReviewDialog"));
        setAccessibleName(QStringLiteral("Package transaction review"));
        setWindowTitle(QStringLiteral("Review Package Changes"));
        resize(720, 640);
        auto* layout = new QVBoxLayout(this);
        auto* title = new QLabel(
            QStringLiteral("%1 %2 / %3 (%4)")
                .arg(OperationName(review.operation),
                     QString::fromStdString(review.packageId),
                     QString::fromStdString(review.module),
                     QString::fromStdString(review.version)), this);
        title->setTextFormat(Qt::PlainText);
        title->setWordWrap(true);
        title->setAccessibleName(QStringLiteral("Package review identity"));
        layout->addWidget(title);
        auto* details = new QTextEdit(this);
        details->setAccessibleName(QStringLiteral("Package review details"));
        details->setReadOnly(true);
        if (review.blocked)
        {
            setWindowTitle(QStringLiteral("Module in use"));
            details->setPlainText(
                QStringLiteral("These references still use this module.\n"
                               "Update them before removing it. The project and lockfile "
                               "are unchanged.\n\n") + Lines(review.usageImpact));
            layout->addWidget(details, 1);
            buttons_ = new QDialogButtonBox(QDialogButtonBox::Close, this);
            connect(buttons_, &QDialogButtonBox::rejected, this, &QDialog::reject);
            layout->addWidget(buttons_);
            return;
        }
        QString summary = QStringLiteral(
            "Only the selected module will change.\n"
            "Applying updates the project and its package lockfile.\n\n"
            "Declared capabilities\n%1\nLicense\n%2\nSource trust\n%3\n")
            .arg(Lines(review.capabilities), QString::fromStdString(review.license),
                 QString::fromStdString(review.trust));
        if (!review.localSourceHash.empty() && review.trust == "ProjectLocalCode")
        {
            // Adding the package is the person's answer to what it asks for.
            summary += QStringLiteral("\nProject code\nPackages/%1\n%2\n\n"
                                      "Its C# is built with your scripts under Saga's safe rules.%3")
                .arg(QString::fromStdString(review.packageId),
                     QString::fromStdString(review.localSourceHash),
                     review.capabilities.empty()
                         ? QStringLiteral(" It asks for no extra permissions.")
                         : QStringLiteral(" Adding it allows what it asks for: %1.")
                               .arg(QString::fromStdString([&]
                                   {
                                       std::string joined;
                                       for (const auto& item : review.capabilities)
                                           joined += (joined.empty() ? "" : ", ") + item;
                                       return joined;
                                   }())));
        }
        else if (!review.localSourceHash.empty())
        {
            summary += QStringLiteral("\nProject data\nPackages/%1/package.json\n%2\n\n"
                                      "Only selected JSON modules are exported. "
                                      "The source file stays in the project.")
                .arg(QString::fromStdString(review.packageId),
                     QString::fromStdString(review.localSourceHash));
        }
        if (technical)
        {
            summary += QStringLiteral("\nIntent\n%1 → %2\n\nGraph\n%3 → %4\n\n"
                                      "Module changes\n%5\nSurfaces\n%6\nArtifacts\n%7\n"
                                      "Offline\n%8\nUsage impact\n%9\nRefresh plan\n%10")
                .arg(QString::fromStdString(review.baseIntentHash),
                     QString::fromStdString(review.candidateIntentHash),
                     QString::fromStdString(review.baseGraphHash),
                     QString::fromStdString(review.candidateGraphHash),
                     Lines(review.moduleChanges), Lines(review.surfaceChanges),
                     Lines(review.artifactChanges),
                     review.offline ? QStringLiteral("Available offline")
                                    : QStringLiteral("Not available offline"),
                     Lines(review.usageImpact), Lines(review.refreshPlan));
        }
        details->setPlainText(summary);
        layout->addWidget(details, 1);
        buttons_ = new QDialogButtonBox(
            QDialogButtonBox::Apply | QDialogButtonBox::Cancel, this);
        buttons_->button(QDialogButtonBox::Apply)->setAccessibleName(
            QStringLiteral("Apply package transaction"));
        buttons_->button(QDialogButtonBox::Apply)->setEnabled(canApply &&
            !review.blocked && !review.stale);
        connect(buttons_->button(QDialogButtonBox::Apply), &QPushButton::clicked,
            this, &QDialog::accept);
        connect(buttons_->button(QDialogButtonBox::Cancel), &QPushButton::clicked,
            this, &QDialog::reject);
        layout->addWidget(buttons_);
    }

private:
    QDialogButtonBox* buttons_ = nullptr;
};

class PackageRecoveryDialog final : public QDialog
{
public:
    PackageRecoveryDialog(const std::vector<PackageRecoveryInspection>& recovery,
                          QWidget* parent) : QDialog(parent)
    {
        setObjectName(QStringLiteral("PackageRecoveryDialog"));
        setAccessibleName(QStringLiteral("Package transaction recovery"));
        setWindowTitle(QStringLiteral("Inspect Package Recovery"));
        resize(760, 480);
        auto* layout = new QVBoxLayout(this);
        tree_ = new QTreeWidget(this);
        tree_->setAccessibleName(QStringLiteral("Package recovery journals"));
        tree_->setHeaderLabels({"Journal", "Transaction", "Phase", "Marker",
            "File", "Old hash", "New hash"});
        for (const auto& item : recovery)
        {
            if (item.files.empty())
                new QTreeWidgetItem(tree_, {QString::fromStdString(
                    item.journalPath.generic_string()),
                    QString::fromStdString(item.transactionId),
                    QString::fromStdString(item.phase),
                    item.commitMarker ? QStringLiteral("Committed")
                                      : QStringLiteral("Unmarked")});
            for (const auto& file : item.files)
                new QTreeWidgetItem(tree_, {QString::fromStdString(
                    item.journalPath.generic_string()),
                    QString::fromStdString(item.transactionId),
                    QString::fromStdString(item.phase),
                    item.commitMarker ? QStringLiteral("Committed")
                                      : QStringLiteral("Unmarked"),
                    QString::fromStdString(file.relativeTarget.generic_string()),
                    QString::fromStdString(file.oldHash),
                    QString::fromStdString(file.newHash)});
        }
        layout->addWidget(tree_, 1);
        buttons_ = new QDialogButtonBox(QDialogButtonBox::Retry |
            QDialogButtonBox::Close, this);
        buttons_->button(QDialogButtonBox::Retry)->setAccessibleName(
            QStringLiteral("Retry safe package recovery"));
        buttons_->button(QDialogButtonBox::Retry)->setEnabled(!recovery.empty());
        connect(buttons_->button(QDialogButtonBox::Retry), &QPushButton::clicked,
            this, &QDialog::accept);
        connect(buttons_->button(QDialogButtonBox::Close), &QPushButton::clicked,
            this, &QDialog::reject);
        layout->addWidget(buttons_);
    }

private:
    QTreeWidget* tree_ = nullptr;
    QDialogButtonBox* buttons_ = nullptr;
};
}

struct PackagesPanel::Impl
{
    QWidget* widget = nullptr;
    QLabel* status = nullptr;
    QTabBar* tabs = nullptr;    ///< Browse, or what is in the project.
    QListWidget* kinds = nullptr; ///< All packages, block libraries or local data.
    QLineEdit* search = nullptr;
    QListWidget* browser = nullptr;
    QStyledItemDelegate* rowDelegate = nullptr;  ///< One row per package, with technical details.
    QStyledItemDelegate* cardDelegate = nullptr; ///< The library's picture cards.
    QSplitter* columns = nullptr;
    QLabel* count = nullptr;
    // What the browsed package brings, as in the editor design.
    QWidget* preview = nullptr;
    QLabel* detailIcon = nullptr;
    QLabel* heading = nullptr;
    QLabel* version = nullptr;
    QLabel* identity = nullptr; ///< Technical details: "com.saga.physics  /  Built in".
    // The pages technical details add: Overview, Modules, Usage and History.
    QTabBar* detailTabs = nullptr;
    QWidget* overviewPage = nullptr;
    QWidget* modulesPage = nullptr;
    QTreeWidget* moduleList = nullptr;
    QWidget* usagePage = nullptr;
    QTreeWidget* usageList = nullptr;
    QLabel* usageNote = nullptr;
    QWidget* historyPage = nullptr;
    QTreeWidget* historyList = nullptr;
    QLabel* historyNote = nullptr;
    /// What each module's usage read found, until the packages change.
    std::vector<std::pair<PackageWorkflowSelection, PackageUsageAnalysis>> usageRead;
    PackageWorkflowSelection usageFor;
    QFutureWatcher<PackageUsageAnalysis>* usageWatcher = nullptr;
    QLabel* description = nullptr;
    QLabel* blocksKicker = nullptr;
    QLabel* blocksNote = nullptr;
    QWidget* blocks = nullptr;
    QWidget* accessBox = nullptr;
    QLabel* access = nullptr;
    QLabel* accessNote = nullptr;
    QWidget* afterBox = nullptr;
    QLabel* afterPath = nullptr;
    // The package's low level: shut until a creator opens it.
    QFrame* deeper = nullptr;
    QLabel* deeperState = nullptr;
    QLabel* deeperNote = nullptr;
    QToolButton* deeperToggle = nullptr;
    QWidget* deeperBody = nullptr;
    /// Each module's own button in the low level, with the row it changes.
    std::vector<std::pair<QPushButton*, std::size_t>> deeperButtons;
    /// The packages whose low level a creator opened, or a search reached.
    std::vector<std::string> deeperOpen;
    std::vector<std::string> deeperShut;
    QLabel* info = nullptr;
    QFrame* infoRule = nullptr; ///< The line above the technical facts.
    // A blocked removal, shown beside the package it is about.
    QFrame* removal = nullptr;
    QLabel* removalTitle = nullptr;
    QTreeWidget* usageTable = nullptr;
    QPushButton* reviewReferences = nullptr;
    PackageWorkflowSelection removalFor;
    std::function<void(const std::string&, int)> openSource;
    QPushButton* change = nullptr;
    QPushButton* rescan = nullptr;
    QLabel* localWarnings = nullptr;
    PackageWorkflowSelection browsing;
    QWidget* technical = nullptr;
    bool technicalDetails = false;
    QTreeWidget* rows = nullptr;
    QPushButton* enable = nullptr;
    QPushButton* disable = nullptr;
    QPushButton* retry = nullptr;
    QPushButton* recover = nullptr;
    QPushButton* undo = nullptr;
    QPushButton* redo = nullptr;
    PackageStateCatalog* catalog = nullptr;
    ProjectReadinessSession* readiness = nullptr;
    PackageModuleWorkflow* workflow = nullptr;
    PackageWorkflowController* controller = nullptr;
    PackageWorkflowController::ChangeSubscription subscription =
        PackageWorkflowController::InvalidChangeSubscription;
    CommandDispatcher* dispatcher = nullptr;
    PackagesPanelViewModel model;
    QFutureWatcher<PackageWorkflowResult>* watcher = nullptr;
    QPointer<PackageReviewDialog> reviewDialog;
    QPointer<PackageRecoveryDialog> recoveryDialog;

    Impl()
    {
        widget = new QWidget();
        widget->setObjectName(QStringLiteral("SagaPackages"));
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        status = new QLabel(QStringLiteral("Package state unavailable"), widget);
        status->setObjectName(QStringLiteral("PackageStatus"));
        status->setAccessibleName(QStringLiteral("Package workflow status"));
        SetStyleRole(status, "muted");

        // One header row: the page's name, Browse or In project, then search.
        auto* header = new QWidget(widget);
        header->setObjectName(QStringLiteral("PackageHeader"));
        auto* top = new QHBoxLayout(header);
        top->setContentsMargins(16, 10, 16, 10);
        top->setSpacing(16);
        auto* pageIcon = new QLabel(header);
        BindThemedIcon(pageIcon, [pageIcon](const QIcon& icon) { pageIcon->setPixmap(icon.pixmap(24, 24)); },
                       EditorIcon::Package, EditorIconSurface::Theme, EditorIconColor::Category);
        top->addWidget(pageIcon);
        auto* title = new QLabel(QStringLiteral("Packages"), header);
        title->setObjectName(QStringLiteral("PackageTitle"));
        top->addWidget(title);
        top->addSpacing(24);
        tabs = new QTabBar(header);
        tabs->setObjectName(QStringLiteral("PackageTabs"));
        tabs->setAccessibleName(QStringLiteral("Package filter"));
        tabs->setDocumentMode(true);
        tabs->setExpanding(false);
        tabs->setDrawBase(false);
        tabs->addTab(QStringLiteral("Browse"));
        tabs->addTab(QStringLiteral("In project"));
        top->addWidget(tabs, 0, Qt::AlignBottom);
        top->addStretch(1);
        search = new QLineEdit(header);
        search->setObjectName(QStringLiteral("PackageSearch"));
        search->setAccessibleName(QStringLiteral("Search packages and blocks"));
        search->setPlaceholderText(QStringLiteral("Search packages and blocks"));
        search->setClearButtonEnabled(true);
        search->setMinimumWidth(220);
        search->setMaximumWidth(320);
        auto* lens = search->addAction(QIcon(), QLineEdit::LeadingPosition);
        BindThemedIcon(search, [lens](const QIcon& icon) { lens->setIcon(icon); }, EditorIcon::Search,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        top->addWidget(search, 1);
        rescan = new QPushButton(QStringLiteral("Refresh"), header);
        rescan->setObjectName(QStringLiteral("PackageRescan"));
        rescan->setAccessibleName(QStringLiteral("Refresh packages and local data"));
        rescan->setToolTip(QStringLiteral("Scan Packages/<id>/package.json and refresh the catalog"));
        rescan->setEnabled(false);
        QObject::connect(rescan, &QPushButton::clicked, widget, [this]
        {
            Start([controller = controller] { return controller->OpenOrRefresh(); });
        });
        top->addWidget(rescan);
        layout->addWidget(header);
        localWarnings = new QLabel(widget);
        localWarnings->setObjectName(QStringLiteral("PackageLocalWarnings"));
        localWarnings->setTextFormat(Qt::PlainText);
        localWarnings->setWordWrap(true);
        localWarnings->setContentsMargins(16, 6, 16, 6);
        localWarnings->hide();
        layout->addWidget(localWarnings);

        auto* split = new QSplitter(Qt::Horizontal, widget);
        split->setObjectName(QStringLiteral("PackageColumns"));
        split->setChildrenCollapsible(false);
        split->setHandleWidth(1);

        // Left: what kind of package to show.
        auto* nav = new QWidget();
        nav->setObjectName(QStringLiteral("PackageNav"));
        auto* navLayout = new QVBoxLayout(nav);
        navLayout->setContentsMargins(0, 14, 0, 0);
        navLayout->setSpacing(6);
        auto* browseKicker = MakeKickerLabel(QStringLiteral("Browse"), nav);
        browseKicker->setContentsMargins(16, 0, 0, 0);
        navLayout->addWidget(browseKicker);
        kinds = new QListWidget(nav);
        kinds->setObjectName(QStringLiteral("PackageKinds"));
        kinds->setFrameShape(QFrame::NoFrame);
        kinds->setIconSize(QSize(16, 16));
        const auto addKind = [this](const QString& text, EditorIcon icon)
        {
            auto* item = new QListWidgetItem(text, kinds);
            BindThemedIcon(kinds, [item](const QIcon& drawn) { item->setIcon(drawn); }, icon,
                           EditorIconSurface::Theme, EditorIconColor::Category);
        };
        addKind(QStringLiteral("All packages"), EditorIcon::Package);
        addKind(QStringLiteral("Local data"), EditorIcon::Folder);
        kinds->setCurrentRow(0);
        navLayout->addWidget(kinds, 1);
        nav->setMinimumWidth(170);
        split->addWidget(nav);

        // Middle: the packages, one row each.
        auto* list = new QWidget();
        auto* listLayout = new QVBoxLayout(list);
        listLayout->setContentsMargins(0, 0, 0, 0);
        listLayout->setSpacing(0);
        browser = new QListWidget(list);
        browser->setObjectName(QStringLiteral("PackageBrowser"));
        browser->setAccessibleName(QStringLiteral("Package modules"));
        browser->setIconSize(QSize(22, 22));
        // Technical details put a short title row above each group.
        browser->setUniformItemSizes(false);
        browser->setFrameShape(QFrame::NoFrame);
        rowDelegate = new PackageRowDelegate(browser);
        cardDelegate = new PackageCardDelegate(browser, [this](int row) { AddFromCard(row); });
        ApplyBrowserMode();
        listLayout->addWidget(browser, 1);
        count = new QLabel(list);
        count->setObjectName(QStringLiteral("PackageCount"));
        SetStyleRole(count, "muted");
        count->setContentsMargins(16, 10, 16, 10);
        listLayout->addWidget(count);
        list->setMinimumWidth(260);
        split->addWidget(list);

        // Right: what the browsed package brings and what it may do.
        auto* scroll = new QScrollArea();
        scroll->setObjectName(QStringLiteral("PackageDetails"));
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        preview = new QWidget();
        preview->setObjectName(QStringLiteral("PackagePreview"));
        preview->setAccessibleName(QStringLiteral("Module details and declared capabilities"));
        auto* right = new QVBoxLayout(preview);
        right->setContentsMargins(24, 18, 24, 18);
        right->setSpacing(10);
        auto* titleRow = new QHBoxLayout();
        titleRow->setSpacing(10);
        detailIcon = new QLabel(preview);
        titleRow->addWidget(detailIcon);
        heading = new QLabel(QStringLiteral("No modules available"), preview);
        heading->setObjectName(QStringLiteral("PackageHeading"));
        heading->setTextFormat(Qt::PlainText);
        titleRow->addWidget(heading);
        version = new QLabel(preview);
        version->setObjectName(QStringLiteral("PackageVersion"));
        SetStyleRole(version, "muted");
        titleRow->addWidget(version, 0, Qt::AlignBottom);
        titleRow->addStretch(1);
        change = new QPushButton(QStringLiteral("Add to project"), preview);
        change->setObjectName(QStringLiteral("PackageChangeButton"));
        change->setEnabled(false);
        titleRow->addWidget(change);
        right->addLayout(titleRow);
        identity = new QLabel(preview);
        identity->setObjectName(QStringLiteral("PackageIdentity"));
        identity->setTextFormat(Qt::PlainText);
        SetStyleRole(identity, "muted");
        identity->hide();
        right->addWidget(identity);
        description = new QLabel(preview);
        description->setObjectName(QStringLiteral("PackageDescription"));
        SetStyleRole(description, "muted");
        description->setWordWrap(true);
        description->setTextFormat(Qt::PlainText);
        right->addWidget(description);
        const auto rule = [this](QVBoxLayout* into)
        {
            auto* line = new QFrame(preview);
            line->setObjectName(QStringLiteral("PackageRule"));
            line->setFixedHeight(1);
            into->addWidget(line);
        };
        // Technical details split the details into pages, as in the editor design.
        detailTabs = new QTabBar(preview);
        detailTabs->setObjectName(QStringLiteral("PackageDetailTabs"));
        detailTabs->setAccessibleName(QStringLiteral("Package pages"));
        detailTabs->setDocumentMode(true);
        detailTabs->setExpanding(false);
        detailTabs->setDrawBase(false);
        for (const auto* page : {"Overview", "Modules", "Usage", "History"})
            detailTabs->addTab(QString::fromLatin1(page));
        detailTabs->hide();
        right->addWidget(detailTabs);
        rule(right);
        overviewPage = new QWidget(preview);
        overviewPage->setObjectName(QStringLiteral("PackageOverviewPage"));
        auto* overview = new QVBoxLayout(overviewPage);
        overview->setContentsMargins(0, 0, 0, 0);
        overview->setSpacing(10);
        right->addWidget(overviewPage);
        blocksKicker = MakeKickerLabel({}, preview);
        blocksKicker->setObjectName(QStringLiteral("PackageBlocksKicker"));
        overview->addWidget(blocksKicker);
        blocks = new QWidget(preview);
        blocks->setObjectName(QStringLiteral("PackageBlocks"));
        (void)new FlowRows(blocks, 6);
        overview->addWidget(blocks);
        blocksNote = new QLabel(QStringLiteral("Each one is C# you can call from a script, "
                                               "and a block in the Code Box."), preview);
        blocksNote->setObjectName(QStringLiteral("PackageBlocksNote"));
        SetStyleRole(blocksNote, "muted");
        blocksNote->setWordWrap(true);
        overview->addWidget(blocksNote);
        accessBox = new QWidget(preview);
        auto* accessRows = new QVBoxLayout(accessBox);
        accessRows->setContentsMargins(0, 8, 0, 0);
        accessRows->setSpacing(4);
        auto* accessTitleRow = new QHBoxLayout();
        accessTitleRow->setSpacing(6);
        auto* lock = new QLabel(accessBox);
        BindThemedIcon(lock, [lock](const QIcon& icon) { lock->setPixmap(icon.pixmap(14, 14)); }, EditorIcon::Lock,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        accessTitleRow->addWidget(lock);
        auto* accessTitle = new QLabel(QStringLiteral("Project access"), accessBox);
        accessTitle->setObjectName(QStringLiteral("PackageSectionTitle"));
        accessTitleRow->addWidget(accessTitle);
        accessTitleRow->addStretch(1);
        accessRows->addLayout(accessTitleRow);
        access = new QLabel(accessBox);
        access->setObjectName(QStringLiteral("PackageAccess"));
        // One short sentence a line; unwrapped, so the label keeps its height.
        access->setWordWrap(false);
        access->setTextFormat(Qt::PlainText);
        accessRows->addWidget(access);
        accessNote = new QLabel(accessBox);
        accessNote->setObjectName(QStringLiteral("PackageAccessNote"));
        SetStyleRole(accessNote, "muted");
        accessNote->setWordWrap(true);
        accessRows->addWidget(accessNote);
        overview->addWidget(accessBox);
        afterBox = new QWidget(preview);
        auto* afterRow = new QHBoxLayout(afterBox);
        afterRow->setContentsMargins(0, 8, 0, 0);
        auto* afterTitle = new QLabel(QStringLiteral("After adding"), afterBox);
        afterTitle->setObjectName(QStringLiteral("PackageSectionTitle"));
        afterRow->addWidget(afterTitle);
        afterRow->addSpacing(24);
        afterPath = new QLabel(afterBox);
        afterPath->setObjectName(QStringLiteral("PackageAfterAdding"));
        afterRow->addWidget(afterPath, 1);
        overview->addWidget(afterBox);
        BuildDeeper(overview);
        rule(overview);
        infoRule = qobject_cast<QFrame*>(overview->itemAt(overview->count() - 1)->widget());
        info = new QLabel(preview);
        info->setObjectName(QStringLiteral("PackageInfo"));
        SetStyleRole(info, "muted");
        info->setWordWrap(true);
        info->setTextFormat(Qt::PlainText);
        info->setTextInteractionFlags(Qt::TextSelectableByMouse);
        overview->addWidget(info);
        BuildPages(right);
        BuildRemovalReview(right);
        right->addStretch(1);
        scroll->setWidget(preview);
        split->addWidget(scroll);
        columns = split;
        ApplyBrowserMode();
        // The pages keep most of the height above the module table.
        layout->addWidget(split, 3);
        QObject::connect(tabs, &QTabBar::currentChanged, widget, [this] { RebuildBrowser(); });
        QObject::connect(kinds, &QListWidget::currentRowChanged, widget, [this] { RebuildBrowser(); });
        QObject::connect(search, &QLineEdit::textChanged, widget,
            [this] { RebuildBrowser(); });
        QObject::connect(browser, &QListWidget::currentRowChanged, widget,
            [this]
            {
                UpdatePreview();
                if (controller && BrowsedRow() && !watcher->isRunning() &&
                    controller->Snapshot().selection != browsing)
                    controller->Select(browsing);
                SyncActions();
            });
        QObject::connect(change, &QPushButton::clicked, widget,
            [this] { ReviewModule(); });
        status->setTextFormat(Qt::PlainText);
        status->setWordWrap(true);
        status->setContentsMargins(16, 6, 16, 6);
        layout->addWidget(status);
        retry = new QPushButton(QStringLiteral("Retry Package Refresh"), widget);
        retry->setObjectName(QStringLiteral("PackageRetryRefresh"));
        retry->hide();
        layout->addWidget(retry);
        technical = new QWidget(widget);
        auto* technicalLayout = new QVBoxLayout(technical);
        technicalLayout->setContentsMargins(0, 0, 0, 0);
        layout->addWidget(technical, 1);
        technical->setVisible(technicalDetails);
        rows = new QTreeWidget(technical);
        rows->setObjectName(QStringLiteral("PackageModuleTable"));
        rows->setAccessibleName(QStringLiteral("Packages"));
        rows->setHeaderLabels({"Package", "Version", "Module", "State",
            "Runtime", "Capabilities", "License", "Trust"});
        technicalLayout->addWidget(rows);
        auto* actions = new QHBoxLayout();
        enable = new QPushButton("Enable module…", technical);
        disable = new QPushButton("Disable module…", technical);
        recover = new QPushButton("Recover Transaction…", technical);
        undo = new QPushButton("Package Undo…", technical);
        redo = new QPushButton("Package Redo…", technical);
        for (auto* action : {enable, disable, recover, undo, redo})
            actions->addWidget(action);
        technicalLayout->addLayout(actions);
        const auto dispatch = [this](const char* id)
        { if (dispatcher) (void)dispatcher->Dispatch(id); };
        QObject::connect(enable, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.enable_module"); });
        QObject::connect(disable, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.disable_module"); });
        QObject::connect(retry, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.retry_refresh"); });
        QObject::connect(recover, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.recover_transaction"); });
        QObject::connect(undo, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.undo"); });
        QObject::connect(redo, &QPushButton::clicked,
            [dispatch] { dispatch("saga.command.package.redo"); });
        QObject::connect(rows, &QTreeWidget::itemSelectionChanged, widget,
            [this]
            {
                const auto selected = rows->selectedItems();
                const auto index = selected.empty() ? -1
                    : rows->indexOfTopLevelItem(selected.front());
                if (controller && index >= 0 &&
                    static_cast<std::size_t>(index) < model.Rows().size())
                {
                    const auto& row = model.Rows()[static_cast<std::size_t>(index)];
                    controller->Select({row.packageId, row.module});
                    const QSignalBlocker updating(browser);
                    const int item = ItemHolding(static_cast<std::size_t>(index));
                    if (item >= 0)
                    {
                        browser->setCurrentRow(item);
                        UpdatePreview();
                    }
                }
                SyncActions();
            });
        watcher = new QFutureWatcher<PackageWorkflowResult>(widget);
        QObject::connect(watcher, &QFutureWatcher<PackageWorkflowResult>::finished,
            widget, [this]
            {
                const auto result = watcher->result();
                // A change to the packages can change what scripts use.
                usageRead.clear();
                Refresh();
                if (result.review && controller &&
                    (result.status == PackageWorkflowStatus::Prepared ||
                     result.review->blocked))
                    ShowReview(*result.review);
            });
        usageWatcher = new QFutureWatcher<PackageUsageAnalysis>(widget);
        QObject::connect(usageWatcher, &QFutureWatcher<PackageUsageAnalysis>::finished, widget, [this]
        {
            StoreUsage(usageFor, usageWatcher->result());
            Refresh();
            UpdatePreview();
        });
    }

    ~Impl()
    {
        DetachController();
        StopAndWait();
    }

    void Start(std::function<PackageWorkflowResult()> operation)
    {
        if (!controller || watcher->isRunning()) return;
        watcher->setFuture(QtConcurrent::run(std::move(operation)));
        SyncActions();
    }

    /// The low level as a panel of its own under the easy way: a title,
    /// one sentence, and Show. Opened, it lists each deeper module's C#
    /// calls as code with its own button.
    void BuildDeeper(QVBoxLayout* into)
    {
        deeper = new QFrame(preview);
        deeper->setObjectName(QStringLiteral("PackageDeeper"));
        deeper->setAccessibleName(QStringLiteral("More control: the package's low level"));
        auto* lines = new QVBoxLayout(deeper);
        lines->setContentsMargins(16, 12, 16, 14);
        lines->setSpacing(8);
        auto* titleRow = new QHBoxLayout();
        titleRow->setSpacing(8);
        auto* code = new QLabel(deeper);
        BindThemedIcon(code, [code](const QIcon& icon) { code->setPixmap(icon.pixmap(18, 18)); },
                       EditorIcon::ScriptCSharp, EditorIconSurface::Theme, EditorIconColor::Category);
        titleRow->addWidget(code);
        auto* title = new QLabel(QStringLiteral("More control"), deeper);
        title->setObjectName(QStringLiteral("PackageDeeperTitle"));
        titleRow->addWidget(title);
        auto* tag = new QLabel(QStringLiteral("LOW LEVEL"), deeper);
        tag->setObjectName(QStringLiteral("PackageDeeperTag"));
        titleRow->addWidget(tag, 0, Qt::AlignVCenter);
        titleRow->addStretch(1);
        deeperState = new QLabel(deeper);
        deeperState->setObjectName(QStringLiteral("PackageDeeperState"));
        SetStyleRole(deeperState, "muted");
        titleRow->addWidget(deeperState);
        deeperToggle = new QToolButton(deeper);
        deeperToggle->setObjectName(QStringLiteral("PackageDeeperToggle"));
        deeperToggle->setCheckable(true);
        deeperToggle->setText(QStringLiteral("Show low level"));
        deeperToggle->setAccessibleName(QStringLiteral("Show the low level"));
        titleRow->addWidget(deeperToggle);
        lines->addLayout(titleRow);
        deeperNote = new QLabel(deeper);
        deeperNote->setObjectName(QStringLiteral("PackageDeeperNote"));
        SetStyleRole(deeperNote, "muted");
        deeperNote->setWordWrap(true);
        deeperNote->setTextFormat(Qt::PlainText);
        lines->addWidget(deeperNote);
        deeperBody = new QWidget(deeper);
        deeperBody->setObjectName(QStringLiteral("PackageDeeperBody"));
        auto* body = new QVBoxLayout(deeperBody);
        body->setContentsMargins(0, 4, 0, 0);
        body->setSpacing(8);
        lines->addWidget(deeperBody);
        deeperBody->hide();
        into->addWidget(deeper);
        deeper->hide();
        QObject::connect(deeperToggle, &QToolButton::toggled, deeper, [this](bool open)
        {
            const auto& id = browsing.packageId;
            std::erase(deeperOpen, id);
            std::erase(deeperShut, id);
            (open ? deeperOpen : deeperShut).push_back(id);
            UpdatePreview();
        });
    }

    /// The entry the browser shows at its current item, if any.
    [[nodiscard]] const PackagesPanelEntry* BrowsedEntry() const
    {
        const auto* item = browser->currentItem();
        if (!item) return nullptr;
        const int index = item->data(kEntryRole).toInt();
        if (index < 0 || static_cast<std::size_t>(index) >= model.Entries().size()) return nullptr;
        return &model.Entries()[static_cast<std::size_t>(index)];
    }

    /// The browser item whose package holds the row, or -1.
    [[nodiscard]] int ItemHolding(std::size_t row) const
    {
        for (int i = 0; i < browser->count(); ++i)
        {
            const int index = browser->item(i)->data(kEntryRole).toInt();
            if (index < 0 || static_cast<std::size_t>(index) >= model.Entries().size()) continue;
            const auto& entry = model.Entries()[static_cast<std::size_t>(index)];
            if (entry.face == row || std::find(entry.deeper.begin(), entry.deeper.end(), row) != entry.deeper.end())
                return i;
        }
        return -1;
    }

    /// Low level opens when the creator opened it, when it is already on,
    /// or when only it matches the search; it stays shut once closed.
    [[nodiscard]] bool DeeperOpen(const PackagesPanelEntry& entry) const
    {
        if (std::find(deeperShut.begin(), deeperShut.end(), entry.packageId) != deeperShut.end()) return false;
        if (std::find(deeperOpen.begin(), deeperOpen.end(), entry.packageId) != deeperOpen.end()) return true;
        for (const auto row : entry.deeper)
            if (model.Rows()[row].enabled) return true;
        const auto query = search->text().trimmed();
        return !query.isEmpty() && !Matches(model.Rows()[entry.face], query) &&
            std::any_of(entry.deeper.begin(), entry.deeper.end(),
                        [&](std::size_t row) { return Matches(model.Rows()[row], query); });
    }

    /// What one deeper module is called in its panel.
    static QString DeeperName(const std::string& module)
    {
        if (PackagesPanelViewModel::IsLowLevel(module)) return QStringLiteral("Low level");
        auto name = BlockName(module);
        const auto dot = module.find_last_of('.');
        if (dot != std::string::npos) name = BlockName(module.substr(dot + 1));
        return name;
    }

    void ShowDeeper(const PackagesPanelEntry* entry)
    {
        auto* body = static_cast<QVBoxLayout*>(deeperBody->layout());
        while (auto* old = body->takeAt(0))
        {
            delete old->widget();
            delete old;
        }
        deeperButtons.clear();
        if (!entry || entry->deeper.empty())
        {
            deeper->hide();
            return;
        }
        deeper->show();
        const auto& data = model.Rows();
        const auto name = LookOf(entry->packageId).name;
        const bool on = std::any_of(entry->deeper.begin(), entry->deeper.end(),
                                    [&](std::size_t row) { return data[row].enabled; });
        deeperState->setText(on ? QStringLiteral("On") : QString());
        deeperState->setVisible(on);
        deeperNote->setText(QStringLiteral("Write %1 yourself in C#, with more control and speed.").arg(name));
        const bool open = DeeperOpen(*entry);
        {
            const QSignalBlocker quiet(deeperToggle);
            deeperToggle->setChecked(open);
        }
        deeperToggle->setText(open ? QStringLiteral("Hide low level") : QStringLiteral("Show low level"));
        deeperToggle->setAccessibleName(open ? QStringLiteral("Hide the low level")
                                             : QStringLiteral("Show the low level"));
        deeperBody->setVisible(open);
        if (!open) return;
        for (const auto index : entry->deeper)
        {
            const auto& row = data[index];
            const auto part = DeeperName(row.module);
            // Each deeper module is one section, so the panel rebuilds whole.
            auto* section = new QWidget(deeperBody);
            section->setObjectName(QStringLiteral("PackageDeeperModule"));
            auto* lines = new QVBoxLayout(section);
            lines->setContentsMargins(0, 0, 0, 0);
            lines->setSpacing(8);
            body->addWidget(section);
            auto* kicker = MakeKickerLabel(row.previewBlockApiIds.empty()
                ? part : part + QStringLiteral("  /  ") +
                    (row.previewBlockApiIds.size() == 1 ? QStringLiteral("1 C# call")
                                                        : QStringLiteral("%1 C# calls")
                                                              .arg(row.previewBlockApiIds.size())),
                section);
            kicker->setObjectName(QStringLiteral("PackageDeeperKicker"));
            lines->addWidget(kicker);
            if (!row.previewBlockApiIds.empty())
            {
                auto* calls = new QWidget(section);
                calls->setObjectName(QStringLiteral("PackageDeeperCalls"));
                auto* flow = new FlowRows(calls, 6);
                for (const auto& apiId : row.previewBlockApiIds)
                {
                    auto* call = new QLabel(QString::fromStdString(apiId), calls);
                    call->setObjectName(QStringLiteral("PackageDeeperMethod"));
                    call->setTextFormat(Qt::PlainText);
                    call->setToolTip(QStringLiteral("C#: ") + QString::fromStdString(apiId));
                    flow->addWidget(call);
                }
                lines->addWidget(calls);
            }
            auto* actions = new QHBoxLayout();
            actions->setSpacing(10);
            auto* turn = new QPushButton(section);
            turn->setObjectName(QStringLiteral("PackageDeeperChange"));
            const auto what = part == QLatin1String("Low level") ? QStringLiteral("low level") : part;
            turn->setText(row.enabled ? QStringLiteral("Turn off ") + what : QStringLiteral("Turn on ") + what);
            turn->setToolTip(QString::fromStdString(row.packageId + " / " + row.module));
            actions->addWidget(turn);
            auto* state = new QLabel(row.enabled ? QStringLiteral("On in this project")
                                                 : QStringLiteral("Your blocks keep working."),
                                     section);
            SetStyleRole(state, "muted");
            state->setWordWrap(true);
            actions->addWidget(state, 1);
            lines->addLayout(actions);
            deeperButtons.emplace_back(turn, index);
            QObject::connect(turn, &QPushButton::clicked, section, [this, index] { ReviewRow(index); });
        }
        SyncActions();
    }

    void BuildRemovalReview(QVBoxLayout* right)
    {
        auto* kicker = MakeKickerLabel(QStringLiteral("Removal review"), preview);
        kicker->setObjectName(QStringLiteral("PackageRemovalKicker"));
        removal = new QFrame(preview);
        removal->setObjectName(QStringLiteral("PackageRemovalReview"));
        auto* rows = new QVBoxLayout(removal);
        rows->setContentsMargins(16, 14, 16, 14);
        rows->setSpacing(8);
        rows->addWidget(kicker);
        auto* titleRow = new QHBoxLayout();
        titleRow->setSpacing(8);
        auto* warning = new QLabel(removal);
        BindThemedIcon(warning, [warning](const QIcon& icon) { warning->setPixmap(icon.pixmap(16, 16)); },
                       EditorIcon::Warning, EditorIconSurface::Theme, EditorIconColor::Category);
        titleRow->addWidget(warning);
        removalTitle = new QLabel(removal);
        removalTitle->setObjectName(QStringLiteral("PackageRemovalTitle"));
        titleRow->addWidget(removalTitle, 1);
        rows->addLayout(titleRow);
        auto* note = new QLabel(QStringLiteral("Replace these calls or keep the package. "
                                               "Your project and lockfile are unchanged."), removal);
        SetStyleRole(note, "muted");
        note->setWordWrap(true);
        rows->addWidget(note);
        usageTable = new QTreeWidget(removal);
        usageTable->setObjectName(QStringLiteral("PackageUsageTable"));
        usageTable->setAccessibleName(QStringLiteral("Scripts that still use this package"));
        usageTable->setHeaderLabels({QStringLiteral("Source"), QStringLiteral("Module"), QStringLiteral("Uses"),
                                     QStringLiteral("Action")});
        usageTable->setRootIsDecorated(false);
        usageTable->setUniformRowHeights(true);
        usageTable->setSelectionMode(QAbstractItemView::NoSelection);
        usageTable->setFrameShape(QFrame::NoFrame);
        rows->addWidget(usageTable);
        auto* actions = new QHBoxLayout();
        reviewReferences = new QPushButton(QStringLiteral("Review references"), removal);
        reviewReferences->setObjectName(QStringLiteral("PackageReviewReferences"));
        BindThemedIcon(reviewReferences, [this](const QIcon& icon) { reviewReferences->setIcon(icon); },
                       EditorIcon::Search, EditorIconSurface::Theme, EditorIconColor::Mono);
        actions->addWidget(reviewReferences);
        actions->addStretch(1);
        auto* keep = new QPushButton(QStringLiteral("Keep package"), removal);
        keep->setObjectName(QStringLiteral("PackageKeep"));
        actions->addWidget(keep);
        auto* remove = new QPushButton(QStringLiteral("Remove"), removal);
        remove->setObjectName(QStringLiteral("PackageRemoveBlocked"));
        remove->setEnabled(false);
        remove->setToolTip(QStringLiteral("Remove works once no script uses this package."));
        actions->addWidget(remove);
        rows->addLayout(actions);
        right->addWidget(removal);
        removal->hide();
        QObject::connect(keep, &QPushButton::clicked, removal, [this]
        {
            removalFor = {};
            removal->hide();
        });
        QObject::connect(reviewReferences, &QPushButton::clicked, removal, [this]
        {
            if (usageTable->topLevelItemCount() > 0) OpenReference(usageTable->topLevelItem(0));
        });
    }

    void OpenReference(QTreeWidgetItem* row)
    {
        const auto path = row->data(0, Qt::UserRole).toString().toStdString();
        if (openSource && !path.empty()) openSource(path, row->data(0, Qt::UserRole + 1).toInt());
    }

    /// Lists each place a script uses the module, with Open beside it, and
    /// returns how many scripts that is. Usages the analysis could not place
    /// in a file stay listed as they were.
    std::size_t FillUsage(QTreeWidget* table, const std::vector<PackageUsageLocation>& locations,
                          const std::string& module, const std::vector<std::string>& unplaced)
    {
        table->clear();
        std::vector<std::string> scripts;
        for (const auto& location : locations)
        {
            const auto file = location.sourcePath.filename().string();
            if (std::find(scripts.begin(), scripts.end(), location.sourcePath.generic_string()) == scripts.end())
                scripts.push_back(location.sourcePath.generic_string());
            auto* row = new QTreeWidgetItem(table, {
                QString::fromStdString(file) + QStringLiteral("  /  ") + QString::number(location.startLine),
                QString::fromStdString(location.module.empty() ? module : location.module),
                BlockName(location.apiId.empty() ? location.documentationId : location.apiId)});
            row->setData(0, Qt::UserRole, QString::fromStdString(location.sourcePath.generic_string()));
            row->setData(0, Qt::UserRole + 1, location.startLine);
            row->setToolTip(2, QString::fromStdString(location.documentationId));
            auto* open = new QToolButton(table);
            open->setObjectName(QStringLiteral("PackageUsageOpen"));
            open->setText(QStringLiteral("Open"));
            SetButtonKind(open, "link");
            open->setEnabled(static_cast<bool>(openSource));
            QObject::connect(open, &QToolButton::clicked, table, [this, row] { OpenReference(row); });
            table->setItemWidget(row, 3, open);
        }
        if (locations.empty())
            for (const auto& usage : unplaced)
                new QTreeWidgetItem(table, {QString::fromStdString(usage), QString::fromStdString(module)});
        FitRows(table, 3);
        return scripts.empty() ? unplaced.size() : scripts.size();
    }

    /// A short table shows every row instead of scrolling.
    static void FitRows(QTreeWidget* table, int sizedColumns)
    {
        for (int column = 0; column < sizedColumns; ++column) table->resizeColumnToContents(column);
        const int rowsHeight = table->topLevelItemCount() * (table->fontMetrics().height() + 14);
        table->setFixedHeight(table->header()->sizeHint().height() + rowsHeight + 4);
    }

    void ShowRemoval(const PackageTransactionReview& review)
    {
        removalFor = {review.packageId, review.module};
        const auto count = FillUsage(usageTable, review.usageLocations, review.module, review.usageImpact);
        // The review's analysis is fresh: Usage shows the same scripts.
        PackageUsageAnalysis read;
        read.passed = true;
        read.locations = review.usageLocations;
        if (review.usageLocations.empty()) read.usages = review.usageImpact;
        StoreUsage(removalFor, std::move(read));
        const auto name = LookOf(review.packageId).name;
        removalTitle->setText(count == 1 ? QStringLiteral("1 script still uses ") + name
                                         : QStringLiteral("%1 scripts still use ").arg(count) + name);
        reviewReferences->setEnabled(openSource && !review.usageLocations.empty());
        if (technicalDetails) detailTabs->setCurrentIndex(2);
        UpdatePreview();
    }

    void StoreUsage(const PackageWorkflowSelection& selection, PackageUsageAnalysis read)
    {
        for (auto& [module, known] : usageRead)
            if (module == selection)
            {
                known = std::move(read);
                return;
            }
        usageRead.emplace_back(selection, std::move(read));
    }

    [[nodiscard]] const PackageUsageAnalysis* UsageOf(const PackageWorkflowSelection& selection) const
    {
        for (const auto& [module, known] : usageRead)
            if (module == selection) return &known;
        return nullptr;
    }

    static QTreeWidget* MakeTable(QWidget* parent, const char* name, const QStringList& headers)
    {
        auto* table = new QTreeWidget(parent);
        table->setObjectName(QString::fromLatin1(name));
        table->setHeaderLabels(headers);
        table->setRootIsDecorated(false);
        table->setUniformRowHeights(true);
        table->setFrameShape(QFrame::NoFrame);
        return table;
    }

    static QWidget* MakePage(QWidget* parent, const char* name, const QString& kicker, QVBoxLayout*& rows)
    {
        auto* page = new QWidget(parent);
        page->setObjectName(QString::fromLatin1(name));
        rows = new QVBoxLayout(page);
        rows->setContentsMargins(0, 0, 0, 0);
        rows->setSpacing(8);
        rows->addWidget(MakeKickerLabel(kicker, page));
        page->hide();
        return page;
    }

    static QLabel* MakeNote(QWidget* parent, const char* name)
    {
        auto* note = new QLabel(parent);
        note->setObjectName(QString::fromLatin1(name));
        SetStyleRole(note, "muted");
        note->setWordWrap(true);
        note->setTextFormat(Qt::PlainText);
        return note;
    }

    void BuildPages(QVBoxLayout* right)
    {
        QVBoxLayout* rows = nullptr;
        modulesPage = MakePage(preview, "PackageModulesPage", QStringLiteral("Modules"), rows);
        moduleList = MakeTable(modulesPage, "PackageModuleList", {QStringLiteral("Module"),
            QStringLiteral("Version"), QStringLiteral("State"), QStringLiteral("Runtime")});
        moduleList->setAccessibleName(QStringLiteral("Modules of this package"));
        rows->addWidget(moduleList);
        auto* modulesNote = MakeNote(modulesPage, "PackageModulesNote");
        modulesNote->setText(QStringLiteral("A project adds a package one module at a time, "
                                            "and each module brings its own C# methods."));
        rows->addWidget(modulesNote);
        right->addWidget(modulesPage);
        QObject::connect(moduleList, &QTreeWidget::itemClicked, modulesPage, [this](QTreeWidgetItem* item)
        {
            const int index = item->data(0, Qt::UserRole).toInt();
            const auto* entry = BrowsedEntry();
            if (!entry || index < 0 || static_cast<std::size_t>(index) == entry->face) return;
            // A deeper module lives in the low level, on the overview.
            std::erase(deeperShut, entry->packageId);
            if (std::find(deeperOpen.begin(), deeperOpen.end(), entry->packageId) == deeperOpen.end())
                deeperOpen.push_back(entry->packageId);
            detailTabs->setCurrentIndex(0);
            UpdatePreview();
        });

        usagePage = MakePage(preview, "PackageUsagePage", QStringLiteral("Direct references"), rows);
        usageList = MakeTable(usagePage, "PackageUsageList", {QStringLiteral("Source"), QStringLiteral("Module"),
                                                             QStringLiteral("Uses"), QStringLiteral("Action")});
        usageList->setAccessibleName(QStringLiteral("Scripts that use this package"));
        usageList->setSelectionMode(QAbstractItemView::NoSelection);
        rows->addWidget(usageList);
        usageNote = MakeNote(usagePage, "PackageUsageNote");
        rows->addWidget(usageNote);
        right->addWidget(usagePage);

        historyPage = MakePage(preview, "PackageHistoryPage", QStringLiteral("Changes since the project opened"),
                               rows);
        historyList = MakeTable(historyPage, "PackageHistoryList", {QStringLiteral("Change"),
            QStringLiteral("Module"), QStringLiteral("Version")});
        historyList->setAccessibleName(QStringLiteral("Changes to this package"));
        historyList->setSelectionMode(QAbstractItemView::NoSelection);
        rows->addWidget(historyList);
        historyNote = MakeNote(historyPage, "PackageHistoryNote");
        rows->addWidget(historyNote);
        right->addWidget(historyPage);
        QObject::connect(detailTabs, &QTabBar::currentChanged, preview, [this] { ShowPage(); });
    }

    /// Shows the page the tabs pick; without technical details only the
    /// overview shows.
    void ShowPage()
    {
        const auto* row = BrowsedRow();
        const bool pages = technicalDetails && row;
        const int page = pages ? detailTabs->currentIndex() : 0;
        detailTabs->setVisible(pages);
        overviewPage->setVisible(page == 0);
        modulesPage->setVisible(page == 1);
        usagePage->setVisible(page == 2);
        historyPage->setVisible(page == 3);
        // Removing the low level is blocked on the same package's page.
        const bool blocked = row && !removalFor.packageId.empty() && browsing.packageId == removalFor.packageId;
        // With technical details, a blocked removal's scripts are on Usage, above it.
        removal->setVisible(blocked && (!technicalDetails || page == 2));
        usageTable->setVisible(!technicalDetails);
        if (!row) return;
        const auto* read = UsageOf(browsing);
        const auto scripts = read && read->passed ? FillUsage(usageList, read->locations, row->module, read->usages)
                                                  : 0;
        detailTabs->setTabText(2, scripts > 0 ? QStringLiteral("Usage  %1").arg(scripts) : QStringLiteral("Usage"));
        if (page == 1) ShowModules(*row);
        if (page == 2) ShowUsage(*row, read, scripts);
        if (page == 3) ShowHistory();
    }

    void ShowModules(const PackagesPanelRow& browsed)
    {
        moduleList->clear();
        for (std::size_t i = 0; i < model.Rows().size(); ++i)
        {
            const auto& row = model.Rows()[i];
            if (row.packageId != browsed.packageId) continue;
            auto* item = new QTreeWidgetItem(moduleList, {QString::fromStdString(row.module),
                QString::fromStdString(row.version), QString::fromStdString(row.state),
                QString::fromStdString(row.runtimeReadiness)});
            item->setData(0, Qt::UserRole, static_cast<int>(i));
            item->setToolTip(0, QStringLiteral("Show this module"));
            if (row.module == browsed.module)
            {
                auto font = item->font(0);
                font.setWeight(QFont::DemiBold);
                item->setFont(0, font);
            }
        }
        FitRows(moduleList, 4);
    }

    void ShowUsage(const PackagesPanelRow& row, const PackageUsageAnalysis* read, std::size_t scripts)
    {
        const auto name = LookOf(row.packageId).name;
        usageList->setVisible(scripts > 0);
        usageNote->setVisible(scripts == 0);
        if (scripts > 0) return;
        if (!row.enabled)
            usageNote->setText(QStringLiteral("Add %1 to the project to call it from scripts.").arg(name));
        else if (read && read->passed)
            usageNote->setText(QStringLiteral("No script uses %1, so you can remove it.").arg(name));
        else if (read)
            usageNote->setText(QString::fromStdString(read->message));
        else if (!controller)
            usageNote->setText(QStringLiteral("Open a project to see which scripts use %1.").arg(name));
        else if (usageWatcher->isRunning())
            usageNote->setText(QStringLiteral("Looking for scripts that use %1...").arg(name));
        else if (watcher->isRunning() || controller->Snapshot().active)
            usageNote->setText(QStringLiteral("Scripts show here once the package change finishes."));
        else
        {
            // Read once a module's Usage page opens; the result stays until
            // the packages change.
            usageFor = browsing;
            usageNote->setText(QStringLiteral("Looking for scripts that use %1...").arg(name));
            usageWatcher->setFuture(QtConcurrent::run([controller = controller, selection = usageFor]
            { return controller->AnalyzeUsage(selection); }));
            SyncActions();
        }
    }

    void ShowHistory()
    {
        historyList->clear();
        const auto name = LookOf(browsing.packageId).name;
        if (workflow && !watcher->isRunning())
        {
            const auto& history = workflow->History();
            const auto applied = workflow->HistoryCursor();
            for (std::size_t i = history.size(); i-- > 0;)
            {
                const auto& change = history[i];
                if (change.packageId != browsing.packageId) continue;
                QString what = change.operation == PackageModuleOperation::Enable ? QStringLiteral("Added")
                                                                                  : QStringLiteral("Removed");
                if (i >= applied) what += QStringLiteral(", then undone");
                new QTreeWidgetItem(historyList, {what, QString::fromStdString(change.module),
                                                  QString::fromStdString(change.version)});
            }
        }
        FitRows(historyList, 3);
        const bool none = historyList->topLevelItemCount() == 0;
        historyList->setVisible(!none);
        historyNote->setText(none ? QStringLiteral("No changes to %1 since the project opened.").arg(name)
                                  : QStringLiteral("Newest first. Package Undo and Redo walk this list."));
    }

    void ShowReview(const PackageTransactionReview& review)
    {
        if (review.blocked)
        {
            // A rejected removal already released its lease; its references
            // show beside the package instead of in a window.
            ShowRemoval(review);
            return;
        }
        if (reviewDialog) reviewDialog->close();
        const auto snapshot = controller->Snapshot();
        auto* dialog = new PackageReviewDialog(review, snapshot.canApply,
            technicalDetails, widget);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        reviewDialog = dialog;
        if (review.blocked)
        {
            // A rejected disable already released its lease. Closing this
            // explanation must never cancel a subsequent transaction.
            dialog->show();
            return;
        }
        QObject::connect(dialog, &QDialog::accepted, widget, [this]
        { Start([controller = controller] { return controller->Apply(); }); });
        QObject::connect(dialog, &QDialog::rejected, widget, [this]
        { Start([controller = controller] { return controller->Cancel(); }); });
        dialog->show();
    }

    void ShowRecovery()
    {
        if (!controller) return;
        const auto recovery = controller->InspectRecovery();
        if (recoveryDialog) recoveryDialog->close();
        auto* dialog = new PackageRecoveryDialog(recovery, widget);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        recoveryDialog = dialog;
        if (!recovery.empty())
        {
            const auto journal = recovery.front().journalPath;
            QObject::connect(dialog, &QDialog::accepted, widget,
                [this, journal]
                { Start([controller = controller, journal]
                    { return controller->RetryRecovery(journal); }); });
        }
        dialog->show();
    }

    void SyncActions()
    {
        const auto selected = rows->selectedItems();
        const auto index = selected.empty() ? -1
            : rows->indexOfTopLevelItem(selected.front());
        const auto snapshot = controller ? controller->Snapshot()
            : PackageWorkflowControllerSnapshot{};
        const bool idle = !watcher->isRunning() && !snapshot.active &&
            snapshot.state == PackageWorkflowControllerState::Ready;
        enable->setEnabled(idle && index >= 0 &&
            model.Rows()[static_cast<std::size_t>(index)].canEnable);
        disable->setEnabled(idle && index >= 0 &&
            model.Rows()[static_cast<std::size_t>(index)].canDisable);
        retry->setVisible(snapshot.canRetry);
        retry->setEnabled(!watcher->isRunning() && snapshot.canRetry);
        recover->setEnabled(!watcher->isRunning() &&
            snapshot.state == PackageWorkflowControllerState::RecoveryRequired);
        undo->setEnabled(!watcher->isRunning() && snapshot.canUndo);
        redo->setEnabled(!watcher->isRunning() && snapshot.canRedo);
        rows->setEnabled(idle);
        browser->setEnabled(idle);
        rescan->setEnabled(controller && idle && !model.BusyOrUnavailable());
        const auto* row = BrowsedRow();
        change->setEnabled(controller && idle && row &&
            (row->canEnable || row->canDisable));
        for (const auto& [button, deeperIndex] : deeperButtons)
        {
            const auto* deeperRow = deeperIndex < model.Rows().size() ? &model.Rows()[deeperIndex] : nullptr;
            button->setEnabled(controller && idle && deeperRow && (deeperRow->canEnable || deeperRow->canDisable));
        }
        if (!snapshot.active && !snapshot.message.empty())
            status->setText(QString::fromStdString(snapshot.message));
        else if (snapshot.active && !snapshot.progress.empty())
            status->setText(QString::fromStdString(snapshot.progress));
        else if (snapshot.state == PackageWorkflowControllerState::AwaitingReview)
            status->setText(QStringLiteral("Review the pending change"));
        else if (model.BusyOrUnavailable())
            status->setText(QStringLiteral("Save your changes or refresh the project to edit packages."));
        else
            status->setText(QStringLiteral("Ready"));
    }

    void Refresh()
    {
        // During worker updates the catalog is being replaced. Only read
        // immutable controller snapshots until the operation completes.
        if (watcher->isRunning() || (controller && controller->Snapshot().active))
        {
            SyncActions();
            return;
        }
        // Programmatic selection must not feed back into controller->Select().
        const QSignalBlocker updating(rows);
        if (!catalog || !readiness)
        {
            localWarnings->hide();
            if (!model.Rows().empty())
            {
                model = {};
                rows->clear();
                RebuildBrowser();
            }
            SyncActions();
            return;
        }

        const auto& skipped = catalog->LocalWarnings();
        localWarnings->setVisible(!skipped.empty());
        if (!skipped.empty())
        {
            localWarnings->setText(QStringLiteral("Skipped local data (%1) · %2")
                .arg(static_cast<qulonglong>(skipped.size()))
                .arg(QString::fromStdString(skipped.front())));
            localWarnings->setToolTip(Lines(skipped).toHtmlEscaped());
        }
        if (model.Refresh(*catalog, *readiness))
        {
            usageRead.clear();
            RebuildRows();
            RebuildBrowser();
        }

        if (controller)
        {
            const auto selected = controller->Snapshot().selection;
            const auto& data = model.Rows();
            const auto matches = [&](const PackagesPanelRow& row)
            { return row.packageId == selected.packageId && row.module == selected.module; };
            const auto items = rows->selectedItems();
            const int index = items.isEmpty() ? -1 : rows->indexOfTopLevelItem(items.front());
            if (index < 0 || static_cast<std::size_t>(index) >= data.size() ||
                !matches(data[static_cast<std::size_t>(index)]))
            {
                if (!items.isEmpty()) rows->clearSelection();
                if (!selected.packageId.empty())
                {
                    for (std::size_t i = 0; i < data.size(); ++i)
                    {
                        if (!matches(data[i])) continue;
                        rows->topLevelItem(static_cast<int>(i))->setSelected(true);
                        break;
                    }
                }
            }
        }
        SyncActions();
    }

    void RebuildRows()
    {
        rows->clear();
        for (const auto& row : model.Rows())
        {
            auto* item = new QTreeWidgetItem({
                QString::fromStdString(row.packageId),
                QString::fromStdString(row.version),
                QString::fromStdString(row.module),
                QString::fromStdString(row.state),
                QString::fromStdString(row.runtimeReadiness),
                QString::fromStdString(row.capabilities),
                QString::fromStdString(row.license),
                QString::fromStdString(row.trust)});
            rows->addTopLevelItem(item);
        }
    }

    const PackagesPanelRow* BrowsedRow() const
    {
        const auto* item = browser->currentItem();
        if (!item) return nullptr;
        const int index = item->data(Qt::UserRole).toInt();
        if (index < 0 || static_cast<std::size_t>(index) >= model.Rows().size())
            return nullptr;
        return &model.Rows()[static_cast<std::size_t>(index)];
    }

    [[nodiscard]] bool InProject() const { return tabs->currentIndex() == 1; }
    [[nodiscard]] bool LocalData() const { return kinds->currentRow() == 1; }

    /// True when a search finds the row by its name, id, module, access,
    /// origin or one of its methods.
    [[nodiscard]] static bool Matches(const PackagesPanelRow& row, const QString& query)
    {
        if (query.isEmpty()) return true;
        const auto has = [&](const std::string& value)
        { return QString::fromStdString(value).contains(query, Qt::CaseInsensitive); };
        return LookOf(row.packageId).name.contains(query, Qt::CaseInsensitive) || has(row.packageId) ||
            has(row.module) || has(row.capabilities) || has(row.origin) ||
            std::any_of(row.previewBlockApiIds.begin(), row.previewBlockApiIds.end(), has);
    }

    /// One item a package: the library shows its easy way, and the low
    /// level waits inside it.
    void RebuildBrowser()
    {
        const QSignalBlocker updating(browser);
        browser->clear();
        const auto query = search->text().trimmed();
        const auto& data = model.Rows();
        const auto& entries = model.Entries();
        std::vector<std::size_t> shown;
        for (std::size_t e = 0; e < entries.size(); ++e)
        {
            const auto& entry = entries[e];
            const auto& face = data[entry.face];
            const auto any = [&](auto&& test)
            {
                return test(face) || std::any_of(entry.deeper.begin(), entry.deeper.end(),
                                                 [&](std::size_t row) { return test(data[row]); });
            };
            if (InProject() && !any([](const PackagesPanelRow& row) { return row.enabled; })) continue;
            if (LocalData() && face.trust != "ProjectLocalData") continue;
            if (!any([&](const PackagesPanelRow& row) { return Matches(row, query); })) continue;
            shown.push_back(e);
        }
        // Technical details group what ships with Saga apart from the project's own.
        if (technicalDetails)
            std::stable_partition(shown.begin(), shown.end(),
                                  [&](std::size_t e) { return BuiltIn(data[entries[e].face]); });
        int restore = -1;
        int first = -1;
        for (std::size_t n = 0; n < shown.size(); ++n)
        {
            const auto& entry = entries[shown[n]];
            const auto& row = data[entry.face];
            const auto look = LookOf(row);
            if (technicalDetails && (n == 0 || BuiltIn(data[entries[shown[n - 1]].face]) != BuiltIn(row)))
            {
                auto* group = new QListWidgetItem(BuiltIn(row) ? QStringLiteral("Built in")
                                                               : QStringLiteral("Project"), browser);
                group->setData(kGroupRole, true);
                group->setData(Qt::UserRole, -1);
                group->setData(kEntryRole, -1);
                group->setFlags(Qt::NoItemFlags);
            }
            if (first < 0) first = browser->count();

            auto* item = new QListWidgetItem(MakeEditorIcon(IconOf(row, look),
                EditorIconSurface::Theme, EditorIconColor::Category, technicalDetails ? 24 : 48), look.name, browser);
            item->setData(Qt::UserRole, static_cast<int>(entry.face));
            item->setData(kEntryRole, static_cast<int>(shown[n]));
            const bool anyEnabled = row.enabled || std::any_of(entry.deeper.begin(), entry.deeper.end(),
                [&](std::size_t deeperRow) { return data[deeperRow].enabled; });
            // A card says "In project" on its button instead.
            item->setData(kDescriptionRole, anyEnabled && technicalDetails
                                                ? QStringLiteral("In project  \u00B7  ") + look.description
                                                : look.description);
            item->setData(kKindRole, KindOf(row, look));
            item->setData(kTintRole, TintOf(KindOf(row, look), row.packageId));
            if (BuiltIn(row))
                item->setData(kArtRole, QString::fromStdString(row.packageId));
            item->setData(kActionRole, row.enabled ? 2 : (row.canEnable ? 1 : 0));
            const bool lowLevel = std::any_of(entry.deeper.begin(), entry.deeper.end(),
                [&](std::size_t deeperRow) { return PackagesPanelViewModel::IsLowLevel(data[deeperRow].module); });
            const bool lowOn = std::any_of(entry.deeper.begin(), entry.deeper.end(), [&](std::size_t deeperRow)
            { return PackagesPanelViewModel::IsLowLevel(data[deeperRow].module) && data[deeperRow].enabled; });
            item->setData(kDeeperRole, lowOn ? 2 : (lowLevel ? 1 : 0));
            QString tip = QString::fromStdString(row.packageId + " / " + row.module);
            for (const auto deeperRow : entry.deeper)
                tip += QStringLiteral(" + ") + QString::fromStdString(data[deeperRow].module);
            item->setToolTip(tip);
            if (row.packageId == browsing.packageId &&
                (row.trust != "ProjectLocalData" || row.module == browsing.module))
                restore = browser->count() - 1;
        }
        if (first >= 0) browser->setCurrentRow(restore >= 0 ? restore : first);
        count->setText(shown.size() == 1 ? QStringLiteral("1 package")
                                         : QStringLiteral("%1 packages").arg(shown.size()));
        UpdatePreview();
        SyncActions();
    }

    /// The easy way's methods, drawn as the blocks they become.
    void ShowBlocks(const std::vector<std::string>& apiIds, const QString& kind = {})
    {
        auto* rows = blocks->layout();
        while (auto* old = rows->takeAt(0))
        {
            delete old->widget();
            delete old;
        }
        for (const auto& apiId : apiIds)
        {
            auto* block = new PackageBlockChip(BlockName(apiId), BlockColours(apiId, kind), blocks);
            block->setToolTip(QString::fromStdString(apiId));
            rows->addWidget(block);
        }
        blocks->setVisible(!apiIds.empty());
    }

    /// Clears the details for when no package is browsed.
    void ShowNothing(const QString& title, const QString& note)
    {
        heading->setText(title);
        detailIcon->clear();
        version->clear();
        description->setText(note);
        description->show();
        blocksKicker->hide();
        blocksNote->hide();
        ShowBlocks({});
        accessBox->hide();
        afterBox->hide();
        ShowDeeper(nullptr);
        identity->hide();
        info->clear();
        change->hide();
        ShowPage();
    }

    void UpdatePreview()
    {
        const auto* row = BrowsedRow();
        if (!row)
        {
            ShowNothing(model.Rows().empty() ? QStringLiteral("No modules available")
                                             : QStringLiteral("No matching modules"),
                        LocalData() && search->text().trimmed().isEmpty()
                            ? QStringLiteral("Place a JSON data library in Packages/<id>/package.json "
                                             "inside the project, then click Refresh.")
                            : QString());
            return;
        }
        browsing = {row->packageId, row->module};
        const auto look = LookOf(*row);
        identity->setVisible(technicalDetails);
        identity->setText(QString::fromStdString(row->packageId) + QStringLiteral("  /  ") + OriginName(*row));
        detailIcon->setPixmap(MakeEditorIcon(IconOf(*row, look), EditorIconSurface::Theme,
                                             EditorIconColor::Category, 32).pixmap(32, 32));
        heading->setText(look.name);
        version->setText(QString::fromStdString(row->version));
        // A creator sees what it does; the version and ids are for technical details.
        version->setVisible(technicalDetails);
        change->show();
        const bool localData = row->trust == "ProjectLocalData";
        const bool adds = !(localData && row->localSourceHash.empty()) && !row->enabled;
        // The packages named by their card names, as "Tween and Camera".
        const auto names = [](const std::vector<std::string>& ids) -> QString
        {
            QStringList list;
            for (const auto& id : ids) list << LookOf(id).name;
            if (list.size() < 2) return list.join(QString());
            const auto last = list.takeLast();
            return list.join(QStringLiteral(", ")) + QStringLiteral(" and ") + last;
        };
        const bool broughtIn = row->enabled && !row->requiredBy.empty();
        change->setText(localData && row->localSourceHash.empty() ? QStringLiteral("Project data")
            : broughtIn ? QStringLiteral("Comes with ") + names(row->requiredBy)
            : row->required && row->enabled ? QStringLiteral("Required by project")
            : row->enabled ? QStringLiteral("Review removal") : QStringLiteral("Add to project"));
        // Adding is the page's one main action; removal waits behind a review.
        SetButtonKind(change, adds ? "accent" : "");
        // What it does, then what it gives: how many commands, or a first line to try.
        QString about = look.description;
        if (row->commands > 0)
            about += (row->commands == 1 ? QStringLiteral("\nAdds 1 command.")
                                         : QStringLiteral("\nAdds %1 commands.").arg(row->commands));
        if (!row->example.empty())
            about += QStringLiteral("\nTry it in C#: ") + QString::fromStdString(row->example);
        // What it stands on, and why it is here when nobody added it.
        if (!row->dependsOn.empty())
            about += QStringLiteral("\nBuilds on %1, which comes with it.").arg(names(row->dependsOn));
        if (broughtIn)
            about += QStringLiteral("\n%1 brought it in. It leaves when nothing needs it.")
                         .arg(names(row->requiredBy));
        description->setText(about);
        // A package Saga doesn't describe has only its id, which technical
        // details already show above.
        description->setVisible(!technicalDetails || about != QString::fromStdString(row->packageId));

        const auto kind = KindOf(*row, look);
        const auto& apiIds = row->previewBlockApiIds;
        const auto* entry = BrowsedEntry();
        blocksKicker->setVisible(!apiIds.empty());
        // High level, the easy way: what adding the package gives, as blocks. A package
        // adds C# methods; the Code Box shows them as blocks too.
        blocksKicker->setText(((entry && !entry->deeper.empty() ? QStringLiteral("High level  /  ") : QString()) +
                               (apiIds.size() == 1 ? QStringLiteral("1 block") : QStringLiteral("%1 blocks")
                                                                                      .arg(apiIds.size()))).toUpper());
        blocksNote->setVisible(!apiIds.empty());
        // Where a creator finds them, in their words: the Code Box, then C#.
        blocksNote->setText((apiIds.size() == 1 ? QStringLiteral("It shows up in the Code Box under %1. ")
                                                : QStringLiteral("They show up in the Code Box under %1. "))
                                .arg(look.blocksIn.isEmpty() ? kind : look.blocksIn) +
                            QStringLiteral("Scripts can call them in C# too."));
        ShowBlocks(apiIds, look.blocksIn.isEmpty() ? kind : look.blocksIn);
        afterBox->setVisible(technicalDetails && !apiIds.empty() && !localData);
        afterPath->setText(QStringLiteral("Blocks  /  ") + kind + QStringLiteral("  /  ") + look.name);

        QString infoText = QString::fromStdString(row->module) + QStringLiteral("\n") +
            QString::fromStdString(row->packageId) + QStringLiteral("  \u00B7  ") +
            QString::fromStdString(row->origin) + QStringLiteral("\n") +
            QString::fromStdString(row->license) + QStringLiteral("  \u00B7  ") +
            QString::fromStdString(row->trust);
        if (localData)
        {
            accessBox->hide();
            ShowDeeper(nullptr);
            infoText = QStringLiteral("Local data library\n%1/package.json\nLicense: %2\n\n"
                                      "Exports JSON data only. Removing a module keeps its source file.")
                .arg(QString::fromStdString(row->origin), QString::fromStdString(row->license));
            if (row->localSourceHash.empty())
                infoText += QStringLiteral("\n\nUpdate the package tools and refresh to edit this library.");
            else if (technicalDetails)
                infoText += QStringLiteral("\n\n") + QString::fromStdString(row->localSourceHash);
            ShowFacts(infoText);
            ShowPage();
            return;
        }

        // What it may do in the game, in plain words, once per sentence.
        accessBox->show();
        QStringList sentences;
        bool reachesOut = false;
        // The row joins the declared capabilities with ", ".
        for (const auto& part : QString::fromStdString(row->capabilities).split(QStringLiteral(", "),
                                                                                  Qt::SkipEmptyParts))
        {
            const auto capability = part.toStdString();
            const auto sentence = AccessSentence(capability);
            if (!sentences.contains(sentence)) sentences << sentence;
            reachesOut = reachesOut || ReachesOut(capability);
        }
        if (row->required && row->enabled)
            sentences.prepend(QStringLiteral("Provides the managed runtime reference."));
        // A project code package's C# runs inside Saga's safe rules; anything
        // more is a permission listed above and asked for when it is added.
        if (row->trust == "ProjectLocalCode")
            sentences.prepend(QStringLiteral("Its C# follows Saga's safe rules: no native code and no "
                                             "access to other scripts."));
        access->setText(sentences.isEmpty() ? QStringLiteral("Asks for no access to your game.")
                                            : sentences.join('\n'));
        accessNote->setText(reachesOut ? QStringLiteral("Uses the network or files.")
                                       : QStringLiteral("No network or file access requested."));
        // Only something a creator should know stays: that it reaches outside the game.
        accessNote->setVisible(technicalDetails || reachesOut);
        accessBox->setToolTip(QString::fromStdString(row->capabilities));
        infoText += QStringLiteral("\nRuntime: ") + QString::fromStdString(row->runtimeReadiness);
        if (entry)
            for (const auto deeperRow : entry->deeper)
            {
                const auto& other = model.Rows()[deeperRow];
                infoText += QStringLiteral("\n") + QString::fromStdString(other.module) + QStringLiteral("  \u00B7  ") +
                    QString::fromStdString(other.state);
            }
        ShowFacts(infoText);
        ShowDeeper(entry);
        ShowPage();
    }

    /// The module, id, origin, license and trust: shown with technical
    /// details, and on the package's name as a tooltip otherwise.
    void ShowFacts(const QString& facts)
    {
        info->setText(facts);
        info->setVisible(technicalDetails);
        if (infoRule) infoRule->setVisible(technicalDetails);
        heading->setToolTip(facts);
    }

    /// The library shows packages as picture cards; technical details keep
    /// the denser one-row list beside the module table.
    void ApplyBrowserMode()
    {
        if (technicalDetails)
        {
            browser->setViewMode(QListView::ListMode);
            browser->setFlow(QListView::TopToBottom);
            browser->setWrapping(false);
            browser->setGridSize(QSize());
            browser->setUniformItemSizes(false);
            browser->setItemDelegate(rowDelegate);
        }
        else
        {
            browser->setViewMode(QListView::IconMode);
            browser->setFlow(QListView::LeftToRight);
            browser->setWrapping(true);
            browser->setResizeMode(QListView::Adjust);
            browser->setMovement(QListView::Static);
            browser->setGridSize(QSize(PackageCardDelegate::kWidth, PackageCardDelegate::kHeight));
            browser->setUniformItemSizes(true);
            browser->setItemDelegate(cardDelegate);
        }
        browser->setMouseTracking(true);
        // The cards take the room; technical details give it to the details.
        if (columns && columns->count() == 3)
        {
            columns->setStretchFactor(0, 0);
            columns->setStretchFactor(1, technicalDetails ? 2 : 4);
            columns->setStretchFactor(2, technicalDetails ? 3 : 2);
        }
    }

    void AddFromCard(int row)
    {
        if (row < 0 || static_cast<std::size_t>(row) >= model.Rows().size()) return;
        for (int i = 0; i < browser->count(); ++i)
            if (browser->item(i)->data(Qt::UserRole).toInt() == row)
            {
                browser->setCurrentRow(i);
                break;
            }
        ReviewModule();
    }

    void ReviewModule()
    {
        const auto* item = browser->currentItem();
        if (item) ReviewRow(static_cast<std::size_t>(std::max(0, item->data(Qt::UserRole).toInt())));
    }

    /// Adds or removes one module after its review: the easy way's face,
    /// or one of its deeper modules.
    void ReviewRow(std::size_t index)
    {
        if (index >= model.Rows().size()) return;
        const auto* row = &model.Rows()[index];
        if (!controller || watcher->isRunning() ||
            (!row->canEnable && !row->canDisable)) return;
        const auto operation = row->enabled ? PackageModuleOperation::Disable
                                            : PackageModuleOperation::Enable;
        controller->Select({row->packageId, row->module});
        Start([controller = controller, operation]
            { return controller->PrepareSelected(operation); });
    }

    void AttachController(PackageWorkflowController* next)
    {
        DetachController();
        controller = next;
        if (!controller) return;
        QPointer<QWidget> target = widget;
        subscription = controller->Subscribe([this, target](const auto&)
        {
            if (!target) return;
            QMetaObject::invokeMethod(target, [this, target]
            { if (target) Refresh(); }, Qt::QueuedConnection);
        });
    }

    void DetachController()
    {
        if (controller && subscription !=
            PackageWorkflowController::InvalidChangeSubscription)
            controller->Unsubscribe(subscription);
        subscription = PackageWorkflowController::InvalidChangeSubscription;
        controller = nullptr;
    }

    void StopAndWait()
    {
        for (QFutureWatcherBase* running : {static_cast<QFutureWatcherBase*>(watcher),
                                            static_cast<QFutureWatcherBase*>(usageWatcher)})
        {
            if (!running || !running->isRunning()) continue;
            if (controller) controller->RequestCancellation();
            running->waitForFinished();
        }
    }
};

PackagesPanel::PackagesPanel() : impl_(std::make_unique<Impl>()) {}
PackagesPanel::~PackagesPanel() = default;
PanelId PackagesPanel::GetPanelId() const { return "saga.panel.packages"; }
std::string PackagesPanel::GetTitle() const { return "Packages"; }
QWidget* PackagesPanel::Widget() const noexcept { return impl_->widget; }
void PackagesPanel::OnInit() { Refresh(); }
void PackagesPanel::OnShutdown() { impl_->StopAndWait(); }
void PackagesPanel::SetCatalog(PackageStateCatalog* catalog) noexcept
{ impl_->catalog = catalog; }
void PackagesPanel::SetReadiness(ProjectReadinessSession* readiness) noexcept
{ impl_->readiness = readiness; }
void PackagesPanel::SetWorkflow(PackageModuleWorkflow* workflow) noexcept
{ impl_->workflow = workflow; }
void PackagesPanel::SetController(PackageWorkflowController* controller) noexcept
{ impl_->AttachController(controller); }
void PackagesPanel::SetCommandDispatcher(CommandDispatcher* dispatcher) noexcept
{ impl_->dispatcher = dispatcher; }
bool PackagesPanel::Busy() const
{ return impl_ && impl_->watcher && impl_->watcher->isRunning(); }
void PackagesPanel::OpenOrRefresh()
{ impl_->Start([controller = impl_->controller]
    { return controller->OpenOrRefresh(); }); }
void PackagesPanel::EnableSelected()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareSelected(PackageModuleOperation::Enable); }); }
void PackagesPanel::DisableSelected()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareSelected(PackageModuleOperation::Disable); }); }
void PackagesPanel::RetryRefresh()
{ impl_->Start([controller = impl_->controller]
    { return controller->RetryRefresh(); }); }
void PackagesPanel::InspectRecovery() { impl_->ShowRecovery(); }
void PackagesPanel::Undo()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareUndo(); }); }
void PackagesPanel::Redo()
{ impl_->Start([controller = impl_->controller]
    { return controller->PrepareRedo(); }); }
void PackagesPanel::Refresh() { impl_->Refresh(); }
void PackagesPanel::SetOpenSourceHandler(std::function<void(const std::string&, int)> open)
{ impl_->openSource = std::move(open); }
void PackagesPanel::ShowRemovalReview(const PackageTransactionReview& review)
{ impl_->ShowRemoval(review); }
void PackagesPanel::SetTechnicalDetails(bool technicalDetails)
{
    impl_->technicalDetails = technicalDetails;
    impl_->technical->setVisible(technicalDetails);
    impl_->ApplyBrowserMode();
    impl_->RebuildBrowser();
}
}
