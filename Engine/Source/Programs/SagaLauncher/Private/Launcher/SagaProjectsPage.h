// SPDX-License-Identifier: MPL-2.0
/// @file SagaProjectsPage.h
/// @brief Home's Projects page, as in the editor design: recent projects
///        first, then New project with its templates, name and work mode.

#pragma once

#include "SagaEditor/Authoring/AuthoringMode.h"
#include "SagaEditor/Project/EditorProjectWorkflowController.h"

#include <QWidget>

#include <filesystem>
#include <functional>
#include <string>
#include <vector>

class QButtonGroup;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;

namespace SagaProduct
{

/// One recent project as the page lists it.
struct SagaProjectsPageRecent
{
    QString name;
    std::filesystem::path manifest;
    bool exists = true;
    QString lastOpened; ///< "Today", "Yesterday", "Dec 18".
};

class SagaProjectsPage final : public QWidget
{
public:
    SagaProjectsPage(const std::vector<SagaEditor::EditorWorkMode>& modes, QWidget* parent = nullptr);

    void SetRecents(const std::vector<SagaProjectsPageRecent>& recents);
    /// The work mode New project opens in.
    void ShowMode(const std::string& modeId);
    [[nodiscard]] std::string ChosenMode() const;
    /// Where new projects go; Documents\Saga Projects at first.
    void SetLocation(const std::filesystem::path& location);
    [[nodiscard]] SagaEditor::ProjectCreationPrompt Prompt() const;

    std::function<void(const std::filesystem::path&)> onOpen;
    std::function<void()> onOpenFile;
    /// A recent project whose file moved: asks where it is now.
    std::function<void(const std::filesystem::path&)> onLocate;
    std::function<void(const std::string&)> onModeChosen;
    std::function<void(const SagaEditor::ProjectCreationPrompt&)> onCreate;
    /// Shows a reason the project was not made, under Create project.
    void ShowCreateProblem(const QString& problem);

private:
    void Validate();

    std::vector<SagaEditor::EditorWorkMode> modes_;
    QListWidget* recents_ = nullptr;
    QLabel* recentsEmpty_ = nullptr;
    QButtonGroup* templates_ = nullptr;
    QLineEdit* name_ = nullptr;
    QComboBox* openIn_ = nullptr;
    QLabel* location_ = nullptr;
    QLabel* problem_ = nullptr;
    QPushButton* create_ = nullptr;
    std::filesystem::path folder_;
};

/// "Documents / Saga Projects / Test area": the folder of a project file,
/// from the user's home when it is inside it, with the last three parts.
[[nodiscard]] QString ProjectPlace(const std::filesystem::path& manifest, const std::filesystem::path& home);

} // namespace SagaProduct
