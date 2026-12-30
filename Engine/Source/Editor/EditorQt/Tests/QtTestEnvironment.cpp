// SPDX-License-Identifier: MPL-2.0

#include <QApplication>
#include <QEvent>
#include <gtest/gtest.h>

#include <memory>

namespace
{
// All widget fixtures use the existing application when there is one. Own it
// for the test run so Qt shuts down before process-wide static destruction.
class QtTestEnvironment final : public testing::Environment
{
public:
    void SetUp() override
    {
        if (QCoreApplication::instance())
        {
            ASSERT_NE(qobject_cast<QApplication*>(QCoreApplication::instance()), nullptr);
            return;
        }
        qputenv("QT_QPA_PLATFORM", "offscreen");
        application_ = std::make_unique<QApplication>(argc_, argv_);
    }

    void TearDown() override
    {
        if (!application_) return;
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        application_.reset();
    }

private:
    int argc_ = 1;
    char name_[sizeof("SagaEditorQtTests")] = "SagaEditorQtTests";
    char* argv_[2] = {name_, nullptr};
    std::unique_ptr<QApplication> application_;
};

const testing::Environment* const kQtTestEnvironment =
    testing::AddGlobalTestEnvironment(new QtTestEnvironment);
}
