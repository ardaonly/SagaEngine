# SPDX-License-Identifier: MPL-2.0
# A small target for checking the real SDK, CLR and Saga tools before
# bringing up the editor, Qt and a GPU on a new machine.
cmake_minimum_required(VERSION 3.28)
project(SagaDesktopHostChecks LANGUAGES CXX)
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)
get_filename_component(SAGA_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../.." ABSOLUTE)
include("${SAGA_ROOT}/cmake/modules/SagaManagedToolRuntime.cmake")
include("${SAGA_ROOT}/cmake/modules/SagaThirdparty.cmake")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SAGA_ROOT}/Config/managed-tool-runtime.json")
saga_configure_managed_manifest()

find_program(SAGA_DOTNET_EXECUTABLE dotnet REQUIRED NO_CMAKE_FIND_ROOT_PATH)
file(REAL_PATH "${SAGA_DOTNET_EXECUTABLE}" _sdk_host)
get_filename_component(_sdk "${_sdk_host}" DIRECTORY)
saga_resolve_dotnet_host("${_sdk}" "${SAGA_MANAGED_RUNTIME_RID}" "${SAGA_MANAGED_RUNTIME_VERSION}")
saga_setup_managed_tool_runtime()
saga_dotnet_platform("${SAGA_MANAGED_RUNTIME_RID}")

set(_core "${SAGA_ROOT}/Engine/Source/Runtime/Core")
set(_editor "${SAGA_ROOT}/Engine/Source/Editor/EditorCore")
# Build the platform-facing code on every runner, including the OS branches
# that require a full editor or a crash test to exercise at runtime.
find_package(Threads REQUIRED)
add_library(SagaDesktopPlatform STATIC
    "${_core}/Private/SagaEngine/Core/Log/CrashHandler.cpp"
    "${_core}/Private/SagaEngine/Core/Platform/ErrorText.cpp"
    "${_core}/Private/SagaEngine/Core/Platform/ProcessPaths.cpp"
    "${_core}/Private/SagaEngine/Core/Platform/ProductProcess.cpp"
    "${_editor}/Private/SagaEditor/Documents/DocumentPersistence.cpp"
    "${_editor}/Private/SagaEditor/Processes/ToolProcessRunner.cpp"
    "${_editor}/Private/SagaEditor/Processes/ToolProcessSession.cpp")
target_compile_features(SagaDesktopPlatform PUBLIC cxx_std_20)
target_include_directories(SagaDesktopPlatform PUBLIC "${_core}/Public" "${_editor}/Public")
target_link_libraries(SagaDesktopPlatform PRIVATE Threads::Threads)

add_executable(SagaDesktopHostCheck main.cpp)
target_include_directories(SagaDesktopHostCheck PRIVATE "${SAGA_DOTNET_HOST_INCLUDE_DIR}")
target_link_libraries(SagaDesktopHostCheck PRIVATE SagaDesktopPlatform
    "${SAGA_DOTNET_NETHOST_LIBRARY}" ${CMAKE_DL_LIBS})
add_dependencies(SagaDesktopHostCheck SagaManagedToolRuntimeStage)
if(MINGW)
    target_link_options(SagaDesktopHostCheck PRIVATE -municode)
endif()
if(WIN32)
    add_custom_command(TARGET SagaDesktopHostCheck POST_BUILD
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
            "${SAGA_DOTNET_HOST_INCLUDE_DIR}/nethost.dll"
            "$<TARGET_FILE_DIR:SagaDesktopHostCheck>" VERBATIM)
endif()

enable_testing()
if(UNIX)
    add_executable(SagaDesktopProcessCheck processes.cpp)
    target_link_libraries(SagaDesktopProcessCheck PRIVATE SagaDesktopPlatform)
    add_test(NAME DesktopHost.ToolProcesses COMMAND SagaDesktopProcessCheck)
    set_tests_properties(DesktopHost.ToolProcesses PROPERTIES
        ENVIRONMENT "SAGA_PARENT_ONLY=private;DOTNET_CLI_UI_LANGUAGE=en" TIMEOUT 20)
endif()
set(_stage "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}")
set(_root "${_stage}/runtime/dotnet")
add_test(NAME DesktopHost.LoadPrivateRuntime COMMAND SagaDesktopHostCheck
    "$<TARGET_FILE:SagaDesktopHostCheck>" "${_root}"
    "${_root}/host/fxr/${SAGA_MANAGED_RUNTIME_VERSION}/${SAGA_DOTNET_FXR_NAME}"
    "${_stage}/tools/SagaScript/sagascript.runtimeconfig.json")
foreach(_tool IN ITEMS PROJECTKIT SCRIPT PACKAGER)
    set(_assembly "${SAGA_MANAGED_${_tool}_ASSEMBLY}")
    set(_folder "${SAGA_MANAGED_${_tool}_DIRECTORY}")
    add_test(NAME DesktopHost.${_assembly}
        COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "${_root}/${SAGA_DOTNET_HOST_NAME}"
        "${_stage}/tools/${_folder}/${_assembly}.dll" --help)
endforeach()
add_test(NAME DesktopHost.ValidateScript
    COMMAND ${CMAKE_CROSSCOMPILING_EMULATOR} "${_root}/${SAGA_DOTNET_HOST_NAME}"
    "${_stage}/tools/SagaScript/sagascript.dll" validate
    --source "${CMAKE_CURRENT_SOURCE_DIR}/Probe.cs" --json)
add_test(NAME DesktopHost.PlatformMatrix COMMAND "${CMAKE_COMMAND}" -P
    "${CMAKE_CURRENT_SOURCE_DIR}/../ManagedRuntimePlatformTests.cmake")
