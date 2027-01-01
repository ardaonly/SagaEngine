# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Render
    MODULE_DIR Engine/Source/Runtime/Render
    TARGET SagaEngine
    PRIVATE_DEPS nlohmann_json::nlohmann_json OpenSSL::Crypto VendorMeshoptimizer
    SOURCES
        Private/SagaEngine/Render/Assets/CookedRenderAssetLoader.cpp
        Private/SagaEngine/Render/Assets/RenderAssetManifest.cpp
        Private/SagaEngine/Render/Bridge/NetEntityBinding.cpp
        Private/SagaEngine/Render/Culling/CullingPipeline.cpp
        Private/SagaEngine/Render/Materials/MaterialGraphContract.cpp
        Private/SagaEngine/Render/Materials/MaterialRuntimeContract.cpp
        Private/SagaEngine/Render/Materials/MeshLodGenerator.cpp
        Private/SagaEngine/Render/Materials/TerrainMesh.cpp
        Private/SagaEngine/Render/Materials/TerrainTileCache.cpp
        Private/SagaEngine/Render/RenderGraph/RGCompilation.cpp
        Private/SagaEngine/Render/RenderGraph/RGCompilation.h
        Private/SagaEngine/Render/RenderGraph/RenderGraph.cpp
        Private/SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.cpp
        Private/SagaEngine/Render/RenderGraph/RenderGraphFrameExecutor.h
        Private/SagaEngine/Render/RenderSubsystem.cpp
        Private/SagaEngine/Render/Scene/RenderFrameSnapshot.cpp
        Private/SagaEngine/Render/Shaders/ShaderPipelineContract.cpp
        Private/SagaEngine/Render/Shaders/ShaderVariantBudget.cpp
        Private/SagaEngine/Render/Streaming/RenderStreamingResidency.cpp
        Private/SagaEngine/Render/World/RenderInterestWorldStreaming.cpp
        Private/SagaEngine/Render/World/RenderWorld.cpp
        Public/SagaEngine/Render/Assets/RenderAssetManifest.h
        Public/SagaEngine/Render/Assets/CookedRenderAssetLoader.h
        Public/SagaEngine/Render/Assets/SkinnedModel.h
        Public/SagaEngine/Render/Backend/IRenderBackend.h
        Public/SagaEngine/Render/Backend/DebugFont.h
        Public/SagaEngine/Render/Backend/RenderBackendFactory.h
        Public/SagaEngine/Render/Bridge/NetEntityBinding.h
        Public/SagaEngine/Render/Culling/CullingPipeline.h
        Public/SagaEngine/Render/LOD/LODSelector.h
        Public/SagaEngine/Render/Materials/Material.h
        Public/SagaEngine/Render/Materials/MaterialGraphContract.h
        Public/SagaEngine/Render/Materials/MaterialRuntimeContract.h
        Public/SagaEngine/Render/Materials/MeshAsset.h
        Public/SagaEngine/Render/Materials/MeshLodGenerator.h
        Public/SagaEngine/Render/Materials/TerrainMesh.h
        Public/SagaEngine/Render/Materials/TerrainTileCache.h
        Public/SagaEngine/Render/RenderCore.h
        Public/SagaEngine/Render/Quality/RenderQualitySettings.h
        Public/SagaEngine/Render/RenderGraph/RGPass.h
        Public/SagaEngine/Render/RenderGraph/RGPassContext.h
        Public/SagaEngine/Render/RenderGraph/RGTypes.h
        Public/SagaEngine/Render/RenderGraph/RenderGraph.h
        Public/SagaEngine/Render/RenderSubsystem.h
        Public/SagaEngine/Render/Scene/Camera.h
        Public/SagaEngine/Render/Scene/FrameContext.h
        Public/SagaEngine/Render/Scene/Frustum.h
        Public/SagaEngine/Render/Scene/RenderFrameSnapshot.h
        Public/SagaEngine/Render/Scene/RenderEnvironmentPresets.h
        Public/SagaEngine/Render/Scene/RenderView.h
        Public/SagaEngine/Render/Scene/SpriteFacing.h
        Public/SagaEngine/Render/Shaders/ShaderPipelineContract.h
        Public/SagaEngine/Render/Shaders/ShaderVariantBudget.h
        Public/SagaEngine/Render/Streaming/RenderStreamingResidency.h
        Public/SagaEngine/Render/World/RenderEntity.h
        Public/SagaEngine/Render/World/RenderInterestWorldStreaming.h
        Public/SagaEngine/Render/World/RenderWorld.h
)

saga_add_runtime_module(Render
    MODULE_DIR Engine/Source/Runtime/Render
    TARGET SagaDiligentBackend
    SOURCES
        Private/SagaEngine/Render/Backend/Diligent/DiligentBackendTargetAnchor.cpp
)

# SMAA's upstream shader is embedded from Vendor/SMAA as is; its lookup
# tables are upstream C headers included straight from there.
if(NOT EXISTS "${SAGA_ROOT}/Vendor/SMAA/SMAA.hlsl")
    message(FATAL_ERROR
        "The SMAA submodule is missing. Initialize it with:\n"
        "  git submodule update --init Vendor/SMAA")
endif()
saga_embed_text(
    INPUT "${SAGA_ROOT}/Vendor/SMAA/SMAA.hlsl"
    OUTPUT "${CMAKE_BINARY_DIR}/Generated/Render/SagaEngine/Render/Smaa/SmaaShaderText.inl"
    SYMBOL kSmaaShaderText
)

# XeGTAO's shader and its shared header are copied verbatim into
# Vendor/XeGTAO; both are embedded, and the header is also included from
# C++ to fill the shader's constants.
foreach(_xegtao_file XeGTAO.h XeGTAO.hlsli)
    if(NOT EXISTS "${SAGA_ROOT}/Vendor/XeGTAO/${_xegtao_file}")
        message(FATAL_ERROR "Vendor/XeGTAO/${_xegtao_file} is missing")
    endif()
endforeach()
saga_embed_text(
    INPUT "${SAGA_ROOT}/Vendor/XeGTAO/XeGTAO.h"
    OUTPUT "${CMAKE_BINARY_DIR}/Generated/Render/SagaEngine/Render/Gtao/XeGtaoHeaderText.inl"
    SYMBOL kXeGtaoHeaderText
)
saga_embed_text(
    INPUT "${SAGA_ROOT}/Vendor/XeGTAO/XeGTAO.hlsli"
    OUTPUT "${CMAKE_BINARY_DIR}/Generated/Render/SagaEngine/Render/Gtao/XeGtaoShaderText.inl"
    SYMBOL kXeGtaoShaderText
)

saga_add_runtime_module(Render
    MODULE_DIR Engine/Source/Runtime/Render
    TARGET SagaDiligentRuntime
    PRIVATE_INCLUDES
        "${CMAKE_BINARY_DIR}/Generated/Render"
        "${SAGA_ROOT}/Vendor/SMAA"
        "${SAGA_ROOT}/Vendor/XeGTAO"
    SOURCES
        Private/SagaEngine/Render/Backend/Diligent/DiligentAmbientOcclusionPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentAutoExposurePass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentBloomPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentContactShadowPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentDebugDraw.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentDecalPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentDepthOfFieldPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentDepthPrepass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentDebugDraw.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentDeviceServices.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentEnvironmentMap.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentFrameCapture.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentFrameCapture.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentFrameSlotTracker.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentFrameSlotTracker.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentGpuTimeline.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentGpuTimeline.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentIrradianceVolume.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentIrradianceVolume.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentLocalLightPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentLocalShadowPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentMotionBlurPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwner.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceOwnerImpl.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceCreate.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceLifetime.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeResourceToken.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentNativeTextureFactory.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentOverlayRenderer.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentOverlayRenderer.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentOverlayTextureRegistry.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentParticlePass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentPipelineResourceLayout.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentReflectionProbe.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentReflectionProbe.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackend.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackend.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackendFrame.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackendOverlayApi.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackendPrivate.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackendResources.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentRenderBackendSubmit.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentSceneConstants.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentSceneDraws.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentSceneDrawsDetail.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentSceneRecordDraws.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentScenePasses.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentScenePasses.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentSceneShaders.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentScreenSpaceReflectionPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentShadowFrustum.h
        Private/SagaEngine/Render/Backend/Diligent/DiligentShadowPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentSmaaPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentTemporalAAPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentToneMapPass.cpp
        Private/SagaEngine/Render/Backend/Diligent/DiligentVolumetricFogPass.cpp
)
