# SPDX-License-Identifier: MPL-2.0
# Unit tests for the version-string rule. Run: cmake -P <this file>
# Covers the release/dev decision and the VERSION bump path, so a release
# can be cut by editing VERSION and tagging, with no other file to touch.

include("${CMAKE_CURRENT_LIST_DIR}/../SagaVersionString.cmake")

set(_failures 0)
function(expect label actual expected)
    if(NOT "${actual}" STREQUAL "${expected}")
        message(SEND_ERROR "${label}: expected '${expected}', got '${actual}'")
    else()
        message(STATUS "ok - ${label}")
    endif()
endfunction()

# Untagged commit: development build stamped with the commit.
saga_compute_version_string(VERSION 0.0.11 COMMIT abc12345 TAGS "" OUT_VAR v OUT_KIND k)
expect("untagged commit is dev" "${v}|${k}" "0.0.11-dev+abc12345|dev")

# Commit tagged with the matching vX.Y.Z: release build, plain version.
saga_compute_version_string(VERSION 0.0.11 COMMIT abc12345 TAGS v0.0.11 OUT_VAR v OUT_KIND k)
expect("matching tag is release" "${v}|${k}" "0.0.11|release")

# A tag that does not match VERSION never makes a release.
saga_compute_version_string(VERSION 0.0.12 COMMIT abc12345 TAGS v0.0.11 OUT_VAR v OUT_KIND k)
expect("stale tag stays dev" "${v}|${k}" "0.0.12-dev+abc12345|dev")

# Several tags on one commit: the matching one wins.
saga_compute_version_string(VERSION 1.2.3 COMMIT ffff0000 TAGS "v1.2.2;v1.2.3;archive/x" OUT_VAR v OUT_KIND k)
expect("matching tag among many" "${v}|${k}" "1.2.3|release")

# Tags without the v prefix are not version tags.
saga_compute_version_string(VERSION 1.2.3 COMMIT ffff0000 TAGS "1.2.3" OUT_VAR v OUT_KIND k)
expect("unprefixed tag ignored" "${v}|${k}" "1.2.3-dev+ffff0000|dev")

# Source without git (zip download): still a dev build, honestly marked.
saga_compute_version_string(VERSION 0.0.11 COMMIT "" OUT_VAR v OUT_KIND k)
expect("no git is dev+unknown" "${v}|${k}" "0.0.11-dev+unknown|dev")

# Version bump: the new VERSION flows straight through, nothing else changes.
foreach(_bump IN ITEMS 0.0.12 0.1.0 1.0.0 10.20.30)
    saga_compute_version_string(VERSION ${_bump} COMMIT 1234abcd TAGS v${_bump} OUT_VAR v)
    expect("bump to ${_bump} releases as ${_bump}" "${v}" "${_bump}")
    saga_compute_version_string(VERSION ${_bump} COMMIT 1234abcd OUT_VAR v)
    expect("bump to ${_bump} dev build" "${v}" "${_bump}-dev+1234abcd")
endforeach()

# Malformed VERSION values must be rejected; checked in a child process
# because the rule stops with FATAL_ERROR.
foreach(_bad IN ITEMS "1.2" "v1.2.3" "1.2.3-rc1" "1.2.3 " "")
    file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/_saga_version_bad.cmake"
        "include(\"${CMAKE_CURRENT_LIST_DIR}/../SagaVersionString.cmake\")\n"
        "saga_compute_version_string(VERSION \"${_bad}\" COMMIT x OUT_VAR v)\n")
    execute_process(
        COMMAND ${CMAKE_COMMAND} -P "${CMAKE_CURRENT_BINARY_DIR}/_saga_version_bad.cmake"
        RESULT_VARIABLE _result OUTPUT_QUIET ERROR_QUIET)
    if(_result EQUAL 0)
        message(SEND_ERROR "malformed VERSION '${_bad}' was accepted")
    else()
        message(STATUS "ok - rejects malformed VERSION '${_bad}'")
    endif()
endforeach()
file(REMOVE "${CMAKE_CURRENT_BINARY_DIR}/_saga_version_bad.cmake")

saga_editor_preview_label("Stable\n" label)
expect("stable hides the preview" "${label}" "")
foreach(_preview IN ITEMS "Pre-Alpha 1" "Alpha 2" "Beta 10" "RC 1")
    saga_editor_preview_label(" ${_preview}\r\n" label)
    expect("preview label" "${label}" "${_preview}")
endforeach()

foreach(_bad IN ITEMS "" "Pre-Alpha" "Beta 0" "Stable 1" "Beta 1\nRC 2")
    set(_script "${CMAKE_CURRENT_BINARY_DIR}/_saga_bad_channel.cmake")
    file(WRITE "${_script}"
        "include(\"${CMAKE_CURRENT_LIST_DIR}/../SagaVersionString.cmake\")\n"
        "saga_editor_preview_label(\"${_bad}\" label)\n")
    execute_process(COMMAND ${CMAKE_COMMAND} -P "${_script}"
        RESULT_VARIABLE _result OUTPUT_QUIET ERROR_QUIET)
    file(REMOVE "${_script}")
    if(_result EQUAL 0)
        message(SEND_ERROR "invalid preview channel '${_bad}' was accepted")
    endif()
endforeach()
