// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Noise.h"
#include <gtest/gtest.h>
#include <array>
#include <cmath>
#include <limits>
#include <random>

namespace
{
using namespace SagaEngine::Math;

TEST(Noise, SeededSamples)
{
    const Noise n{42};
    EXPECT_EQ(n.Perlin(1, -2), 0);
    EXPECT_EQ(n.Perlin(1, -2, 3), 0);
    EXPECT_EQ(n.Simplex(0, 0), 0);
    EXPECT_EQ(n.Simplex(0, 0, 0), 0);
    EXPECT_NE(n.Perlin(0.3, -1.7), Noise{43}.Perlin(0.3, -1.7));
    EXPECT_NE(n.Simplex(0.3, -1.7, 0.6), Noise{43}.Simplex(0.3, -1.7, 0.6));
    EXPECT_NE(n.Worley(-0.2, 3.5).cellId, Noise{43}.Worley(-0.2, 3.5).cellId);
}

TEST(Noise, StableWorldSamples)
{
    // Existing seeds must keep their terrain when traversal order changes.
    const Noise n{42};
    EXPECT_NEAR(n.Perlin(.31, -1.72), -0.32442611691866918, 1e-12);
    EXPECT_NEAR(n.Perlin(.31, -1.72, .6), 0.30245510760025268, 1e-12);
    EXPECT_NEAR(n.Simplex(.31, -1.72), 0.524732995343274, 1e-12);
    EXPECT_NEAR(n.Simplex(.31, -1.72, .6), 0.49254349446062579, 1e-12);
    EXPECT_NE(n.Perlin(.31, -1.72), n.Perlin(256.31, -1.72));
    EXPECT_NE(n.Simplex(.31, -1.72), Noise{42 + (1ULL << 45)}.Simplex(.31, -1.72));
}

TEST(Noise, WorleySecondFeatureCanBeTwoCellsAway)
{
    const Noise n{4491065159773918706ULL};
    const auto hit = n.Worley(-0.98231032932741513, -6.0275261744153035);
    EXPECT_EQ(hit.cellId, 14293841921317060513ULL);
    EXPECT_NEAR(hit.f1, 0.78363289108627121, 1e-12);
    EXPECT_NEAR(hit.f2, 1.0473639942400612, 1e-12);
}

TEST(Noise, WorleyAtFeatureHasZeroDistance)
{
    // Known feature in cell (0,0,0) for this seed.
    const auto cell = Noise{7301}.Worley(0.4124910831451416, 0.2910025119781494, 0.6571967601776123);
    EXPECT_EQ(cell.cellId, 6061569301352887072ULL);
    EXPECT_EQ(cell.f1, 0);
    EXPECT_GT(cell.f2, 0);
}

TEST(Noise, ContinuousAcrossNegativeCellsAndSimplexTies)
{
    const Noise n{13};
    constexpr double e = 1e-8;
    for (int i = -8; i <= 8; ++i)
    {
        const double a = i * 0.17;
        EXPECT_NEAR(n.Perlin(i-e, a), n.Perlin(i+e, a), 1e-6);
        EXPECT_NEAR(n.Perlin(a, i-e, a), n.Perlin(a, i+e, a), 1e-6);
        EXPECT_NEAR(n.Simplex(a-e, a), n.Simplex(a+e, a), 1e-6);
        EXPECT_NEAR(n.Simplex(a, a-e, a), n.Simplex(a, a+e, a), 1e-6);
        EXPECT_NEAR(n.Worley(i-e, a).f1, n.Worley(i+e, a).f1, 1e-6);
        EXPECT_NEAR(n.Worley(a, i-e, a).f2, n.Worley(a, i+e, a).f2, 1e-6);
    }
}

TEST(Noise, FiniteRangeAndOrderedDistances)
{
    std::mt19937 rng{71819};
    std::uniform_real_distribution<double> random(-1000, 1000);
    for (int i = 0; i < 1024; ++i)
    {
        const Noise n{rng()};
        const double x = random(rng), y = random(rng), z = random(rng);
        for (double v : {n.Perlin(x,y), n.Perlin(x,y,z), n.Simplex(x,y), n.Simplex(x,y,z)})
            ASSERT_LE(std::abs(v), 1);
        for (auto cell : {n.Worley(x,y), n.Worley(x,y,z)})
        {
            ASSERT_GE(cell.f1, 0);
            ASSERT_LE(cell.f1, cell.f2);
            ASSERT_LE(cell.f2, std::sqrt(3.0));
        }
    }
}

TEST(Noise, InvalidCoordinatesCannotReachIntegerConversion)
{
    const Noise n{0};
    FractalNoise unscaled{};
    unscaled.frequency = 1;
    // The lattice limit applies after scaling, not to world coordinates.
    EXPECT_TRUE(std::isfinite(FractalNoise{}.Sample(0, -0x1p41, 0)));
    for (double bad : {std::numeric_limits<double>::quiet_NaN(), std::numeric_limits<double>::infinity(), -0x1p41, 1e300})
    {
        EXPECT_TRUE(std::isnan(n.Perlin(0, bad)));
        EXPECT_TRUE(std::isnan(n.Simplex(0, 1, bad)));
        const auto cell = n.Worley(bad, 0);
        EXPECT_TRUE(std::isnan(cell.f1));
        EXPECT_TRUE(std::isnan(cell.f2));
        EXPECT_EQ(cell.cellId, 0u);
        EXPECT_TRUE(std::isnan(unscaled.Sample(0, bad, 0)));
    }
    EXPECT_TRUE(std::isfinite(n.Simplex(0x1p40, 0x1p40, -0x1p40)));
}

TEST(FractalNoise, SingleOctaveAndNormalizedModes)
{
    FractalNoise f{17};
    f.octaves = 1;
    f.frequency = 0.25;
    const Noise n{f.seed};
    EXPECT_EQ(f.Sample(1,2), n.Simplex(.25,.5));
    f.basis = NoiseBasis::Perlin;
    EXPECT_EQ(f.Sample(1,2,3), n.Perlin(.25,.5,.75));
    const double first = f.Sample(1,2);
    f.octaves = 8;
    f.gain = 0;
    EXPECT_EQ(f.Sample(1,2), first);
    f.gain = .65;
    for (auto basis : {NoiseBasis::Simplex, NoiseBasis::Perlin, NoiseBasis::Worley, NoiseBasis::WorleyEdges})
    {
        f.basis = basis;
        f.mode = FractalMode::FBm;
        const double signedValue = f.Sample(1,2,3);
        EXPECT_LE(std::abs(signedValue), 1);
        f.mode = FractalMode::Ridged;
        const double ridge = f.Sample(1,2,3);
        EXPECT_GE(ridge, 0);
        EXPECT_LE(ridge, 1);
        f.mode = FractalMode::Turbulence;
        EXPECT_NEAR(ridge + f.Sample(1,2,3), 1, 1e-12);
    }
}

TEST(FractalNoise, DomainWarpIsSeededAndUsesAllAxes)
{
    FractalNoise f{1001};
    const auto flat = f.Sample(83, -20);
    const auto volume = f.Sample(83, -20, 37);
    f.warpStrength = 30;
    const auto warped = f.Sample(83, -20, 37);
    EXPECT_NE(flat, f.Sample(83, -20));
    EXPECT_NE(volume, warped);
    EXPECT_NE(warped, f.Sample(83, -20, 38));
    EXPECT_EQ(warped, f.Sample(83, -20, 37));
    f.seed++;
    EXPECT_NE(warped, f.Sample(83, -20, 37));
}

TEST(FractalNoise, RejectsBrokenSettingsAndOctaveOverflow)
{
    const auto rejected = [](FractalNoise f) { return std::isnan(f.Sample(1,-1)); };
    EXPECT_TRUE(rejected({.octaves=0}));
    EXPECT_TRUE(rejected({.octaves=17}));
    EXPECT_TRUE(rejected({.frequency=0}));
    EXPECT_TRUE(rejected({.frequency=0x1p39}));
    EXPECT_TRUE(rejected({.lacunarity=0.5}));
    EXPECT_TRUE(rejected({.gain=1.01}));
    EXPECT_TRUE(rejected({.warpStrength=10, .warpFrequency=1e200}));
    EXPECT_TRUE(rejected({.basis=static_cast<NoiseBasis>(99)}));
    EXPECT_TRUE(rejected({.mode=static_cast<FractalMode>(-1)}));
}

TEST(TerrainGrid, IndependentChunksShareHeightsAndNormals)
{
    FractalNoise f{764};
    f.warpStrength = 23;
    const TerrainGrid grid{-6,-4,13,9,0.7,12,120};
    std::array<float, 13*9> all;
    std::array<Vec3, 13*9> normals;
    ASSERT_TRUE(GenerateTerrain(f, grid, all, normals));
    for (int row : {1,0})
    for (int col : {0,1})
    {
        TerrainGrid tile = grid;
        tile.firstX += col*6;
        tile.firstZ += row*4;
        tile.width = 7;
        tile.depth = 5;
        std::array<float, 35> heights;
        std::array<Vec3, 35> directions;
        ASSERT_TRUE(GenerateTerrain(f, tile, heights, directions));
        for (int z = 0; z < 5; ++z)
        for (int x = 0; x < 7; ++x)
        {
            const auto a = z*7+x, b = (row*4+z)*13+col*6+x;
            EXPECT_EQ(heights[a], all[b]);
            EXPECT_EQ(directions[a], normals[b]);
            EXPECT_NEAR(directions[a].Length(), 1, 1e-6);
            EXPECT_GT(directions[a].y, 0);
        }
    }
}

TEST(TerrainGrid, SingleSampleAndLargeIndices)
{
    FractalNoise f{123};
    f.frequency = .001;
    TerrainGrid grid{1000000001,-1000000001,1,1,0.5,17,35};
    std::array<float,1> h;
    std::array<Vec3,1> n;
    ASSERT_TRUE(GenerateTerrain(f, grid, h, n));
    const auto height = [&](int i, int j) {
        return float(17 + 35 * f.Sample(double(grid.firstX+i)*0.5, double(grid.firstZ+j)*0.5));
    };
    EXPECT_EQ(h.front(), height(0,0));
    const Vec3 expected{height(-1,0)-height(1,0), 1, height(0,-1)-height(0,1)};
    EXPECT_LT(n.front().DistanceTo(expected.Normalized()), 1e-6f);
    grid.heightScale = 0;
    ASSERT_TRUE(GenerateTerrain(f, grid, h, n));
    EXPECT_EQ(h.front(), 17);
    EXPECT_EQ(n.front(), Vec3::Up());
    ASSERT_TRUE(GenerateTerrain(f, grid, h));
}

TEST(TerrainGrid, RejectsInvalidRequestsBeforeWriting)
{
    std::array<float,4> heights{3,3,3,3};
    std::array<Vec3,4> normals{};
    FractalNoise f{};
    TerrainGrid grid{0,0,2,2};
    EXPECT_FALSE(GenerateTerrain(f, grid, std::span{heights}.first(3)));
    EXPECT_FALSE(GenerateTerrain(f, grid, heights, std::span{normals}.first(3)));
    EXPECT_FALSE(GenerateTerrain(f, {}, heights));
    EXPECT_FALSE(GenerateTerrain(f, {0,0,2,2,-1}, heights));
    EXPECT_FALSE(GenerateTerrain(f, {0,0,2,std::numeric_limits<std::size_t>::max()}, heights));
    EXPECT_FALSE(GenerateTerrain(f, {std::numeric_limits<std::int64_t>::max(),0,2,2}, heights));
    EXPECT_FALSE(GenerateTerrain(f, {0,0,2,2,1,0,std::numeric_limits<float>::infinity()}, heights));
    f.octaves = 1;
    f.frequency = 0x1p40;
    EXPECT_FALSE(GenerateTerrain(f, grid, heights, normals)); // Halo exceeds lattice range.
    for (auto h : heights) EXPECT_EQ(h, 3.f);
    for (auto n : normals) EXPECT_EQ(n, Vec3{});
    EXPECT_TRUE(GenerateTerrain(f, grid, heights));
}
} // namespace
