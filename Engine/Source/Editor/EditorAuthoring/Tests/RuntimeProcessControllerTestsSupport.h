// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeProcessControllerTestsSupport.h
/// @brief The fixtures and helpers the tests split out of RuntimeProcessControllerTests.cpp share.

#pragma once

#include "SagaEditor/Play/RuntimeProcessController.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Packages/PackageWorkflowController.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Scripting/NewBehavior.h"
#include "SagaEditor/Scripting/SagaScriptLanguageServiceSession.h"
#include "SagaEditor/Scripting/ScriptAnalysisCoordinator.h"
#include "SagaEditor/Scripting/ScriptProjectionSession.h"
#include "SagaEditor/VisualBlocks/BehaviorBlocksController.h"
#include "SagaEditor/Play/PlayPreparationPipeline.h"
#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/Standalone/GameExport.h"
#include "SagaEditor/Standalone/ExportedGame.h"
#include "SagaEditor/Standalone/GameExportPreflight.h"
#include "SagaEditor/Standalone/NativeAotCompiler.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "TestSourceRoot.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace RuntimeProcessControllerTestsSupport
{
inline std::filesystem::path StarterArenaProject()
{
    return TestSourceRoot() /
        "Samples/StarterArena/StarterArena.sagaproj";
}

inline std::filesystem::path ArenaRushProject()
{
    return TestSourceRoot() / "Samples/ArenaRush/ArenaRush.sagaproj";
}

inline std::filesystem::path RuntimeExecutable()
{
    return std::filesystem::path(SAGA_BUILD_ROOT) / "bin/SagaRuntime";
}

inline bool Terminal(SagaEditor::RuntimePlayState state)
{
    return state == SagaEditor::RuntimePlayState::Completed ||
           state == SagaEditor::RuntimePlayState::Failed;
}

inline bool WaitForState(SagaEditor::RuntimeProcessController& controller,
                         SagaEditor::RuntimePlayState expected,
                         std::chrono::seconds timeout = std::chrono::seconds(15))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (std::chrono::steady_clock::now() < deadline)
    {
        const auto state = controller.CurrentPlayState();
        if (state == expected) return true;
        if (Terminal(state)) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}

inline SagaEditor::RuntimeProcessSnapshot WaitForTerminal(
    SagaEditor::RuntimeProcessController& controller,
    std::chrono::seconds timeout = std::chrono::seconds(15))
{
    const auto deadline = std::chrono::steady_clock::now() + timeout;
    while (!Terminal(controller.Snapshot().state) &&
           std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return controller.Snapshot();
}

} // namespace RuntimeProcessControllerTestsSupport
