# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Assets
    MODULE_DIR Engine/Source/Runtime/Assets
    TARGET SagaEngine
    PRIVATE_DEPS nlohmann_json::nlohmann_json
    SOURCES
        Private/SagaEngine/Artifacts/ArtifactManifestLoader.cpp
        Private/SagaEngine/Artifacts/ArtifactStartupValidator.cpp
        Private/SagaEngine/Assets/AssetManifestLoader.cpp
        Private/SagaEngine/Packages/PackageManifestLoader.cpp
        Private/SagaEngine/Packages/PackageStartupValidator.cpp
        Public/SagaEngine/Artifacts/ArtifactKind.hpp
        Public/SagaEngine/Artifacts/ArtifactManifest.hpp
        Public/SagaEngine/Artifacts/ArtifactManifestLoader.hpp
        Public/SagaEngine/Artifacts/ArtifactRef.hpp
        Public/SagaEngine/Artifacts/ArtifactStartupValidator.hpp
        Public/SagaEngine/Assets/AssetManifest.hpp
        Public/SagaEngine/Assets/AssetManifestLoader.hpp
        Public/SagaEngine/Packages/PackageManifest.hpp
        Public/SagaEngine/Packages/PackageManifestLoader.hpp
        Public/SagaEngine/Packages/PackageStartupValidator.hpp
        Public/SagaShared/Artifacts/ArtifactDependency.hpp
        Public/SagaShared/Artifacts/ArtifactHash.hpp
        Public/SagaShared/Artifacts/ArtifactId.hpp
        Public/SagaShared/Artifacts/ArtifactKind.hpp
        Public/SagaShared/Artifacts/ArtifactManifest.hpp
        Public/SagaShared/Artifacts/ArtifactRef.hpp
        Public/SagaShared/Artifacts/ArtifactStatus.hpp
)

saga_register_module_tests(Assets
    MODULE_DIR Engine/Source/Runtime/Assets
    LINK_TARGET SagaEngine
    PRIVATE_DEPS nlohmann_json::nlohmann_json
    LABELS "unit;runtime;assets"
    SOURCES
        Tests/ArtifactManifestLoaderTests.cpp
        Tests/ArtifactStartupValidatorTests.cpp
        Tests/AssetManifestLoaderTests.cpp
        Tests/PackageManifestLoaderTests.cpp
)
