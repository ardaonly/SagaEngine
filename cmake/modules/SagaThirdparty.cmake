# SPDX-License-Identifier: MPL-2.0
include("${CMAKE_CURRENT_LIST_DIR}/SagaDotnetPlatform.cmake")
# Keep native headers, import library and runtime library in one stable pack
# on the private runtime's major.minor line, even with newer SDKs installed.
function(saga_resolve_dotnet_host root rid runtime_version)
    if(NOT runtime_version MATCHES "^([0-9]+[.][0-9]+)[.][0-9]+$")
        message(FATAL_ERROR "Invalid managed runtime version: ${runtime_version}")
    endif()
    set(_line "${CMAKE_MATCH_1}")
    saga_dotnet_platform("${rid}")

    # A cross build runs dotnet from the build machine's SDK and links a
    # target host pack. Never fall back to a different RID.
    if(SAGA_DOTNET_HOST_PACK_ROOT)
        set(root "${SAGA_DOTNET_HOST_PACK_ROOT}")
    endif()
    set(_pack "${root}/packs/Microsoft.NETCore.App.Host.${rid}")
    file(GLOB _versions RELATIVE "${_pack}" "${_pack}/${_line}.*")
    list(FILTER _versions INCLUDE REGEX "^[0-9]+[.][0-9]+[.][0-9]+$")
    if(NOT _versions)
        message(FATAL_ERROR "No stable .NET ${_line}.x native host pack for ${rid} under ${_pack}")
    endif()
    list(SORT _versions COMPARE NATURAL ORDER DESCENDING)
    list(GET _versions 0 _version)
    set(_native "${_pack}/${_version}/runtimes/${rid}/native")
    foreach(_file IN ITEMS nethost.h hostfxr.h coreclr_delegates.h
            ${SAGA_DOTNET_LINK_NAME} ${SAGA_DOTNET_HOST_PAYLOAD})
        if(NOT EXISTS "${_native}/${_file}" OR IS_DIRECTORY "${_native}/${_file}")
            message(FATAL_ERROR "Incomplete .NET native host pack for ${rid}, missing ${_native}/${_file}")
        endif()
    endforeach()
    # Recompute both paths on reconfigure. Cached find_* results may be for a different SDK.
    set(SAGA_DOTNET_HOST_INCLUDE_DIR "${_native}" PARENT_SCOPE)
    set(SAGA_DOTNET_NETHOST_LIBRARY "${_native}/${SAGA_DOTNET_LINK_NAME}" PARENT_SCOPE)
    message(STATUS "Saga .NET native host: ${rid} -> ${_native}")
endfunction()

function(saga_setup_thirdparty)
    find_package(asio CONFIG REQUIRED)
    find_package(Qt6 CONFIG REQUIRED COMPONENTS Core Gui Widgets Concurrent Network)
    # Qt's lowercase keyword macros (slots, signals, emit) rewrite ordinary names
    # in engine headers. Every target that links Qt uses Q_SLOTS, Q_SIGNALS, Q_EMIT.
    set_property(TARGET Qt6::Core APPEND PROPERTY
        INTERFACE_COMPILE_DEFINITIONS QT_NO_KEYWORDS)
    find_package(Vulkan QUIET)
    find_package(GTest CONFIG REQUIRED)
    find_package(SDL2 CONFIG REQUIRED)
    find_package(miniaudio CONFIG REQUIRED)
    find_package(imgui CONFIG REQUIRED)
    find_package(RmlUi 6.3 EXACT CONFIG REQUIRED)
    find_package(rapidcheck CONFIG REQUIRED)
    find_package(glm CONFIG REQUIRED)
    if(SAGA_ENABLE_JOLT)
        find_package(Jolt CONFIG REQUIRED)
    endif()
    find_package(nlohmann_json CONFIG REQUIRED)
    find_package(OpenSSL REQUIRED COMPONENTS Crypto)
    if(SAGA_ENABLE_TRACY)
        find_package(Tracy CONFIG REQUIRED)
    endif()
    # Publish with the build machine's SDK even when a target sysroot is active.
    find_program(SAGA_DOTNET_EXECUTABLE dotnet REQUIRED NO_CMAKE_FIND_ROOT_PATH)

    set(SAGA_OPENSSL_INCLUDE_DIRS "${OpenSSL_INCLUDE_DIRS}" CACHE INTERNAL
        "OpenSSL include directories for direct validator compilation"
    )
    if(NOT SAGA_OPENSSL_INCLUDE_DIRS)
        string(TOUPPER "${CMAKE_BUILD_TYPE}" _saga_openssl_config)
        set(_saga_openssl_package_var "openssl_PACKAGE_FOLDER_${_saga_openssl_config}")
        if(DEFINED ${_saga_openssl_package_var})
            find_path(SAGA_OPENSSL_INCLUDE_DIR
                NAMES openssl/evp.h
                HINTS "${${_saga_openssl_package_var}}/include"
                NO_DEFAULT_PATH
            )
            set(SAGA_OPENSSL_INCLUDE_DIRS "${SAGA_OPENSSL_INCLUDE_DIR}" CACHE INTERNAL
                "OpenSSL include directories for direct validator compilation"
            )
        endif()
    endif()

    get_filename_component(SAGA_DOTNET_EXECUTABLE_REAL
        "${SAGA_DOTNET_EXECUTABLE}" REALPATH)
    get_filename_component(SAGA_DOTNET_ROOT
        "${SAGA_DOTNET_EXECUTABLE_REAL}" DIRECTORY)

    # Native host pack and private runtime must target the same ABI.
    set(SAGA_DOTNET_HOST_RID "${SAGA_MANAGED_RUNTIME_RID}")

    saga_resolve_dotnet_host("${SAGA_DOTNET_ROOT}" "${SAGA_DOTNET_HOST_RID}"
        "${SAGA_MANAGED_RUNTIME_VERSION}")
    set(SAGA_DOTNET_EXECUTABLE "${SAGA_DOTNET_EXECUTABLE}" CACHE INTERNAL
        "dotnet executable for managed SagaScript bridge builds")
    set(SAGA_DOTNET_ROOT "${SAGA_DOTNET_ROOT}" CACHE INTERNAL
        "dotnet root for native hostfxr/nethost lookup")
    set(SAGA_DOTNET_HOST_RID "${SAGA_DOTNET_HOST_RID}" CACHE INTERNAL
        "dotnet native host runtime identifier")
    set(SAGA_DOTNET_HOST_INCLUDE_DIR "${SAGA_DOTNET_HOST_INCLUDE_DIR}" CACHE INTERNAL
        "dotnet host native include directory")
    set(SAGA_DOTNET_NETHOST_LIBRARY "${SAGA_DOTNET_NETHOST_LIBRARY}" CACHE INTERNAL
        "dotnet nethost library")

    # -- ATL for Diligent static backends ----------------------------------
    # Diligent's D3D12/D3D11 engine factory static libs use ATL (atls.lib).
    # MSVC's ATL headers/libs are NOT on the default linker search path.
    # We do a thorough multi-strategy search to find atls.lib.
    if(MSVC)
        saga_find_atl()
    endif()
endfunction()

function(saga_link_rmlui target_name)
    target_link_libraries(${target_name} PRIVATE RmlUi::Core)
endfunction()

function(saga_link_thirdparty target_name)
    target_link_libraries(${target_name} PRIVATE
        asio::asio
        SDL2::SDL2
        imgui::imgui
        glm::glm
        nlohmann_json::nlohmann_json
    )

    if(DEFINED imgui_RES_DIRS)
        target_include_directories(${target_name} PRIVATE
            ${imgui_RES_DIRS}/bindings
        )
    endif()
endfunction()
