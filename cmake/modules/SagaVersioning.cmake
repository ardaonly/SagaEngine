# SPDX-License-Identifier: MPL-2.0
# Build version stamping. The root VERSION file is the single source of truth;
# see SagaWiki/library/toolchain/build-package-publish.md for how a release is cut.

include("${CMAKE_CURRENT_LIST_DIR}/../scripts/SagaVersionString.cmake")

# Make configure re-run when the given git-internal file changes.
function(_saga_version_watch_git_path git_path)
    execute_process(
        COMMAND ${GIT_EXECUTABLE} rev-parse --git-path ${git_path}
        WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
        OUTPUT_VARIABLE _file
        OUTPUT_STRIP_TRAILING_WHITESPACE
        ERROR_QUIET
    )
    if(_file AND NOT IS_ABSOLUTE "${_file}")
        set(_file "${CMAKE_SOURCE_DIR}/${_file}")
    endif()
    if(_file AND EXISTS "${_file}")
        set_property(DIRECTORY "${CMAKE_SOURCE_DIR}" APPEND PROPERTY
            CMAKE_CONFIGURE_DEPENDS "${_file}")
    endif()
endfunction()

function(saga_init_versioning)
    set(_channel_file "${CMAKE_SOURCE_DIR}/Config/ReleaseChannel.txt")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/VERSION" "${_channel_file}")
    file(READ "${_channel_file}" _channel)
    saga_editor_preview_label("${_channel}" SAGA_EDITOR_PREVIEW_LABEL)

    set(_commit "")
    set(_tags "")

    find_package(Git QUIET)
    if(Git_FOUND)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} rev-parse --short=8 HEAD
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE _commit
            OUTPUT_STRIP_TRAILING_WHITESPACE
            RESULT_VARIABLE _git_result
            ERROR_QUIET
        )
        if(NOT _git_result EQUAL 0)
            set(_commit "")
        endif()
    endif()

    if(NOT _commit STREQUAL "")
        execute_process(
            COMMAND ${GIT_EXECUTABLE} tag --points-at HEAD --list "v*"
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE _tags
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        string(REPLACE "\n" ";" _tags "${_tags}")

        # Re-run configure when HEAD moves (commit, checkout, tag) so the
        # stamped commit never goes stale. Only the generated header changes,
        # so this rebuilds the few files that include it, not the engine.
        _saga_version_watch_git_path(HEAD)
        _saga_version_watch_git_path(packed-refs)
        execute_process(
            COMMAND ${GIT_EXECUTABLE} symbolic-ref -q HEAD
            WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
            OUTPUT_VARIABLE _ref
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET
        )
        if(_ref)
            _saga_version_watch_git_path(${_ref})
        endif()
    endif()

    saga_compute_version_string(
        VERSION "${CMAKE_PROJECT_VERSION}"
        COMMIT "${_commit}"
        TAGS ${_tags}
        OUT_VAR SAGA_VERSION_STRING
        OUT_KIND SAGA_VERSION_KIND)

    set(SAGA_GIT_COMMIT "${_commit}")
    if(SAGA_GIT_COMMIT STREQUAL "")
        set(SAGA_GIT_COMMIT "unknown")
    endif()

    # Code reads the version from this header instead of compile definitions,
    # so a new commit does not change every target's command line.
    configure_file(
        "${CMAKE_SOURCE_DIR}/cmake/templates/SagaBuildVersion.h.in"
        "${CMAKE_BINARY_DIR}/generated/SagaEngine/BuildVersion.h"
        @ONLY)

    message(STATUS "SagaEngine version: ${SAGA_VERSION_STRING} (${SAGA_VERSION_KIND})")

    # SAGA_ENGINE_VERSION stays the plain MAJOR.MINOR.PATCH from VERSION.
    set(SAGA_ENGINE_VERSION "${CMAKE_PROJECT_VERSION}" PARENT_SCOPE)
    set(SAGA_VERSION_STRING "${SAGA_VERSION_STRING}" PARENT_SCOPE)
    set(SAGA_VERSION_KIND "${SAGA_VERSION_KIND}" PARENT_SCOPE)
    set(SAGA_GIT_COMMIT "${SAGA_GIT_COMMIT}" PARENT_SCOPE)

    option(SAGA_BUILD_REPRODUCIBLE "Enable reproducible builds" OFF)
    option(SAGA_ENABLE_PROFILING   "Enable profiling"           OFF)
    option(SAGA_ENABLE_TRACY
        "Send SAGA_PROFILE_* zones to the Tracy profiler (on demand)" OFF)
    option(SAGA_ENABLE_LTO         "Enable LTO on Release"      OFF)
    option(SAGA_ENABLE_JOLT        "Build the Jolt rigid body module and Sandbox scenes" OFF)
endfunction()
