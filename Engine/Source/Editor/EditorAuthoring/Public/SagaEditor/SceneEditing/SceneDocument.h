// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/Documents/TextDocument.h"
#include "SagaRuntime/Play/Foldlight.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace SagaEditor
{

struct Tilemap;

struct SceneTransformReadModel
{
    std::array<double, 3> position{0.0, 0.0, 0.0};
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
    std::array<double, 3> scale{1.0, 1.0, 1.0};
};

struct ScenePositionEdit
{
    std::string entityId;
    std::array<double, 3> position;
};

struct SceneTransformEdit
{
    std::string entityId;
    SceneTransformReadModel transform;
};

/// The rotation as Euler angles in degrees: x is pitch, y is yaw, z is roll,
/// applied yaw, then pitch, then roll.
[[nodiscard]] std::array<double, 3> RotationToEulerDegrees(
    const std::array<double, 4>& rotation) noexcept;
/// The rotation quaternion (x, y, z, w) for Euler angles in degrees.
[[nodiscard]] std::array<double, 4> EulerDegreesToRotation(
    const std::array<double, 3>& degrees) noexcept;

struct SceneComponentReadModel
{
    std::string type;
    std::string canonicalProperties;
};

struct SceneEntityReadModel
{
    std::string entityId;
    std::optional<std::string> parentEntityId;
    std::string name;
    std::optional<SceneTransformReadModel> transform;
    std::vector<SceneComponentReadModel> components;
    /// What the object is (SceneObjectKinds.h). Scenes older than schema 3
    /// do not say; theirs is read from the components.
    std::string kind;
    /// Where it lives: World, ServerStorage or PlayerTemplate. Always World
    /// before schema 3.
    std::string place = "World";
    std::optional<SagaRuntime::Play::RuntimeFoldlight> foldlight;
};

/// How a scene is made and shown. A 2D scene lays its objects out on the
/// X/Y plane and its camera is orthographic; a 3D scene uses all three axes.
enum class SceneDimension
{
    ThreeD,
    TwoD,
};

/// Only a primary camera in World can be reframed. An empty World can get one.
struct SceneCameraTarget
{
    enum class Kind { Empty, Primary, NeedsPrimary };
    Kind kind = Kind::Empty;
    std::string entityId;
};

/// Local pose and lens. Clip distances are defaults for a newly created camera.
struct SceneCameraFrame
{
    std::array<double, 3> position{};
    std::array<double, 4> rotation{0, 0, 0, 1};
    double verticalFovDegrees = 60;
    double orthographicSize = 0;
    double nearClip = 0.05;
    double farClip = 5000;
};

enum class CameraFrameResult
{
    Created, Updated, Unchanged, NeedsPrimary, InvalidView, InvalidParent, Rejected
};

class SceneDocument final : public IDocument
{
public:
    using ChangeSubscription = std::uint64_t;
    using ChangeCallback = std::function<void()>;
    static constexpr ChangeSubscription InvalidChangeSubscription = 0;
    explicit SceneDocument(std::filesystem::path sourcePath);
    ~SceneDocument() override;

    [[nodiscard]] const DocumentSnapshot& Snapshot() const noexcept override;
    [[nodiscard]] const std::vector<DocumentDiagnostic>& Diagnostics() const noexcept override;
    [[nodiscard]] const std::string& SceneId() const noexcept;
    /// 3D unless the scene file says "dimension": "2D".
    [[nodiscard]] SceneDimension Dimension() const noexcept;
    /// True from scene schema 3: objects say what they are and live in a
    /// place (the world, server storage or the player template).
    [[nodiscard]] bool HasPlaces() const noexcept;
    [[nodiscard]] const std::vector<SceneEntityReadModel>& Entities() const noexcept;
    [[nodiscard]] const SceneEntityReadModel* FindEntity(std::string_view entityId) const noexcept;

    [[nodiscard]] bool Load() override;
    [[nodiscard]] bool RenameEntity(std::string_view entityId, std::string name);
    [[nodiscard]] bool SetTransform(std::string_view entityId,
                                    const SceneTransformReadModel& transform);
    /// One document change. Invalid, duplicate or entirely unchanged edits return false.
    [[nodiscard]] bool SetPositions(std::span<const ScenePositionEdit> edits);
    [[nodiscard]] bool SetTransforms(std::span<const SceneTransformEdit> edits);
    /// Adds an entity. componentsJson is a JSON array of components. Returns
    /// the new entity id, made unique from the name. "{entity}" in a
    /// behavior's attachmentId becomes that id.
    /// In a schema 3 scene the object gets `kind`, or the kind its
    /// components make it, and lives where its parent lives, or in `place`
    /// at the top level (World when empty).
    [[nodiscard]] std::optional<std::string> CreateEntity(
        std::string name, std::optional<std::string> parentEntityId,
        std::string_view componentsJson, std::string_view kind = {},
        std::string_view place = {});
    /// Adds several objects in one change, such as a ready-made part with
    /// children. `treeJson` is an array of {"name", "components", "parent"},
    /// where "parent" is the place of an earlier item, or absent for one
    /// under `parentEntityId`. An explicit null keeps an object at the scene root.
    /// An item may say its "kind"; one that does
    /// not gets the kind its components make it. A top item may say its
    /// "place", such as "PlayerTemplate"; a child goes where its parent is. "{entity}" in an
    /// attachmentId becomes that object's new id. Returns the first object's id.
    [[nodiscard]] std::optional<std::string> CreateEntityTree(
        std::optional<std::string> parentEntityId, std::string_view treeJson);
    /// Removes the entities and everything parented under them. Fails, and
    /// changes nothing, while another entity still refers to one of them.
    [[nodiscard]] bool DeleteEntities(const std::vector<std::string>& entityIds);
    /// Copies the entity and its children next to it under the same parent.
    /// Returns the copy's id.
    [[nodiscard]] std::optional<std::string> DuplicateEntity(std::string_view entityId);
    /// Copy sibling subtrees together. Result ids follow the selection order.
    [[nodiscard]] std::vector<std::string> DuplicateEntities(const std::vector<std::string>& entityIds);
    /// Moves the entity under another one, or to the top level. Its local
    /// transform values are kept.
    [[nodiscard]] bool SetParent(std::string_view entityId,
                                 std::optional<std::string> parentEntityId);
    /// Moves an object, with its children, to another place: the world,
    /// server storage or the player template. An object under a parent
    /// leaves the parent. An older scene moves up to schema 3 for it.
    [[nodiscard]] bool SetPlace(std::string_view entityId, std::string_view place);
    /// Makes the object another kind, adding the components the kind needs.
    /// Its other components stay. An older scene moves up to schema 3 for it.
    [[nodiscard]] bool SetKind(std::string_view entityId, std::string_view kind);
    /// Adds a component, given as a JSON object with its type. An entity holds
    /// one component of each type, except behaviors: it may hold several, each
    /// running a different script.
    [[nodiscard]] bool AddComponent(std::string_view entityId, std::string_view componentJson);
    /// Removes the component of `type`. The Transform stays. For a behavior,
    /// `attachmentId` names which one; left empty, every behavior goes.
    [[nodiscard]] bool RemoveComponent(std::string_view entityId, std::string_view type,
                                       std::string_view attachmentId = {});
    /// Sets one property of a component to a JSON value. The scene refuses a
    /// value its schema does not allow. For a behavior, `attachmentId` names
    /// which one; left empty, the first.
    [[nodiscard]] bool SetComponentProperty(std::string_view entityId, std::string_view type,
                                            std::string_view property, std::string_view valueJson,
                                            std::string_view attachmentId = {});
    /// A first terrain stroke introduces its tile definitions and cells together.
    [[nodiscard]] bool SetTilemapContents(std::string_view entityId, const Tilemap& painted);
    /// Gives an object another look in one change: its MeshRenderer shows
    /// `meshAssetId` with `materialAssetId`. An object without one gets one.
    /// Its place, size and behaviors stay as they are.
    [[nodiscard]] bool SetAppearance(std::string_view entityId, std::string_view meshAssetId,
                                     std::string_view materialAssetId);
    /// Makes the scene 2D or 3D in one change. Its cameras follow: in 2D a
    /// camera becomes orthographic and faces the X/Y plane from the front;
    /// in 3D it goes back to a perspective view. Objects keep their places.
    /// The editor offers no such switch: a game maker adds a 2D or a 3D
    /// scene and it stays that kind. This is for code that builds scenes,
    /// such as tests.
    [[nodiscard]] bool SetDimension(SceneDimension dimension);
    [[nodiscard]] SceneCameraTarget CameraTarget() const;
    /// Choose exactly one primary in World without touching stored objects.
    [[nodiscard]] bool SetPrimaryCamera(std::string_view entityId);
    /// Empty id creates the first World camera. A pose and lens are one edit.
    [[nodiscard]] CameraFrameResult SetCameraFrame(std::string_view id, const SceneCameraFrame& frame);
    [[nodiscard]] DocumentSaveStatus Save() override;
    [[nodiscard]] bool Reload() override;
    [[nodiscard]] DocumentExternalChangeState CheckExternalChange() override;
    [[nodiscard]] DocumentCloseStatus RequestClose() const noexcept override;
    [[nodiscard]] bool CanUndo() const noexcept override;
    [[nodiscard]] bool CanRedo() const noexcept override;
    [[nodiscard]] bool Undo() override;
    [[nodiscard]] bool Redo() override;
    /// Unsaved edits that survived a crash, found when the scene loaded.
    [[nodiscard]] const DocumentRecoverySnapshot& Recovery() const noexcept;
    /// Restores those edits as unsaved changes.
    void FlushRecovery();
    [[nodiscard]] bool DiscardOfferedRecovery();
    void RestoreDiscardedRecovery();
    [[nodiscard]] bool RecoverAsDirtyBuffer();
    /// Deletes the recovery copy.
    [[nodiscard]] bool DiscardRecovery();
    [[nodiscard]] ChangeSubscription SubscribeChanges(ChangeCallback callback);
    void UnsubscribeChanges(ChangeSubscription subscription);

private:
    [[nodiscard]] bool RefreshReadModel();
    [[nodiscard]] bool PublishReadModel(std::size_t unchangedPrefix = 0);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEditor
