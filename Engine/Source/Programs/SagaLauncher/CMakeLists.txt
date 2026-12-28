# SPDX-License-Identifier: MPL-2.0
saga_add_program(SagaLauncher
    MODULE_DIR Engine/Source/Programs/SagaLauncher
    TARGET SagaProductLib
    PRIVATE_DEPS
        Qt6::Core
        Qt6::Widgets
        nlohmann_json::nlohmann_json
    PRIVATE_INCLUDES
        ${SAGA_ROOT}/Engine/Source/Editor/EditorCollaboration/Private
    SOURCES
        Private/App/SagaApp.cpp
        Private/App/SagaGuardedApplication.cpp
        Private/App/SagaGuardedApplication.h
        Private/App/SagaApp.h
        Private/App/SagaAppConfig.cpp
        Private/App/SagaAppConfig.h
        Private/App/SagaProductHost.cpp
        Private/App/SagaProductHost.h
        Private/Launcher/SagaFeedbackDialog.cpp
        Private/Launcher/SagaFeedbackDialog.h
        Private/Launcher/SagaLauncherController.cpp
        Private/Launcher/SagaLauncherController.h
        Private/Launcher/SagaLauncherModel.cpp
        Private/Launcher/SagaLauncherModel.h
        Private/Launcher/SagaLearnGuide.cpp
        Private/Launcher/SagaLearnGuide.h
        Private/Launcher/SagaMainWindow.cpp
        Private/Launcher/SagaMainWindow.h
        Private/Launcher/SagaNewProjectDialog.cpp
        Private/Launcher/SagaNewProjectDialog.h
        Private/Launcher/SagaProjectsPage.cpp
        Private/Launcher/SagaProjectsPage.h
        Private/Launcher/SagaReleaseNotice.cpp
        Private/Launcher/SagaReleaseNotice.h
        Private/Processes/SagaProcessLauncher.cpp
        Private/Processes/SagaProcessLauncher.h
        Private/Processes/SagaProcessService.cpp
        Private/Processes/SagaProcessService.h
        Private/Projects/SagaProjectCatalog.cpp
        Private/Projects/SagaProjectCatalog.h
        Private/Projects/SagaSessionModel.cpp
        Private/Projects/SagaSessionModel.h
        Private/Projects/SagaWorkspaceResolver.cpp
        Private/Projects/SagaWorkspaceResolver.h
        Private/Reports/SagaLauncherReports.cpp
        Private/Reports/SagaLauncherReports.h
        Private/Reports/SagaProductWorkflowSmokeReport.cpp
        Private/Reports/SagaProductWorkflowSmokeReport.h
        Private/Targets/SagaLauncherTargets.cpp
        Private/Targets/SagaLauncherTargets.h
        Private/Workflows/SagaPlaySmoke.cpp
        Private/Workflows/SagaPlaySmoke.h
        Private/Workflows/SagaScriptGate.cpp
        Private/Workflows/SagaScriptGate.h
)

saga_add_program(SagaLauncher
    MODULE_DIR Engine/Source/Programs/SagaLauncher
    TARGET Saga
    SOURCES
        Private/App/SagaQtStaticPlugins.cpp
        Private/App/main.cpp
)
