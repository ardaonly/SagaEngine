// SPDX-License-Identifier: MPL-2.0
#include "DrawingPreview.h"

#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/Project/SagaProjectKitClient.h"

#include <QtConcurrent/QtConcurrentRun>
#include <QFutureWatcher>
#include <QMouseEvent>
#include <QPainter>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>

namespace SagaEditor
{
namespace
{
using Cancel = std::shared_ptr<std::atomic_bool>;

struct Result
{
    std::shared_ptr<PictureMesh> mesh;
    QString error;
};

// Use the same asset compiler, manifest and mesh reader as the viewport and Kit.
// The temporary project contains just this draft, never the user's other assets.
Result Compile(const std::string& source, const Cancel& cancel)
{
    const Result unavailable{nullptr, "Preview unavailable. Check SagaPackager."};
    try
    {
        if (cancel->load()) return {};
        QTemporaryDir temp;
        if (!temp.isValid()) return unavailable;
        const std::filesystem::path root(temp.path().toStdU16String());
        const auto file = root / "Content/Models/drawing.preview/model.asset.json";
        const auto manifest = root / "Preview.sagaproj";
        std::filesystem::create_directories(file.parent_path());
        const auto write = [](const std::filesystem::path& path, const std::string& text)
        {
            std::ofstream stream(path, std::ios::binary);
            stream << text;
            stream.close();
            return stream.good();
        };
        if (!write(file, source) || !write(manifest, R"({
            "schemaVersion":0,"projectId":"2e959ce9-12d8-487b-904a-600b8cfe63ab","displayName":"Drawing preview",
            "engineCompatibility":{"channel":"stable","minimumVersion":"0.0.11","targetVersion":"0.0.11"},
            "paths":{"diagnostics":"Build/Diagnostics","generatedReports":"Build/Reports"},
            "assets":[{"id":"drawing.preview","kind":"static-model","path":"Content/Models/drawing.preview/model.asset.json"}]
        })")) return unavailable;
        ToolProcessRequest request;
        request.timeout = std::chrono::seconds(15);
        request.cancellationRequested = [cancel] { return cancel->load(); };
        const auto out = root / "compiled";
        const auto tool = ManagedToolRuntime(ResolveEditorToolchain().managedRuntime);
        const auto run = tool.Run(ManagedToolId::Packager,
            {"compile-assets", "--project", manifest.string(), "--out", out.string()}, std::move(request));
        if (cancel->load()) return {};
        if (!run.Succeeded())
        {
            if (run.process.standardError.empty()) return unavailable;
            return {nullptr, QString::fromStdString(run.process.standardError).section('\n', 0, 0).left(140)};
        }
        PictureMeshes pictures(nullptr, root, {}, out);
        if (const auto* mesh = pictures.Find("drawing.preview.mesh"))
            return {std::make_shared<PictureMesh>(*mesh), {}};
    }
    catch (const std::exception&) {}
    return unavailable;
}
} // namespace

struct DrawingPreview::State
{
    QTimer timer;
    QFutureWatcher<Result> work;
    Cancel pending;
    std::string source;
    std::shared_ptr<PictureMesh> mesh;
    QString message = "Close the outline to preview it.";
    PictureView view{192, 32, 19, false};
    double thickness = 0;
    double widthScale = 1, heightScale = 1;
    bool resizing = false;
    QColor tint;
    QPointF last;
    bool turning = false;
    bool dirty = true;
    QImage image;
};

DrawingPreview::DrawingPreview(QWidget* parent) : QWidget(parent), state_(std::make_unique<State>())
{
    setObjectName("DrawingPreview");
    setAccessibleName("Model preview");
    setMinimumHeight(140);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setToolTip("Drag to turn the model");
    auto& s = *state_;
    s.timer.setSingleShot(true);
    s.timer.setInterval(140);
    connect(&s.timer, &QTimer::timeout, this, &DrawingPreview::Build);
    connect(&s.work, &QFutureWatcher<Result>::finished, this, [this]
    {
        auto& state = *state_;
        const auto cancelled = state.pending->load();
        state.pending.reset();
        if (cancelled)
        {
            if (!state.timer.isActive()) Build();
            return;
        }
        auto result = state.work.result();
        state.mesh = std::move(result.mesh);
        state.message = result.error;
        state.dirty = true;
        setCursor(state.mesh ? Qt::OpenHandCursor : Qt::ArrowCursor);
        update();
        if (buildFinished) buildFinished();
    });
}

DrawingPreview::~DrawingPreview()
{
    if (state_->pending) state_->pending->store(true);
}

bool DrawingPreview::Ready() const { return state_->mesh != nullptr; }

void DrawingPreview::Build()
{
    auto& s = *state_;
    if (s.pending || s.source.empty()) return;
    s.pending = std::make_shared<std::atomic_bool>(false);
    s.work.setFuture(QtConcurrent::run(Compile, s.source, s.pending));
}

void DrawingPreview::SetOutline(std::string unitSource)
{
    auto& s = *state_;
    if (unitSource != s.source)
    {
        s.timer.stop();
        if (s.pending) s.pending->store(true);
        s.source = std::move(unitSource);
        s.mesh.reset();
        s.image = {};
        s.turning = false;
        setCursor(Qt::ArrowCursor);
        s.message = s.source.empty() ? "Close a valid outline to preview it." : "Preparing preview...";
        if (!s.source.empty()) s.timer.start();
    }
    update();
}

void DrawingPreview::SetAppearance(double thickness, const QColor& tint, double widthScale, double heightScale,
                                   bool resizing)
{
    auto& s = *state_;
    if ((thickness == 0) != (s.thickness == 0)) SetFront(thickness == 0);
    s.thickness = thickness;
    s.widthScale = widthScale;
    s.heightScale = heightScale;
    s.resizing = resizing;
    s.tint = tint;
    s.dirty = true;
    update();
}

void DrawingPreview::SetFront(bool front)
{
    auto& s = *state_;
    s.view.yawDegrees = front ? 0.f : 32.f;
    s.view.pitchDegrees = front ? 0.f : 19.f;
    s.dirty = true;
    update();
}

void DrawingPreview::mousePressEvent(QMouseEvent* event)
{
    if (!state_->mesh || event->button() != Qt::LeftButton) return;
    state_->last = event->position();
    state_->turning = true;
    setCursor(Qt::ClosedHandCursor);
}

void DrawingPreview::mouseMoveEvent(QMouseEvent* event)
{
    auto& s = *state_;
    if (!s.turning || !event->buttons().testFlag(Qt::LeftButton)) return;
    auto delta = event->position() - s.last;
    s.last = event->position();
    s.view.yawDegrees -= float(delta.x()) * 0.65f;
    s.view.pitchDegrees = std::clamp(s.view.pitchDegrees + float(delta.y()) * 0.65f, -85.f, 85.f);
    s.dirty = true;
    update();
}

void DrawingPreview::mouseReleaseEvent(QMouseEvent* event)
{
    if (event->button() != Qt::LeftButton) return;
    state_->turning = false;
    setCursor(state_->mesh ? Qt::OpenHandCursor : Qt::ArrowCursor);
}

void DrawingPreview::paintEvent(QPaintEvent*)
{
    auto& s = *state_;
    QPainter painter(this);
    painter.fillRect(rect(), palette().base());
    if (!s.mesh)
    {
        painter.setPen(palette().text().color());
        painter.drawText(rect().adjusted(12, 8, -12, -8), Qt::AlignCenter | Qt::TextWordWrap, s.message);
        return;
    }

    // Keep the frame stable during a drag. The full-resolution image returns on release.
    const auto frame = std::clamp(std::min(width(), height()), 96, 240);
    const auto size = s.resizing ? std::min(frame, 144) : frame;
    if (s.dirty || size != s.view.size)
    {
        // For a straight extrusion, scaling the compiled unit mesh along Z is exact.
        // At zero draw only the front cap, never two coincident surfaces.
        auto& mesh = *s.mesh;
        mesh.color = {s.tint.redF(), s.tint.greenF(), s.tint.blueF(), 1.f};
        s.view.size = size;
        PictureObject object{&mesh};
        object.world[0] = float(s.widthScale);
        object.world[5] = float(s.heightScale);
        PictureMesh flat;
        if (s.thickness > 0)
            object.world[10] = float(s.thickness);
        else
        {
            flat = mesh;
            for (auto& v : flat.vertices) v[2] = 0;
            std::erase_if(flat.indices, [&](auto i) { return flat.vertices[i][5] != 1; });
            object.mesh = &flat;
        }
        const auto pixels = RenderPicture({object}, s.view);
        s.image = QImage(pixels.rgba8.data(), size, size, QImage::Format_RGBA8888).copy();
        s.dirty = false;
    }
    painter.setRenderHint(QPainter::SmoothPixmapTransform, size != frame);
    painter.drawImage(QRect((width() - frame) / 2, (height() - frame) / 2, frame, frame), s.image);
}
} // namespace SagaEditor
