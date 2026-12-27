# SPDX-License-Identifier: MPL-2.0
set(SAGA_SANDBOX_AUXILIARY_SOURCES
    ${SAGA_ROOT}/Engine/Source/Programs/SagaSandbox/Private/Launchers/HeadlessLauncher.cpp
    ${SAGA_ROOT}/Engine/Source/Programs/SagaSandbox/Private/Launchers/InputProbeLauncher.cpp
    ${SAGA_ROOT}/Engine/Source/Programs/SagaSandbox/Private/Launchers/NetworkProbeLauncher.cpp
)

saga_add_program(SagaSandbox
    MODULE_DIR Engine/Source/Programs/SagaSandbox
    TARGET SagaSandbox
    SOURCES
        Private/Launchers/SandboxMain.cpp
        Private/include/SagaSandbox/Core/SandboxContent.h
        Private/src/Scenarios/RmlUiScenario.cpp
        Private/src/Scenarios/RuntimeUiPreview.h
        Private/include/SagaSandbox/Render/ContourBackdrop.h
)

saga_add_program(SagaSandbox
    MODULE_DIR Engine/Source/Programs/SagaSandbox
    TARGET SagaSandboxLib
    SOURCES
        Private/include/SagaSandbox/Core/IScenario.h
        Private/src/Scenarios/RenderBenchmark.h
        Private/src/Scenarios/RenderBenchmark.cpp
        Private/src/Scenarios/RenderBenchmarkScenario.cpp
        Private/include/SagaSandbox/Core/SandboxInput.h
        Private/src/Core/SandboxInput.cpp
        Private/include/SagaSandbox/UI/DebugInput.h
        Private/src/UI/DebugInput.cpp
        Private/include/SagaSandbox/Core/SandboxConfig.h
        Private/include/SagaSandbox/Core/SandboxHost.h
        Private/include/SagaSandbox/Core/ScenarioManager.h
        Private/include/SagaSandbox/Core/ScenarioRegistry.h
        Private/include/SagaSandbox/Render/PlayableRenderSlice.h
        Private/include/SagaSandbox/UI/DebugHud.h
        Private/include/SagaSandbox/UI/Panels/EventLogPanel.h
        Private/include/SagaSandbox/UI/Panels/FrameStatsPanel.h
        Private/include/SagaSandbox/UI/Panels/IDebugPanel.h
        Private/include/SagaSandbox/UI/Panels/MemoryStatsPanel.h
        Private/include/SagaSandbox/UI/Panels/NetworkStatsPanel.h
        Private/include/SagaSandbox/UI/Panels/ProfilerPanel.h
        Private/include/SagaSandbox/UI/Panels/ScenarioPickerPanel.h
        Private/include/SagaSandbox/UI/SandboxImGuiOverlayAdapter.h
        Private/include/SagaSandbox/UI/SandboxImGuiOverlayToken.h
        Private/src/Core/SandboxHost.cpp
        Private/src/Core/ScenarioManager.cpp
        Private/src/Core/ScenarioRegistry.cpp
        Private/src/Scenarios/GeometryLabScenario.cpp
        Private/include/SagaSandbox/ReplayLabSession.h
        Private/src/Scenarios/ReplayLabSession.cpp
        Private/src/Scenarios/ReplayLabScenario.cpp
        Private/src/Scenarios/AudioTestScenario.cpp
        Private/src/Scenarios/AudioTestScenario.h
        Private/src/Scenarios/AudioLabBank.h
        Private/src/Scenarios/AudioLabGeometry.h
        Private/src/Scenarios/AudioLabCrowd.h
        Private/src/Scenarios/DirectionalLightShadowSliceScenario.cpp
        Private/src/Scenarios/DirectionalLightShadowSliceScenario.h
        Private/src/Scenarios/First3DVerticalSliceScenario.cpp
        Private/src/Scenarios/First3DVerticalSliceScenario.h
        Private/src/Scenarios/InputDebuggerPanel.h
        Private/src/Scenarios/InputProbeScenario.cpp
        Private/src/Scenarios/InputProbeScenario.h
        Private/src/Scenarios/NetworkReplicationScenario.cpp
        Private/src/Scenarios/NetworkReplicationScenario.h
        Private/src/Scenarios/PredictionStressScenario.cpp
        Private/src/Scenarios/PredictionStressScenario.h
        Private/src/Scenarios/RenderPlaygroundScenario.cpp
        Private/src/Scenarios/RenderPlaygroundScenario.h
        Private/src/UI/DebugHud.cpp
        Private/include/SagaSandbox/UI/SwissTechnical.h
        Private/src/UI/Panels/EventLogPanel.cpp
        Private/src/UI/Panels/FrameStatsPanel.cpp
        Private/src/UI/Panels/MemoryStatsPanel.cpp
        Private/src/UI/Panels/NetworkStatsPanel.cpp
        Private/src/UI/Panels/ProfilerPanel.cpp
        Private/src/UI/Panels/ScenarioPickerPanel.cpp
        Private/src/UI/SandboxImGuiOverlayAdapter.cpp
)

if(SAGA_ENABLE_JOLT)
    saga_add_program(SagaSandbox
        MODULE_DIR Engine/Source/Programs/SagaSandbox
        TARGET SagaSandboxLib
        SOURCES
            Private/src/Scenarios/PhysicsBenchmark.h
            Private/src/Scenarios/PhysicsBenchmark.cpp
            Private/src/Scenarios/PhysicsBenchmarkScenario.cpp
            Private/src/Scenarios/RigidBodyLabScenario.cpp
            Private/src/Scenarios/ColliderLabScenario.cpp
            Private/src/Scenarios/JointLabScenario.cpp
            Private/src/Scenarios/PhysicsActorLab.h
            Private/src/Scenarios/VehicleLabScenario.cpp
            Private/src/Scenarios/RagdollLabScenario.cpp
            Private/src/Scenarios/PhysicsFractureLabScenario.cpp
            Private/src/Scenarios/PhysicsLabView.h
            Private/src/Scenarios/CollisionLabScenario.cpp
            Private/src/Scenarios/PhysicsAuthorityLabScenario.cpp
            Private/src/Scenarios/SceneQueryLabScenario.cpp
            Private/src/Scenarios/PhysicsReplicationLabScenario.cpp
            Private/src/Scenarios/PhysicsNetworkLabScenario.cpp
            Private/src/Scenarios/PhysicsRewindLabScenario.cpp
            Private/src/Scenarios/PhysicsRadialImpulseLabScenario.cpp
            Private/src/Scenarios/CharacterLabScenario.cpp
            Private/src/Scenarios/PhysicsPredictionLabScenario.cpp
    )
endif()
