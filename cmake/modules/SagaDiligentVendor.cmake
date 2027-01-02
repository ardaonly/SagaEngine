# SPDX-License-Identifier: MPL-2.0
option(SAGA_USE_VENDOR_DILIGENT "Use vendored DiligentCore source" ON)
option(SAGA_ENABLE_VULKAN "Enable Diligent Vulkan backend" ON)
option(SAGA_ENABLE_OPENGL "Enable Diligent OpenGL backend" ON)
option(SAGA_ENABLE_D3D11 "Enable Diligent D3D11 backend" ON)
option(SAGA_ENABLE_D3D12 "Enable Diligent D3D12 backend" OFF)
option(SAGA_ENABLE_METAL "Enable Diligent Metal backend" OFF)

function(saga_setup_diligent_vendor)
    if(NOT SAGA_USE_VENDOR_DILIGENT)
        message(FATAL_ERROR
            "SAGA_USE_VENDOR_DILIGENT=OFF is not supported in this migration. "
            "DiligentCore is no longer resolved from Conan.")
    endif()

    set(_saga_diligent_root "${SAGA_ROOT}/Vendor/Diligent")
    if(NOT EXISTS "${_saga_diligent_root}/CMakeLists.txt")
        message(FATAL_ERROR
            "Vendored DiligentCore is missing. Initialize the submodule with:\n"
            "  git submodule update --init --recursive Vendor/Diligent\n"
            "Expected CMakeLists.txt at: ${_saga_diligent_root}/CMakeLists.txt")
    endif()

    set(DILIGENT_INSTALL_CORE OFF CACHE BOOL
        "Do not install vendored DiligentCore from SagaEngine builds" FORCE)
    set(DILIGENT_INSTALL_FX OFF CACHE BOOL
        "SagaEngine R1 vendors DiligentCore only, not DiligentFX" FORCE)
    set(DILIGENT_INSTALL_TOOLS OFF CACHE BOOL
        "SagaEngine R1 vendors DiligentCore only, not DiligentTools" FORCE)
    set(DILIGENT_INSTALL_SAMPLES OFF CACHE BOOL
        "SagaEngine R1 vendors DiligentCore only, not Diligent samples" FORCE)

    # Saga's backend switches decide which Diligent backends exist. Without
    # this, Diligent enables every backend the platform supports and exports
    # e.g. D3D12_SUPPORTED=1 on Windows even when SAGA_ENABLE_D3D12 is OFF,
    # so Saga sources include headers of a backend that is never linked.
    foreach(_saga_backend_pair IN ITEMS
            "SAGA_ENABLE_D3D11;DILIGENT_NO_DIRECT3D11"
            "SAGA_ENABLE_D3D12;DILIGENT_NO_DIRECT3D12"
            "SAGA_ENABLE_OPENGL;DILIGENT_NO_OPENGL"
            "SAGA_ENABLE_VULKAN;DILIGENT_NO_VULKAN")
        list(GET _saga_backend_pair 0 _saga_enable_var)
        list(GET _saga_backend_pair 1 _saga_diligent_no_var)
        if(${_saga_enable_var})
            set(${_saga_diligent_no_var} OFF CACHE BOOL
                "Controlled by ${_saga_enable_var}" FORCE)
        else()
            set(${_saga_diligent_no_var} ON CACHE BOOL
                "Controlled by ${_saga_enable_var}" FORCE)
        endif()
    endforeach()

    # Diligent compiles its release builds with /GL (whole program
    # optimization). Only Microsoft's link.exe can read those objects, so
    # with SAGA_FAST_LINK's lld-link the link fails with "is not a native
    # COFF file". Keep Diligent's other release option (AVX2) and drop /GL.
    if(MSVC AND CMAKE_LINKER_TYPE STREQUAL "LLD")
        set(_saga_diligent_release_options "")
        if(SAGA_MANAGED_RUNTIME_RID STREQUAL "win-x64")
            set(_saga_diligent_release_options /arch:AVX2)
        endif()
        set(DILIGENT_MSVC_RELEASE_COMPILE_OPTIONS "${_saga_diligent_release_options}" CACHE STRING
            "Diligent release options without /GL, because lld-link cannot read /GL objects" FORCE)
    endif()

    # Diligent infers AVX2 and NVAPI support from CMAKE_SYSTEM_PROCESSOR.
    # MSVC and AppleClang can target ARM64 from an x64 build machine. Limit
    # the correction to this function and its vendor subdirectory.
    if(SAGA_MANAGED_RUNTIME_RID MATCHES "^(win|osx)-arm64$")
        set(CMAKE_SYSTEM_PROCESSOR arm64)
    elseif(SAGA_MANAGED_RUNTIME_RID MATCHES "^(win|osx)-x64$")
        set(CMAKE_SYSTEM_PROCESSOR x86_64)
    endif()
    add_subdirectory("${_saga_diligent_root}" "${CMAKE_BINARY_DIR}/Vendor/Diligent")

    add_library(VendorDiligent INTERFACE)

    set(_saga_diligent_targets "")
    if(WIN32 AND SAGA_ENABLE_D3D12)
        list(APPEND _saga_diligent_targets
            Diligent-GraphicsEngineD3D12-static
        )
    endif()

    if(SAGA_ENABLE_VULKAN)
        list(APPEND _saga_diligent_targets
            Diligent-GraphicsEngineVk-static
        )
    endif()

    if(SAGA_ENABLE_OPENGL)
        list(APPEND _saga_diligent_targets
            Diligent-GraphicsEngineOpenGL-static
        )
    endif()

    if(WIN32 AND SAGA_ENABLE_D3D11)
        list(APPEND _saga_diligent_targets
            Diligent-GraphicsEngineD3D11-static
        )
    endif()

    set(_saga_resolved_diligent_targets "")
    foreach(_saga_diligent_target IN LISTS _saga_diligent_targets)
        if(TARGET ${_saga_diligent_target})
            list(APPEND _saga_resolved_diligent_targets ${_saga_diligent_target})
        endif()
    endforeach()

    if(NOT _saga_resolved_diligent_targets)
        message(FATAL_ERROR
            "Vendored DiligentCore configured, but no supported graphics engine "
            "targets were found. Checked: ${_saga_diligent_targets}")
    endif()

    target_link_libraries(VendorDiligent INTERFACE
        ${_saga_resolved_diligent_targets}
    )

    target_include_directories(VendorDiligent INTERFACE
        "${_saga_diligent_root}/Common/interface"
        "${_saga_diligent_root}/Graphics/GraphicsTools/interface"
    )

    if(Vulkan_FOUND)
        target_link_libraries(VendorDiligent INTERFACE Vulkan::Vulkan)
    endif()

    if(WIN32)
        target_link_libraries(VendorDiligent INTERFACE
            d3dcompiler.lib
            dxgi.lib
            d3d12.lib
        )
    endif()
endfunction()

function(saga_link_diligent_backend target_name)
    target_link_libraries(${target_name} PRIVATE
        VendorDiligent
    )
endfunction()
