# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(Scripting
    MODULE_DIR Engine/Source/Runtime/Scripting
    TARGET SagaEngine
    PRIVATE_DEPS
        nlohmann_json::nlohmann_json
        OpenSSL::Crypto
        ${SAGA_DOTNET_NETHOST_LIBRARY}
        ${CMAKE_DL_LIBS}
    PRIVATE_INCLUDES
        ${SAGA_DOTNET_HOST_INCLUDE_DIR}
    SOURCES
        Private/SagaEngine/Scripting/BehaviorBackend.cpp
        Private/SagaEngine/Scripting/CSharpScriptHost.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostCallbacks.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostCoreClr.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostInstances.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostInvocation.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostSupport.cpp
        Private/SagaEngine/Scripting/CSharpScriptHostVerifiedGeneration.cpp
        Private/SagaEngine/Scripting/OperationAdmission.cpp
        Private/SagaEngine/Scripting/ScriptBindingManifestLoader.cpp
        Private/SagaEngine/Scripting/ScriptBindingRuntime.cpp
        Private/SagaEngine/Scripting/ScriptLifecycleService.cpp
        Private/SagaEngine/Scripting/ScriptPackageValidator.cpp
        Private/SagaEngine/Scripting/WorldStateScriptWorld.cpp
        Public/SagaEngine/Scripting.hpp
        Public/SagaEngine/Scripting/Authoring.hpp
        Public/SagaEngine/Scripting/Authoring/ScriptBindingManifestLoader.hpp
        Public/SagaEngine/Scripting/Authoring/ScriptBindingRuntime.hpp
        Public/SagaEngine/Scripting/BehaviorBackend.hpp
        Private/SagaEngine/Scripting/CSharpScriptHostImpl.hpp
        Public/SagaEngine/Scripting/CSharpScriptHost.hpp
        Public/SagaEngine/Scripting/ISagaScriptHost.hpp
        Public/SagaEngine/Scripting/LowLevel.hpp
        Public/SagaEngine/Scripting/LowLevel/ISagaScriptHost.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptDiagnostics.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptHandles.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptHostInterfaces.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptLifecycleContracts.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptLifecycleService.hpp
        Public/SagaEngine/Scripting/LowLevel/ScriptPackageValidator.hpp
        Public/SagaEngine/Scripting/OperationAdmission.hpp
        Public/SagaEngine/Scripting/Namespace.hpp
        Public/SagaEngine/Scripting/ScriptBindingManifestLoader.hpp
        Public/SagaEngine/Scripting/ScriptBindingRuntime.hpp
        Public/SagaEngine/Scripting/ScriptLifecycleService.hpp
        Public/SagaEngine/Scripting/ScriptPackageValidator.hpp
        Public/SagaEngine/Scripting/WorldStateScriptWorld.hpp
        Public/SagaShared/Behavior/BehaviorArtifactDescriptor.hpp
        Public/SagaShared/Behavior/BehaviorAttachmentDescriptor.hpp
        Public/SagaShared/Behavior/BehaviorInstanceIdentity.hpp
        Public/SagaShared/Behavior/BehaviorLanguageId.hpp
        Public/SagaShared/Behavior/BehaviorModuleDescriptor.hpp
        Public/SagaShared/Behavior/BehaviorModuleId.hpp
        Public/SagaShared/Behavior/BehaviorSourceIdentity.hpp
        Public/SagaShared/Api/SagaApiId.hpp
        Public/SagaShared/Api/SagaOperationDescriptor.hpp
        Public/SagaShared/Api/SagaOperationId.hpp
        Public/SagaShared/Scripting/GeneratedCodeOriginDescriptor.hpp
        Public/SagaShared/Scripting/ScriptArtifactRef.hpp
        Public/SagaShared/Scripting/ScriptAuthorityDescriptor.hpp
        Public/SagaShared/Scripting/ScriptBindingDescriptor.hpp
        Public/SagaShared/Scripting/ScriptCapabilityDescriptor.hpp
        Public/SagaShared/Scripting/ScriptDiagnosticPayload.hpp
        Public/SagaShared/Scripting/ScriptId.hpp
        Public/SagaShared/Scripting/ScriptManifest.hpp
)

saga_register_module_tests(Scripting
    MODULE_DIR Engine/Source/Runtime/Scripting
    LINK_TARGET SagaEngine
    LABELS "unit;runtime;scripting"
    SOURCES
        Tests/BehaviorBackendTests.cpp
        Tests/ScriptLifecycleServiceTests.cpp
        Tests/WorldStateScriptWorldTests.cpp
)
