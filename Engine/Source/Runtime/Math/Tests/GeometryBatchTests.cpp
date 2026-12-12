// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/GeometryBatch.h"
#include "SagaEngine/Math/MathSimd.h"
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <limits>
#include <random>
#include <vector>

namespace
{
using namespace SagaEngine::Math;

constexpr BatchBackend backends[]{BatchBackend::Auto, BatchBackend::Scalar, BatchBackend::SSE2,
                                   BatchBackend::AVX2, BatchBackend::Neon};
constexpr Aabb3 box{{-2, -1, 0}, {3, 4, 5}};
constexpr Mat4 matrix{2, 1, -1, 0, -1, 0, 0.5f, 0, 0, 3, 2, 0, 9, -5, 1, 1};

TEST(GeometryBatch, NativeAndUnavailableBackends)
{
    EXPECT_TRUE(BatchBackendAvailable(BatchBackend::Scalar));
    EXPECT_NE(NativeBatchBackend(), BatchBackend::Auto);
    EXPECT_TRUE(BatchBackendAvailable(NativeBatchBackend()));
    std::array<float, 9> input{}, out{};
    const Batch3 p{input, input, input};
    for (auto backend : backends)
    {
        SCOPED_TRACE(BatchBackendName(backend));
        out.fill(-1);
        const bool ok = DotBatch(p, p, out, backend);
        EXPECT_EQ(ok, BatchBackendAvailable(backend));
        for (float v : out) EXPECT_EQ(v, ok ? 0.f : -1.f);
    }
    EXPECT_FALSE(BatchBackendAvailable(static_cast<BatchBackend>(255)));
}

TEST(GeometryBatch, UnalignedTailsMatchScalarGeometry)
{
    for (auto backend : backends)
    {
        if (!BatchBackendAvailable(backend)) continue;
        SCOPED_TRACE(BatchBackendName(backend));
        for (std::size_t n = 0; n <= 35; ++n)
        {
            SCOPED_TRACE(n);
            std::vector<float> xs(n+2), ys(n+2), zs(n+2), rs(n+2);
            std::vector<float> a(n+2, -123), b(n+2, -123), c(n+2, -123);
            std::vector<std::uint32_t> flags(n+2, 99);
            auto inner = [n](auto& v) { return std::span(v).subspan(1, n); };
            auto x = inner(xs), y = inner(ys), z = inner(zs), r = inner(rs);
            for (std::size_t i = 0; i < n; ++i)
            {
                x[i] = float(i % 13) - 5;
                y[i] = 2.f - float(i % 6);
                z[i] = float(i % 10) - 1;
                r[i] = float(i % 4);
            }
            const Batch3 p{x, y, z};
            ASSERT_TRUE(DotBatch(p, {z, x, y}, inner(a), backend));
            ASSERT_TRUE(DistanceSquaredBatch(box, p, inner(b), backend));
            ASSERT_TRUE(OverlapSpheresBatch(box, p, r, inner(flags), backend));
            for (std::size_t i = 0; i < n; ++i)
            {
                const Vec3 point{x[i], y[i], z[i]};
                const auto d2 = box.DistanceSquared(point);
                EXPECT_EQ(a[i+1], point.Dot({z[i], x[i], y[i]}));
                EXPECT_EQ(b[i+1], d2);
                EXPECT_EQ(flags[i+1], std::uint32_t(d2 <= r[i]*r[i]));
            }
            const BatchOutput3 out{inner(a), inner(b), inner(c)};
            ASSERT_TRUE(TransformPointsBatch(matrix, p, out, backend));
            ASSERT_TRUE(TransformDirectionsBatch(matrix, p, {x, y, z}, backend));
            for (std::size_t i = 0; i < n; ++i)
            {
                const Vec3 point{float(i % 13) - 5, 2.f - float(i % 6), float(i % 10) - 1};
                EXPECT_EQ(Vec3(a[i+1], b[i+1], c[i+1]), matrix.TransformPoint(point));
                EXPECT_EQ(Vec3(x[i], y[i], z[i]), matrix.TransformDirection(point));
            }
            EXPECT_EQ(a.front(), -123);
            EXPECT_EQ(c.back(), -123);
            EXPECT_EQ(flags.front(), 99u);
            EXPECT_EQ(flags.back(), 99u);
        }
    }
}

TEST(GeometryBatch, TouchingSpheresAndZeroRadius)
{
    const std::array<float, 9> x{4, 4, 3, 0, -3, -4, -2, 2, 4}, zero{};
    const std::array<float, 9> r{1, 0.99f, 0, 0, 1, 1, 0, 3, 1};
    const std::array<std::uint32_t, 9> expected{1, 0, 1, 1, 1, 0, 1, 1, 1};
    for (auto backend : backends)
    {
        if (!BatchBackendAvailable(backend)) continue;
        std::array<std::uint32_t, 9> flags{};
        ASSERT_TRUE(OverlapSpheresBatch(box, {x, zero, zero}, r, flags, backend));
        EXPECT_EQ(flags, expected);
    }
}

TEST(GeometryBatch, InvalidLengthsAndPartialAliasesDoNotWrite)
{
    std::array<float, 17> x{}, y{}, z{}, output{};
    x.fill(3);
    output.fill(42);
    auto head = [](auto& a) { return std::span(a).first(16); };
    Batch3 p{head(x), head(y), head(z)};
    EXPECT_FALSE(DotBatch(p, p, output));
    EXPECT_FALSE(DotBatch(p, p, head(x)));
    EXPECT_FALSE(DistanceSquaredBatch(box, {x, head(y), z}, output));
    EXPECT_FALSE(TransformPointsBatch(matrix, p, {std::span(x).subspan(1), head(y), head(z)}));
    EXPECT_FALSE(TransformPointsBatch(matrix, p, {head(output), head(output), head(output)}));
    EXPECT_FALSE(TransformDirectionsBatch(matrix, p, {head(z), head(x), head(y)}));
    std::array<std::uint32_t, 16> flags{};
    EXPECT_FALSE(OverlapSpheresBatch(box, p, x, flags));
    for (float v : output) EXPECT_EQ(v, 42);
    for (float v : x) EXPECT_EQ(v, 3);
}

TEST(GeometryBatch, FractionalInputsAcrossPages)
{
    constexpr std::size_t n = 4099;
    std::mt19937 rng{803};
    std::uniform_real_distribution<float> value(-8.f, 8.f);
    std::vector<float> x(n), y(n), z(n), a(n), b(n), c(n), dot(n), dist(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        x[i] = value(rng);
        y[i] = value(rng);
        z[i] = value(rng);
    }
    const Batch3 p{x, y, z};
    for (auto backend : backends)
    {
        if (!BatchBackendAvailable(backend)) continue;
        SCOPED_TRACE(BatchBackendName(backend));
        ASSERT_TRUE(DotBatch(p, {z, x, y}, dot, backend));
        ASSERT_TRUE(DistanceSquaredBatch(box, p, dist, backend));
        ASSERT_TRUE(TransformPointsBatch(matrix, p, {a, b, c}, backend));
        for (std::size_t i = 0; i < n; ++i)
        {
            const Vec3 v{x[i], y[i], z[i]};
            EXPECT_NEAR(dot[i], v.Dot({z[i], x[i], y[i]}), 3.e-5f);
            EXPECT_NEAR(dist[i], box.DistanceSquared(v), 3.e-5f);
            EXPECT_LT(Vec3(a[i], b[i], c[i]).DistanceTo(matrix.TransformPoint(v)), 1.e-5f);
        }
    }
}

TEST(GeometryBatch, LowLevelReductionAndSqrt)
{
    const float values[]{1.e20f, -1.e20f, 3, 4};
    EXPECT_EQ(Simd::HorizontalAdd(Simd::LoadU(values)), 7);
    const float roots[]{-1, -0.f, 9, std::numeric_limits<float>::infinity()};
    float out[4]{};
    Simd::StoreU(out, Simd::Sqrt(Simd::LoadU(roots)));
    EXPECT_TRUE(std::isnan(out[0]));
    EXPECT_TRUE(std::signbit(out[1]));
    EXPECT_EQ(out[2], 3);
    EXPECT_TRUE(std::isinf(out[3]));
}
} // namespace
