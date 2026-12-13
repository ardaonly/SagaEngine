// SPDX-License-Identifier: MPL-2.0
/// @file SagaGuardedApplication.h
/// @brief Qt application that keeps Saga open when an event handler throws.

#pragma once

#include <QApplication>

#include <functional>
#include <string>

namespace SagaProduct
{

/// Receives the reason when an event handler threw and Saga kept running.
using SagaInternalErrorReporter = std::function<void(const std::string& reason)>;

/// Saga's QApplication. An exception that leaves a Qt event handler (a click,
/// a timer, a finished background job) would otherwise stop Saga; here it
/// stops only that one event, and the person is told about it.
class SagaGuardedApplication final : public QApplication
{
public:
    SagaGuardedApplication(int& argc, char** argv);
    ~SagaGuardedApplication() override;

    bool notify(QObject* receiver, QEvent* event) override;

    /// Replaces how a caught error is reported. An empty reporter restores
    /// the default, which writes to stderr and shows one message box.
    static void SetInternalErrorReporter(SagaInternalErrorReporter reporter);

private:
    void Report(const std::string& reason) noexcept;
};

} // namespace SagaProduct
