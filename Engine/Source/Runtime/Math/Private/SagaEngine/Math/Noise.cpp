// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Math/Noise.h"
#include "SagaEngine/Math/MathScalar.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <functional>

namespace SagaEngine::Math
{
namespace
{
using Seed = std::uint64_t;
using Index = std::int64_t;
template<std::size_t N> using Point = std::array<double, N>;
template<std::size_t N> using Cell = std::array<Index, N>;

constexpr double limit = 0x1p40;
constexpr double invalid = std::numeric_limits<double>::quiet_NaN();
constexpr Seed stream = 0x9e3779b97f4a7c15ULL;

// SplitMix64 finalizer. Hash absolute indices, never the order of traversal.
Seed Mix(Seed x) noexcept
{
    x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
    x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
    return x ^ (x >> 31);
}

template<std::size_t N>
Seed Hash(Seed seed, const Cell<N>& cell) noexcept
{
    constexpr Seed prime[]{0xd6e8feb86659fd93ULL, 0xa5a3564e27f8862fULL, 0x94d049bb133111ebULL};
    for (std::size_t i = 0; i < N; ++i)
        seed += static_cast<Seed>(cell[i]) * prime[i];
    return Mix(seed + stream);
}

template<std::size_t N>
bool InRange(const Point<N>& p) noexcept
{
    for (double x : p) if (!(std::abs(x) <= limit)) return false;
    return true;
}

template<std::size_t N>
Cell<N> Split(Point<N>& p) noexcept
{
    Cell<N> cell;
    for (std::size_t i = 0; i < N; ++i)
    {
        const double base = std::floor(p[i]);
        cell[i] = static_cast<Index>(base);
        p[i] -= base;
    }
    return cell;
}

template<std::size_t N>
double Gradient(Seed hash, const Point<N>& d) noexcept
{
    constexpr double diagonal = 0.7071067811865475244;
    if constexpr (N == 2)
    {
        const double x = hash & 1 ? -d[0] : d[0];
        const double y = hash & 2 ? -d[1] : d[1];
        if (hash & 4) return (x + y) * diagonal;
        const double axis = hash & 1 ? d[1] : d[0];
        return hash & 2 ? -axis : axis;
    }
    else
    {
        const auto i = (hash >> 2) % 3;
        const double a = d[i], b = d[(i + 1) % 3];
        return ((hash & 1 ? -a : a) + (hash & 2 ? -b : b)) * diagonal;
    }
}

template<std::size_t N>
double GradientNoise(Seed seed, Point<N> p) noexcept
{
    const auto base = Split(p);
    std::array<double, std::size_t{1} << N> values;
    for (std::size_t mask = 0; mask < values.size(); ++mask)
    {
        auto cell = base;
        auto delta = p;
        for (std::size_t i = 0; i < N; ++i)
            if (mask & (std::size_t{1} << i)) { ++cell[i]; delta[i] -= 1; }
        values[mask] = Gradient(Hash(seed, cell), delta);
    }
    std::size_t count = values.size();
    for (double axis : p)
    {
        count /= 2;
        const double t = SmootherStep(axis);
        for (std::size_t j = 0; j < count; ++j)
            values[j] = Lerp(values[2*j], values[2*j+1], t);
    }
    return Clamp(values[0] * (N == 2 ? 1.4142135623730951 : 1.1547005383792515), -1.0, 1.0);
}

template<std::size_t N>
double SimplexNoise(Seed seed, Point<N> p) noexcept
{
    constexpr double skew = N == 2 ? 0.3660254037844386468 : 1.0/3;
    constexpr double unskew = N == 2 ? 0.2113248654051871177 : 1.0/6;
    double sum = 0;
    for (double x : p) sum += x;
    for (double& x : p) x += sum * skew;
    auto cell = Split(p);

    // Sort the fractional skew coordinates to choose one triangle/tetrahedron.
    // Subtract the common offset locally to preserve precision far from zero.
    std::array<std::size_t, N> order{};
    double offset = 0;
    for (std::size_t i = 0; i < N; ++i)
    {
        offset += p[i] * unskew;
        std::size_t j = i;
        while (j && p[order[j-1]] < p[i]) { order[j] = order[j-1]; --j; }
        order[j] = i;
    }

    double value = 0;
    for (std::size_t vertex = 0; vertex <= N; ++vertex)
    {
        Point<N> delta;
        double weight = 0.5;
        for (std::size_t i = 0; i < N; ++i)
        {
            delta[i] = p[i] - offset;
            weight -= delta[i] * delta[i];
        }
        if (weight > 0)
        {
            weight *= weight;
            value += weight * weight * Gradient(Hash(seed, cell), delta);
        }
        if (vertex == N) break;
        ++cell[order[vertex]];
        p[order[vertex]] -= 1;
        offset -= unskew;
    }
    return Clamp(value * (N == 2 ? 98.0 : 71.0), -1.0, 1.0);
}

template<std::size_t N>
WorleySample Cellular(Seed seed, Point<N> p) noexcept
{
    if (!InRange(p)) return {invalid, invalid, 0};
    const auto base = Split(p);
    WorleySample best{4, 4, 0};
    // The containing cell and the cell across the closest face both have
    // a feature within sqrt(N). Beyond two cells the minimum distance is 2.
    constexpr int offsets[]{0, -1, 1, -2, 2};
    for (int z : offsets)
    {
        if constexpr (N == 2) if (z != 0) break;
        for (int y : offsets)
        for (int x : offsets)
        {
            const int step[]{x, y, z};
            auto cell = base;
            double lower = 0;
            for (std::size_t i = 0; i < N; ++i)
            {
                cell[i] += step[i];
                const double d = step[i] - p[i];
                const double gap = std::max({d, -1-d, 0.0});
                lower += gap * gap;
            }
            if (lower > best.f2) continue;
            const Seed id = Hash(seed, cell);
            double squared = 0;
            for (std::size_t i = 0; i < N; ++i)
            {
                const double jitter = (double((id >> (21*i)) & 0x1fffff) + 0.5) * 0x1p-21;
                const double d = step[i] - p[i] + jitter;
                squared += d * d;
            }
            if (squared < best.f1 || (squared == best.f1 && id < best.cellId))
                best = {squared, best.f1, id};
            else if (squared < best.f2)
                best.f2 = squared;
        }
    }
    return {std::sqrt(best.f1), std::sqrt(best.f2), best.cellId};
}

bool CanSample(const FractalNoise& f, double bound) noexcept
{
    if (f.basis < NoiseBasis::Perlin || f.basis > NoiseBasis::WorleyEdges ||
        f.mode < FractalMode::FBm || f.mode > FractalMode::Turbulence ||
        f.octaves < 1 || f.octaves > 16 || !(f.frequency > 0) ||
        !std::isfinite(f.lacunarity) || f.lacunarity < 1 ||
        !(f.gain >= 0 && f.gain <= 1) || !std::isfinite(f.warpStrength) ||
        !(f.warpFrequency > 0) || !std::isfinite(f.warpFrequency)) return false;
    if (f.warpStrength != 0 && !(bound * f.warpFrequency <= limit)) return false;
    double frequency = f.frequency;
    for (int i = 1; i < f.octaves && f.gain != 0; ++i) frequency *= f.lacunarity;
    return (bound + std::abs(f.warpStrength)) * frequency <= limit;
}

template<std::size_t N>
Point<N> Scale(Point<N> p, double factor) noexcept
{
    for (double& x : p) x *= factor;
    return p;
}

template<std::size_t N>
double Evaluate(const FractalNoise& f, Point<N> p) noexcept
{
    if (f.warpStrength != 0)
    {
        const auto source = Scale(p, f.warpFrequency);
        for (std::size_t i = 0; i < N; ++i)
            p[i] += f.warpStrength * SimplexNoise(f.seed - stream * (i+1), source);
    }

    double sum = 0, weights = 0, amplitude = 1, frequency = f.frequency;
    for (int i = 0; i < f.octaves && amplitude > 0; ++i)
    {
        const auto q = Scale(p, frequency);
        const Seed seed = f.seed + stream * static_cast<Seed>(i);
        double value;
        switch (f.basis)
        {
        case NoiseBasis::Perlin: value = GradientNoise(seed, q); break;
        case NoiseBasis::Simplex: value = SimplexNoise(seed, q); break;
        default:
        {
            const auto cell = Cellular(seed, q);
            const double scale = 2 / std::sqrt(double(N));
            value = f.basis == NoiseBasis::Worley ? 1 - scale * cell.f1
                                                  : scale * (cell.f2 - cell.f1) - 1;
            break;
        }
        }
        if (f.mode == FractalMode::Ridged) value = 1 - std::abs(value);
        if (f.mode == FractalMode::Turbulence) value = std::abs(value);
        sum += amplitude * value;
        weights += amplitude;
        amplitude *= f.gain;
        if (i+1 < f.octaves && amplitude > 0) frequency *= f.lacunarity;
    }
    return Clamp(sum / weights, -1.0, 1.0);
}
} // namespace

double Noise::Perlin(double x, double y) const noexcept
{
    const std::array p{x, y};
    return InRange(p) ? GradientNoise(seed, p) : invalid;
}

double Noise::Perlin(double x, double y, double z) const noexcept
{
    const std::array p{x, y, z};
    return InRange(p) ? GradientNoise(seed, p) : invalid;
}

double Noise::Simplex(double x, double y) const noexcept
{
    const std::array p{x, y};
    return InRange(p) ? SimplexNoise(seed, p) : invalid;
}

double Noise::Simplex(double x, double y, double z) const noexcept
{
    const std::array p{x, y, z};
    return InRange(p) ? SimplexNoise(seed, p) : invalid;
}

WorleySample Noise::Worley(double x, double y) const noexcept
{
    return Cellular(seed, std::array{x, y});
}

WorleySample Noise::Worley(double x, double y, double z) const noexcept
{
    return Cellular(seed, std::array{x, y, z});
}

double FractalNoise::Sample(double x, double y) const noexcept
{
    if (!std::isfinite(x) || !std::isfinite(y) ||
        !CanSample(*this, std::max(std::abs(x), std::abs(y)))) return invalid;
    return Evaluate(*this, std::array{x, y});
}

double FractalNoise::Sample(double x, double y, double z) const noexcept
{
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !CanSample(*this, std::max({std::abs(x), std::abs(y), std::abs(z)}))) return invalid;
    return Evaluate(*this, std::array{x, y, z});
}

bool GenerateTerrain(const FractalNoise& field, const TerrainGrid& grid,
                     std::span<float> heights, std::span<Vec3> normals) noexcept
{
    const auto [firstX, firstZ, width, depth, spacing, base, scale] = grid;
    if (!width || !depth || width > heights.size() / depth || width * depth != heights.size() ||
        !(spacing > 0) || !std::isfinite(spacing) ||
        !(std::abs(double(base)) + std::abs(double(scale)) <= std::numeric_limits<float>::max()))
        return false;
    if (!normals.empty())
    {
        const std::less<const void*> before;
        if (normals.size() != heights.size() ||
            (before(heights.data(), normals.data() + normals.size()) &&
             before(normals.data(), heights.data() + heights.size()))) return false;
    }

    // Check all sample indices including the halo before adding signed offsets.
    constexpr Index maxIndex = Index{1} << 52;
    const Index halo = normals.empty() ? 0 : 1;
    const auto valid = [halo](Index first, std::size_t count) {
        return first >= -maxIndex + halo && first <= maxIndex - halo &&
               count - 1 <= static_cast<std::uint64_t>(maxIndex - halo - first);
    };
    if (!valid(firstX, width) || !valid(firstZ, depth)) return false;
    const Index w = static_cast<Index>(width), d = static_cast<Index>(depth);
    const auto bound = std::max({std::abs(firstX), std::abs(firstZ),
                                 std::abs(firstX + w - 1), std::abs(firstZ + d - 1)});
    if (!CanSample(field, double(bound + halo) * spacing)) return false;

    const auto sample = [&](Index x, Index z) {
        const std::array p{double(firstX + x) * spacing, double(firstZ + z) * spacing};
        return float(base + scale * Evaluate(field, p));
    };
    const auto index = [width](Index x, Index z) {
        return static_cast<std::size_t>(z) * width + static_cast<std::size_t>(x);
    };
    for (Index z = 0; z < d; ++z)
        for (Index x = 0; x < w; ++x)
            heights[index(x,z)] = sample(x,z);

    if (normals.empty()) return true;
    const auto height = [&](Index x, Index z) -> double {
        return x < 0 || x >= w || z < 0 || z >= d ? sample(x,z) : heights[index(x,z)];
    };
    for (Index z = 0; z < d; ++z)
    for (Index x = 0; x < w; ++x)
    {
        const double nx = (height(x-1,z) - height(x+1,z)) * 0.5;
        const double nz = (height(x,z-1) - height(x,z+1)) * 0.5;
        const double length = std::hypot(nx, spacing, nz);
        normals[index(x,z)] = {float(nx/length), float(spacing/length), float(nz/length)};
    }
    return true;
}
} // namespace SagaEngine::Math
