# SPDX-License-Identifier: MPL-2.0
# meshoptimizer's simplifier and cache optimizers, from the
# Vendor/meshoptimizer submodule pinned to an upstream commit. Only these four
# sources are built. The renderer uses them to make a mesh's coarser levels of
# detail.

function(saga_setup_meshoptimizer_vendor)
    set(_saga_meshopt_root "${SAGA_ROOT}/Vendor/meshoptimizer/src")
    set(_saga_meshopt_sources
        allocator.cpp
        simplifier.cpp
        vcacheoptimizer.cpp
        vfetchoptimizer.cpp
    )
    foreach(_saga_meshopt_file meshoptimizer.h ${_saga_meshopt_sources})
        if(NOT EXISTS "${_saga_meshopt_root}/${_saga_meshopt_file}")
            message(FATAL_ERROR
                "The meshoptimizer submodule is missing. Initialize it with:\n"
                "  git submodule update --init Vendor/meshoptimizer")
        endif()
    endforeach()
    list(TRANSFORM _saga_meshopt_sources PREPEND "${_saga_meshopt_root}/")

    add_library(VendorMeshoptimizer STATIC ${_saga_meshopt_sources})
    target_compile_features(VendorMeshoptimizer PRIVATE cxx_std_17)
    set_target_properties(VendorMeshoptimizer PROPERTIES POSITION_INDEPENDENT_CODE ON)
    # Upstream code keeps upstream's warnings; the engine's flags are not
    # applied to it.
    target_include_directories(VendorMeshoptimizer SYSTEM PUBLIC
        "$<BUILD_INTERFACE:${_saga_meshopt_root}>")
endfunction()
