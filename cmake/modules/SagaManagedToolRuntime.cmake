# SPDX-License-Identifier: MPL-2.0
include("${CMAKE_CURRENT_LIST_DIR}/SagaDotnetPlatform.cmake")

# Resolve the compiler target, not the machine running CMake. A 64-bit
# pointer alone does not distinguish Windows ARM64 from x64.
function(saga_managed_target_rid out)
    set(_arch "${CMAKE_SYSTEM_PROCESSOR}")
    if(CMAKE_SYSTEM_NAME STREQUAL "Darwin" AND CMAKE_OSX_ARCHITECTURES)
        list(LENGTH CMAKE_OSX_ARCHITECTURES _slices)
        if(NOT _slices EQUAL 1)
            message(FATAL_ERROR "Build one macOS architecture at a time. Each .NET host has one architecture.")
        endif()
        set(_arch "${CMAKE_OSX_ARCHITECTURES}")
    elseif(CMAKE_CXX_COMPILER_ARCHITECTURE_ID)
        set(_arch "${CMAKE_CXX_COMPILER_ARCHITECTURE_ID}")
    endif()
    string(TOLOWER "${_arch}" _arch)
    if(_arch MATCHES "^(amd64|x86_64|x64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_cpu x64)
    elseif(_arch MATCHES "^(aarch64|arm64)$" AND CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(_cpu arm64)
    elseif(_arch MATCHES "^(x86|i[3-6]86)$" AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(_cpu x86)
    else()
        message(FATAL_ERROR "Unsupported managed tool architecture: ${_arch} (${CMAKE_SIZEOF_VOID_P}-byte pointers)")
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Windows")
        set(_os win)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        set(_os linux)
    elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
        set(_os osx)
    else()
        message(FATAL_ERROR "Unsupported managed tool platform: ${CMAKE_SYSTEM_NAME}")
    endif()
    set(${out} "${_os}-${_cpu}" PARENT_SCOPE)
endfunction()

function(saga_configure_managed_manifest)
    file(READ "${SAGA_ROOT}/Config/managed-tool-runtime.json" _manifest)
    saga_managed_target_rid(_rid)
    if(SAGA_EXPECTED_RID AND NOT _rid STREQUAL SAGA_EXPECTED_RID)
        message(FATAL_ERROR "Expected ${SAGA_EXPECTED_RID}, but the compiler targets ${_rid}")
    endif()
    saga_dotnet_platform("${_rid}")
    string(JSON _default GET "${_manifest}" rid)
    if(NOT _rid STREQUAL _default)
        string(JSON _asset ERROR_VARIABLE _error GET "${_manifest}" platformAssets "${_rid}")
        if(_error)
            message(FATAL_ERROR "Config/managed-tool-runtime.json has no pinned asset for ${_rid}")
        endif()
        string(JSON _manifest SET "${_manifest}" rid "\"${_rid}\"")
        string(JSON _manifest SET "${_manifest}" asset "${_asset}")
    endif()
    string(JSON _url GET "${_manifest}" asset url)
    string(JSON _hash GET "${_manifest}" asset sha512)
    string(LENGTH "${_hash}" _length)
    string(JSON _version GET "${_manifest}" runtimeVersion)
    get_filename_component(_name "${_url}" NAME)
    if(NOT _name STREQUAL "dotnet-runtime-${_version}-${_rid}.${SAGA_DOTNET_ARCHIVE_EXTENSION}" OR
       NOT _length EQUAL 128 OR NOT _hash MATCHES "^[0-9a-fA-F]+$")
        message(FATAL_ERROR "Invalid managed runtime asset for ${_rid}")
    endif()
    string(JSON _resolved ERROR_VARIABLE _error REMOVE "${_manifest}" platformAssets)
    if(NOT _error)
        set(_manifest "${_resolved}")
    endif()

    # Bind generated identities by id, independent of array order.
    set(_required ProjectKit Script Packager)
    string(JSON _count LENGTH "${_manifest}" tools)
    math(EXPR _last "${_count} - 1")
    foreach(_i RANGE 0 ${_last})
        string(JSON _id GET "${_manifest}" tools ${_i} id)
        if(NOT _id IN_LIST _required)
            message(FATAL_ERROR "Unknown or duplicate managed tool id: ${_id}")
        endif()
        list(REMOVE_ITEM _required "${_id}")
        string(TOUPPER "${_id}" _key)
        foreach(_field IN ITEMS directory assembly)
            string(JSON _value GET "${_manifest}" tools ${_i} ${_field})
            if(NOT _value MATCHES "^[A-Za-z0-9_][A-Za-z0-9_.-]*$")
                message(FATAL_ERROR "Invalid ${_field} for managed tool ${_id}")
            endif()
            string(TOUPPER "${_field}" _suffix)
            set(SAGA_MANAGED_${_key}_${_suffix} "${_value}" PARENT_SCOPE)
        endforeach()
    endforeach()
    if(_required)
        message(FATAL_ERROR "Missing managed tool ids: ${_required}")
    endif()

    string(JSON _framework GET "${_manifest}" framework)
    string(JSON _tfm GET "${_manifest}" targetFramework)
    string(JSON _minimum GET "${_manifest}" minimumRuntimeVersion)
    set(_output "${CMAKE_BINARY_DIR}/generated/managed-tool-runtime.json")
    file(CONFIGURE OUTPUT "${_output}" CONTENT "${_manifest}\n" @ONLY)
    set(SAGA_MANAGED_TOOL_RUNTIME_RESOLVED_MANIFEST "${_output}" PARENT_SCOPE)
    set(SAGA_MANAGED_TOOL_RUNTIME_MANIFEST_JSON "${_manifest}" PARENT_SCOPE)
    set(SAGA_MANAGED_FRAMEWORK "${_framework}" PARENT_SCOPE)
    set(SAGA_MANAGED_TARGET_FRAMEWORK "${_tfm}" PARENT_SCOPE)
    set(SAGA_MANAGED_MINIMUM_RUNTIME_VERSION "${_minimum}" PARENT_SCOPE)
    set(SAGA_MANAGED_RUNTIME_VERSION "${_version}" PARENT_SCOPE)
    set(SAGA_MANAGED_RUNTIME_RID "${_rid}" PARENT_SCOPE)
    set(SAGA_MANAGED_SOURCE_RID "${_default}" PARENT_SCOPE)
    set(SAGA_MANAGED_RUNTIME_ARCHIVE_SHA512 "${_hash}" PARENT_SCOPE)
endfunction()

function(saga_setup_managed_tool_runtime)
    file(GLOB_RECURSE _managed_tool_sources CONFIGURE_DEPENDS
        "${SAGA_ROOT}/Tools/SagaProjectKit/*.cs"
        "${SAGA_ROOT}/Tools/SagaScript/*.cs"
        "${SAGA_ROOT}/Tools/SagaPackager/*.cs")
    saga_dotnet_platform("${SAGA_MANAGED_RUNTIME_RID}")

    set(SAGA_MANAGED_TOOL_RUNTIME_STAGE
        "${CMAKE_BINARY_DIR}/ManagedToolRuntime"
        CACHE PATH "Saga-owned managed tool runtime stage")
    set(SAGA_MANAGED_TOOL_RUNTIME_CACHE
        "${CMAKE_BINARY_DIR}/downloads"
        CACHE PATH "Preseedable cache for the pinned Saga managed runtime archive")
    set(_archive
        "${SAGA_MANAGED_TOOL_RUNTIME_CACHE}/dotnet-runtime-${SAGA_MANAGED_RUNTIME_VERSION}-${SAGA_MANAGED_RUNTIME_RID}.${SAGA_DOTNET_ARCHIVE_EXTENSION}")
    set(_stamp "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/.stage-complete")

    add_custom_command(
        OUTPUT "${_stamp}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory
            "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaProjectKit"
            "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaScript"
            "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaPackager"
        COMMAND "${SAGA_DOTNET_EXECUTABLE}" publish
            "${SAGA_ROOT}/Tools/SagaProjectKit/SagaProjectKit.csproj"
            --configuration Release --verbosity minimal
            --no-self-contained -p:UseAppHost=false
            --output "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaProjectKit"
        COMMAND "${SAGA_DOTNET_EXECUTABLE}" publish
            "${SAGA_ROOT}/Tools/SagaScript/SagaScript.csproj"
            --configuration Release --verbosity minimal
            --no-self-contained -p:UseAppHost=false
            --output "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaScript"
        COMMAND "${SAGA_DOTNET_EXECUTABLE}" publish
            "${SAGA_ROOT}/Tools/SagaPackager/SagaPackager.csproj"
            --configuration Release --verbosity minimal
            --no-self-contained -p:UseAppHost=false
            --output "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/SagaPackager"
        COMMAND "${CMAKE_COMMAND}"
            "-DSAGA_RUNTIME_ARCHIVE=${_archive}"
            "-DSAGA_STAGE_ROOT=${SAGA_MANAGED_TOOL_RUNTIME_STAGE}"
            "-DSAGA_MANIFEST=${SAGA_MANAGED_TOOL_RUNTIME_RESOLVED_MANIFEST}"
            -P "${SAGA_ROOT}/cmake/scripts/StageManagedToolRuntime.cmake"
        DEPENDS
            "${SAGA_ROOT}/Config/managed-tool-runtime.json"
            "${SAGA_MANAGED_TOOL_RUNTIME_RESOLVED_MANIFEST}"
            "${SAGA_ROOT}/cmake/scripts/StageManagedToolRuntime.cmake"
            "${SAGA_ROOT}/cmake/modules/SagaDotnetPlatform.cmake"
            "${SAGA_ROOT}/Tools/SagaProjectKit/SagaProjectKit.csproj"
            "${SAGA_ROOT}/Tools/SagaScript/SagaScript.csproj"
            "${SAGA_ROOT}/Tools/SagaPackager/SagaPackager.csproj"
            "${SAGA_ROOT}/Engine/Content/Runtime/UI/Components/mark.rml"
            "${SAGA_ROOT}/Engine/Content/Runtime/UI/Components/rows.rcss"
            ${_managed_tool_sources}
        COMMENT "Publishing Saga managed tools and staging .NET ${SAGA_MANAGED_RUNTIME_VERSION}"
        VERBATIM)

    add_custom_target(SagaManagedToolRuntimeStage DEPENDS "${_stamp}")
    set_target_properties(SagaManagedToolRuntimeStage PROPERTIES FOLDER "Distribution")

    if(TARGET Saga)
        add_dependencies(Saga SagaManagedToolRuntimeStage)
    endif()
endfunction()
