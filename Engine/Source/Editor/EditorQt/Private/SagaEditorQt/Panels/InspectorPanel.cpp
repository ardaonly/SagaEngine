// SPDX-License-Identifier: MPL-2.0
/// @file InspectorPanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/InspectorPanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/InspectorPanel.h"

#include "SagaEditor/InspectorEditing/ComponentEditorRegistry.h"
#include "SagaEditor/InspectorEditing/InspectorBinder.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/ModelFormat.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Scripting/BehaviorSettings.h"
#include "SagaEditor/Scripting/CSharpOutline.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"
#include "EntityIcon.h"
#include "CharacterAnimationRows.h"
#include "ModelAnimationInspector.h"

#include <QButtonGroup>
#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QHash>
#include <QSlider>
#include <QSpinBox>
#include <QFontMetrics>
#include <QPainter>
#include <QRegularExpression>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QIcon>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QMessageBox>
#include <QPointer>
#include <QToolButton>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <filesystem>
#include <system_error>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <utility>
#include <string_view>
#include <tuple>

namespace SagaEditor
{
namespace
{
const QString kNothingSelected =
    QStringLiteral("Select an object in the scene or in Objects, or add one with + Add.");

/// An on/off switch as in the editor design: a box in Saga blue with the
/// knob on the right when on, an outline with the knob on the left when off.
class InspectorSwitch final : public QCheckBox
{
public:
    using QCheckBox::QCheckBox;

    [[nodiscard]] QSize sizeHint() const override { return {30, 16}; }
    [[nodiscard]] QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        const QRect box(0, (height() - 16) / 2, 30, 16);
        const QColor accent(QStringLiteral("#1F5EFF"));
        const QColor line = palette().color(QPalette::Mid);
        const bool on = isChecked();
        const QColor edge = isEnabled() ? (on ? accent : line) : line;
        painter.fillRect(box, on ? edge : palette().color(QPalette::Base));
        painter.setPen(edge);
        painter.drawRect(box.adjusted(0, 0, -1, -1));
        const QRect knob = on ? QRect(box.right() - 12, box.top() + 3, 10, 10)
                              : QRect(box.left() + 3, box.top() + 3, 10, 10);
        painter.fillRect(knob, on ? QColor(Qt::white) : edge);
        if (hasFocus())
        {
            painter.setPen(QPen(accent, 1, Qt::DotLine));
            painter.drawRect(box.adjusted(-2, -2, 1, 1));
        }
    }

    bool hitButton(const QPoint& at) const override { return rect().contains(at); }
};

/// A line that opens and closes what is under it: the words on the left,
/// a small arrow on the right that points down while it is open.
class DisclosureRow final : public QAbstractButton
{
public:
    explicit DisclosureRow(const QString& text, QWidget* parent) : QAbstractButton(parent)
    {
        setText(text);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    [[nodiscard]] QSize sizeHint() const override
    {
        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        return {QFontMetrics(bold).horizontalAdvance(text()) + 24, QFontMetrics(bold).height() + 16};
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing, true);
        QFont bold = font();
        bold.setWeight(QFont::DemiBold);
        painter.setFont(bold);
        const QColor ink = palette().color(QPalette::WindowText);
        painter.setPen(ink);
        painter.drawText(rect().adjusted(0, 0, -20, 0), Qt::AlignLeft | Qt::AlignVCenter, text());
        const QPointF centre(width() - 8.0, height() / 2.0);
        QPolygonF arrow;
        if (isChecked())
            arrow << centre + QPointF(-4, -2) << centre + QPointF(4, -2) << centre + QPointF(0, 3);
        else
            arrow << centre + QPointF(-2, -4) << centre + QPointF(3, 0) << centre + QPointF(-2, 4);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ink);
        painter.drawPolygon(arrow);
    }
};

/// A setting's unit as the creator reads it: "deg/s" is "°/s".
QString DisplayUnit(const std::string& unit)
{
    auto text = QString::fromStdString(unit);
    text.replace(QStringLiteral("deg"), QString(QChar(0x00B0)));
    return text;
}

/// "3 m", "90 °/s": a number with its unit, as the design writes it.
QString WithUnit(double value, const std::string& unit)
{
    const auto number = QString::number(value, 'g', 6);
    return unit.empty() ? number : number + QLatin1Char(' ') + DisplayUnit(unit);
}

/// What a behavior's script says it does: the /// summary right above its
/// class, in one paragraph, without the XML tags around it.
QString BehaviorSummary(const std::string& source)
{
    std::vector<std::string> lines;
    std::istringstream stream(source);
    for (std::string line; std::getline(stream, line);)
    {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
    }
    const auto trimmed = [](const std::string& line)
    {
        const auto first = line.find_first_not_of(" \t");
        return first == std::string::npos ? std::string{} : line.substr(first);
    };
    for (std::size_t index = 0; index < lines.size(); ++index)
    {
        const auto text = trimmed(lines[index]);
        if (text.find("class ") == std::string::npos || text.rfind("//", 0) == 0) continue;
        QStringList words;
        for (std::size_t above = index; above-- > 0;)
        {
            const auto line = trimmed(lines[above]);
            if (line.rfind('[', 0) == 0) continue; // An attribute between the comment and the class.
            if (line.rfind("///", 0) != 0) break;
            words.prepend(QString::fromStdString(line.substr(3)));
        }
        QString summary = words.join(QLatin1Char(' '));
        summary.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
        return summary.simplified();
    }
    return {};
}

/// One value as JSON text, such as 60, true or "Perspective".
std::string ToJsonText(const QJsonValue& value)
{
    const auto text = QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact);
    return text.mid(1, text.size() - 2).toStdString();
}

bool IsNumberVector(const QJsonValue& value)
{
    if (!value.isArray()) return false;
    const auto array = value.toArray();
    if (array.isEmpty() || array.size() > 4) return false;
    for (const auto& item : array) if (!item.isDouble()) return false;
    return true;
}

QJsonObject ParseComponent(const SceneComponentReadModel& component)
{
    return QJsonDocument::fromJson(QByteArray::fromStdString(component.canonicalProperties)).object();
}

bool HasGlbMesh(const SceneEntityReadModel& entity)
{
    for (const auto& component : entity.components)
    {
        if (component.type != "MeshRenderer") continue;
        const auto mesh = ParseComponent(component).value(QStringLiteral("meshAssetId")).toString();
        if (!mesh.endsWith(QStringLiteral(".mesh"))) continue;
        const auto* format = ModelFormatForId(mesh.chopped(5).toStdString());
        if (format && format->reader == ModelReader::Glb) return true;
    }
    return false;
}

/// "behavior://project/starter-arena.door-controller" reads "Door Controller":
/// the last part of the address, in words.
QString ReadableReference(const QString& id)
{
    QString name = id.section(QStringLiteral("://"), 1).section(QLatin1Char('/'), -1)
                       .section(QLatin1Char('.'), -1);
    name.replace(QLatin1Char('-'), QLatin1Char(' ')).replace(QLatin1Char('_'), QLatin1Char(' '));
    QStringList words = name.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (auto& word : words) word[0] = word[0].toUpper();
    return words.isEmpty() ? id : words.join(QLatin1Char(' '));
}

/// What a behavior may touch, such as "Changes game state and object positions".
QString ReadableCapabilities(const QJsonArray& capabilities)
{
    static const std::pair<QLatin1String, QLatin1String> areas[] = {
        {QLatin1String("Gameplay.State"), QLatin1String("game state")},
        {QLatin1String("World.Transform"), QLatin1String("object positions")},
        {QLatin1String("Gameplay.Transform"), QLatin1String("object positions")},
        {QLatin1String("World.Physics"), QLatin1String("physics")},
        {QLatin1String("World.Appearance"), QLatin1String("how things look")},
        {QLatin1String("Gameplay.Input"), QLatin1String("player input")},
        {QLatin1String("Gameplay.Inventory"), QLatin1String("the inventory")},
        {QLatin1String("Gameplay.Configuration"), QLatin1String("settings")},
        {QLatin1String("Gameplay.Quest"), QLatin1String("quests")},
    };
    QStringList changes;
    QStringList reads;
    for (const auto& item : capabilities)
    {
        const auto id = item.toString();
        const auto area = id.section(QLatin1Char('.'), 0, 1);
        QString what = area.section(QLatin1Char('.'), 1).toLower();
        for (const auto& [engineName, shownName] : areas)
            if (area == engineName) what = shownName;
        if (what.isEmpty()) continue;
        auto& list = id.section(QLatin1Char('.'), 2) == QLatin1String("Read") ? reads : changes;
        if (!list.contains(what)) list << what;
    }
    const auto joined = [](const QStringList& list)
    {
        if (list.size() < 2) return list.join(QString());
        return list.mid(0, list.size() - 1).join(QStringLiteral(", ")) + QStringLiteral(" and ") + list.last();
    };
    QStringList parts;
    if (!changes.isEmpty()) parts << QStringLiteral("Changes ") + joined(changes);
    if (!reads.isEmpty())
        parts << (parts.isEmpty() ? QStringLiteral("Reads ") : QStringLiteral("reads ")) + joined(reads);
    return parts.join(QStringLiteral("; "));
}

/// "starter-arena.door-frame.material" reads "Door Frame": the asset's own
/// part of its id, in words.
QString ReadableAsset(const QString& id)
{
    return ReadableReference(QStringLiteral("asset://") + id.section(QLatin1Char('.'), -2, -2));
}

/// A word the creator typed or picked, such as Interact or Player.
/// A value that only the engine reads, in words: a shape or material by its
/// name, a reference by its name, permissions as what they allow, and a
/// group of settings by its size. Empty text means there is nothing to show,
/// such as empty settings. Without a reading the value keeps its usual editor.
std::optional<QString> ReadableValue(const std::string& key, const QJsonValue& value)
{
    const auto text = value.toString();
    if (value.isString() && text.contains(QStringLiteral("://")))
        return ReadableReference(text);
    if (value.isString() && key.size() > 7 && key.ends_with("AssetId") && text.count(QLatin1Char('.')) >= 2)
        return ReadableAsset(text);
    if (key == "requiredCapabilities" && value.isArray())
        return ReadableCapabilities(value.toArray());
    // A tilemap's grid is painted in the scene; here it reads as its size
    // and the names of its tiles.
    if (key == "cells" && value.isArray())
        return value.toArray().size() == 1 ? QStringLiteral("1 cell")
                                           : QStringLiteral("%1 cells").arg(value.toArray().size());
    if (key == "tiles" && value.isArray())
    {
        QStringList names;
        for (const auto& tile : value.toArray()) names << tile.toObject().value(QStringLiteral("name")).toString();
        return names.join(QStringLiteral(", "));
    }
    if (value.isObject())
    {
        const auto count = value.toObject().size();
        if (count == 0) return QString();
        return count == 1 ? QStringLiteral("1 setting") : QStringLiteral("%1 settings").arg(count);
    }
    return std::nullopt;
}

/// The stored value as it is, for the tooltip beside its words.
QString RawValueText(const QJsonValue& value)
{
    if (value.isString()) return value.toString();
    return QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact)).mid(1).chopped(1);
}
}

// ─── Qt Widget Implementation ─────────────────────────────────────────────────

struct InspectorPanel::Impl
{
    QPointer<QWidget> widget;            ///< Outer panel widget; a dock may delete it first.
    QScrollArea* scrollArea   = nullptr; ///< Scrollable host for the editor list.
    QWidget*     editorHost   = nullptr; ///< Vertical stack of editor frames.
    QVBoxLayout* editorLayout = nullptr; ///< Layout that holds editor frames.
    QLabel*      placeholder  = nullptr; ///< What to do when nothing is selected.
    QGroupBox* sceneGroup = nullptr;
    QFormLayout* sceneForm = nullptr;

    /// The header, as in the editor design: the object's picture, its name
    /// and where it sits, a menu, then Settings and Blocks.
    QWidget* objectHeader = nullptr;
    QLabel* headerIcon = nullptr;
    QLineEdit* headerName = nullptr;
    QLabel* headerPath = nullptr;
    QToolButton* headerMore = nullptr;
    QToolButton* appearance = nullptr;
    QToolButton* colorButton = nullptr;
    QLabel* colorScope = nullptr;
    QTimer* colorUpdate = nullptr;
    std::optional<CanvasColorEdit> colorTarget;
    std::function<void()> refreshCanvas;
    std::function<void(const std::string&)> editAppearance;
    ModelAnimationSource animationSource;
    QPointer<ModelAnimationInspector> animations;
    QToolButton* settingsTab = nullptr;
    QToolButton* blocksTab = nullptr;
    /// Position, rotation and size fold under one line.
    bool transformOpen = false;
    /// Each behavior setting shows its value again when the scene or the
    /// script changes, without rebuilding the rows under the cursor.
    std::vector<std::function<void()>> settingRefreshers;
    /// Draws a distance setting in the scene, or takes it away with no value.
    std::function<void(const std::string&, std::optional<float>)> showRange;
    /// Which distance setting the scene shows: empty for the first one, "-"
    /// for none, otherwise "<behavior>/<setting>". It lasts while the editor runs.
    std::string rangeChoice;
    struct RangeRow
    {
        std::string key;
        std::string moduleId;
        std::string name;
        std::string attachment;
        QPointer<QCheckBox> toggle;
    };
    std::vector<RangeRow> rangeRows;

    ComponentEditorRegistry* registry        = nullptr; ///< Non-owning.
    InspectorBinder*         binder          = nullptr; ///< Non-owning.
    SelectionManager*        selectionMgr    = nullptr; ///< Non-owning.
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    UndoRedoStack* journal = nullptr;
    std::function<void(CSharpSourceDocument&)> openScript;
    std::function<void(std::vector<CSharpSourceDocument*>)> objectScripts;
    std::vector<CSharpSourceDocument*> lastObjectScripts;
    std::string lastObjectEntity;
    std::function<void(CSharpSourceDocument&, std::uint32_t)> openScriptLine;
    std::function<void(CSharpSourceDocument&, const std::string&)> findReferences;
    std::function<std::string(const std::string&)> readDepth;
    std::function<void(CSharpSourceDocument*, const std::string&, const std::string&)> chooseDepth;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    std::string selectedEntityId;
    QLineEdit* nameEditor = nullptr;
    /// Position, rotation (Euler degrees) and scale, each X, Y, Z.
    std::array<std::array<QDoubleSpinBox*, 3>, 3> transformEditors{};
    std::string componentSignature;
    InspectorDetail detail = InspectorDetail::Standard;

    /// An editor for one property of one component.
    struct ComponentField
    {
        std::string type;
        std::string attachment; ///< Which behavior, when the object has several.
        std::string key;
        std::vector<QDoubleSpinBox*> numbers; ///< One for a number, several for a vector.
        QCheckBox* toggle = nullptr;
        QLineEdit* text = nullptr;
        QLabel* readable = nullptr; ///< A value shown in words.
    };
    std::vector<ComponentField> componentFields;

    /// Currently nested editor panels. Owned by `m_panels` here so
    /// the inspector controls their lifetime regardless of Qt parent
    /// reparenting; the produced QWidget* is reparented into
    /// `editorHost` for layout but the IPanel ownership stays with us.
    std::vector<std::unique_ptr<IPanel>> editors;

    Impl()
    {
        widget = new QWidget();
        auto* layout = new QVBoxLayout(widget);
        layout->setContentsMargins(4, 4, 4, 4);

        scrollArea = new QScrollArea(widget);
        scrollArea->setObjectName(QStringLiteral("SagaInspectorScroll"));
        scrollArea->setFrameShape(QFrame::NoFrame);
        scrollArea->setWidgetResizable(true);
        // Rows wrap or shrink to the panel; sideways scrolling would hide
        // the buttons at the right end of a row, such as a behavior's Edit.
        scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        layout->addWidget(scrollArea);

        editorHost = new QWidget();
        editorHost->setObjectName(QStringLiteral("SagaInspectorBody"));
        editorLayout = new QVBoxLayout(editorHost);
        editorLayout->setContentsMargins(0, 0, 0, 0);
        editorLayout->setSpacing(2);
        editorLayout->setAlignment(Qt::AlignTop);

        BuildObjectHeader();
        editorLayout->addWidget(objectHeader);

        sceneGroup = new QGroupBox(editorHost);
        // The scroll viewport sets the width. Native form controls can
        // advertise a wider minimum even when WrapLongRows can fit them.
        sceneGroup->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        // The header names the object; the sections below need no box.
        SetStyleRole(sceneGroup, "plainGroup");
        sceneForm = new QFormLayout(sceneGroup);
        // In a narrow panel a long field name goes above its field rather
        // than beside it, so the row still fits.
        sceneForm->setRowWrapPolicy(QFormLayout::WrapLongRows);
        sceneGroup->setVisible(false);
        editorLayout->addWidget(sceneGroup);

        placeholder = new QLabel(kNothingSelected, editorHost);
        placeholder->setObjectName(QStringLiteral("SagaInspectorHint"));
        placeholder->setAlignment(Qt::AlignCenter);
        placeholder->setWordWrap(true);
        placeholder->setContentsMargins(12, 24, 12, 24);
        SetStyleRole(placeholder, "muted");
        editorLayout->addWidget(placeholder);

        scrollArea->setWidget(editorHost);
    }

    /// The screen goes with the panel. A refresh it still has queued would
    /// otherwise reach a panel that no longer exists.
    ~Impl()
    {
        editors.clear();
        delete widget.data();
    }

    enum TransformRow : std::size_t { PositionRow = 0, RotationRow = 1, ScaleRow = 2 };

    [[nodiscard]] bool Technical() const { return detail == InspectorDetail::Complete; }

    void BuildObjectHeader()
    {
        objectHeader = new QWidget(editorHost);
        objectHeader->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        objectHeader->setObjectName(QStringLiteral("SagaInspectorHeader"));
        auto* column = new QVBoxLayout(objectHeader);
        column->setContentsMargins(8, 8, 4, 0);
        column->setSpacing(8);
        auto* top = new QHBoxLayout();
        top->setSpacing(10);
        headerIcon = new QLabel(objectHeader);
        headerIcon->setObjectName(QStringLiteral("SagaInspectorHeaderIcon"));
        headerIcon->setFixedSize(32, 32);
        top->addWidget(headerIcon, 0, Qt::AlignTop);
        auto* names = new QVBoxLayout();
        names->setSpacing(0);
        headerName = new QLineEdit(objectHeader);
        headerName->setObjectName(QStringLiteral("SagaInspectorHeaderName"));
        headerName->setToolTip(QStringLiteral("The object's name. Click to rename it."));
        SetStyleRole(headerName, "inspectorName");
        names->addWidget(headerName);
        headerPath = new QLabel(objectHeader);
        headerPath->setObjectName(QStringLiteral("SagaInspectorPath"));
        headerPath->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        headerPath->setWordWrap(true);
        SetStyleRole(headerPath, "muted");
        names->addWidget(headerPath);
        top->addLayout(names, 1);
        headerMore = new QToolButton(objectHeader);
        headerMore->setObjectName(QStringLiteral("SagaInspectorMore"));
        headerMore->setText(QStringLiteral("\u22EF"));
        headerMore->setToolTip(QStringLiteral("More for this object"));
        headerMore->setAutoRaise(true);
        headerMore->setPopupMode(QToolButton::InstantPopup);
        auto* more = new QMenu(headerMore);
        auto* duplicate = more->addAction(QStringLiteral("Duplicate"), [this] { DuplicateSelected(); });
        duplicate->setObjectName(QStringLiteral("saga.inspector.duplicate"));
        auto* remove = more->addAction(QStringLiteral("Delete"), [this] { DeleteSelected(); });
        remove->setObjectName(QStringLiteral("saga.inspector.delete"));
        headerMore->setMenu(more);
        top->addWidget(headerMore, 0, Qt::AlignTop);
        column->addLayout(top);

        appearance = new QToolButton(objectHeader);
        appearance->setObjectName("SagaInspectorEditAppearance");
        appearance->setText("Edit appearance...");
        appearance->setToolTip("Edit just this object's drawing or choose one from the project");
        appearance->setToolButtonStyle(Qt::ToolButtonTextOnly);
        auto* lookRow = new QHBoxLayout();
        lookRow->setSpacing(6);
        lookRow->addWidget(appearance);
        colorButton = new QToolButton(objectHeader);
        colorButton->setObjectName("SagaInspectorCanvasColor");
        colorButton->setText(QStringLiteral("Color"));
        colorButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        colorButton->hide();
        lookRow->addWidget(colorButton);
        lookRow->addStretch(1);
        column->addLayout(lookRow);
        colorScope = new QLabel(objectHeader);
        colorScope->setObjectName("SagaInspectorColorScope");
        colorScope->setTextFormat(Qt::PlainText);
        colorScope->setWordWrap(true);
        colorScope->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        SetStyleRole(colorScope, "muted");
        colorScope->hide();
        column->addWidget(colorScope);
        colorUpdate = new QTimer(objectHeader);
        colorUpdate->setSingleShot(true);
        QObject::connect(colorUpdate, &QTimer::timeout, objectHeader, [this] { UpdateCanvasColor(); });
        QObject::connect(colorButton, &QToolButton::clicked, objectHeader, [this] { ChooseCanvasColor(); });
        QObject::connect(appearance, &QToolButton::clicked, appearance, [this]
        {
            if (!editAppearance || !selectionMgr || selectionMgr->Count() != 1) return;
            const auto id = selectedEntityId;
            if (!id.empty()) editAppearance(id);
        });

        auto* tabs = new QHBoxLayout();
        tabs->setSpacing(18);
        settingsTab = new QToolButton(objectHeader);
        settingsTab->setObjectName(QStringLiteral("SagaInspectorSettingsTab"));
        settingsTab->setText(QStringLiteral("Settings"));
        settingsTab->setCheckable(true);
        settingsTab->setChecked(true);
        SetButtonKind(settingsTab, "inspectorTab");
        tabs->addWidget(settingsTab);
        // Blocks shows the object's behavior as blocks, under the scene.
        blocksTab = new QToolButton(objectHeader);
        blocksTab->setObjectName(QStringLiteral("SagaInspectorBlocksTab"));
        blocksTab->setText(QStringLiteral("Blocks"));
        blocksTab->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        SetButtonKind(blocksTab, "inspectorTab");
        BindThemedIcon(blocksTab, [button = blocksTab](const QIcon& icon) { button->setIcon(icon); },
                       EditorIcon::BlockBehavior, EditorIconSurface::Theme, EditorIconColor::Category);
        tabs->addWidget(blocksTab);
        tabs->addStretch(1);
        column->addLayout(tabs);
        auto* rule = new QFrame(objectHeader);
        SetStyleRole(rule, "inspectorRule");
        rule->setFixedHeight(1);
        column->addWidget(rule);
        objectHeader->setVisible(false);

        QObject::connect(settingsTab, &QToolButton::clicked, [this] { settingsTab->setChecked(true); });
        QObject::connect(blocksTab, &QToolButton::clicked, [this]
        {
            if (auto* script = FirstBehaviorScript(); script && openScript) openScript(*script);
        });
        QObject::connect(headerName, &QLineEdit::editingFinished, [this] { CommitName(headerName); });
    }

    /// The script of the object's first behavior, which Blocks opens.
    CSharpSourceDocument* FirstBehaviorScript() const
    {
        const auto* entity = workspace && workspace->ActiveScene() ?
            workspace->ActiveScene()->FindEntity(selectedEntityId) : nullptr;
        if (!entity) return nullptr;
        for (const auto& component : entity->components)
            if (component.type == "BehaviorAttachment")
                if (auto* script = FindBehaviorScript(ParseComponent(component)
                        .value(QStringLiteral("behaviorModuleId")).toString().toStdString()))
                    return script;
        return nullptr;
    }

    /// "Main / Root / Door": the scene, then the objects it sits inside.
    QString PathOf(const SceneEntityReadModel& entity) const
    {
        const auto& scene = *workspace->ActiveScene();
        QStringList parts;
        for (const auto* at = &entity; at;)
        {
            parts.prepend(QString::fromStdString(at->name));
            at = at->parentEntityId ? scene.FindEntity(*at->parentEntityId) : nullptr;
        }
        auto sceneName = QString::fromStdString(scene.Snapshot().canonicalSourcePath.stem().string());
        if (!sceneName.isEmpty()) sceneName[0] = sceneName[0].toUpper();
        parts.prepend(sceneName);
        return parts.join(QStringLiteral("  /  "));
    }

    static QColor Swatch(const CanvasColorEdit& edit)
    {
        return QColor::fromRgbF(static_cast<float>(edit.rgb[0]), static_cast<float>(edit.rgb[1]),
                               static_cast<float>(edit.rgb[2]));
    }

    void UpdateCanvasColor()
    {
        colorTarget.reset();
        colorButton->hide();
        colorScope->hide();
        if (!workspace || !journal || !selectionMgr || selectionMgr->Count() != 1 ||
            !objectHeader || objectHeader->isHidden() || appearance->isHidden()) return;
        colorTarget = OpenCanvasColor(*workspace, selectedEntityId);
        if (!colorTarget) return;
        const auto& edit = *colorTarget;
        const auto color = Swatch(edit);
        QPixmap icon(32, 32);
        icon.fill(Qt::transparent);
        {
            QPainter painter(&icon);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(QPen(colorButton->palette().color(QPalette::Mid), 2));
            painter.setBrush(color);
            painter.drawRoundedRect(QRectF(1, 1, 30, 30), 6, 6);
        }
        icon.setDevicePixelRatio(2);
        colorButton->setIcon(QIcon(icon));
        colorButton->setEnabled(true);
        const auto name = QString::fromStdString(edit.target.name);
        const auto label = QStringLiteral("Color for %1 only").arg(name);
        colorButton->setAccessibleName(label);
        colorButton->setToolTip(label + QStringLiteral("  ") + color.name().toUpper());
        colorButton->show();
        auto scope = QStringLiteral("Only %1").arg(name);
        if (edit.otherUses)
            scope += edit.otherUses == 1 ? QStringLiteral("  /  1 other object stays the same")
                : QStringLiteral("  /  %1 other objects stay the same").arg(static_cast<qulonglong>(edit.otherUses));
        colorScope->setText(scope);
        colorScope->setVisible(edit.otherUses != 0 || edit.target.entityId != edit.selection);
    }

    void ChooseCanvasColor()
    {
        if (!colorTarget || !workspace || !journal || !selectionMgr || selectionMgr->Count() != 1 ||
            selectedEntityId != colorTarget->selection) return;
        const auto edit = *colorTarget;
        const auto* original = workspace;
        const auto* scene = workspace->ActiveScene();
        const auto before = Swatch(edit);
        QColorDialog picker(before, widget.data());
        picker.setObjectName("SagaInspectorColorPicker");
        picker.setOption(QColorDialog::DontUseNativeDialog);
        picker.setWindowTitle(QStringLiteral("Color for %1 only").arg(QString::fromStdString(edit.target.name)));
        if (picker.exec() != QDialog::Accepted) return;
        const auto color = picker.selectedColor();
        if (!color.isValid() || color.rgb() == before.rgb()) return;
        if (workspace != original || workspace->ActiveScene() != scene || !journal ||
            !selectionMgr || selectionMgr->Count() != 1 || selectedEntityId != edit.selection)
        {
            QMessageBox::information(widget, "Color", "The selection changed. No color was applied.");
            return;
        }
        // History may outlive this panel. Let the journal finish moving the
        // cursor before asking the Kit to refresh its cards and package.
        const auto replay = [guard = widget, refresh = refreshCanvas](const std::string& problem)
        {
            if (!guard) return;
            QTimer::singleShot(0, guard.data(), [guard, refresh, problem]
            {
                if (!problem.empty()) QMessageBox::warning(guard.data(), "Color", QString::fromStdString(problem));
                else if (refresh) refresh();
            });
        };
        const auto problem = ApplyCanvasColor(*workspace, *journal, edit,
            {color.redF(), color.greenF(), color.blueF()}, replay);
        if (!problem.empty()) QMessageBox::warning(widget, "Color", QString::fromStdString(problem));
        else if (refreshCanvas && workspace == original) refreshCanvas();
    }

    void ShowModelAnimations(const SceneEntityReadModel* entity)
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        const bool single = scene && scene->Dimension() == SceneDimension::ThreeD &&
                            entity && selectionMgr && selectionMgr->Count() == 1;
        auto clips = single && animationSource ? animationSource(*scene, *entity) : nullptr;
        const bool show = clips || (single && HasGlbMesh(*entity));
        // A transform drag refreshes the inspector. Keep the chosen clip and time.
        if (show && animations && animations->source == clips) return;
        delete animations.data();
        if (show && widget)
        {
            animations = new ModelAnimationInspector(std::move(clips), editorHost);
            editorLayout->insertWidget(1, animations);
        }
    }

    void ShowObjectHeader(const SceneEntityReadModel& entity)
    {
        ShowModelAnimations(&entity);
        headerIcon->setPixmap(MakeEditorIcon(IconForEntity(entity), EditorIconSurface::Theme,
                                             EditorIconColor::Category, 32).pixmap(32, 32));
        if (!headerName->hasFocus()) headerName->setText(QString::fromStdString(entity.name));
        headerPath->setText(PathOf(entity));
        const bool drawable = std::any_of(entity.components.begin(), entity.components.end(),
            [](const auto& c) { return c.type == "MeshRenderer"; });
        const auto& objects = workspace->ActiveScene()->Entities();
        appearance->setVisible(editAppearance && entity.place == "World" &&
            (drawable || std::any_of(objects.begin(), objects.end(),
                [&](const auto& child) { return child.parentEntityId == entity.entityId; })));
        appearance->setEnabled(journal && selectionMgr && selectionMgr->Count() == 1);
        // Don't read the drawing file on every transform drag event.
        colorUpdate->stop();
        if (!appearance->isEnabled() || appearance->isHidden() ||
            (colorTarget && colorTarget->selection != entity.entityId))
        {
            colorTarget.reset();
            colorButton->hide();
            colorScope->hide();
        }
        if (appearance->isEnabled() && !appearance->isHidden())
        {
            if (colorTarget && (colorTarget->target.generation != workspace->Generation() ||
                colorTarget->sceneRevision != workspace->ActiveScene()->Snapshot().inMemoryRevision))
                colorButton->setEnabled(false);
            colorUpdate->start(75);
        }
        const bool canOpen = openScript && FirstBehaviorScript() != nullptr;
        blocksTab->setEnabled(canOpen);
        blocksTab->setToolTip(canOpen ? QStringLiteral("Show this object's behavior as blocks")
                                      : QStringLiteral("This object has no behavior yet. Add one below."));
        headerMore->setEnabled(journal != nullptr);
        objectHeader->setVisible(true);
    }

    void CommitName(QLineEdit* editor)
    {
        if (!workspace || !workspace->ActiveScene() || !journal || !editor) return;
        const auto* current = workspace->ActiveScene()->FindEntity(selectedEntityId);
        const auto name = editor->text().toStdString();
        if (!current || current->name == name || name.empty()) return;
        SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
        (void)transaction.RenameEntity(selectedEntityId, name);
    }

    void DuplicateSelected()
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty()) return;
        auto& scene = *workspace->ActiveScene();
        std::optional<std::string> copy;
        {
            SceneDocumentTransaction transaction(scene, *journal);
            copy = transaction.DuplicateEntity(selectedEntityId);
        }
        if (copy && selectionMgr) selectionMgr->SetSelection(SceneSelectionId(scene.SceneId(), *copy));
    }

    void DeleteSelected()
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty()) return;
        const std::string id = selectedEntityId;
        bool deleted = false;
        {
            SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
            deleted = transaction.DeleteEntities({id});
        }
        if (deleted && selectionMgr) selectionMgr->ClearSelection();
    }

    /// A thin line between the sections.
    void AddRule()
    {
        auto* rule = new QFrame(sceneGroup);
        SetStyleRole(rule, "inspectorRule");
        rule->setFixedHeight(1);
        sceneForm->addRow(rule);
    }

    void ClearSceneForm()
    {
        delete animations.data();
        while (sceneForm->count() > 0)
        {
            auto* item = sceneForm->takeAt(0);
            delete item->widget();
            delete item;
        }
        nameEditor = nullptr;
        transformEditors = {};
        componentFields.clear();
        componentSignature.clear();
        selectedEntityId.clear();
        sceneGroup->setVisible(false);
        objectHeader->setVisible(false);
        settingRefreshers.clear();
        rangeRows.clear();
        if (showRange) showRange({}, std::nullopt);
    }

    /// The distance setting the scene shows now, if any.
    const RangeRow* ShownRange() const
    {
        if (rangeChoice == "-") return nullptr;
        for (const auto& row : rangeRows)
            if (rangeChoice.empty() || row.key == rangeChoice) return &row;
        return nullptr;
    }

    /// Keeps the switches and the scene's ring in step with the choice and the value.
    void ShowChosenRange()
    {
        const auto* shown = ShownRange();
        for (const auto& row : rangeRows)
            if (row.toggle)
            {
                const QSignalBlocker blocker(row.toggle);
                row.toggle->setChecked(&row == shown);
            }
        if (!showRange) return;
        if (!shown)
        {
            showRange(selectedEntityId, std::nullopt);
            return;
        }
        const auto current = CurrentSetting(shown->moduleId, shown->name);
        if (!current) return;
        const auto own = OwnSettings(shown->attachment).value(QString::fromStdString(shown->name));
        const double value = own.isDouble() ? own.toDouble() : current->DefaultNumber().value_or(0.0);
        showRange(selectedEntityId, static_cast<float>(value));
    }

    const SceneEntityReadModel* ResolveEntity(SelectableId selected) const
    {
        if (!workspace || !workspace->ActiveScene()) return nullptr;
        const auto& scene = *workspace->ActiveScene();
        for (const auto& entity : scene.Entities())
            if (SceneSelectionId(scene.SceneId(), entity.entityId) == selected) return &entity;
        return nullptr;
    }

    const SceneDocument* FoldlightScene() const
    {
        const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
        return scene && scene->HasPlaces() && workspace->FoldlightEnabled() ? scene : nullptr;
    }

    /// Which components and properties the entity has, without their values:
    /// while it is unchanged, the editors stay and only their values update.
    /// What the form is built from. When it changes the form is built
    /// again; otherwise the values are updated where they stand.
    std::string ComponentSignature(const SceneEntityReadModel& entity) const
    {
        // The kind row shows the kind, so another kind rebuilds the form.
        std::string signature = entity.kind + (entity.transform ? "|T|" : "|-|");
        if (const auto* scene = FoldlightScene())
            signature += scene->Dimension() == SceneDimension::TwoD ? "Foldlight2D|" : "Foldlight3D|";
        for (const auto& component : entity.components)
        {
            if (component.type == "Transform") continue;
            signature += component.type + "{";
            const auto object = ParseComponent(component);
            for (auto it = object.begin(); it != object.end(); ++it)
            {
                signature += it.key().toStdString() + ":" + std::to_string(static_cast<int>(it.value().type()));
                // An empty list shows no row, so filling it adds one.
                if (it.value().isArray() && it.value().toArray().isEmpty()) signature += "e";
                signature += ",";
            }
            if (component.type == "BehaviorAttachment") signature += BehaviorSignature(object);
            if (component.type == "CharacterAnimation") signature += CharacterAnimationSignature(object);
            signature += "}";
        }
        return signature;
    }

    /// A behavior's rows follow its script's settings and how many objects
    /// in the scene run it, so a setting added in the code, or a second door
    /// with the same behavior, shows without selecting the object again.
    std::string BehaviorSignature(const QJsonObject& object) const
    {
        const auto moduleId = object.value(QStringLiteral("behaviorModuleId")).toString().toStdString();
        const auto* script = FindBehaviorScript(moduleId);
        if (!script) return "|none";
        std::string signature = "|";
        for (const auto& setting : ReadBehaviorSettings(script->Text()))
            signature += setting.name + ":" + setting.type + ":" + setting.unit + ";";
        int users = 0;
        if (workspace && workspace->ActiveScene())
            for (const auto& entity : workspace->ActiveScene()->Entities())
                for (const auto& other : entity.components)
                    if (other.type == "BehaviorAttachment" &&
                        ParseComponent(other).value(QStringLiteral("behaviorModuleId")).toString().toStdString() == moduleId)
                        ++users;
        return signature + "#" + std::to_string(users);
    }

    /// The behavior a component section stands for; empty for other types.
    static std::string AttachmentOf(const SceneComponentReadModel& component)
    {
        if (component.type != "BehaviorAttachment") return {};
        return ParseComponent(component).value(QStringLiteral("attachmentId")).toString().toStdString();
    }

    void CommitComponentProperty(const std::string& type, const std::string& attachment,
                                 const std::string& key, const QJsonValue& value)
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty()) return;
        SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
        if (!transaction.SetComponentProperty(selectedEntityId, type, key, ToJsonText(value), attachment))
            // Refused or unchanged: show the stored value again.
            QTimer::singleShot(0, widget.data(), [this] { ShowComponentValues(); });
    }

    void ShowComponentValues()
    {
        const auto* entity = workspace && workspace->ActiveScene() ?
            workspace->ActiveScene()->FindEntity(selectedEntityId) : nullptr;
        if (!entity) return;
        for (const auto& field : componentFields)
        {
            const auto found = std::find_if(entity->components.begin(), entity->components.end(),
                [&](const auto& component)
                { return component.type == field.type && AttachmentOf(component) == field.attachment; });
            if (found == entity->components.end()) continue;
            const auto value = ParseComponent(*found).value(QString::fromStdString(field.key));
            if (field.toggle) { const QSignalBlocker blocker(field.toggle); field.toggle->setChecked(value.toBool()); }
            if (field.text && !field.text->hasFocus()) field.text->setText(value.toString());
            if (field.readable)
                if (const auto words = ReadableValue(field.key, value))
                {
                    field.readable->setText(*words);
                    field.readable->setToolTip(RawValueText(value));
                }
            if (value.isDouble() && field.numbers.size() == 1)
            { const QSignalBlocker blocker(field.numbers[0]); field.numbers[0]->setValue(value.toDouble()); }
            if (value.isArray())
            {
                const auto array = value.toArray();
                for (std::size_t index = 0; index < field.numbers.size() && index < static_cast<std::size_t>(array.size()); ++index)
                {
                    const QSignalBlocker blocker(field.numbers[index]);
                    field.numbers[index]->setValue(array[static_cast<int>(index)].toDouble());
                }
            }
        }
    }

    /// A number field sizes itself for its widest value, a million with
    /// decimals, which is wider than the side panel. It may shrink to a
    /// readable minimum instead. The small arrows go to make room; the
    /// mouse wheel and the arrow keys still step the value.
    static void LetNumberFieldShrink(QDoubleSpinBox* editor)
    {
        editor->setMinimumWidth(48);
        editor->setButtonSymbols(QAbstractSpinBox::NoButtons);
        editor->setStyleSheet(QStringLiteral("padding: 4px 3px;"));
        editor->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }

    /// How deep this behavior is worked on: with its settings here, as
    /// blocks or as C# under the scene. Each behavior keeps its own choice;
    /// depth is never one mode for the whole project.
    void AddDepthRow(const SceneComponentReadModel& component)
    {
        const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                  .toString().toStdString();
        CSharpSourceDocument* script = FindBehaviorScript(moduleId);
        std::string current = readDepth ? readDepth(moduleId) : std::string("settings");
        if (!script) current = "settings";
        auto* row = new QWidget(sceneGroup);
        row->setObjectName(QStringLiteral("SagaInspectorBehaviorDepth"));
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 2, 0, 4);
        layout->setSpacing(6);
        // Let WrapLongRows move the prompt above the buttons when the
        // platform font is too wide to show both on one line.
        auto* label = MakeKickerLabel(QStringLiteral("How deep"), sceneGroup);
        auto* group = new QButtonGroup(row);
        group->setExclusive(true);
        for (const auto& [id, text, tip] : {
                 std::tuple{"settings", "Settings", "Change it here with its settings"},
                 std::tuple{"blocks", "Blocks", "Open it as blocks under the scene"},
                 std::tuple{"code", "C#", "Open its C# under the scene"}})
        {
            auto* button = new QToolButton(row);
            button->setObjectName(QStringLiteral("SagaInspectorBehaviorDepth.%1").arg(QString::fromLatin1(id)));
            button->setText(QString::fromLatin1(text));
            button->setToolTip(QString::fromLatin1(tip));
            button->setCheckable(true);
            button->setChecked(current == id);
            button->setEnabled(std::string_view(id) == "settings" || script != nullptr);
            SetButtonKind(button, "inspectorTab");
            group->addButton(button);
            layout->addWidget(button);
            QObject::connect(button, &QToolButton::clicked, [this, moduleId, depth = std::string(id)]
            {
                if (chooseDepth) chooseDepth(FindBehaviorScript(moduleId), moduleId, depth);
            });
        }
        layout->addStretch(1);
        sceneForm->addRow(label, row);
    }

    QDoubleSpinBox* NumberEditor(QWidget* parent, const QString& name)
    {
        auto* editor = new QDoubleSpinBox(parent);
        LetNumberFieldShrink(editor);
        editor->setObjectName(name);
        editor->setRange(-1000000.0, 1000000.0);
        editor->setDecimals(3);
        editor->setSingleStep(0.1);
        editor->setKeyboardTracking(false);
        return editor;
    }

    void AddComponentFields(const SceneComponentReadModel& component)
    {
        const auto type = component.type;
        const auto attachment = AttachmentOf(component);
        auto* header = new QWidget(sceneGroup);
        auto* headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(0, 8, 0, 0);
        // The creator sees the game name ("Light"); the engine type
        // ("DirectionalLight") that scripts and files use is in the tooltip.
        auto* title = new QLabel(QString::fromStdString(ComponentDisplayName(type)), header);
        title->setObjectName(QString::fromStdString("SagaInspectorTitle" + type));
        // An object can run several behaviors, so each one is titled with
        // the script it runs (Door Opener) instead of the word Behavior.
        if (type == "BehaviorAttachment")
        {
            const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId")).toString();
            if (!moduleId.isEmpty()) title->setText(ReadableReference(moduleId));
        }
        SetStyleRole(title, "inspectorSection");
        // A long name gives way to the buttons beside it instead of pushing
        // them out of the panel; the whole name stays in the tooltip.
        title->setToolTip(QStringLiteral("%1 (%2)").arg(title->text(), QString::fromStdString(type)));
        // A behavior's address stays one hover away.
        if (type == "BehaviorAttachment")
        {
            const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId")).toString();
            if (!moduleId.isEmpty()) title->setToolTip(moduleId);
        }
        title->setMinimumWidth(0);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        headerLayout->addWidget(title, 1);
        AddSectionHeader(component, header, headerLayout);
        sceneForm->addRow(header);
        if (type == "BehaviorAttachment")
        {
            if (chooseDepth) AddDepthRow(component);
            AddBehaviorSummary(component);
            AddBehaviorSettings(component);
        }

        const auto object = ParseComponent(component);
        for (auto it = object.begin(); it != object.end(); ++it)
        {
            const auto key = it.key().toStdString();
            if (key == "type") continue;
            // The title names the script and the switch beside it is on/off;
            // technical details also let the script's address be edited.
            if (type == "BehaviorAttachment" &&
                (key == "enabled" || (key == "behaviorModuleId" && !Technical()))) continue;
            // The object's own values are the settings above; technical
            // details show them as stored, with the attachment's id.
            if (!Technical() && type == "BehaviorAttachment" &&
                (key == "instanceConfiguration" || key == "attachmentId")) continue;
            const auto value = it.value();
            const auto name = QString::fromStdString("SagaInspector" + type + "." + key);
            ComponentField field{type, attachment, key};
            QWidget* editor = nullptr;
            if (type == "CharacterAnimation")
                editor = MakeCharacterAnimationRow(object, key, name, sceneGroup,
                    [this, type, attachment, key](const QJsonValue& changed)
                    { CommitComponentProperty(type, attachment, key, changed); });
            if (editor) {}
            else if (value.isBool())
            {
                field.toggle = new InspectorSwitch(sceneGroup);
                field.toggle->setObjectName(name);
                QObject::connect(field.toggle, &QCheckBox::toggled, [this, type, attachment, key](bool checked)
                { CommitComponentProperty(type, attachment, key, checked); });
                editor = field.toggle;
            }
            else if (value.isDouble())
            {
                auto* number = NumberEditor(sceneGroup, name);
                QObject::connect(number, qOverload<double>(&QDoubleSpinBox::valueChanged),
                    [this, type, attachment, key](double changed) { CommitComponentProperty(type, attachment, key, changed); });
                field.numbers.push_back(number);
                editor = number;
            }
            else if (IsNumberVector(value))
            {
                auto* host = new QWidget(sceneGroup);
                auto* layout = new QHBoxLayout(host);
                layout->setContentsMargins(0, 0, 0, 0);
                layout->setSpacing(4);
                const auto count = value.toArray().size();
                for (int index = 0; index < count; ++index)
                {
                    auto* number = NumberEditor(host, name + QString::number(index));
                    layout->addWidget(number, 1);
                    field.numbers.push_back(number);
                }
                for (auto* number : field.numbers)
                    QObject::connect(number, qOverload<double>(&QDoubleSpinBox::valueChanged),
                        [this, type, attachment, key, numbers = field.numbers](double)
                    {
                        QJsonArray array;
                        for (auto* part : numbers) array.append(part->value());
                        CommitComponentProperty(type, attachment, key, array);
                    });
                editor = host;
            }
            else if (const auto words = Technical() && key != "cells" && key != "tiles" ?
                         std::nullopt : ReadableValue(key, value))
            {
                if (words->isEmpty()) continue;
                // Read-only here: the id itself is edited with technical details on.
                field.readable = new QLabel(*words, sceneGroup);
                field.readable->setObjectName(name);
                field.readable->setWordWrap(true);
                field.readable->setToolTip(RawValueText(value));
                editor = field.readable;
            }
            else if (value.isString())
            {
                field.text = new QLineEdit(sceneGroup);
                field.text->setObjectName(name);
                QObject::connect(field.text, &QLineEdit::editingFinished, [this, type, attachment, key, line = field.text]
                { CommitComponentProperty(type, attachment, key, line->text()); });
                editor = field.text;
            }
            else
            {
                auto* label = new QLabel(QString::fromUtf8(QJsonDocument(value.isArray() ?
                    QJsonDocument(value.toArray()) : QJsonDocument(value.toObject())).toJson(QJsonDocument::Compact)),
                    sceneGroup);
                label->setWordWrap(true);
                label->setTextInteractionFlags(Qt::TextSelectableByMouse);
                editor = label;
            }
            auto* label = new QLabel(QString::fromStdString(
                ComponentFieldDisplayName(type, key)), sceneGroup);
            label->setObjectName(name + QStringLiteral("Label"));
            label->setToolTip(it.key());
            sceneForm->addRow(label, editor);
            componentFields.push_back(std::move(field));
        }
        // Technical details say where a behavior's code comes from.
        if (Technical() && type == "BehaviorAttachment") AddBehaviorSource(component);
        AddRule();
    }

    /// A section's header: on/off for a behavior, and a menu with what else
    /// can be done to the section, so the row stays short.
    void AddSectionHeader(const SceneComponentReadModel& component, QWidget* header,
                               QHBoxLayout* headerLayout)
    {
        const auto type = component.type;
        const auto attachment = AttachmentOf(component);
        const auto object = ParseComponent(component);
        if (type == "BehaviorAttachment" && object.value(QStringLiteral("enabled")).isBool())
        {
            ComponentField field{type, attachment, "enabled"};
            auto* on = new InspectorSwitch(header);
            on->setObjectName(QStringLiteral("SagaInspectorBehaviorAttachment.enabled"));
            on->setToolTip(QStringLiteral("On: the behavior runs in Play. Off: the object keeps it but it does nothing."));
            QObject::connect(on, &QCheckBox::toggled, [this, type, attachment](bool checked)
            { CommitComponentProperty(type, attachment, "enabled", checked); });
            field.toggle = on;
            headerLayout->addWidget(on);
            componentFields.push_back(std::move(field));
        }
        if (!journal) return;
        auto* more = new QToolButton(header);
        more->setObjectName(QString::fromStdString("SagaInspectorSectionMore" + type));
        more->setText(QStringLiteral("\u22EF"));
        more->setToolTip(QStringLiteral("More"));
        more->setAutoRaise(true);
        more->setPopupMode(QToolButton::InstantPopup);
        auto* menu = new QMenu(more);
        if (type == "BehaviorAttachment" && openScript)
        {
            const auto moduleId = object.value(QStringLiteral("behaviorModuleId")).toString().toStdString();
            auto* blocks = menu->addAction(QStringLiteral("Show as blocks"), [this, moduleId]
            {
                if (auto* script = FindBehaviorScript(moduleId); script && openScript) openScript(*script);
            });
            blocks->setEnabled(FindBehaviorScript(moduleId) != nullptr);
        }
        auto* remove = menu->addAction(QStringLiteral("Remove"), [this, type, attachment]
        {
            if (!workspace || !workspace->ActiveScene() || !journal) return;
            SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
            (void)transaction.RemoveComponent(selectedEntityId, type, attachment);
        });
        remove->setObjectName(QString::fromStdString("saga.inspector.remove." + type));
        more->setMenu(menu);
        headerLayout->addWidget(more);
    }

    // ─── Behavior settings ─────────────────────────────────────────────────

    /// The object's own values for its behavior, from instanceConfiguration.
    QJsonObject OwnSettings(const std::string& attachment) const
    {
        const auto* entity = workspace && workspace->ActiveScene() ?
            workspace->ActiveScene()->FindEntity(selectedEntityId) : nullptr;
        if (!entity) return {};
        for (const auto& component : entity->components)
            if (component.type == "BehaviorAttachment" && AttachmentOf(component) == attachment)
                return ParseComponent(component).value(QStringLiteral("instanceConfiguration")).toObject();
        return {};
    }

    void WriteOwnSettings(const std::string& attachment, const QJsonObject& values)
    {
        CommitComponentProperty("BehaviorAttachment", attachment, "instanceConfiguration", values);
    }

    /// The setting as the script declares it now, so a default changed in
    /// code shows at once.
    std::optional<BehaviorSetting> CurrentSetting(const std::string& moduleId, const std::string& name) const
    {
        const auto* script = FindBehaviorScript(moduleId);
        if (!script) return std::nullopt;
        for (auto& setting : ReadBehaviorSettings(script->Text()))
            if (setting.name == name) return setting;
        return std::nullopt;
    }

    // Scene ids belong to one door. Never write them into a shared script default.
    void AddCoopLinks(const std::string& moduleId, const std::string& attachment)
    {
        const auto field = [this, attachment, id = selectedEntityId](const QString& key, const QString& label)
        {
            auto* box = new QComboBox(sceneGroup);
            box->setObjectName(QStringLiteral("SagaInspectorSetting.") + key);
            box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            box->setMinimumContentsLength(10);
            sceneForm->addRow(label, box);
            QObject::connect(box, &QComboBox::currentIndexChanged, box,
                [this, box, key, attachment, id](int index)
                {
                    if (index < 0 || id != selectedEntityId) return;
                    auto own = OwnSettings(attachment);
                    own.insert(key, QJsonValue::fromVariant(box->itemData(index)));
                    WriteOwnSettings(attachment, own);
                });
            return box;
        };
        auto* rule = field(QStringLiteral("PlayersRequired"), QStringLiteral("Opens for"));
        auto* first = field(QStringLiteral("FirstPlate"), QStringLiteral("First plate"));
        auto* second = field(QStringLiteral("SecondPlate"), QStringLiteral("Second plate"));
        auto* hint = new QLabel(sceneGroup);
        hint->setObjectName(QStringLiteral("SagaInspectorCoopHint"));
        hint->setWordWrap(true);
        SetStyleRole(hint, "muted");
        sceneForm->addRow(hint);
        const auto refresh = [this, moduleId, attachment, rule, first, second, hint]
        {
            const QSignalBlocker blockRule(rule), blockFirst(first), blockSecond(second);
            const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
            if (!scene) return;
            const auto own = OwnSettings(attachment);
            const auto link = [&](const char* name)
            {
                const auto current = CurrentSetting(moduleId, name);
                return own.value(QString::fromLatin1(name)).toString(
                    current ? QString::fromStdString(current->DefaultString()) : QString{});
            };
            const auto a = link("FirstPlate");
            const auto b = link("SecondPlate");
            const auto declared = CurrentSetting(moduleId, "PlayersRequired");
            const auto required = own.value(QStringLiteral("PlayersRequired"))
                .toDouble(declared ? declared->DefaultNumber().value_or(2) : 2);
            const bool both = required != 1;
            if (rule->count() == 0)
            {
                rule->addItem(QStringLiteral("Two different players"), 2);
                rule->addItem(QStringLiteral("Either plate"), 1);
            }
            rule->setCurrentIndex(both ? 0 : 1);

            const auto plate = QString::fromStdString(BehaviorIdFromClassName("CoopPlate"));
            std::vector<std::pair<QString, QString>> choices;
            QHash<QString, int> names;
            for (const auto& entity : scene->Entities())
            {
                if (entity.place != "World" || entity.entityId == selectedEntityId) continue;
                for (const auto& component : entity.components)
                {
                    if (component.type != "BehaviorAttachment") continue;
                    const auto data = ParseComponent(component);
                    if (data.value(QStringLiteral("behaviorModuleId")).toString() != plate ||
                        !data.value(QStringLiteral("enabled")).toBool(true)) continue;
                    const auto name = QString::fromStdString(entity.name);
                    ++names[name];
                    choices.emplace_back(QString::fromStdString(entity.entityId), name);
                    break;
                }
            }
            const auto fill = [&](QComboBox* box, const QString& value, const QString& other, bool optional)
            {
                box->clear();
                box->addItem(optional ? QStringLiteral("Optional") : QStringLiteral("Choose a plate"), QStringLiteral(""));
                for (const auto& [id, name] : choices)
                {
                    if (id == other && id != value) continue;
                    box->addItem(names.value(name) > 1 || name.isEmpty() ? name + " (" + id + ")" : name, id);
                }
                const bool missing = box->findData(value) < 0;
                if (missing) box->addItem(QStringLiteral("Unavailable (%1)").arg(value), value);
                box->setCurrentIndex(box->findData(value));
                return missing;
            };
            const bool missingA = fill(first, a, b, false);
            const bool missingB = fill(second, b, a, !both);
            if (missingA || missingB) hint->setText(QStringLiteral("A linked plate is missing or disabled. Choose another plate."));
            else if (!a.isEmpty() && a == b) hint->setText(QStringLiteral("Choose two different plates."));
            else if (choices.size() < (both ? 2u : 1u))
                hint->setText(both ? QStringLiteral("Add two Co-op Plates to the scene.") : QStringLiteral("Add a Co-op Plate to the scene."));
            else if (a.isEmpty() || (both && b.isEmpty()))
                hint->setText(both ? QStringLiteral("Choose two different plates.") : QStringLiteral("Choose the first plate."));
            else hint->setText(both ? QStringLiteral("One player on each plate. Stays open until restart.")
                                   : QStringLiteral("One player on either plate. Stays open until restart."));
        };
        refresh();
        settingRefreshers.push_back(refresh);
    }

    /// The settings a behavior's C# declares with [SagaSetting], each with
    /// its value for this object, as the editor design shows them. A value
    /// changed here is this object's own unless the creator picks every
    /// object, which changes the default in the script.
    void AddBehaviorSettings(const SceneComponentReadModel& component)
    {
        const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                  .toString().toStdString();
        const auto* script = FindBehaviorScript(moduleId);
        if (!script) return;
        const auto settings = ReadBehaviorSettings(script->Text());
        if (settings.empty()) return;
        const auto attachment = AttachmentOf(component);
        const auto declares = [&](const char* name, const char* type)
        {
            return std::any_of(settings.begin(), settings.end(),
                [&](const auto& field) { return field.name == name && field.type == type; });
        };
        if (moduleId == BehaviorIdFromClassName("CoopDoor") && declares("FirstPlate", "string") &&
            declares("SecondPlate", "string") && declares("PlayersRequired", "int"))
        {
            AddCoopLinks(moduleId, attachment);
            for (const auto& setting : settings)
                if (setting.name != "FirstPlate" && setting.name != "SecondPlate" && setting.name != "PlayersRequired")
                    AddSettingRow(setting, moduleId, attachment, nullptr);
            AddSourceLink(moduleId, *script, settings);
            return;
        }
        int users = 0;
        for (const auto& entity : workspace->ActiveScene()->Entities())
            for (const auto& other : entity.components)
                if (other.type == "BehaviorAttachment" &&
                    ParseComponent(other).value(QStringLiteral("behaviorModuleId")).toString().toStdString() == moduleId)
                    ++users;
        QComboBox* scope = nullptr;
        if (users > 1)
        {
            auto* used = new QLabel(QStringLiteral("Used by %1 objects in this scene.").arg(users), sceneGroup);
            used->setObjectName(QStringLiteral("SagaInspectorSettingUsers"));
            SetStyleRole(used, "muted");
            sceneForm->addRow(used);
            scope = new QComboBox(sceneGroup);
            scope->setObjectName(QStringLiteral("SagaInspectorSettingScope"));
            scope->addItem(QStringLiteral("This object only"));
            scope->addItem(QStringLiteral("Every object with %1").arg(ReadableReference(QString::fromStdString(moduleId))));
            scope->setToolTip(QStringLiteral("Every object changes the default in the script. Objects with their own value keep it."));
            sceneForm->addRow(QStringLiteral("Apply changes to"), scope);
        }
        for (const auto& setting : settings) AddSettingRow(setting, moduleId, attachment, scope);
        if (users > 1) AddSettingsByObject(moduleId, settings, scope);
        AddSourceLink(moduleId, *script, settings);
    }

    /// When several objects run the behavior: for each setting that one of
    /// them changed, every object's value, its own (Custom) or the script's
    /// (Default), as the editor design shows "Opening distance by object".
    /// A note says what a change reaches. A name selects that object.
    void AddSettingsByObject(const std::string& moduleId, const std::vector<BehaviorSetting>& settings,
                             QComboBox* scope)
    {
        auto* table = new QWidget(sceneGroup);
        table->setObjectName(QStringLiteral("SagaInspectorSettingsByObject"));
        auto* rows = new QVBoxLayout(table);
        rows->setContentsMargins(0, 10, 0, 0);
        rows->setSpacing(0);
        sceneForm->addRow(table);
        const auto fill = [this, table, rows, moduleId, settings]
        {
            while (auto* item = rows->takeAt(0))
            {
                delete item->widget();
                delete item;
            }
            const auto* scene = workspace ? workspace->ActiveScene() : nullptr;
            if (!scene) return;
            struct User
            {
                std::string entityId;
                QString name;
                QJsonObject own;
            };
            std::vector<User> users;
            for (const auto& entity : scene->Entities())
                for (const auto& component : entity.components)
                    if (component.type == "BehaviorAttachment" &&
                        ParseComponent(component).value(QStringLiteral("behaviorModuleId")).toString().toStdString() ==
                            moduleId)
                    {
                        users.push_back({entity.entityId,
                                         QString::fromStdString(entity.name.empty() ? entity.entityId : entity.name),
                                         ParseComponent(component).value(QStringLiteral("instanceConfiguration")).toObject()});
                        break;
                    }
            for (const auto& declared : settings)
            {
                const auto current = CurrentSetting(moduleId, declared.name);
                if (!current) continue;
                const auto key = QString::fromStdString(declared.name);
                const bool anyCustom = std::any_of(users.begin(), users.end(),
                                                   [&key](const User& user) { return user.own.contains(key); });
                if (!anyCustom) continue;
                auto* kicker = MakeKickerLabel(QString::fromStdString(declared.label) + QStringLiteral(" by object"), table);
                kicker->setObjectName(QStringLiteral("SagaInspectorByObjectTitle.") + key);
                kicker->setContentsMargins(0, 8, 0, 6);
                rows->addWidget(kicker);
                for (const auto& user : users)
                {
                    const bool custom = user.own.contains(key);
                    QString value;
                    if (current->Numeric())
                    {
                        const double number = custom ? user.own.value(key).toDouble()
                                                     : current->DefaultNumber().value_or(0.0);
                        value = WithUnit(number, declared.unit);
                    }
                    else
                        value = custom ? user.own.value(key).toString()
                                       : QString::fromStdString(current->DefaultString());
                    auto* line = new QFrame(table);
                    line->setObjectName(QStringLiteral("SagaInspectorByObjectRow"));
                    line->setProperty("sagaEntity", QString::fromStdString(user.entityId));
                    auto* layout = new QHBoxLayout(line);
                    layout->setContentsMargins(0, 8, 0, 8);
                    layout->setSpacing(8);
                    line->setMinimumHeight(40);
                    auto* name = new QToolButton(line);
                    name->setObjectName(QStringLiteral("SagaInspectorByObjectName"));
                    name->setText(user.name);
                    name->setAutoRaise(true);
                    name->setCursor(Qt::PointingHandCursor);
                    name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
                    name->setToolTip(QStringLiteral("Select %1").arg(user.name));
                    auto font = name->font();
                    font.setWeight(user.entityId == selectedEntityId ? QFont::DemiBold : QFont::Normal);
                    name->setFont(font);
                    layout->addWidget(name, 2, Qt::AlignLeft);
                    auto* where = new QLabel(custom ? QStringLiteral("Custom") : QStringLiteral("Default"), line);
                    where->setObjectName(QStringLiteral("SagaInspectorByObjectSource"));
                    if (custom)
                        where->setStyleSheet(QStringLiteral("color: palette(link);"));
                    else
                        SetStyleRole(where, "muted");
                    layout->addWidget(where, 2);
                    auto* shown = new QLabel(value, line);
                    shown->setObjectName(QStringLiteral("SagaInspectorByObjectValue"));
                    shown->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
                    layout->addWidget(shown, 1);
                    rows->addWidget(line);
                    const auto entityId = user.entityId;
                    QObject::connect(name, &QToolButton::clicked, table, [this, entityId]
                    {
                        // After the click: selecting another object rebuilds
                        // the Inspector, this button included.
                        QTimer::singleShot(0, widget, [this, entityId]
                        {
                            if (!selectionMgr || !workspace || !workspace->ActiveScene()) return;
                            selectionMgr->SetSelection(SceneSelectionId(workspace->ActiveScene()->SceneId(), entityId));
                        });
                    });
                }
            }
            table->setVisible(rows->count() > 0);
        };
        fill();
        settingRefreshers.push_back(fill);
        // What a change reaches, said once under the settings.
        auto* note = new QWidget(sceneGroup);
        note->setObjectName(QStringLiteral("SagaInspectorSettingScopeNote"));
        auto* noteRow = new QHBoxLayout(note);
        noteRow->setContentsMargins(0, 10, 0, 0);
        noteRow->setSpacing(8);
        auto* lock = new QLabel(note);
        lock->setPixmap(MakeEditorIcon(EditorIcon::Lock, EditorIconSurface::Theme, EditorIconColor::Mono).pixmap(16, 16));
        noteRow->addWidget(lock, 0, Qt::AlignTop);
        auto* words = new QLabel(note);
        words->setObjectName(QStringLiteral("SagaInspectorSettingScopeText"));
        words->setWordWrap(true);
        SetStyleRole(words, "muted");
        noteRow->addWidget(words, 1);
        sceneForm->addRow(note);
        const auto say = [lock, words, scope]
        {
            const bool everyObject = scope && scope->currentIndex() == 1;
            lock->setVisible(!everyObject);
            words->setText(everyObject ? QStringLiteral("Changes go into the script, for every object that keeps the default.")
                                       : QStringLiteral("The shared behavior stays unchanged."));
        };
        say();
        if (scope) QObject::connect(scope, &QComboBox::currentIndexChanged, note, [say](int) { say(); });
    }

    /// With technical details on, the Source block under a behavior: its language and where
    /// the file lives, how many objects in the scene run it, its file, and
    /// Find references for the type it declares.
    void AddBehaviorSource(const SceneComponentReadModel& component)
    {
        const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                  .toString().toStdString();
        auto* script = FindBehaviorScript(moduleId);
        if (!script) return;
        auto* block = new QWidget(sceneGroup);
        block->setObjectName(QStringLiteral("SagaInspectorSource"));
        auto* layout = new QVBoxLayout(block);
        layout->setContentsMargins(0, 10, 0, 4);
        layout->setSpacing(6);
        layout->addWidget(MakeKickerLabel(QStringLiteral("Source"), block));
        const auto path = script->Snapshot().canonicalSourcePath;
        bool inProject = false;
        if (workspace && workspace->Project() && !workspace->Project()->rootPath.empty())
        {
            std::error_code error;
            const auto relative = std::filesystem::relative(path, workspace->Project()->rootPath, error);
            inProject = !error && !relative.empty() && *relative.begin() != "..";
        }
        auto* origin = new QLabel(QStringLiteral("C#  /  %1").arg(inProject ? QStringLiteral("Project")
                                                                         : QStringLiteral("Package")), block);
        origin->setObjectName(QStringLiteral("SagaInspectorSourceOrigin"));
        origin->setStyleSheet(QStringLiteral("font-weight: 600;"));
        origin->setToolTip(QString::fromStdString(path.generic_string()));
        layout->addWidget(origin);
        int users = 0;
        for (const auto& entity : workspace->ActiveScene()->Entities())
            for (const auto& other : entity.components)
                if (other.type == "BehaviorAttachment" &&
                    ParseComponent(other).value(QStringLiteral("behaviorModuleId")).toString().toStdString() == moduleId)
                {
                    ++users;
                    break;
                }
        auto* attached = new QLabel(users == 1 ? QStringLiteral("Attached to 1 object")
                                               : QStringLiteral("Attached to %1 objects").arg(users), block);
        attached->setObjectName(QStringLiteral("SagaInspectorSourceUsers"));
        SetStyleRole(attached, "muted");
        layout->addWidget(attached);
        auto* file = new QToolButton(block);
        file->setObjectName(QStringLiteral("SagaInspectorSourceFile"));
        file->setText(QString::fromStdString(path.filename().string()));
        file->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        file->setAutoRaise(true);
        file->setToolTip(QStringLiteral("Open the C# in the Code Box"));
        BindThemedIcon(file, [file](const QIcon& icon) { file->setIcon(icon); }, EditorIcon::ScriptCSharp);
        layout->addWidget(file, 0, Qt::AlignLeft);
        // The type the file declares; the file's name when none is found.
        std::string symbol = path.stem().string();
        for (const auto& declared : ReadCSharpOutline(script->Text()))
            if (declared.kind == CSharpSymbolKind::Type) { symbol = declared.name; break; }
        auto* references = new QToolButton(block);
        references->setObjectName(QStringLiteral("SagaInspectorFindReferences"));
        references->setText(QStringLiteral("Find references"));
        references->setToolTip(QStringLiteral("Where the code uses %1").arg(QString::fromStdString(symbol)));
        references->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        references->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        references->setEnabled(static_cast<bool>(findReferences));
        BindThemedIcon(references, [references](const QIcon& icon) { references->setIcon(icon); }, EditorIcon::Search,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        layout->addWidget(references);
        QObject::connect(file, &QToolButton::clicked, block, [this, moduleId]
        {
            if (auto* found = FindBehaviorScript(moduleId); found && openScript) openScript(*found);
        });
        QObject::connect(references, &QToolButton::clicked, block, [this, moduleId, symbol]
        {
            if (auto* found = FindBehaviorScript(moduleId); found && findReferences) findReferences(*found, symbol);
        });
        sceneForm->addRow(block);
    }

    /// Under a behavior's settings: its C# file,
    /// and the line of the setting last worked on, which opens the code there.
    void AddSourceLink(const std::string& moduleId, const CSharpSourceDocument& script,
                       const std::vector<BehaviorSetting>& settings)
    {
        auto* row = new QWidget(sceneGroup);
        row->setObjectName(QStringLiteral("SagaInspectorSourceLink"));
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 6, 0, 0);
        layout->setSpacing(6);
        auto* file = new QToolButton(row);
        file->setObjectName(QStringLiteral("SagaInspectorSourceFile"));
        file->setText(QString::fromStdString(script.Snapshot().canonicalSourcePath.filename().string()));
        file->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        file->setAutoRaise(true);
        file->setToolTip(QStringLiteral("Open the C# in the Code Box"));
        BindThemedIcon(file, [file](const QIcon& icon) { file->setIcon(icon); }, EditorIcon::ScriptCSharp);
        auto* line = new QToolButton(row);
        line->setObjectName(QStringLiteral("SagaInspectorSourceLine"));
        line->setAutoRaise(true);
        SetButtonKind(line, "link");
        file->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        file->setMinimumWidth(48);
        layout->addWidget(file, 1);
        layout->addWidget(line);
        // The line follows the setting being worked on; the first one at first.
        std::map<QString, std::uint32_t> lines;
        for (const auto& setting : settings) lines.emplace(QString::fromStdString(setting.name), setting.line);
        auto shown = std::make_shared<std::uint32_t>(settings.empty() ? 0u : settings.front().line);
        const auto show = [line, shown] { line->setText(QStringLiteral("Line %1").arg(*shown)); line->setVisible(*shown > 0); };
        show();
        QObject::connect(qApp, &QApplication::focusChanged, row, [lines, shown, show](QWidget*, QWidget* now)
        {
            for (auto* widget = now; widget; widget = widget->parentWidget())
            {
                const auto name = widget->objectName();
                if (!name.startsWith(QStringLiteral("SagaInspectorSetting."))) continue;
                auto key = name.mid(static_cast<int>(std::strlen("SagaInspectorSetting.")));
                for (const auto& [setting, at] : lines)
                    if (key.startsWith(setting) && at > 0)
                    {
                        *shown = at;
                        show();
                        return;
                    }
            }
        });
        const auto open = [this, moduleId](std::uint32_t at)
        {
            auto* found = FindBehaviorScript(moduleId);
            if (!found) return;
            if (openScriptLine && at > 0) openScriptLine(*found, at);
            else if (openScript) openScript(*found);
        };
        QObject::connect(file, &QToolButton::clicked, row, [open] { open(0); });
        QObject::connect(line, &QToolButton::clicked, row, [open, shown] { open(*shown); });
        sceneForm->addRow(row);
    }

    void AddSettingRow(const BehaviorSetting& declared, const std::string& moduleId,
                       const std::string& attachment, QComboBox* scope)
    {
        const auto name = declared.name;
        const auto key = QString::fromStdString(name);
        const auto everyObject = [scope] { return scope && scope->currentIndex() == 1; };
        // Writes a value: as this object's own, or as the script's default.
        const auto commit = [this, moduleId, attachment, name, key, everyObject](const QJsonValue& value)
        {
            const auto current = CurrentSetting(moduleId, name);
            if (!current) return;
            if (everyObject())
            {
                auto* script = FindBehaviorScript(moduleId);
                const auto literal = current->Numeric()
                    ? BehaviorSettingLiteral(current->type, value.toDouble())
                    : BehaviorSettingLiteral(current->type, value.toString().toStdString());
                const auto changed = script ? WithBehaviorSettingDefault(script->Text(), name, literal) : std::nullopt;
                if (changed && script->ReplaceText(*changed))
                {
                    auto own = OwnSettings(attachment);
                    if (own.contains(key))
                    {
                        own.remove(key);
                        WriteOwnSettings(attachment, own);
                    }
                }
                for (const auto& refresh : settingRefreshers) refresh();
                return;
            }
            auto own = OwnSettings(attachment);
            own.insert(key, current->type == "int" ? QJsonValue(static_cast<int>(std::lround(value.toDouble())))
                                                   : value);
            WriteOwnSettings(attachment, own);
        };
        const auto reset = [this, attachment, key]
        {
            auto own = OwnSettings(attachment);
            if (!own.contains(key)) return;
            own.remove(key);
            WriteOwnSettings(attachment, own);
        };
        const auto objectName = QStringLiteral("SagaInspectorSetting.") + key;

        auto* label = new QLabel(QString::fromStdString(declared.label), sceneGroup);
        label->setObjectName(objectName + QStringLiteral("Label"));
        label->setWordWrap(true);
        label->setToolTip(declared.description.empty() ? key
            : QString::fromStdString(declared.description) + QStringLiteral(" (") + key + QLatin1Char(')'));
        auto* defaultLine = new QWidget(sceneGroup);
        auto* defaultRow = new QHBoxLayout(defaultLine);
        defaultRow->setContentsMargins(0, 0, 0, 0);
        auto* defaultText = new QLabel(defaultLine);
        defaultText->setObjectName(objectName + QStringLiteral("Default"));
        defaultText->setWordWrap(true);
        SetStyleRole(defaultText, "muted");
        defaultRow->addWidget(defaultText, 1);
        auto* resetButton = new QToolButton(defaultLine);
        resetButton->setObjectName(objectName + QStringLiteral("Reset"));
        resetButton->setText(QStringLiteral("Reset"));
        resetButton->setToolTip(QStringLiteral("Use the default again"));
        resetButton->setAutoRaise(true);
        SetButtonKind(resetButton, "link");
        defaultRow->addWidget(resetButton);
        QObject::connect(resetButton, &QToolButton::clicked, reset);

        if (!declared.Numeric())
        {
            auto* text = new QLineEdit(sceneGroup);
            text->setObjectName(objectName);
            sceneForm->addRow(label, text);
            sceneForm->addRow(defaultLine);
            QObject::connect(text, &QLineEdit::editingFinished, [text, commit] { commit(text->text()); });
            const auto refresh = [this, moduleId, attachment, name, key, text, defaultText, resetButton, defaultLine]
            {
                const auto current = CurrentSetting(moduleId, name);
                if (!current) return;
                const auto own = OwnSettings(attachment);
                const bool mine = own.value(key).isString();
                if (!text->hasFocus())
                    text->setText(mine ? own.value(key).toString() : QString::fromStdString(current->DefaultString()));
                defaultText->setText(QStringLiteral("Default ") + QString::fromStdString(current->DefaultString()));
                resetButton->setVisible(mine);
                defaultLine->setVisible(mine);
            };
            refresh();
            settingRefreshers.push_back(refresh);
            return;
        }

        const bool whole = declared.type == "int";
        const bool ranged = declared.min && declared.max && *declared.max > *declared.min;
        auto* number = new QDoubleSpinBox(sceneGroup);
        number->setObjectName(objectName);
        number->setButtonSymbols(QAbstractSpinBox::NoButtons);
        number->setKeyboardTracking(false);
        number->setDecimals(whole ? 0 : 2);
        number->setSingleStep(whole ? 1.0 : 0.1);
        // The slider shows the usual range; typing may go past it.
        number->setRange(-1000000.0, 1000000.0);
        if (!declared.unit.empty()) number->setSuffix(QLatin1Char(' ') + DisplayUnit(declared.unit));
        number->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        number->setFixedWidth(96);
        auto* field = new QWidget(sceneGroup);
        auto* fieldRow = new QHBoxLayout(field);
        fieldRow->setContentsMargins(0, 0, 0, 0);
        fieldRow->addStretch(1);
        fieldRow->addWidget(number);
        sceneForm->addRow(label, field);
        QObject::connect(number, qOverload<double>(&QDoubleSpinBox::valueChanged),
                         [commit](double value) { commit(value); });

        QSlider* slider = nullptr;
        if (ranged)
        {
            const double low = *declared.min;
            const double high = *declared.max;
            auto* sliderBox = new QWidget(sceneGroup);
            auto* column = new QVBoxLayout(sliderBox);
            column->setContentsMargins(0, 0, 0, 0);
            column->setSpacing(0);
            slider = new QSlider(Qt::Horizontal, sliderBox);
            slider->setObjectName(objectName + QStringLiteral("Slider"));
            slider->setRange(0, 1000);
            column->addWidget(slider);
            auto* ends = new QHBoxLayout();
            auto* lowText = new QLabel(WithUnit(low, declared.unit), sliderBox);
            auto* highText = new QLabel(WithUnit(high, declared.unit), sliderBox);
            SetStyleRole(lowText, "muted");
            SetStyleRole(highText, "muted");
            ends->addWidget(lowText);
            ends->addStretch(1);
            ends->addWidget(highText);
            column->addLayout(ends);
            sceneForm->addRow(sliderBox);
            const auto valueAt = [low, high, whole](int position)
            {
                const double value = low + (high - low) * position / 1000.0;
                return whole ? std::round(value) : std::round(value * 100.0) / 100.0;
            };
            // Dragging shows the value; letting go writes it once, so one
            // drag is one step to undo.
            QObject::connect(slider, &QSlider::valueChanged, [slider, number, valueAt, commit](int position)
            {
                const QSignalBlocker blocker(number);
                number->setValue(valueAt(position));
                if (!slider->isSliderDown()) commit(valueAt(position));
            });
            QObject::connect(slider, &QSlider::sliderReleased, [slider, valueAt, commit]
            { commit(valueAt(slider->value())); });
        }
        sceneForm->addRow(defaultLine);

        // A distance can be seen in the scene, as a ring around the object.
        if (declared.unit == "m")
        {
            auto* line = new QWidget(sceneGroup);
            auto* row = new QHBoxLayout(line);
            row->setContentsMargins(0, 0, 0, 0);
            row->setSpacing(6);
            auto* eye = new QLabel(line);
            eye->setPixmap(MakeEditorIcon(EditorIcon::Visible, EditorIconSurface::Theme, EditorIconColor::Mono)
                               .pixmap(16, 16));
            row->addWidget(eye);
            auto* words = new QLabel(QStringLiteral("Show range in scene"), line);
            words->setWordWrap(true);
            row->addWidget(words, 1);
            QCheckBox* toggle = new InspectorSwitch(line);
            toggle->setObjectName(objectName + QStringLiteral("Range"));
            toggle->setToolTip(QStringLiteral("Draw this distance as a ring around the object in the scene"));
            row->addWidget(toggle);
            sceneForm->addRow(line);
            const auto rangeKey = moduleId + "/" + name;
            rangeRows.push_back({rangeKey, moduleId, name, attachment, toggle});
            QObject::connect(toggle, &QCheckBox::toggled, [this, rangeKey](bool on)
            {
                rangeChoice = on ? rangeKey : std::string("-");
                ShowChosenRange();
            });
        }

        const auto refresh = [this, moduleId, attachment, name, key, number, slider, defaultText,
                              resetButton, defaultLine, declared]
        {
            const auto current = CurrentSetting(moduleId, name);
            if (!current) return;
            const auto own = OwnSettings(attachment);
            const bool mine = own.value(key).isDouble();
            const double fallback = current->DefaultNumber().value_or(0.0);
            const double value = mine ? own.value(key).toDouble() : fallback;
            {
                const QSignalBlocker blocker(number);
                if (!number->hasFocus()) number->setValue(value);
            }
            if (slider && declared.min && declared.max)
            {
                const QSignalBlocker blocker(slider);
                const double span = *declared.max - *declared.min;
                slider->setValue(static_cast<int>(std::lround(
                    std::clamp((value - *declared.min) / span, 0.0, 1.0) * 1000.0)));
            }
            defaultText->setText(QStringLiteral("Default ") + WithUnit(fallback, current->unit));
            // The default shows only beside a value of this object's own.
            resetButton->setVisible(mine);
            defaultLine->setVisible(mine);
            if (declared.unit == "m") ShowChosenRange();
        };
        refresh();
        settingRefreshers.push_back(refresh);
    }

    /// What the behavior does, in the words of its script's summary.
    void AddBehaviorSummary(const SceneComponentReadModel& component)
    {
        const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                  .toString().toStdString();
        const auto* script = FindBehaviorScript(moduleId);
        const auto summary = script ? BehaviorSummary(script->Text()) : QString();
        if (summary.isEmpty()) return;
        auto* about = new QLabel(summary, sceneGroup);
        about->setObjectName(QStringLiteral("SagaInspectorBehaviorAbout"));
        about->setWordWrap(true);
        SetStyleRole(about, "muted");
        sceneForm->addRow(about);
    }

    void AddComponentMenu(const SceneEntityReadModel& entity)
    {
        if (!journal) return;
        auto* add = new QToolButton(sceneGroup);
        add->setObjectName(QStringLiteral("SagaInspectorAddComponent"));
        add->setText(Technical() ? QStringLiteral("Add Component") : QStringLiteral("Add to Object"));
        add->setPopupMode(QToolButton::InstantPopup);
        // One wide button at the end, as in the editor design.
        SetButtonKind(add, "inspectorAdd");
        add->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        add->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        BindThemedIcon(add, [add](const QIcon& icon) { add->setIcon(icon); }, EditorIcon::Add,
                       EditorIconSurface::Theme, EditorIconColor::Mono);
        auto* menu = new QMenu(add);
        const auto offer = [&](const SceneComponentPreset& preset)
        {
            const bool present = std::any_of(entity.components.begin(), entity.components.end(),
                [&](const auto& component) { return component.type == preset.type; });
            auto* action = menu->addAction(QString::fromStdString(preset.displayName));
            action->setObjectName(QString::fromStdString("saga.inspector.add." + preset.type));
            action->setEnabled(!present);
            QObject::connect(action, &QAction::triggered, [this, json = preset.componentJson]
            {
                if (!workspace || !workspace->ActiveScene() || !journal) return;
                SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
                (void)transaction.AddComponent(selectedEntityId, json);
            });
        };
        for (const auto& preset : BuiltinComponentPresets()) offer(preset);
        if (const auto* scene = FoldlightScene())
        {
            const bool flat = scene->Dimension() == SceneDimension::TwoD;
            if (std::any_of(entity.components.begin(), entity.components.end(), [flat](const auto& component)
                { return component.type == (flat ? "MeshRenderer" : "Sprite"); }))
                offer({"Foldlight", "Foldlight", flat ? R"({"type":"Foldlight","depth":-1})"
                                                     : R"({"type":"Foldlight","upright":true})"});
        }
        menu->addSeparator();
        // An object may run several behaviors, so this stays on.
        auto* behavior = menu->addAction(QStringLiteral("New Behavior..."));
        behavior->setObjectName(QStringLiteral("saga.inspector.add.behavior"));
        behavior->setEnabled(workspace && workspace->IsOpen());
        QObject::connect(behavior, &QAction::triggered, [this]
        {
            bool accepted = false;
            const auto typed = QInputDialog::getText(widget, QStringLiteral("New Behavior"),
                QStringLiteral("Name, such as Door Opener:"), QLineEdit::Normal, {}, &accepted);
            if (!accepted || typed.trimmed().isEmpty()) return;
            const auto failure = AddBehavior(typed.toStdString());
            if (!failure.empty())
                QMessageBox::warning(widget, QStringLiteral("New Behavior"), QString::fromStdString(failure));
        });
        add->setMenu(menu);
        sceneForm->addRow(add);
    }

    /// The open project's C# source that declares this behavior module.
    CSharpSourceDocument* FindBehaviorScript(const std::string& moduleId) const
    {
        if (!workspace || moduleId.empty()) return nullptr;
        const std::string marker = "SagaBehaviorModule(\"" + moduleId + "\")";
        for (const auto& script : workspace->Scripts())
            if (script->Text().find(marker) != std::string::npos)
                return script.get();
        // Without the attribute the id comes from namespace and class, as
        // the script tools give it (StarterArena.DoorController).
        for (const auto& script : workspace->Scripts())
        {
            const auto ids = BehaviorIdsDeclaredIn(script->Text());
            if (std::find(ids.begin(), ids.end(), moduleId) != ids.end())
                return script.get();
        }
        // A behavior made with New Behavior is named after its file.
        for (const auto& script : workspace->Scripts())
            if (BehaviorIdFromClassName(
                    script->Snapshot().canonicalSourcePath.stem().string()) == moduleId)
                return script.get();
        return nullptr;
    }

    /// Makes (or reuses) the C# file for the typed name, attaches it to the
    /// selected entity and shows it in the Code box. Empty on success,
    /// otherwise why it could not.
    std::string AddBehavior(std::string_view typed, std::string entityId = {}, bool open = true,
                            CSharpSourceDocument** made = nullptr)
    {
        // Making the script changes the project, and the panels refresh
        // while it happens: hold on to the object the user picked.
        if (entityId.empty()) entityId = selectedEntityId;
        if (!workspace || !workspace->ActiveScene() || !journal || entityId.empty())
            return "Select an object in an open scene first.";
        const auto plan = PlanNewBehavior(typed, entityId);
        if (plan.className.empty()) return "The name needs at least one letter.";
        const auto* entity = workspace->ActiveScene()->FindEntity(entityId);
        if (!entity) return "Select an object in an open scene first.";
        // Asked before the file is made, so a refused name leaves no script behind.
        const bool runsIt = std::any_of(entity->components.begin(), entity->components.end(),
            [&](const SceneComponentReadModel& component)
            {
                return component.type == "BehaviorAttachment" &&
                    component.canonicalProperties.find("\"" + plan.behaviorModuleId + "\"") != std::string::npos;
            });
        if (runsIt) return "This object already runs " + plan.className + ".";
        auto* script = workspace->CreateOrOpenScript(plan.fileName, NewBehaviorSource(plan.className));
        if (!script) return "Could not create " + plan.fileName + " in the project's script folder.";
        auto* scene = workspace->ActiveScene();
        if (!scene || !scene->FindEntity(entityId))
            return "The object went away while " + plan.fileName + " was made.";
        SceneDocumentTransaction transaction(*scene, *journal);
        if (!transaction.AddComponent(entityId, NewBehaviorAttachmentJson(plan)))
            return "Could not add " + plan.className + " to this object. " +
                (scene->Diagnostics().empty() ? std::string("The scene refused it.")
                                              : scene->Diagnostics().front().message);
        if (made) *made = script;
        if (open && openScript) openScript(*script);
        return {};
    }

    /// The script an object runs first; one named after it is made and
    /// added when it runs none, as "+ New script" would. Nothing is opened.
    std::string ScriptFor(const std::string& entityId, CSharpSourceDocument*& out)
    {
        out = nullptr;
        if (!workspace || !workspace->ActiveScene() || !journal) return "Open a scene first.";
        const auto* entity = workspace->ActiveScene()->FindEntity(entityId);
        if (!entity) return "That object is not in the open scene.";
        for (const auto& component : entity->components)
            if (component.type == "BehaviorAttachment")
                if (auto* script = FindBehaviorScript(ParseComponent(component)
                        .value(QStringLiteral("behaviorModuleId")).toString().toStdString()))
                {
                    out = script;
                    return {};
                }
        const std::string base = (BehaviorClassNameFromText(entity->name).empty() ? std::string("My")
                                                                                 : entity->name) + " Script";
        for (int number = 1; number < 1000; ++number)
        {
            const auto name = number == 1 ? base : base + " " + std::to_string(number);
            const auto plan = PlanNewBehavior(name, entityId);
            if (plan.className.empty()) return "The object's name needs at least one letter.";
            const bool taken = std::any_of(workspace->Scripts().begin(), workspace->Scripts().end(),
                [&](const auto& script)
                {
                    return script->Snapshot().canonicalSourcePath.filename().string() == plan.fileName ||
                        script->Snapshot().canonicalSourcePath.stem().string() == plan.className;
                });
            if (!taken) return AddBehavior(name, entityId, false, &out);
        }
        return "That object has too many scripts already.";
    }

    /// A new script for the selected object, named after it: the first of
    /// "Player Script", "Player Script 2", ... whose file is not in the
    /// project yet, so it is always a new C# file.
    std::string RemoveScript(const CSharpSourceDocument& script)
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty())
            return "Select an object in an open scene first.";
        const auto* entity = workspace->ActiveScene()->FindEntity(selectedEntityId);
        if (!entity) return "Select an object in an open scene first.";
        std::vector<std::string> attachments;
        for (const auto& component : entity->components)
            if (component.type == "BehaviorAttachment" &&
                FindBehaviorScript(ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                       .toString().toStdString()) == &script)
                attachments.push_back(AttachmentOf(component));
        if (attachments.empty()) return "This object does not run that script.";
        // One undo step takes the script off the object; its C# file stays in
        // the project, so it can be added to this or another object again.
        SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
        for (const auto& attachment : attachments)
            if (!transaction.RemoveComponent(selectedEntityId, "BehaviorAttachment", attachment))
                return "The script could not be taken off this object.";
        return {};
    }

    std::string RemoveScriptEverywhere(const CSharpSourceDocument& script, int* objects)
    {
        if (objects) *objects = 0;
        if (!workspace || !journal) return "Open a project first.";
        for (const auto& scene : workspace->Scenes())
        {
            std::vector<std::pair<std::string, std::string>> attachments;
            for (const auto& entity : scene->Entities())
            {
                bool runs = false;
                for (const auto& component : entity.components)
                    if (component.type == "BehaviorAttachment" &&
                        FindBehaviorScript(ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                               .toString().toStdString()) == &script)
                    {
                        attachments.emplace_back(entity.entityId, AttachmentOf(component));
                        runs = true;
                    }
                if (runs && objects) ++*objects;
            }
            if (attachments.empty()) continue;
            SceneDocumentTransaction transaction(*scene, *journal);
            for (const auto& [entityId, attachment] : attachments)
                if (!transaction.RemoveComponent(entityId, "BehaviorAttachment", attachment))
                    return "The script could not be taken off " + entityId + ".";
        }
        return {};
    }

    std::string AddNewScript()
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty())
            return "Select an object in an open scene first.";
        const auto* entity = workspace->ActiveScene()->FindEntity(selectedEntityId);
        if (!entity) return "Select an object in an open scene first.";
        const std::string base = (BehaviorClassNameFromText(entity->name).empty() ? std::string("My")
                                                                                 : entity->name) + " Script";
        for (int number = 1; number < 1000; ++number)
        {
            const auto name = number == 1 ? base : base + " " + std::to_string(number);
            const auto plan = PlanNewBehavior(name, selectedEntityId);
            if (plan.className.empty()) return "The object's name needs at least one letter.";
            const bool taken = std::any_of(workspace->Scripts().begin(), workspace->Scripts().end(),
                [&](const auto& script)
                {
                    const auto file = script->Snapshot().canonicalSourcePath.filename().string();
                    return file == plan.fileName ||
                        script->Snapshot().canonicalSourcePath.stem().string() == plan.className;
                });
            if (!taken) return AddBehavior(name);
        }
        return "This object has too many scripts already.";
    }

    static std::array<double, 3> RowValues(const SceneTransformReadModel& transform, std::size_t row)
    {
        if (row == PositionRow) return transform.position;
        if (row == RotationRow) return RotationToEulerDegrees(transform.rotation);
        return transform.scale;
    }

    /// One axis of one row changed: only that value is written, so the
    /// rounding a spin box applies never leaks into the other values.
    void CommitTransformAxis(std::size_t row, std::size_t axis, double value)
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty()) return;
        auto& scene = *workspace->ActiveScene();
        const auto* entity = scene.FindEntity(selectedEntityId);
        if (!entity || !entity->transform) return;
        auto transform = *entity->transform;
        if (row == PositionRow) transform.position[axis] = value;
        else if (row == ScaleRow) transform.scale[axis] = value;
        else
        {
            auto degrees = RotationToEulerDegrees(transform.rotation);
            degrees[axis] = value;
            transform.rotation = EulerDegreesToRotation(degrees);
        }
        SceneDocumentTransaction transaction(scene, *journal);
        (void)transaction.SetTransform(selectedEntityId, transform);
    }

    void ShowTransformValues(const SceneTransformReadModel& transform)
    {
        for (std::size_t row = 0; row < 3; ++row)
        {
            const auto values = RowValues(transform, row);
            for (std::size_t axis = 0; axis < 3; ++axis)
            {
                auto* editor = transformEditors[row][axis];
                if (!editor) continue;
                const QSignalBlocker blocker(editor);
                editor->setValue(values[axis]);
            }
        }
    }

    void AddTransformRow(const QString& label, std::size_t row, QFormLayout* form, QWidget* parent)
    {
        static const char* axes[] = {"X", "Y", "Z"};
        static const char* rowNames[] = {"Position", "Rotation", "Scale"};
        auto* host = new QWidget(parent);
        auto* layout = new QHBoxLayout(host);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(4);
        for (std::size_t axis = 0; axis < 3; ++axis)
        {
            auto* editor = new QDoubleSpinBox(host);
            LetNumberFieldShrink(editor);
            editor->setObjectName(QStringLiteral("SagaInspector%1%2")
                .arg(QLatin1String(rowNames[row]), QLatin1String(axes[axis])));
            editor->setPrefix(QStringLiteral("%1 ").arg(QLatin1String(axes[axis])));
            editor->setKeyboardTracking(false);
            editor->setAccelerated(true);
            if (row == RotationRow)
            {
                editor->setRange(-360.0, 360.0);
                editor->setDecimals(2);
                editor->setSingleStep(1.0);
                editor->setSuffix(QString(QChar(0x00B0)));
            }
            else
            {
                editor->setRange(-1000000.0, 1000000.0);
                editor->setDecimals(3);
                editor->setSingleStep(0.1);
            }
            layout->addWidget(editor, 1);
            transformEditors[row][axis] = editor;
            QObject::connect(editor, qOverload<double>(&QDoubleSpinBox::valueChanged),
                [this, row, axis](double value) { CommitTransformAxis(row, axis, value); });
        }
        form->addRow(label, host);
    }

    /// Position, rotation and size sit under one line that opens them,
    /// after the object's behaviors.
    void AddFoldedTransform(const SceneTransformReadModel& transform)
    {
        auto* toggle = new DisclosureRow(QStringLiteral("Position, rotation and size"), sceneGroup);
        toggle->setObjectName(QStringLiteral("SagaInspectorTransformToggle"));
        toggle->setChecked(transformOpen);
        sceneForm->addRow(toggle);
        auto* box = new QWidget(sceneGroup);
        box->setObjectName(QStringLiteral("SagaInspectorTransformBox"));
        auto* form = new QFormLayout(box);
        form->setContentsMargins(0, 0, 0, 4);
        form->setRowWrapPolicy(QFormLayout::WrapLongRows);
        AddTransformRow(QStringLiteral("Position"), PositionRow, form, box);
        AddTransformRow(QStringLiteral("Rotation"), RotationRow, form, box);
        AddTransformRow(QStringLiteral("Size"), ScaleRow, form, box);
        box->setVisible(transformOpen);
        sceneForm->addRow(box);
        QObject::connect(toggle, &QAbstractButton::toggled, [this, box](bool open)
        {
            transformOpen = open;
            box->setVisible(open);
        });
        ShowTransformValues(transform);
        AddRule();
    }

    /// Keeps the open editors when only values changed, so a spin box the
    /// user is stepping through is not rebuilt under the cursor.
    bool UpdateSceneEntityInPlace(SelectableId selected)
    {
        const auto* entity = ResolveEntity(selected);
        if (!entity || selectedEntityId != entity->entityId ||
            componentSignature != ComponentSignature(*entity)) return false;
        if (nameEditor && !nameEditor->hasFocus())
            nameEditor->setText(QString::fromStdString(entity->name));
        ShowObjectHeader(*entity);
        if (entity->transform) ShowTransformValues(*entity->transform);
        ShowComponentValues();
        for (const auto& refresh : settingRefreshers) refresh();
        return true;
    }

    void RebuildSceneEntity(SelectableId selected)
    {
        RebuildSceneEntityForm(selected);
        TellObjectScripts(selected);
    }

    /// The scripts the selected object runs, for the blocks to list.
    void TellObjectScripts(SelectableId selected)
    {
        if (!objectScripts) return;
        std::vector<CSharpSourceDocument*> scripts;
        if (const auto* entity = ResolveEntity(selected))
            for (const auto& component : entity->components)
            {
                if (component.type != "BehaviorAttachment") continue;
                const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                          .toString().toStdString();
                auto* script = FindBehaviorScript(moduleId);
                if (script && std::find(scripts.begin(), scripts.end(), script) == scripts.end())
                    scripts.push_back(script);
            }
        // Two objects can run the same scripts; the values they show are their own.
        const auto entityId = ResolveEntity(selected) ? ResolveEntity(selected)->entityId : std::string{};
        if (scripts == lastObjectScripts && entityId == lastObjectEntity) return;
        lastObjectScripts = scripts;
        lastObjectEntity = entityId;
        objectScripts(std::move(scripts));
    }

    void RebuildSceneEntityForm(SelectableId selected)
    {
        if (UpdateSceneEntityInPlace(selected)) return;
        ClearSceneForm();
        const auto* entity = ResolveEntity(selected);
        if (!entity)
        {
            if (editors.empty())
            {
                placeholder->setText(kNothingSelected);
                placeholder->setVisible(true);
            }
            return;
        }
        selectedEntityId = entity->entityId;
        componentSignature = ComponentSignature(*entity);
        sceneGroup->setVisible(true);
        placeholder->setVisible(false);
        ShowObjectHeader(*entity);
        nameEditor = headerName;
        if (Technical())
        {
            auto* identity = new QLabel(QString::fromStdString(entity->entityId), sceneGroup);
            identity->setObjectName(QStringLiteral("SagaInspectorEntityId"));
            identity->setTextInteractionFlags(Qt::TextSelectableByMouse);
            sceneForm->addRow("Entity ID", identity);
        }
        AddKindRow(*entity);
        for (const auto& component : entity->components)
            if (component.type != "Transform") AddComponentFields(component);
        ShowComponentValues();
        if (entity->transform) AddFoldedTransform(*entity->transform);
        AddComponentMenu(*entity);
    }

    /// What the object is, on top: picking another kind adds what that
    /// kind needs and keeps the rest. An older scene reads each object's
    /// kind from its parts.
    void AddKindRow(const SceneEntityReadModel& entity)
    {
        if (!workspace || !workspace->ActiveScene()) return;
        auto* kind = new QComboBox(sceneGroup);
        kind->setObjectName(QStringLiteral("SagaInspectorKind"));
        for (const auto value : kSceneObjectKinds)
            kind->addItem(QString::fromUtf8(SceneObjectKindLabel(value).data(),
                                            static_cast<int>(SceneObjectKindLabel(value).size())),
                          QString::fromUtf8(value.data(), static_cast<int>(value.size())));
        kind->setCurrentIndex(kind->findData(QString::fromStdString(entity.kind)));
        kind->setEnabled(journal != nullptr);
        kind->setToolTip(QStringLiteral("What this object is. Another kind adds the parts it needs."));
        QObject::connect(kind, &QComboBox::activated, kind, [this, kind](int index)
        {
            if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty()) return;
            const auto value = kind->itemData(index).toString().toStdString();
            const auto* current = workspace->ActiveScene()->FindEntity(selectedEntityId);
            if (!current || current->kind == value) return;
            SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
            (void)transaction.SetKind(selectedEntityId, value);
        });
        sceneForm->addRow(QStringLiteral("Kind"), kind);
    }

    void DetachSelection()
    {
        delete animations.data();
        if (selectionMgr && selectionSubscription != kInvalidSelectionSubscription)
            selectionMgr->Unsubscribe(selectionSubscription);
        selectionSubscription = kInvalidSelectionSubscription;
        selectionMgr = nullptr;
    }

    void DetachScene()
    {
        if (observedScene && sceneSubscription != SceneDocument::InvalidChangeSubscription)
            observedScene->UnsubscribeChanges(sceneSubscription);
        observedScene = nullptr;
        sceneSubscription = SceneDocument::InvalidChangeSubscription;
    }

    void RefreshWorkspace()
    {
        DetachScene();
        if (workspace && workspace->ActiveScene())
        {
            observedScene = workspace->ActiveScene();
            sceneSubscription = observedScene->SubscribeChanges([this]
            {
                QTimer::singleShot(0, widget.data(), [this]
                {
                    RebuildSceneEntity(selectionMgr ? selectionMgr->GetPrimary() : kInvalidSelectableId);
                });
            });
        }
        RebuildSceneEntity(selectionMgr ? selectionMgr->GetPrimary() : kInvalidSelectableId);
    }

    void DetachWorkspace()
    {
        DetachScene();
        if (workspace && workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(workspaceSubscription);
        workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        workspace = nullptr;
    }

    // ─── Editor List Management ───────────────────────────────────────────────

    void ShowPlaceholder(const QString& text)
    {
        // Drop owned editors first so their native widgets are deleted
        // before the placeholder takes the layout row over.
        editors.clear();
        placeholder->setText(text);
        placeholder->setVisible(true);
    }

    void RebuildFromTypes(const std::vector<std::type_index>& types)
    {
        editors.clear();

        if (!registry || types.empty())
        {
            placeholder->setText(kNothingSelected);
            placeholder->setVisible(true);
            return;
        }

        placeholder->setVisible(false);

        for (const auto& typeIdx : types)
        {
            auto editor = registry->Create(typeIdx);
            if (!editor)
            {
                continue;
            }

            auto* native = editor->Widget();
            if (native)
            {
                editorLayout->addWidget(native);
            }
            editors.push_back(std::move(editor));
        }

        if (editors.empty())
        {
            placeholder->setText("No editors registered for this entity.");
            placeholder->setVisible(true);
        }
    }
};

// ─── InspectorPanel ───────────────────────────────────────────────────────────

InspectorPanel::InspectorPanel()
    : m_impl(std::make_unique<Impl>())
{}

InspectorPanel::~InspectorPanel() { m_impl->DetachSelection(); m_impl->DetachWorkspace(); }

PanelId     InspectorPanel::GetPanelId()      const { return "saga.panel.inspector"; }
std::string InspectorPanel::GetTitle()        const { return "Properties"; }
QWidget*    InspectorPanel::Widget() const noexcept { return m_impl->widget; }

void InspectorPanel::OnInit()     {}
void InspectorPanel::OnShutdown()
{
    m_impl->DetachSelection(); m_impl->DetachWorkspace(); m_impl->editors.clear();
}

// ─── Bindings ─────────────────────────────────────────────────────────────────

void InspectorPanel::SetSelectionManager(SelectionManager* mgr) noexcept
{
    m_impl->DetachSelection();
    m_impl->selectionMgr = mgr;
    if (mgr)
    {
        m_impl->selectionSubscription = mgr->Subscribe([impl = m_impl.get()](const auto& selection)
        { impl->RebuildSceneEntity(selection.empty() ? kInvalidSelectableId : selection.front()); });
        m_impl->RebuildSceneEntity(mgr->GetPrimary());
    }
}

void InspectorPanel::SetComponentEditorRegistry(ComponentEditorRegistry* registry) noexcept
{
    m_impl->registry = registry;
}

void InspectorPanel::SetInspectorBinder(InspectorBinder* binder) noexcept
{
    m_impl->binder = binder;
}

void InspectorPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace) noexcept
{
    m_impl->DetachWorkspace();
    m_impl->workspace = workspace;
    if (workspace)
    {
        m_impl->workspaceSubscription = workspace->SubscribeChanges(
            [impl = m_impl.get()] { impl->RefreshWorkspace(); });
    }
    m_impl->RefreshWorkspace();
}

void InspectorPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{
    m_impl->journal = journal;
}

void InspectorPanel::SetEditAppearanceHandler(std::function<void(const std::string&)> edit,
                                              std::function<void()> refreshCanvas)
{
    m_impl->editAppearance = std::move(edit);
    m_impl->refreshCanvas = std::move(refreshCanvas);
    if (m_impl->selectionMgr)
        if (const auto* entity = m_impl->ResolveEntity(m_impl->selectionMgr->GetPrimary()))
            m_impl->ShowObjectHeader(*entity);
}

void InspectorPanel::SetOpenScriptHandler(std::function<void(CSharpSourceDocument&)> handler)
{
    m_impl->openScript = std::move(handler);
}

void InspectorPanel::SetBehaviorDepthHandlers(
    std::function<std::string(const std::string&)> read,
    std::function<void(CSharpSourceDocument*, const std::string&, const std::string&)> choose)
{
    m_impl->readDepth = std::move(read);
    m_impl->chooseDepth = std::move(choose);
}

void InspectorPanel::SetOpenScriptLineHandler(std::function<void(CSharpSourceDocument&, std::uint32_t)> handler)
{
    m_impl->openScriptLine = std::move(handler);
}

void InspectorPanel::SetFindReferencesHandler(std::function<void(CSharpSourceDocument&, const std::string&)> handler)
{
    m_impl->findReferences = std::move(handler);
}

void InspectorPanel::SetShowRangeHandler(std::function<void(const std::string&, std::optional<float>)> handler)
{
    m_impl->showRange = std::move(handler);
}

void InspectorPanel::SetModelAnimationSource(ModelAnimationSource source)
{
    m_impl->animationSource = std::move(source);
    RefreshModelAnimations();
}

void InspectorPanel::RefreshModelAnimations()
{
    const auto* selection = m_impl->selectionMgr;
    m_impl->ShowModelAnimations(selection ? m_impl->ResolveEntity(selection->GetPrimary()) : nullptr);
}

std::optional<std::size_t> InspectorPanel::SelectedModelClip() const
{
    return m_impl->animations ? m_impl->animations->SelectedClip() : std::nullopt;
}

std::string InspectorPanel::AddBehavior(std::string_view typedName)
{
    return m_impl->AddBehavior(typedName);
}

std::string InspectorPanel::RemoveScriptFromSelected(const CSharpSourceDocument& script)
{
    return m_impl->RemoveScript(script);
}

std::string InspectorPanel::RemoveScriptEverywhere(const CSharpSourceDocument& script, int* objects)
{
    return m_impl->RemoveScriptEverywhere(script, objects);
}

std::string InspectorPanel::AddNewScript()
{
    return m_impl->AddNewScript();
}

std::string InspectorPanel::SelectedObjectId() const
{
    return m_impl->lastObjectEntity;
}

std::string InspectorPanel::ScriptForObject(const std::string& entityId, CSharpSourceDocument*& script)
{
    return m_impl->ScriptFor(entityId, script);
}

void InspectorPanel::SetObjectScriptsHandler(std::function<void(std::vector<CSharpSourceDocument*>)> handler)
{
    m_impl->objectScripts = std::move(handler);
    m_impl->lastObjectScripts.clear();
    m_impl->TellObjectScripts(m_impl->selectionMgr ? m_impl->selectionMgr->GetPrimary() : kInvalidSelectableId);
}

void InspectorPanel::SetDetail(InspectorDetail detail)
{
    if (m_impl->detail == detail) return;
    m_impl->detail = detail;
    const auto selected = m_impl->selectionMgr ? m_impl->selectionMgr->GetPrimary() : kInvalidSelectableId;
    m_impl->ClearSceneForm();
    m_impl->RebuildSceneEntity(selected);
}

InspectorDetail InspectorPanel::GetDetail() const noexcept { return m_impl->detail; }

// ─── Rebuild ──────────────────────────────────────────────────────────────────

void InspectorPanel::RefreshFromTypes(const std::vector<std::type_index>& componentTypes)
{
    m_impl->RebuildFromTypes(componentTypes);
}

void InspectorPanel::ClearEditors()
{
    m_impl->ShowPlaceholder(kNothingSelected);
}

std::size_t InspectorPanel::EditorCount() const noexcept
{
    return m_impl->editors.size();
}

} // namespace SagaEditor
