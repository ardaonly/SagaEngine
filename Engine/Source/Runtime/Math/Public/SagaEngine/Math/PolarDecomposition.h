// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEngine/Math/Mat3x4.h"
#include <optional>

namespace SagaEngine::Math
{
/// Right polar decomposition A = Q * S, acting on column vectors.
/// Q includes any reflection. S is symmetric positive definite, with
/// off-diagonal terms for shear. Its eigenvalues are the principal stretches.
struct PolarDecomposition
{
    Mat3 orthogonal{};
    Mat3 stretch{};
    Vec3 principalStretches{1,1,1}; ///< Descending, independent of the local axes.
    Vec3 reflectionAxis{}; ///< Unit input-space axis of least stretch, or zero.

    [[nodiscard]] bool IsMirrored() const noexcept { return reflectionAxis != Vec3{}; }
    [[nodiscard]] Mat3 Recompose() const noexcept { return orthogonal * stretch; }

    /// Nearest proper rotation in Frobenius norm. For a reflection this removes
    /// the mirror along a least-stretched axis. Ties need not give a unique
    /// rotation. Use Recompose() to retain the reflection and shear.
    [[nodiscard]] Quat ClosestRotation() const noexcept;
};

struct AffinePolarDecomposition
{
    PolarDecomposition linear{};
    Vec3 position{};
    [[nodiscard]] Mat3x4 Recompose() const noexcept { return {linear.Recompose(), position}; }
};

/// Reject non-finite or unrepresentable factors, non-convergence, and singular
/// values at or below 8 * float epsilon times the largest singular value.
/// There is no absolute cutoff in world units.
[[nodiscard]] std::optional<PolarDecomposition> TryPolarDecompose(const Mat3& matrix) noexcept;
[[nodiscard]] std::optional<AffinePolarDecomposition> TryPolarDecompose(const Mat3x4& matrix) noexcept;
/// Only the evaluated axes participate, independently of authored orientation.
[[nodiscard]] std::optional<AffinePolarDecomposition> TryPolarDecompose(const AffineTransform& world) noexcept;
/// Reject projective matrices, including a noncanonical last row.
[[nodiscard]] std::optional<AffinePolarDecomposition> TryPolarDecompose(const Mat4& matrix) noexcept;
} // namespace SagaEngine::Math
