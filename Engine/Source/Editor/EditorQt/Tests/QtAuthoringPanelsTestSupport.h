// SPDX-License-Identifier: MPL-2.0
/// @file QtAuthoringPanelsTestSupport.h
/// @brief The Qt application, fake language client and project fixture the
///        QtAuthoring*Tests.cpp files share.

#pragma once

#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/Commands/CommandDispatcher.h"
#include "SagaEditor/Commands/CommandRegistry.h"
#include "SagaEditor/Commands/UndoRedoStack.h"
#include "SagaEditor/Panels/HierarchyPanel.h"
#include "SagaEditor/Panels/InspectorPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "SagaEditorQt/Panels/KitCardDelegate.h"
#include "SagaEditor/Panels/LocalSessionPanel.h"
#include "SagaEngine/ECS/StandardComponents.h"
#include "SagaEngine/Replay/MultiplayerRecording.h"
#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Panels/CodeBoxPanel.h"
#include "SagaEditor/Panels/GpuTimingsPanel.h"
#include "SagaEditor/Panels/PackagesPanel.h"
#include "SagaEditor/Panels/PerformanceTransitionPanel.h"
#include "SagaEditor/Panels/ProblemsPanel.h"
#include "SagaEditor/Panels/AssetBrowserPanel.h"
#include "SagaEditor/Diagnostics/EditorDiagnosticsService.h"
#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Packages/PackageAuthoring.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditorQt/QtUIMainWindow.h"
#include "SagaEditorQt/CustomizeEditorDialog.h"
#include "SagaEditor/Shell/StudioLayout.h"
#include "SagaEditor/Workspaces/UserWorkspace.h"
#include "SagaEditor/Host/EditorHost.h"
#include "SagaEditor/Preferences/EditorPreferences.h"
#include "SagaEditor/Settings/MemoryEditorSettingsStore.h"
#include "SagaEditor/Shell/EditorShell.h"
#include "SagaEditor/Themes/ThemeRegistry.h"
#include "SagaEditor/Workspace/ProjectViewState.h"
#include "../Private/SagaEditorQt/Panels/ViewportBoxSelection.h"
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <QAbstractButton>
#include <QTimer>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QFocusEvent>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QDialog>
#include <QGroupBox>
#include <QToolButton>
#include <QFrame>
#include <QMenuBar>
#include <QMenu>
#include <QCheckBox>
#include <QRadioButton>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QToolBar>
#include <QKeyEvent>
#include <QListWidget>
#include <QMouseEvent>
#include <QMimeData>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QPointer>
#include <QTextDocument>
#include <QTextBlock>
#include <QTextLayout>
#include <QScrollArea>
#include <QSlider>
#include <QScrollBar>
#include <QFontMetrics>
#include <QPlainTextEdit>
#include <QTextCursor>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTreeWidget>
#include <QWindow>
#include <map>
#include <algorithm>
#include <set>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <thread>
#include <vector>
#include "../Private/SagaEditorQt/Panels/SelectionLayoutMenu.h"

namespace QtAuthoringPanelsTestSupport
{
namespace fs = std::filesystem;

inline QApplication& Application()
{
    static const bool configured = []
    {
        qputenv("QT_QPA_PLATFORM", "offscreen");
        // The panels draw their icons from the editor's own content.
        SagaEditor::SetEditorContentRoot(fs::path(SAGA_SOURCE_ROOT) / "Engine" / "Content" / "Editor");
        return true;
    }();
    (void)configured;
    if (auto* existing = qobject_cast<QApplication*>(QCoreApplication::instance()))
        return *existing;
    static int argc = 1;
    static char name[] = "SagaEditorQtTests";
    static char* argv[] = {name, nullptr};
    static QApplication application(argc, argv);
    return application;
}

class FakeClient final : public SagaEditor::IProjectToolClient
{
public:
    SagaEditor::ProjectToolResult result;
    SagaEditor::ProjectToolResult Validate(const fs::path&) const override { return result; }
    SagaEditor::ProjectToolResult CreateStarterArena(
        const SagaEditor::ProjectTemplateRequest&) const override { return result; }
};

inline void Write(const fs::path& path, std::string_view bytes)
{
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << bytes;
}

struct Fixture
{
    fs::path root;
    std::shared_ptr<FakeClient> client = std::make_shared<FakeClient>();
    SagaEditor::EditorDocumentWorkspace workspace{client};

    Fixture()
    {
        root = fs::temp_directory_path() / ("saga-qt-authoring-" + std::to_string(
            std::chrono::steady_clock::now().time_since_epoch().count()));
        Write(root / "Project.sagaproj", "{}\n");
        Write(root / "Scene.sagascene",
            R"({"schemaVersion":1,"sceneId":"main","entities":[{"entityId":"root","name":"Root","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]},{"entityId":"door","parentEntityId":"root","name":"Door","components":[{"type":"Transform","position":[0,0,0],"rotation":[0,0,0,1],"scale":[1,1,1]}]}]})");
        Write(root / "Scripts/Door.cs", "public class Door {}\n");
        client->result.passed = true;
        client->result.project.projectId = "f2ea2b57-ed20-4daa-87ee-acaf79681b5b";
        client->result.project.displayName = "Qt Fixture";
        client->result.project.projectRoot = root;
        client->result.project.manifestPath = root / "Project.sagaproj";
        client->result.project.sources = {
            {"scene", "main", "scene", "Scene.sagascene", root / "Scene.sagascene"},
            {"scriptFolder", "scripts", "csharp", "Scripts", root / "Scripts"}};
        EXPECT_TRUE(workspace.OpenProject(root));
    }
    ~Fixture() { fs::remove_all(root); }
};

} // namespace QtAuthoringPanelsTestSupport

/// Shows every category of the Kit's Library instead of its first page.
inline void ShowWholeLibrary(QWidget* kit)
{
    auto* category = kit->findChild<QComboBox*>(QStringLiteral("SagaKitCategory"));
    ASSERT_NE(category, nullptr);
    const int everything = category->findData(QString());
    ASSERT_GE(everything, 0);
    category->setCurrentIndex(everything);
}
