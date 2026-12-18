// SPDX-License-Identifier: MPL-2.0
/// @file DiligentPipelineCache.cpp
/// @brief Private Diligent graphics PSO cache for the scene renderer.

#include "SagaEngine/Render/Backend/Diligent/DiligentPipelineCache.h"

#include "SagaEngine/Core/Log/LogCategories.h"

#include "Buffer.h"
#include "PipelineState.h"
#include "RenderDevice.h"
#include "Shader.h"
#include "ShaderResourceBinding.h"

#include <array>
#include <string>

namespace SagaEngine::Render::Backend
{

namespace
{

using namespace Diligent;

// Input layout matching MeshVertex (76 bytes):
//   pos(3f) normal(3f) tangent(3f) handedness(1f) uv0(2f) uv1(2f)
//   boneIndices(4u8) boneWeights(4f)
constexpr std::array<LayoutElement, 8> kMeshVertexLayout{{
    {0, 0, 3, VT_FLOAT32, False},  // Pos
    {1, 0, 3, VT_FLOAT32, False},  // Normal
    {2, 0, 3, VT_FLOAT32, False},  // Tangent
    {3, 0, 1, VT_FLOAT32, False},  // Handedness
    {4, 0, 2, VT_FLOAT32, False},  // UV0
    {5, 0, 2, VT_FLOAT32, False},  // UV1
    {6, 0, 4, VT_UINT8,   False},  // BoneIndices
    {7, 0, 4, VT_FLOAT32, False},  // BoneWeights
}};

constexpr float kShadowSlopeScaledDepthBias = 1.5f;

constexpr const char* kSceneTextures[] = {
    "g_Albedo", "g_NormalMap", "g_MRAMap", "g_EmissiveMap",
};

SamplerDesc MaterialSampler()
{
    SamplerDesc desc;
    desc.MinFilter = FILTER_TYPE_ANISOTROPIC;
    desc.MagFilter = FILTER_TYPE_ANISOTROPIC;
    desc.MipFilter = FILTER_TYPE_ANISOTROPIC;
    desc.MaxAnisotropy = 8;
    desc.AddressU  = TEXTURE_ADDRESS_WRAP;
    desc.AddressV  = TEXTURE_ADDRESS_WRAP;
    desc.AddressW  = TEXTURE_ADDRESS_WRAP;
    return desc;
}

SamplerDesc PointClampSampler()
{
    SamplerDesc desc;
    desc.MinFilter = FILTER_TYPE_POINT;
    desc.MagFilter = FILTER_TYPE_POINT;
    desc.MipFilter = FILTER_TYPE_POINT;
    desc.AddressU  = TEXTURE_ADDRESS_CLAMP;
    desc.AddressV  = TEXTURE_ADDRESS_CLAMP;
    desc.AddressW  = TEXTURE_ADDRESS_CLAMP;
    return desc;
}

/// Hardware depth comparison with bilinear filtering: each tap returns the
/// lit fraction of a 2x2 texel footprint instead of a hard 0 or 1.
SamplerDesc ShadowComparisonSampler()
{
    SamplerDesc desc = PointClampSampler();
    desc.MinFilter = FILTER_TYPE_COMPARISON_LINEAR;
    desc.MagFilter = FILTER_TYPE_COMPARISON_LINEAR;
    desc.MipFilter = FILTER_TYPE_COMPARISON_POINT;
    desc.ComparisonFunc = COMPARISON_FUNC_LESS_EQUAL;
    return desc;
}

SamplerDesc LinearClampSampler()
{
    SamplerDesc desc = PointClampSampler();
    desc.MinFilter = FILTER_TYPE_LINEAR;
    desc.MagFilter = FILTER_TYPE_LINEAR;
    desc.MipFilter = FILTER_TYPE_LINEAR;
    return desc;
}

CULL_MODE ToCullMode(std::uint8_t cullMode)
{
    switch (static_cast<MaterialCullMode>(cullMode))
    {
        case MaterialCullMode::Front: return CULL_MODE_FRONT;
        case MaterialCullMode::None:  return CULL_MODE_NONE;
        case MaterialCullMode::Back:  break;
    }
    return CULL_MODE_BACK;
}

void BindStaticBuffer(IPipelineState& pso, const char* name, IBuffer* buffer, bool hasPixelShader = true)
{
    if (!buffer)
        return;
    for (const auto stage : {SHADER_TYPE_VERTEX, SHADER_TYPE_PIXEL})
    {
        if (stage == SHADER_TYPE_PIXEL && !hasPixelShader) continue;
        if (auto* var = pso.GetStaticVariableByName(stage, name))
            var->Set(buffer);
    }
}

std::string PipelineName(const ScenePipelineKey& key)
{
    std::string name = key.pass == ScenePass::ShadowDepth ? "SceneShadow" : "Scene";
    name += key.skinned ? "Skinned" : "Static";
    name += "_q" + std::to_string(key.renderQueue);
    name += "_c" + std::to_string(key.cullMode);
    return name;
}

} // namespace

const ScenePipeline* FindOrCreateScenePipeline(
    ScenePipelineCache& cache,
    IRenderDevice& device,
    const SceneShaderSet& shaders,
    const SceneConstantBuffers& buffers,
    const ScenePipelineKey& key)
{
    if (auto it = cache.find(key); it != cache.end())
        return it->second.pso ? &it->second : nullptr;

    const bool shadow = key.pass == ScenePass::ShadowDepth;
    const auto queue = static_cast<MaterialRenderQueue>(key.renderQueue);
    const bool alphaTest = queue == MaterialRenderQueue::AlphaTest;
    const bool transparent = queue == MaterialRenderQueue::Transparent ||
                             queue == MaterialRenderQueue::Overlay;

    const std::string name = PipelineName(key);
    GraphicsPipelineStateCreateInfo psoCI;
    psoCI.PSODesc.Name         = name.c_str();
    psoCI.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;

    if (shadow)
    {
        psoCI.pVS = key.skinned ? shaders.skinnedDepthVS : shaders.depthVS;
        psoCI.pPS = alphaTest ? shaders.shadowAlphaPS : nullptr;
        psoCI.GraphicsPipeline.NumRenderTargets = 0;
    }
    else
    {
        psoCI.pVS = key.skinned ? shaders.skinnedVS : shaders.staticVS;
        psoCI.pPS = shaders.scenePS;
        psoCI.GraphicsPipeline.NumRenderTargets = 1;
        psoCI.GraphicsPipeline.RTVFormats[0] = key.colorFormat;
    }
    psoCI.GraphicsPipeline.DSVFormat         = key.depthFormat;
    psoCI.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    auto& depth = psoCI.GraphicsPipeline.DepthStencilDesc;
    depth.DepthEnable      = True;
    depth.DepthWriteEnable = (shadow || (key.writesDepth && !transparent)) ? True : False;
    depth.DepthFunc        = COMPARISON_FUNC_LESS;

    // CCW front face (standard 3D convention; matches glTF, OBJ, FBX).
    psoCI.GraphicsPipeline.RasterizerDesc.FrontCounterClockwise = True;
    psoCI.GraphicsPipeline.RasterizerDesc.CullMode = ToCullMode(key.cullMode);
    if (shadow)
    {
        // Steep receivers need more depth bias than flat ones; the constant
        // part stays in the shader where it is converted from texels.
        psoCI.GraphicsPipeline.RasterizerDesc.SlopeScaledDepthBias = kShadowSlopeScaledDepthBias;
    }

    if (!shadow && transparent)
    {
        auto& rt = psoCI.GraphicsPipeline.BlendDesc.RenderTargets[0];
        rt.BlendEnable    = True;
        rt.SrcBlend       = BLEND_FACTOR_SRC_ALPHA;
        rt.DestBlend      = BLEND_FACTOR_INV_SRC_ALPHA;
        rt.BlendOp        = BLEND_OPERATION_ADD;
        rt.SrcBlendAlpha  = BLEND_FACTOR_ONE;
        rt.DestBlendAlpha = BLEND_FACTOR_INV_SRC_ALPHA;
        rt.BlendOpAlpha   = BLEND_OPERATION_ADD;
    }

    psoCI.GraphicsPipeline.InputLayout.NumElements =
        static_cast<Uint32>(kMeshVertexLayout.size());
    psoCI.GraphicsPipeline.InputLayout.LayoutElements = kMeshVertexLayout.data();

    std::array<ShaderResourceVariableDesc, 9> vars{};
    std::array<ImmutableSamplerDesc, 9> samplers{};
    Uint32 varCount = 0;
    const SamplerDesc materialSampler = MaterialSampler();
    const SamplerDesc shadowSampler = ShadowComparisonSampler();
    if (!shadow)
    {
        for (const char* texture : kSceneTextures)
        {
            vars[varCount] = {SHADER_TYPE_PIXEL, texture,
                              SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
            samplers[varCount] = {SHADER_TYPE_PIXEL, texture, materialSampler};
            ++varCount;
        }
        vars[varCount] = {SHADER_TYPE_PIXEL, "g_ShadowMap",
                          SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
        samplers[varCount] = {SHADER_TYPE_PIXEL, "g_ShadowMap", shadowSampler};
        ++varCount;
        for (const char* environment :
             {"g_EnvSpecular", "g_EnvIrradiance", "g_ProbeSpecular", "g_ProbeIrradiance"})
        {
            vars[varCount] = {SHADER_TYPE_PIXEL, environment,
                              SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
            samplers[varCount] = {SHADER_TYPE_PIXEL, environment, LinearClampSampler()};
            ++varCount;
        }
    }
    else if (alphaTest)
    {
        vars[varCount] = {SHADER_TYPE_PIXEL, "g_Albedo",
                          SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
        samplers[varCount] = {SHADER_TYPE_PIXEL, "g_Albedo", materialSampler};
        ++varCount;
    }
    psoCI.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;
    psoCI.PSODesc.ResourceLayout.Variables            = vars.data();
    psoCI.PSODesc.ResourceLayout.NumVariables         = varCount;
    psoCI.PSODesc.ResourceLayout.ImmutableSamplers    = samplers.data();
    psoCI.PSODesc.ResourceLayout.NumImmutableSamplers = varCount;

    ScenePipeline entry{};
    device.CreateGraphicsPipelineState(psoCI, &entry.pso);
    if (!entry.pso)
    {
        LOG_CAT_ERROR(Render, ("Failed to create scene PSO " + name).c_str());
        cache.emplace(key, ScenePipeline{});
        return nullptr;
    }

    BindStaticBuffer(*entry.pso, "FrameCB", buffers.frame, psoCI.pPS != nullptr);
    BindStaticBuffer(*entry.pso, "ObjectCB", buffers.object, psoCI.pPS != nullptr);
    if (key.skinned)
        BindStaticBuffer(*entry.pso, "BoneCB", buffers.bones, psoCI.pPS != nullptr);

    if (shadow)
    {
        entry.pso->CreateShaderResourceBinding(&entry.sharedSrb, true);
        if (!entry.sharedSrb)
        {
            LOG_CAT_ERROR(Render, ("Failed to create SRB for " + name).c_str());
            cache.emplace(key, ScenePipeline{});
            return nullptr;
        }
    }

    auto [it, inserted] = cache.emplace(key, std::move(entry));
    (void)inserted;
    return &it->second;
}

RefCntAutoPtr<IPipelineState> CreateFullscreenPipeline(
    IRenderDevice& device,
    const FullscreenPipelineDesc& desc)
{
    GraphicsPipelineStateCreateInfo psoCI;
    psoCI.PSODesc.Name         = desc.name;
    psoCI.PSODesc.PipelineType = PIPELINE_TYPE_GRAPHICS;
    psoCI.pVS = desc.vs;
    psoCI.pPS = desc.ps;

    psoCI.GraphicsPipeline.NumRenderTargets  = 1;
    psoCI.GraphicsPipeline.RTVFormats[0]     = desc.colorFormat;
    psoCI.GraphicsPipeline.DSVFormat         = desc.depthFormat;
    psoCI.GraphicsPipeline.PrimitiveTopology = PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    psoCI.GraphicsPipeline.RasterizerDesc.CullMode = CULL_MODE_NONE;

    auto& depth = psoCI.GraphicsPipeline.DepthStencilDesc;
    depth.DepthEnable      = desc.depthTest ? True : False;
    depth.DepthWriteEnable = False;
    depth.DepthFunc        = COMPARISON_FUNC_LESS_EQUAL;

    if (desc.blend == FullscreenBlend::AlphaOver)
    {
        auto& rt = psoCI.GraphicsPipeline.BlendDesc.RenderTargets[0];
        rt.BlendEnable    = True;
        rt.SrcBlend       = BLEND_FACTOR_SRC_ALPHA;
        rt.DestBlend      = BLEND_FACTOR_INV_SRC_ALPHA;
        rt.BlendOp        = BLEND_OPERATION_ADD;
        rt.SrcBlendAlpha  = BLEND_FACTOR_ONE;
        rt.DestBlendAlpha = BLEND_FACTOR_INV_SRC_ALPHA;
        rt.BlendOpAlpha   = BLEND_OPERATION_ADD;
    }

    ShaderResourceVariableDesc textureVar{};
    ImmutableSamplerDesc textureSampler{};
    if (desc.textureName)
    {
        textureVar = {SHADER_TYPE_PIXEL, desc.textureName,
                      SHADER_RESOURCE_VARIABLE_TYPE_DYNAMIC};
        textureSampler = {SHADER_TYPE_PIXEL, desc.textureName, LinearClampSampler()};
        psoCI.PSODesc.ResourceLayout.Variables            = &textureVar;
        psoCI.PSODesc.ResourceLayout.NumVariables         = 1;
        psoCI.PSODesc.ResourceLayout.ImmutableSamplers    = &textureSampler;
        psoCI.PSODesc.ResourceLayout.NumImmutableSamplers = 1;
    }
    psoCI.PSODesc.ResourceLayout.DefaultVariableType = SHADER_RESOURCE_VARIABLE_TYPE_STATIC;

    RefCntAutoPtr<IPipelineState> pso;
    device.CreateGraphicsPipelineState(psoCI, &pso);
    if (!pso)
    {
        LOG_CAT_ERROR(Render, (std::string("Failed to create ") + desc.name).c_str());
        return {};
    }

    for (std::uint32_t i = 0; i < desc.constantCount; ++i)
        BindStaticBuffer(*pso, desc.constants[i].name, desc.constants[i].buffer);
    return pso;
}

} // namespace SagaEngine::Render::Backend
