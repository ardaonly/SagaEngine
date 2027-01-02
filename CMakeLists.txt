cmake_minimum_required(VERSION 3.28)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
    message(FATAL_ERROR "In-source builds are not permitted. Run CMake from a separate build directory.")
endif()

file(READ "${CMAKE_SOURCE_DIR}/VERSION" SAGA_PROJECT_VERSION)
string(STRIP "${SAGA_PROJECT_VERSION}" SAGA_PROJECT_VERSION)
project(SagaEngine VERSION ${SAGA_PROJECT_VERSION} LANGUAGES CXX)

# The engine uses no C++20 modules. Module scanning adds a dependency pass
# that sccache with GCC cannot handle ("must specify either -M or -MM").
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

# Sanitizer builds for the test workflow, e.g. -DSAGA_SANITIZE=address,undefined.
# Applies to every target Saga builds; Conan packages stay uninstrumented.
set(SAGA_SANITIZE "" CACHE STRING "Comma-separated -fsanitize list (GCC/Clang), or address (MSVC)")
if(SAGA_SANITIZE)
    if(MSVC)
        add_compile_options(/fsanitize=${SAGA_SANITIZE} /Zi)
        # Conan-built libraries carry no container annotations.
        add_compile_definitions(_DISABLE_STRING_ANNOTATION _DISABLE_VECTOR_ANNOTATION)
    else()
        add_compile_options(-fsanitize=${SAGA_SANITIZE} -fno-omit-frame-pointer -fno-sanitize-recover=all)
        if(SAGA_SANITIZE MATCHES "undefined")
            # This check needs type information, which the graphics vendor's
            # shader compilers are built without, so nothing would link.
            add_compile_options(-fno-sanitize=vptr)
        endif()
        add_link_options(-fsanitize=${SAGA_SANITIZE})
    endif()
endif()

# Coverage builds for the Deep checks workflow (GCC/Clang): every test run
# leaves .gcda counters next to the objects, which gcovr turns into a report.
option(SAGA_COVERAGE "Instrument Saga's own code for line coverage (GCC/Clang)" OFF)
if(SAGA_COVERAGE)
    if(MSVC)
        message(FATAL_ERROR "SAGA_COVERAGE needs GCC or Clang")
    endif()
    add_compile_options(--coverage -fprofile-update=atomic)
    add_link_options(--coverage)
endif()

# Faster linkers for CI, where every run links from scratch: mold on Linux,
# LLVM's lld-link on Windows. Off by default; the CI tool actions install the
# linker and turn it on through the SAGA_FAST_LINK environment variable. A
# missing linker only prints a warning and keeps the default one.
set(_saga_fast_link_default OFF)
if(DEFINED ENV{SAGA_FAST_LINK})
    set(_saga_fast_link_default "$ENV{SAGA_FAST_LINK}")
endif()
option(SAGA_FAST_LINK "Link with mold (GCC/Clang) or lld-link (MSVC)" ${_saga_fast_link_default})
if(SAGA_FAST_LINK)
    if(MSVC)
        find_program(SAGA_LLD_LINK lld-link)
        set(_saga_fast_linker LLD)
        set(_saga_fast_linker_path "${SAGA_LLD_LINK}")
    else()
        find_program(SAGA_MOLD mold)
        set(_saga_fast_linker MOLD)
        set(_saga_fast_linker_path "${SAGA_MOLD}")
    endif()
    if(NOT _saga_fast_linker_path)
        message(WARNING "SAGA_FAST_LINK: ${_saga_fast_linker} linker not found; using the default linker")
    elseif(CMAKE_VERSION VERSION_LESS 3.29)
        if(MSVC)
            message(WARNING "SAGA_FAST_LINK needs CMake 3.29 or newer with MSVC; using the default linker")
        else()
            add_link_options(-fuse-ld=mold)
            message(STATUS "Linker: mold (${_saga_fast_linker_path})")
        endif()
    else()
        set(CMAKE_LINKER_TYPE ${_saga_fast_linker})
        message(STATUS "Linker: ${_saga_fast_linker} (${_saga_fast_linker_path})")
    endif()
endif()

set(SAGA_ROOT "${CMAKE_SOURCE_DIR}" CACHE PATH "Engine root directory" FORCE)
message(STATUS "Engine root: ${SAGA_ROOT}")

set(CMAKE_MODULE_PATH "${CMAKE_SOURCE_DIR}/cmake/modules")

include(SagaManagedToolRuntime)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SAGA_ROOT}/Config/managed-tool-runtime.json")
saga_configure_managed_manifest()
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated")
configure_file(
    "${SAGA_ROOT}/cmake/templates/SagaManagedToolRuntimeConfig.h.in"
    "${CMAKE_BINARY_DIR}/generated/SagaManagedToolRuntimeConfig.h"
    @ONLY)
include_directories("${CMAKE_BINARY_DIR}/generated")

option(SAGA_WITH_EDITORLAB_DEV_PANEL "Mount the dev-only EditorLab panel in Saga" OFF)

include(SagaVersioning)
include(SagaCompilerFlags)
include(SagaFindATL)
include(SagaThirdparty)
include(SagaDiligentVendor)
include(SagaMeshoptimizerVendor)
include(SagaBox2DVendor)
include(SagaEmbedText)
include(SagaModule)
include(CTest)
include(SagaGraphicsTargets)
include(SagaTargets)
include(SagaTests)
include(SagaInstallGraphics)
include(SagaInstall)
include(SagaAssets)
include(SagaDistribution)
include(SagaNativeAotToolchain)
include(SagaSampleEvidence)
include(SagaWindowsManifest)

saga_configure_executable_output_directory()
saga_init_versioning()
saga_setup_thirdparty()
saga_setup_diligent_vendor()
saga_setup_meshoptimizer_vendor()
# Box2D is written in C; the rest of the engine is C++.
enable_language(C)
saga_setup_box2d_vendor()
saga_register_source_modules()

saga_create_graphics_targets()
saga_create_engine_targets()
saga_setup_managed_tool_runtime()
saga_setup_native_aot_toolchain()
saga_setup_tests()
saga_setup_assets()
saga_setup_install()
saga_setup_distribution()
saga_setup_sample_executable_evidence()
saga_finalize_test_suites()
saga_apply_windows_manifest()
saga_assert_diligent_graphics_backend_single_owner()

message(STATUS "SagaEngine ${SAGA_ENGINE_VERSION}")
message(STATUS "Build: ${CMAKE_BUILD_TYPE}")
message(STATUS "Reproducible: ${SAGA_BUILD_REPRODUCIBLE}")
