// SPDX-License-Identifier: MPL-2.0

#include "SagaEngine/Core/Platform/ProcessPaths.h"

#include <gtest/gtest.h>

TEST(ProcessPathsTests, CurrentExecutableIsAnExistingAbsoluteFile)
{
    const auto executable = SagaEngine::Core::CurrentExecutablePath();
    ASSERT_FALSE(executable.empty());
    EXPECT_TRUE(executable.is_absolute());
    EXPECT_TRUE(std::filesystem::is_regular_file(executable));
}
