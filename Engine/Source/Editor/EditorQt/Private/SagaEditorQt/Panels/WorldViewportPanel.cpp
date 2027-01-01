// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Panels/WorldViewportPanel.h"
#include "SagaEditor/Panels/KitPanel.h"
#include "ModelArchive.h"
#include "SagaEditor/Kit/ModelFormat.h"
#include "ModelPicker.h"
#include "ModelImportStrip.h"
#include "ModelPng.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SelectionLayoutMenu.h"
#include "ObjectPaintTool.h"
#include "ViewportBoxSelection.h"
#include "PlayProblemStrip.h"
#include "SceneToolbar.h"
#include "SagaEditorQt/EditorStyle.h"
#include "SagaEditor/SceneEditing/SceneLayoutSelection.h"
#include "SagaEditor/SceneEditing/SceneTransformSelection.h"
#include <QToolTip>

#include "SagaEditor/Gizmos/PlacementMarker.h"
#include "SagaEditor/Gizmos/ObjectPointer.h"
#include "SagaEditor/Gizmos/RangeRing.h"
#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/Processes/ToolProcessRunner.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"
#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/SceneEditing/TilemapBrush.h"
#include "SagaEditor/SceneEditing/SceneSelectionIdentity.h"
#include "SagaEditor/Selection/SelectionManager.h"
#include "SagaEditor/Viewport/CameraController.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"
#include "SagaEditor/Viewport/ViewportContentBuildCoordinator.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEditor/Workspace/ProjectViewState.h"
#include "SagaEditorQtRender/QtRenderHost.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QAbstractSpinBox>
#include <QApplication>
#include <QComboBox>
#include <QFutureWatcher>
#include <QPromise>
#include <QDeadlineTimer>
#include <QCursor>
#include <QElapsedTimer>
#include <QFocusEvent>
#include <QEventLoop>
#include <QGuiApplication>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QAbstractButton>
#include <QMessageBox>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QTextEdit>
#include <QDragEnterEvent>
#include <QDragMoveEvent>
#include <QDragLeaveEvent>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QUrl>
#include <QDropEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPaintEngine>
#include <QPaintEvent>
#include <QPalette>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QThread>
#include <QWheelEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QToolButton>
#include <QWidget>
#include <QWindow>
#include <QStatusBar>
#include <QVBoxLayout>

#if defined(Q_OS_LINUX)
#include <QtGui/qguiapplication_platform.h>
#endif

#include <atomic>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <functional>
#include <memory>
#include <unordered_map>
#include <optional>
#include <string>

namespace SagaEditor
{
namespace
{
ViewportContentBuildResult CompileViewportContent(
    ViewportContentBuildRequest build,
    const std::shared_ptr<std::atomic_bool>& cancellation)
{
    ViewportContentBuildResult result;
    result.request = std::move(build);
    result.contentRoot = result.request.projectRoot / "Build/Editor/ViewportContent/generations" /
        result.request.operationId;
    const auto toolchain = ResolveEditorToolchain();
    ToolProcessRequest request;
    request.timeout = std::chrono::minutes(2);
    request.cancellationRequested = [cancellation]
    { return cancellation->load(std::memory_order_acquire); };
    const auto process = ManagedToolRuntime(toolchain.managedRuntime).Run(
        ManagedToolId::Packager,
        {"compile-assets", "--project",
         result.request.projectManifestPath.string(),
         "--out", result.contentRoot.string()},
        std::move(request)).process;
    result.passed = process.Succeeded();
    result.cancelled = process.classification == ToolProcessExitClassification::Cancelled;
    if (!result.passed)
    {
        result.diagnosticCode = process.diagnosticCode.empty() ?
            "EditorRender.ContentCompileFailed" : process.diagnosticCode;
        result.diagnosticMessage = process.standardError.empty() ?
            process.diagnosticMessage : process.standardError;
    }
    return result;
}

// Runs entirely in QtConcurrent. The workspace, widgets and render host stay on the GUI thread.
ViewportContentBuildResult PrepareViewportContent(
    const ViewportContentBuildRequest& inputs,
    const std::optional<ViewportContentBuildRequest>& previous,
    const std::filesystem::path& publishedRoot,
    const std::shared_ptr<std::atomic_bool>& cancellation)
{
    ViewportContentBuildResult result;
    result.request = inputs;
    const auto failed = [&]
    {
        result.passed = false;
        result.cancelled = cancellation->load(std::memory_order_acquire);
        result.diagnosticCode = "EditorRender.ContentReadFailed";
        result.diagnosticMessage = "Cannot read viewport content inputs.";
        return result;
    };
    try
    {
        auto before = ResolveViewportContentInputs(inputs, cancellation.get());
        if (!before) return failed();
        std::error_code error;
        if (previous && CanReuseViewportContent(*previous, *before) && !publishedRoot.empty() &&
            std::filesystem::is_directory(publishedRoot, error) &&
            !std::filesystem::is_empty(publishedRoot, error) && !error)
        {
            result.passed = true;
            result.contentRoot = publishedRoot;
        }
        else
        {
            result = CompileViewportContent(inputs, cancellation);
            if (result.cancelled) return result;
            const auto after = ResolveViewportContentInputs(inputs, cancellation.get());
            if (!after) return failed();
            result.inputsChanged = *before != *after;
        }
        if (result.passed && !result.inputsChanged) result.verifiedInputs = std::move(before);
        return result;
    }
    catch (const std::exception&)
    {
        return failed();
    }
}

MouseButton Buttons(Qt::MouseButtons value)
{
    MouseButton result = MouseButton::None;
    if (value.testFlag(Qt::LeftButton)) result |= MouseButton::Left;
    if (value.testFlag(Qt::RightButton)) result |= MouseButton::Right;
    if (value.testFlag(Qt::MiddleButton)) result |= MouseButton::Middle;
    return result;
}

KeyModifiers Modifiers(Qt::KeyboardModifiers value)
{
    KeyModifiers result = KeyModifiers::None;
    if (value.testFlag(Qt::ShiftModifier)) result |= KeyModifiers::Shift;
    if (value.testFlag(Qt::ControlModifier) || value.testFlag(Qt::MetaModifier)) result |= KeyModifiers::Ctrl;
    if (value.testFlag(Qt::AltModifier)) result |= KeyModifiers::Alt;
    return result;
}
}

class ViewportSurface final : public QWidget
{
public:
    ViewportSurface()
        : host(), controller(&camera), contentWatcher(new QFutureWatcher<ViewportContentBuildResult>(this)),
          diagnosticLabel(new QLabel(this))
    {
        setFocusPolicy(Qt::StrongFocus);
        setMouseTracking(true);
        setAcceptDrops(true);
        setStatusTip(tr("WASD move | Q/E down/up | Shift boost | Right drag look | 1/2/3 tools | L axes | P pivot and placement | Ctrl snap | Insert edit pivot | F focus"));
        flightTimer.setTimerType(Qt::PreciseTimer);
        flightTimer.setInterval(16);
        QObject::connect(&flightTimer, &QTimer::timeout, this, [this] { TickFlight(); });
        setStatusTip(statusTip() + tr(" | Ctrl+drag box | +Shift add | +Alt remove"));
        setStatusTip(statusTip() + tr(" | 0 views | Ctrl+4-9 save | 4-9 recall | Drop a GLB or OBJ in 3D"));
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_OpaquePaintEvent);
        setAttribute(Qt::WA_NoSystemBackground);
        camera.pivot = {0.0f, 1.0f, 0.0f};
        camera.orbitRadius = 10.0f;
        camera.yawRadians = 0.0;
        camera.pitchRadians = -0.25;
        diagnosticLabel->setWordWrap(true);
        diagnosticLabel->setAlignment(Qt::AlignCenter);
        diagnosticLabel->setStyleSheet(QStringLiteral(
            "QLabel { color: #f0c0c0; background: rgba(18, 20, 24, 210); padding: 12px; }"));
        diagnosticLabel->hide();
        resizeTimer.setSingleShot(true);
        resizeTimer.setInterval(16);
        QObject::connect(&resizeTimer, &QTimer::timeout, this, &ViewportSurface::FlushSurfaceResize);
        // Coalesce workspace notifications before dispatching the file scan.
        contentBuildTimer.setSingleShot(true);
        contentBuildTimer.setInterval(200);
        QObject::connect(&contentBuildTimer, &QTimer::timeout, this, [this] { StartContentBuild(); });
        QObject::connect(contentWatcher, &QFutureWatcher<ViewportContentBuildResult>::finished,
            this, [this]
        {
            if (shuttingDown) return;
            auto result = contentWatcher->result();
            auto current = workspace
                ? CaptureViewportContentInputs(*workspace, result.request.operationId)
                : std::nullopt;
            auto verified = std::move(result.verifiedInputs);
            const bool deferPending = !CanRenderViewport() && contentBuilds.Pending();
            if (deferPending)
            {
                contentBuilds.Cancel();
                contentDeferred = true;
            }
            const bool forImport = !importBuild.empty() && result.request.operationId == importBuild;
            auto completed = contentBuilds.Complete(std::move(result), current);
            if (deferPending) return;
            if (completed.publish)
            {
                contentDiagnostic.clear();
                diagnosticLabel->hide();
                publishedInputs = std::move(verified);
                if (contentListener) contentListener(completed.contentRoot);
                if (contentRoot == completed.contentRoot && snapGeometryReady)
                {
                    if (forImport) FinishImportPreview(true);
                    return;
                }
                // A held feature ID belongs to the old mesh topology.
                if (transformDrag && meshPreview)
                {
                    ClearGizmoDrag();
                    QToolTip::showText(mapToGlobal(lastPosition.toPoint()),
                        tr("Scene geometry changed. Start the snap again."), this);
                }
                contentRoot = completed.contentRoot;
                RebuildScene();
                if (forImport) FinishImportPreview(snapGeometryReady);
            }
            else if (!completed.stale && !completed.diagnosticCode.empty())
            {
                if (contentListener) contentListener({});
                contentDiagnostic = completed.diagnosticCode + ": " + completed.diagnosticMessage;
                if (forImport) FinishImportPreview(false, QString::fromStdString(completed.diagnosticMessage));
                if (contentRoot.empty())
                {
                    diagnosticLabel->setText(QString::fromStdString(contentDiagnostic));
                    diagnosticLabel->setGeometry(rect());
                    diagnosticLabel->show();
                }
                SetGameCamera(false);
            }
            if (completed.nextRequest) LaunchContentBuild(*completed.nextRequest);
            else if (completed.stale && workspace && !contentBuildTimer.isActive()) QueueContentScan();
        });
    }

    ~ViewportSurface() override
    {
        DetachWorkspace(); DetachSelection();
        StopContentBuild();
        host.Destroy();
    }

    ViewportMode mode = ViewportMode::Perspective;
    std::function<void(const std::filesystem::path&)> contentListener;
    EditorDocumentWorkspace* workspace = nullptr;
    SelectionManager* selection = nullptr;
    UndoRedoStack* journal = nullptr;
    TransformGizmo gizmo;

    void BindJournal(UndoRedoStack* value) noexcept
    {
        if (journal != value) StopPainting();
        if (journal != value) EndGizmoDrag(false);
        journal = value;
    }

    bool ShowingGameCamera() const noexcept { return gameCamera; }

    bool CanFrameCamera() const
    {
        return !gameCamera && !shuttingDown && observedScene && journal &&
            !placing && !paint && !previousTool && !transformDrag && !BoxActive() &&
            (!tiles || !tiles->Drawing());
    }

    CameraComposition Composition() const noexcept { return host.Composition(); }

    bool CanCompose() const
    {
        return !shuttingDown && observedScene && !importingModel && !placing &&
            !transformDrag && !BoxActive() && (!paint || !paint->Drawing()) &&
            (!tiles || !tiles->Drawing());
    }

    void FlushSurfaceResize()
    {
        if (!resizeDeferred || !CanRenderViewport()) return;
        resizeTimer.stop();
        resizeDeferred = false;
        host.Resize(PhysicalWidth(), PhysicalHeight(), static_cast<float>(devicePixelRatioF()));
        RequestFrame();
    }

    void FillCompositionMenu(QMenu* menu)
    {
        menu->clear();
        menu->setTitle(tr("Composition"));
        menu->setEnabled(CanCompose());
        const auto prefs = Composition();
        const auto apply = [this, scene = observedScene, revision = layoutRevision](CameraComposition next)
        {
            if (!CanCompose() || observedScene != scene || layoutRevision != revision) return;
            const bool resized = next.aspect != Composition().aspect;
            host.SetComposition(next);
            if (resized)
            {
                hoveredHandle = GizmoHandle::None;
                pendingPick.reset();
                NotifyViewChanged();
                // A preset is one resize. Match the new pick area before the next input.
                FlushSurfaceResize();
            }
            RequestFrame();
        };
        const auto option = [this, menu, apply](const QString& label, bool checked, CameraComposition next)
        {
            auto* action = menu->addAction(label);
            action->setCheckable(true);
            action->setChecked(checked);
            QObject::connect(action, &QAction::triggered, this, [apply, next] { apply(next); });
            return action;
        };
        const auto aspect = [prefs, option](const QString& label, CameraAspect value)
        {
            auto next = prefs;
            next.aspect = value;
            option(label, prefs.aspect == value, next);
        };
        menu->addSection(tr("Frame"));
        aspect(tr("Fit viewport"), CameraAspect::Fit);
        aspect(tr("16:9   Landscape"), CameraAspect::Landscape16x9);
        aspect(tr("9:16   Portrait"), CameraAspect::Portrait9x16);
        aspect(tr("4:3   Classic"), CameraAspect::Classic4x3);
        aspect(tr("1:1   Square"), CameraAspect::Square);
        menu->addSection(tr("Guides"));
        option(tr("Rule of thirds"), prefs.thirds, {prefs.aspect, !prefs.thirds, prefs.safeArea})
            ->setObjectName(QStringLiteral("SagaCameraThirds"));
        option(tr("Safe area (10% inset)"), prefs.safeArea, {prefs.aspect, prefs.thirds, !prefs.safeArea})
            ->setObjectName(QStringLiteral("SagaCameraSafeArea"));
        menu->addSeparator();
        auto* reset = menu->addAction(tr("Reset composition"));
        reset->setEnabled(prefs.aspect != CameraAspect::Fit || prefs.thirds || prefs.safeArea);
        QObject::connect(reset, &QAction::triggered, this, [apply] { apply({}); });
    }

    void FillCameraMenu(QMenu* menu, QMenu* compositionMenu)
    {
        menu->clear();
        if (shuttingDown || !observedScene) return;
        StopFlight();
        FillCompositionMenu(compositionMenu);
        menu->addMenu(compositionMenu);
        menu->addSeparator();
        auto* scene = observedScene;
        const auto target = scene->CameraTarget();
        using Kind = SceneCameraTarget::Kind;
        const auto current = [this, scene, revision = layoutRevision]
        {
            return !shuttingDown && scene == observedScene && layoutRevision == revision;
        };
        std::vector<const SceneEntityReadModel*> cameras;
        std::unordered_map<std::string, std::size_t> nameCounts;
        for (const auto& entity : scene->Entities())
        {
            if (entity.place != "World") continue;
            for (const auto& component : entity.components)
            {
                if (component.type != "Camera") continue;
                cameras.push_back(&entity);
                ++nameCounts[entity.name];
                break;
            }
        }
        if (target.kind == Kind::NeedsPrimary) menu->addSection(tr("Choose one game camera"));
        else if (const auto* primary = scene->FindEntity(target.entityId))
            menu->addSection(tr("Game camera - %1").arg(QString::fromStdString(primary->name)
                .replace(QStringLiteral("&"), QStringLiteral("&&"))));
        if (cameras.size() > 1 || target.kind == Kind::NeedsPrimary)
        {
            auto* choices = target.kind == Kind::NeedsPrimary ? menu : menu->addMenu(tr("Choose game camera"));
            for (const auto* entity : cameras)
            {
                const auto id = entity->entityId;
                const bool active = target.entityId == id;
                auto name = QString::fromStdString(entity->name);
                if (nameCounts.at(entity->name) > 1)
                    name += QStringLiteral("  (") + QString::fromStdString(id) + QStringLiteral(")");
                auto* choice = choices->addAction(name.replace(QStringLiteral("&"), QStringLiteral("&&")));
                choice->setCheckable(true);
                choice->setChecked(active);
                choice->setEnabled(!active && entity->transform.has_value() && CanFrameCamera());
                QObject::connect(choice, &QAction::triggered, this,
                    [this, id, current, history = journal]
                    {
                        if (!current() || history != journal || !CanFrameCamera()) return;
                        if (!SceneDocumentTransaction(*observedScene, *journal).SetPrimaryCamera(id))
                            QToolTip::showText(QCursor::pos(), tr("Could not change the game camera."), this);
                    });
            }
            if (target.kind == Kind::NeedsPrimary) return;
        }

        const bool create = target.kind == Kind::Empty;
        auto* apply = menu->addAction(create ? tr("Create game camera from this view")
                                             : tr("Set game camera to this view"));
        apply->setObjectName(QStringLiteral("SagaCameraFromView"));
        apply->setEnabled(CanFrameCamera());
        QObject::connect(apply, &QAction::triggered, this, [this, current, history = journal]
        {
            if (!current() || history != journal || !CanFrameCamera()) return;
            using Result = CameraFrameResult;
            const auto result = SceneDocumentTransaction(*observedScene, *journal).SetCameraFromView(camera);
            QString message;
            switch (result)
            {
                case Result::Created: message = tr("Game camera created. Click Camera to preview."); break;
                case Result::Updated: message = tr("Game camera updated. Click Camera to preview."); break;
                case Result::Unchanged: message = tr("The game camera already matches this view."); break;
                case Result::NeedsPrimary: message = tr("Use the Camera menu to choose one game camera."); break;
                case Result::InvalidParent: message = tr("Check the scale of the camera's parent objects."); break;
                case Result::InvalidView: message = tr("Choose a valid view for this scene."); break;
                case Result::Rejected: message = tr("Could not set the game camera. Check its Transform."); break;
            }
            QToolTip::showText(QCursor::pos(), message, this);
        });
        if (!create)
        {
            auto* select = menu->addAction(tr("Select game camera"));
            select->setEnabled(selection != nullptr);
            QObject::connect(select, &QAction::triggered, this, [this, current, id = target.entityId]
            {
                if (!current() || !selection || !observedScene->FindEntity(id)) return;
                selection->SetSelection(SceneSelectionId(observedScene->SceneId(), id));
            });
        }
    }

    // The navigation camera belongs to the editor. Never replace it with the
    // authored camera, including while saving bookmarks or closing a project.
    void SetGameCamera(bool on)
    {
        if (gameCamera == on) return;
        if (on)
        {
            QString problem;
            if (placing || paint || previousTool || transformDrag ||
                (tiles && tiles->Drawing()))
                problem = tr("Finish the current tool or press Esc before previewing the camera.");
            else if (!contentDiagnostic.empty())
                problem = tr("Fix the content build before previewing the camera.");
            else if (!observedScene || !snapGeometryReady || !host.Status().backendReady ||
                     host.LoadedSceneId() != observedScene->SceneId())
                problem = tr("Wait for the scene to finish loading.");
            else if (!host.HasGameCamera())
                problem = tr("Use the Camera arrow to create or choose a game camera.");
            if (!problem.isEmpty())
            {
                QToolTip::showText(QCursor::pos(), problem, this);
                return;
            }
            ResetViewportInput();
            hoveredHandle = GizmoHandle::None;
        }
        gameCamera = on;
        RequestFrame();
        NotifyViewChanged();
    }

    void SetMode(ViewportMode value)
    {
        SetGameCamera(false);
        StopPainting();
        StopFlight();
        CancelBox();
        EndGizmoDrag(false);
        mode = value;
        switch (mode)
        {
            case ViewportMode::Perspective:
                camera.mode = ProjectionMode::Perspective;
                break;
            case ViewportMode::Top:
                camera.SnapToAxis(AxisSnap::Top);
                break;
            case ViewportMode::Front:
                camera.SnapToAxis(AxisSnap::Front);
                break;
            case ViewportMode::Right:
                camera.SnapToAxis(AxisSnap::Right);
                break;
        }
        RequestFrame();
        NotifyViewChanged();
    }

    /// Select only picks objects; Move, Rotate and Scale show their gizmo.
    void SetTool(std::optional<GizmoMode> tool)
    {
        SetGameCamera(false);
        StopTiles(false);
        if (transformDrag) EndGizmoDrag(false);
        selectOnly = !tool.has_value();
        if (tool) gizmo.SetMode(*tool);
        hoveredHandle = GizmoHandle::None;
        cachedFrame.reset();
        RequestFrame();
        NotifyViewChanged();
    }

    /// Paint (a tile id) or Erase (an empty id) on a 2D scene's tiles; the
    /// scene bar's other tools end it. A click or a drag is one stroke.
    void SetTileTool(const std::string& tileId, const std::string& tileName = {})
    {
        if (!TwoDimensionalScene() || shuttingDown) return;
        SetGameCamera(false);
        StopPainting();
        EndPlacing();
        if (transformDrag) EndGizmoDrag(false);
        CancelBox();
        StopFlight();
        if (!tileId.empty())
        {
            brushTile = tileId;
            if (!tileName.empty()) brushTileName = tileName;
        }
        tiles = std::make_unique<TilemapBrush>(tileId);
        selectOnly = true;
        hoveredHandle = GizmoHandle::None;
        cachedFrame.reset();
        setCursor(Qt::CrossCursor);
        const auto local = QPointF(mapFromGlobal(QCursor::pos()));
        if (observedScene && rect().contains(local.toPoint()))
            tiles->Hover(*observedScene, TileTarget(), RayAt(local));
        RequestFrame();
        NotifyViewChanged();
    }

    void StopTiles(bool notify = true)
    {
        if (!tiles) return;
        tiles.reset();
        unsetCursor();
        RequestFrame();
        if (notify) NotifyViewChanged();
    }

    /// The chosen object, whose tilemap the brush prefers.
    std::string TileTarget() const
    {
        const auto* entity = PrimaryEntityWithTransform();
        return entity ? entity->entityId : std::string{};
    }

    std::unique_ptr<TilemapBrush> tiles;
    std::string brushTile = "floor";
    std::string brushTileName = "Floor";

    /// The open scene, or null; the scene bar reads it.
    [[nodiscard]] const SceneDocument* Scene() const noexcept { return observedScene; }

    void NotifyViewChanged()
    {
        if (onViewChanged) onViewChanged();
    }

    /// The move step the Snap button shows; the placement settings own it.
    [[nodiscard]] float SnapStep() const noexcept { return placement.snap.translateStep; }

    /// The scene bar's Snap menu: the same snapping and placement choices as
    /// the pivot menu (P), so both always agree.
    void FillSnapMenu(QMenu* menu)
    {
        if (!observedScene) return;
        PopulatePlacementMenu(menu, this, observedScene->Dimension() == SceneDimension::TwoD,
            journal && !previousTool, placement,
            [this] { return !shuttingDown && !transformDrag; },
            [this](PlacementCommand command)
            {
                ApplyLayout(GizmoLayoutAxis::Y, command, mapToGlobal(rect().center()));
            });
    }

    bool selectOnly = false;
    /// A distance setting shown in the scene: the object and its ring's size.
    std::string rangeEntity;
    float rangeMeters = 0.0f;
    void ShowRange(const std::string& entityId, std::optional<float> meters)
    {
        const std::string entity = meters ? entityId : std::string{};
        const float size = meters.value_or(0.0f);
        if (entity == rangeEntity && size == rangeMeters) return;
        rangeEntity = entity;
        rangeMeters = size;
        RequestFrame();
    }

    /// The object whose name is being picked elsewhere.
    std::string pointedEntity;
    void PointAt(const std::string& entityId)
    {
        if (entityId == pointedEntity) return;
        pointedEntity = entityId;
        RequestFrame();
    }

    /// A part being placed by pointing: where it would stand and its turn.
    struct PlacingState
    {
        std::function<bool(const std::array<float, 3>&, float)> place;
        std::function<void()> ended;
        std::optional<SagaEngine::Math::Vec3> at;
        float turnDegrees = 0.0f;
        float footprint = 1.0f;
        bool rightDown = false;
        /// Alt+click or an Alt drop on an object gives it what is placed.
        std::function<bool(const std::string&)> onObject;
    };
    std::optional<PlacingState> placing;

    bool TwoDimensionalScene() const
    { return observedScene && observedScene->Dimension() == SceneDimension::TwoD; }

    void BeginPlacing(std::function<bool(const std::array<float, 3>&, float)> place,
                      std::function<void()> ended, float footprint,
                      std::function<bool(const std::string&)> onObject = {})
    {
        SetGameCamera(false);
        EndPlacing();
        StopTiles();
        if (!observedScene || shuttingDown || !place) { if (ended) ended(); return; }
        if (paint) StopPainting();
        if (previousTool) FinishPivotEdit();
        EndGizmoDrag(false);
        CancelBox();
        StopFlight();
        pendingPick.reset();
        layoutClick = false;
        hoveredHandle = GizmoHandle::None;
        placing = PlacingState{std::move(place), std::move(ended), std::nullopt, 0.0f,
                               footprint > 0.0f ? footprint : 1.0f, false, std::move(onObject)};
        setCursor(Qt::CrossCursor);
        setFocus();
        const auto local = QPointF(mapFromGlobal(QCursor::pos()));
        if (rect().contains(local.toPoint())) placing->at = PlacementPoint(local);
        RequestFrame();
    }

    void EndPlacing()
    {
        if (!placing) return;
        auto ended = std::move(placing->ended);
        placing.reset();
        unsetCursor();
        RequestFrame();
        if (ended) ended();
    }

    /// Where a part would stand under the pointer: on the surface it points
    /// at in 3D, else on the ground (y = 0), or on the screen's plane
    /// (z = 0) in 2D. Snapping rounds it to the snap step.
    std::optional<SagaEngine::Math::Vec3> PlacementPoint(const QPointF& position)
    {
        if (!observedScene || !rect().contains(position.toPoint())) return std::nullopt;
        const bool twoDimensional = TwoDimensionalScene();
        std::optional<SagaEngine::Math::Vec3> point;
        if (!twoDimensional && host.Status().backendReady && host.LoadedSceneId() == observedScene->SceneId())
        {
            const auto ratio = static_cast<float>(devicePixelRatioF());
            if (const auto hit = host.PickSurface(static_cast<float>(position.x()) * ratio,
                                                  static_cast<float>(position.y()) * ratio, camera))
                point = hit->position;
        }
        if (!point)
        {
            const auto ray = RayAt(position);
            const float along = twoDimensional ? ray.direction.z : ray.direction.y;
            const float from = twoDimensional ? ray.origin.z : ray.origin.y;
            if (std::abs(along) < 1e-6f) return std::nullopt;
            const float t = -from / along;
            if (!(t >= 0.0f) || !std::isfinite(t)) return std::nullopt;
            point = SagaEngine::Math::Vec3{ray.origin.x + ray.direction.x * t, ray.origin.y + ray.direction.y * t,
                                           ray.origin.z + ray.direction.z * t};
            if (twoDimensional) point->z = 0.0f; else point->y = 0.0f;
        }
        if (snapAlways && SnapStep() > 0.0f)
        {
            const float step = SnapStep();
            const auto round = [step](float value) { return std::round(value / step) * step; };
            point->x = round(point->x);
            if (twoDimensional) point->y = round(point->y); else point->z = round(point->z);
        }
        return point;
    }

    /// The object under the pointer, if the scene view can tell.
    std::optional<std::string> ObjectAt(const QPointF& position) const
    {
        if (!observedScene || !host.Status().backendReady || host.LoadedSceneId() != observedScene->SceneId())
            return std::nullopt;
        const auto ratio = static_cast<float>(devicePixelRatioF());
        auto picked = host.Pick(static_cast<float>(position.x()) * ratio, static_cast<float>(position.y()) * ratio,
                                camera);
        if (picked && !observedScene->FindEntity(*picked)) picked.reset();
        return picked;
    }

    /// Gives the object under the pointer what is being placed. True when
    /// it took it; placing then ends.
    bool GiveToObjectAt(const QPointF& position)
    {
        if (!placing || !placing->onObject) return false;
        const auto target = ObjectAt(position);
        if (!target) return false;
        auto give = placing->onObject;
        const bool given = give(*target);
        if (given) EndPlacing();
        RequestFrame();
        return given;
    }

    /// The point a part would stand on under the middle of the view.
    std::optional<std::array<float, 3>> CentrePoint()
    {
        SetGameCamera(false);
        const auto point = PlacementPoint(QPointF(width() / 2.0, height() / 2.0));
        if (!point) return std::nullopt;
        return std::array<float, 3>{point->x, point->y, point->z};
    }

    // A file drag only previews the placement point. The source is read on drop,
    // and only a copy action is ever accepted from the file manager.
    std::optional<SagaEngine::Math::Vec3> modelPoint;
    bool importingModel = false;
    QPointer<ModelImportStrip> importStrip = new ModelImportStrip(this);

    // Only a scan requested after placement may finish the current preview.
    std::string importedEntity;
    std::string importBuild;
    QString importSummary;

    void ClearImportPreview()
    {
        importedEntity.clear();
        importBuild.clear();
        importSummary.clear();
    }

    void FinishImportPreview(bool ready, const QString& detail = {})
    {
        if (importedEntity.empty()) return;
        if (ready) importStrip->Finish(importSummary, true);
        else importStrip->Finish(tr("Model added. Preview unavailable. %1").arg(detail), false, true);
        ClearImportPreview();
    }

    void LayoutImportStrip()
    {
        // Standalone viewports do not have the editor's dock layout.
        if (importStrip && importStrip->parentWidget() == this)
        {
            const int h = importStrip->sizeHint().height();
            importStrip->setGeometry(0, height() - h, width(), h);
            importStrip->raise();
        }
    }

    std::function<void(const std::string&)> runCommand;

    bool CanImportModel() const
    {
        return !shuttingDown && !importingModel && workspace && journal && observedScene &&
            observedScene == workspace->ActiveScene() &&
            !placing && !paint && !tiles && !transformDrag && !previousTool;
    }

    static bool IsPicture(const QString& file)
    { return file.endsWith(QStringLiteral(".png"), Qt::CaseInsensitive); }

    bool FoldlightEnabled() const
    { return workspace && workspace->FoldlightEnabled(); }

    bool IsLocalModelFile(const QString& file) const
    {
        const bool fits = IsPicture(file) ? TwoDimensionalScene() || FoldlightEnabled()
            : (!TwoDimensionalScene() || FoldlightEnabled()) &&
              (ModelFormatForFile(QFileInfo(file).fileName().toStdString()) || IsModelArchive(file));
        return fits && !QDir::fromNativeSeparators(file).startsWith(QStringLiteral("//")) &&
               QFileInfo(file).isAbsolute();
    }

    QString DroppedModelFile(const QDropEvent& event) const
    {
        if (!CanImportModel() || !event.possibleActions().testFlag(Qt::CopyAction)) return {};
        const auto urls = event.mimeData()->urls();
        if (urls.size() != 1 || !urls.front().isLocalFile() || !urls.front().host().isEmpty()) return {};
        const auto file = urls.front().toLocalFile();
        return IsLocalModelFile(file) ? file : QString{};
    }

    /// A sound file dropped on the scene goes into the game's sounds, in a 2D or a 3D scene.
    QString DroppedSoundFile(const QDropEvent& event) const
    {
        if (!CanImportModel() || !workspace->Project() || !event.possibleActions().testFlag(Qt::CopyAction))
            return {};
        const auto urls = event.mimeData()->urls();
        if (urls.size() != 1 || !urls.front().isLocalFile() || !urls.front().host().isEmpty()) return {};
        const auto file = urls.front().toLocalFile();
        if (QDir::fromNativeSeparators(file).startsWith(QStringLiteral("//")) || !QFileInfo(file).isAbsolute())
            return {};
        return IsSoundFile(QFileInfo(file).filesystemFilePath()) ? file : QString{};
    }

    void AddSound(const QString& file)
    {
        const auto added = AddSoundFile(workspace->Project()->rootPath, QFileInfo(file).filesystemFilePath());
        if (added.failure.empty())
            if (auto* project = workspace->ProjectSource(); project && !project->Snapshot().dirty)
                (void)project->Reload();
        if (!importStrip) return;
        importStrip->Done(QFileInfo(file).fileName(),
            QString::fromStdString(added.failure.empty() ? added.note : added.failure), added.failure.empty());
    }

    void ChooseModel()
    {
        if (!CanImportModel())
        {
            QToolTip::showText(mapToGlobal(rect().center()), tr("Finish the current edit before importing a model."), this);
            return;
        }
        const bool sprite = TwoDimensionalScene();
        auto* dialog = new QFileDialog(this, sprite ? tr("Import a sprite or a sound")
                                                    : tr("Import a 3D model or a sound"));
        dialog->setObjectName(QStringLiteral("SagaModelFileDialog"));
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setFileMode(QFileDialog::ExistingFile);
        auto filters = sprite ? QStringList{tr("PNG pictures (*.png *.PNG)")} : ModelImportFilters();
        // Sounds go into the game's sounds, in a 2D or a 3D scene.
        filters.append(tr("Sounds (*.wav *.ogg *.flac *.mp3 *.WAV *.OGG *.FLAC *.MP3)"));
        dialog->setNameFilters(filters);
        dialog->setSupportedSchemes({QStringLiteral("file")});
        QObject::connect(dialog, &QFileDialog::fileSelected, this,
            [this, revision = workspace->RevisionFence(), expected = workspace->Generation()](const QString& file)
        {
            if (shuttingDown) return;
            const auto centre = rect().center();
            if (!CanImportModel() || workspace->RevisionFence() != revision || workspace->Generation() != expected)
            {
                QToolTip::showText(mapToGlobal(centre), tr("The scene changed. Import the model again."), this);
                return;
            }
            if (workspace->Project() && QFileInfo(file).isAbsolute() &&
                IsSoundFile(QFileInfo(file).filesystemFilePath()))
            {
                AddSound(file);
                return;
            }
            if (!IsLocalModelFile(file))
            {
                QToolTip::showText(mapToGlobal(centre), FoldlightEnabled()
                    ? tr("Choose one local PNG picture, model or model archive.") : TwoDimensionalScene()
                    ? tr("Choose one local PNG picture.") : tr("Choose one local model or model archive."), this);
                return;
            }
            const auto point = PlacementPoint(centre);
            if (!point)
            {
                QToolTip::showText(mapToGlobal(centre), tr("Point the view at a surface or the ground and try again."), this);
                return;
            }
            ImportModel(file, centre, *point);
        });
        // Extend the scene's existing choices so other import types stay available.
        if (FoldlightEnabled())
        {
            auto choices = dialog->nameFilters();
            if (sprite) choices << ModelImportFilters();
            else choices << tr("PNG pictures (*.png *.PNG)");
            choices.prepend(tr("All files (*)"));
            dialog->setWindowTitle(tr("Import"));
            dialog->setNameFilters(choices);
        }
        dialog->open();
    }

    void PlacePreparedModel(const KitItem& part, const KitPlacementAt& at,
                            SceneDocument* target, const QPoint& cursor)
    {
        importStrip->Busy(tr("Adding to scene…"));
        importStrip->repaint();
        const auto placed = PlaceKitItem(*workspace, *journal, part, std::nullopt, at);
        if (!placed.entityId)
        {
            importStrip->Finish(QString::fromStdString(placed.failure), false, true);
            return;
        }
        importedEntity = *placed.entityId;
        const auto count = part.models.size();
        importSummary = part.objects.front().kind == "Sprite" ? tr("Sprite added")
            : count == 1 ? tr("Model added") : tr("Added · %1 surfaces").arg(count);
        if (CanRenderViewport())
        {
            importStrip->Busy(tr("Preparing viewport…"));
            QueueContentScan();
        }
        else FinishImportPreview(true);
        const auto* format = ModelFormatForId(part.models.front().id);
        if (format && format->content == ModelContent::GeometryOnly)
            QToolTip::showText(cursor, tr("%1 geometry added. For textures, use a GLB with an embedded PNG or JPEG.")
                .arg(QString::fromLatin1(format->label)), this);
        else
            QToolTip::hideText();
        if (selection && observedScene == target && workspace && workspace->ActiveScene() == target)
            selection->SetSelection(SceneSelectionId(target->SceneId(), *placed.entityId));
        RequestFrame();
        if (runCommand) runCommand("saga.command.package.refresh");
    }

    void ImportModel(const QString& file, const QPointF& position, const SagaEngine::Math::Vec3& point,
                     std::shared_ptr<const ModelArchive> archive = {}, int index = -1)
    {
        const KitPlacementAt at{{point.x, point.y, point.z}, 0.0f, false};
        const auto revision = workspace->RevisionFence();
        const auto expected = workspace->Generation();
        const auto target = observedScene;
        const auto history = journal;
        const auto cursor = mapToGlobal(position.toPoint());
        QToolTip::hideText();
        ClearImportPreview();

        importingModel = true;
        NotifyViewChanged();
        // The document may change during the scan, the choice, or decompression.
        const auto finish = [this, revision, expected, target, history]
        {
            importingModel = false;
            if (shuttingDown) return false;
            NotifyViewChanged();
            if (!CanImportModel() || observedScene != target || journal != history ||
                workspace->RevisionFence() != revision || workspace->Generation() != expected)
            {
                importStrip->Finish(tr("Scene changed. Import the model again."), false, true);
                return false;
            }
            return true;
        };
        auto* job = new QFutureWatcher<ModelImportResult>(this);
        job->setObjectName(QStringLiteral("SagaModelImport"));
        const auto label = archive && index >= 0 && static_cast<std::size_t>(index) < archive->models.size()
            ? archive->models[index].path.section('/', -1) : QFileInfo(file).fileName();
        importStrip->Start(job, label, !archive && IsModelArchive(file));
        LayoutImportStrip();
        QObject::connect(job, &QFutureWatcher<ModelImportResult>::finished, this,
            [this, job, finish, file, position, point, target, at, cursor]
        {
            job->deleteLater();
            if (shuttingDown) return;
            const bool accepted = importStrip->EndRead();
            if (!finish() || !accepted || job->isCanceled()) return;
            auto result = job->future().takeResult();
            if (result.choices)
            {
                importStrip->Reset();
                importingModel = true;
                NotifyViewChanged();
                auto* picker = new ModelPicker(*result.choices, this);
                QObject::connect(picker, &QDialog::finished, this,
                    [this, picker, finish, file, position, point, choices = result.choices](int status)
                {
                    if (!finish() || status != QDialog::Accepted || picker->SelectedIndex() < 0) return;
                    ImportModel(file, position, point, choices, picker->SelectedIndex());
                });
                picker->open();
                return;
            }
            if (!result.part)
            {
                const auto problem = QString::fromStdString(result.problem);
                if (IsModelArchive(file))
                {
                    QToolTip::hideText();
                    auto* message = new QMessageBox(QMessageBox::Warning, tr("Model import failed"),
                                                    problem, QMessageBox::Ok, this);
                    message->setAttribute(Qt::WA_DeleteOnClose);
                    message->setTextFormat(Qt::PlainText);
                    message->open();
                }
                importStrip->Finish(tr("Import failed. %1").arg(problem), false, true);
                return;
            }
            if (result.omissions.empty())
            {
                PlacePreparedModel(*result.part, at, target, cursor);
                return;
            }
            // Keep the exact decoded part while the user decides. Never read
            // a potentially changed file a second time after confirmation.
            importStrip->Busy(tr("Waiting for confirmation…"));
            importingModel = true;
            NotifyViewChanged();
            QStringList details;
            for (const auto& omission : result.omissions)
                details << QStringLiteral("\u2022 ") + QString::fromStdString(omission);
            auto* review = new QMessageBox(QMessageBox::Warning, tr("Import as a static model"),
                tr("Import %1 with these changes?").arg(QString::fromStdString(result.part->displayName)),
                QMessageBox::Yes | QMessageBox::Cancel, this);
            review->setObjectName(QStringLiteral("SagaModelImportReview"));
            review->setAttribute(Qt::WA_DeleteOnClose);
            review->setTextFormat(Qt::PlainText);
            review->setInformativeText(details.join('\n'));
            review->button(QMessageBox::Yes)->setText(tr("Import static model"));
            review->setDefaultButton(QMessageBox::Cancel);
            QObject::connect(review, &QDialog::finished, this,
                [this, finish, target, at, cursor, part = std::make_shared<KitItem>(std::move(*result.part))](int choice)
            {
                if (!finish()) return;
                if (choice != QMessageBox::Yes)
                {
                    importStrip->Finish(tr("Import cancelled"), false);
                    return;
                }
                PlacePreparedModel(*part, at, target, cursor);
            });
            review->open();
        });
        // Never capture the scene, project, widgets or the drag event on the worker.
        job->setFuture(QtConcurrent::run([file, archive = std::move(archive), index]
            (QPromise<ModelImportResult>& promise)
        {
            if (IsPicture(file))
            {
                // A picture of 64 pixels or less reads as pixel art; 100
                // pixels make a meter, like a 2D camera of size 5 showing
                // ten meters top to bottom. A strip of square frames side by
                // side becomes an animation.
                SpriteImportOptions options;
                options.columns = 0;
                ModelImportResult result;
                result.part = ImportLocalSpritePart(QFileInfo(file).filesystemFilePath(), DecodeModelPng,
                                                    options, result.problem);
                if (!promise.isCanceled()) promise.addResult(std::move(result));
                return;
            }
            const ModelSurfaceProgress progress = [&promise](std::size_t prepared, std::size_t total)
            {
                if (promise.isCanceled()) return false;
                if (!prepared) promise.setProgressRange(0, static_cast<int>(total));
                promise.setProgressValue(static_cast<int>(prepared));
                return true;
            };
            auto result = archive ? ReadArchivedModel(*archive, index, progress)
                                  : PrepareModelImport(file, progress);
            if (!promise.isCanceled()) promise.addResult(std::move(result));
        }));
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override
    {
        modelPoint.reset();
        RequestFrame();
        QWidget::dragLeaveEvent(event);
    }


    // A card dragged from the Kit: the mark follows it, a drop places it.
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (!DroppedSoundFile(*event).isEmpty())
        {
            event->setDropAction(Qt::CopyAction);
            event->accept();
            return;
        }
        if (!DroppedModelFile(*event).isEmpty())
        {
            modelPoint = PlacementPoint(event->position());
            RequestFrame();
            event->setDropAction(Qt::CopyAction);
            event->accept();
            return;
        }
        if (placing && event->mimeData()->hasFormat(QString::fromLatin1(kKitCardMime)))
        {
            placing->at = PlacementPoint(event->position());
            RequestFrame();
            event->acceptProposedAction();
            return;
        }
        QWidget::dragEnterEvent(event);
    }

    void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (!DroppedSoundFile(*event).isEmpty())
        {
            event->setDropAction(Qt::CopyAction);
            event->accept();
            return;
        }
        if (!DroppedModelFile(*event).isEmpty())
        {
            modelPoint = PlacementPoint(event->position());
            RequestFrame();
            if (!modelPoint) { event->ignore(); return; }
            event->setDropAction(Qt::CopyAction);
            event->accept();
            return;
        }
        if (!placing || !event->mimeData()->hasFormat(QString::fromLatin1(kKitCardMime)))
        {
            event->ignore();
            return;
        }
        placing->at = PlacementPoint(event->position());
        RequestFrame();
        event->acceptProposedAction();
    }

    void dropEvent(QDropEvent* event) override
    {
        if (modelPoint) { modelPoint.reset(); RequestFrame(); }
        if (const auto sound = DroppedSoundFile(*event); !sound.isEmpty())
        {
            event->setDropAction(Qt::CopyAction);
            event->accept();
            AddSound(sound);
            return;
        }
        const auto file = DroppedModelFile(*event);
        if (!file.isEmpty())
        {
            const auto point = PlacementPoint(event->position());
            if (!point) { event->ignore(); return; }
            event->setDropAction(Qt::CopyAction);
            event->accept();
            ImportModel(file, event->position(), *point);
            return;
        }
        if (!placing || !event->mimeData()->hasFormat(QString::fromLatin1(kKitCardMime)))
        {
            event->ignore();
            return;
        }
        event->acceptProposedAction();
        if (event->modifiers().testFlag(Qt::AltModifier) && GiveToObjectAt(event->position())) return;
        PlaceAt(event->position(), false);
        // A drop places once; placing ends even when nothing could stand there.
        EndPlacing();
    }

    void PlaceAt(const QPointF& position, bool keepPlacing)
    {
        const auto point = PlacementPoint(position);
        if (!point) return;
        placing->at = point;
        auto place = placing->place; // placing can end while the part is added
        const bool placed = place({point->x, point->y, point->z}, placing->turnDegrees);
        if (placing && placed && !keepPlacing) EndPlacing();
        RequestFrame();
    }

    std::vector<TransformGizmoLine> PlacingLines() const
    {
        if (modelPoint)
            return PlacementMarkerOverlay(camera, *modelPoint, 0.0f, false, 1.0f,
                static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()),
                static_cast<float>(devicePixelRatioF()));
        if (!placing || !placing->at) return {};
        return PlacementMarkerOverlay(camera, *placing->at, placing->turnDegrees, TwoDimensionalScene(),
            placing->footprint, static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()),
            static_cast<float>(devicePixelRatioF()));
    }
    bool snapAlways = false;
    /// The scene bar listens here for tool, view and scene changes.
    std::function<void()> onViewChanged;

    void SetPreviewSun(bool enabled)
    {
        host.SetPreviewSunEnabled(enabled);
        RequestFrame();
    }
    bool PreviewSun() const noexcept { return host.PreviewSunEnabled(); }
    SagaEngine::Graphics::GraphicsGpuTimingReport GpuTimings() const
    { return host.GpuTimings(); }

    void BindWorkspace(EditorDocumentWorkspace* value)
    {
        DetachWorkspace(); workspace = value;
        if (workspace)
        {
            workspaceSubscription = workspace->SubscribeChanges([this]
            { SyncViewStateRoot(); BindScene(); QueueContentScan(); });
        }
        SyncViewStateRoot(); BindScene(); StartContentBuild();
        NotifyViewChanged();
    }

    ViewportCameraPose Pose() const
    {
        return {{camera.pivot.x, camera.pivot.y, camera.pivot.z},
                camera.orbitRadius, camera.yawRadians, camera.pitchRadians};
    }

    void ApplyPose(const ViewportCameraPose& pose)
    {
        camera.pivot = {pose.pivot[0], pose.pivot[1], pose.pivot[2]};
        camera.orbitRadius = pose.orbitRadius;
        camera.yawRadians = pose.yawRadians;
        camera.pitchRadians = pose.pitchRadians;
        RequestFrame();
    }

    // The camera is remembered per project: saved when the project closes or
    // changes, restored when it opens.
    void SyncViewStateRoot()
    {
        const auto* project = workspace ? workspace->Project() : nullptr;
        const std::filesystem::path root = project ?
            std::filesystem::path(project->rootPath) : std::filesystem::path{};
        if (root == viewStateRoot) return;
        SaveViewState();
        viewStateRoot = root;
        if (root.empty()) return;
        if (const auto stored = LoadProjectViewState(root).camera)
            ApplyPose(*stored);
    }

    void SaveViewState()
    {
        if (viewStateRoot.empty()) return;
        ProjectViewState state;
        state.camera = Pose();
        (void)SaveProjectViewState(viewStateRoot, state);
    }

    enum class ViewAction { Recall, Save, Clear };

    bool CanUseBookmarks() const
    {
        return !shuttingDown && observedScene && !viewStateRoot.empty() && !paint &&
               !transformDrag && !BoxActive() && input.buttons == MouseButton::None;
    }

    void UseBookmark(int number, ViewAction action)
    {
        if (!CanUseBookmarks()) return;
        StopFlight();
        const auto at = mapToGlobal(rect().center());
        const bool planar = controller.GetConfig().planar;
        const auto& id = observedScene->SceneId();
        if (action == ViewAction::Recall)
        {
            const auto views = LoadCameraBookmarks(viewStateRoot, id, planar);
            const auto found = views.find(number);
            if (found == views.end())
            {
                QToolTip::showText(at, tr("View %1 is empty. Press Ctrl+%1 to save it.").arg(number), this);
                return;
            }
            const auto& view = found->second;
            const auto target = view.view == "top" ? ViewportMode::Top :
                                view.view == "right" ? ViewportMode::Right :
                                view.view == "front" ? ViewportMode::Front : ViewportMode::Perspective;
            SetMode(target);
            ApplyPose(view.pose);
            camera.orthoHalfHeight = view.orthoHalfHeight;
            camera.farPlane = view.farPlane;
            (void)camera.Sanitize();
            if (planar) camera.SnapToAxis(AxisSnap::Front);
            hoveredHandle = GizmoHandle::None;
            RequestFrame();
            QToolTip::showText(at, tr("View %1").arg(number), this);
            return;
        }

        std::optional<CameraBookmark> value;
        if (action == ViewAction::Save)
        {
            const auto projection = planar || mode == ViewportMode::Front ? "front" :
                                    mode == ViewportMode::Top ? "top" :
                                    mode == ViewportMode::Right ? "right" : "perspective";
            value = CameraBookmark{Pose(), projection, camera.orthoHalfHeight, camera.farPlane};
        }
        if (!SaveCameraBookmark(viewStateRoot, id, planar, number, value))
            QToolTip::showText(at, tr("Could not update .saga/user/editor-view.json"), this);
        else
            QToolTip::showText(at, (value ? tr("Saved view %1") : tr("Cleared view %1")).arg(number), this);
    }

    void ShowBookmarks()
    {
        StopFlight();
        const bool planar = controller.GetConfig().planar;
        const auto views = LoadCameraBookmarks(viewStateRoot, observedScene->SceneId(), planar);
        auto* menu = new QMenu(this);
        menu->setObjectName(QStringLiteral("saga.viewport.bookmarks"));
        QObject::connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        menu->addSection(tr("Camera bookmarks"));
        for (int number = FirstCameraBookmark; number <= LastCameraBookmark; ++number)
        {
            const auto found = views.find(number);
            const bool saved = found != views.end();
            const auto label = saved ? QString::fromStdString(found->second.view) : tr("empty");
            auto* group = menu->addMenu(tr("%1   %2").arg(number).arg(label));
            const auto add = [&](const QString& text, ViewAction action, bool enabled)
            {
                auto* item = group->addAction(text);
                item->setEnabled(enabled);
                QObject::connect(item, &QAction::triggered, this,
                    [this, number, action, revision = layoutRevision, root = viewStateRoot,
                     scene = observedScene, planar]
                    {
                        if (!CanUseBookmarks() || revision != layoutRevision || root != viewStateRoot ||
                            scene != observedScene || planar != controller.GetConfig().planar) return;
                        UseBookmark(number, action);
                    });
            };
            add(tr("Recall\t%1").arg(number), ViewAction::Recall, saved);
            add((saved ? tr("Overwrite\tCtrl+%1") : tr("Save\tCtrl+%1")).arg(number), ViewAction::Save, true);
            add(tr("Clear"), ViewAction::Clear, saved);
        }
        const auto cursor = QCursor::pos();
        menu->popup(rect().contains(mapFromGlobal(cursor)) ? cursor : mapToGlobal(rect().center()));
    }

    void BindSelection(SelectionManager* value)
    {
        EndGizmoDrag(false);
        CancelBox();
        ResetPivot();
        DetachSelection(); selection = value;
        if (selection)
        {
            selectionSubscription = selection->Subscribe([this](const auto& values)
            {
                StopPainting();
                CancelBox();
                cachedFrame.reset();
                // A single captured handle survives a transient empty hierarchy row.
                if (transformDrag && values != transformDrag->Selection() &&
                    !(values.empty() && transformDrag->Selection().size() == 1))
                    EndGizmoDrag(false);
                if (!transformDrag)
                {
                    FinishPivotEdit();
                    selectionPivot.localPoint.reset();
                    if (selectionPivot.mode == SelectionPivotMode::Custom) selectionPivot.mode = SelectionPivotMode::Center;
                }
                host.SetHighlightedSelection(values);
                RequestFrame();
            });
            host.SetHighlightedSelection(selection->GetAll());
        }
        RequestFrame();
    }

    void Shutdown()
    {
        placing.reset();
        DetachWorkspace(); DetachSelection(); StopContentBuild(); host.Detach();
    }

protected:
    // A pick, brush stroke or fly key would operate on the hidden editor camera.
    bool event(QEvent* event) override
    {
        if (gameCamera)
        {
            switch (event->type())
            {
                case QEvent::ShortcutOverride:
                    if (static_cast<QKeyEvent*>(event)->key() != Qt::Key_Escape) break;
                    event->accept();
                    return true;
                case QEvent::KeyPress:
                    if (static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape)
                        SetGameCamera(false);
                    event->accept();
                    return true;
                case QEvent::DragEnter:
                case QEvent::DragMove:
                case QEvent::Drop:
                    event->ignore();
                    return true;
                case QEvent::MouseButtonPress:
                    setFocus(Qt::MouseFocusReason);
                    [[fallthrough]];
                case QEvent::MouseButtonDblClick:
                case QEvent::MouseButtonRelease:
                case QEvent::MouseMove:
                case QEvent::Wheel:
                case QEvent::KeyRelease:
                case QEvent::ContextMenu:
                    event->accept();
                    return true;
                default: break;
            }
        }
        return QWidget::event(event);
    }

    QPaintEngine* paintEngine() const override { return nullptr; }
    void paintEvent(QPaintEvent*) override
    {
        if (!CanRenderViewport()) return;
        if (gameCamera)
        {
            if (snapGeometryReady && host.RequestGameCameraFrame()) return;
            SetGameCamera(false);
        }
        FlushGizmoPreview();
        if (transformDrag && !previousTool) host.PreviewTransforms(*transformDrag);
        UpdateGizmoOverlay();
        (void)host.RequestFrame(camera);
    }
    void showEvent(QShowEvent* event) override
    {
        QWidget::showEvent(event);
        qApp->installEventFilter(this);
        if (host.Status().state == QtRenderHostState::Hidden) host.Show();
        else if (!host.Status().backendReady)
        {
            const auto surface = NativeSurface();
            if (surface) (void)host.Attach(*surface);
            else
            {
                diagnosticLabel->setText(QStringLiteral(
                    "EditorRender.SurfaceUnavailable: this Qt platform does not expose a supported native render surface."));
                diagnosticLabel->setGeometry(rect());
                diagnosticLabel->show();
            }
        }
        if (contentDeferred) QueueContentScan();
        if (resizeDeferred) resizeTimer.start();
        if (!snapGeometryReady) RebuildScene();
        RequestFrame();
    }
    void hideEvent(QHideEvent* event) override
    {
        qApp->removeEventFilter(this);
        FinishImportPreview(true);
        SetGameCamera(false);
        if (contentBuildTimer.isActive()) contentDeferred = true;
        contentBuildTimer.stop();
        resizeTimer.stop();
        StopPainting();
        EndPlacing();
        if (tiles) tiles->Cancel();
        ResetViewportInput();
        host.Hide();
        QWidget::hideEvent(event);
    }
    void focusOutEvent(QFocusEvent* event) override
    {
        if (paint) { paint->CancelStroke(); RequestFrame(); }
        if (tiles) { tiles->Cancel(); RequestFrame(); }
        CancelBox();
        StopFlight();
        pendingPick.reset();
        layoutClick = false;
        EndGizmoDrag(false);
        input = {};
        QWidget::focusOutEvent(event);
    }
    void resizeEvent(QResizeEvent* event) override
    {
        if (paint) paint->CancelStroke();
        CancelBox();
        diagnosticLabel->setGeometry(rect());
        LayoutImportStrip();
        resizeDeferred = true;
        if (CanRenderViewport()) resizeTimer.start();
        QWidget::resizeEvent(event);
    }
    void mousePressEvent(QMouseEvent* event) override
    {
        pendingPick.reset();
        if (event->button() == Qt::LeftButton || !event->buttons().testFlag(Qt::LeftButton))
            boxState = BoxState::Idle;
        else if (boxState != BoxState::Idle)
        {
            CancelBox();
            event->accept();
            return;
        }
        if (event->button() != Qt::RightButton) StopFlight();
        if (transformDrag) { event->accept(); return; }
        if (placing)
        {
            setFocus();
            if (event->button() == Qt::LeftButton)
            {
                if (event->modifiers().testFlag(Qt::AltModifier) && GiveToObjectAt(event->position()))
                {
                    event->accept();
                    return;
                }
                PlaceAt(event->position(), event->modifiers().testFlag(Qt::ShiftModifier));
                event->accept();
                return;
            }
            // Other buttons still move the camera; a right click ends placing.
            placing->rightDown = event->button() == Qt::RightButton;
        }
        if (paint)
        {
            setFocus();
            if (event->button() == Qt::RightButton) StopPainting();
            else if (event->button() == Qt::LeftButton && observedScene && journal)
            {
                if (paint->Surface() && (!host.Status().backendReady ||
                    host.LoadedSceneId() != observedScene->SceneId() || !snapGeometryReady))
                    QToolTip::showText(event->globalPosition().toPoint(), tr("Wait for the scene meshes."), this);
                else if (!paint->Begin(*observedScene))
                    QToolTip::showText(event->globalPosition().toPoint(), paint->Message(), this);
                else PaintAt(event->position());
            }
            return;
        }
        if (tiles && event->button() == Qt::LeftButton)
        {
            setFocus();
            if (observedScene && journal && !tiles->Begin(*observedScene, TileTarget(), RayAt(event->position())))
                QToolTip::showText(event->globalPosition().toPoint(), QString::fromStdString(tiles->Message()), this);
            RequestFrame();
            event->accept();
            return;
        }
        layoutClick = event->button() == Qt::RightButton && event->buttons() == Qt::RightButton &&
                      !event->modifiers() && !transformDrag && flightMask == FlyDirection::None &&
                      selection && !selection->IsEmpty();
        lastPosition = event->position(); pressPosition = lastPosition;
        input.buttons = Buttons(event->buttons()); input.modifiers = Modifiers(event->modifiers());
        setFocus();
        if (event->button() == Qt::LeftButton && !event->modifiers().testFlag(Qt::ShiftModifier))
            BeginGizmoDrag(event->position());
        if (event->button() == Qt::LeftButton && event->buttons() == Qt::LeftButton &&
            !transformDrag && selection && observedScene)
        {
            using Mode = SelectionManager::PickMode;
            pendingPick = HasModifier(input.modifiers, KeyModifiers::Ctrl) ? Mode::Toggle :
                          HasModifier(input.modifiers, KeyModifiers::Shift) ? Mode::Add :
                          Mode::Replace;
            // Handle hits and painting have first refusal. A short Ctrl click still toggles.
            if (event->modifiers().testFlag(Qt::ControlModifier))
            {
                using Op = ViewportBoxSelection::Operation;
                boxOperation = event->modifiers().testFlag(Qt::AltModifier) ? Op::Remove :
                               event->modifiers().testFlag(Qt::ShiftModifier) ? Op::Add : Op::Replace;
                boxState = BoxState::Armed;
            }
        }
        if (placing) { layoutClick = false; pendingPick.reset(); }
    }
    void mouseMoveEvent(QMouseEvent* event) override
    {
        const auto position = event->position();
        if (boxState != BoxState::Idle)
        {
            if (!event->buttons().testFlag(Qt::LeftButton))
            {
                CancelBox();
                boxState = BoxState::Idle;
                input.buttons = Buttons(event->buttons());
            }
            else if (boxState != BoxState::Cancelled)
            {
                lastPosition = position;
                if ((position - pressPosition).manhattanLength() >= kClickDistance)
                {
                    boxState = BoxState::Dragging;
                    pendingPick.reset();
                    hoveredHandle = GizmoHandle::None;
                }
                if (boxState == BoxState::Dragging) RequestFrame();
            }
            event->accept();
            return;
        }
        if (paint)
        {
            if (paint->Drawing() && !event->buttons().testFlag(Qt::LeftButton))
                paint->CancelStroke();
            PaintAt(position);
            return;
        }
        if (tiles && observedScene)
        {
            if (tiles->Drawing() && !event->buttons().testFlag(Qt::LeftButton)) tiles->Cancel();
            if (tiles->Drawing()) tiles->Add(RayAt(position));
            else tiles->Hover(*observedScene, TileTarget(), RayAt(position));
            RequestFrame();
            // The other buttons still move the camera.
            if (tiles->Drawing()) { event->accept(); return; }
        }
        if (placing && !event->buttons())
        {
            if (!hasFocus()) setFocus();
            placing->at = PlacementPoint(position);
            lastPosition = position;
            RequestFrame();
            return;
        }
        // Keep a stationary right click available for the selection menu.
        if (layoutClick && event->buttons() == Qt::RightButton &&
            (position - pressPosition).manhattanLength() < kClickDistance) return;
        if (layoutClick && (position - pressPosition).manhattanLength() >= kClickDistance)
            layoutClick = false;
        // A pan or orbit can end back at its start. It must never become a click.
        if (pendingPick && (position - pressPosition).manhattanLength() >= kClickDistance)
            pendingPick.reset();
        if (transformDrag)
        {
            UpdateGizmoDrag(position, event->modifiers().testFlag(Qt::ControlModifier));
            lastPosition = position; RequestFrame(); return;
        }
        input.mouseDeltaX = static_cast<float>(position.x() - lastPosition.x());
        input.mouseDeltaY = static_cast<float>(position.y() - lastPosition.y());
        input.cursorX = static_cast<float>(position.x() * devicePixelRatioF());
        input.cursorY = static_cast<float>(position.y() * devicePixelRatioF());
        input.viewportW = static_cast<float>(PhysicalWidth()); input.viewportH = static_cast<float>(PhysicalHeight());
        input.buttons = Buttons(event->buttons()); input.modifiers = Modifiers(event->modifiers());
        if (!event->buttons())
        {
            const auto previous = hoveredHandle;
            UpdateGizmoHover(position);
            lastPosition = position;
            input.mouseDeltaX = input.mouseDeltaY = 0.0f;
            if (previous != hoveredHandle) RequestFrame();
            return;
        }
        // The flight timer owns keyboard translation. Mouse events only turn the view.
        input.deltaSeconds = 0.0f;
        (void)controller.Tick(input); input.mouseDeltaX = input.mouseDeltaY = 0.0f;
        lastPosition = position;
#if defined(Q_OS_WIN)
        if (event->buttons() == Qt::RightButton && CanFly() && width() > 40 && height() > 40 &&
            !rect().adjusted(4, 4, -4, -4).contains(position.toPoint()))
        {
            const auto centre = rect().center();
            lastPosition = centre;
            QCursor::setPos(mapToGlobal(centre));
        }
#endif
        RequestFrame();
    }
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        input.buttons = Buttons(event->buttons());
        if (boxState != BoxState::Idle)
        {
            if (event->button() != Qt::LeftButton) { event->accept(); return; }
            const auto state = boxState;
            boxState = BoxState::Idle;
            const bool moved = (event->position() - pressPosition).manhattanLength() >= kClickDistance;
            if (state != BoxState::Armed || moved)
            {
                pendingPick.reset();
                RequestFrame();
                event->accept();
                if (state != BoxState::Cancelled && moved) SelectBox(event->position());
                return;
            }
        }
        if (tiles && event->button() == Qt::LeftButton && tiles->Drawing())
        {
            // The step notifies the workspace at once, so hold the brush meanwhile.
            auto brush = std::move(tiles);
            auto* scene = observedScene;
            brush->Add(RayAt(event->position()));
            const auto changed = scene && journal ? brush->Finish(*scene, *journal) : std::nullopt;
            brush->Cancel();
            if (!brush->Message().empty())
                QToolTip::showText(event->globalPosition().toPoint(), QString::fromStdString(brush->Message()), this);
            const bool stillBound = !shuttingDown && observedScene == scene && scene && !tiles && TwoDimensionalScene();
            // The inspector then shows the tiles just painted.
            if (changed && stillBound && selection)
                selection->SetSelection(SceneSelectionId(scene->SceneId(), *changed));
            if (stillBound && !tiles) tiles = std::move(brush);
            else if (!tiles) { unsetCursor(); NotifyViewChanged(); }
            RequestFrame();
            event->accept();
            return;
        }
        if (paint)
        {
            if (event->button() == Qt::LeftButton && paint->Drawing() && observedScene && journal)
            {
                PaintAt(event->position());
                // The transaction notifies the workspace synchronously.
                auto tool = std::move(paint);
                auto* scene = observedScene;
                const auto ids = selection ? selection->GetAll() : std::vector<SelectableId>{};
                const auto savedPivot = selectionPivot;
                auto* owner = selection;
                auto* history = journal;
                const bool committed = tool->Finish(*scene, *history);
                QToolTip::showText(event->globalPosition().toPoint(), tool->Message(), this);
                const auto stillBound = [&]
                {
                    return !shuttingDown && observedScene == scene && selection && selection == owner &&
                           journal == history && !ids.empty() && !paint && !transformDrag && !previousTool;
                };
                if (committed && stillBound() && selection->IsEmpty()) selection->SetSelection(ids);
                if (stillBound() &&
                    ids == selection->GetAll() && tool->Flat() == (scene->Dimension() == SceneDimension::TwoD))
                {
                    selectionPivot = savedPivot;
                    cachedFrame.reset();
                    paint = std::move(tool);
                }
                else if (!paint) unsetCursor();
                RequestFrame();
            }
            return;
        }
        if (placing && event->button() == Qt::RightButton && placing->rightDown)
        {
            placing->rightDown = false;
            if ((event->position() - pressPosition).manhattanLength() < kClickDistance)
            {
                layoutClick = false;
                EndPlacing();
                event->accept();
                return;
            }
        }
        const bool openLayout = layoutClick && event->button() == Qt::RightButton &&
            !event->buttons() && (event->position() - pressPosition).manhattanLength() < kClickDistance;
        layoutClick = false;
        if (openLayout)
        {
            ShowLayoutMenu(event->globalPosition().toPoint());
            return;
        }
        if (transformDrag && event->button() == Qt::LeftButton)
        {
            if (event->position() != lastPosition)
            {
                lastPosition = event->position();
                UpdateGizmoDrag(lastPosition, event->modifiers().testFlag(Qt::ControlModifier));
            }
            EndGizmoDrag(true);
            RequestFrame(); return;
        }
        const auto pickMode = pendingPick;
        pendingPick.reset();
        if (pickMode && event->button() == Qt::LeftButton &&
            (event->position() - pressPosition).manhattanLength() < kClickDistance &&
            selection && observedScene)
        {
            // The previous scene can still be on screen while the new content builds.
            const auto& loaded = host.LoadedSceneId();
            if (!loaded.empty() && loaded != observedScene->SceneId()) return;
            const auto picked = host.Pick(static_cast<float>(event->position().x() * devicePixelRatioF()),
                static_cast<float>(event->position().y() * devicePixelRatioF()), camera);
            if (picked && !observedScene->FindEntity(*picked)) return;
            const auto id = picked ? SceneSelectionId(observedScene->SceneId(), *picked)
                                   : kInvalidSelectableId;
            selection->ApplyPick(id, *pickMode);
        }
        RequestFrame();
    }
    void wheelEvent(QWheelEvent* event) override
    {
        if (BoxActive()) { event->accept(); return; }
        if (paint && paint->Drawing()) { event->accept(); return; }
        if (transformDrag) { event->accept(); return; }
        if (CanFly() && event->buttons().testFlag(Qt::RightButton))
        {
            layoutClick = false;
            auto config = controller.GetConfig();
            const float ticks = static_cast<float>(event->angleDelta().y()) / 120.0f;
            config.flyBaseSpeed = std::clamp(config.flyBaseSpeed * std::pow(1.25f, ticks), 0.5f, 128.0f);
            controller.SetConfig(config);
            QToolTip::showText(event->globalPosition().toPoint(),
                tr("Camera speed: %1 units/s").arg(config.flyBaseSpeed, 0, 'f', 1), this);
            event->accept();
            return;
        }
        input.scrollDelta = static_cast<float>(event->angleDelta().y()) / 120.0f;
        input.viewportW = static_cast<float>(PhysicalWidth()); input.viewportH = static_cast<float>(PhysicalHeight());
        (void)controller.Tick(input); input.scrollDelta = 0.0f; RequestFrame();
    }
    void keyPressEvent(QKeyEvent* event) override
    {
        if (BoxActive())
        {
            if (event->key() == Qt::Key_Escape) CancelBox();
            event->accept();
            return;
        }
        if (paint && event->key() == Qt::Key_Escape)
        {
            StopPainting();
            event->accept();
            return;
        }
        if (tiles && event->key() == Qt::Key_Escape)
        {
            if (tiles->Drawing()) { tiles->Cancel(); RequestFrame(); }
            else SetTool(std::nullopt);
            event->accept();
            return;
        }
        if (placing)
        {
            if (event->key() == Qt::Key_Escape)
            {
                EndPlacing();
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_R && !event->isAutoRepeat() &&
                (event->modifiers() & ~Qt::ShiftModifier) == Qt::NoModifier)
            {
                const float step = event->modifiers().testFlag(Qt::ShiftModifier) ? -90.0f : 90.0f;
                placing->turnDegrees = std::fmod(placing->turnDegrees + step + 360.0f, 360.0f);
                RequestFrame();
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_B) { event->accept(); return; }
        }
        if (event->key() == Qt::Key_B && !event->modifiers() && !event->isAutoRepeat() &&
            !transformDrag && input.buttons == MouseButton::None)
        {
            if (paint) StopPainting();
            else StartPainting();
            event->accept();
            return;
        }
        if (paint) { QWidget::keyPressEvent(event); return; }
        if (transformDrag && event->key() == Qt::Key_Control)
        {
            if (!event->isAutoRepeat()) { UpdateGizmoDrag(lastPosition, true); RequestFrame(); }
            event->accept();
            return;
        }
        const auto key = event->key();
        if (key == Qt::Key_Escape && previousTool && !event->isAutoRepeat())
        {
            EndGizmoDrag(false);
            FinishPivotEdit();
            event->accept();
            return;
        }
        const bool viewNumber = key >= Qt::Key_4 && key <= Qt::Key_9;
        if (((key == Qt::Key_0 && !event->modifiers()) ||
             (viewNumber && (!event->modifiers() || event->modifiers() == Qt::ControlModifier))) &&
            CanUseBookmarks())
        {
            if (!event->isAutoRepeat())
            {
                if (key == Qt::Key_0) ShowBookmarks();
                else UseBookmark(key - Qt::Key_0, event->modifiers() == Qt::ControlModifier ?
                                 ViewAction::Save : ViewAction::Recall);
            }
            event->accept();
            return;
        }
        if (!transformDrag && input.buttons == MouseButton::None && observedScene && selection &&
            !selection->IsEmpty() && ((key == Qt::Key_Insert && !event->modifiers()) ||
            (key == Qt::Key_P && (!event->modifiers() || event->modifiers() == Qt::ShiftModifier))))
        {
            if (!event->isAutoRepeat())
            {
                StopFlight();
                if (key == Qt::Key_Insert) TogglePivotEdit();
                else if (event->modifiers() == Qt::ShiftModifier) ResetPivot();
                else
                {
                    const auto cursor = QCursor::pos();
                    ShowPivotMenu(rect().contains(mapFromGlobal(cursor)) ? cursor : mapToGlobal(rect().center()));
                }
            }
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_L && !event->modifiers() &&
            input.buttons == MouseButton::None && !transformDrag && !controller.GetConfig().planar)
        {
            if (!event->isAutoRepeat())
            {
                localAxes = !localAxes;
                cachedFrame.reset();
                hoveredHandle = GizmoHandle::None;
                QToolTip::showText(mapToGlobal(rect().center()),
                    localAxes ? tr("Local axes") : tr("World axes"), this);
                RequestFrame();
            }
            event->accept();
            return;
        }
        if (IsFlightKey(*event))
        {
            if (!event->isAutoRepeat())
            {
                layoutClick = false;
                pendingPick.reset();
                if (flightTimer.isActive()) TickFlight();
                flightMask |= FlightKey(event->key());
                if (!flightTimer.isActive())
                {
                    flightClock.start();
                    flightTimer.start();
                }
            }
            event->accept();
            return;
        }
        if ((event->key() == Qt::Key_Menu ||
            (event->key() == Qt::Key_F10 && event->modifiers() == Qt::ShiftModifier)) &&
            selection && !selection->IsEmpty() && !transformDrag && !event->isAutoRepeat() &&
            input.buttons == MouseButton::None)
        {
            ShowLayoutMenu(mapToGlobal(rect().center()));
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Escape && flightTimer.isActive())
        {
            StopFlight();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Escape) layoutClick = false;
        if ((key == Qt::Key_F || key == Qt::Key_Home) && !event->modifiers() &&
            !transformDrag && input.buttons == MouseButton::None)
        {
            if (!event->isAutoRepeat())
            {
                StopFlight();
                FrameView(key == Qt::Key_Home);
            }
            event->accept();
            return;
        }
        else if (event->key() == Qt::Key_Escape && !event->isAutoRepeat())
        {
            pendingPick.reset();
            if (transformDrag) EndGizmoDrag(false);
            else if (selection) selection->ClearSelection();
            event->accept();
            return;
        }
        else if (!event->modifiers() && input.buttons == MouseButton::None && !transformDrag &&
                 (event->key() == Qt::Key_1 || event->key() == Qt::Key_2 ||
                  event->key() == Qt::Key_3 || event->key() == Qt::Key_R ||
                  (!CanFly() && (event->key() == Qt::Key_W || event->key() == Qt::Key_E))))
        {
            FinishPivotEdit();
            selectOnly = false;
            cachedFrame.reset();
            gizmo.SetMode((key == Qt::Key_1 || key == Qt::Key_W) ? GizmoMode::Translate :
                          (key == Qt::Key_2 || key == Qt::Key_E) ? GizmoMode::Rotate : GizmoMode::Scale);
            hoveredHandle = GizmoHandle::None;
            RequestFrame();
            NotifyViewChanged();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

    void keyReleaseEvent(QKeyEvent* event) override
    {
        if (transformDrag && event->key() == Qt::Key_Control)
        {
            if (!event->isAutoRepeat()) { UpdateGizmoDrag(lastPosition, false); RequestFrame(); }
            event->accept();
            return;
        }
        const auto direction = FlightKey(event->key());
        if (direction != FlyDirection::None && HasDirection(flightMask, direction))
        {
            if (!event->isAutoRepeat())
            {
                // Integrate the last fraction of a frame, including very short taps.
                TickFlight();
                flightMask = static_cast<FlyDirection>(
                    static_cast<unsigned>(flightMask) & ~static_cast<unsigned>(direction));
                if (flightMask == FlyDirection::None) StopFlight();
            }
            event->accept();
            return;
        }
        QWidget::keyReleaseEvent(event);
    }

private:
    static FlyDirection FlightKey(int key) noexcept
    {
        switch (key)
        {
            case Qt::Key_W: return FlyDirection::Forward;
            case Qt::Key_S: return FlyDirection::Backward;
            case Qt::Key_A: return FlyDirection::Left;
            case Qt::Key_D: return FlyDirection::Right;
            case Qt::Key_Q: return FlyDirection::Down;
            case Qt::Key_E: return FlyDirection::Up;
            default: return FlyDirection::None;
        }
    }

    bool CanFly() const noexcept
    {
        return !gameCamera && !shuttingDown && !transformDrag && !controller.GetConfig().planar &&
               camera.mode == ProjectionMode::Perspective;
    }

    bool IsFlightKey(const QKeyEvent& key) const noexcept
    {
        const auto buttons = QApplication::mouseButtons();
        return !paint && !BoxActive() && CanFly() && FlightKey(key.key()) != FlyDirection::None &&
               !(key.modifiers() & (Qt::ControlModifier | Qt::MetaModifier | Qt::AltModifier)) &&
               (buttons == Qt::NoButton || buttons == Qt::RightButton ||
                (hasFocus() && buttons == Qt::LeftButton));
    }

    // Take focus on the first deliberate movement key, never on pointer entry.
    // Text input and keyboard grabs remain owned by their original widgets.
    bool eventFilter(QObject* receiver, QEvent* event) override
    {
        const auto type = event->type();
        if (type != QEvent::ShortcutOverride && type != QEvent::KeyPress &&
            type != QEvent::KeyRelease) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        const auto dir = FlightKey(key->key());
        if (dir == FlyDirection::None) return false;
        // The scene is a native child window. Handle its keys once, before forwarding.
        const bool nativeKey = hasFocus() &&
            (receiver == windowHandle() || receiver == window()->windowHandle());
        if (type == QEvent::KeyRelease)
        {
            if (!nativeKey || !HasDirection(flightMask, dir)) return false;
            if (QApplication::activePopupWidget() || QApplication::activeModalWidget() ||
                QWidget::keyboardGrabber()) { StopFlight(); return false; }
            keyReleaseEvent(key);
            return true;
        }
        if (!IsFlightKey(*key) || !isVisible() || !isEnabled() || !isActiveWindow() ||
            QApplication::activePopupWidget() || QApplication::activeModalWidget() ||
            QWidget::keyboardGrabber()) return false;

        if (!nativeKey && receiver != this)
        {
            auto* focus = QApplication::focusWidget();
            if (receiver != (focus ? focus : window()) || hasFocus() || !underMouse() ||
                key->isAutoRepeat() || QApplication::mouseButtons() != Qt::NoButton ||
                (focus && focus->window() != window())) return false;
            for (auto* widget = focus; widget; widget = widget->parentWidget())
            {
                if (widget->testAttribute(Qt::WA_InputMethodEnabled) ||
                    qobject_cast<QLineEdit*>(widget) || qobject_cast<QAbstractSpinBox*>(widget) ||
                    qobject_cast<QComboBox*>(widget) || qobject_cast<QPlainTextEdit*>(widget) ||
                    qobject_cast<QTextEdit*>(widget)) return false;
                if (widget == window()) break;
            }
        }
        if (type == QEvent::ShortcutOverride)
        {
            event->accept();
            return true;
        }
        if (receiver == this) return false; // Normal QWidget dispatch.
        if (!nativeKey) setFocus(Qt::ShortcutFocusReason);
        if (!hasFocus()) return false;
        keyPressEvent(key);
        return key->isAccepted();
    }

    void StopFlight()
    {
        flightTimer.stop();
        flightMask = FlyDirection::None;
    }

    void ResetViewportInput()
    {
        StopFlight();
        CancelBox();
        pendingPick.reset();
        layoutClick = false;
        input = {};
        if (transformDrag) EndGizmoDrag(false);
    }

    bool BoxActive() const noexcept
    {
        return boxState == BoxState::Armed || boxState == BoxState::Dragging;
    }

    void CancelBox()
    {
        if (!BoxActive()) return;
        boxState = BoxState::Cancelled;
        pendingPick.reset();
        RequestFrame();
    }

    ViewportBoxSelection BoxAt(const QPointF& end) const
    {
        return {pressPosition, end, devicePixelRatioF(),
                static_cast<int>(PhysicalWidth()), static_cast<int>(PhysicalHeight())};
    }

    void SelectBox(const QPointF& end)
    {
        if (!selection || !observedScene || shuttingDown || !host.Status().backendReady ||
            host.LoadedSceneId() != observedScene->SceneId()) return;
        const auto box = BoxAt(end);
        if (box.pixels.isEmpty()) return;
        const ViewportBoxSelection::Query query(box, camera,
            static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()));
        std::vector<SelectableId> hits;
        bool available = false;
        host.VisitMeshBounds([&](const std::string& id, const SagaEngine::Math::Aabb3& bounds)
        {
            if (!observedScene->FindEntity(id)) return;
            available = true;
            if (query.Matches(bounds)) hits.push_back(SceneSelectionId(observedScene->SceneId(), id));
        });
        if (available) ViewportBoxSelection::Apply(*selection, boxOperation, hits);
    }

    void TickFlight()
    {
        if (!CanFly() || !hasFocus() || !isVisible() || flightMask == FlyDirection::None)
        {
            StopFlight();
            return;
        }
        ViewportInputState step;
        step.flyMask = flightMask;
        step.modifiers = Modifiers(QGuiApplication::keyboardModifiers());
        step.deltaSeconds = std::min(0.05f, static_cast<float>(flightClock.nsecsElapsed()) * 1.0e-9f);
        flightClock.start();
        (void)controller.Tick(step);
        RequestFrame();
        if (!flightInfo.isValid() || flightInfo.elapsed() >= 125)
        {
            flightInfo.start();
            if (auto* bar = window()->findChild<QStatusBar*>(QString(), Qt::FindDirectChildrenOnly))
            {
                const auto eye = camera.GetPosition();
                bar->showMessage(tr("Camera   X %1   Y %2   Z %3   |   Draws %4   Frame %5")
                    .arg(eye.x, 0, 'f', 2).arg(eye.y, 0, 'f', 2).arg(eye.z, 0, 'f', 2)
                    .arg(static_cast<qulonglong>(host.Status().drawCount))
                    .arg(static_cast<qulonglong>(host.Status().framesRendered)), 900);
            }
        }
    }

    std::uint32_t PhysicalWidth() const
    { return static_cast<std::uint32_t>(std::max(1.0, width() * devicePixelRatioF())); }
    std::uint32_t PhysicalHeight() const
    { return static_cast<std::uint32_t>(std::max(1.0, height() * devicePixelRatioF())); }

    std::optional<QtRenderSurface> NativeSurface()
    {
        QtRenderSurface surface;
        surface.width = PhysicalWidth(); surface.height = PhysicalHeight();
        surface.devicePixelRatio = static_cast<float>(devicePixelRatioF());
#if defined(Q_OS_WIN)
        surface.native.backend = Saga::NativeWindowBackend::Win32;
        surface.native.window = reinterpret_cast<void*>(winId());
#elif defined(Q_OS_MACOS)
        surface.native.backend = Saga::NativeWindowBackend::Cocoa;
        surface.native.window = reinterpret_cast<void*>(winId());
#elif defined(Q_OS_LINUX)
        if (QGuiApplication::platformName() == QStringLiteral("xcb"))
        {
            auto* native = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
            if (!native) return std::nullopt;
            surface.native.backend = Saga::NativeWindowBackend::X11;
            surface.native.display = native->display();
            surface.native.xcbConnection = native->connection();
            surface.native.windowId = static_cast<uintptr_t>(winId());
        }
        else return std::nullopt;
#else
        return std::nullopt;
#endif
        return surface;
    }

    bool CanRenderViewport() const
    {
        return !shuttingDown && isVisible() && !window()->isMinimized();
    }

    void QueueContentScan()
    {
        if (shuttingDown) return;
        contentDeferred = !CanRenderViewport();
        if (!contentDeferred) contentBuildTimer.start();
    }

    void RequestFrame()
    {
        if (!CanRenderViewport() || framePending) return;
        framePending = true;
        QTimer::singleShot(0, this, [this]
        {
            framePending = false;
            if (CanRenderViewport()) update();
        });
    }

    void BindScene()
    {
        if (observedScene && workspace && observedScene == workspace->ActiveScene() &&
            boundSceneGeneration == workspace->Generation() &&
            sceneSubscription != SceneDocument::InvalidChangeSubscription) return;
        boundSceneGeneration = workspace ? workspace->Generation() : 0;
        if (observedScene && sceneSubscription != SceneDocument::InvalidChangeSubscription)
            observedScene->UnsubscribeChanges(sceneSubscription);
        auto* nextScene = workspace ? workspace->ActiveScene() : nullptr;
        cachedFrame.reset();
        const bool switched = observedScene != nextScene;
        if (switched)
        {
            if (!importingModel) importStrip->Reset();
            ClearImportPreview();
            modelPoint.reset();
            CancelBox();
            StopPainting();
            StopTiles(false);
            EndPlacing();
            gameCamera = false;
            pendingPick.reset();
            snapshotBuilder = {};
            ++layoutRevision;
            ClearGizmoDrag();
            ResetPivot();
        }
        observedScene = nextScene;
        sceneSubscription = SceneDocument::InvalidChangeSubscription;
        if (observedScene)
            sceneSubscription = observedScene->SubscribeChanges([this]
            {
                CancelBox();
                ++layoutRevision;
                if (!importedEntity.empty() && !observedScene->FindEntity(importedEntity))
                {
                    importStrip->Reset();
                    ClearImportPreview();
                }
                cachedFrame.reset();
                if (paint) paint->CancelStroke();
                ClearGizmoDrag();
                ApplySceneDimension();
                RebuildScene();
                RequestFrame();
            });
        if (switched)
        {
            if (observedScene) RebuildScene();
            else if (!contentRoot.empty()) (void)host.LoadScene({}, contentRoot);
            RequestFrame();
        }
        ApplySceneDimension();
        if (switched) NotifyViewChanged();
    }

    /// A 2D scene is seen from the front without perspective, and the view
    /// never turns: every drag pans, the wheel zooms. A 3D scene gets the
    /// orbiting perspective view back.
    void ApplySceneDimension()
    {
        const bool flat = observedScene && observedScene->Dimension() == SceneDimension::TwoD;
        auto config = controller.GetConfig();
        const bool changed = config.planar != flat;
        config.planar = flat;
        controller.SetConfig(config);
        if (flat)
        {
            StopFlight();
            if (placement.mode == MoveSnapMode::Surface || placement.mode == MoveSnapMode::AlignSurface)
                placement.mode = MoveSnapMode::Increment;
            // Snapping keeps the pivot and distance, so a saved camera
            // place in a 2D scene comes back facing the plane.
            if (changed) camera.orthoHalfHeight = std::max(1.0f, camera.orbitRadius * 0.6f);
            camera.SnapToAxis(AxisSnap::Front);
            mode = ViewportMode::Front;
        }
        else if (changed)
        {
            camera.mode = ProjectionMode::Perspective;
            camera.yawRadians = -0.5;
            camera.pitchRadians = -0.45;
            mode = ViewportMode::Perspective;
        }
        if (changed) SetGameCamera(false);
        if (changed) StopPainting();
        if (changed) StopTiles(false);
        if (changed) RequestFrame();
        if (changed) NotifyViewChanged();
    }

    void RebuildScene()
    {
        if (paint && paint->Surface()) paint->CancelStroke();
        snapGeometryReady = false;
        if (!observedScene || contentRoot.empty() || !CanRenderViewport()) return;
        auto built = snapshotBuilder.Build(*observedScene);
        if (built.Succeeded())
            snapGeometryReady = host.LoadScene(std::move(built.snapshot), contentRoot);
        if (!snapGeometryReady || !host.HasGameCamera()) SetGameCamera(false);
        RequestFrame();
    }

    void StartContentBuild()
    {
        if (shuttingDown || !workspace || !contentWatcher) return;
        contentDeferred = !CanRenderViewport();
        if (contentDeferred) return;
        auto request = CaptureViewportContentInputs(
            *workspace, "viewport-" + std::to_string(++nextContentOperation));
        if (!request)
        {
            FinishImportPreview(false);
            return;
        }
        if (!importedEntity.empty()) importBuild = request->operationId;
        if (auto start = contentBuilds.Request(std::move(*request))) LaunchContentBuild(*start);
    }

    void LaunchContentBuild(ViewportContentBuildRequest request)
    {
        if (shuttingDown || !contentWatcher) return;
        contentCancellation = std::make_shared<std::atomic_bool>(false);
        const auto cancellation = contentCancellation;
        contentWatcher->setFuture(QtConcurrent::run(
            [request = std::move(request), previous = snapGeometryReady ? publishedInputs : std::nullopt,
             root = contentRoot, cancellation]
            { return PrepareViewportContent(request, previous, root, cancellation); }));
    }

    void StopContentBuild()
    {
        // Shutdown is bounded and lifetime-safe: the watcher gets up to 4500 ms
        // to observe cancellation. If it is still running, every callback into
        // this panel is disconnected and the watcher owns its deferred deletion.
        constexpr qint64 kShutdownDeadlineMilliseconds = 4500;
        if (shuttingDown) return;
        shuttingDown = true;
        contentBuildTimer.stop();
        contentBuilds.Cancel();
        if (contentCancellation) contentCancellation->store(true, std::memory_order_release);
        if (!contentWatcher || !contentWatcher->isRunning()) return;

        QDeadlineTimer deadline(kShutdownDeadlineMilliseconds);
        while (contentWatcher->isRunning() && !deadline.hasExpired())
        {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        if (!contentWatcher->isRunning()) return;

        QObject::disconnect(contentWatcher, nullptr, this, nullptr);
        contentWatcher->setParent(nullptr);
        QObject::connect(contentWatcher, &QFutureWatcher<ViewportContentBuildResult>::finished,
            contentWatcher, &QObject::deleteLater);
        contentWatcher = nullptr;
    }

    std::optional<SelectionFrame> GizmoFrame()
    {
        if (transformDrag)
        {
            auto frame = transformDrag->Frame();
            frame.pivot = transformDrag->Pivot();
            return frame;
        }
        if (!observedScene || !selection || selection->IsEmpty()) return {};
        // The Select tool shows no gizmo, unless the pivot is being edited.
        if (selectOnly && !previousTool) return {};
        if (!cachedFrame)
            cachedFrame = TransformFrame(*observedScene,
                ResolveSceneLayoutSelection(*observedScene, selection->GetAll()), localAxes, selectionPivot);
        return cachedFrame;
    }

    const SceneEntityReadModel* PrimaryEntityWithTransform() const
    {
        if (!observedScene || !selection || selection->IsEmpty()) return nullptr;
        const auto primary = selection->GetPrimary();
        for (const auto& entity : observedScene->Entities())
            if (SceneSelectionId(observedScene->SceneId(), entity.entityId) == primary)
                return entity.transform ? &entity : nullptr;
        return nullptr;
    }

    ViewportRay RayAt(const QPointF& position) const
    {
        return ScreenToWorldRay(camera, static_cast<float>(position.x() * devicePixelRatioF()),
            static_cast<float>(position.y() * devicePixelRatioF()),
            static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()));
    }

    void UpdateGizmoOverlay()
    {
        if (boxState == BoxState::Dragging)
        {
            host.SetOverlayLines(BoxAt(lastPosition).Overlay(static_cast<float>(devicePixelRatioF())));
            return;
        }
        if (paint)
        {
            host.SetOverlayLines(paint->Overlay(camera, static_cast<float>(PhysicalWidth()),
                static_cast<float>(PhysicalHeight()), static_cast<float>(devicePixelRatioF())));
            return;
        }
        if (tiles)
        {
            host.SetOverlayLines(tiles->Overlay(camera, static_cast<float>(PhysicalWidth()),
                static_cast<float>(PhysicalHeight()), static_cast<float>(devicePixelRatioF())));
            return;
        }
        if (placing || modelPoint)
        {
            auto lines = MarkLines();
            const auto marker = PlacingLines();
            lines.insert(lines.end(), marker.begin(), marker.end());
            host.SetOverlayLines(std::move(lines));
            return;
        }
        const auto frame = GizmoFrame();
        if (!frame) { host.SetOverlayLines(MarkLines()); return; }
        const auto height = static_cast<float>(PhysicalHeight());
        auto lines = gizmo.Draw(camera, frame->pivot,
            TransformGizmo::ConfigFor(camera, frame->pivot, height),
            static_cast<float>(PhysicalWidth()), height,
            transformDrag ? gizmo.ActiveHandle() : hoveredHandle, frame->axes);
        if (previousTool || meshPreview || selectionPivot.mode == SelectionPivotMode::Custom)
        {
            // Mark the pivot independently of the active tool and scene geometry.
            const auto at = WorldToScreen(camera, frame->pivot, static_cast<float>(PhysicalWidth()), height);
            if (at)
            {
                const auto x = (*at)[0], y = (*at)[1];
                const float r = static_cast<float>(devicePixelRatioF()) * 6.f;
                const auto color = meshPreview ? 0xff70eb62u : (previousTool ? 0xff42c4ffu : 0xfff0f0f0u);
                for (const float side : {-r, r})
                {
                    lines.push_back({{x, y - r}, {x + side, y}, color, 2.f});
                    lines.push_back({{x, y + r}, {x + side, y}, color, 2.f});
                }
            }
        }
        if (transformDrag && gizmo.GetMode() == GizmoMode::Translate)
        {
            // A narrow dark outline keeps the handles legible over bright geometry.
            const auto count = lines.size();
            lines.reserve(2 * count);
            for (std::size_t i = 0; i < count; ++i)
            {
                lines.push_back(lines[i]);
                lines[i].colorRgba8 = 0xd4191513u;
                lines[i].thickness += 2.5f;
            }
        }
        // The range ring and the corners of a pointed object lie under the handles.
        auto all = MarkLines();
        all.insert(all.end(), lines.begin(), lines.end());
        host.SetOverlayLines(std::move(all));
    }

    /// What is drawn around objects besides the handles.
    std::vector<TransformGizmoLine> MarkLines() const
    {
        auto lines = RangeLines();
        if (pointedEntity.empty() || !observedScene) return lines;
        for (const auto& entity : host.LayoutEntities())
            if (entity.sceneEntityId == pointedEntity)
            {
                // Half the diagonal of a one meter shape at this object's size.
                const auto& at = entity.worldTransform;
                const float size = at.xAxis.Dot(at.xAxis) + at.yAxis.Dot(at.yAxis) + at.zAxis.Dot(at.zAxis);
                const auto corners = ObjectPointerOverlay(camera, at.position, 0.5f * std::sqrt(size),
                    static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()),
                    static_cast<float>(devicePixelRatioF()));
                lines.insert(lines.end(), corners.begin(), corners.end());
                break;
            }
        return lines;
    }

    /// The ring of the distance setting the Inspector shows in the scene,
    /// around the object's own position.
    std::vector<TransformGizmoLine> RangeLines() const
    {
        if (rangeEntity.empty() || !(rangeMeters > 0.0f) || !observedScene) return {};
        for (const auto& entity : host.LayoutEntities())
            if (entity.sceneEntityId == rangeEntity)
                return RangeRingOverlay(camera, entity.worldTransform.position, rangeMeters,
                    observedScene->Dimension() == SceneDimension::TwoD,
                    static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()),
                    static_cast<float>(devicePixelRatioF()));
        return {};
    }


    void UpdateGizmoHover(const QPointF& position)
    {
        const auto frame = GizmoFrame();
        GizmoHandle hovered = GizmoHandle::None;
        if (frame)
            hovered = gizmo.HitTest(frame->ToLocal(RayAt(position)), {},
                TransformGizmo::ConfigFor(camera, frame->pivot, static_cast<float>(PhysicalHeight())));
        if (hovered != hoveredHandle) { hoveredHandle = hovered; RequestFrame(); }
    }

    void BeginGizmoDrag(const QPointF& position)
    {
        if (!journal || !selection || !observedScene || selection->IsEmpty()) return;
        const auto frame = GizmoFrame();
        if (!frame || !gizmo.BeginDrag(frame->ToLocal(RayAt(position)), {}, {},
                TransformGizmo::ConfigFor(camera, frame->pivot, static_cast<float>(PhysicalHeight()))))
            return;
        // Only allocate drag state after the user grabs a handle.
        auto captured = SceneTransformSelection::Capture(*observedScene, selection->GetAll(), localAxes, selectionPivot);
        if (!captured) { gizmo.EndDrag(); return; }
        transformDrag = std::move(captured);
        RequestFrame();
    }

    void UpdateGizmoDrag(const QPointF& position, bool snapping)
    {
        auto snap = placement.snap;
        // Ctrl snaps one drag; Snap in the scene bar snaps every drag.
        snap.enabled = snapping || snapAlways;
        snap.featureRadiusPixels *= static_cast<float>(devicePixelRatioF());
        const auto delta = transformDrag->DragDelta(gizmo, RayAt(position), camera,
            static_cast<float>(PhysicalWidth()), static_cast<float>(PhysicalHeight()),
            snap, placement.mode, [this](const ViewportRay& ray) -> std::optional<SelectionMeshHit>
            {
                if (!snapGeometryReady) return {};
                return host.PickSnapTarget(ray, camera, *transformDrag);
            }, &meshPreview);
        pendingGizmoDelta.reset();
        if (!delta || position == pressPosition)
        {
            meshPreview = false;
            transformDrag->ResetPreview();
        }
        else if (previousTool) transformDrag->PreviewPivot(*delta);
        else
        {
            // Track snapping per event, but expand only the latest delta over the selection.
            pendingGizmoDelta = *delta;
        }
    }

    void FlushGizmoPreview()
    {
        if (!transformDrag || !pendingGizmoDelta) return;
        const bool valid = transformDrag->Preview(*pendingGizmoDelta);
        pendingGizmoDelta.reset();
        if (!valid)
        {
            meshPreview = false;
            QToolTip::showText(mapToGlobal(lastPosition.toPoint()),
                tr("Cannot apply this transform to the whole selection. Try local axes or uniform scale."), this);
        }
    }

    void ClearGizmoDrag()
    {
        pendingGizmoDelta.reset();
        if (!transformDrag) return;
        meshPreview = false;
        host.ClearTransformPreview();
        transformDrag.reset();
        gizmo.EndDrag();
        hoveredHandle = GizmoHandle::None;
        input.buttons = MouseButton::None;
    }

    void EndGizmoDrag(bool keep)
    {
        if (keep) FlushGizmoPreview();
        if (!transformDrag) return;
        // Release capture before document notifications can synchronously rebind the panel.
        auto drag = std::move(*transformDrag);
        ClearGizmoDrag();
        auto* scene = observedScene;
        const auto& ids = drag.Selection();
        if (previousTool)
        {
            if (keep && scene && selection && selection->GetAll() == ids &&
                drag.Pivot() != drag.Frame().pivot)
                PlacePivot(drag.Pivot(), mapToGlobal(lastPosition.toPoint()));
            RequestFrame();
            return;
        }
        if (keep && scene && journal && selection && !drag.Edits().empty() &&
            (selection->GetAll() == ids || (ids.size() == 1 && selection->IsEmpty())))
        {
            // The hierarchy can temporarily clear and restore selection while publishing.
            const auto savedPivot = selectionPivot;
            auto* selectionOwner = selection;
            if (SceneDocumentTransaction(*scene, *journal).SetTransforms(drag.Edits()) &&
                observedScene == scene && selection == selectionOwner)
            {
                if (selection->IsEmpty()) selection->SetSelection(ids);
                if (observedScene == scene && selection == selectionOwner && selection->GetAll() == ids)
                {
                    selectionPivot = savedPivot;
                    PivotChanged();
                }
            }
        }
        RequestFrame();
    }

    void StopPainting()
    {
        if (!paint) return;
        paint.reset();
        unsetCursor();
        input.buttons = MouseButton::None;
        RequestFrame();
    }

    void StartPainting()
    {
        if (!observedScene || !selection || !journal || shuttingDown || transformDrag || paint) return;
        StopTiles();
        if (previousTool)
        {
            QToolTip::showText(mapToGlobal(rect().center()), tr("Press Insert to finish editing the pivot first."), this);
            return;
        }
        StopFlight();
        auto* scene = observedScene;
        auto* history = journal;
        auto* owner = selection;
        const auto ids = selection->GetAll();
        const auto revision = layoutRevision;
        std::vector<const SceneEntityReadModel*> roots;
        if (ids.size() == 1)
        {
            if (const auto* entity = PrimaryEntityWithTransform()) roots.push_back(entity);
        }
        else roots = ResolveSceneLayoutSelection(*observedScene, ids).roots;
        auto tool = std::make_unique<ObjectPaintTool>();
        if (!tool->Configure(this, *observedScene, roots))
        {
            if (!tool->Message().isEmpty()) QToolTip::showText(mapToGlobal(rect().center()), tool->Message(), this);
            return;
        }
        if (shuttingDown || revision != layoutRevision || observedScene != scene || journal != history ||
            selection != owner || ids != selection->GetAll() || transformDrag || previousTool || paint) return;
        pendingPick.reset();
        layoutClick = false;
        hoveredHandle = GizmoHandle::None;
        paint = std::move(tool);
        setCursor(Qt::CrossCursor);
        setFocus();
        RequestFrame();
    }

    void PaintAt(const QPointF& position)
    {
        paint->Move(position, [this](float x, float y) -> std::optional<GizmoSurface>
        {
            if (x < 0 || y < 0 || x >= width() || y >= height()) return {};
            const auto ray = RayAt({x, y});
            if (!paint->Surface()) return paint->OnPlane(ray);
            const auto ratio = static_cast<float>(devicePixelRatioF());
            const auto hit = host.PickSurface(x * ratio, y * ratio, camera);
            if (!hit) return {};
            const auto* entity = paint->Mesh(hit->entityId);
            if (!entity) return {};
            const auto mesh = host.LayoutMesh(*entity, 1);
            if (!mesh) return {};
            return mesh->SurfaceAt(ray, {hit->triangleIndex, hit->distance, hit->weights});
        });
        RequestFrame();
    }

    void PivotChanged()
    {
        cachedFrame.reset();
        hoveredHandle = GizmoHandle::None;
        RequestFrame();
    }

    void FinishPivotEdit()
    {
        if (!previousTool) return;
        gizmo.SetMode(*previousTool);
        previousTool.reset();
        PivotChanged();
    }

    void ResetPivot()
    {
        FinishPivotEdit();
        selectionPivot = {};
        PivotChanged();
    }

    void TogglePivotEdit()
    {
        if (previousTool) { FinishPivotEdit(); return; }
        if (!journal || !GizmoFrame()) return;
        previousTool = gizmo.GetMode();
        gizmo.SetMode(GizmoMode::Translate);
        PivotChanged();
        QToolTip::showText(mapToGlobal(rect().center()),
            tr("Drag the arrows to move the pivot. Ctrl snaps. Insert finishes."), this);
    }

    void PlacePivot(SagaEngine::Math::Vec3 point, const QPoint& at)
    {
        const auto layout = ResolveSceneLayoutSelection(*observedScene, selection->GetAll());
        if (!selectionPivot.SetWorldPoint(*observedScene, layout, point))
        {
            QToolTip::showText(at, tr("The active object's transform cannot anchor this pivot."), this);
            return;
        }
        PivotChanged();
    }

    void PopulatePivotMenu(QMenu* menu, const QPoint& at)
    {
        menu->setObjectName(QStringLiteral("saga.selection.pivot"));
        const auto ids = std::make_shared<const std::vector<SelectableId>>(selection->GetAll());
        const auto add = [&](const QString& title, auto apply)
        {
            auto* action = menu->addAction(title);
            QObject::connect(action, &QAction::triggered, this,
                [this, apply, ids, at, revision = layoutRevision]
                {
                    if (shuttingDown || transformDrag || !selection || !observedScene ||
                        revision != layoutRevision || *ids != selection->GetAll())
                    {
                        QToolTip::showText(at, tr("The scene or selection changed. Open the menu again."), this);
                        return;
                    }
                    apply();
                });
            return action;
        };
        const auto modeAction = [&](SelectionPivotMode choice, const QString& title)
        {
            auto* action = add(title, [this, choice]
            {
                FinishPivotEdit();
                selectionPivot.mode = choice;
                PivotChanged();
            });
            action->setCheckable(true);
            action->setChecked(selectionPivot.mode == choice);
            return action;
        };
        menu->addSection(tr("Transform pivot"));
        modeAction(SelectionPivotMode::Center, tr("Selection center"));
        modeAction(SelectionPivotMode::Active, tr("Active object"));
        modeAction(SelectionPivotMode::Individual, tr("Individual origins"));
        modeAction(SelectionPivotMode::Custom, tr("Custom pivot"))->setEnabled(selectionPivot.localPoint.has_value());
        menu->addSeparator();
        add(previousTool ? tr("Finish editing pivot\tInsert") : tr("Edit pivot with arrows\tInsert"),
            [this] { TogglePivotEdit(); })->setEnabled(journal != nullptr);
        add(tr("Set pivot on surface here"), [this, at]
        {
            const auto pos = mapFromGlobal(at);
            const auto ratio = devicePixelRatioF();
            if (rect().contains(pos) && host.Status().backendReady &&
                host.LoadedSceneId() == observedScene->SceneId())
            {
                if (const auto hit = host.PickSurface(static_cast<float>(pos.x() * ratio),
                                                     static_cast<float>(pos.y() * ratio), camera))
                {
                    FinishPivotEdit();
                    PlacePivot(hit->position, at);
                    return;
                }
            }
            QToolTip::showText(at, tr("Point at a visible mesh and open the pivot menu again."), this);
        });
        add(tr("Reset pivot\tShift+P"), [this] { ResetPivot(); });
    }

    void AddPlacementActions(QMenu* menu, const QPoint& at)
    {
        if (!observedScene || !selection) return;
        const auto ids = std::make_shared<const std::vector<SelectableId>>(selection->GetAll());
        auto* action = menu->addAction(tr("Paint Objects...\tB"));
        action->setObjectName("saga.viewport.paint");
        action->setEnabled(journal && !previousTool && !transformDrag && !paint);
        QObject::connect(action, &QAction::triggered, this, [this, ids, revision = layoutRevision]
        {
            if (selection && revision == layoutRevision && *ids == selection->GetAll()) StartPainting();
        });
        PopulatePlacementMenu(menu, this, observedScene->Dimension() == SceneDimension::TwoD,
            journal && !previousTool, placement,
            [this, ids, revision = layoutRevision]
            {
                return !shuttingDown && !transformDrag && selection && observedScene &&
                       revision == layoutRevision && *ids == selection->GetAll();
            },
            [this, at](PlacementCommand command)
            {
                ApplyLayout(GizmoLayoutAxis::Y, command, at);
            });
    }

    void ShowPivotMenu(const QPoint& at)
    {
        if (!GizmoFrame()) return;
        auto* menu = new QMenu(this);
        QObject::connect(menu, &QMenu::aboutToHide, menu, &QObject::deleteLater);
        PopulatePivotMenu(menu, at);
        AddPlacementActions(menu, at);
        menu->popup(at);
    }

    void ShowLayoutMenu(const QPoint& at)
    {
        if (!observedScene || !selection || !journal || transformDrag || shuttingDown) return;
        const auto layout = ResolveSceneLayoutSelection(*observedScene, selection->GetAll());
        if (layout.roots.size() < 2)
        {
            ShowPivotMenu(at);
            return;
        }
        const auto name = QString::fromStdString(layout.roots.front()->name).left(60)
            .replace(QStringLiteral("&"), QStringLiteral("&&"));
        const auto ids = std::make_shared<const std::vector<SelectableId>>(selection->GetAll());
        auto* menu = CreateSelectionLayoutMenu(this, name, observedScene->Dimension(), layout.roots.size(),
            [this, at, ids, revision = layoutRevision](
                GizmoLayoutAxis axis, LayoutOperation operation)
            {
                if (shuttingDown || !observedScene || !journal || transformDrag || !selection ||
                    revision != layoutRevision || *ids != selection->GetAll())
                {
                    QToolTip::showText(at, tr("The scene or selection changed. Open the menu again."), this);
                    return;
                }
                ApplyLayout(axis, operation, at);
            });
        menu->addSeparator();
        PopulatePivotMenu(menu->addMenu(tr("Pivot")), at);
        AddPlacementActions(menu, at);
        menu->popup(at);
    }

    void ApplyLayout(GizmoLayoutAxis axis, LayoutOperation operation, const QPoint& at)
    {
        const auto* command = std::get_if<PlacementCommand>(&operation);
        const bool check = command && *command == PlacementCommand::CheckContact;
        if (!observedScene || !selection || (!check && !journal) || transformDrag) return;
        auto& scene = *observedScene;
        if (command && (scene.Dimension() == SceneDimension::TwoD || (!check && previousTool))) return;
        const auto layout = ResolveSceneLayoutSelection(scene, selection->GetAll());
        if (layout.roots.empty() || (!command && layout.roots.size() < 2)) return;
        if (!snapGeometryReady || contentRoot.empty() || !host.Status().backendReady ||
            host.LoadedSceneId() != scene.SceneId())
        {
            QToolTip::showText(at, tr("Wait for the current scene to finish loading."), this);
            return;
        }

        std::vector<std::vector<GizmoVertexSource>> meshes(layout.roots.size());
        std::vector<GizmoVertexSource> others;
        std::uint32_t token = 0;
        // RebuildScene binds this immutable snapshot on each scene revision.
        for (const auto& source : host.LayoutEntities())
        {
            const auto owner = layout.rootByEntity.find(source.sceneEntityId);
            if (!command && owner == layout.rootByEntity.end()) continue;
            const auto mesh = host.LayoutMesh(source, ++token);
            if (!mesh)
            {
                QToolTip::showText(at, tr("Mesh data is unavailable. Nothing moved."), this);
                return;
            }
            if (owner == layout.rootByEntity.end()) others.push_back(*mesh);
            else meshes[owner->second].push_back(*mesh);
        }

        std::vector<GizmoSelectionRoot> roots;
        roots.reserve(layout.roots.size());
        for (std::size_t i = 0; i < layout.roots.size(); ++i)
        {
            const auto& entity = *layout.roots[i];
            if (meshes[i].empty())
            {
                QToolTip::showText(at, tr("Each object or group needs a visible mesh."), this);
                return;
            }
            const auto parent = entity.parentEntityId ?
                SceneEntityWorldTransform(scene, *entity.parentEntityId) : SagaEngine::Math::AffineTransform{};
            roots.push_back({SceneSelectionId(scene.SceneId(), entity.entityId),
                             *entity.transform, parent, meshes[i]});
        }

        if (check)
        {
            const auto hit = SelectionTouchesMeshes(roots, others);
            QToolTip::showText(at, !hit ? tr("Could not determine mesh surface contact.") :
                *hit ? tr("A selected surface touches or crosses another mesh.") :
                       tr("No surface contact with unselected meshes."), this);
            return;
        }
        SceneDocumentTransaction transaction(scene, *journal);
        if (command)
        {
            if (transaction.DropToGround(roots, others, placement.dropLimit)) RequestFrame();
            else QToolTip::showText(at,
                tr("Nothing moved. Check for existing contact, intersections or missing ground within %1 units.")
                    .arg(placement.dropLimit), this);
            return;
        }
        const auto* alignment = std::get_if<GizmoAlignment>(&operation);
        const bool changed = alignment ?
            transaction.AlignSelection(roots, axis, *alignment, roots.front().id) :
            transaction.DistributeSelection(roots, axis, std::get<GizmoDistribution>(operation));
        if (changed) RequestFrame();
        else if (operation == LayoutOperation{GizmoDistribution::EqualGaps})
            QToolTip::showText(at, tr("No change. Check the available space between the outer objects."), this);
        else
            QToolTip::showText(at, tr("No change. Check the selection and its current layout."), this);
    }

    void FrameView(bool entireScene)
    {
        if (!observedScene) return;
        SceneLayoutSelection layout;
        if (!entireScene)
        {
            if (!selection || selection->IsEmpty()) return;
            layout = ResolveSceneLayoutSelection(*observedScene, selection->GetAll());
            if (layout.roots.empty()) return;
        }

        using SagaEngine::Math::Aabb3;
        std::optional<Aabb3> bounds;
        const auto include = [&](const Aabb3& box)
        {
            if (!box.min.IsFinite() || !box.max.IsFinite()) return;
            if (!bounds) { bounds = box; return; }
            bounds->min = SagaEngine::Math::Min(bounds->min, box.min);
            bounds->max = SagaEngine::Math::Max(bounds->max, box.max);
        };
        std::vector<bool> hasMesh(layout.roots.size(), false);
        if (host.LoadedSceneId() == observedScene->SceneId())
        {
            host.VisitMeshBounds([&](const std::string& id, const Aabb3& box)
            {
                if (!entireScene)
                {
                    const auto owner = layout.rootByEntity.find(id);
                    if (owner == layout.rootByEntity.end()) return;
                    hasMesh[owner->second] = true;
                }
                include(box);
            });
        }

        // If a subtree has no loaded mesh, its transform handles still matter.
        // Ignore distant helper objects when framing a scene with visible content.
        if ((!entireScene && std::find(hasMesh.begin(), hasMesh.end(), false) != hasMesh.end()) ||
            (entireScene && !bounds))
        {
            for (const auto& entity : observedScene->Entities())
            {
                if (!entity.transform) continue;
                if (!entireScene)
                {
                    const auto owner = layout.rootByEntity.find(entity.entityId);
                    if (owner == layout.rootByEntity.end() || hasMesh[owner->second]) continue;
                }
                const auto point = SceneEntityWorldTransform(*observedScene, entity.entityId).position;
                include({point, point});
            }
        }
        if (!bounds) return;
        const auto centre = bounds->min * 0.5f + bounds->max * 0.5f;
        const float radius = std::sqrt((bounds->max - centre).LengthSq());
        controller.FrameBounds(centre, radius > 0.f ? radius : 1.5f,
            static_cast<float>(PhysicalWidth()) / static_cast<float>(PhysicalHeight()));
        hoveredHandle = GizmoHandle::None;
        RequestFrame();
    }

    void DetachWorkspace()
    {
        if (importStrip) importStrip->Reset();
        ClearImportPreview();
        modelPoint.reset();
        StopPainting();
        CancelBox();
        StopFlight();
        pendingPick.reset();
        EndGizmoDrag(false);
        gameCamera = false;
        SaveViewState();
        viewStateRoot.clear();
        if (observedScene && sceneSubscription != SceneDocument::InvalidChangeSubscription)
            observedScene->UnsubscribeChanges(sceneSubscription);
        observedScene = nullptr; sceneSubscription = SceneDocument::InvalidChangeSubscription;
        if (workspace && workspaceSubscription != EditorDocumentWorkspace::InvalidChangeSubscription)
            workspace->UnsubscribeChanges(workspaceSubscription);
        workspace = nullptr; workspaceSubscription = EditorDocumentWorkspace::InvalidChangeSubscription;
        contentBuildTimer.stop();
        contentDeferred = false;
        publishedInputs.reset();
        snapshotBuilder = {};
        snapGeometryReady = false;
    }
    void DetachSelection()
    {
        StopPainting();
        if (selection && selectionSubscription != kInvalidSelectionSubscription)
            selection->Unsubscribe(selectionSubscription);
        selection = nullptr; selectionSubscription = kInvalidSelectionSubscription;
        pendingPick.reset();
        host.SetHighlightedSelection({});
    }

    QtRenderHost host;
    ViewportCamera camera;
    CameraController controller;
    ViewportInputState input;
    QTimer flightTimer;
    QElapsedTimer flightClock;
    QElapsedTimer flightInfo;
    FlyDirection flightMask = FlyDirection::None;
    bool snapGeometryReady = false;
    bool gameCamera = false;
    std::unique_ptr<ObjectPaintTool> paint;
    bool meshPreview = false;
    ViewportPlacementSettings placement;
    bool localAxes = false;
    SelectionPivot selectionPivot;
    std::optional<GizmoMode> previousTool;
    std::optional<SelectionFrame> cachedFrame;
    QTimer resizeTimer;
    QTimer contentBuildTimer;
    QFutureWatcher<ViewportContentBuildResult>* contentWatcher;
    ViewportContentBuildCoordinator contentBuilds;
    std::shared_ptr<std::atomic_bool> contentCancellation;
    QLabel* diagnosticLabel;
    std::filesystem::path contentRoot;
    std::filesystem::path viewStateRoot;
    std::string contentDiagnostic;
    QPointF lastPosition, pressPosition;
    EditorRenderSceneSnapshotBuilder snapshotBuilder;
    std::uint64_t boundSceneGeneration = 0;
    std::optional<ViewportContentBuildRequest> publishedInputs;
    bool contentDeferred = false;
    bool resizeDeferred = false;
    bool framePending = false;
    bool layoutClick = false;
    std::uint64_t layoutRevision = 0;
    bool shuttingDown = false;
    std::uint64_t nextContentOperation = 0;
    EditorDocumentWorkspace::ChangeSubscription workspaceSubscription =
        EditorDocumentWorkspace::InvalidChangeSubscription;
    SceneDocument* observedScene = nullptr;
    SceneDocument::ChangeSubscription sceneSubscription = SceneDocument::InvalidChangeSubscription;
    SelectionSubscription selectionSubscription = kInvalidSelectionSubscription;
    static constexpr double kClickDistance = 4.0; // Logical pixels, independent of display scale.
    std::optional<SelectionManager::PickMode> pendingPick;
    enum class BoxState { Idle, Armed, Dragging, Cancelled };
    BoxState boxState = BoxState::Idle;
    ViewportBoxSelection::Operation boxOperation = ViewportBoxSelection::Operation::Replace;
    GizmoHandle hoveredHandle = GizmoHandle::None;
    std::optional<SceneTransformReadModel> pendingGizmoDelta;
    std::optional<SceneTransformSelection> transformDrag;
};

namespace
{
/// Keep the renderer, picking, drops and gizmos in one coordinate system.
/// Only the surrounding margin belongs to this widget.
class CameraMatte final : public QWidget
{
public:
    CameraMatte(ViewportSurface* view, QWidget* parent)
        : QWidget(parent), viewport(view)
    {
        setObjectName(QStringLiteral("SagaCameraMatte"));
        setBackgroundRole(QPalette::Shadow);
        setAutoFillBackground(true);
        viewport->setParent(this);
        setFocusProxy(viewport);
        viewport->show();
        LayoutSurface();
    }

    void SyncAspect()
    {
        if (aspect != viewport->Composition().aspect) LayoutSurface();
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        LayoutSurface();
    }

private:
    void LayoutSurface()
    {
        const auto composition = viewport->Composition();
        aspect = composition.aspect;
        const auto bounds = composition.Fit(width(), height());
        viewport->setGeometry(bounds.x, bounds.y, bounds.width, bounds.height);
    }

    ViewportSurface* viewport;
    CameraAspect aspect = CameraAspect::Fit;
};
}

struct WorldViewportPanel::Impl
{
    ViewportSurface* surface = new ViewportSurface();
    /// The docked panel: the scene bar over the scene. Built on first use, so
    /// a viewport used on its own (as in tests) stays the bare surface.
    QWidget* frame = nullptr;
    SceneToolbar* toolbar = nullptr;
    QToolButton* cameraButton = nullptr;
    CameraMatte* matte = nullptr;
    PlayProblemStrip* playProblem = nullptr;
    QFrame* behaviorLine = nullptr;
    QLabel* behaviorText = nullptr;
    QToolButton* behaviorOpen = nullptr;
    std::function<void()> openBehavior;

    SceneToolbarState State() const
    {
        SceneToolbarState state;
        const SceneDocument* scene = surface->Scene();
        state.hasScene = scene != nullptr;
        state.importingModel = surface->importingModel;
        state.twoDimensional = scene && scene->Dimension() == SceneDimension::TwoD;
        state.foldlight = surface->FoldlightEnabled();
        state.snap = surface->snapAlways;
        state.snapStep = surface->SnapStep();
        state.view = surface->mode;
        state.brushTile = surface->brushTile;
        state.brushTileName = surface->brushTileName;
        if (surface->tiles)
            state.tool = surface->tiles->Erasing() ? SceneToolbarState::Tool::Erase : SceneToolbarState::Tool::Paint;
        else if (surface->selectOnly)
            state.tool = SceneToolbarState::Tool::Select;
        else
            switch (surface->gizmo.GetMode())
            {
                case GizmoMode::Rotate: state.tool = SceneToolbarState::Tool::Rotate; break;
                case GizmoMode::Scale: state.tool = SceneToolbarState::Tool::Scale; break;
                default: state.tool = SceneToolbarState::Tool::Move; break;
            }
        return state;
    }

    void Sync()
    {
        if (!toolbar) return;
        if (matte) matte->SyncAspect();
        // Add the switch once to the existing row. Leave the frame and any
        // additional scene actions installed by the host in their original order.
        if (!cameraButton && toolbar->layout())
        {
            cameraButton = new QToolButton(toolbar);
            cameraButton->setObjectName(QStringLiteral("SagaSceneCamera"));
            cameraButton->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            cameraButton->setCheckable(true);
            cameraButton->setFocusPolicy(Qt::NoFocus);
            cameraButton->setCursor(Qt::PointingHandCursor);
            SetButtonKind(cameraButton, "sceneTool");
            auto* cameraMenu = new QMenu(cameraButton);
            cameraMenu->setObjectName(QStringLiteral("SagaCameraMenu"));
            auto* compositionMenu = new QMenu(cameraMenu);
            compositionMenu->setObjectName(QStringLiteral("SagaCameraComposition"));
            cameraButton->setMenu(cameraMenu);
            cameraButton->setPopupMode(QToolButton::MenuButtonPopup);
            QObject::connect(cameraMenu, &QMenu::aboutToShow, surface,
                [view = surface, cameraMenu, compositionMenu]
                { view->FillCameraMenu(cameraMenu, compositionMenu); });
            BindThemedIcon(cameraButton, [button = cameraButton](const QIcon& icon)
            { button->setIcon(icon); }, EditorIcon::Camera, EditorIconSurface::Theme, EditorIconColor::Mono);
            QObject::connect(cameraButton, &QToolButton::clicked, cameraButton, [this](bool on)
            {
                surface->SetGameCamera(on);
                cameraButton->setChecked(surface->ShowingGameCamera());
                surface->setFocus(Qt::OtherFocusReason);
            });
            toolbar->layout()->addWidget(cameraButton);
        }
        const bool preview = surface->ShowingGameCamera();
        auto state = State();
        if (preview) state.hasScene = false;
        toolbar->Show(state);
        if (!cameraButton) return;
        cameraButton->setEnabled(surface->Scene() != nullptr);
        cameraButton->setChecked(preview);
        cameraButton->setText(preview ? QStringLiteral("Back to edit") : QStringLiteral("Camera"));
        cameraButton->setToolTip(preview
            ? QStringLiteral("Return to the editor view (Esc). Use the arrow for composition guides.")
            : QStringLiteral("Preview the game camera. Use the arrow to frame the camera or change composition."));
    }

    void BuildFrame()
    {
        frame = new QWidget();
        frame->setObjectName(QStringLiteral("SagaSceneFrame"));
        auto* column = new QVBoxLayout(frame);
        column->setContentsMargins(0, 0, 0, 0);
        column->setSpacing(0);
        toolbar = new SceneToolbar(frame);
        toolbar->onImportModel = [this] { surface->ChooseModel(); };
        column->addWidget(toolbar);
        // Why the game did not start sits right under the bar, above the scene.
        playProblem = new PlayProblemStrip(frame);
        playProblem->onTryAgain = [this] { if (surface->runCommand) surface->runCommand("saga.command.world.play"); };
        column->addWidget(playProblem);
        matte = new CameraMatte(surface, frame);
        column->addWidget(matte, 1);
        // Keep the row outside the native render surface on every backend.
        column->addWidget(surface->importStrip);
        // The closed Code Box is one line under the scene: what the selected
        // object runs, and the button that opens it there.
        behaviorLine = new QFrame(frame);
        behaviorLine->setObjectName(QStringLiteral("SagaSceneBehaviorLine"));
        behaviorLine->setAttribute(Qt::WA_StyledBackground, true);
        SetStyleRole(behaviorLine, "sceneBehaviorLine");
        auto* lineRow = new QHBoxLayout(behaviorLine);
        lineRow->setContentsMargins(12, 4, 8, 4);
        lineRow->setSpacing(10);
        behaviorText = new QLabel(behaviorLine);
        behaviorText->setObjectName(QStringLiteral("SagaSceneBehaviorText"));
        SetStyleRole(behaviorText, "muted");
        lineRow->addWidget(behaviorText, 1);
        behaviorOpen = new QToolButton(behaviorLine);
        behaviorOpen->setObjectName(QStringLiteral("SagaSceneBehaviorOpen"));
        behaviorOpen->setAutoRaise(true);
        lineRow->addWidget(behaviorOpen);
        QObject::connect(behaviorOpen, &QToolButton::clicked, behaviorLine, [this]
        { if (openBehavior) openBehavior(); });
        behaviorLine->setVisible(false);
        column->addWidget(behaviorLine);
        frame->setFocusProxy(surface);

        toolbar->onTool = [this](SceneToolbarState::Tool tool)
        {
            switch (tool)
            {
                case SceneToolbarState::Tool::Select: surface->SetTool(std::nullopt); break;
                case SceneToolbarState::Tool::Move: surface->SetTool(GizmoMode::Translate); break;
                case SceneToolbarState::Tool::Rotate: surface->SetTool(GizmoMode::Rotate); break;
                case SceneToolbarState::Tool::Scale: surface->SetTool(GizmoMode::Scale); break;
                case SceneToolbarState::Tool::Paint: surface->SetTileTool(surface->brushTile); break;
                case SceneToolbarState::Tool::Erase: surface->SetTileTool({}); break;
            }
            Sync(); // A tool the scene does not take stays unchosen.
            surface->setFocus(Qt::OtherFocusReason);
        };
        toolbar->listTiles = [this]
        {
            std::vector<SceneToolbarTile> list;
            if (const SceneDocument* scene = surface->Scene())
                for (const auto& tile : TilemapBrushTiles(*scene, surface->TileTarget()))
                    list.push_back({tile.tileId, tile.name});
            return list;
        };
        toolbar->onTile = [this](const std::string& tileId, const std::string& name)
        {
            surface->SetTileTool(tileId, name);
            Sync();
            surface->setFocus(Qt::OtherFocusReason);
        };
        toolbar->onSnap = [this](bool on)
        {
            surface->snapAlways = on;
            Sync();
        };
        toolbar->fillSnapMenu = [this](QMenu* menu) { surface->FillSnapMenu(menu); };
        toolbar->onView = [this](ViewportMode view)
        {
            if (view != surface->mode) surface->SetMode(view);
            surface->setFocus(Qt::OtherFocusReason);
        };
        toolbar->listObjects = [this]
        {
            std::vector<SceneToolbarObject> list;
            const SceneDocument* scene = surface->Scene();
            if (!scene) return list;
            std::unordered_map<std::string, const SceneEntityReadModel*> byId;
            for (const auto& entity : scene->Entities()) byId.emplace(entity.entityId, &entity);
            const auto depthOf = [&byId](const SceneEntityReadModel& entity)
            {
                int depth = 0;
                auto parent = entity.parentEntityId;
                while (parent && depth < 16)
                {
                    const auto it = byId.find(*parent);
                    if (it == byId.end()) break;
                    ++depth;
                    parent = it->second->parentEntityId;
                }
                return depth;
            };
            // Parents come before their children, in the scene's own order.
            std::function<void(const std::optional<std::string>&)> add =
                [&](const std::optional<std::string>& parent)
            {
                for (const auto& entity : scene->Entities())
                    if (entity.parentEntityId == parent ||
                        (!parent && entity.parentEntityId && !byId.count(*entity.parentEntityId)))
                    {
                        list.push_back({entity.entityId, entity.name, depthOf(entity)});
                        add(entity.entityId);
                    }
            };
            add(std::nullopt);
            return list;
        };
        toolbar->onObject = [this](const std::string& id)
        {
            const SceneDocument* scene = surface->Scene();
            if (scene && surface->selection)
                surface->selection->SetSelection(SceneSelectionId(scene->SceneId(), id));
            surface->setFocus(Qt::OtherFocusReason);
        };
        surface->onViewChanged = [this] { Sync(); };
        // In the editor the scene opens with Select, as in the design: a
        // click chooses an object without a gizmo in the way.
        surface->SetTool(std::nullopt);
        Sync();
    }
};
WorldViewportPanel::WorldViewportPanel() : m_impl(std::make_unique<Impl>()) {}
WorldViewportPanel::~WorldViewportPanel() = default;
PanelId WorldViewportPanel::GetPanelId() const { return "saga.panel.viewport"; }
std::string WorldViewportPanel::GetTitle() const { return "World Viewport"; }
QWidget* WorldViewportPanel::Widget() const noexcept { return m_impl->surface; }
QWidget* WorldViewportPanel::DockWidget() const noexcept
{
    if (!m_impl->frame) m_impl->BuildFrame();
    return m_impl->frame;
}
void WorldViewportPanel::SetCommandRunner(std::function<void(const std::string&)> run)
{ m_impl->surface->runCommand = std::move(run); }
void WorldViewportPanel::ShowPlayProblem(const std::string& message, const std::filesystem::path& log)
{
    if (!m_impl->frame) m_impl->BuildFrame();
    m_impl->playProblem->Show(message, log);
}
void WorldViewportPanel::SetBehaviorLine(const std::string& text, const std::string& button,
                                         std::function<void()> open)
{
    if (!m_impl->frame) m_impl->BuildFrame();
    m_impl->openBehavior = std::move(open);
    m_impl->behaviorText->setText(QString::fromStdString(text));
    m_impl->behaviorOpen->setText(QString::fromStdString(button));
    m_impl->behaviorLine->setVisible(!text.empty());
}
bool WorldViewportPanel::BehaviorLineShown() const noexcept
{
    return m_impl->behaviorLine && m_impl->behaviorLine->isVisibleTo(m_impl->frame);
}
void WorldViewportPanel::HidePlayProblem()
{
    if (m_impl->playProblem && m_impl->playProblem->isVisibleTo(m_impl->frame)) m_impl->playProblem->hide();
}
void WorldViewportPanel::ShowRange(const std::string& sceneEntityId, std::optional<float> meters)
{
    m_impl->surface->ShowRange(sceneEntityId, meters);
}
void WorldViewportPanel::PointAt(const std::string& sceneEntityId) { m_impl->surface->PointAt(sceneEntityId); }
std::string WorldViewportPanel::PointedEntity() const { return m_impl->surface->pointedEntity; }
std::string WorldViewportPanel::RangeEntity() const { return m_impl->surface->rangeEntity; }
void WorldViewportPanel::BeginPlacing(std::function<bool(const std::array<float, 3>&, float)> place,
                                      std::function<void()> ended, float footprint,
                                      std::function<bool(const std::string&)> giveToObject)
{
    m_impl->surface->BeginPlacing(std::move(place), std::move(ended), footprint, std::move(giveToObject));
}
std::optional<std::array<float, 3>> WorldViewportPanel::CentrePoint()
{
    return m_impl->surface->CentrePoint();
}
void WorldViewportPanel::CancelPlacing() { m_impl->surface->EndPlacing(); }
void WorldViewportPanel::PaintTiles(const std::string& tileId, const std::string& tileName)
{
    m_impl->surface->SetTileTool(tileId, tileName);
    m_impl->Sync();
    m_impl->surface->setFocus(Qt::OtherFocusReason);
}
std::optional<std::string> WorldViewportPanel::TileBrush() const
{
    const auto& tiles = m_impl->surface->tiles;
    return tiles ? std::optional<std::string>(tiles->TileId()) : std::nullopt;
}
bool WorldViewportPanel::Placing() const noexcept { return m_impl->surface->placing.has_value(); }
float WorldViewportPanel::RangeMeters() const noexcept { return m_impl->surface->rangeMeters; }
bool WorldViewportPanel::PlayProblemShown() const noexcept
{
    return m_impl->playProblem && m_impl->playProblem->isVisibleTo(m_impl->frame);
}
void WorldViewportPanel::OnInit() {}
void WorldViewportPanel::OnShutdown() { m_impl->surface->Shutdown(); }
void WorldViewportPanel::SetViewportMode(ViewportMode mode)
{
    m_impl->surface->SetMode(mode);
}
ViewportMode WorldViewportPanel::GetViewportMode() const noexcept { return m_impl->surface->mode; }
ViewportCameraPose WorldViewportPanel::GetCameraPose() const noexcept
{ return m_impl->surface->Pose(); }
void WorldViewportPanel::SetDocumentWorkspace(EditorDocumentWorkspace* workspace) noexcept
{ m_impl->surface->BindWorkspace(workspace); }
void WorldViewportPanel::SetContentListener(std::function<void(const std::filesystem::path&)> listener)
{ m_impl->surface->contentListener = std::move(listener); }
void WorldViewportPanel::SetSelectionManager(SelectionManager* selection) noexcept
{ m_impl->surface->BindSelection(selection); }
void WorldViewportPanel::SetUndoRedoStack(UndoRedoStack* journal) noexcept
{ m_impl->surface->BindJournal(journal); }
void WorldViewportPanel::SetPreviewSunEnabled(bool enabled)
{ m_impl->surface->SetPreviewSun(enabled); }
bool WorldViewportPanel::PreviewSunEnabled() const noexcept
{ return m_impl->surface->PreviewSun(); }
GpuTimingsSnapshot WorldViewportPanel::GpuTimings() const
{
    const auto report = m_impl->surface->GpuTimings();
    GpuTimingsSnapshot snapshot;
    snapshot.supported = report.supported;
    snapshot.sampledFrames = report.sampledFrames;
    snapshot.frameMilliseconds = report.frameMilliseconds;
    snapshot.passes.reserve(report.scopes.size());
    for (const auto& scope : report.scopes)
        snapshot.passes.push_back({scope.name, scope.milliseconds});
    return snapshot;
}
} // namespace SagaEditor
