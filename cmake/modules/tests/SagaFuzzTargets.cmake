# SPDX-License-Identifier: MPL-2.0
#
# Fuzz targets for the decoders that read bytes from the network: packets,
# RPCs, snapshots and gameplay commands. Each target is Tests/Fuzz/<Name>.cpp
# plus the shared FuzzDriver.cpp mutation fuzzer.
#
# As CTest entries they replay Tests/Fuzz/Corpus/<Name> and then fuzz for a
# few seconds with a fixed seed, so a crash found earlier stays fixed. The
# Deep checks workflow runs them much longer under AddressSanitizer.

set(SAGA_FUZZ_TARGETS)
foreach(_source IN ITEMS
        NetworkPacketFuzz.cpp
        RpcCodecFuzz.cpp
        SnapshotWireFuzz.cpp
        GameplayCommandFuzz.cpp)
    get_filename_component(_fuzz "${_source}" NAME_WE)
    list(APPEND SAGA_FUZZ_TARGETS ${_fuzz})
    add_executable(${_fuzz}
        "${SAGA_ROOT}/Tests/Fuzz/FuzzDriver.cpp"
        "${SAGA_ROOT}/Tests/Fuzz/${_source}")
    saga_apply_compiler_flags(${_fuzz})
    target_link_libraries(${_fuzz} PRIVATE SagaEngine)
    set_target_properties(${_fuzz} PROPERTIES FOLDER "Tests/Fuzz")

    set(_corpus "${SAGA_ROOT}/Tests/Fuzz/Corpus/${_fuzz}")
    add_test(NAME ${_fuzz}
        COMMAND ${_fuzz} --seconds 5 --seed 1
            --crash-dir "${CMAKE_BINARY_DIR}/fuzz-crashes" "${_corpus}")
    set_tests_properties(${_fuzz} PROPERTIES
        LABELS "fuzz;unit;networking"
        TIMEOUT 120)
endforeach()
