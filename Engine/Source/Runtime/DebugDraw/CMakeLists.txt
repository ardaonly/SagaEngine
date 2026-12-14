# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(DebugDraw
    MODULE_DIR Engine/Source/Runtime/DebugDraw
    TARGET SagaEngine
    SOURCES
        Public/SagaEngine/DebugDraw/DebugDraw.h
        Public/SagaEngine/DebugDraw/DebugDrawBatch.h
        Private/SagaEngine/DebugDraw/DebugDraw.cpp
        Private/SagaEngine/DebugDraw/DebugDrawBatch.cpp
        Private/SagaEngine/DebugDraw/DebugDrawText.cpp
)

saga_register_module_tests(DebugDraw
    MODULE_DIR Engine/Source/Runtime/DebugDraw
    LINK_TARGET SagaEngine
    SOURCES
        Tests/DebugDrawTests.cpp
    LABELS unit runtime debugdraw
)
