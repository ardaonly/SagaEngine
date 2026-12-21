// SPDX-License-Identifier: MPL-2.0
#pragma once

#include "SagaEditor/Gizmos/GizmoSnapping.h"
#include "SagaEditor/SceneEditing/PropPlacement.h"

#include <cstdint>
#include <functional>
#include <memory>

namespace SagaEditor
{
struct BrushSettings
{
    std::vector<unsigned> weights; // Empty gives every selected root equal probability.
    std::uint32_t seed = 42;
    float radius = 28; // Logical viewport pixels
    unsigned samples = 4;
    double spacing = 1; // World XY in 2D or XZ in 3D
    bool surface = false;
    bool alignUp = true;
    float maxSlope = 60;
    float offset = 0;
};

/// One drag. Hit testing stays with the viewport. Only Commit mutates the document.
class ObjectBrush final : public PropPlacement
{
public:
    using Picker = std::function<std::optional<GizmoSurface>(float, float)>;
    /// Optional IDs returned by earlier commits in this paint session.
    ObjectBrush(const SceneDocument& scene, std::span<const std::string_view> sources,
                BrushSettings settings, std::span<const std::string> previousGroups = {});
    ~ObjectBrush();

    [[nodiscard]] std::optional<GizmoSurface> OnPlane(const ViewportRay& ray) const;
    void Trace(float x, float y, const Picker& pick);
    [[nodiscard]] std::span<const SagaEngine::Math::Vec3> Points() const;
    [[nodiscard]] std::span<const std::size_t> Choices() const;
    [[nodiscard]] bool Full() const;
    [[nodiscard]] std::optional<std::string> Commit(SceneDocument& scene,
        UndoRedoStack& journal, std::string& error) const;

private:
    void Dab(float x, float y, const Picker& pick);
    struct Stroke;
    std::unique_ptr<Stroke> stroke_;
};
}
