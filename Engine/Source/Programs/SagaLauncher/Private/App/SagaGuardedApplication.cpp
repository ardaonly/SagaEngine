// SPDX-License-Identifier: MPL-2.0
/// @file SagaGuardedApplication.cpp

#include "App/SagaGuardedApplication.h"

#include "SagaEngine/Core/Log/Log.h"

#include <QMessageBox>
#include <QPointer>
#include <QTimer>

#include <exception>
#include <iostream>
#include <mutex>
#include <utility>

namespace SagaProduct
{
namespace
{

std::mutex& ReporterMutex()
{
    static std::mutex mutex;
    return mutex;
}

SagaInternalErrorReporter& Reporter()
{
    static SagaInternalErrorReporter reporter;
    return reporter;
}

bool g_messageShowing = false;

void ShowInternalErrorMessage(const std::string& reason)
{
    std::cerr << "Saga caught an internal error and kept running: " << reason << '\n';
    // One box at a time: a handler that throws on every repaint must not
    // bury the window under dialogs.
    if (g_messageShowing)
        return;
    g_messageShowing = true;
    const QString details = QString::fromStdString(reason);
    // Shown after the failed event has unwound, never from inside it.
    QTimer::singleShot(0, [details] {
        QMessageBox box(QMessageBox::Warning,
                        QStringLiteral("Saga hit a problem"),
                        QStringLiteral("Saga stopped the last action because of an internal "
                                       "error. Your project is still open. Save your work to "
                                       "be safe."),
                        QMessageBox::Ok,
                        QApplication::activeWindow());
        box.setInformativeText(details);
        box.exec();
        g_messageShowing = false;
    });
}

} // namespace

SagaGuardedApplication::SagaGuardedApplication(int& argc, char** argv)
    : QApplication(argc, argv)
{
}

SagaGuardedApplication::~SagaGuardedApplication() = default;

bool SagaGuardedApplication::notify(QObject* receiver, QEvent* event)
{
    try
    {
        return QApplication::notify(receiver, event);
    }
    catch (const std::exception& error)
    {
        Report(error.what());
    }
    catch (...)
    {
        Report("unknown error");
    }
    return false;
}

void SagaGuardedApplication::SetInternalErrorReporter(SagaInternalErrorReporter reporter)
{
    std::lock_guard lock(ReporterMutex());
    Reporter() = std::move(reporter);
}

void SagaGuardedApplication::Report(const std::string& reason) noexcept
{
    try
    {
        SagaEngine::Core::Log::Logf(SagaEngine::Core::Log::Level::Error, "saga",
                                    "Stopped an action because of an internal error and kept "
                                    "running: %s", reason.c_str());
        SagaInternalErrorReporter reporter;
        {
            std::lock_guard lock(ReporterMutex());
            reporter = Reporter();
        }
        if (reporter)
            reporter(reason);
        else
            ShowInternalErrorMessage(reason);
    }
    catch (...)
    {
        // Reporting must never be the thing that closes Saga.
    }
}

} // namespace SagaProduct
