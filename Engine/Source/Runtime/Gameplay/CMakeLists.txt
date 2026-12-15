# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Gameplay
    MODULE_DIR Engine/Source/Runtime/Gameplay
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/Gameplay/CharacterMotor.cpp
        Private/SagaEngine/Gameplay/CharacterMotorImpl.h
        Private/SagaEngine/Gameplay/ContactTracker.cpp
        Public/SagaEngine/Gameplay/CharacterMotor.h
        Public/SagaEngine/Gameplay/ContactTracker.h
)

if(SAGA_ENABLE_JOLT)
    saga_add_runtime_module(RigidBodyCharacter
        MODULE_DIR Engine/Source/Runtime/Gameplay
        TARGET SagaRigidBody
        SOURCES Private/SagaEngine/Gameplay/RigidBodyCharacter.cpp
    )
    saga_register_module_tests(RigidBodyCharacter
        MODULE_DIR Engine/Source/Runtime/Gameplay
        LINK_TARGET SagaRigidBody
        LABELS "unit;runtime;gameplay;physics"
        SOURCES Tests/RigidBodyCharacterTests.cpp
    )
endif()

saga_register_module_tests(Gameplay
    MODULE_DIR Engine/Source/Runtime/Gameplay
    LINK_TARGET SagaEngine
    LABELS "unit;runtime;gameplay"
    SOURCES
        Tests/CharacterMotorTests.cpp
        Tests/ContactTrackerTests.cpp
)
