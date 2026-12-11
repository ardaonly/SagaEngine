// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <QMainWindow>
#include <filesystem>
#include <memory>
#include <string>

namespace SagaEditor
{
class EditorWorkModeService;
class EditorWorkspaceSession;
class QtSettingsStore;
class ThemeRegistry;
}
class QButtonGroup;
class QCloseEvent;
class QLabel;
class QListWidget;
class QStackedWidget;

namespace SagaProduct
{
enum class SagaMainWindowState
{
    Home, OpeningProject, Editor, ReturningHome, FatalStartupError
};

class SagaMainWindow final : public QMainWindow
{
public:
    SagaMainWindow(std::filesystem::path productExecutable,
                   std::filesystem::path initialProject = {},
                   std::string initialAuthoringMode = {},
                   QWidget* parent = nullptr);
    ~SagaMainWindow() override;

    [[nodiscard]] SagaMainWindowState State() const noexcept;
    [[nodiscard]] bool OpenProject(const std::filesystem::path& project);
    [[nodiscard]] SagaEditor::ProjectToolResult CreateProject(
        const std::filesystem::path& destination,
        const std::string& displayName,
        SagaEditor::ProjectTemplateId templateId =
            SagaEditor::ProjectTemplateId::StarterArena);
    void ReturnHome();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void BuildHome();
    QWidget* BuildProjectsPage(QWidget* parent);
    QWidget* BuildLearnPage(QWidget* parent);
    QWidget* BuildSettingsPage(QWidget* parent);
    void StartNewProject(SagaEditor::ProjectTemplateId templateId);
    void ShowAuthoringMode(const std::string& modeId);
    QWidget* BuildMyLayoutsCard(QWidget* parent);
    void ApplyPersonalPresentation();
    void RebuildHome();
    void RefreshMyLayouts();
    void ApplyTheme(const std::string& name);
    void RefreshRecents();
    void RefreshEditorProjectPresentation();
    void RefreshWindowTitle();

    std::filesystem::path executable_;
    std::filesystem::path initialProject_;
    std::string authoringMode_;
    SagaMainWindowState state_ = SagaMainWindowState::Home;
    bool editorDirty_ = false;
    QStackedWidget* stack_ = nullptr;
    QWidget* home_ = nullptr;
    QListWidget* recents_ = nullptr;
    QLabel* recentsEmpty_ = nullptr;
    QButtonGroup* modes_ = nullptr;
    QLabel* modeDescription_ = nullptr;
    QButtonGroup* myLayouts_ = nullptr;
    QWidget* myLayoutsCard_ = nullptr;
    QButtonGroup* themes_ = nullptr;
    std::unique_ptr<SagaEditor::ThemeRegistry> themeRegistry_;
    std::unique_ptr<SagaEditor::QtSettingsStore> settings_;
    std::unique_ptr<SagaEditor::EditorWorkModeService> authoringModes_;
    std::unique_ptr<SagaEditor::EditorWorkspaceSession> editor_;
};
} // namespace SagaProduct
