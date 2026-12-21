// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/TransformGizmo.h"
#include "SagaEditor/SceneEditing/ObjectBrush.h"
#include "SagaEditor/Viewport/EditorRenderSceneSnapshot.h"

#include <QPointF>
#include <QString>

class QWidget;

namespace SagaEditor
{
/// Lives while paint mode is active. Never holds scene or GPU-owned pointers across events.
class ObjectPaintTool
{
public:
    bool Configure(QWidget* parent, const SceneDocument& scene,
                   const std::vector<const SceneEntityReadModel*>& roots);
    bool Begin(const SceneDocument& scene);
    void Move(QPointF position, const ObjectBrush::Picker& pick);
    bool Finish(SceneDocument& scene, UndoRedoStack& journal);
    void CancelStroke();
    [[nodiscard]] bool Drawing() const { return stroke_ != nullptr; }
    [[nodiscard]] bool Surface() const { return settings_.surface; }
    [[nodiscard]] bool Flat() const { return flat_; }
    [[nodiscard]] const QString& Message() const { return message_; }
    [[nodiscard]] const EditorRenderEntitySnapshot* Mesh(std::string_view id) const;
    [[nodiscard]] std::optional<GizmoSurface> OnPlane(const ViewportRay& ray) const;
    [[nodiscard]] std::vector<TransformGizmoLine> Overlay(const ViewportCamera& camera,
        float width, float height, float ratio) const;

private:
    std::vector<std::string> sources_;
    std::vector<std::string> paintedGroups_;
    BrushSettings settings_;
    bool spaceAcrossStrokes_ = true;
    bool flat_ = false;
    QString message_;
    std::unique_ptr<ObjectBrush> stroke_;
    std::vector<EditorRenderEntitySnapshot> meshes_;
    std::optional<QPointF> cursor_;
};
}
