# SPDX-License-Identifier: MPL-2.0
# Pure version-string rule, shared by the build and its tests.
#
# The root VERSION file is the only place a version number is written.
#   - A build of a commit tagged exactly v<VERSION> is a release: "0.0.12".
#   - Anything else is a development build: "0.0.12-dev+<commit>".
# No other input (branch name, date, CI variables) changes the result.

# A script run with cmake -P sets no policies, and CMake before 4.0 then
# rejects IN_LIST. The function keeps the policies in effect where it is
# defined, so this file sets the one it needs itself.
cmake_policy(SET CMP0057 NEW)

function(saga_compute_version_string)
    cmake_parse_arguments(ARG "" "VERSION;COMMIT;OUT_VAR;OUT_KIND" "TAGS" ${ARGN})

    if(NOT ARG_VERSION MATCHES "^[0-9]+\\.[0-9]+\\.[0-9]+$")
        message(FATAL_ERROR
            "VERSION must be MAJOR.MINOR.PATCH (digits only), got '${ARG_VERSION}'")
    endif()

    if("v${ARG_VERSION}" IN_LIST ARG_TAGS)
        set(_string "${ARG_VERSION}")
        set(_kind "release")
    else()
        set(_commit "${ARG_COMMIT}")
        if(_commit STREQUAL "")
            set(_commit "unknown")
        endif()
        set(_string "${ARG_VERSION}-dev+${_commit}")
        set(_kind "dev")
    endif()

    set(${ARG_OUT_VAR} "${_string}" PARENT_SCOPE)
    if(ARG_OUT_KIND)
        set(${ARG_OUT_KIND} "${_kind}" PARENT_SCOPE)
    endif()
endfunction()

# Keep the editor's preview channel independent of Git tags and build IDs.
function(saga_editor_preview_label channel output)
    string(STRIP "${channel}" _label)
    if(_label STREQUAL "Stable")
        set(_label "")
    elseif(NOT _label MATCHES "^(Pre-Alpha|Alpha|Beta|RC) [1-9][0-9]*$")
        message(FATAL_ERROR
            "Config/ReleaseChannel.txt must contain Stable or a numbered preview "
            "(Pre-Alpha 1, Alpha 1, Beta 1, RC 1).")
    endif()
    set(${output} "${_label}" PARENT_SCOPE)
endfunction()
