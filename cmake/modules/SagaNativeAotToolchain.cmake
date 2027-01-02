# SPDX-License-Identifier: MPL-2.0

# Stages the NativeAOT compiler and runtime pack beside the managed tools.
# Export Game uses them to compile a game's C# and the RuntimeBridge into
# one native library, so a published game carries machine code, not IL.
function(saga_setup_native_aot_toolchain)
    # The compiler and native libraries in this toolchain target x64.
    # ARM64 uses the managed export path shared by Linux and macOS.
    if(NOT SAGA_MANAGED_RUNTIME_RID STREQUAL "win-x64" OR NOT TARGET SagaManagedToolRuntimeStage)
        return()
    endif()
    set(_project "${SAGA_ROOT}/Engine/Managed/SagaNativeAotToolchain/SagaNativeAotToolchain.csproj")
    set(_packages "${CMAKE_BINARY_DIR}/NativeAotPackages")
    set(_destination "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/toolchains/NativeAot")
    set(_stamp "${_destination}/.stage-complete")
    add_custom_command(
        OUTPUT "${_stamp}"
        COMMAND "${SAGA_DOTNET_EXECUTABLE}" restore "${_project}"
            --verbosity minimal --packages "${_packages}"
        COMMAND "${CMAKE_COMMAND}"
            "-DSAGA_PACKAGES=${_packages}"
            "-DSAGA_DESTINATION=${_destination}"
            -P "${SAGA_ROOT}/cmake/scripts/StageNativeAotToolchain.cmake"
        DEPENDS "${_project}" "${SAGA_ROOT}/cmake/scripts/StageNativeAotToolchain.cmake"
        COMMENT "Staging the NativeAOT compiler for Export Game"
        VERBATIM)
    add_custom_target(SagaNativeAotToolchainStage DEPENDS "${_stamp}")
    set_target_properties(SagaNativeAotToolchainStage PROPERTIES FOLDER "Distribution")
    add_dependencies(SagaManagedToolRuntimeStage SagaNativeAotToolchainStage)
endfunction()
