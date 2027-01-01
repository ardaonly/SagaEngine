# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(ServerAuthority
    MODULE_DIR Engine/Source/Runtime/ServerAuthority
    TARGET SagaServerLib
    PRIVATE_DEPS asio::asio
    SOURCES
        Private/SagaEngine/ServerAuthority/ConnectionManager.cpp
        Private/SagaEngine/ServerAuthority/ConnectionManager.h
        Private/SagaEngine/ServerAuthority/Gameplay/GameplayCommandDispatcher.cpp
        Private/SagaEngine/ServerAuthority/Security/ReplayGuard.cpp
        Private/SagaEngine/ServerAuthority/ServerConnection.cpp
        Private/SagaEngine/ServerAuthority/ServerConnection.h
        Private/SagaEngine/ServerAuthority/ShardManager.cpp
        Private/SagaEngine/ServerAuthority/Simulation/ActorOwnershipRegistry.cpp
        Private/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCommandIntake.cpp
        Private/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.cpp
        Private/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementInputAdapter.cpp
        Private/SagaEngine/ServerAuthority/Simulation/InputCommandQueue.cpp
        Private/SagaEngine/ServerAuthority/Simulation/MovementValidator.cpp
        Private/SagaEngine/ServerAuthority/ZoneServer.cpp
        Private/SagaEngine/ServerAuthority/ZoneServerTick.cpp
        Private/SagaEngine/ServerAuthority/ZoneServerDiagnostics.cpp
        Private/SagaEngine/ServerAuthority/ZoneServerListeners.cpp
        Public/SagaEngine/ServerAuthority/ConnectionMigration.h
        Public/SagaEngine/ServerAuthority/DynamicZoneSpawner.h
        Public/SagaEngine/ServerAuthority/Gameplay/GameplayCommandDispatcher.h
        Public/SagaEngine/ServerAuthority/Security/AuthToken.h
        Public/SagaEngine/ServerAuthority/Security/ReplayGuard.h
        Public/SagaEngine/ServerAuthority/ShardManager.h
        Public/SagaEngine/ServerAuthority/ShardMesh.h
        Public/SagaEngine/ServerAuthority/Simulation/ActorOwnershipRegistry.h
        Public/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCommandIntake.h
        Public/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h
        Public/SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementInputAdapter.h
        Public/SagaEngine/ServerAuthority/Simulation/InputCommandQueue.h
        Public/SagaEngine/ServerAuthority/Simulation/MovementPrediction.h
        Public/SagaEngine/ServerAuthority/Simulation/MovementValidator.h
        Public/SagaEngine/ServerAuthority/ZoneServer.h
        Public/SagaEngine/ServerAuthority/ZoneTransferProtocol.h
)

if(SAGA_ENABLE_JOLT)
    if(NOT EXISTS "${SAGA_ROOT}/Engine/Source/Runtime/Replication/Public/SagaEngine/Replication/EcsSnapshotCodec.h")
        message(STATUS "Physics replica viewer, Sandbox lab and network tests require versioned ECS snapshots")
    endif()
    saga_add_runtime_module(PhysicsAuthority
        MODULE_DIR Engine/Source/Runtime/ServerAuthority
        TARGET SagaPhysicsAuthority
        PUBLIC_DEPS SagaRigidBody SagaServerLib
        SOURCES
            Public/SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.h
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsAuthority.cpp
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsActors.cpp
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsAssemblies.cpp
            Public/SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.h
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsFireControl.cpp
            Public/SagaEngine/ServerAuthority/Simulation/CharacterPrediction.h
            Private/SagaEngine/ServerAuthority/Simulation/CharacterPrediction.cpp
            Public/SagaEngine/ServerAuthority/Simulation/PhysicsReplication.h
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsReplication.cpp
            Public/SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.h
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsReplicaView.cpp
            Public/SagaEngine/ServerAuthority/Simulation/PhysicsPresentation.h
            Private/SagaEngine/ServerAuthority/Simulation/PhysicsPresentation.cpp
    )
    saga_register_module_tests(PhysicsAuthority
        MODULE_DIR Engine/Source/Runtime/ServerAuthority
        LINK_TARGET SagaPhysicsAuthority
        LABELS "unit;runtime;server;physics"
        PRIVATE_DEPS asio::asio
        SOURCES
            Tests/PhysicsAuthorityTests.cpp
            Tests/PhysicsReplicationTests.cpp
            Tests/PhysicsPresentationTests.cpp
            Tests/PhysicsCharacterTests.cpp
            Tests/CharacterPredictionTests.cpp
            Tests/PhysicsActorTests.cpp
            Tests/PhysicsAssemblyTests.cpp
            Tests/PhysicsBudgetTests.cpp
            Tests/PhysicsRewindTests.cpp
            Tests/PhysicsFireTests.cpp
            Tests/PhysicsRadialImpulseTests.cpp
            Tests/PhysicsReplayBenchmark.cpp
    )
endif()

saga_register_module_tests(ServerAuthority
    MODULE_DIR Engine/Source/Runtime/ServerAuthority
    LINK_TARGET SagaServerLib
    PRIVATE_DEPS SagaDiagnostics asio::asio nlohmann_json::nlohmann_json
    LABELS "unit;runtime;server"
    SOURCES
        Tests/ActorOwnershipRegistryTests.cpp
        Tests/AuthoritativeMovementCommandIntakeTests.cpp
        Tests/AuthoritativeMovementCoreTests.cpp
        Tests/AuthoritativeMovementInputAdapterTests.cpp
        Tests/ConnectionManagerTests.cpp
        Tests/DeterministicSimulationTests.cpp
        Tests/GameplayCommandDispatcherTests.cpp
        Tests/GameplayAuthorityTests.cpp
        Tests/MovementDirtyReplicationBridgeTests.cpp
        Tests/MultiplayerSessionTests.cpp
        Tests/ServerLifecycleDiagnosticsTests.cpp
        Tests/ZoneServerSecurityBoundaryTests.cpp
        Tests/ZoneServerDiagnosticsTests.cpp
        Tests/ZoneServerMovementAuthorityTests.cpp
        Tests/ZoneServerPacketDrainTests.cpp
)
