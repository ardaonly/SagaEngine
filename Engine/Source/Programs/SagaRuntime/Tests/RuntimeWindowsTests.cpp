// SPDX-License-Identifier: MPL-2.0
#include "RuntimeWindows.h"

#include <gtest/gtest.h>

namespace
{
using namespace SagaRuntimeApp;
using Op = SagaEngine::Scripting::ScriptGraphicsOperation;
using Request = SagaEngine::Scripting::ScriptGraphicsRequest;

TEST(RuntimeWindows, HeadlessNeverQueuesAWindow)
{
    RuntimeWindows windows;
    float result = 1;
    Request request{Op::WindowOpen, {}, 1, {640, 360}};
    EXPECT_TRUE(windows.Command(request, result));
    EXPECT_FALSE(windows.InUse());
    EXPECT_FALSE(windows.At(1).open);
    EXPECT_EQ(result, 0);
}

TEST(RuntimeWindows, ViewsAreIndependentAndMainWindowIsReadOnly)
{
    RuntimeWindows windows;
    windows.SetInteractive(true);
    float result = 0;
    Request request{Op::WindowOpen, {}, 1, {640, 360}};
    ASSERT_TRUE(windows.Command(request, result));
    EXPECT_TRUE(windows.At(1).open);
    EXPECT_FALSE(windows.At(1).ready);
    ASSERT_TRUE(windows.Command({Op::WindowCamera, {42}, 1}, result));
    ASSERT_TRUE(windows.Command({Op::WindowMove, {}, 1, {-100, 80}}, result));
    ASSERT_TRUE(windows.Command({Op::WindowOpen, {}, 2, {320, 240}}, result));
    ASSERT_TRUE(windows.Command({Op::WindowResize, {}, 2, {512, 400}}, result));
    EXPECT_EQ(windows.At(1).camera.value, 42u);
    EXPECT_EQ(windows.At(1).move->x, -100);
    EXPECT_EQ(windows.At(1).size->x, 640);
    EXPECT_EQ(windows.At(2).size->x, 512);
    EXPECT_FALSE(windows.Command({Op::WindowClose, {}, 0}, result));
    EXPECT_FALSE(windows.Command({Op::WindowMove, {}, 0}, result));
    EXPECT_TRUE(windows.At(0).open);
    EXPECT_TRUE(windows.Command({Op::WindowClose, {}, 1}, result));
    EXPECT_FALSE(windows.At(1).open);
    EXPECT_TRUE(windows.At(2).open);
    ASSERT_TRUE(windows.Command(request, result));
    EXPECT_FALSE(windows.At(1).camera.IsValid());
    EXPECT_FALSE(windows.At(1).move);
    windows.Reset();
    EXPECT_FALSE(windows.At(1).open);
    EXPECT_FALSE(windows.At(2).open);
    EXPECT_TRUE(windows.At(0).open);
}

TEST(RuntimeWindows, RejectsOutOfRangeCommandsWithoutChangingTheView)
{
    RuntimeWindows windows;
    windows.SetInteractive(true);
    float result = 0;
    EXPECT_FALSE(windows.Command({Op::WindowOpen, {}, 4, {320, 200}}, result));
    EXPECT_FALSE(windows.Command({Op::WindowOpen, {}, 1, {-1, 240}}, result));
    EXPECT_FALSE(windows.At(1).open);
    ASSERT_TRUE(windows.Command({Op::WindowOpen, {}, 1, {480, 240}}, result));
    EXPECT_FALSE(windows.Command({Op::WindowResize, {}, 1, {9000, 200}}, result));
    EXPECT_FALSE(windows.Command({Op::WindowOpacity, {}, 1, {1.2f}}, result));
    EXPECT_EQ(windows.At(1).size->x, 480);
    EXPECT_FALSE(windows.At(1).opacity);
    EXPECT_TRUE(windows.Command({Op::WindowHasPosition, {}, 1}, result));
    EXPECT_EQ(result, 0);
}
} // namespace
