// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaEditor/SceneEditing/Tilemap.h"
#include "SagaEngine/Math/Transform.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace SagaEditor
{
class SceneDocument;

enum class SpriteFacing { Fixed, Upright, Screen };

struct EditorRenderEntitySnapshot
{
    std::string sceneEntityId;
    SagaEngine::Math::AffineTransform worldTransform{};
    std::string meshArtifactId;
    std::string materialArtifactId;
    float boundsRadius = 1.0f;
    bool inWorld = true;
    /// A sprite's color and draw order; white, 0 and 0 for everything else.
    /// A flipped sprite's flip is in its world transform.
    std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    std::int32_t sortLayer = 0;
    std::int32_t sortOrder = 0;
    SpriteFacing facing = SpriteFacing::Fixed;
};

struct EditorDirectionalLightSnapshot
{
    SagaEngine::Math::Vec3 direction{0.0f, -1.0f, 0.0f};
    SagaEngine::Math::Vec3 color{1.0f, 1.0f, 1.0f};
    float intensity = 1.0f;
    bool castsShadows = true;
};

/// Authored camera before scripts run. Keep the world rotation, including roll.
struct EditorGameCameraSnapshot
{
    SagaEngine::Math::AffineTransform worldTransform{};
    float nearClip = 0.1f;
    float farClip = 100.0f;
    float verticalFovDegrees = 60.0f;
    float orthographicSize = 0.0f; // Positive half-height for an orthographic camera.
};

struct EditorRenderSceneSnapshot
{
    std::string sceneId;
    /// A 2D scene is drawn as the game draws it: sprites in their own
    /// colors, with no tone mapping or fog.
    bool twoDimensional = false;
    std::vector<EditorRenderEntitySnapshot> entities;
    std::optional<EditorDirectionalLightSnapshot> directionalLight;
    std::string revisionHash;
    // A game view only includes objects in World, even when editing a template.
    std::optional<EditorGameCameraSnapshot> gameCamera;
    std::optional<EditorDirectionalLightSnapshot> worldLight;
};

struct EditorRenderSceneSnapshotResult
{
    EditorRenderSceneSnapshot snapshot;
    std::vector<std::string> diagnostics;
    [[nodiscard]] bool Succeeded() const noexcept { return diagnostics.empty(); }
};

/// A Sprite component as the viewport draws it.
struct EditorSpriteLook
{
    std::string asset;
    std::array<float, 4> color{1.0f, 1.0f, 1.0f, 1.0f};
    bool flipX = false;
    bool flipY = false;
    std::int32_t layer = 1;
    std::int32_t order = 0;
    /// Seen from above: drawn by how low it stands, then by its order.
    bool sortByY = false;
};

/// Owned by one viewport. Snapshots own their data and never refer back to the builder.
class EditorRenderSceneSnapshotBuilder final
{
public:
    [[nodiscard]] EditorRenderSceneSnapshotResult Build(const SceneDocument& document);
    [[nodiscard]] std::size_t LastPropertyParseCount() const noexcept { return parseCount_; }
    [[nodiscard]] std::size_t LastWorldRebuildCount() const noexcept { return rebuilt_; }

private:
    struct MeshIds { std::string mesh, material; };
    template<class T> struct Entry { T value; bool used = false; };
    std::unordered_map<std::string, Entry<MeshIds>> meshes_;
    std::unordered_map<std::string, Entry<EditorDirectionalLightSnapshot>> lights_;
    std::unordered_map<std::string, Entry<std::optional<EditorGameCameraSnapshot>>> cameras_;
    std::unordered_map<std::string, Entry<std::optional<Tilemap>>> tilemaps_;
    std::unordered_map<std::string, Entry<std::optional<EditorSpriteLook>>> sprites_;
    std::size_t parseCount_ = 0;
    std::size_t previousMeshCount_ = 0;

    struct PoseInput
    {
        SagaEngine::Math::Transform local;
        std::size_t parent = 0;
    };
    std::vector<PoseInput> inputs_;
    bool posesValid_ = false;
    std::size_t rebuilt_ = 0;
    enum class State : unsigned char { Unseen, Visiting, Reused, Rebuilt };
    std::vector<State> states_;
    std::vector<SagaEngine::Math::AffineTransform> transforms_;
    std::vector<std::size_t> path_;
};

[[nodiscard]] EditorRenderSceneSnapshotResult BuildEditorRenderSceneSnapshot(
    const SceneDocument& document);

/// The world transform of `entityId`: its own transform combined with its
/// parents'. Identity for an unknown entity.
[[nodiscard]] SagaEngine::Math::AffineTransform SceneEntityWorldTransform(
    const SceneDocument& document, std::string_view entityId);
} // namespace SagaEditor
