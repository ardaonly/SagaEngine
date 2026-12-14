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

using namespace SagaEngine::Math::Deterministic;
using SagaEngine::Simulation::FixedMotion;

TEST(TerrainMotion, StopsAtRidgeEvenWithEqualEndpointHeightsAndTinyRepeatedSteps)
{
    const auto f = HeightField::FromHeights({0,0,5,2},{0,0,4,0,0,0,0,4,0,0});
    ASSERT_TRUE(f);
    const HeightField* tiles[]{&*f};
    for (unsigned hz : {1u,30u,64u,120u})
    {
        FixedMotion motion{};
        TerrainMotion body{0,0,true};
        for (unsigned i = 0; i < hz; ++i)
        {
            const auto move = body.Move(motion,tiles,{kFixed16Scale,0,0},4*kFixed16Scale,hz);
            ASSERT_TRUE(move);
            if (i+1 == hz) EXPECT_TRUE(move->blocked);
            ASSERT_LE(motion.position.x.raw,Fixed32::scale);
            EXPECT_TRUE(body.grounded);
            EXPECT_EQ(body.footY,0);
        }
        EXPECT_NEAR(motion.position.x.ToDouble(),1,1e-8);
        EXPECT_EQ(motion.remainder[0],0u);
    }
}

TEST(TerrainMotion, SlideKeepsTangentialMotionAndStopsAtSecondWall)
{
    for (bool corner : {false,true})
    {
        std::vector<float> heights;
        for (int z = 0; z <= 4; ++z)
        for (int x = 0; x <= 4; ++x)
            heights.push_back(x > 1 || (corner && z > 2) ? 4.f : 0.f);
        const auto f = HeightField::FromHeights({0,0,5,5},heights);
        ASSERT_TRUE(f);
        const HeightField* tiles[]{&*f};
        FixedMotion motion{};
        TerrainMotion body{0,0,true};
        const auto move = body.Move(motion,tiles,{kFixed16Scale,0,kFixed16Scale},4*kFixed16Scale,1);
        ASSERT_TRUE(move);
        EXPECT_TRUE(move->blocked);
        EXPECT_NEAR(motion.position.x.ToDouble(),1,1e-8);
        EXPECT_NEAR(motion.position.z.ToDouble(),corner ? 2 : std::sqrt(8.),.001);
        EXPECT_EQ(body.footY,0);
    }
}

TEST(TerrainMotion, SlopeLimitAllowsWalkableFacesAndDoesNotStopDropsOrClearJumps)
{
    const auto f = HeightField::FromHeights({0,0,3,2},{0,1,5,0,1,5});
    ASSERT_TRUE(f);
    const HeightField* tiles[]{&*f};
    FixedMotion motion{};
    TerrainMotion body{0,0,true};
    TerrainMotionConfig cfg;
    cfg.maxSlopeDegrees = 45;
    const auto walk = body.Move(motion,tiles,{kFixed16Scale,0,0},64*kFixed16Scale,64,false,cfg);
    ASSERT_TRUE(walk);
    EXPECT_FALSE(walk->blocked);
    EXPECT_EQ(body.footY,1);
    cfg.jumpSpeed = 6;
    const auto jump = body.Move(motion,tiles,{kFixed16Scale,0,0},kFixed16Scale,1,true,cfg);
    EXPECT_FALSE(jump); // Cannot silently change the fixed tick rate.
    cfg.jumpSpeed = 320;
    const auto clear = body.Move(motion,tiles,{kFixed16Scale,0,0},64*kFixed16Scale,64,true,cfg);
    ASSERT_TRUE(clear);
    EXPECT_FALSE(clear->blocked);
    EXPECT_FALSE(body.grounded);
    EXPECT_GT(body.footY,5);
    body = {5,0,true};
    const auto drop = body.Move(motion,tiles,{-kFixed16Scale,0,0},64*kFixed16Scale,64);
    ASSERT_TRUE(drop);
    EXPECT_FALSE(drop->blocked);
    EXPECT_FALSE(body.grounded);
    EXPECT_LT(body.velocityY,0);
}

TEST(TerrainMotion, CrossesMatchingSeamsInBothDirectionsAndRejectsMissingGround)
{
    const auto a = HeightField::FromHeights({-1,0,2,2},{0,0,0,0});
    const auto b = HeightField::FromHeights({0,0,2,2},{0,0,0,0});
    const auto c = HeightField::FromHeights({1,0,2,2},{0,4,0,4});
    const auto bad = HeightField::FromHeights({0,0,2,2},{1,1,1,1});
    ASSERT_TRUE(a && b && c && bad);
    const HeightField* tiles[]{&*c,&*b,&*a};
    const HeightField* missing[]{&*a,&*c};
    const HeightField* mismatch[]{&*a,&*bad};
    FixedMotion motion{};
    motion.position.x = Fixed32::FromInt(-1);
    TerrainMotion body{0,0,true};
    const auto saved = motion;
    const FixedVec3 east{kFixed16Scale,0,0};
    EXPECT_FALSE(body.Move(motion,missing,east,3*kFixed16Scale,1));
    EXPECT_FALSE(body.Move(motion,mismatch,east,2*kFixed16Scale,1));
    EXPECT_FALSE(body.Move(motion,mismatch,east,kFixed16Scale,1));
    EXPECT_FALSE(body.Move(motion,tiles,east,3*kFixed16Scale,1,false,{-10,5,.15,NAN}));
    EXPECT_FALSE(body.Move(motion,tiles,{0,kFixed16Scale,0},kFixed16Scale,1));
    EXPECT_EQ(motion,saved);
    EXPECT_TRUE(body.grounded);
    EXPECT_EQ(body.footY,0);
    const auto up = body.Move(motion,tiles,east,3*kFixed16Scale,1);
    ASSERT_TRUE(up);
    EXPECT_TRUE(up->blocked);
    EXPECT_EQ(motion.position.x,Fixed32::FromInt(1));
    const auto back = body.Move(motion,tiles,{-kFixed16Scale,0,0},2*kFixed16Scale,1);
    ASSERT_TRUE(back);
    EXPECT_FALSE(back->blocked);
    EXPECT_EQ(motion.position,saved.position);
}

TEST(TerrainMotion, ContourSlideDoesNotCatchOnItsOwnSlopeAtLargeCoordinates)
{
    for (int origin : {0,1024000000,-1024000000})
    {
        // y = 4*x + 5*z. Project (1,0) onto the tangent (5,-4).
        const auto f = HeightField::FromHeights({origin,origin,2,2},{0,4,5,9});
        ASSERT_TRUE(f);
        const HeightField* tiles[]{&*f};
        FixedMotion motion{};
        motion.position.x = Fixed32::FromInt(origin);
        motion.position.z = Fixed32::FromInt(origin+1);
        TerrainMotion body{5,0,true};
        const auto move = body.Move(motion,tiles,{kFixed16Scale,0,0},kFixed16Scale,1);
        ASSERT_TRUE(move);
        EXPECT_TRUE(move->blocked);
        EXPECT_NEAR(motion.position.x.ToDouble()-origin,25./41.,1e-6);
        EXPECT_NEAR(motion.position.z.ToDouble()-origin,1.-20./41.,1e-6);
        EXPECT_NEAR(body.footY,5,1e-6);
    }
}
} // namespace
