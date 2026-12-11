// SPDX-License-Identifier: MPL-2.0
/// @file DiligentPipelineCache.h
/// @brief Private Diligent graphics PSO cache for the scene renderer.
///
/// Every scene pipeline is described by one ScenePipelineKey and built by
/// one function, so a new pass or render state is a new key field plus a
/// branch in BuildScenePipeline instead of another copied PSO factory.

#pragma once

#include "SagaEngine/Render/Materials/Material.h"

#include "GraphicsTypes.h"
#include "RefCntAutoPtr.hpp"

#include <cstdint>
#include <functional>
#include <unordered_map>

namespace Diligent
{
struct IBuffer;
struct IPipelineState;
struct IRenderDevice;
struct IShader;
struct IShaderResourceBinding;
} // namespace Diligent

namespace SagaEngine::Render::Backend
{

enum class ScenePass : std::uint8_t
{
    Main        = 0,  ///< Colour + depth into the view target.
    ShadowDepth = 1,  ///< Depth only into the directional shadow map.
};

struct ScenePipelineKey
{
    ScenePass                pass        = ScenePass::Main;
    bool                     skinned     = false;
    std::uint8_t             cullMode    = 0;  ///< MaterialCullMode
    std::uint8_t             renderQueue = 0;  ///< MaterialRenderQueue
    bool                     writesDepth = true;
    Diligent::TEXTURE_FORMAT colorFormat = Diligent::TEX_FORMAT_UNKNOWN;
    Diligent::TEXTURE_FORMAT depthFormat = Diligent::TEX_FORMAT_UNKNOWN;

    bool operator==(const ScenePipelineKey&) const = default;
};

struct ScenePipelineKeyHash
{
    std::size_t operator()(const ScenePipelineKey& key) const noexcept
    {
        std::size_t h = static_cast<std::size_t>(key.pass);
        h = h * 31u + static_cast<std::size_t>(key.skinned);
        h = h * 31u + key.cullMode;
        h = h * 31u + key.renderQueue;
        h = h * 31u + static_cast<std::size_t>(key.writesDepth);
        h = h * 131u + static_cast<std::size_t>(key.colorFormat);
        h = h * 131u + static_cast<std::size_t>(key.depthFormat);
        return h;
    }
};

/// Compiled scene shaders. Depth variants project with the light matrix.
struct SceneShaderSet
{
    Diligent::IShader* staticVS       = nullptr;
    Diligent::IShader* skinnedVS      = nullptr;
    Diligent::IShader* scenePS        = nullptr;
    Diligent::IShader* depthVS        = nullptr;
    Diligent::IShader* skinnedDepthVS = nullptr;
    Diligent::IShader* shadowAlphaPS  = nullptr;
};

struct SceneConstantBuffers
{
    Diligent::IBuffer* frame  = nullptr;
    Diligent::IBuffer* object = nullptr;
    Diligent::IBuffer* bones  = nullptr;
};

/// A cached pipeline plus one binding for passes that do not use
/// per-material bindings (shadow depth).
struct ScenePipeline
{
    Diligent::RefCntAutoPtr<Diligent::IPipelineState>         pso;
    Diligent::RefCntAutoPtr<Diligent::IShaderResourceBinding> sharedSrb;
};

using ScenePipelineCache =
    std::unordered_map<ScenePipelineKey, ScenePipeline, ScenePipelineKeyHash>;

/// Returns the cached pipeline for `key`, building it on first use.
/// Returns nullptr when creation fails (the failure is logged once per key).
const ScenePipeline* FindOrCreateScenePipeline(
    ScenePipelineCache& cache,
    Diligent::IRenderDevice& device,
    const SceneShaderSet& shaders,
    const SceneConstantBuffers& buffers,
    const ScenePipelineKey& key);

enum class FullscreenBlend : std::uint8_t
{
    Opaque    = 0,
    AlphaOver = 1,  ///< Composites over what the target already holds.
};

struct FullscreenConstantBinding
{
    const char*        name   = nullptr;
    Diligent::IBuffer* buffer = nullptr;
};

/// Full-screen triangle pipeline (sky, tone mapping, later post effects).
struct FullscreenPipelineDesc
{
    const char*              name        = "FullscreenPSO";
    Diligent::IShader*       vs          = nullptr;
    Diligent::IShader*       ps          = nullptr;
    Diligent::TEXTURE_FORMAT colorFormat = Diligent::TEX_FORMAT_UNKNOWN;
    Diligent::TEXTURE_FORMAT depthFormat = Diligent::TEX_FORMAT_UNKNOWN;
    bool                     depthTest   = false;  ///< LESS_EQUAL, never writes.
    FullscreenBlend          blend       = FullscreenBlend::Opaque;
    const char*              textureName = nullptr;  ///< Optional dynamic texture.
    const FullscreenConstantBinding* constants = nullptr;
    std::uint32_t            constantCount = 0;
};

Diligent::RefCntAutoPtr<Diligent::IPipelineState> CreateFullscreenPipeline(
    Diligent::IRenderDevice& device,
    const FullscreenPipelineDesc& desc);

} // namespace SagaEngine::Render::Backend
