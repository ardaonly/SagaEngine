# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Math
    MODULE_DIR Engine/Source/Runtime/Math
    TARGET SagaEngine
    PUBLIC_DEPS glm::glm
    SOURCES
        Private/SagaEngine/Math/DeterministicMath.cpp
        Private/SagaEngine/Math/Geometry3.cpp
        Private/SagaEngine/Math/Mat4.cpp
        Private/SagaEngine/Math/OrientedBox.cpp
        Private/SagaEngine/Math/ConvexQuery.cpp
        Private/SagaEngine/Math/MathGLMBridge.cpp
        Private/SagaEngine/Math/Quat.cpp
        Private/SagaEngine/Math/Transform.cpp
        Private/SagaEngine/Math/TriangleBvh.cpp
        Private/SagaEngine/Math/Vec3.cpp
        Private/SagaEngine/Math/VectorProducts.h
        Public/SagaEngine/Math/DeterministicMath.h
        Public/SagaEngine/Math/DeterministicVectors.h
        Public/SagaEngine/Math/Mat4.h
        Public/SagaEngine/Math/Segment.h
        Public/SagaEngine/Math/Geometry2.h
        Public/SagaEngine/Math/SurfaceQueries.h
        Public/SagaEngine/Math/Motion.h
        Public/SagaEngine/Math/Geometry3.h
        Public/SagaEngine/Math/OrientedBox.h
        Public/SagaEngine/Math/ConvexQuery.h
        Public/SagaEngine/Math/GeometryBatch.h
        Public/SagaEngine/Math/CubicCurve3.h
        Public/SagaEngine/Math/Math.h
        Public/SagaEngine/Math/MathConstants.h
        Public/SagaEngine/Math/MathGLMBridge.h
        Public/SagaEngine/Math/MathScalar.h
        Public/SagaEngine/Math/MathSimd.h
        Public/SagaEngine/Math/Quat.h
        Public/SagaEngine/Math/Transform.h
        Public/SagaEngine/Math/TriangleBvh.h
        Public/SagaEngine/Math/Vec3.h
)

saga_register_module_tests(Math
    MODULE_DIR Engine/Source/Runtime/Math
    LINK_TARGET SagaEngine
    SOURCES
        Tests/DeterministicMathTests.cpp
        Tests/FromToRotationTests.cpp
        Tests/GeometryTests.cpp
        Tests/OrientedBoxTests.cpp
        Tests/ConvexQueryTests.cpp
        Tests/RoundShapeTests.cpp
        Tests/TriangleBvhTests.cpp
        Tests/Vec3Tests.cpp
    LABELS unit runtime math
)
