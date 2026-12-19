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

} // namespace

bool CreateSceneShaders(DiligentBackendState& impl)
{
    if (!impl.graphics)
        return false;
    auto& gfx = *impl.graphics;
    auto& draws = impl.sceneDraws;
    const std::string common = SceneCommonShaderSource();
    const std::string sceneVS = common + kSceneVSBody;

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
                            common + kScenePSBody);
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
                          common + kSkyPSBody);
    return draws.staticVS.IsValid() && draws.skinnedVS.IsValid() && draws.scenePS.IsValid() &&
           draws.fullscreenVS.IsValid() && draws.skyPS.IsValid();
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
                   "#define SAGA_REFLECTION_INPUTS 1\n" + SceneCommonShaderSource() + kScenePSBody);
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
