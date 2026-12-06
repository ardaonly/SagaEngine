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
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"

#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QGroupBox>
#include <QLabel>
#include <QLineEdit>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <array>
#include <utility>

namespace SagaEditor
{

// ─── Qt Widget Implementation ─────────────────────────────────────────────────

struct InspectorPanel::Impl
{
    QWidget*     widget       = nullptr; ///< Outer panel widget (owned by Qt).
    QScrollArea* scrollArea   = nullptr; ///< Scrollable host for the editor list.
    QWidget*     editorHost   = nullptr; ///< Vertical stack of editor frames.
    QVBoxLayout* editorLayout = nullptr; ///< Layout that holds editor frames.
    QLabel*      placeholder  = nullptr; ///< "Nothing selected." fallback.
    QGroupBox* sceneGroup = nullptr;
    QFormLayout* sceneForm = nullptr;

    ComponentEditorRegistry* registry        = nullptr; ///< Non-owning.
    InspectorBinder*         binder          = nullptr; ///< Non-owning.
    SelectionManager*        selectionMgr    = nullptr; ///< Non-owning.
    EditorDocumentWorkspace* workspace = nullptr;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    UndoRedoStack* journal = nullptr;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    std::string selectedEntityId;
    QLineEdit* nameEditor = nullptr;
    /// Position, rotation (Euler degrees) and scale, each X, Y, Z.
    std::array<std::array<QDoubleSpinBox*, 3>, 3> transformEditors{};
    std::string componentSignature;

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
        layout->addWidget(scrollArea);

        editorHost = new QWidget();
        editorLayout = new QVBoxLayout(editorHost);
        editorLayout->setContentsMargins(0, 0, 0, 0);
        editorLayout->setSpacing(2);
        editorLayout->setAlignment(Qt::AlignTop);

        sceneGroup = new QGroupBox("Scene Entity", editorHost);
        sceneForm = new QFormLayout(sceneGroup);
        sceneGroup->setVisible(false);
        editorLayout->addWidget(sceneGroup);

        placeholder = new QLabel("Nothing selected.", editorHost);
        placeholder->setAlignment(Qt::AlignCenter);
        editorLayout->addWidget(placeholder);

        scrollArea->setWidget(editorHost);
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

    static std::string ComponentSignature(const SceneEntityReadModel& entity)
    {
        std::string signature = entity.transform ? "T|" : "-|";
        for (const auto& component : entity.components)
            if (component.type != "Transform")
                signature += component.type + "|" + component.canonicalProperties + "|";
        return signature;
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
            editor->setObjectName(QStringLiteral("SagaInspector%1%2")
                .arg(QLatin1String(rowNames[row]), QLatin1String(axes[axis])));
            editor->setPrefix(QStringLiteral("%1  ").arg(QLatin1String(axes[axis])));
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
        return true;
    }

    void RebuildSceneEntity(SelectableId selected)
    {
        if (UpdateSceneEntityInPlace(selected)) return;
        ClearSceneForm();
        const auto* entity = ResolveEntity(selected);
        if (!entity) return;
        selectedEntityId = entity->entityId;
        componentSignature = ComponentSignature(*entity);
        sceneGroup->setVisible(true);
        auto* identity = new QLabel(QString::fromStdString(entity->entityId), sceneGroup);
        identity->setObjectName(QStringLiteral("SagaInspectorEntityId"));
        identity->setTextInteractionFlags(Qt::TextSelectableByMouse);
        sceneForm->addRow("Entity ID", identity);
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
        {
            if (component.type == "Transform") continue;
            sceneForm->addRow(QString::fromStdString(component.type),
                              new QLabel(QString::fromStdString(component.canonicalProperties), sceneGroup));
        }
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
                QTimer::singleShot(0, widget, [this]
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
            placeholder->setText("Nothing selected.");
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

// ─── Rebuild ──────────────────────────────────────────────────────────────────

void InspectorPanel::RefreshFromTypes(const std::vector<std::type_index>& componentTypes)
{
    m_impl->RebuildFromTypes(componentTypes);
}

void InspectorPanel::ClearEditors()
{
    m_impl->ShowPlaceholder("Nothing selected.");
}

std::size_t InspectorPanel::EditorCount() const noexcept
{
    return m_impl->editors.size();
}

} // namespace SagaEditor
