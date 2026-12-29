// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Standalone/ExportedGame.h"

#include <QWidget>

#include <functional>
#include <future>
#include <memory>

class QCheckBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace SagaEditor
{
class GameExportResultPanel final : public QWidget
{
public:
    GameExportResultPanel(ExportedGame game, std::function<void()> back,
                          std::function<void()> closeDialog, QWidget* parent);
    ~GameExportResultPanel() override;
    void RunOrPrompt();
    bool StopBeforeClosing();

private:
    void Start();
    void Stop();
    void Poll();
    void Busy(bool running);
    void Open(const std::filesystem::path& folder);
    void CopyDetails() const;

    ExportedGame game_;
    std::function<void()> close_;
    std::shared_ptr<ExportRunControl> control_;
    std::future<ExportRunResult> pending_;
    ExportRunResult last_;
    bool closing_ = false;
    bool ready_ = false;
    QTimer* timer_ = nullptr;
    QLineEdit* address_ = nullptr;
    QLineEdit* player_ = nullptr;
    QCheckBox* console_ = nullptr;
    QCheckBox* server_ = nullptr;
    QLabel* status_ = nullptr;
    QPushButton* run_ = nullptr;
    QPushButton* stop_ = nullptr;
    QPushButton* reports_ = nullptr;
    QPushButton* back_ = nullptr;
};
} // namespace SagaEditor
