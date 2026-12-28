// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Kit/DrawingAssembly.h"

#include <QDialog>
#include <QPointF>
#include <QRectF>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <vector>

class QHBoxLayout;

namespace SagaEditor
{
struct PictureObject;
struct PicturePicking;

// Project once at press time. The same points drive the overlay, hit tests
// and drag math even when the preview switches to a lower render resolution.
struct LayerHandles
{
    enum class Kind { None, Move, Corner, Width, Height, Turn };
    struct Grip
    {
        Kind kind = Kind::None;
        QPointF point;
    };

    std::array<QPointF, 4> corners;
    QPointF pivot, stem;
    double pixelsPerUnit = 0;
    std::vector<Grip> grips;

    static std::optional<LayerHandles> Project(const PictureObject& object, const PicturePicking& camera,
                                                const QRectF& frame);
    static std::optional<LayerHandles> Group(const QRectF& bounds, const PicturePicking& camera,
                                             const QRectF& frame, double degrees = 0);
    Grip Hit(QPointF pixel) const;
    SceneTransformReadModel Drag(const SceneTransformReadModel& start, Grip grip,
                                 QPointF press, QPointF cursor, bool snap) const;
};

// One operation in group coordinates. Keep each layer's own source,
// local pivot, depth slot and object identity intact.
struct LayerMotion
{
    QPointF delta;
    double factor = 1, degrees = 0;
    std::array<std::optional<double>, 2> guides{};

    void Snap(const QRectF& bounds, const std::vector<QRectF>& others, double pixelsPerUnit);
    bool Apply(std::vector<AssemblyPart>& parts, const std::set<int>& rows, QPointF center);
};

struct CanvasModel
{
    using Read = std::function<std::string(const std::string&)>;
    using Apply = std::function<std::string(const DrawingAssembly&)>;
    DrawingAssembly draft;
    std::vector<std::string> models;
    Read read;
    Apply place, store;
    bool startIn3D = false;
};

class AssemblyWorkspace final : public QWidget
{
public:
    using Read = CanvasModel::Read;
    using Apply = CanvasModel::Apply;
    AssemblyWorkspace(QDialog& host, DrawingAssembly draft, const std::vector<std::string>& models,
                      Read read, Apply apply, QHBoxLayout* header = nullptr, Apply store = {});
    ~AssemblyWorkspace() override;
    bool CancelGesture();
    bool ClearGroupSelection();
    bool Dirty() const;
    bool Layers() const;
    // A Kit-only save can finish the 3D draft without closing an unsaved painting.
    std::function<bool()> resumePainting;

private:
    struct State;
    std::unique_ptr<State> state_;
};

class AssemblyDialog final : public QDialog
{
public:
    using Read = std::function<std::string(const std::string&)>;
    using Apply = std::function<std::string(const DrawingAssembly&)>;
    AssemblyDialog(QWidget* parent, DrawingAssembly draft, const std::vector<std::string>& models,
                   Read read, Apply apply);
    void reject() override;

private:
    void keyPressEvent(QKeyEvent* event) override;
    AssemblyWorkspace* page_;
};
} // namespace SagaEditor
