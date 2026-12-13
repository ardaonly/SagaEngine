// SPDX-License-Identifier: MPL-2.0
/// @file ProfilerMacrosTests.cpp
/// @brief SAGA_PROFILE_* macros reach the right backend and close every zone.

// Exercise the macros in every build type, Release included.
#ifdef SAGA_PROFILING_ENABLED
#undef SAGA_PROFILING_ENABLED
#endif
#define SAGA_PROFILING_ENABLED 1

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <string>

using namespace SagaEngine::Core;

namespace
{

/// True once the sample was both opened and closed under this name.
bool WasClosed(const char* name)
{
    for (const auto& [sampleName, stats] : Profiler::Instance().GetAllSamplesSnapshot())
    {
        if (sampleName == name)
            return stats.callCount.load() > 0 && stats.minTimeNs.load() != UINT64_MAX;
    }
    return false;
}

std::uint64_t CallCount(const char* name)
{
    for (const auto& [sampleName, stats] : Profiler::Instance().GetAllSamplesSnapshot())
    {
        if (sampleName == name)
            return stats.callCount.load();
    }
    return 0;
}

bool HasSampleContaining(const std::string& fragment)
{
    for (const auto& [sampleName, stats] : Profiler::Instance().GetAllSamplesSnapshot())
    {
        if (sampleName.find(fragment) != std::string::npos)
            return true;
    }
    return false;
}

void ProfiledHelper()
{
    SAGA_PROFILE_FUNCTION();
}

int LeavesEarly(bool early)
{
    SAGA_PROFILE_BLOCK("Macro.EarlyExit");
    if (early)
        return 1;
    return 0;
}

class ProfilerMacrosTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        if (ProfileZonesUseTracy())
            GTEST_SKIP() << "Built with Tracy: zones do not reach Profiler.";
        Profiler::Instance().Clear();
    }
};

} // namespace

TEST_F(ProfilerMacrosTest, BlockRecordsAClosedSample)
{
    {
        SAGA_PROFILE_BLOCK("Macro.Block");
    }
    EXPECT_EQ(CallCount("Macro.Block"), 1u);
    EXPECT_TRUE(WasClosed("Macro.Block"));
}

TEST_F(ProfilerMacrosTest, FunctionUsesTheFunctionName)
{
    ProfiledHelper();
    EXPECT_TRUE(HasSampleContaining("ProfiledHelper"));
}

TEST_F(ProfilerMacrosTest, DynamicBlockUsesTheRunTimeName)
{
    const std::string name = std::string("System.") + "Movement";
    {
        SAGA_PROFILE_DYNAMIC_BLOCK(name.c_str());
    }
    EXPECT_TRUE(WasClosed("System.Movement"));
}

TEST_F(ProfilerMacrosTest, NestedBlocksCloseInOrder)
{
    {
        SAGA_PROFILE_BLOCK("Macro.Outer");
        {
            SAGA_PROFILE_BLOCK("Macro.Inner");
        }
        const std::string second = "Macro.SecondInner";
        {
            SAGA_PROFILE_DYNAMIC_BLOCK(second.c_str());
        }
    }
    EXPECT_TRUE(WasClosed("Macro.Inner"));
    EXPECT_TRUE(WasClosed("Macro.SecondInner"));
    EXPECT_TRUE(WasClosed("Macro.Outer"));
}

TEST_F(ProfilerMacrosTest, EarlyReturnStillClosesTheZone)
{
    EXPECT_EQ(LeavesEarly(true), 1);
    EXPECT_EQ(LeavesEarly(false), 0);
    EXPECT_EQ(CallCount("Macro.EarlyExit"), 2u);
    EXPECT_TRUE(WasClosed("Macro.EarlyExit"));

    // A zone left open would make this one close against the wrong name.
    {
        SAGA_PROFILE_BLOCK("Macro.AfterEarlyExit");
    }
    EXPECT_TRUE(WasClosed("Macro.AfterEarlyExit"));
}

TEST_F(ProfilerMacrosTest, FrameMarkAddsNoSample)
{
    SAGA_PROFILE_FRAME_MARK();
    EXPECT_TRUE(Profiler::Instance().GetAllSamplesSnapshot().empty());
}

TEST(ProfilerMacrosTracyTest, TracyBuildsLeaveProfilerEmpty)
{
    if (!ProfileZonesUseTracy())
        GTEST_SKIP() << "Built without Tracy.";

    Profiler::Instance().Clear();
    {
        SAGA_PROFILE_BLOCK("Macro.TracyOnly");
        SAGA_PROFILE_DYNAMIC_BLOCK("Macro.TracyOnlyDynamic");
    }
    SAGA_PROFILE_FRAME_MARK();
    EXPECT_TRUE(Profiler::Instance().GetAllSamplesSnapshot().empty());
}
