# SPDX-License-Identifier: MPL-2.0
saga_add_editor_module(EditorAuthoring
    MODULE_DIR Engine/Source/Editor/EditorAuthoring
    TARGET SagaEditorLib
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json
        OpenSSL::Crypto
    SOURCES
        Private/SagaEditor/Authoring/BehaviorAuthoringCapabilities.cpp
        Private/SagaEditor/Authoring/DiagnosticsPanelView.cpp
        Private/SagaEditor/Authoring/EditorShellCustomizationReport.cpp
        Private/SagaEditor/Authoring/ProjectBrowserWorkflowView.cpp
        Private/SagaEditor/Authoring/SceneAssetBrowserInventoryView.cpp
        Private/SagaEditor/Authoring/ScriptArtifactIndex.cpp
        Private/SagaEditor/Authoring/ScriptBehaviorInspectorView.cpp
        Private/SagaEditor/Authoring/ScriptBehaviorProjectionView.cpp
        Private/SagaEditor/Authoring/ScriptPatchEvaluationView.cpp
        Private/SagaEditor/Authoring/ScriptPatchReviewWorkflowView.cpp
        Private/SagaEditor/Authoring/ProjectReadinessView.cpp
        Private/SagaEditor/Authoring/ViewNavigationWorkflowState.cpp
        Private/SagaEditor/Gizmos/GizmoGeometry.h
        Private/SagaEditor/Gizmos/GizmoPlacement.cpp
        Private/SagaEditor/Gizmos/GizmoSnapping.cpp
        Private/SagaEditor/Gizmos/TransformGizmo.cpp
        Private/SagaEditor/SceneEditing/SceneTransformSelection.cpp
        Private/SagaEditor/Kit/KitItems.cpp
        Private/SagaEditor/Kit/SagaAssets.cpp
        Private/SagaEditor/InspectorEditing/ComponentEditorRegistry.cpp
        Private/SagaEditor/InspectorEditing/InspectorBinder.cpp
        Private/SagaEditor/Standalone/GameExport.cpp
        Private/SagaEditor/Standalone/NativeAotCompiler.cpp
        Private/SagaEditor/Standalone/StandaloneBuildCoordinator.cpp
        Private/SagaEditor/Standalone/StandalonePublicationTransaction.cpp
        Private/SagaEditor/Play/NetworkCost.cpp
        Private/SagaEditor/Play/PlayPreparationPipeline.cpp
        Private/SagaEditor/Play/PlayProblemReport.cpp
        Private/SagaEditor/Play/PlaySourceSnapshot.cpp
        Private/SagaEditor/Play/RuntimeProcessController.cpp
        Private/SagaEditor/Packages/PackageAuthoring.cpp
        Private/SagaEditor/Packages/PackageWorkflowController.cpp
        Private/SagaEditor/Packages/PackageWorkflowToolAdapter.cpp
        Private/SagaEditor/Performance/CollectibleConversionController.cpp
        Private/SagaEditor/Performance/CollectibleConversionHistory.cpp
        Private/SagaEditor/SceneEditing/SceneEditor.cpp
        Private/SagaEditor/SceneEditing/SceneDocument.cpp
        Private/SagaEditor/SceneEditing/SceneDocumentTransaction.cpp
        Private/SagaEditor/SceneEditing/PathPlacement.cpp
        Private/SagaEditor/SceneEditing/PropPlacement.cpp
        Private/SagaEditor/SceneEditing/ScatterPlacement.cpp
        Private/SagaEditor/SceneEditing/GameplayPieces.cpp
        Private/SagaEditor/SceneEditing/SceneObjectPresets.cpp
        Private/SagaEditor/SceneEditing/SceneSelectionIdentity.cpp
        Private/SagaEditor/Scripting/NewBehavior.cpp
        Private/SagaEditor/Scripting/ScriptAnalysisCoordinator.cpp
        Private/SagaEditor/Scripting/ScriptProjectionSession.cpp
        Private/SagaEditor/Scripting/SagaScriptLanguageServiceSession.cpp
        Private/SagaEditor/VisualBlocks/BehaviorBlocksController.cpp
        Private/SagaEditor/VisualBlocks/ControlledBlockEditController.cpp
        Private/SagaEditor/Workspace/EditorDocumentWorkspace.cpp
        Private/SagaEditor/Workspace/ProjectViewState.cpp
        Private/SagaEditor/Viewport/CameraController.cpp
        Private/SagaEditor/Viewport/EditorRenderSceneSnapshot.cpp
        Private/SagaEditor/Viewport/GizmoHandle.cpp
        Private/SagaEditor/Viewport/ViewportCamera.cpp
        Private/SagaEditor/Viewport/ViewportRay.cpp
        Private/SagaEditor/Viewport/ViewportContentBuildCoordinator.cpp
        Public/SagaEditor/Authoring/DiagnosticsPanelView.h
        Public/SagaEditor/Authoring/BehaviorAuthoringCapabilities.h
        Public/SagaEditor/Authoring/EditorShellCustomizationReport.h
        Public/SagaEditor/Authoring/ProjectBrowserWorkflowView.h
        Public/SagaEditor/Authoring/SceneAssetBrowserInventoryView.h
        Public/SagaEditor/Authoring/ScriptArtifactIndex.h
        Public/SagaEditor/Authoring/ScriptBehaviorInspectorView.h
        Public/SagaEditor/Authoring/ScriptBehaviorProjectionView.h
        Public/SagaEditor/Authoring/ScriptPatchEvaluationView.h
        Public/SagaEditor/Authoring/ScriptPatchReviewWorkflowView.h
        Public/SagaEditor/Authoring/ProjectReadinessView.h
        Public/SagaEditor/Authoring/ViewNavigationWorkflowState.h
        Public/SagaEditor/Gizmos/BoundsGizmo.h
        Public/SagaEditor/Gizmos/CameraGizmo.h
        Public/SagaEditor/Gizmos/SplineGizmo.h
        Public/SagaEditor/Gizmos/GizmoPlacement.h
        Public/SagaEditor/Gizmos/GizmoSnapping.h
        Public/SagaEditor/Gizmos/TransformGizmo.h
        Public/SagaEditor/Importers/AssetEvaluationImporter.h
        Public/SagaEditor/Importers/BlockGraphImporter.h
        Public/SagaEditor/Importers/GraphImportAdapter.h
        Public/SagaEditor/Importers/TextScriptImporter.h
        Public/SagaEditor/InspectorEditing/ComponentEditorRegistry.h
        Public/SagaEditor/InspectorEditing/InspectorBinder.h
        Public/SagaEditor/Standalone/GameExport.h
        Public/SagaEditor/Standalone/NativeAotCompiler.h
        Public/SagaEditor/Standalone/StandaloneBuildCoordinator.h
        Public/SagaEditor/Play/NetworkCost.h
        Public/SagaEditor/Play/PlayPreparationPipeline.h
        Public/SagaEditor/Play/PlayProblemReport.h
        Public/SagaEditor/Play/PlaySourceSnapshot.h
        Public/SagaEditor/Play/RuntimeProcessController.h
        Public/SagaEditor/Packages/PackageAuthoring.h
        Public/SagaEditor/Packages/PackageWorkflowController.h
        Public/SagaEditor/Packages/PackageWorkflowToolAdapter.h
        Public/SagaEditor/Performance/CollectibleConversionController.h
        Public/SagaEditor/Performance/CollectibleConversionHistory.h
        Public/SagaEditor/PrefabEditing/PrefabOverrideResolver.h
        Public/SagaEditor/SceneEditing/GameplayPieces.h
        Public/SagaEditor/Kit/KitItems.h
        Public/SagaEditor/Kit/SagaAssets.h
        Public/SagaEditor/SceneEditing/SceneObjectPresets.h
        Public/SagaEditor/SceneEditing/SceneEditor.h
        Public/SagaEditor/SceneEditing/SceneDocument.h
        Public/SagaEditor/SceneEditing/SceneDocumentTransaction.h
        Public/SagaEditor/SceneEditing/PathPlacement.h
        Public/SagaEditor/SceneEditing/PropPlacement.h
        Public/SagaEditor/SceneEditing/ScatterPlacement.h
        Public/SagaEditor/SceneEditing/SceneSelectionIdentity.h
        Public/SagaEditor/SceneEditing/SceneLayoutSelection.h
        Public/SagaEditor/SceneEditing/SceneTransformSelection.h
        Public/SagaEditor/Scripting/NewBehavior.h
        Public/SagaEditor/Scripting/ScriptAnalysisCoordinator.h
        Public/SagaEditor/Scripting/ScriptProjectionSession.h
        Public/SagaEditor/Scripting/SagaScriptLanguageServiceSession.h
        Public/SagaEditor/VisualBlocks/BehaviorBlocksController.h
        Public/SagaEditor/VisualBlocks/ControlledBlockEditController.h
        Public/SagaEditor/SceneEditing/SceneHierarchyAdapter.h
        Public/SagaEditor/SceneEditing/SceneViewportController.h
        Public/SagaEditor/Viewport/CameraController.h
        Public/SagaEditor/Viewport/EditorRenderSceneSnapshot.h
        Public/SagaEditor/Viewport/GizmoHandle.h
        Public/SagaEditor/Viewport/ViewportCamera.h
        Public/SagaEditor/Viewport/ViewportInput.h
        Public/SagaEditor/Viewport/ViewportRay.h
        Public/SagaEditor/Viewport/ViewportContentBuildCoordinator.h
        Public/SagaEditor/WorldEditing/WorldCellEditor.h
        Public/SagaEditor/Workspace/EditorDocumentWorkspace.h
        Public/SagaEditor/Workspace/ProjectViewState.h
)

saga_register_module_tests(EditorAuthoring
    MODULE_DIR Engine/Source/Editor/EditorAuthoring
    LINK_TARGET SagaEditorLib
    PRIVATE_DEPS nlohmann_json::nlohmann_json
    LABELS "unit;editor;authoring"
    SOURCES
        Tests/BehaviorAuthoringCapabilitiesTests.cpp
        Tests/CreatorJourneyTests.cpp
        Tests/ProjectCompatibilityTests.cpp
        Tests/SamplePackageGenerationEnvironment.cpp
        Tests/EditorAuthoringSpineTests.cpp
        Tests/InspectorEditingTests.cpp
        Tests/StandaloneBuildCoordinatorTests.cpp
        Tests/PlayPreparationPipelineTests.cpp
        Tests/PlayProblemReportTests.cpp
        Tests/NetworkCostTests.cpp
        Tests/PackageAuthoringTests.cpp
        Tests/PackageWorkflowControllerTests.cpp
        Tests/CollectibleConversionControllerTests.cpp
        Tests/RuntimeProcessControllerTests.cpp
        Tests/SceneDocumentTests.cpp
        Tests/EditorDocumentWorkspaceTests.cpp
        Tests/ProjectViewStateTests.cpp
        Tests/SceneDocumentTransactionTests.cpp
        Tests/PathPlacementTests.cpp
        Tests/SceneSelectionIdentityTests.cpp
        Tests/NewBehaviorTests.cpp
        Tests/SagaAssetsTests.cpp
        Tests/ScriptAnalysisCoordinatorTests.cpp
        Tests/ScriptProjectionSessionTests.cpp
        Tests/ControlledBlockEditControllerTests.cpp
        Tests/BehaviorBlocksControllerTests.cpp
        Tests/ViewportCameraTests.cpp
        Tests/EditorRenderSceneSnapshotTests.cpp
        Tests/GizmoPlacementTests.cpp
        Tests/TransformGizmoTests.cpp
        Tests/ViewportRayTests.cpp
        Tests/ViewportContentBuildCoordinatorTests.cpp
)

# Projects saved by earlier Saga versions, kept as zips so they stay byte for
# byte as that version wrote them. ProjectCompatibilityTests opens copies of
# them from the build folder.
file(GLOB _saga_compat_projects CONFIGURE_DEPENDS
    "${SAGA_ROOT}/Tests/Fixtures/Compatibility/*/*.zip")
foreach(_zip IN LISTS _saga_compat_projects)
    get_filename_component(_version_dir "${_zip}" DIRECTORY)
    get_filename_component(_version "${_version_dir}" NAME)
    file(ARCHIVE_EXTRACT INPUT "${_zip}"
        DESTINATION "${CMAKE_BINARY_DIR}/CompatibilityProjects/${_version}")
endforeach()
