# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Resources
    MODULE_DIR Engine/Source/Runtime/Resources
    TARGET SagaEngine
    PRIVATE_DEPS nlohmann_json::nlohmann_json OpenSSL::Crypto
    SOURCES
        Private/SagaEngine/Resources/AssetIdResolver.cpp
        Private/SagaEngine/Resources/AssetIdentityManifestLoader.cpp
        Private/SagaEngine/Resources/AssetManifestRegistryAdapter.cpp
        Private/SagaEngine/Resources/AssetRegistry.cpp
        Private/SagaEngine/Resources/AssetTypes/MeshStreamer.cpp
        Private/SagaEngine/Resources/AssetTypes/TextureStreamer.cpp
        Private/SagaEngine/Resources/FileAssetSource.cpp
        Private/SagaEngine/Resources/Formats/Base64.h
        Private/SagaEngine/Resources/Formats/CharacterRig.cpp
        Private/SagaEngine/Resources/Formats/GltfCharacter.cpp
        Private/SagaEngine/Resources/Formats/GltfCharacterModel.cpp
        Private/SagaEngine/Resources/Formats/GltfMeshImporter.cpp
        Private/SagaEngine/Resources/Formats/GltfMeshImporter.h
        Private/SagaEngine/Resources/Formats/GltfReader.h
        Private/SagaEngine/Resources/Formats/LittleEndian.h
        Private/SagaEngine/Resources/Formats/ObjMeshImporter.cpp
        Private/SagaEngine/Resources/Formats/StaticModelBuffers.cpp
        Private/SagaEngine/Resources/Formats/StaticMeshNormals.h
        Private/SagaEngine/Resources/Formats/TextureImporter.cpp
        Private/SagaEngine/Resources/ResourceManager.cpp
        Private/SagaEngine/Resources/RuntimeAssetRegistryBootstrapper.cpp
        Private/SagaEngine/Resources/StreamingBudget.cpp
        Private/SagaEngine/Resources/StreamingManager.cpp
        Private/SagaEngine/Resources/VirtualFileAssetSource.cpp
        Private/SagaEngine/Resources/VirtualFileSystem.cpp
        Public/SagaEngine/Resources/AssetIdResolver.h
        Public/SagaEngine/Resources/AssetIdentityManifest.h
        Public/SagaEngine/Resources/AssetManifestRegistryAdapter.h
        Public/SagaEngine/Resources/AssetRegistry.h
        Public/SagaEngine/Resources/AssetTypes/MeshStreamer.h
        Public/SagaEngine/Resources/AssetTypes/TextureStreamer.h
        Public/SagaEngine/Resources/FileAssetSource.h
        Public/SagaEngine/Resources/Formats/CharacterModel.h
        Public/SagaEngine/Resources/Formats/GltfCharacter.h
        Public/SagaEngine/Resources/Formats/StaticModel.h
        Public/SagaEngine/Resources/Formats/TextureImporter.h
        Public/SagaEngine/Resources/IAssetSource.h
        Public/SagaEngine/Resources/ResourceManager.h
        Public/SagaEngine/Resources/RuntimeAssetRegistryBootstrapper.h
        Public/SagaEngine/Resources/StreamingBudget.h
        Public/SagaEngine/Resources/StreamingManager.h
        Public/SagaEngine/Resources/StreamingRequest.h
        Public/SagaEngine/Resources/VirtualFileAssetSource.h
        Public/SagaEngine/Resources/VirtualFileSystem.h
)

saga_register_module_tests(Resources
    MODULE_DIR Engine/Source/Runtime/Resources
    LINK_TARGET SagaEngine
    PRIVATE_DEPS nlohmann_json::nlohmann_json
    LABELS "unit;runtime;resources"
    SOURCES
        Tests/AssetIdResolverTests.cpp
        Tests/AssetIdentityManifestLoaderTests.cpp
        Tests/AssetManifestRegistryAdapterTests.cpp
        Tests/AssetRegistryTests.cpp
        Tests/FileAssetSourceTests.cpp
        Tests/CharacterModelTests.cpp
        Tests/GltfCharacterTests.cpp
        Tests/RuntimeAssetRegistryBootstrapperTests.cpp
        Tests/VirtualFileAssetSourceTests.cpp
        Tests/VirtualFileSystemTests.cpp
)
