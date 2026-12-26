# SPDX-License-Identifier: MPL-2.0
# Box2D, the 2D physics engine, from the Vendor/box2d submodule pinned to an
# upstream release. Only its src/ and include/ files are built; its own build
# files, samples and tests are not used. A 2D scene's bodies, shapes and
# character moves run on it; 3D scenes keep the engine's own physics.

function(saga_setup_box2d_vendor)
    set(_saga_box2d_root "${SAGA_ROOT}/Vendor/box2d")
    if(NOT EXISTS "${_saga_box2d_root}/include/box2d/box2d.h" OR
       NOT EXISTS "${_saga_box2d_root}/src/physics_world.c")
        message(FATAL_ERROR
            "The Box2D submodule is missing. Initialize it with:\n"
            "  git submodule update --init Vendor/box2d")
    endif()
    # The engine is C++; Box2D is C17. The C language is enabled by the
    # top-level CMakeLists.txt, since a function cannot enable it.
    if(NOT CMAKE_C_COMPILER_LOADED)
        message(FATAL_ERROR "Box2D needs the C language: call enable_language(C) before saga_setup_box2d_vendor().")
    endif()
    file(GLOB _saga_box2d_sources CONFIGURE_DEPENDS "${_saga_box2d_root}/src/*.c")
    # MSVC's C before Visual Studio 2022 17.9 has no __typeof__, which one
    # upstream macro needs; that file is built through a copy of the macro
    # that swaps bytes instead.
    if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" AND CMAKE_C_COMPILER_VERSION VERSION_LESS 19.39)
        list(REMOVE_ITEM _saga_box2d_sources "${_saga_box2d_root}/src/dynamic_tree.c")
        list(APPEND _saga_box2d_sources "${SAGA_ROOT}/cmake/vendor/box2d_dynamic_tree_msvc.c")
    endif()

    add_library(VendorBox2D STATIC ${_saga_box2d_sources})
    set_target_properties(VendorBox2D PROPERTIES
        C_STANDARD 17
        C_STANDARD_REQUIRED YES
        C_EXTENSIONS YES
        C_VISIBILITY_PRESET hidden
        POSITION_INDEPENDENT_CODE ON)
    target_include_directories(VendorBox2D
        SYSTEM PUBLIC "$<BUILD_INTERFACE:${_saga_box2d_root}/include>"
        PRIVATE "${_saga_box2d_root}/src")
    # Box2D is deterministic only when no multiply-add is fused, the same
    # rule upstream builds with.
    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        if(CMAKE_C_COMPILER_FRONTEND_VARIANT STREQUAL "MSVC")
            target_compile_options(VendorBox2D PRIVATE /clang:-ffp-contract=off)
        else()
            target_compile_options(VendorBox2D PRIVATE -ffp-contract=off)
        endif()
    endif()
    if(MSVC AND NOT CMAKE_C_COMPILER_ID STREQUAL "Clang" AND
       CMAKE_C_COMPILER_ARCHITECTURE_ID MATCHES "^(x64|X86)$")
        # Upstream builds its eight-wide contact solver with AVX2 and picks
        # it at run time only when the processor has it.
        set_source_files_properties("${_saga_box2d_root}/src/contact_solver_w8.c"
            PROPERTIES COMPILE_OPTIONS "/arch:AVX2")
    endif()
    # Upstream code keeps upstream's warnings; the engine's flags are not
    # applied to it.
    if(UNIX AND NOT APPLE)
        target_link_libraries(VendorBox2D PUBLIC m)
    endif()
endfunction()
