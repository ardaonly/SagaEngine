# SPDX-License-Identifier: MPL-2.0

foreach(_required IN ITEMS SAGA_PACKAGES SAGA_DESTINATION)
    if(NOT DEFINED ${_required} OR "${${_required}}" STREQUAL "")
        message(FATAL_ERROR "StageNativeAotToolchain: missing ${_required}")
    endif()
endforeach()

# One restored version of each package, chosen by the pinned SDK.
function(_saga_single_version package output)
    file(GLOB _versions LIST_DIRECTORIES true "${SAGA_PACKAGES}/${package}/*")
    list(LENGTH _versions _count)
    if(NOT _count EQUAL 1)
        message(FATAL_ERROR "Expected exactly one restored ${package}, found: ${_versions}")
    endif()
    set(${output} "${_versions}" PARENT_SCOPE)
endfunction()

_saga_single_version("runtime.win-x64.microsoft.dotnet.ilcompiler" _compiler)
_saga_single_version("microsoft.dotnet.ilcompiler" _build)
_saga_single_version("microsoft.netcore.app.runtime.nativeaot.win-x64" _pack)

file(REMOVE_RECURSE "${SAGA_DESTINATION}")
file(MAKE_DIRECTORY "${SAGA_DESTINATION}")
file(COPY "${_compiler}/tools/" DESTINATION "${SAGA_DESTINATION}/ilc")
file(COPY "${_build}/build/WindowsAPIs.txt" DESTINATION "${SAGA_DESTINATION}")
file(COPY "${_pack}/runtimes/win-x64/lib/net10.0/" DESTINATION "${SAGA_DESTINATION}/framework")
file(COPY "${_pack}/runtimes/win-x64/native/" DESTINATION "${SAGA_DESTINATION}/native")
foreach(_license IN ITEMS LICENSE.TXT THIRD-PARTY-NOTICES.TXT)
    if(EXISTS "${_pack}/${_license}")
        file(COPY "${_pack}/${_license}" DESTINATION "${SAGA_DESTINATION}/licenses")
    endif()
endforeach()
get_filename_component(_version "${_pack}" NAME)
file(WRITE "${SAGA_DESTINATION}/native-aot-toolchain.json"
    "{\n  \"schemaVersion\": 1,\n  \"version\": \"${_version}\",\n  \"rid\": \"win-x64\"\n}\n")
file(TOUCH "${SAGA_DESTINATION}/.stage-complete")
