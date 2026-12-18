// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneConstants.h
/// @brief CPU mirrors of the scene shader constant buffers.
///
/// The HLSL declarations live in DiligentShaders.inl (kSceneCommonHLSL).
/// Every member here is a float4 or float4x4 so the layout is identical
/// under HLSL packing and std140; the static_asserts pin the sizes so a
/// change on one side fails the build instead of corrupting a frame.
///
///   FrameCB  — written once per Submit (camera, lights, environment).
///   ObjectCB — written once per draw (transform, material parameters).
///   BoneCB   — written once per skinned draw (bone palette).

#pragma once

#include "SagaEngine/Render/Scene/RenderView.h"

#include <cstddef>
#include <cstdint>

namespace SagaEngine::Render::Backend
{

inline constexpr std::uint32_t kSceneMaxLocalLights =
    static_cast<std::uint32_t>(Scene::kMaxLocalLightsPerView);
inline constexpr std::uint32_t kSceneMaxBones = Scene::kMaxBonesPerDraw;

struct alignas(16) GpuFloat4
{
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;
};

struct alignas(16) GpuFloat4x4
{
    float m[16]{};
};

struct GpuLocalLight
{
    GpuFloat4 positionRange;      ///< xyz position, w range
    GpuFloat4 colorIntensity;     ///< rgb colour, w intensity
    GpuFloat4 directionType;      ///< xyz spot direction, w 0 = point, 1 = spot
    GpuFloat4 cone;               ///< x inner cos, y outer cos
};

struct GpuFrameConstants
{
    GpuFloat4x4 viewProj;
    GpuFloat4x4 invViewProj;
    GpuFloat4x4 lightViewProj;
    GpuFloat4   cameraPosition;   ///< xyz
    GpuFloat4   lightDirection;   ///< xyz ray direction, w directional enabled
    GpuFloat4   lightColor;       ///< rgb, w intensity
    GpuFloat4   ambientColor;     ///< rgb, w intensity (flat ambient)
    GpuFloat4   hemisphereSky;    ///< rgb, w enabled
    GpuFloat4   hemisphereGround; ///< rgb, w intensity
    GpuFloat4   shadowParams;     ///< x depth bias, y normal offset (m), z inv res, w pcf radius
    GpuFloat4   fogColor;         ///< rgb, w enabled
    GpuFloat4   fogParams;        ///< x density, y height falloff, z base height, w start
    GpuFloat4   fogParams2;       ///< x max opacity
    GpuFloat4   skyZenith;        ///< rgb, w enabled
    GpuFloat4   skyHorizon;       ///< rgb, w sun disk cos
    GpuFloat4   skyGround;        ///< rgb, w sun disk intensity
    GpuFloat4   postParams;       ///< x exposure, y tone mapper, z hdr target active
    GpuFloat4   lightCounts;      ///< x local light count, y environment mips
    GpuFloat4   probeBoxMin;      ///< xyz, w probe on
    GpuFloat4   probeBoxMax;      ///< xyz, w probe specular mips
    GpuFloat4   probePosition;    ///< xyz, w blend distance past the box
    GpuLocalLight localLights[kSceneMaxLocalLights];
};

/// Shading model ids written to ObjectCB::flags.x.
inline constexpr float kShaderModelUnlit      = 0.0f;
inline constexpr float kShaderModelLitDiffuse = 1.0f;
inline constexpr float kShaderModelLitPBR     = 2.0f;

/// Texture presence bits written to ObjectCB::flags.w.
inline constexpr std::uint32_t kObjectHasNormalMap   = 1u << 0;
inline constexpr std::uint32_t kObjectHasMRAMap      = 1u << 1;
inline constexpr std::uint32_t kObjectHasEmissiveMap = 1u << 2;

struct GpuObjectConstants
{
    GpuFloat4x4 model;
    GpuFloat4   normalRow0;
    GpuFloat4   normalRow1;
    GpuFloat4   normalRow2;
    GpuFloat4   baseColor;        ///< material base colour * draw tint
    GpuFloat4   emissive;         ///< rgb premultiplied by intensity
    GpuFloat4   material;         ///< x metallic, y roughness, z normal scale, w alpha cutoff
    GpuFloat4   flags;            ///< x shading model, y sample shadows, z alpha test, w texture bits
};

struct GpuBoneConstants
{
    GpuFloat4x4 bones[kSceneMaxBones];
};

static_assert(sizeof(GpuLocalLight) == 64);
static_assert(sizeof(GpuFrameConstants) ==
              3 * 64 + 18 * 16 + kSceneMaxLocalLights * sizeof(GpuLocalLight));
static_assert(sizeof(GpuObjectConstants) == 64 + 7 * 16);
static_assert(sizeof(GpuBoneConstants) == kSceneMaxBones * 64);

} // namespace SagaEngine::Render::Backend
