# SPDX-License-Identifier: MPL-2.0
# Every public runtime header must compile on its own, first in its
# translation unit: a header that only builds because some .cpp happened to
# include <vector> before it breaks the first creator who includes it alone.
#
# One generated .cpp per header, compiled (never linked) into an object
# library. Off by default: the Deep checks "headers" job turns it on and
# builds SagaHeaderSelfContained with -k 0, so one run lists every broken
# header.

option(SAGA_CHECK_HEADERS "Compile every public runtime header on its own" OFF)

if(SAGA_CHECK_HEADERS AND TARGET SagaEngine)
    file(GLOB_RECURSE _saga_public_headers CONFIGURE_DEPENDS
        "${SAGA_ROOT}/Engine/Source/Runtime/*/Public/*.h"
        "${SAGA_ROOT}/Engine/Source/Runtime/*/Public/*.hpp")

    set(_saga_header_check_dir "${CMAKE_BINARY_DIR}/HeaderChecks")
    set(_saga_header_check_sources)
    foreach(_header IN LISTS _saga_public_headers)
        # Include it the way a creator would: by its path below Public/.
        string(REGEX REPLACE "^.*/Public/" "" _include "${_header}")
        string(MAKE_C_IDENTIFIER "${_include}" _stem)
        set(_source "${_saga_header_check_dir}/${_stem}.cpp")
        set(_content "#include \"${_include}\"\n#include \"${_include}\" // include guard\n")
        if(EXISTS "${_source}")
            file(READ "${_source}" _existing)
        else()
            set(_existing "")
        endif()
        if(NOT _existing STREQUAL _content)
            file(WRITE "${_source}" "${_content}")
        endif()
        list(APPEND _saga_header_check_sources "${_source}")
    endforeach()

    add_library(SagaHeaderSelfContained OBJECT ${_saga_header_check_sources})
    target_link_libraries(SagaHeaderSelfContained PRIVATE SagaEngine)
    set_target_properties(SagaHeaderSelfContained PROPERTIES
        EXCLUDE_FROM_ALL ON
        FOLDER "Tests/Checks")
    list(LENGTH _saga_header_check_sources _saga_header_count)
    message(STATUS "Header self-containment check: ${_saga_header_count} headers")
endif()
