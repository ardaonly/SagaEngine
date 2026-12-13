// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Simulation/TerrainMotion.h"
#include <gtest/gtest.h>
#include <limits>

namespace
{
using SagaEngine::Math::HeightField;
using SagaEngine::Simulation::TerrainMotion;
using SagaEngine::Simulation::TerrainMotionConfig;

TEST(TerrainMotion, LandingStopsHighVelocityAndJumpCannotBeRepeatedInAir)
{
    const auto ground = HeightField::FromHeights({0,0,2,2},{2,2,2,2});
    ASSERT_TRUE(ground);
    TerrainMotion body{10,-1000,false};
    ASSERT_TRUE(body.Step(*ground,.5,.5,64));
    EXPECT_TRUE(body.grounded);
    EXPECT_EQ(body.footY,2);
    EXPECT_EQ(body.velocityY,0);
    ASSERT_TRUE(body.Step(*ground,.5,.5,64,true));
    EXPECT_FALSE(body.grounded);
    EXPECT_GT(body.footY,2);
    auto reference = body;
    ASSERT_TRUE(reference.Step(*ground,.5,.5,64));
    ASSERT_TRUE(body.Step(*ground,.5,.5,64,true));
    EXPECT_EQ(body.velocityY,reference.velocityY);
    EXPECT_EQ(body.footY,reference.footY);
    for (int i = 0; i < 80; ++i) ASSERT_TRUE(body.Step(*ground,.5,.5,64));
    EXPECT_TRUE(body.grounded);
    EXPECT_EQ(body.footY,2);
}

TEST(TerrainMotion, FollowsSmallSlopesAndFallsAcrossTileBoundary)
{
    const auto left = HeightField::FromHeights({1024000000,-1,2,2},{1,.9f,1,.9f});
    const auto right = HeightField::FromHeights({1024000001,-1,2,2},{.9f,-3,.9f,-3});
    ASSERT_TRUE(left && right);
    TerrainMotion body{1,0,true};
    ASSERT_TRUE(body.Step(*left,1024000001.,-.5,64));
    EXPECT_TRUE(body.grounded);
    EXPECT_EQ(body.footY,.9f);
    ASSERT_TRUE(body.Step(*right,1024000002.,-.5,64));
    EXPECT_FALSE(body.grounded);
    EXPECT_GT(body.footY,-3);
    EXPECT_LT(body.velocityY,0);
    for (int i = 0; i < 64; ++i) ASSERT_TRUE(body.Step(*right,1024000002.,-.5,64));
    EXPECT_TRUE(body.grounded);
    EXPECT_EQ(body.footY,-3);
}

TEST(TerrainMotion, GravityIsIndependentOfTickRateDuringFreeFall)
{
    const auto ground = HeightField::FromHeights({0,0,2,2},{0,0,0,0});
    ASSERT_TRUE(ground);
    for (unsigned hz : {30u,64u,120u})
    {
        TerrainMotion body{20,0,false};
        for (unsigned i = 0; i < hz; ++i) ASSERT_TRUE(body.Step(*ground,0,0,hz,false,{-10}));
        EXPECT_NEAR(body.footY,15,1e-10);
        EXPECT_NEAR(body.velocityY,-10,1e-10);
    }
}

TEST(TerrainMotion, FailedStepPreservesMotion)
{
    const auto ground = HeightField::FromHeights({0,0,2,2},{0,0,0,0});
    ASSERT_TRUE(ground);
    TerrainMotion body{5,-2,false};
    EXPECT_FALSE(body.Step(*ground,0,0,0));
    EXPECT_FALSE(body.Step(*ground,-1,0,64));
    EXPECT_FALSE(body.Step(*ground,0,NAN,64));
    EXPECT_FALSE(body.Step(*ground,0,0,64,true,{1}));
    EXPECT_FALSE(body.Step(*ground,0,0,64,false,{-10,5,-1}));
    EXPECT_EQ(body.footY,5);
    EXPECT_EQ(body.velocityY,-2);
    EXPECT_FALSE(body.grounded);
    body.velocityY = -std::numeric_limits<double>::max();
    EXPECT_FALSE(body.Step(*ground,0,0,1,false,{-std::numeric_limits<double>::max()}));
    EXPECT_EQ(body.footY,5);
}
} // namespace
