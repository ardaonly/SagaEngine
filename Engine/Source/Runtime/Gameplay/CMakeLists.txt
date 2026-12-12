# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Gameplay
    MODULE_DIR Engine/Source/Runtime/Gameplay
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/Gameplay/ContactTracker.cpp
        Public/SagaEngine/Gameplay/ContactTracker.h
)

saga_register_module_tests(Gameplay
    MODULE_DIR Engine/Source/Runtime/Gameplay
    LINK_TARGET SagaEngine
    LABELS "unit;runtime;gameplay"
    SOURCES
        Tests/ContactTrackerTests.cpp
)
