// SPDX-License-Identifier: MPL-2.0
/// @file SagaNewProjectDialog.h
/// @brief One window that asks for a new project's name, folder and template.

#pragma once

#include "SagaEditor/Project/EditorProjectWorkflowController.h"

#include <QDialog>

#include <filesystem>
#include <optional>

class QButtonGroup;
class QLabel;
class QLineEdit;
class QPushButton;

namespace SagaProduct
{

/// Replaces the old three-step folder / template / name prompts. The
/// project is created in <location>\<name>; the dialog only accepts a name
/// that is a valid folder name and a destination that does not exist yet.
class SagaNewProjectDialog final : public QDialog
{
public:
    SagaNewProjectDialog(SagaEditor::ProjectTemplateId initialTemplate,
                         QWidget* parent = nullptr);

    /// Where new projects go unless the user picks another folder:
    /// Documents\Saga Projects.
    [[nodiscard]] static std::filesystem::path DefaultLocation();

    /// Pick a free starting name without replacing the user's own edits.
    [[nodiscard]] static QString SuggestedName(const QString& base,
                                               const std::filesystem::path& folder);

    /// Why a project named `name` cannot be made in `location`, in a
    /// sentence; empty when it can.
    [[nodiscard]] static QString DestinationProblem(const QString& name,
                                                    const std::filesystem::path& location);

    /// Runs the dialog; nullopt when the user cancels.
    [[nodiscard]] static std::optional<SagaEditor::ProjectCreationPrompt> Ask(
        QWidget* parent,
        SagaEditor::ProjectTemplateId initialTemplate =
            SagaEditor::ProjectTemplateId::Empty);

    [[nodiscard]] SagaEditor::ProjectCreationPrompt Prompt() const;

private:
    void Validate();

    QLineEdit* name_ = nullptr;
    QLineEdit* location_ = nullptr;
    QButtonGroup* templates_ = nullptr;
    QLabel* destination_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* create_ = nullptr;
};

} // namespace SagaProduct
