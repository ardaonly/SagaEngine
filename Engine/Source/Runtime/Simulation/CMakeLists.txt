# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Simulation
    MODULE_DIR Engine/Source/Runtime/Simulation
    TARGET SagaEngine
    PRIVATE_DEPS VendorBox2D
    SOURCES
        Private/SagaEngine/Animation/AnimationClip.cpp
        Private/SagaEngine/Animation/PoseEvaluator.cpp
        Private/SagaEngine/Animation/Skeleton.cpp
        Private/SagaEngine/Physics/PhysicsCollision.cpp
        Private/SagaEngine/Physics/PhysicsCollision.h
        Private/SagaEngine/Physics/Physics2DWorld.cpp
        Private/SagaEngine/Physics/Physics2DWorldDetail.h
        Private/SagaEngine/Physics/Physics2DWorldJoints.cpp
        Private/SagaEngine/Physics/Physics2DWorldQueries.cpp
        Private/SagaEngine/Physics/PhysicsWorld.cpp
        Private/SagaEngine/Physics/PhysicsWorldDetail.h
        Private/SagaEngine/Physics/PhysicsWorldStep.cpp
        Private/SagaEngine/Simulation/Authority.cpp
        Private/SagaEngine/Simulation/Deterministic.cpp
        Private/SagaEngine/Simulation/SimulationTick.cpp
        Private/SagaEngine/Simulation/TerrainMotion.cpp
        Private/SagaEngine/Simulation/WorldPartitionSystem.cpp
        Public/SagaEngine/Animation/AnimationClip.h
        Public/SagaEngine/Animation/PoseEvaluator.h
        Public/SagaEngine/Animation/Skeleton.h
        Public/SagaEngine/Physics/Physics2DWorld.h
        Public/SagaEngine/Physics/PhysicsTypes.h
        Public/SagaEngine/Physics/PhysicsWorld.h
        Public/SagaEngine/Simulation/Authority.h
        Public/SagaEngine/Simulation/Deterministic.h
        Public/SagaEngine/Simulation/FixedMotion.h
        Public/SagaEngine/Simulation/TerrainMotion.h
        Public/SagaEngine/Simulation/SimulationTick.h
        Public/SagaEngine/Simulation/WorldPartitionSystem.h
        Public/SagaEngine/Simulation/WorldState.h
        Public/SagaEngine/Simulation/WorldStateFwd.h
)

if(SAGA_ENABLE_JOLT)
    saga_add_runtime_module(RigidBody
        MODULE_DIR Engine/Source/Runtime/Simulation
        TARGET SagaRigidBody
        PRIVATE_DEPS Jolt::Jolt
        PUBLIC_DEPS SagaEngine
        SOURCES
            Public/SagaEngine/Physics/RigidBodyWorld.h
            Public/SagaEngine/Physics/ColliderAsset.h
            Private/SagaEngine/Physics/ColliderAssetInternal.h
            Private/SagaEngine/Physics/ColliderAsset.cpp
            Public/SagaEngine/Physics/PhysicsDebugDraw.h
            Private/SagaEngine/Physics/PhysicsDebugDraw.cpp
            Public/SagaEngine/Physics/TerrainColliderStream.h
            Private/SagaEngine/Physics/TerrainColliderStream.cpp
            Public/SagaEngine/Physics/CollisionEvent.h
            Private/SagaEngine/Physics/RigidBodyContacts.h
            Private/SagaEngine/Physics/RigidBodyContacts.cpp
            Private/SagaEngine/Physics/RigidBodyWorld.cpp
            Public/SagaEngine/Physics/PhysicsJoint.h
            Public/SagaEngine/Physics/Vehicle.h
            Private/SagaEngine/Physics/RigidBodyVehicle.h
            Private/SagaEngine/Physics/RigidBodyVehicle.cpp
            Private/SagaEngine/Physics/RigidBodyJoints.h
            Private/SagaEngine/Physics/RigidBodyJoints.cpp
            Private/SagaEngine/Physics/RigidBodyQueries.h
            Private/SagaEngine/Physics/RigidBodyQueries.cpp
    )
    saga_register_module_tests(RigidBody
        MODULE_DIR Engine/Source/Runtime/Simulation
        LINK_TARGET SagaRigidBody
        LABELS "unit;runtime;physics"
        SOURCES
            Tests/RigidBodyWorldTests.cpp
            Tests/ColliderAssetTests.cpp
            Tests/PhysicsJointTests.cpp
            Tests/VehicleTests.cpp
            Tests/CollisionEventTests.cpp
            Tests/RigidBodyQueryTests.cpp
            Tests/PhysicsDebugDrawTests.cpp
            Tests/TerrainColliderStreamTests.cpp
    )
endif()

saga_register_module_tests(Simulation
    MODULE_DIR Engine/Source/Runtime/Simulation
    LINK_TARGET SagaEngine
    LABELS "unit;runtime;simulation"
    SOURCES
        Tests/AnimationPlaybackTests.cpp
        Tests/FixedMotionTests.cpp
        Tests/TerrainMotionTests.cpp
        Tests/PhysicsWorldTests.cpp
        Tests/Physics2DWorldTests.cpp
        Tests/SimulationTests.cpp
        Tests/SimulationPhysicsWorldTests.cpp
        Tests/WorldPartitionTests.cpp
        Tests/CharacterAnimationTests.cpp
        Tests/TwoBoneIKTests.cpp
)
