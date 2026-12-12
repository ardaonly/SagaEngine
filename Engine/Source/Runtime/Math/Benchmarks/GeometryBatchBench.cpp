// SPDX-License-Identifier: MPL-2.0
// Build the opt-in SagaMathBatchBench target in Release. Timings include
// span validation and dispatch. Buffers are reused, with no timed allocations.
#include "SagaEngine/Math/GeometryBatch.h"
#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <iterator>
#include <vector>

namespace
{
using namespace SagaEngine::Math;
using Clock = std::chrono::steady_clock;
constexpr BatchBackend modes[]{BatchBackend::Scalar, BatchBackend::SSE2, BatchBackend::Neon,
                                BatchBackend::AVX2, BatchBackend::Auto};

bool Measure(const char* name, std::size_t n, const auto& run, const auto& checksum)
{
    constexpr int samples = 15;
    const int repeats = std::max(1, int(1'000'000 / n));
    std::array<double, samples> times[std::size(modes)]{};
    if (!run(BatchBackend::Scalar)) return false;
    const auto expected = checksum();
    for (int sample = 0; sample < samples; ++sample)
    {
        for (std::size_t k = 0; k < std::size(modes); ++k)
        {
            const auto index = (sample + k) % std::size(modes);
            const auto mode = modes[index];
            if (!BatchBackendAvailable(mode)) continue;
            if (!run(mode) || checksum() != expected) return false;
            const auto start = Clock::now();
            for (int j = 0; j < repeats; ++j)
                if (!run(mode)) return false;
            const auto elapsed = Clock::now() - start;
            if (checksum() != expected) return false;
            times[index][sample] = std::chrono::duration<double, std::micro>(elapsed).count() / repeats;
        }
    }
    for (std::size_t i = 0; i < std::size(modes); ++i)
    {
        if (!BatchBackendAvailable(modes[i])) continue;
        std::sort(times[i].begin(), times[i].end());
        std::printf("%8zu %-13s %-7s %10.3f us\n", n, name, BatchBackendName(modes[i]), times[i][samples/2]);
    }
    return true;
}

bool Bench(std::size_t n)
{
    std::vector<float> x(n), y(n), z(n), radii(n), u(n), v(n), w(n);
    std::vector<std::uint32_t> flags(n);
    for (std::size_t i = 0; i < n; ++i)
    {
        x[i] = float(i%101) - 50;
        y[i] = float(i%63) - 31;
        z[i] = float(i%37) - 18;
        radii[i] = float(i%7);
    }
    const Batch3 p{x, y, z}, q{z, x, y};
    const BatchOutput3 output{u, v, w};
    const Aabb3 box{{-20, -10, -5}, {20, 10, 5}};
    const Mat4 m{2, 1, -1, 0, -1, 0, 0.5f, 0, 0, 3, 2, 0, 9, -5, 1, 1};
    const auto sum = [](const auto& data) {
        double total = 0;
        for (auto value : data) total += value;
        return total;
    };
    const auto vectorSum = [&] { return sum(u) + 2*sum(v) + 3*sum(w); };
    return Measure("distance", n, [&](auto mode) { return DistanceSquaredBatch(box, p, u, mode); }, [&] { return sum(u); }) &&
           Measure("dot", n, [&](auto mode) { return DotBatch(p, q, u, mode); }, [&] { return sum(u); }) &&
           Measure("overlap", n, [&](auto mode) { return OverlapSpheresBatch(box, p, radii, flags, mode); }, [&] { return sum(flags); }) &&
           Measure("points", n, [&](auto mode) { return TransformPointsBatch(m, p, output, mode); }, vectorSum) &&
           Measure("directions", n, [&](auto mode) { return TransformDirectionsBatch(m, p, output, mode); }, vectorSum);
}
} // namespace

int main()
{
    std::printf("Backend %s, median of 15 samples per operation\n", BatchBackendName(NativeBatchBackend()));
    if (Bench(10'000) && Bench(262'147)) return 0;
    std::fputs("Batch execution or checksum failed\n", stderr);
    return 1;
}
