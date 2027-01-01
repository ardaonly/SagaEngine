# SPDX-License-Identifier: MPL-2.0
saga_add_runtime_module(UI
    MODULE_DIR Engine/Source/Runtime/UI
    TARGET SagaUiBackend
    SOURCES
        Private/Backends/RmlUi/RmlUiInput.h
        Private/Backends/RmlUi/RmlUiVirtualFileInterface.h
        Private/Backends/RmlUi/RmlUiUiBackend.cpp
        Private/Backends/RmlUi/RmlUiUiBackend.h
        Private/Backends/RmlUi/RmlUiRenderInterface.cpp
        Private/Backends/RmlUi/RmlUiRenderInterface.h
)

saga_register_module_tests(UI
    MODULE_DIR Engine/Source/Runtime/UI
    LINK_TARGET SagaEngine
    PRIVATE_DEPS SagaUiBackend RmlUi::Core
    LABELS "unit;runtime;ui"
    SOURCES
        Tests/RuntimeUiBootstrapperTests.cpp
        Tests/RuntimeUiBootstrapperTestsSupport.h
        Tests/RuntimeMenuTests.cpp
        Tests/RmlUiRenderInterfaceTests.cpp
        Tests/UiViewportTests.cpp
        Tests/UiActionBindingTests.cpp
        Tests/UiDataBindingTests.cpp
        Tests/UiTextCatalogTests.cpp
        Tests/UiBackendTests.cpp
        Tests/UiEventBridgeTests.cpp
        Tests/UiInputRouterTests.cpp
        Tests/UiInteractionPipelineTests.cpp
        Tests/UiNamedActionHandlerTests.cpp
        Tests/UiResourceProviderTests.cpp
        Tests/UiVirtualResourceTests.cpp
        Tests/UiScreenManagerTests.cpp
)

saga_add_runtime_module(UI
    MODULE_DIR Engine/Source/Runtime/UI
    TARGET SagaEngine
    SOURCES
        Private/SagaEngine/UI/DefaultUiResourceProvider.cpp
        Private/SagaEngine/UI/RuntimeUiBootstrapper.cpp
        Private/SagaEngine/UI/UiActionDispatcher.cpp
        Private/SagaEngine/UI/UiDataBindings.cpp
        Private/SagaEngine/UI/UiTextCatalog.cpp
        Private/SagaEngine/UI/UiDataBindings.h
        Private/SagaEngine/UI/UiEventQueue.cpp
        Private/SagaEngine/UI/UiInputRouter.cpp
        Private/SagaEngine/UI/UiInputStream.cpp
        Private/SagaEngine/UI/UiMenuNavigation.cpp
        Private/SagaEngine/UI/UiInputStream.h
        Private/SagaEngine/UI/UiNamedActionHandlerRegistry.cpp
        Private/SagaEngine/UI/UiScreenManager.cpp
        Private/SagaEngine/UI/UiVirtualResources.cpp
        Public/SagaEngine/UI/CSharpUiNamedActionHandler.h
        Public/SagaEngine/UI/IUiActionDispatcher.h
        Public/SagaEngine/UI/IUiBackend.h
        Public/SagaEngine/UI/IUiEventQueue.h
        Public/SagaEngine/UI/IUiInputRouter.h
        Public/SagaEngine/UI/IUiNamedActionHandler.h
        Public/SagaEngine/UI/IUiResourceProvider.h
        Public/SagaEngine/UI/IUiScreenManager.h
        Public/SagaEngine/UI/RuntimeUiBootstrapper.h
        Public/SagaEngine/UI/UiDataBinding.h
        Public/SagaEngine/UI/UiTextCatalog.h
        Public/SagaEngine/UI/UiResourceIds.h
        Public/SagaEngine/UI/UiTypes.h
        Public/SagaEngine/UI/UiViewport.h
        Public/SagaEngine/UI/UiBackendFactory.h
)
