# SPDX-License-Identifier: MPL-2.0
saga_add_editor_module(EditorQt
    MODULE_DIR Engine/Source/Editor/EditorQt
    TARGET SagaEditorLib
    PUBLIC_DEPS
        Qt6::Core
        Qt6::Widgets
    PRIVATE_DEPS
        Qt6::Concurrent
    SOURCES
        Private/SagaEditorQt/Commands/CommandPalette.cpp
        Private/SagaEditorQt/Host/EditorProjectInspection.cpp
        Private/SagaEditorQt/Panels/AssetBrowserPanel.cpp
        Private/SagaEditorQt/Panels/ConsolePanel.cpp
        Private/SagaEditorQt/Panels/CustomizeEditorDialog.cpp
        Private/SagaEditorQt/Panels/CustomizeWorkspacePanel.cpp
        Private/SagaEditorQt/Panels/GpuTimingsPanel.cpp
        Private/SagaEditorQt/Panels/ReplayTimelinePanel.cpp
        Private/SagaEditorQt/Panels/HierarchyPanel.cpp
        Private/SagaEditorQt/Panels/PathPlacementDialog.cpp
        Private/SagaEditorQt/Panels/PathPlacementDialog.h
        Private/SagaEditorQt/Panels/ScatterDialog.cpp
        Private/SagaEditorQt/Panels/ScatterDialog.h
        Private/SagaEditorQt/Panels/ObjectPaintTool.h
        Private/SagaEditorQt/Panels/ObjectPaintTool.cpp
        Private/SagaEditorQt/Panels/ViewportBoxSelection.h
        Private/SagaEditorQt/Panels/SceneToolbar.h
        Private/SagaEditorQt/Panels/SceneToolbar.cpp
        Private/SagaEditorQt/Panels/InspectorPanel.cpp
        Private/SagaEditorQt/Panels/KitPanel.cpp
        Private/SagaEditorQt/Panels/EntityIcon.h
        Private/SagaEditorQt/Panels/KitCardDelegate.h
        Private/SagaEditorQt/Panels/KitCardDelegate.cpp
        Private/SagaEditorQt/Panels/ProblemsPanel.cpp
        Private/SagaEditorQt/Panels/PackagesPanel.cpp
        Private/SagaEditorQt/Panels/PerformanceTransitionPanel.cpp
        Private/SagaEditorQt/Panels/BehaviorBlocksCanvas.cpp
        Private/SagaEditorQt/Panels/BehaviorBlocksCanvas.h
        Private/SagaEditorQt/Panels/ReadOnlyBlocksWidget.cpp
        Private/SagaEditorQt/Panels/ReadOnlyBlocksWidget.h
        Private/SagaEditorQt/Panels/ProductionDashboardPanel.cpp
        Private/SagaEditorQt/Panels/ShortcutPreferencesPanel.cpp
        Private/SagaEditorQt/Panels/CodeBoxPanel.cpp
        Private/SagaEditorQt/Panels/WorldViewportPanel.cpp
        Private/SagaEditorQt/Panels/SelectionLayoutMenu.h
        Private/SagaEditorQt/QtSettingsStore.cpp
        Private/SagaEditorQt/QtUIMainWindow.cpp
        Private/SagaEditorQt/Style/CSharpHighlighter.cpp
        Private/SagaEditorQt/Style/CSharpHighlighter.h
        Private/SagaEditorQt/Style/EditorIcons.cpp
        Private/SagaEditorQt/Style/EditorStyle.cpp
        Private/SagaEditorQt/Style/WorkModeWidgets.cpp
        Private/SagaEditorQt/Themes/ThemeRegistry.cpp
        Public/SagaEditorQt/CustomizeEditorDialog.h
        Public/SagaEditorQt/EditorIcons.h
        Public/SagaEditorQt/EditorStyle.h
        Public/SagaEditorQt/QtSettingsStore.h
        Public/SagaEditorQt/QtUIMainWindow.h
        Public/SagaEditorQt/WorkModeWidgets.h
)

saga_register_module_tests(EditorQt
    MODULE_DIR Engine/Source/Editor/EditorQt
    LINK_TARGET SagaEditorLib
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json
    SOURCES
        Tests/BehaviorBlocksCanvasTests.cpp
        Tests/EditorIconsTests.cpp
        Tests/EditorProjectInspectionTests.cpp
        Tests/PackageBrowserTests.cpp
        Tests/QtAuthoringPanelsTests.cpp
        Tests/PathPlacementPanelTests.cpp
        Tests/ReplayTimelinePanelTests.cpp
        Tests/QtReadOnlyBlocksWorkflowTests.cpp
        Tests/QtSettingsStoreTests.cpp
    LABELS unit editor qt
)
