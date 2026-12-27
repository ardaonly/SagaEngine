# SPDX-License-Identifier: MPL-2.0
# --- SagaWindowsManifest.cmake ----------------------------------------------
#
# Every Windows program that Saga builds, tests included, carries
# cmake/templates/saga_windows.manifest. Its activeCodePage makes narrow text
# UTF-8 in the process, so std::string paths, argv, CreateProcessA and the
# JSON that Saga and its .NET tools trade mean the same thing on Windows as on
# Linux. A program built without it turned a user folder with a Turkish letter
# into a path that does not exist. Tests carry it too, so they run under the
# same rule as the product.

function(_saga_collect_first_party_executables directory out_var)
    set(_found)
    get_property(_targets DIRECTORY "${directory}" PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_target IN LISTS _targets)
        get_target_property(_type ${_target} TYPE)
        if(NOT _type STREQUAL "EXECUTABLE")
            continue()
        endif()
        get_target_property(_imported ${_target} IMPORTED)
        if(_imported)
            continue()
        endif()
        get_target_property(_source_dir ${_target} SOURCE_DIR)
        file(RELATIVE_PATH _relative "${SAGA_ROOT}" "${_source_dir}")
        # Vendor/ and fetched dependencies keep their own manifests.
        if(_relative MATCHES "^(\\.\\.|Vendor/|Vendor$)" OR
           _source_dir MATCHES "/_deps/")
            continue()
        endif()
        list(APPEND _found ${_target})
    endforeach()
    get_property(_children DIRECTORY "${directory}" PROPERTY SUBDIRECTORIES)
    foreach(_child IN LISTS _children)
        _saga_collect_first_party_executables("${_child}" _child_found)
        list(APPEND _found ${_child_found})
    endforeach()
    set(${out_var} ${_found} PARENT_SCOPE)
endfunction()

function(saga_apply_windows_manifest)
    if(NOT MSVC)
        return()
    endif()
    set(_manifest "${SAGA_ROOT}/cmake/templates/saga_windows.manifest")
    _saga_collect_first_party_executables("${SAGA_ROOT}" _executables)
    foreach(_target IN LISTS _executables)
        get_target_property(_sources ${_target} SOURCES)
        if(NOT _manifest IN_LIST _sources)
            target_sources(${_target} PRIVATE "${_manifest}")
        endif()
    endforeach()
    list(LENGTH _executables _count)
    message(STATUS "Windows manifest (UTF-8, long paths): ${_count} programs")
endfunction()
