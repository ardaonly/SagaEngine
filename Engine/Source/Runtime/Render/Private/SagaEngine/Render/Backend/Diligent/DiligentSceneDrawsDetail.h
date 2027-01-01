// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneDrawsDetail.h
/// @brief The shader slots and pipeline helpers the DiligentScene*Draws.cpp
///        files share. Private to them.

#pragma once

#include "SagaEngine/Core/Profiling/ProfilerMacros.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h"
#include "SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <memory>
#include <string>

namespace SagaEngine::Render::Backend::DiligentSceneDrawsDetail
{

// Binding slots. The shaders read the constants as SagaConstants0 to 2 and
// texture i of SceneTextureInputs as SagaTexture(3 + 2i), with its sampler
// in the next slot (DiligentShaders.inl).
constexpr std::uint32_t kFrameSlot = 0u;
constexpr std::uint32_t kObjectSlot = 1u;
constexpr std::uint32_t kBonesSlot = 2u;
constexpr std::uint32_t kFirstTextureSlot = 3u;

/// The material's own textures come first and may be missing: the adapter
/// binds its white texture in their place. The shadow map, the environment
/// cubes, the two visibilities, the fog's grid, the local lights with their
/// clusters and the decals' pictures are always bound, as real maps or
/// fallbacks. The
/// visibilities and the lights are read texel by texel, without a sampler.
constexpr std::size_t kMaterialTextureCount = 4u;

constexpr std::size_t kAmbientOcclusionInput = 9u;
constexpr std::size_t kContactShadowInput = 10u;

constexpr std::size_t kLocalLightDataInput = 12u;
constexpr std::size_t kLocalLightClusterInput = 13u;

[[nodiscard]] inline constexpr bool ReadWithoutSampler(std::size_t input) noexcept
{
    return input == kAmbientOcclusionInput || input == kContactShadowInput ||
           input == kLocalLightDataInput || input == kLocalLightClusterInput;
}

// The sky reads the fog's grid in slot 1 with its sampler in slot 2.
constexpr std::uint32_t kSkyFogSlot = 1u;
constexpr std::uint32_t kSkyFogSamplerSlot = 2u;

[[nodiscard]] inline constexpr std::uint32_t TextureSlot(std::size_t input) noexcept
{
    return kFirstTextureSlot + 2u * static_cast<std::uint32_t>(input);
}

// Last frame's bones follow the textures; the skinned motion vertex shader
// reads them as SagaConstants41.
constexpr std::uint32_t kPrevBonesSlot = TextureSlot(kSceneTextureCount);

// A batch's instances come next; the instanced vertex shaders read them as
// SagaConstants42.
constexpr std::uint32_t kInstancesSlot = kPrevBonesSlot + 1u;

[[nodiscard]] inline constexpr std::uint32_t SamplerSlot(std::size_t input) noexcept
{
    return TextureSlot(input) + 1u;
}

// Stable ids follow the slots, so a set and its layout agree by either.
[[nodiscard]] inline constexpr Gfx::GraphicsBindingStableId StableId(std::uint32_t slot) noexcept
{
    return slot + 1u;
}

inline void Store(GpuFloat4x4& dst, const ::SagaEngine::Math::Mat4& src) noexcept
{
    std::memcpy(dst.m, src.Data(), sizeof(dst.m));
}

} // namespace SagaEngine::Render::Backend::DiligentSceneDrawsDetail
