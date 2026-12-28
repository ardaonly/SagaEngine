// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Standalone/GameExportSettings.h"
#include "SagaEditor/UI/IUIMainWindow.h"

#include <QDialog>

class QCheckBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QTreeWidgetItem;

namespace SagaEditor
{
class GameExportDialog final : public QDialog
{
public:
    GameExportDialog(GameExportSettings settings, IUIMainWindow::ExportCallback start,
                     std::function<void()> cancel, QWidget* parent);
    void UpdateProgress(const StandaloneBuildProgress& progress);
    void Finish(const std::string& problem);
    void reject() override;

private:
    void Refresh();
    void RefreshIcon();
    void Submit();
    GameExportSettings settings_;
    IUIMainWindow::ExportCallback start_;
    std::function<void()> cancel_;
    QWidget* fields_;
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
