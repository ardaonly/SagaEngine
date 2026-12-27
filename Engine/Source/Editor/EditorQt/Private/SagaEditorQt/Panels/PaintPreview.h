// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <QImage>
#include <QTransform>
#include <vector>

namespace SagaEditor
{
class PictureMeshes;
struct SceneEntityReadModel;

namespace Canvas
{
// A frozen front view in the parent's XY coordinates. No scene, renderer
// or workspace pointer survives the capture.
struct PaintPreview
{
    QString scene;
    QImage behind, inFront;
    QTransform placement;
    bool placed = false;

    static PaintPreview Capture(const SceneEntityReadModel& target,
        const std::vector<SceneEntityReadModel>& entities, PictureMeshes& meshes);
};
}
}
