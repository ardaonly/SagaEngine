# SPDX-License-Identifier: MPL-2.0
# ─── SAGA product candidate distribution staging ──────────────────────────────

function(_saga_distribution_platform out_var)
    if(WIN32)
        set(_platform "Windows")
    elseif(APPLE)
        set(_platform "macOS")
    elseif(UNIX)
        set(_platform "Linux")
    else()
        set(_platform "${CMAKE_SYSTEM_NAME}")
    endif()

    set(${out_var} "${_platform}" PARENT_SCOPE)
endfunction()

function(_saga_collect_target_links target_name out_var)
    get_target_property(_direct ${target_name} LINK_LIBRARIES)
    get_target_property(_interface ${target_name} INTERFACE_LINK_LIBRARIES)

    set(_links)
    if(_direct)
        list(APPEND _links ${_direct})
    endif()
    if(_interface)
        list(APPEND _links ${_interface})
    endif()

    set(${out_var} "${_links}" PARENT_SCOPE)
endfunction()

function(_saga_assert_no_qt_link target_name)
    if(NOT TARGET ${target_name})
        message(FATAL_ERROR "SAGA distribution target '${target_name}' does not exist")
    endif()

    set(_visited)
    set(_queue ${target_name})

    while(_queue)
        list(POP_FRONT _queue _current)
        if(_current IN_LIST _visited)
            continue()
        endif()
        list(APPEND _visited ${_current})

        if(NOT TARGET ${_current})
            continue()
        endif()

        _saga_collect_target_links(${_current} _links)
        foreach(_link IN LISTS _links)
            if(_link MATCHES "Qt[0-9]?::|Qt6::")
                message(FATAL_ERROR
                    "${target_name} must remain Qt-free for production distribution; "
                    "found Qt dependency '${_link}' through '${_current}'")
            endif()

            if(TARGET ${_link})
                list(APPEND _queue ${_link})
            endif()
        endforeach()
    endwhile()
endfunction()

function(_saga_install_runtime_dependencies dependency_set component)
    install(RUNTIME_DEPENDENCY_SET ${dependency_set}
        DIRECTORIES ${_saga_runtime_dependency_dirs}
        PRE_EXCLUDE_REGEXES
            "api-ms-.*"
            "ext-ms-.*"
        POST_EXCLUDE_REGEXES
            "^/lib/.*"
            "^/lib64/.*"
            "^/usr/lib/.*"
            "^/usr/lib64/.*"
            ".*system32/.*"
        RUNTIME DESTINATION bin COMPONENT ${component} ${ARGN}
        LIBRARY DESTINATION lib COMPONENT ${component} ${ARGN}
        FRAMEWORK DESTINATION lib COMPONENT ${component} ${ARGN}
    )
endfunction()

function(_saga_install_notices component)
    if(EXISTS "${SAGA_ROOT}/LICENSES")
        install(DIRECTORY "${SAGA_ROOT}/LICENSES/"
            DESTINATION licenses
            COMPONENT ${component} ${ARGN}
        )
    endif()

    if(EXISTS "${SAGA_ROOT}/LICENSING.md")
        install(FILES "${SAGA_ROOT}/LICENSING.md"
            DESTINATION licenses
            RENAME LICENSE-SAGA.md
            COMPONENT ${component} ${ARGN}
        )
    endif()

    if(EXISTS "${SAGA_ROOT}/LICENSES/THIRD_PARTY_NOTICES.md")
        install(FILES "${SAGA_ROOT}/LICENSES/THIRD_PARTY_NOTICES.md"
            DESTINATION licenses
            COMPONENT ${component} ${ARGN}
        )
    endif()

    # The engine in every product carries meshoptimizer's code, so its MIT
    # notice ships with them.
    install(FILES "${SAGA_ROOT}/Vendor/meshoptimizer/LICENSE.md"
        DESTINATION licenses/ThirdParty/meshoptimizer
        RENAME LICENSE
        COMPONENT ${component} ${ARGN}
    )
    # So does the renderer's embedded XeGTAO shader code.
    install(FILES "${SAGA_ROOT}/Vendor/XeGTAO/LICENSE"
        DESTINATION licenses/ThirdParty/XeGTAO
        COMPONENT ${component} ${ARGN}
    )
    # And Box2D, which every product's engine carries for 2D physics.
    install(FILES "${SAGA_ROOT}/Vendor/box2d/LICENSE"
        DESTINATION licenses/ThirdParty/box2d
        COMPONENT ${component} ${ARGN}
    )
endfunction()

# A tools-only component. Neither the editor installer nor an unqualified
# install should pick up the scenario runner or its developer content.
function(_saga_install_sandbox)
    install(TARGETS SagaSandbox
        RUNTIME_DEPENDENCY_SET SagaSandboxRuntimeDeps
        RUNTIME DESTINATION bin COMPONENT SagaSandboxDistribution EXCLUDE_FROM_ALL
    )
    _saga_install_runtime_dependencies(SagaSandboxRuntimeDeps
        SagaSandboxDistribution EXCLUDE_FROM_ALL)
    if(MSVC AND CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS)
        install(PROGRAMS ${CMAKE_INSTALL_SYSTEM_RUNTIME_LIBS}
            DESTINATION bin COMPONENT SagaSandboxDistribution EXCLUDE_FROM_ALL)
    endif()
    install(DIRECTORY "${SAGA_ROOT}/Engine/Content/Editor/Fonts/"
        DESTINATION content/editor/fonts COMPONENT SagaSandboxDistribution EXCLUDE_FROM_ALL)
    install(DIRECTORY "${SAGA_ROOT}/Engine/Content/Runtime/UI/Components/"
        DESTINATION content/runtime/ui/components COMPONENT SagaSandboxDistribution EXCLUDE_FROM_ALL)
    install(DIRECTORY "${SAGA_ROOT}/Engine/Source/Programs/SagaSandbox/Content/UI/"
        DESTINATION content/sandbox/ui COMPONENT SagaSandboxDistribution EXCLUDE_FROM_ALL)
    _saga_install_notices(SagaSandboxDistribution EXCLUDE_FROM_ALL)
endfunction()

function(saga_setup_distribution)
    set(SAGA_DISTRIBUTION_VERSION "${CMAKE_PROJECT_VERSION}"
        CACHE STRING "SAGA candidate distribution version label" FORCE)

    _saga_distribution_platform(SAGA_DISTRIBUTION_PLATFORM)

    set(SAGA_DISTRIBUTION_NAME
        "SAGA-${SAGA_DISTRIBUTION_PLATFORM}-v${SAGA_DISTRIBUTION_VERSION}")
    set(SAGA_DISTRIBUTION_DIR
        "${CMAKE_BINARY_DIR}/dist/${SAGA_DISTRIBUTION_NAME}"
        CACHE PATH "SAGA staged candidate distribution directory")

    # SagaCheck sits beside SagaRuntime, which it plays the game with.
    set(_saga_product_distribution_targets Saga SagaRuntime SagaCheck)
    foreach(_target IN LISTS _saga_product_distribution_targets)
        if(NOT TARGET ${_target})
            message(FATAL_ERROR "SAGA distribution requires target '${_target}'")
        endif()
    endforeach()

    _saga_assert_no_qt_link(SagaRuntime)

    set(_saga_install_targets ${_saga_product_distribution_targets} SagaSandbox)
    if(UNIX AND NOT APPLE)
        set_target_properties(${_saga_install_targets} PROPERTIES
            INSTALL_RPATH "$ORIGIN/../lib"
        )
    endif()
    # saga_windows.manifest reaches these and every other Saga program
    # through saga_apply_windows_manifest() (SagaWindowsManifest.cmake).

    set(_version_json "${CMAKE_BINARY_DIR}/dist/version.json")
    configure_file(
        "${SAGA_ROOT}/cmake/templates/saga_version.json.in"
        "${_version_json}"
        @ONLY
    )

    install(TARGETS ${_saga_product_distribution_targets}
        RUNTIME_DEPENDENCY_SET SagaDistributionRuntimeDeps
        RUNTIME DESTINATION bin COMPONENT SagaDistribution
        BUNDLE  DESTINATION .   COMPONENT SagaDistribution
    )

    if(UNIX AND NOT APPLE AND TARGET Qt6::QXcbIntegrationPlugin)
        set(_saga_qt_xcb_plugin)
        foreach(_config IN ITEMS RELWITHDEBINFO RELEASE DEBUG MINSIZEREL)
            set(_plugin_dirs_var
                "qt_Qt6_QXcbIntegrationPlugin_LIB_DIRS_${_config}")
            foreach(_plugin_dir IN LISTS ${_plugin_dirs_var})
                if(EXISTS "${_plugin_dir}/libqxcb.so")
                    set(_saga_qt_xcb_plugin "${_plugin_dir}/libqxcb.so")
                    break()
                endif()
            endforeach()
            if(_saga_qt_xcb_plugin)
                break()
            endif()
        endforeach()
        if(NOT _saga_qt_xcb_plugin)
            get_target_property(_plugin_link_dirs
                Qt6::QXcbIntegrationPlugin INTERFACE_LINK_DIRECTORIES)
            foreach(_plugin_link_dir IN LISTS _plugin_link_dirs)
                string(REGEX MATCH "([^:<>]+/plugins/platforms)"
                    _plugin_dir_match "${_plugin_link_dir}")
                if(_plugin_dir_match AND
                   EXISTS "${_plugin_dir_match}/libqxcb.so")
                    set(_saga_qt_xcb_plugin
                        "${_plugin_dir_match}/libqxcb.so")
                    break()
                endif()
            endforeach()
        endif()
        if(NOT _saga_qt_xcb_plugin)
            message(FATAL_ERROR
                "Saga Linux distribution requires the Qt xcb platform plugin")
        endif()
        install(FILES "${_saga_qt_xcb_plugin}"
            DESTINATION plugins/platforms
            COMPONENT SagaDistribution
        )
        install(FILES "${SAGA_ROOT}/cmake/templates/saga_qt.conf"
            DESTINATION bin
            RENAME qt.conf
            COMPONENT SagaDistribution
        )
    endif()

    # Windows: Qt comes from the Conan cache, whose bin/ is on no search path at
    # install time, so dependency resolution is told where to look. Qt loads
    # its plugins from folders beside the executable (bin/platforms, ...).
    set(_saga_runtime_dependency_dirs)
    if(WIN32)
        # Qt is found inside saga_setup_thirdparty(), so Conan's package
        # variables are out of scope here; the plugin target still names its
        # directory (<qt>/plugins/platforms).
        set(_saga_qt_root)
        if(TARGET Qt6::QWindowsIntegrationPlugin)
            get_target_property(_saga_qt_plugin_link_dirs
                Qt6::QWindowsIntegrationPlugin INTERFACE_LINK_DIRECTORIES)
            foreach(_saga_qt_plugin_link_dir IN LISTS _saga_qt_plugin_link_dirs)
                # The entry is a "$<$<CONFIG:...>:C:/.../plugins/platforms>"
                # generator expression; anchor on the drive letter.
                string(REGEX MATCH "([A-Za-z]:/[^<>;]+)/plugins/platforms"
                    _saga_qt_plugin_match "${_saga_qt_plugin_link_dir}")
                if(_saga_qt_plugin_match)
                    set(_saga_qt_root "${CMAKE_MATCH_1}")
                    break()
                endif()
            endforeach()
        endif()
        if(NOT _saga_qt_root OR NOT EXISTS "${_saga_qt_root}/plugins/platforms/qwindows.dll")
            message(FATAL_ERROR
                "Saga Windows distribution requires the Conan Qt package (qwindows.dll)")
        endif()
        list(APPEND _saga_runtime_dependency_dirs "${_saga_qt_root}/bin")
        foreach(_saga_qt_plugin IN ITEMS
                "platforms/qwindows.dll"
                "styles/qmodernwindowsstyle.dll"
                "imageformats/qico.dll"
                "imageformats/qgif.dll")
            if(EXISTS "${_saga_qt_root}/plugins/${_saga_qt_plugin}")
                get_filename_component(_saga_qt_plugin_dir "${_saga_qt_plugin}" DIRECTORY)
                install(FILES "${_saga_qt_root}/plugins/${_saga_qt_plugin}"
                    DESTINATION "bin/${_saga_qt_plugin_dir}"
                    COMPONENT SagaDistribution)
            endif()
        endforeach()
        # Qt is shipped under LGPL-3.0 (LICENSES/THIRD_PARTY_NOTICES.md): keep
        # its license texts and the notices of the code it bundles. The Conan
        # package also carries commercial-license files, which do not apply.
        if(EXISTS "${_saga_qt_root}/licenses/qtbase")
            install(DIRECTORY "${_saga_qt_root}/licenses/qtbase/"
                DESTINATION licenses/ThirdParty/Qt
                COMPONENT SagaDistribution
                PATTERN ".QT-ENTERPRISE-LICENSE-AGREEMENT" EXCLUDE
                PATTERN "LicenseRef-Qt-Commercial.txt" EXCLUDE
                PATTERN "cmake" EXCLUDE
                PATTERN "coin" EXCLUDE
                PATTERN "doc" EXCLUDE
                PATTERN "tests" EXCLUDE
                PATTERN "util" EXCLUDE
                PATTERN "*.in" EXCLUDE
                PATTERN "*.json" EXCLUDE
                PATTERN "*.png" EXCLUDE)
        else()
            message(FATAL_ERROR
                "Saga Windows distribution requires the Qt license files (licenses/qtbase)")
        endif()
        # nethost.dll lives beside the .NET native host headers.
        get_filename_component(_saga_nethost_dir "${SAGA_DOTNET_NETHOST_LIBRARY}" DIRECTORY)
        list(APPEND _saga_runtime_dependency_dirs "${_saga_nethost_dir}")
        # The MSVC runtime is copied app-locally so a clean machine needs no
        # Visual C++ Redistributable.
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION bin)
        set(CMAKE_INSTALL_SYSTEM_RUNTIME_COMPONENT SagaDistribution)
        include(InstallRequiredSystemLibraries)
    endif()

    _saga_install_runtime_dependencies(SagaDistributionRuntimeDeps SagaDistribution)
    _saga_install_sandbox()

    install(FILES "${_version_json}"
        DESTINATION .
        COMPONENT SagaDistribution
    )

    install(DIRECTORY "${SAGA_ROOT}/Samples/StarterArena/"
        DESTINATION samples/StarterArena
        COMPONENT SagaDistribution
        # Generated editor and package state is rebuilt per machine.
        PATTERN "Build" EXCLUDE
        PATTERN ".saga" EXCLUDE
    )
    # Learn creates a writable copy through SagaProjectKit, even on read-only installs.
    install(DIRECTORY "${SAGA_ROOT}/Samples/CoinRushArena/"
        DESTINATION samples/CoinRushArena
        COMPONENT SagaDistribution
        PATTERN "Build" EXCLUDE
        PATTERN "Diagnostics" EXCLUDE
        PATTERN ".saga" EXCLUDE
        PATTERN "bin" EXCLUDE
        PATTERN "obj" EXCLUDE
    )
    install(FILES "${SAGA_ROOT}/Samples/LICENSE"
        DESTINATION samples
        COMPONENT SagaDistribution
    )
    # The seeds of the "3D" and "2D" new-project templates. Arena Rush stays
    # in the repository as a sample and is not shipped.
    install(DIRECTORY "${SAGA_ROOT}/Samples/EmptyProject/"
        DESTINATION samples/EmptyProject
        COMPONENT SagaDistribution
        PATTERN "Build" EXCLUDE
        PATTERN ".saga" EXCLUDE
    )
    install(DIRECTORY "${SAGA_ROOT}/Samples/Empty2DProject/"
        DESTINATION samples/Empty2DProject
        COMPONENT SagaDistribution
        PATTERN "Build" EXCLUDE
        PATTERN ".saga" EXCLUDE
    )
    install(DIRECTORY "${SAGA_ROOT}/Engine/Distribution/"
        DESTINATION Engine/Distribution
        COMPONENT SagaDistribution
    )
    # Editor fonts, icons, logo, package pictures and Saga Assets, read by
    # Saga from <prefix>/content/editor.
    foreach(_saga_editor_content IN ITEMS Fonts Icons Brand PackageArt SagaAssets)
        string(TOLOWER "${_saga_editor_content}" _saga_editor_content_dir)
        install(DIRECTORY "${SAGA_ROOT}/Engine/Content/Editor/${_saga_editor_content}/"
            DESTINATION "content/editor/${_saga_editor_content_dir}"
            COMPONENT SagaDistribution
            PATTERN "*.ico" EXCLUDE
        )
    endforeach()
    foreach(_saga_font_license IN ITEMS
            "Inter/LICENSE.txt" "JetBrainsMono/LICENSE.txt")
        get_filename_component(_saga_font_license_dir "${_saga_font_license}" DIRECTORY)
        install(FILES "${SAGA_ROOT}/Engine/Content/Editor/Fonts/${_saga_font_license}"
            DESTINATION "licenses/ThirdParty/${_saga_font_license_dir}"
            COMPONENT SagaDistribution
        )
    endforeach()

    if(TARGET SagaManagedToolRuntimeStage)
        install(DIRECTORY "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/runtime/"
            DESTINATION runtime
            USE_SOURCE_PERMISSIONS
            COMPONENT SagaDistribution)
        install(DIRECTORY "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/tools/"
            DESTINATION tools
            USE_SOURCE_PERMISSIONS
            COMPONENT SagaDistribution)
        if(TARGET SagaNativeAotToolchainStage)
            install(DIRECTORY "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/toolchains/"
                DESTINATION toolchains
                USE_SOURCE_PERMISSIONS
                COMPONENT SagaDistribution
                PATTERN ".stage-complete" EXCLUDE)
        endif()
        install(FILES
            "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/managed-tool-runtime.json"
            DESTINATION .
            COMPONENT SagaDistribution)
        install(DIRECTORY
            "${SAGA_MANAGED_TOOL_RUNTIME_STAGE}/licenses/ThirdParty/dotnet/"
            DESTINATION licenses/ThirdParty/dotnet
            USE_SOURCE_PERMISSIONS
            COMPONENT SagaDistribution)
        foreach(_saga_tool IN ITEMS
                "SagaProjectKit;sagaproject"
                "SagaScript;sagascript"
                "SagaPackager;sagapack")
            list(GET _saga_tool 0 SAGA_DISTRIBUTION_TOOL_DIRECTORY)
            list(GET _saga_tool 1 SAGA_DISTRIBUTION_TOOL_ASSEMBLY)
            if(UNIX)
                configure_file(
                    "${SAGA_ROOT}/cmake/templates/saga_dotnet_tool_wrapper.sh.in"
                    "${CMAKE_BINARY_DIR}/dist/${SAGA_DISTRIBUTION_TOOL_ASSEMBLY}"
                    @ONLY)
                install(PROGRAMS
                    "${CMAKE_BINARY_DIR}/dist/${SAGA_DISTRIBUTION_TOOL_ASSEMBLY}"
                    DESTINATION bin
                    COMPONENT SagaDistribution)
            endif()
        endforeach()
        install(FILES
            "${CMAKE_BINARY_DIR}/Managed/SagaScript.RuntimeBridge/SagaScript.RuntimeBridge.dll"
            DESTINATION Engine/Managed/SagaScript.RuntimeBridge
            COMPONENT SagaDistribution
        )
    endif()

    set(_saga_fontconfig_res)
    file(GLOB _saga_fontconfig_data_files CONFIGURE_DEPENDS
        "${CMAKE_BINARY_DIR}/generators/Fontconfig-*-data.cmake"
        "${CMAKE_BINARY_DIR}/generators/module-Fontconfig-*-data.cmake"
    )
    foreach(_saga_fontconfig_data IN LISTS _saga_fontconfig_data_files)
        include("${_saga_fontconfig_data}" OPTIONAL)
        foreach(_fontconfig_cfg IN ITEMS RELWITHDEBINFO RELEASE DEBUG MINSIZEREL)
            set(_fontconfig_var "fontconfig_PACKAGE_FOLDER_${_fontconfig_cfg}")
            if(DEFINED ${_fontconfig_var})
                set(_fontconfig_root "${${_fontconfig_var}}")
                if(EXISTS "${_fontconfig_root}/res/etc/fonts/fonts.conf")
                    set(_saga_fontconfig_res
                        "${_fontconfig_root}/res/etc/fonts")
                    break()
                endif()
            endif()
        endforeach()
        if(_saga_fontconfig_res)
            break()
        endif()
    endforeach()

    if(TARGET Fontconfig::Fontconfig)
        get_target_property(_fontconfig_includes
            Fontconfig::Fontconfig INTERFACE_INCLUDE_DIRECTORIES)
        foreach(_fontconfig_include IN LISTS _fontconfig_includes)
            string(REGEX REPLACE
                "^\\$<\\$<CONFIG:[^>]+>:(.*)>$"
                "\\1"
                _fontconfig_include_path
                "${_fontconfig_include}")
            if(EXISTS "${_fontconfig_include_path}/fontconfig/fontconfig.h")
                get_filename_component(_fontconfig_root
                    "${_fontconfig_include_path}/.." ABSOLUTE)
                if(EXISTS "${_fontconfig_root}/res/etc/fonts/fonts.conf")
                    set(_saga_fontconfig_res
                        "${_fontconfig_root}/res/etc/fonts")
                    break()
                endif()
            endif()
        endforeach()
    endif()
    if(NOT _saga_fontconfig_res)
        foreach(_fontconfig_cfg IN ITEMS RELWITHDEBINFO RELEASE DEBUG MINSIZEREL)
            set(_fontconfig_var "fontconfig_PACKAGE_FOLDER_${_fontconfig_cfg}")
            if(DEFINED ${_fontconfig_var})
                set(_fontconfig_root "${${_fontconfig_var}}")
                if(EXISTS "${_fontconfig_root}/res/etc/fonts/fonts.conf")
                    set(_saga_fontconfig_res
                        "${_fontconfig_root}/res/etc/fonts")
                    break()
                endif()
            endif()
        endforeach()
    endif()

    if(_saga_fontconfig_res)
        install(DIRECTORY "${_saga_fontconfig_res}/"
            DESTINATION config/fontconfig
            COMPONENT SagaDistribution
        )
    endif()

    _saga_install_notices(SagaDistribution)

    add_custom_target(SagaDistribution
        COMMAND ${CMAKE_COMMAND} -E rm -rf "${SAGA_DISTRIBUTION_DIR}"
        COMMAND ${CMAKE_COMMAND} --install "${CMAKE_BINARY_DIR}"
                --prefix "${SAGA_DISTRIBUTION_DIR}"
                --component SagaDistribution
        DEPENDS ${_saga_product_distribution_targets}
            $<$<TARGET_EXISTS:SagaManagedToolRuntimeStage>:SagaManagedToolRuntimeStage>
            $<$<TARGET_EXISTS:SagaScriptRuntimeBridge>:SagaScriptRuntimeBridge>
        COMMENT "Staging ${SAGA_DISTRIBUTION_NAME}"
        VERBATIM
    )

    set_target_properties(SagaDistribution PROPERTIES
        FOLDER "Distribution"
    )

    # Only what the product ships. The Product workflow builds this instead
    # of everything, so it skips the ~100 test executables: those take most
    # of a Windows build's time in linking, which no compiler cache speeds up.
    add_custom_target(SagaProductBuild)
    add_dependencies(SagaProductBuild ${_saga_product_distribution_targets})
    foreach(_staged IN ITEMS SagaManagedToolRuntimeStage SagaNativeAotToolchainStage
                             SagaScriptRuntimeBridge)
        if(TARGET ${_staged})
            add_dependencies(SagaProductBuild ${_staged})
        endif()
    endforeach()
    set_target_properties(SagaProductBuild PROPERTIES FOLDER "Distribution")

    message(STATUS "SAGA distribution: ${SAGA_DISTRIBUTION_DIR}")
endfunction()
