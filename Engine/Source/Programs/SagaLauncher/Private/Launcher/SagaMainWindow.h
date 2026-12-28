// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <QMainWindow>
#include <filesystem>
#include <memory>
#include <string>

namespace SagaEditor
{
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
class SagaProjectsPage;
class SagaLearnGuide;

enum class SagaMainWindowState
{
    Home, OpeningProject, Editor, ReturningHome, FatalStartupError
};

class SagaMainWindow final : public QMainWindow
{
public:
    SagaMainWindow(std::filesystem::path productExecutable,
                   std::filesystem::path initialProject = {},
                   QWidget* parent = nullptr);
    ~SagaMainWindow() override;

    [[nodiscard]] bool StartInteractiveSession();
    [[nodiscard]] SagaMainWindowState State() const noexcept;
    [[nodiscard]] bool OpenProject(const std::filesystem::path& project);
    [[nodiscard]] SagaEditor::ProjectToolResult CreateProject(
        const std::filesystem::path& destination,
        const std::string& displayName,
        SagaEditor::ProjectTemplateId templateId =
            SagaEditor::ProjectTemplateId::Empty);
    void ReturnHome();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void BuildHome();
    QWidget* BuildProjectsPage(QWidget* parent);
    QWidget* BuildLearnPage(QWidget* parent);
    QWidget* BuildSettingsPage(QWidget* parent);
    void StartNewProject(SagaEditor::ProjectTemplateId templateId);
    void ApplyPersonalPresentation();
    void RebuildHome();
    void ApplyTheme(const std::string& name);
    void RefreshRecents();
    void RefreshEditorProjectPresentation();
    void RefreshWindowTitle();

    std::filesystem::path executable_;
    std::filesystem::path initialProject_;
    SagaMainWindowState state_ = SagaMainWindowState::Home;
    bool editorDirty_ = false;
    QStackedWidget* stack_ = nullptr;
    QWidget* home_ = nullptr;
    SagaProjectsPage* projects_ = nullptr;
    QLabel* editorPreview_ = nullptr;
    SagaLearnGuide* guide_ = nullptr;
    QButtonGroup* themes_ = nullptr;
    std::unique_ptr<SagaEditor::ThemeRegistry> themeRegistry_;
    std::unique_ptr<SagaEditor::QtSettingsStore> settings_;
    std::unique_ptr<SagaEditor::EditorWorkspaceSession> editor_;
};
} // namespace SagaProduct
