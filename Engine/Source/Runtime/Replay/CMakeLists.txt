# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Replay
    MODULE_DIR Engine/Source/Runtime/Replay
    TARGET SagaEngine
    SOURCES
        Public/SagaEngine/Replay/SparseTimeline.h
)

saga_register_module_tests(Replay
    MODULE_DIR Engine/Source/Runtime/Replay
    LINK_TARGET SagaEngine
    SOURCES
        Tests/SparseTimelineTests.cpp
    LABELS unit runtime replay
)
