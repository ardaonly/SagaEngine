// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneConstants.h
/// @brief CPU mirrors of the scene shader constant buffers.
///
/// The HLSL declarations live in DiligentShaders.inl (kSceneCommonHLSL).
/// Every member here is a float4 or float4x4 so the layout is identical
/// under HLSL packing and std140; the static_asserts pin the sizes so a
/// change on one side fails the build instead of corrupting a frame.
///
///   frame  — set once per pass (camera, lights, shadows, environment).
///   object — set once per draw (transform, material parameters).
///   bones  — set once per skinned draw (bone palette).

#pragma once

#include "SagaEngine/Render/Scene/RenderView.h"

#include <cstddef>
#include <cstdint>

namespace SagaEngine::Render::Backend
{

inline constexpr std::uint32_t kSceneMaxLocalLights =
    static_cast<std::uint32_t>(Scene::kMaxLocalLightsPerView);
inline constexpr std::uint32_t kSceneMaxBones = Scene::kMaxBonesPerDraw;
inline constexpr std::uint32_t kSceneMaxShadowCascades = 4;
/// Layers of the local shadow map: six point lights' six sides.
inline constexpr std::uint32_t kSceneMaxLocalShadowLayers = 36;

/// Decals a view draws at most, and the pictures kept for them at once.
inline constexpr std::uint32_t kSceneMaxDecals = 128;
inline constexpr std::uint32_t kSceneDecalPictures = 16;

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

struct GpuFrameConstants
{
    GpuFloat4x4 viewProj;
    GpuFloat4x4 invViewProj;
    GpuFloat4x4 prevViewProj;                             ///< Last frame's, without its jitter.
    GpuFloat4x4 unjitteredViewProj;                       ///< This frame's, without its jitter.
    GpuFloat4x4 cascadeViewProj[kSceneMaxShadowCascades]; ///< Light view-projection of each cascade.
    GpuFloat4   cameraPosition;   ///< xyz
    GpuFloat4   lightDirection;   ///< xyz ray direction, w directional enabled
    GpuFloat4   lightColor;       ///< rgb, w intensity
    GpuFloat4   ambientColor;     ///< rgb, w intensity (flat ambient)
    GpuFloat4   hemisphereSky;    ///< rgb, w enabled
    GpuFloat4   hemisphereGround; ///< rgb, w intensity
    GpuFloat4   shadowParams;     ///< x cascade blend band, z inv res, w pcf radius
    GpuFloat4   fogColor;         ///< rgb, w enabled
    GpuFloat4   fogParams;        ///< x density, y height falloff, z base height, w start
    GpuFloat4   fogParams2;       ///< x max opacity
    GpuFloat4   skyZenith;        ///< rgb, w enabled
    GpuFloat4   skyHorizon;       ///< rgb, w sun disk cos
    GpuFloat4   skyGround;        ///< rgb, w sun disk intensity
    GpuFloat4   postParams;       ///< x exposure, y tone mapper, z hdr target active
    GpuFloat4
        lightCounts; ///< x local light count, y environment mips, z GTAO scale, w contact shadow scale (0 off)
    GpuFloat4   probeBoxMin;      ///< xyz, w probe on
    GpuFloat4   probeBoxMax;      ///< xyz, w probe specular mips
    GpuFloat4   probePosition;    ///< xyz, w blend distance past the box
    GpuFloat4   cameraForward;    ///< xyz view direction, w shadow cascade count
    GpuFloat4   cascadeSplits;    ///< far view depth of each cascade
    GpuFloat4   cascadeDepthBias; ///< each cascade's depth bias
    GpuFloat4   cascadeNormalOffset; ///< each cascade's normal offset (m)
    /// Where a pixel finds its local lights: x tiles across, y tiles down,
    /// z depth slices, w 1 when the clusters were made (otherwise every
    /// light is tried); then the near plane, slices per log of depth and the
    /// target's size in pixels.
    GpuFloat4 clusterGrid;
    GpuFloat4 clusterDepth;
    /// The irradiance volume: its box (w of the first 1 when its probes are
    /// read, w of the second the blend distance past it), and the probes
    /// along each side (w how far a lookup moves off the surface, in
    /// metres).
    GpuFloat4 irradianceBoxMin;
    GpuFloat4 irradianceBoxMax;
    GpuFloat4 irradianceGrid;
    /// x the view's decals, y 1 when their pictures are bound.
    GpuFloat4 decals;
};

/// Shading model ids written to ObjectCB::flags.x.
inline constexpr float kShaderModelUnlit      = 0.0f;
inline constexpr float kShaderModelLitDiffuse = 1.0f;
inline constexpr float kShaderModelLitPBR     = 2.0f;

/// Texture presence bits written to ObjectCB::flags.w.
inline constexpr std::uint32_t kObjectHasNormalMap   = 1u << 0;
inline constexpr std::uint32_t kObjectHasMRAMap      = 1u << 1;
inline constexpr std::uint32_t kObjectHasEmissiveMap = 1u << 2;
/// Not a texture: the draw takes the shadows of the local lights.
inline constexpr std::uint32_t kObjectReceivesLocalShadows = 1u << 3;
/// Not a texture: the view's decals are laid over the draw.
inline constexpr std::uint32_t kObjectReceivesDecals = 1u << 4;

struct GpuObjectConstants
{
    GpuFloat4x4 model;
    GpuFloat4x4 prevModel; ///< Where the object was last frame.
    GpuFloat4   normalRow0;
    GpuFloat4   normalRow1;
    GpuFloat4   normalRow2;
    GpuFloat4   baseColor;        ///< material base colour * draw tint
    GpuFloat4   emissive;         ///< rgb premultiplied by intensity
    GpuFloat4   material;         ///< x metallic, y roughness, z normal scale, w alpha cutoff
    GpuFloat4   flags;            ///< x shading model, y sample shadows, z alpha test, w texture bits
    GpuFloat4 clearCoat;          ///< x coat (0 none), y its roughness
};

struct GpuBoneConstants
{
    GpuFloat4x4 bones[kSceneMaxBones];
};

/// One draw's own part of GpuObjectConstants, for a call that draws many
/// draws of one mesh at once; the rest of the object constants are the
/// same for all of them.
struct GpuInstanceConstants
{
    GpuFloat4x4 model;
    GpuFloat4x4 prevModel;
    GpuFloat4 normalRow0;
    GpuFloat4 normalRow1;
    GpuFloat4 normalRow2;
};

/// One particle emitter's constants, the same for its update and its draw
/// (cbuffer SagaConstants1 of DiligentParticleShaders.inl).
struct GpuParticleConstants
{
    GpuFloat4 position;     ///< xyz, w time
    GpuFloat4 direction;    ///< xyz, w cone half angle
    GpuFloat4 timing;       ///< x rate, y slots, z lifetime, w variance
    GpuFloat4 motion;       ///< x speed, y drag, z start size, w end size
    GpuFloat4 acceleration; ///< xyz, w lit
    GpuFloat4 startColor;
    GpuFloat4 endColor;
    GpuFloat4 slots; ///< x first slot, y reset, z seed, w duration
    GpuFloat4 blend; ///< x additive, y has a texture
    GpuFloat4 cameraRight;
    GpuFloat4 cameraUp;
};
static_assert(sizeof(GpuParticleConstants) == 11 * 16);

/// The most particles one emitter keeps.
inline constexpr std::uint32_t kSceneMaxParticlesPerEmitter = 16384u;

/// The most draws a scene call draws at once.
inline constexpr std::uint32_t kSceneInstancesPerDraw = 40u;

/// Mirrors cbuffer SagaConstants42 of the instanced scene vertex shaders.
struct GpuInstanceBatch
{
    GpuInstanceConstants instances[kSceneInstancesPerDraw];
};

static_assert(sizeof(GpuFrameConstants) == (4 + kSceneMaxShadowCascades) * 64 + 28 * 16);
static_assert(sizeof(GpuInstanceConstants) == 2 * 64 + 3 * 16);
static_assert(sizeof(GpuObjectConstants) == 2 * 64 + 8 * 16);
static_assert(sizeof(GpuBoneConstants) == kSceneMaxBones * 64);

} // namespace SagaEngine::Render::Backend
