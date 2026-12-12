// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Geometry3.h"
#include "SagaEngine/Math/Mat4.h"
#include <cstdint>
#include <span>

namespace SagaEngine::Math
{
enum class BatchBackend { Auto, Scalar, SSE2, AVX2, Neon };

/// Widest available backend for this build and CPU, cached on first use.
[[nodiscard]] BatchBackend NativeBatchBackend() noexcept;
[[nodiscard]] bool BatchBackendAvailable(BatchBackend backend) noexcept;
[[nodiscard]] const char* BatchBackendName(BatchBackend backend) noexcept;

/// Separate coordinate arrays, no padding or special alignment required.
struct Batch3
{
    std::span<const float> x, y, z;
};

struct BatchOutput3
{
    std::span<float> x, y, z;
};

/// All arrays must have equal lengths. Inputs must be finite. Output arrays
/// must be disjoint from each other and the inputs, except that a transform
/// may overwrite its own x/y/z arrays in place. Invalid spans or unavailable
/// backends return false without writing. Empty batches are valid.
[[nodiscard]] bool DotBatch(Batch3 a, Batch3 b, std::span<float> output,
                            BatchBackend backend = BatchBackend::Auto) noexcept;

/// Squared distances to one ordered box. Retains the original five-argument API.
[[nodiscard]] bool DistanceSquaredBatch(Aabb3 box, Batch3 points, std::span<float> output,
                                        BatchBackend backend = BatchBackend::Auto) noexcept;

[[nodiscard]] inline bool DistanceSquaredBatch(Aabb3 box, std::span<const float> x,
    std::span<const float> y, std::span<const float> z, std::span<float> output) noexcept
{
    return DistanceSquaredBatch(box, {x, y, z}, output);
}

/// One flag per sphere, 1 for touching/overlapping and 0 for a miss.
/// Non-negative radii and finite, representable squared distances are assumed.
[[nodiscard]] bool OverlapSpheresBatch(Aabb3 box, Batch3 centres, std::span<const float> radii,
    std::span<std::uint32_t> flags, BatchBackend backend = BatchBackend::Auto) noexcept;

/// Affine transforms matching Mat4::TransformPoint (w=1) and TransformDirection (w=0).
[[nodiscard]] bool TransformPointsBatch(const Mat4& matrix, Batch3 points, BatchOutput3 output,
                                         BatchBackend backend = BatchBackend::Auto) noexcept;
[[nodiscard]] bool TransformDirectionsBatch(const Mat4& matrix, Batch3 directions, BatchOutput3 output,
                                             BatchBackend backend = BatchBackend::Auto) noexcept;
} // namespace SagaEngine::Math
