// SPDX-License-Identifier: MPL-2.0
/// @file DiligentSceneShaders.cpp
/// @brief Compiles the embedded scene shaders on the graphics adapter and
///        hands out the sources the other passes share.

#include "SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h"

#include <string>
#include <utility>

namespace SagaEngine::Render::Backend
{

namespace
{

#include "DiligentShaders.inl"

[[nodiscard]] Gfx::ShaderHandle Compile(Gfx::IGraphicsBackend& gfx,
                                        const char* name,
                                        const char* identity,
                                        Gfx::ShaderStage stage,
                                        bool skinned,
                                        std::string source)
{
    Gfx::ShaderDesc desc{};
    desc.debugName = name;
    desc.sourceIdentity = identity;
    desc.stage = stage;
    desc.source = skinned ? "#define SAGA_SKINNED 1\n" + source : std::move(source);
    const auto shader = gfx.CreateShader(desc);
    if (!shader.IsValid())
        LOG_CAT_ERROR(Render, (std::string("Failed to compile shader: ") + name).c_str());
    return shader;
}

/// The fog grid's reads, for a shader that binds the grid at `slot`.
[[nodiscard]] std::string FogVolumeSource(std::uint32_t slot)
{
    const std::string name = "SagaTexture" + std::to_string(slot);
    return "#define g_FogVolume " + name + "\n#define g_FogVolume_sampler " + name + "_sampler\n" +
           kFogVolumeHLSL;
}

} // namespace

bool CreateSceneShaders(DiligentBackendState& impl)
{
    if (!impl.graphics)
        return false;
    auto& gfx = *impl.graphics;
    auto& draws = impl.sceneDraws;
    const std::string common = SceneCommonShaderSource();
    const std::string sceneVS = common + kSceneVSBody;
    // The scene reads the fog's grid at slot 25, the sky at slot 1.
    const std::string sceneFog = FogVolumeSource(25u);

    draws.staticVS = Compile(
        gfx, "Scene VS", "SagaEngine/Render/Scene.vs", Gfx::ShaderStage::Vertex, false, sceneVS);
    draws.skinnedVS = Compile(gfx,
                              "Scene Skinned VS",
                              "SagaEngine/Render/SceneSkinned.vs",
                              Gfx::ShaderStage::Vertex,
                              true,
                              sceneVS);
    draws.scenePS = Compile(gfx,
                            "Scene PS",
                            "SagaEngine/Render/Scene.ps",
                            Gfx::ShaderStage::Fragment,
                            false,
                            common + sceneFog + kScenePSBody);
    draws.fullscreenVS = Compile(gfx,
                                 "Sky VS",
                                 "SagaEngine/Render/Sky.vs",
                                 Gfx::ShaderStage::Vertex,
                                 false,
                                 kFullscreenVS);
    draws.skyPS = Compile(gfx,
                          "Sky PS",
                          "SagaEngine/Render/Sky.ps",
                          Gfx::ShaderStage::Fragment,
                          false,
                          common + FogVolumeSource(1u) + kSkyPSBody);
    return draws.staticVS.IsValid() && draws.skinnedVS.IsValid() && draws.scenePS.IsValid() &&
           draws.fullscreenVS.IsValid() && draws.skyPS.IsValid();
}

std::string SceneFogShaderSource(std::uint32_t slot)
{
    return FogVolumeSource(slot);
}

Gfx::ShaderHandle CreateSceneReflectionInputsShader(DiligentBackendState& impl)
{
    if (!impl.graphics)
        return {};
    return Compile(*impl.graphics,
                   "Scene Reflection Inputs PS",
                   "SagaEngine/Render/SceneReflectionInputs.ps",
                   Gfx::ShaderStage::Fragment,
                   false,
                   "#define SAGA_REFLECTION_INPUTS 1\n" + SceneCommonShaderSource() +
                       FogVolumeSource(25u) + kScenePSBody);
}

Gfx::ShaderHandle CreateSceneInstancedShader(DiligentBackendState& impl, bool motionVectors)
{
    if (!impl.graphics)
        return {};
    std::string source = "#define SAGA_INSTANCED 1\n#define SAGA_INSTANCES " +
                         std::to_string(kSceneInstancesPerDraw) + "\n";
    if (motionVectors)
        source += "#define SAGA_MOTION_VECTORS 1\n";
    source += SceneCommonShaderSource() + kSceneVSBody;
    return Compile(*impl.graphics,
                   motionVectors ? "Scene Instanced Motion VS" : "Scene Instanced VS",
                   motionVectors ? "SagaEngine/Render/SceneInstancedMotion.vs"
                                 : "SagaEngine/Render/SceneInstanced.vs",
                   Gfx::ShaderStage::Vertex,
                   false,
                   std::move(source));
}

Gfx::ShaderHandle CreateSceneMotionShader(DiligentBackendState& impl,
                                          Gfx::ShaderStage stage,
                                          bool variant)
{
    if (!impl.graphics)
        return {};
    std::string source = "#define SAGA_MOTION_VECTORS 1\n";
    if (stage == Gfx::ShaderStage::Vertex)
    {
        source += SceneCommonShaderSource() + kSceneVSBody;
        return Compile(*impl.graphics,
                       variant ? "Scene Skinned Motion VS" : "Scene Motion VS",
                       variant ? "SagaEngine/Render/SceneSkinnedMotion.vs"
                               : "SagaEngine/Render/SceneMotion.vs",
                       stage,
                       variant,
                       std::move(source));
    }
    if (variant)
        source += "#define SAGA_REFLECTION_INPUTS 1\n";
    source += SceneCommonShaderSource() + FogVolumeSource(25u) + kScenePSBody;
    return Compile(*impl.graphics,
                   variant ? "Scene Reflection Inputs Motion PS" : "Scene Motion PS",
                   variant ? "SagaEngine/Render/SceneReflectionInputsMotion.ps"
                           : "SagaEngine/Render/SceneMotion.ps",
                   stage,
                   false,
                   std::move(source));
}

const char* FullscreenVertexShaderSource() noexcept
{
    return kFullscreenVS;
}

std::string SceneCommonShaderSource()
{
    return std::string(kSkyFunctionsHLSL) + kSceneCommonHLSL;
}

const char* SkyFunctionsShaderSource() noexcept
{
    return kSkyFunctionsHLSL;
}

const char* ToneMapPixelShaderSource() noexcept
{
    return kToneMapPS;
}

} // namespace SagaEngine::Render::Backend
