// SPDX-License-Identifier: MPL-2.0
/// @file SagaGuardedApplicationTests.cpp
/// @brief An error thrown from a Qt event handler must not close Saga.

#include "App/SagaGuardedApplication.h"

#include <gtest/gtest.h>

#include <QApplication>
#include <QEvent>
#include <QObject>
#include <QTimer>

#include <stdexcept>
#include <string>
#include <vector>

namespace
{
class ThrowingObject final : public QObject
{
public:
    bool event(QEvent* event) override
    {
        if (event->type() == QEvent::User)
            throw std::runtime_error("the disk went away");
        return QObject::event(event);
    }
};

class CapturedReporter
{
public:
    CapturedReporter()
    {
        SagaProduct::SagaGuardedApplication::SetInternalErrorReporter(
            [this](const std::string& reason) { reasons.push_back(reason); });
    }
    ~CapturedReporter()
    {
        SagaProduct::SagaGuardedApplication::SetInternalErrorReporter(
            [](const std::string& reason) {
                ADD_FAILURE() << "Unexpected internal error: " << reason;
            });
    }
    std::vector<std::string> reasons;
};
} // namespace

TEST(SagaGuardedApplicationTest, ErrorInAnEventHandlerIsReportedAndSagaKeepsRunning)
{
    ASSERT_NE(dynamic_cast<SagaProduct::SagaGuardedApplication*>(QCoreApplication::instance()),
              nullptr);
    CapturedReporter captured;
    ThrowingObject target;

    QCoreApplication::postEvent(&target, new QEvent(QEvent::User));
    EXPECT_NO_THROW(QCoreApplication::processEvents());

    ASSERT_EQ(captured.reasons.size(), 1u);
    EXPECT_EQ(captured.reasons.front(), "the disk went away");

    // The event loop still works after the error.
    bool timerRan = false;
    QTimer::singleShot(0, [&timerRan] { timerRan = true; });
    QCoreApplication::processEvents();
    EXPECT_TRUE(timerRan);
}
