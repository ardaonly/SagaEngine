# SPDX-License-Identifier: MPL-2.0
saga_add_editor_module(VisualBlocksEditor
    MODULE_DIR Engine/Source/Editor/VisualBlocksEditor
    TARGET SagaEditorLib
    SOURCES
        Private/SagaEditor/VisualBlocks/BehaviorProjectionRoute.cpp
        Private/SagaEditor/VisualBlocks/ReadOnlyScriptProjection.cpp
        Public/SagaEditor/VisualBlocks/BehaviorProjectionRoute.h
        Public/SagaEditor/VisualBlocks/ReadOnlyScriptProjection.h
)

saga_register_module_tests(VisualBlocksEditor
    MODULE_DIR Engine/Source/Editor/VisualBlocksEditor
    LINK_TARGET SagaEditorLib
    LABELS "unit;editor;visual-blocks"
    SOURCES
        Tests/BehaviorProjectionRouteTests.cpp
        Tests/ReadOnlyScriptProjectionTests.cpp
)
