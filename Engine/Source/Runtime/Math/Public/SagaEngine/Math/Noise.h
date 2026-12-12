// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Vec3.h"
#include <cstddef>
#include <cstdint>
#include <span>

namespace SagaEngine::Math
{
struct WorleySample
{
    double f1, f2;        ///< Euclidean distances to the nearest two feature points.
    std::uint64_t cellId; ///< Hash of the nearest cell. Not a unique identifier.
};

/// Stateless, random-access lattice noise. Coordinates are in lattice units.
/// Perlin and Simplex return [-1,1]. Non-finite coordinates or magnitudes
/// above 2^40 produce NaN (both distances NaN and id zero for Worley).
struct Noise
{
    std::uint64_t seed{};

    [[nodiscard]] double Perlin(double x, double y) const noexcept;
    [[nodiscard]] double Perlin(double x, double y, double z) const noexcept;
    [[nodiscard]] double Simplex(double x, double y) const noexcept;
    [[nodiscard]] double Simplex(double x, double y, double z) const noexcept;
    [[nodiscard]] WorleySample Worley(double x, double y) const noexcept;
    [[nodiscard]] WorleySample Worley(double x, double y, double z) const noexcept;
};

enum class NoiseBasis { Perlin, Simplex, Worley, WorleyEdges };
enum class FractalMode { FBm, Ridged, Turbulence };

/// Normalized sum of independently seeded octaves. Worley maps F1 to
/// 1 - 2*F1/sqrt(dimension). WorleyEdges maps F2-F1 to [-1,1], dark at edges.
/// FBm is signed [-1,1]. Ridged uses 1-abs(n), Turbulence abs(n), both [0,1].
/// Warp adds one independently seeded Simplex displacement per axis before
/// sampling. Strength is measured in world units, frequencies in cycles/unit.
struct FractalNoise
{
    std::uint64_t seed{};
    NoiseBasis basis = NoiseBasis::Simplex;
    FractalMode mode = FractalMode::FBm;
    int octaves = 5;           ///< 1..16
    double frequency = 0.01;   ///< Positive
    double lacunarity = 2;     ///< Frequency multiplier >= 1
    double gain = 0.5;         ///< Amplitude multiplier in [0,1]
    double warpStrength = 0;   ///< Zero disables warping
    double warpFrequency = 0.005; ///< Positive even when warp is disabled

    /// Invalid settings or out-of-range lattice coordinates produce NaN.
    [[nodiscard]] double Sample(double x, double y) const noexcept;
    [[nodiscard]] double Sample(double x, double y, double z) const noexcept;
};

struct TerrainGrid
{
    std::int64_t firstX{}, firstZ{}; ///< Global sample indices, not chunk indices.
    std::size_t width{}, depth{};    ///< Vertex counts including shared edges.
    double spacing = 1;
    float baseHeight = 0, heightScale = 1;
};

/// Writes row-major heights at (indexX * spacing, indexZ * spacing), X fastest.
/// Example: adjacent 65x65 tiles start at (0,0) and (64,0). Optional Y-up unit
/// normals use central differences including samples outside the tile, so
/// shared edges agree. Use disjoint spans of width*depth elements. No allocations.
/// Requires positive spacing and indices within +/-2^52 including the normal halo.
/// Invalid settings, bounds or span sizes return false before any output is written.
[[nodiscard]] bool GenerateTerrain(const FractalNoise& field, const TerrainGrid& grid,
                                   std::span<float> heights, std::span<Vec3> normals = {}) noexcept;
} // namespace SagaEngine::Math
