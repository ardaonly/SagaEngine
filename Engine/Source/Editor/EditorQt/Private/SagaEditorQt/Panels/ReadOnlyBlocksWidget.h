// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/VisualBlocks/ReadOnlyScriptProjection.h"

#include <QWidget>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QFormLayout;
class QLabel;
class QPushButton;
class QTreeWidget;
template <typename T> class QFutureWatcher;

namespace SagaEditor
{
class ControlledBlockEditController;
struct ControlledBlockEditPlan;
class CSharpSourceDocument;
class ReadOnlyBlocksWidget final : public QWidget
{
public:
    explicit ReadOnlyBlocksWidget(QWidget* parent = nullptr);
    ~ReadOnlyBlocksWidget() override;
    void Present(std::shared_ptr<const VisualBlocks::ReadOnlyScriptProjection> projection);
    void PresentSnapshot(const ScriptProjectionSnapshot& snapshot);
    void SetStatus(const QString& status);
    void SetSourceActivated(std::function<void(const VisualBlocks::ProjectionSourceSpan&)> callback);
    void SetControlledEditing(ControlledBlockEditController* controller,
        CSharpSourceDocument* document);

private:
    void AddCard(const VisualBlocks::ProjectionCard& card, void* parentItem);
    void PreviewControlledField(const std::string& fieldId, const std::string& value);
    void RefreshControlledState();
    void RebuildControlledFields();
    [[nodiscard]] std::vector<VisualBlocks::EditableProjectionField> DocumentFields() const;

    /// One editor row per controlled constant of the open document. Rows are
    /// kept while the field set is unchanged so edits never steal focus.
    struct FieldRow
    {
        std::string fieldId;
        std::string valueType;
        QWidget* editor = nullptr;
        QPushButton* preview = nullptr;
    };

    QLabel* status_ = nullptr;
    QWidget* fields_ = nullptr;
    QFormLayout* fieldForm_ = nullptr;
    QLabel* noFields_ = nullptr;
    std::vector<FieldRow> rows_;
    QTreeWidget* tree_ = nullptr;
    std::shared_ptr<const VisualBlocks::ReadOnlyScriptProjection> projection_;
    std::vector<VisualBlocks::ProjectionSourceSpan> spans_;
    std::function<void(const VisualBlocks::ProjectionSourceSpan&)> sourceActivated_;
    ControlledBlockEditController* controlledController_ = nullptr;
    CSharpSourceDocument* controlledDocument_ = nullptr;
    /// Identity only; never dereferenced. Owner of the current field rows.
    const CSharpSourceDocument* rowsDocument_ = nullptr;
    QFutureWatcher<ControlledBlockEditPlan>* planWatcher_ = nullptr;
};
}
