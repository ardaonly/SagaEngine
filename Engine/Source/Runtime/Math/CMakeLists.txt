# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Math
    MODULE_DIR Engine/Source/Runtime/Math
    TARGET SagaEngine
    PUBLIC_DEPS glm::glm
    SOURCES
        Private/SagaEngine/Math/DeterministicMath.cpp
        Private/SagaEngine/Math/Geometry3.cpp
        Private/SagaEngine/Math/BatchKernels.h
        Private/SagaEngine/Math/GeometryBatch.cpp
        Private/SagaEngine/Math/GeometryBatchAvx2.cpp
        Private/SagaEngine/Math/Mat3.cpp
        Private/SagaEngine/Math/PolarDecomposition.cpp
        Private/SagaEngine/Math/Mat4.cpp
        Private/SagaEngine/Math/Noise.cpp
        Private/SagaEngine/Math/HeightField.cpp
        Private/SagaEngine/Math/OrientedBox.cpp
        Private/SagaEngine/Math/ClosestPoints.cpp
        Private/SagaEngine/Math/ConvexQuery.cpp
        Private/SagaEngine/Math/MathGLMBridge.cpp
        Private/SagaEngine/Math/Quat.cpp
        Private/SagaEngine/Math/Spline3.cpp
        Private/SagaEngine/Math/ShapeProjection3.cpp
        Private/SagaEngine/Math/Transform.cpp
        Private/SagaEngine/Math/TriangleBvh.cpp
        Private/SagaEngine/Math/Vec3.cpp
        Private/SagaEngine/Math/VectorProducts.h
        Private/SagaEngine/Math/WorldCoordinates.cpp
        Public/SagaEngine/Math/DeterministicMath.h
        Public/SagaEngine/Math/DeterministicVectors.h
        Public/SagaEngine/Math/Fixed32.h
        Public/SagaEngine/Math/Mat3.h
        Public/SagaEngine/Math/Mat3x4.h
        Public/SagaEngine/Math/PolarDecomposition.h
        Public/SagaEngine/Math/Mat4.h
        Public/SagaEngine/Math/Segment.h
        Public/SagaEngine/Math/Geometry2.h
        Public/SagaEngine/Math/SurfaceQueries.h
        Public/SagaEngine/Math/Motion.h
        Public/SagaEngine/Math/Noise.h
        Public/SagaEngine/Math/HeightField.h
        Public/SagaEngine/Math/Geometry3.h
        Public/SagaEngine/Math/OrientedBox.h
        Public/SagaEngine/Math/ClosestPoints.h
        Public/SagaEngine/Math/ConvexQuery.h
        Public/SagaEngine/Math/GeometryBatch.h
        Public/SagaEngine/Math/CubicCurve3.h
        Public/SagaEngine/Math/Spline3.h
        Public/SagaEngine/Math/ShapeProjection3.h
        Public/SagaEngine/Math/SpatialGrid3.h
        Public/SagaEngine/Math/Math.h
        Public/SagaEngine/Math/MathConstants.h
        Public/SagaEngine/Math/MathGLMBridge.h
        Public/SagaEngine/Math/MathScalar.h
        Public/SagaEngine/Math/MathSimd.h
        Public/SagaEngine/Math/Quat.h
        Public/SagaEngine/Math/Transform.h
        Public/SagaEngine/Math/TriangleBvh.h
        Public/SagaEngine/Math/Vec3.h
        Public/SagaEngine/Math/Vec3d.h
        Public/SagaEngine/Math/WorldCoordinates.h
)

saga_register_module_tests(Math
    MODULE_DIR Engine/Source/Runtime/Math
    LINK_TARGET SagaEngine
    SOURCES
        Tests/DeterministicMathTests.cpp
        Tests/FixedPointTests.cpp
        Tests/FromToRotationTests.cpp
        Tests/GeometryTests.cpp
        Tests/CompactMatrixTests.cpp
        Tests/PolarDecompositionTests.cpp
        Tests/GeometryBatchTests.cpp
        Tests/NoiseTests.cpp
        Tests/HeightFieldTests.cpp
        Tests/OrientedBoxTests.cpp
        Tests/ClosestPointsTests.cpp
        Tests/ConvexQueryTests.cpp
        Tests/RoundShapeTests.cpp
        Tests/Spline3Tests.cpp
        Tests/SpatialTests.cpp
        Tests/TriangleBvhTests.cpp
        Tests/Vec3Tests.cpp
        Tests/WorldCoordinatesTests.cpp
    LABELS unit runtime math
)

# Keep AVX2 instructions out of the dispatcher, including in unity builds.
option(SAGA_MATH_AVX2 "Build runtime-dispatched AVX2 batch kernels on x86" ON)
set(_batch_dir "${CMAKE_CURRENT_LIST_DIR}/Private/SagaEngine/Math")
set(_batch_main "${_batch_dir}/GeometryBatch.cpp")
set(_batch_avx "${_batch_dir}/GeometryBatchAvx2.cpp")
set_source_files_properties("${_batch_main}" "${_batch_avx}" PROPERTIES SKIP_UNITY_BUILD_INCLUSION ON)
if(SAGA_MATH_AVX2 AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(AMD64|amd64|x86_64|x64|i.86|x86)$"
   AND NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "ARM"
   AND NOT CMAKE_OSX_ARCHITECTURES MATCHES "arm"
   AND (MSVC OR CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang"))
    set_property(SOURCE "${_batch_main}" "${_batch_avx}" APPEND PROPERTY
        COMPILE_DEFINITIONS SAGA_MATH_HAS_AVX2=1)
    if(MSVC)
        set_property(SOURCE "${_batch_avx}" APPEND PROPERTY COMPILE_OPTIONS /arch:AVX2 /fp:precise)
    else()
        set_property(SOURCE "${_batch_avx}" APPEND PROPERTY COMPILE_OPTIONS -mavx2 -ffp-contract=off)
    endif()
endif()

add_executable(SagaMathBatchBench EXCLUDE_FROM_ALL
    "${CMAKE_CURRENT_LIST_DIR}/Benchmarks/GeometryBatchBench.cpp")
target_compile_features(SagaMathBatchBench PRIVATE cxx_std_20)
target_link_libraries(SagaMathBatchBench PRIVATE SagaEngine)
