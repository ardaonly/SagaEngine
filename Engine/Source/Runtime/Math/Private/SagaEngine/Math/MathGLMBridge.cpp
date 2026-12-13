// SPDX-License-Identifier: MPL-2.0
/// @file MathGLMBridge.cpp
/// @brief Out-of-line helpers for the MathGLMBridge header.
///
/// Only the Transform → glm::mat4 convenience lives here; everything else
/// in MathGLMBridge.h is inline.  Keeping this .cpp around gives the
/// Math module a single translation unit where GLM actually compiles,
/// which is the canonical place to run a static_assert sanity check that
/// the two sides agree on layout.

#include "SagaEngine/Math/MathGLMBridge.h"

#include <type_traits>

namespace SagaEngine::Math::GlmBridge
{

// ─── Layout sanity ───────────────────────────────────────────────────────────
//
// If these ever fail, a GLM upgrade has changed the struct layout out from
// under us and every ToGlm/FromGlm call becomes a subtle bug.  Better to
// break the build loudly than to ship a silent corruption.

static_assert(sizeof(glm::vec3) == sizeof(Vec3),
              "glm::vec3 / Vec3 size mismatch — GLM layout changed");

static_assert(sizeof(glm::quat) == sizeof(Quat),
              "glm::quat / Quat size mismatch — GLM layout changed");

static_assert(sizeof(glm::mat4) == sizeof(Mat4),
              "glm::mat4 / Mat4 size mismatch — GLM layout changed");

static_assert(std::is_standard_layout_v<Vec3>,
              "Vec3 must be standard-layout for GLM bridge to be zero-cost");
static_assert(std::is_standard_layout_v<Quat>,
              "Quat must be standard-layout for GLM bridge to be zero-cost");
static_assert(std::is_standard_layout_v<Mat4>,
              "Mat4 must be standard-layout for GLM bridge to be zero-cost");

// ─── Transform → glm::mat4 fast path ─────────────────────────────────────────

glm::mat4 ToGlm(const Transform& xf) noexcept
{
    return ToGlm(Mat4::FromTransform(xf));
}

} // namespace SagaEngine::Math::GlmBridge
