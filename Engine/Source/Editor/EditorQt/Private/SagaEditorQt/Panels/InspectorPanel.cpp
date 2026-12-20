// SPDX-License-Identifier: MPL-2.0
/// @file InspectorPanel.cpp
/// @brief Qt backend implementation. The public header lives outside
///        UI/Qt/ (Panels/InspectorPanel.h);
///        Qt headers are permitted only inside this folder. If you
///        need to use Qt for something new, add a sibling here.

#include "SagaEditor/Panels/InspectorPanel.h"

#include "SagaEditor/InspectorEditing/ComponentEditorRegistry.h"
#include "SagaEditor/InspectorEditing/InspectorBinder.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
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
#include <QWidget>

#include <algorithm>
#include <array>
#include <optional>
#include <utility>

namespace SagaEditor
{
namespace
{
const QString kNothingSelected =
    QStringLiteral("Select an object in the scene or the Hierarchy, or add one with + Add.");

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
bool IsPlainWord(const QString& text)
{
    if (text.isEmpty() || !text[0].isLetter()) return false;
    return std::all_of(text.begin(), text.end(),
        [](QChar character) { return character.isLetterOrNumber() || character == QLatin1Char(' '); });
}

/// Quick and Balanced show a value that only the engine reads in words: a
/// shape or material by its name, a reference by its name, permissions as
/// what they allow, and a group of settings by its size. Quick names only
/// the script, shows plain words, such as the input that runs an action,
/// and leaves out what it has no words for. Empty text means there is nothing to show, such as
/// empty settings. Without a reading the value keeps its usual editor in
/// Balanced, and Quick leaves it out.
std::optional<QString> ReadableValue(const std::string& key, const QJsonValue& value,
                                     InspectorDetail detail)
{
    const bool quick = detail == InspectorDetail::Essential;
    const auto text = value.toString();
    if (value.isString() && text.contains(QStringLiteral("://")))
        // Quick names the script once; the other addresses repeat it.
        return quick && key != "behaviorModuleId" ? QString() : ReadableReference(text);
    if (value.isString() && key.size() > 7 && key.ends_with("AssetId") && text.count(QLatin1Char('.')) >= 2)
        return ReadableAsset(text);
    if (quick && value.isString() && IsPlainWord(text)) return text;
    if (key == "requiredCapabilities" && value.isArray())
        return quick ? QString() : ReadableCapabilities(value.toArray());
    if (value.isObject())
    {
        const auto count = value.toObject().size();
        if (quick || count == 0) return QString();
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

    ComponentEditorRegistry* registry        = nullptr; ///< Non-owning.
    InspectorBinder*         binder          = nullptr; ///< Non-owning.
    SelectionManager*        selectionMgr    = nullptr; ///< Non-owning.
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    UndoRedoStack* journal = nullptr;
    std::function<void(CSharpSourceDocument&)> openScript;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    std::string selectedEntityId;
    QLineEdit* nameEditor = nullptr;
    /// Position, rotation (Euler degrees) and scale, each X, Y, Z.
    std::array<std::array<QDoubleSpinBox*, 3>, 3> transformEditors{};
    std::string componentSignature;
    InspectorDetail detail = InspectorDetail::Complete;

    /// An editor for one property of one component.
    struct ComponentField
    {
        std::string type;
        std::string attachment; ///< Which behavior, when the object has several.
        std::string key;
        std::vector<QDoubleSpinBox*> numbers; ///< One for a number, several for a vector.
        QCheckBox* toggle = nullptr;
        QLineEdit* text = nullptr;
        QLabel* readable = nullptr; ///< A value shown in words, in Balanced.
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
        scrollArea->setWidgetResizable(true);
        // Rows wrap or shrink to the panel; sideways scrolling would hide
        // the buttons at the right end of a row, such as a behavior's Edit.
        scrollArea->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        layout->addWidget(scrollArea);

        editorHost = new QWidget();
        editorLayout = new QVBoxLayout(editorHost);
        editorLayout->setContentsMargins(0, 0, 0, 0);
        editorLayout->setSpacing(2);
        editorLayout->setAlignment(Qt::AlignTop);

        sceneGroup = new QGroupBox("Scene Entity", editorHost);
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

    void ClearSceneForm()
    {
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
    }

    const SceneEntityReadModel* ResolveEntity(SelectableId selected) const
    {
        if (!workspace || !workspace->ActiveScene()) return nullptr;
        const auto& scene = *workspace->ActiveScene();
        for (const auto& entity : scene.Entities())
            if (SceneSelectionId(scene.SceneId(), entity.entityId) == selected) return &entity;
        return nullptr;
    }

    /// Which components and properties the entity has, without their values:
    /// while it is unchanged, the editors stay and only their values update.
    static std::string ComponentSignature(const SceneEntityReadModel& entity)
    {
        std::string signature = entity.transform ? "T|" : "-|";
        for (const auto& component : entity.components)
        {
            if (component.type == "Transform") continue;
            signature += component.type + "{";
            const auto object = ParseComponent(component);
            for (auto it = object.begin(); it != object.end(); ++it)
                signature += it.key().toStdString() + ":" + std::to_string(static_cast<int>(it.value().type())) + ",";
            signature += "}";
        }
        return signature;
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
                if (const auto words = ReadableValue(field.key, value, detail))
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
        title->setStyleSheet(QStringLiteral("font-weight: 600;"));
        // A long name gives way to the buttons beside it instead of pushing
        // them out of the panel; the whole name stays in the tooltip.
        title->setToolTip(QStringLiteral("%1 (%2)").arg(title->text(), QString::fromStdString(type)));
        title->setMinimumWidth(0);
        title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        headerLayout->addWidget(title, 1);
        if (type == "BehaviorAttachment" && openScript)
        {
            // A behavior opens in the Code Box under the scene, as blocks in
            // Quick and as C# in Full Control.
            const auto moduleId = ParseComponent(component).value(QStringLiteral("behaviorModuleId"))
                                      .toString().toStdString();
            auto* edit = new QToolButton(header);
            edit->setObjectName(QStringLiteral("SagaInspectorEditBehavior"));
            edit->setText(QStringLiteral("Edit"));
            edit->setToolTip(QStringLiteral("Open this behavior in the Code Box"));
            edit->setAutoRaise(true);
            edit->setEnabled(FindBehaviorScript(moduleId) != nullptr);
            headerLayout->addWidget(edit);
            QObject::connect(edit, &QToolButton::clicked, [this, moduleId]
            {
                if (auto* script = FindBehaviorScript(moduleId); script && openScript)
                    openScript(*script);
            });
        }
        if (journal)
        {
            auto* remove = new QToolButton(header);
            remove->setObjectName(QString::fromStdString("SagaInspectorRemove" + type));
            remove->setText(QStringLiteral("Remove"));
            remove->setAutoRaise(true);
            headerLayout->addWidget(remove);
            QObject::connect(remove, &QToolButton::clicked, [this, type, attachment]
            {
                if (!workspace || !workspace->ActiveScene() || !journal) return;
                SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
                (void)transaction.RemoveComponent(selectedEntityId, type, attachment);
            });
        }
        sceneForm->addRow(header);

        const auto object = ParseComponent(component);
        for (auto it = object.begin(); it != object.end(); ++it)
        {
            const auto key = it.key().toStdString();
            if (key == "type") continue;
            const auto value = it.value();
            const auto name = QString::fromStdString("SagaInspector" + type + "." + key);
            ComponentField field{type, attachment, key};
            QWidget* editor = nullptr;
            if (value.isBool())
            {
                field.toggle = new QCheckBox(sceneGroup);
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
            else if (const auto words = detail == InspectorDetail::Complete ?
                         std::nullopt : ReadableValue(key, value, detail))
            {
                if (words->isEmpty()) continue;
                // Read-only here: the id itself is edited in Full Control.
                field.readable = new QLabel(*words, sceneGroup);
                field.readable->setObjectName(name);
                field.readable->setWordWrap(true);
                field.readable->setToolTip(RawValueText(value));
                editor = field.readable;
            }
            else if (detail == InspectorDetail::Essential)
                continue; // Other names, ids and nested settings are technical.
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
    }

    void AddComponentMenu(const SceneEntityReadModel& entity)
    {
        if (!journal) return;
        auto* add = new QToolButton(sceneGroup);
        add->setObjectName(QStringLiteral("SagaInspectorAddComponent"));
        add->setText(detail == InspectorDetail::Complete ? QStringLiteral("Add Component")
                                                         : QStringLiteral("Add to Object"));
        add->setPopupMode(QToolButton::InstantPopup);
        auto* menu = new QMenu(add);
        for (const auto& preset : BuiltinComponentPresets())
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
    std::string AddBehavior(std::string_view typed)
    {
        if (!workspace || !workspace->ActiveScene() || !journal || selectedEntityId.empty())
            return "Select an object in an open scene first.";
        // Making the script changes the project, and the panels refresh
        // while it happens: hold on to the object the user picked.
        const std::string entityId = selectedEntityId;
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
        if (openScript) openScript(*script);
        return {};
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

    void AddTransformRow(const QString& label, std::size_t row)
    {
        static const char* axes[] = {"X", "Y", "Z"};
        static const char* rowNames[] = {"Position", "Rotation", "Scale"};
        auto* host = new QWidget(sceneGroup);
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
        sceneForm->addRow(label, host);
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
        if (entity->transform) ShowTransformValues(*entity->transform);
        ShowComponentValues();
        return true;
    }

    void RebuildSceneEntity(SelectableId selected)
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
        // Quick and Balanced speak of objects; the id is for Full Control.
        sceneGroup->setTitle(detail == InspectorDetail::Complete ? QStringLiteral("Scene Entity")
                                                                 : QStringLiteral("Object"));
        if (detail == InspectorDetail::Complete)
        {
            auto* identity = new QLabel(QString::fromStdString(entity->entityId), sceneGroup);
            identity->setObjectName(QStringLiteral("SagaInspectorEntityId"));
            identity->setTextInteractionFlags(Qt::TextSelectableByMouse);
            sceneForm->addRow("Entity ID", identity);
        }
        nameEditor = new QLineEdit(QString::fromStdString(entity->name), sceneGroup);
        nameEditor->setObjectName(QStringLiteral("SagaInspectorName"));
        sceneForm->addRow("Name", nameEditor);
        QObject::connect(nameEditor, &QLineEdit::editingFinished, [this]
        {
            if (!workspace || !workspace->ActiveScene() || !journal || !nameEditor) return;
            const auto* current = workspace->ActiveScene()->FindEntity(selectedEntityId);
            const auto name = nameEditor->text().toStdString();
            if (!current || current->name == name) return;
            SceneDocumentTransaction transaction(*workspace->ActiveScene(), *journal);
            (void)transaction.RenameEntity(selectedEntityId, name);
        });
        if (entity->transform)
        {
            AddTransformRow("Position", PositionRow);
            AddTransformRow("Rotation", RotationRow);
            AddTransformRow("Scale", ScaleRow);
            ShowTransformValues(*entity->transform);
        }
        for (const auto& component : entity->components)
            if (component.type != "Transform") AddComponentFields(component);
        ShowComponentValues();
        AddComponentMenu(*entity);
    }

    void DetachSelection()
    {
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
std::string InspectorPanel::GetTitle()        const { return "Inspector"; }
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

void InspectorPanel::SetOpenScriptHandler(std::function<void(CSharpSourceDocument&)> handler)
{
    m_impl->openScript = std::move(handler);
}

std::string InspectorPanel::AddBehavior(std::string_view typedName)
{
    return m_impl->AddBehavior(typedName);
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

InspectorDetail InspectorDetailForWorkMode(std::string_view workModeId) noexcept
{
    if (workModeId == "quick-production") return InspectorDetail::Essential;
    if (workModeId == "balanced") return InspectorDetail::Standard;
    return InspectorDetail::Complete;
}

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
