# SPDX-License-Identifier: MPL-2.0

# MSVC refuses std::aligned_storage for types aligned beyond max_align_t
# (8 bytes) unless told which layout to use; std::stable_sort uses it for
# its buffer, so sorting any 16-byte-aligned record (SIMD matrices) stops
# the build. Everything is built from source, so the correct, conforming
# layout is safe.
if(MSVC)
    add_compile_definitions(_ENABLE_EXTENDED_ALIGNED_STORAGE)
endif()

function(saga_apply_compiler_flags target_name)
    target_compile_features(${target_name} PUBLIC cxx_std_20)
    
    # A coverage report opens the source files, so it needs their real paths.
    if(SAGA_BUILD_REPRODUCIBLE AND NOT SAGA_COVERAGE)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
            target_compile_options(${target_name} PRIVATE /Brepro)
        elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang|GNU")
            target_compile_options(${target_name} PRIVATE -fno-ident -ffile-prefix-map=${CMAKE_SOURCE_DIR}=/saga)
        endif()
    endif()
    
    target_compile_options(${target_name} PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/MP>
        $<$<CXX_COMPILER_ID:MSVC>:/Zc:__cplusplus>
        $<$<CXX_COMPILER_ID:MSVC>:/Zc:preprocessor>
        $<$<CXX_COMPILER_ID:MSVC>:/permissive->
        $<$<CXX_COMPILER_ID:MSVC>:/W4>
        $<$<CXX_COMPILER_ID:GNU>:-Wall>
        $<$<CXX_COMPILER_ID:GNU>:-Wextra>
        $<$<CXX_COMPILER_ID:GNU>:-Wpedantic>
        $<$<CXX_COMPILER_ID:GNU>:-fdiagnostics-color=always>
        $<$<CXX_COMPILER_ID:Clang>:-Wall -Wextra -Wpedantic -fdiagnostics-color=always>
    )

    target_compile_definitions(${target_name} PRIVATE
        $<$<CONFIG:Debug>:SAGA_DEBUG>
        $<$<CONFIG:Release>:SAGA_RELEASE>
        $<$<CONFIG:RelWithDebInfo>:SAGA_RELWITHDEBINFO>
        $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
        $<$<CXX_COMPILER_ID:MSVC>:_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS>
        $<$<PLATFORM_ID:Windows>:_WIN32_WINNT=0x0601>
    )

    if(SAGA_ENABLE_PROFILING OR SAGA_ENABLE_TRACY)
        target_compile_definitions(${target_name} PRIVATE SAGA_PROFILING_ENABLED)
    endif()
    if(SAGA_ENABLE_PROFILING AND CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(${target_name} PRIVATE /PROFILE)
    endif()
    
    if(SAGA_ENABLE_LTO AND CMAKE_BUILD_TYPE STREQUAL "Release")
        include(CheckIPOSupported)
        check_ipo_supported(RESULT lto_supported OUTPUT lto_error)
        if(lto_supported)
            set_property(TARGET ${target_name} PROPERTY INTERPROCEDURAL_OPTIMIZATION TRUE)
        endif()
    endif()

    target_include_directories(${target_name} PRIVATE
        ${CMAKE_BINARY_DIR}/generated
    )
endfunction()
