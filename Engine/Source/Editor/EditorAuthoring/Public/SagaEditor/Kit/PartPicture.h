// SPDX-License-Identifier: MPL-2.0
/// @file PartPicture.h
/// @brief A part's card picture: its objects drawn in 3D, three-quarter
///        view, soft light and a contact shadow, on a clear background.
///
/// Drawn on the CPU from the part's own meshes, so it needs no GPU, looks
/// the same on every machine and works before the scene view starts.

#pragma once

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEditor/Viewport/ViewportCamera.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

/// One mesh as the picture draws it. Vertex lanes are position XYZ,
/// normal XYZ and UV, as in a project's static model.
struct PictureMesh
{
    std::vector<std::array<float, 8>> vertices;
    std::vector<std::uint32_t> indices;
    std::array<float, 4> color{0.8f, 0.8f, 0.8f, 1.0f}; ///< Base color, 0 to 1.
    SagaModelImage texture; ///< Empty when the mesh has none.
};

/// A mesh placed in the part: its column-major world matrix.
struct PictureObject
{
    const PictureMesh* mesh = nullptr;
    std::array<float, 16> world{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
};

struct SceneTransformReadModel;
[[nodiscard]] PictureObject TransformedPicture(const PictureMesh& mesh, const SceneTransformReadModel& transform);

struct PictureBounds
{
    std::array<double, 3> low, high;
};
[[nodiscard]] std::optional<PictureBounds> MeasurePicture(const PictureObject& object);

struct PictureView
{
    int size = 128;           ///< Width and height in pixels.
    float yawDegrees = 35.0f; ///< Turned from the front, toward the right.
    float pitchDegrees = 24.0f;
    bool shadow = true;
    /// Multiplies every color, for a part whose color comes from its
    /// behavior in Play (Lava glows orange).
    std::array<float, 3> tint{1, 1, 1};
    /// Orthographic XY stack in front-to-back order, independent of Z spacing.
    bool flatLayers = false;
};

/// RGBA8 rows from the top; transparent where nothing is drawn. Empty
/// when there is nothing to draw.
[[nodiscard]] SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view);
/// Selection at the centre of each pixel. During a front-view drag keep
/// the same camera so moving a part doesn't make the rest of the group move.
struct PicturePicking
{
    struct Hit { int object = -1; float unitsPerFrame = 0; };
    std::vector<Hit> hits;
    bool holdFrame = false;
    std::array<float, 3> eye{};
    float scale = 0, offsetX = 0, offsetY = 0;
};

[[nodiscard]] SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view,
                                          PicturePicking* picking);

/// Optional controls for the interactive 3D preview. Coordinates are fractions
/// of the square frame, so changing raster resolution never changes the camera.
struct PictureFraming
{
    std::optional<AxisSnap> axis;
    double zoom = 1, panX = 0, panY = 0;
    // A snapshot of transforms to fit, independent of subsequent edits.
    // As with the scene objects, the caller owns the referenced meshes.
    std::vector<PictureObject> fit;
    /// Keep the same viewpoint while editing a manually framed assembly.
    std::optional<std::array<float, 3>> eye;
    /// A positive focal length (in frame widths, before zoom) and an eye
    /// give the interactive perspective camera control of the framing.
    /// By default, continue fitting the picture to the supplied objects.
    double perspectiveScale = 0;

    void ZoomAt(double ratio, double x, double y);
    [[nodiscard]] std::array<double, 3> PlaneDelta(double right, double up) const;
};

[[nodiscard]] SagaModelImage RenderPicture(const std::vector<PictureObject>& objects, const PictureView& view,
                                          PicturePicking* picking, const PictureFraming& framing);

/// Finds the meshes a part uses: Saga's own shapes, Saga Assets models and
/// the models a project keeps (Content/Models/<id>/model.asset.json).
class PictureMeshes
{
public:
    PictureMeshes(const SagaAssetCatalog* catalog, std::filesystem::path projectRoot, SagaModelDecoder decodePng,
                  std::filesystem::path publishedContent = {});
    ~PictureMeshes();
    PictureMeshes(const PictureMeshes&) = delete;
    PictureMeshes& operator=(const PictureMeshes&) = delete;

    /// "saga.primitive.cube.mesh", "saga.pearl.mesh"... nullptr when it can
    /// not be found or read.
    [[nodiscard]] const PictureMesh* Find(const std::string& meshAssetId);
    /// Includes attempts made before the first viewport build finished.
    [[nodiscard]] bool TriedProfiles() const noexcept { return profiles_ != nullptr; }

private:
    const SagaAssetCatalog* catalog_;
    std::filesystem::path projectRoot_;
    SagaModelDecoder decodePng_;
    struct Profiles;
    std::filesystem::path publishedContent_;
    std::unique_ptr<Profiles> profiles_;
    std::unique_ptr<PictureMesh> ProjectModel(const std::filesystem::path& file, const std::string& id);
    std::map<std::string, std::unique_ptr<PictureMesh>> meshes_;
};

/// A project model without a catalog card. Flat XY drawings face the reader.
[[nodiscard]] std::optional<SagaModelImage> RenderModelPicture(const std::string& id, PictureMeshes& meshes,
                                                              int size);

/// The part's objects with a MeshRenderer, each in its place under its
/// parents. Objects whose mesh can not be found are left out.
[[nodiscard]] std::vector<PictureObject> PartPictureObjects(const KitItem& part, PictureMeshes& meshes);

/// The part drawn as RenderPicture draws it, or nothing when it has no
/// mesh to show (a light, a camera).
[[nodiscard]] std::optional<SagaModelImage> RenderPartPicture(const KitItem& part, PictureMeshes& meshes,
                                                              const PictureView& view = {});

} // namespace SagaEditor
