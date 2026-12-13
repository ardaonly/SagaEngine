# SPDX-License-Identifier: MPL-2.0
#
# SagaPerfSuite times a fixed set of engine hot paths (Tests/Performance).
# The Deep checks workflow runs it every night and compares the numbers with
# the night before. Here it only runs once, tiny, so it keeps compiling and
# never crashes.

add_executable(SagaPerfSuite "${SAGA_ROOT}/Tests/Performance/PerfSuite.cpp")
saga_apply_compiler_flags(SagaPerfSuite)
target_link_libraries(SagaPerfSuite PRIVATE SagaEngine)
set_target_properties(SagaPerfSuite PROPERTIES FOLDER "Tests/Performance")

add_test(NAME PerfSuiteSmoke
    COMMAND SagaPerfSuite --samples 1 --scale 0.01
        --out "${CMAKE_BINARY_DIR}/Testing/perf-smoke.json")
set_tests_properties(PerfSuiteSmoke PROPERTIES LABELS "unit;performance" TIMEOUT 120)
