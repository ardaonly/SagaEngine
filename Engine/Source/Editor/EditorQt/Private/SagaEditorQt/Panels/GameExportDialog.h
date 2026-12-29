// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEditor/UI/IUIMainWindow.h"

#include <QDialog>

#include <cstdint>
#include <future>

class QCheckBox;
class QLabel;
class QListWidget;
class QTimer;
class QTabWidget;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidgetItem;

namespace SagaEditor
{
class GameExportResultPanel;

class GameExportDialog final : public QDialog
{
public:
    GameExportDialog(GameExportSettings settings, IUIMainWindow::ExportCallback start,
                     std::function<void()> cancel, QWidget* parent,
                     IUIMainWindow::ExportInspector inspect = {});
    void UpdateProgress(const StandaloneBuildProgress& progress);
    void Finish(const std::string& problem);
    void Complete(const ExportedGame& game);
    void reject() override;

private:
    void Refresh();
    void RefreshIcon();
    void SetSubmitEnabled(bool enabled);
    void Submit(bool runAfter);
    void BackToSettings();
    QWidget* formPage_ = nullptr;
    GameExportResultPanel* result_ = nullptr;
    QPushButton* run_ = nullptr;
    bool runAfter_ = false;
    void StartExport();
    void QueueChecks(int delayMs);
    void AdvanceChecks();
    void ShowChecks(const GameExportReport& report);
    IUIMainWindow::ExportInspector inspect_;
    std::future<GameExportReport> checkResult_;
    QTimer* checkTimer_ = nullptr;
    QListWidget* checks_ = nullptr;
    QPushButton* recheck_ = nullptr;
    std::uint64_t revision_ = 0;
    std::uint64_t activeRevision_ = 0;
    bool submitting_ = false;
    GameExportSettings settings_;
    IUIMainWindow::ExportCallback start_;
    std::function<void()> cancel_;
    QTabWidget* fields_;
    int checksTab_ = -1;
    QLineEdit* name_;
    QLineEdit* launcher_;
    QLineEdit* location_;
    QLineEdit* title_;
    QLineEdit* company_;
    QLineEdit* version_;
    QLabel* appIcon_;
    QLabel* appTitle_;
    QLabel* appDetails_;
    QLabel* profileHint_;
    QLabel* distributionHint_;
    QTreeWidgetItem* join_;
    QTreeWidgetItem* server_;
    QTreeWidgetItem* startServer_;
    QPushButton* removeIcon_ = nullptr;
    bool iconValid_ = true;
    QCheckBox* zip_;
    QCheckBox* pack_;
    QTreeWidgetItem* packItem_;
    QTreeWidgetItem* folder_;
    QTreeWidgetItem* play_;
    QTreeWidgetItem* runtimeFolder_;
    QTreeWidgetItem* diagnosticsFolder_;
    QTreeWidgetItem* archive_;
    QLabel* status_;
    QProgressBar* progress_;
    QPushButton* submit_;
    QPushButton* cancelButton_;
    bool running_ = false;
};
} // namespace SagaEditor
