// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneShaders.cpp
/// @brief Compiles the embedded scene and post shaders.

#include <memory>
#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include "Shader.h"

#include <string>

namespace SagaEngine::Render::Backend
{

namespace
{

#include "DiligentShaders.inl"

struct ShaderBuild
{
    Diligent::SHADER_TYPE type;
    const char*           name;
    std::string           source;
    bool                  skinned   = false;
    bool                  depthOnly = false;
};

Diligent::RefCntAutoPtr<Diligent::IShader> Compile(
    Diligent::IRenderDevice& device,
    const ShaderBuild& build)
{
    using namespace Diligent;

    ShaderMacro macros[2];
    Uint32 macroCount = 0;
    if (build.skinned)
        macros[macroCount++] = {"SAGA_SKINNED", "1"};
    if (build.depthOnly)
        macros[macroCount++] = {"SAGA_DEPTH_ONLY", "1"};

    ShaderCreateInfo ci;
    ci.SourceLanguage                  = SHADER_SOURCE_LANGUAGE_HLSL;
    ci.Desc.UseCombinedTextureSamplers = True;
    ci.Desc.CombinedSamplerSuffix      = "_sampler";
    ci.Desc.ShaderType                 = build.type;
    ci.Desc.Name                       = build.name;
    ci.EntryPoint                      = "main";
    ci.Source                          = build.source.c_str();
    ci.SourceLength                    = build.source.size();
    ci.Macros                          = {macros, macroCount};

    RefCntAutoPtr<IShader> shader;
    device.CreateShader(ci, &shader);
    if (!shader)
    {
        LOG_CAT_ERROR(Render,
            (std::string("Failed to compile shader: ") + build.name).c_str());
    }
    return shader;
}

} // namespace

bool CompileSceneShaders(Diligent::IRenderDevice& device, SceneShaders& shaders)
{
    using Diligent::SHADER_TYPE_PIXEL;
    using Diligent::SHADER_TYPE_VERTEX;

    const std::string common = std::string(kSkyFunctionsHLSL) + kSceneCommonHLSL;
    const std::string sceneVS = common + kSceneVSBody;

    struct Target
    {
        Diligent::RefCntAutoPtr<Diligent::IShader>* slot;
        ShaderBuild build;
    };
    const Target targets[] = {
        {std::addressof(shaders.staticVS),       {SHADER_TYPE_VERTEX, "Scene VS", sceneVS}},
        {std::addressof(shaders.skinnedVS),      {SHADER_TYPE_VERTEX, "Scene Skinned VS", sceneVS, true}},
        {std::addressof(shaders.depthVS),        {SHADER_TYPE_VERTEX, "Shadow Depth VS", sceneVS, false, true}},
        {std::addressof(shaders.skinnedDepthVS), {SHADER_TYPE_VERTEX, "Shadow Depth Skinned VS", sceneVS, true, true}},
        {std::addressof(shaders.scenePS),        {SHADER_TYPE_PIXEL,  "Scene PS", common + kScenePSBody}},
        {std::addressof(shaders.shadowAlphaPS),  {SHADER_TYPE_PIXEL,  "Shadow Alpha PS", common + kShadowAlphaPSBody}},
        {std::addressof(shaders.fullscreenVS),   {SHADER_TYPE_VERTEX, "Fullscreen VS", kFullscreenVS}},
        {std::addressof(shaders.skyPS),          {SHADER_TYPE_PIXEL,  "Sky PS", common + kSkyPSBody}},
    };

    for (const auto& target : targets)
    {
        *target.slot = Compile(device, target.build);
        if (!*target.slot)
            return false;
    }
    LOG_CAT_DEBUG(Render, "Scene shaders compiled OK");
    return true;
}

const char* FullscreenVertexShaderSource() noexcept
{
    return kFullscreenVS;
}

const char* SkyFunctionsShaderSource() noexcept
{
    return kSkyFunctionsHLSL;
}

const char* ToneMapPixelShaderSource() noexcept
{
    return kToneMapPS;
}

SceneBindingVariables LookupSceneBindingVariables(
    Diligent::IShaderResourceBinding* srb) noexcept
{
    SceneBindingVariables vars{};
    if (!srb)
        return vars;
    const auto stage = Diligent::SHADER_TYPE_PIXEL;
    vars.albedo   = srb->GetVariableByName(stage, "g_Albedo");
    vars.normal   = srb->GetVariableByName(stage, "g_NormalMap");
    vars.mra      = srb->GetVariableByName(stage, "g_MRAMap");
    vars.emissive = srb->GetVariableByName(stage, "g_EmissiveMap");
    vars.shadow   = srb->GetVariableByName(stage, "g_ShadowMap");
    vars.envSpecular   = srb->GetVariableByName(stage, "g_EnvSpecular");
    vars.envIrradiance = srb->GetVariableByName(stage, "g_EnvIrradiance");
    vars.probeSpecular   = srb->GetVariableByName(stage, "g_ProbeSpecular");
    vars.probeIrradiance = srb->GetVariableByName(stage, "g_ProbeIrradiance");
    return vars;
}

} // namespace SagaEngine::Render::Backend
