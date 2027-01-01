// SPDX-License-Identifier: MPL-2.0
/// @file QtUIMainWindow.cpp
/// @brief Qt implementation of IUIMainWindow.

#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/QtUIMainWindowImpl.h"
#include "Panels/GameExportDialog.h"
#include "SagaEditor/Shell/ShellLayout.h"
#include "SagaEditorQt/EditorIcons.h"
#include "SagaEditorQt/EditorStyle.h"

#include <QDesktopServices>
#include <QMainWindow>
#include <QButtonGroup>
#include <QFrame>
#include <QMessageBox>
#include <QPointer>
#include <QUrl>
#include <QDockWidget>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QVBoxLayout>
#include <QInputDialog>
#include <QLineEdit>
#include <QLabel>
#include <QToolButton>
#include <QTabBar>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QStatusBar>
#include <QStatusTipEvent>
#include <QToolBar>
#include <QTimer>
#include <QKeySequence>
#include <QVariant>
#include <QPainter>
#include <QPalette>
#include <QStyle>
#include <QPixmap>
#include <QPolygonF>
#include <QCoreApplication>
#include <QEvent>
#include <QStackedWidget>
#include <QWidget>
#include <QString>
#include <QCloseEvent>
#include <QScreen>
#include <QObject>
#include <algorithm>
#include <functional>
#include <optional>
#include <utility>
#include <unordered_map>
#include <string>
namespace SagaEditor
{
using namespace QtUIMainWindowDetail;

namespace
{

constexpr int kToastMilliseconds = 4000;

} // namespace

// ─── Construction ─────────────────────────────────────────────────────────────

QtUIMainWindow::QtUIMainWindow(const std::string& title, int width, int height)
    : m_impl(std::make_unique<Impl>(title, width, height))
{}

QtUIMainWindow::QtUIMainWindow(QMainWindow& window, QStackedWidget& centralStack)
    : m_impl(std::make_unique<Impl>(window, centralStack))
{}

QtUIMainWindow::~QtUIMainWindow() = default;

// ─── Visibility & Sizing ──────────────────────────────────────────────────────

void QtUIMainWindow::Show()          { m_impl->window->show(); }
void QtUIMainWindow::ShowMaximized() { m_impl->window->showMaximized(); }
void QtUIMainWindow::Hide()          { m_impl->window->hide(); }
void QtUIMainWindow::Close()         { m_impl->window->close(); }

void QtUIMainWindow::SetTitle(const std::string& title)
{
    m_impl->window->setWindowTitle(QString::fromStdString(title));
}

void QtUIMainWindow::SetSize(int width, int height)
{
    m_impl->window->resize(width, height);
}

int QtUIMainWindow::GetWidth()  const noexcept { return m_impl->window->width(); }
int QtUIMainWindow::GetHeight() const noexcept { return m_impl->window->height(); }

void QtUIMainWindow::SetStatusMessage(const std::string& message)
{
    m_impl->EnsureStatusRow();
    m_impl->statusText = QString::fromStdString(message);
    m_impl->ShowStatusText(m_impl->statusText);
}

void QtUIMainWindow::SetStatusState(UIStatusState state, const std::string& label)
{
    m_impl->EnsureStatusRow();
    m_impl->ShowStatusState(state, label);
}

void QtUIMainWindow::SetStatusContext(const std::string& context)
{
    m_impl->EnsureStatusRow();
    const QString text = QString::fromStdString(context);
    if (m_impl->statusContext->text() == text && m_impl->statusContext->isVisible() == !text.isEmpty())
        return;
    m_impl->statusContext->setText(text);
    m_impl->statusContext->setVisible(!text.isEmpty());
    m_impl->statusContextDivider->setVisible(!text.isEmpty());
}

void QtUIMainWindow::SetStatusHint(const std::string& hint)
{
    m_impl->EnsureStatusRow();
    const QString text = QString::fromStdString(hint);
    if (m_impl->statusHint->text() != text)
        m_impl->statusHint->setText(text);
}

void QtUIMainWindow::SetStatusControls(const std::vector<std::string>& keys, const std::string& words)
{
    m_impl->EnsureStatusRow();
    auto& impl = *m_impl;
    if (impl.shownControlKeys == keys && impl.shownControlWords == words)
        return;
    impl.shownControlKeys = keys;
    impl.shownControlWords = words;
    auto* layout = impl.statusControls->layout();
    while (QLayoutItem* item = layout->takeAt(0))
    {
        delete item->widget();
        delete item;
    }
    for (const std::string& key : keys)
    {
        auto* cap = new QLabel(QString::fromStdString(key), impl.statusControls);
        cap->setObjectName(QStringLiteral("SagaStatusKey"));
        SetStyleRole(cap, "keycap");
        cap->setAlignment(Qt::AlignCenter);
        layout->addWidget(cap);
    }
    if (!words.empty())
    {
        auto* text = new QLabel(QString::fromStdString(words), impl.statusControls);
        text->setObjectName(QStringLiteral("SagaStatusControlsWords"));
        SetStyleRole(text, "statusMessage");
        static_cast<QHBoxLayout*>(layout)->addSpacing(4);
        layout->addWidget(text);
    }
    impl.statusControls->setVisible(!keys.empty());
}

void QtUIMainWindow::SetPlayUnavailableReason(const std::string& reason)
{
    const QString text = QString::fromStdString(reason);
    if (m_impl->playUnavailable == text) return;
    m_impl->playUnavailable = text;
    m_impl->ShowPlayState();
}

void QtUIMainWindow::SetPlayActive(bool active)
{
    if (m_impl->playActive == active) return;
    m_impl->playActive = active;
    m_impl->ShowPlayState();
}

void QtUIMainWindow::ShowGameExport(const GameExportSettings& settings, ExportCallback start,
                                    std::function<void()> cancel, ExportInspector inspect)
{
    if (auto* dialog = m_impl->exportDialog.data(); dialog && dialog->isVisible())
    {
        dialog->raise();
        dialog->activateWindow();
        return;
    }
    auto* dialog = new GameExportDialog(settings, std::move(start), std::move(cancel),
                                        m_impl->window, std::move(inspect));
    m_impl->exportDialog = dialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
}

void QtUIMainWindow::UpdateGameExport(const StandaloneBuildProgress& progress)
{
    if (m_impl->exportDialog) m_impl->exportDialog->UpdateProgress(progress);
}

void QtUIMainWindow::EndGameExport(const std::string& problem)
{
    if (m_impl->exportDialog) m_impl->exportDialog->Finish(problem);
}

void QtUIMainWindow::CompleteGameExport(const ExportedGame& game)
{
    if (m_impl->exportDialog) m_impl->exportDialog->Complete(game);
}

bool QtUIMainWindow::RevealFolder(const std::filesystem::path& folder)
{
    // Headless runs (tests, CI) never open a file browser.
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return false;
    return QDesktopServices::openUrl(QUrl::fromLocalFile(
        QString::fromStdWString(folder.wstring())));
}

bool QtUIMainWindow::AskYesNo(const std::string& title, const std::string& question)
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return false;
    return QMessageBox::question(m_impl->window, QString::fromStdString(title),
               QString::fromStdString(question), QMessageBox::Yes | QMessageBox::No,
               QMessageBox::Yes) == QMessageBox::Yes;
}

std::optional<std::string> QtUIMainWindow::AskText(const std::string& title,
    const std::string& question, const std::string& suggestion)
{
    if (QGuiApplication::platformName() == QStringLiteral("offscreen")) return std::nullopt;
    bool accepted = false;
    const auto text = QInputDialog::getText(m_impl->window, QString::fromStdString(title),
        QString::fromStdString(question), QLineEdit::Normal,
        QString::fromStdString(suggestion), &accepted).trimmed();
    if (!accepted || text.isEmpty()) return std::nullopt;
    return text.toStdString();
}

void QtUIMainWindow::SetCommandEnabled(const std::string& commandId, bool enabled)
{
    const auto it = m_impl->commandActions.find(commandId);
    if (it == m_impl->commandActions.end())
        return;
    for (QAction* action : it->second)
        action->setEnabled(enabled);
    if (commandId == "saga.command.file.save" && m_impl->saveDirty != enabled)
    {
        m_impl->saveDirty = enabled;
        m_impl->ShowSaveState();
    }
}

void QtUIMainWindow::SetCommandChecked(const std::string& commandId, bool checked)
{
    const auto it = m_impl->commandActions.find(commandId);
    if (it == m_impl->commandActions.end())
        return;
    for (QAction* action : it->second)
    {
        action->setCheckable(true);
        action->setChecked(checked);
    }
}

void QtUIMainWindow::ShowToast(const std::string& message)
{
    if (message.empty())
        return;
    if (!m_impl->toast)
    {
        auto* toast = new QFrame(m_impl->window);
        toast->setObjectName(QStringLiteral("SagaToast"));
        toast->setAttribute(Qt::WA_StyledBackground, true);
        SetStyleRole(toast, "toast");
        auto* row = new QHBoxLayout(toast);
        row->setContentsMargins(16, 10, 16, 10);
        m_impl->toastText = new QLabel(toast);
        m_impl->toastText->setObjectName(QStringLiteral("SagaToastText"));
        m_impl->toastText->setWordWrap(true);
        m_impl->toastText->setMaximumWidth(560);
        row->addWidget(m_impl->toastText);
        m_impl->toastTimer = new QTimer(toast);
        m_impl->toastTimer->setSingleShot(true);
        QObject::connect(m_impl->toastTimer, &QTimer::timeout, toast, &QWidget::hide);
        m_impl->toast = toast;
    }
    m_impl->toastText->setText(QString::fromStdString(message));
    m_impl->PlaceToast();
    m_impl->toast->show();
    m_impl->toast->raise();
    m_impl->toastTimer->start(kToastMilliseconds);
}

// ─── Events ───────────────────────────────────────────────────────────────────

void QtUIMainWindow::SetOnClose(CloseCallback cb)
{
    if (auto* owned = dynamic_cast<QtMainWindowWidget*>(m_impl->window))
        owned->onClose = std::move(cb);
}

void QtUIMainWindow::SetOnFeedback(std::function<void()> callback)
{
    m_impl->onFeedback = std::move(callback);
}

void QtUIMainWindow::SetOnCommand(CommandCallback cb)
{
    m_impl->onCommand = std::move(cb);
}

void QtUIMainWindow::SetOnWorkflowStatePoll(WorkflowStateCallback cb)
{
    m_impl->onWorkflowStatePoll = std::move(cb);
}

QMainWindow* QtUIMainWindow::Window() const noexcept
{
    return m_impl->window;
}

} // namespace SagaEditor
