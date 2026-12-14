# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(ECS
    MODULE_DIR Engine/Source/Runtime/ECS
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/ECS/Archetype.cpp
        Private/SagaEngine/ECS/ArchetypeMigration.cpp
        Private/SagaEngine/ECS/Component.cpp
        Private/SagaEngine/ECS/ComponentObserver.cpp
        Private/SagaEngine/ECS/ComponentRegistration.cpp
        Private/SagaEngine/ECS/ComponentRegistry.cpp
        Private/SagaEngine/ECS/ComponentSerializerRegistry.cpp
        Private/SagaEngine/ECS/Entity.cpp
        Private/SagaEngine/ECS/Hierarchy.cpp
        Private/SagaEngine/ECS/ParallelSystemExecutor.cpp
        Private/SagaEngine/ECS/Query.cpp
        Private/SagaEngine/ECS/System.cpp
        Private/SagaEngine/ECS/SystemCommandBuffer.cpp
        Private/SagaEngine/ECS/WorldState.cpp
        Public/SagaEngine/ECS/Archetype.h
        Public/SagaEngine/ECS/ArchetypeMigration.h
        Public/SagaEngine/ECS/Component.h
        Public/SagaEngine/ECS/ComponentObserver.h
        Public/SagaEngine/ECS/ComponentRegistry.h
        Public/SagaEngine/ECS/ComponentSerializerRegistry.h
        Public/SagaEngine/ECS/Components/EntityStateComponent.h
        Public/SagaEngine/ECS/Components/LightComponents.h
        Public/SagaEngine/ECS/Components/TintComponent.h
        Public/SagaEngine/ECS/Components/TransformComponent.h
        Public/SagaEngine/ECS/EcsSubsystemAdapter.h
        Public/SagaEngine/ECS/Entity.h
        Public/SagaEngine/ECS/ParallelSystemExecutor.h
        Public/SagaEngine/ECS/PartialComponentDirty.h
        Public/SagaEngine/ECS/Query.h
        Public/SagaEngine/ECS/StandardComponents.h
        Public/SagaEngine/ECS/System.h
        Public/SagaEngine/ECS/SystemCommandBuffer.h
        Public/SagaEngine/ECS/WorldState.h
)

saga_register_module_tests(ECS
    MODULE_DIR Engine/Source/Runtime/ECS
    LINK_TARGET SagaEngine
    SOURCES
        Tests/ArchetypeMigrationTests.cpp
        Tests/ComponentEventsTests.cpp
        Tests/ComponentStorageTests.cpp
        Tests/HierarchyTests.cpp
        Tests/QueryTests.cpp
        Tests/SystemSchedulingTests.cpp
    LABELS unit runtime ecs
)

add_executable(SagaEcsBench EXCLUDE_FROM_ALL
    "${CMAKE_CURRENT_LIST_DIR}/Benchmarks/EcsBench.cpp")
target_compile_features(SagaEcsBench PRIVATE cxx_std_20)
target_link_libraries(SagaEcsBench PRIVATE SagaEngine)
