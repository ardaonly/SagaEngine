// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/SceneEditing/SceneDocument.h"
#include "SagaEditor/SceneEditing/SceneDocumentDetail.h"
#include "SagaEditor/SceneEditing/SceneObjectKinds.h"
#include "SagaEditor/SceneEditing/SceneObjectPresets.h"
#include "SagaEditor/SceneEditing/CoopLinks.h"
#include "SagaEditor/SceneEditing/Tilemap.h"

#include "SagaEngine/Math/MathConstants.h"
#include "SagaEngine/Math/Quat.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <limits>
#include <set>
#include <map>
#include <string_view>
#include <unordered_map>
namespace SagaEditor
{
using namespace SceneDocumentDetail;

namespace
{

double CleanDegrees(double degrees) noexcept
{
    const double rounded = std::round(degrees * 1000.0) / 1000.0;
    return rounded == 0.0 ? 0.0 : rounded;
}

} // namespace

std::array<double, 3> RotationToEulerDegrees(const std::array<double, 4>& rotation) noexcept
{
    const SagaEngine::Math::Quat quat{static_cast<float>(rotation[0]), static_cast<float>(rotation[1]),
                                      static_cast<float>(rotation[2]), static_cast<float>(rotation[3])};
    const auto radians = quat.Normalized().ToEulerAngles();
    constexpr double toDegrees = 180.0 / SagaEngine::Math::kPiD;
    return {CleanDegrees(radians.x * toDegrees), CleanDegrees(radians.y * toDegrees),
            CleanDegrees(radians.z * toDegrees)};
}

std::array<double, 4> EulerDegreesToRotation(const std::array<double, 3>& degrees) noexcept
{
    constexpr double toRadians = SagaEngine::Math::kPiD / 180.0;
    const auto quat = SagaEngine::Math::Quat::FromEuler(static_cast<float>(degrees[0] * toRadians),
                                                        static_cast<float>(degrees[1] * toRadians),
                                                        static_cast<float>(degrees[2] * toRadians));
    return {quat.x, quat.y, quat.z, quat.w};
}

SceneDocument::SceneDocument(std::filesystem::path sourcePath)
    : impl_(std::make_unique<Impl>(std::move(sourcePath))) {}
SceneDocument::~SceneDocument() = default;

const DocumentSnapshot& SceneDocument::Snapshot() const noexcept { return impl_->text.Snapshot(); }
const std::vector<DocumentDiagnostic>& SceneDocument::Diagnostics() const noexcept { return impl_->text.Diagnostics(); }
const std::string& SceneDocument::SceneId() const noexcept { return impl_->sceneId; }

SceneDimension SceneDocument::Dimension() const noexcept
{
    return impl_->root.is_object() && impl_->root.value("dimension", std::string{}) == "2D"
        ? SceneDimension::TwoD : SceneDimension::ThreeD;
}

bool SceneDocument::HasPlaces() const noexcept
{
    return impl_->root.is_object() && impl_->root.value("schemaVersion", 1) >= 3;
}

const std::vector<SceneEntityReadModel>& SceneDocument::Entities() const noexcept { return impl_->entities; }

const SceneEntityReadModel* SceneDocument::FindEntity(std::string_view entityId) const noexcept
{
    const auto it = impl_->byId.find(entityId);
    return it == impl_->byId.end() ? nullptr : &impl_->entities[it->second];
}

bool SceneDocument::RefreshReadModel()
{
    try { impl_->root = Json::parse(impl_->text.Text()); }
    catch (const Json::exception&) { return false; }
    return PublishReadModel();
}

bool SceneDocument::PublishReadModel(std::size_t unchangedPrefix)
{
    // Growing the vector may relocate short ID strings, even in the unchanged prefix.
    impl_->byId.clear();
    impl_->sceneId = impl_->root["sceneId"].get<std::string>();
    const auto& sources = impl_->root.at("entities");
    impl_->entities.resize(unchangedPrefix);
    impl_->entities.reserve(sources.size());
    for (std::size_t i = unchangedPrefix; i < sources.size(); ++i)
    {
        const auto& source = sources[i];
        SceneEntityReadModel entity;
        entity.entityId = source["entityId"].get<std::string>();
        entity.name = source["name"].get<std::string>();
        if (source.contains("parentEntityId"))
            entity.parentEntityId = source["parentEntityId"].get<std::string>();
        const auto has = [&source](std::string_view type)
        {
            for (const auto& component : source["components"])
                if (component.value("type", std::string{}) == type) return true;
            return false;
        };
        entity.kind = source.contains("kind") ? source["kind"].get<std::string>()
            : std::string(InferSceneObjectKind(has, entity.name));
        entity.place = source.contains("place") ? source["place"].get<std::string>() : "World";
        for (const auto& component : source["components"])
        {
            const auto type = component["type"].get<std::string>();
            entity.components.push_back({type, component.dump()});
            if (type == "Foldlight")
                entity.foldlight = SagaRuntime::Play::ParseFoldlight(
                    entity.components.back().canonicalProperties, Dimension() == SceneDimension::TwoD);
            if (type == "Transform")
            {
                SceneTransformReadModel transform;
                transform.position = ReadArray<3>(component["position"]);
                transform.rotation = ReadArray<4>(component["rotation"]);
                transform.scale = ReadArray<3>(component["scale"]);
                entity.transform = transform;
            }
        }
        impl_->entities.push_back(std::move(entity));
    }
    impl_->byId.reserve(impl_->entities.size());
    for (std::size_t i = 0; i < impl_->entities.size(); ++i)
        impl_->byId.emplace(impl_->entities[i].entityId, i);
    const auto callbacks = impl_->callbacks;
    for (const auto& [subscription, callback] : callbacks)
    {
        (void)subscription;
        if (callback) callback();
    }
    return true;
}

bool SceneDocument::Load() { return impl_->text.Load() && RefreshReadModel(); }

DocumentSaveStatus SceneDocument::Save() { return impl_->text.Save(); }
bool SceneDocument::Reload() { return impl_->text.Reload() && RefreshReadModel(); }
DocumentExternalChangeState SceneDocument::CheckExternalChange() { return impl_->text.CheckExternalChange(); }
DocumentCloseStatus SceneDocument::RequestClose() const noexcept { return impl_->text.RequestClose(); }
bool SceneDocument::CanUndo() const noexcept { return impl_->text.CanUndo(); }
bool SceneDocument::CanRedo() const noexcept { return impl_->text.CanRedo(); }
bool SceneDocument::Undo() { return impl_->text.Undo() && RefreshReadModel(); }
bool SceneDocument::Redo() { return impl_->text.Redo() && RefreshReadModel(); }
const DocumentRecoverySnapshot& SceneDocument::Recovery() const noexcept { return impl_->text.Recovery(); }
void SceneDocument::FlushRecovery() { impl_->text.FlushRecovery(); }
void SceneDocument::RestoreDiscardedRecovery() { impl_->text.RestoreDiscardedRecovery(); }
bool SceneDocument::DiscardOfferedRecovery() { return impl_->text.DiscardOfferedRecovery(); }
bool SceneDocument::RecoverAsDirtyBuffer() { return impl_->text.RecoverAsDirtyBuffer() && RefreshReadModel(); }
bool SceneDocument::DiscardRecovery() { return impl_->text.DiscardRecovery(); }

SceneDocument::ChangeSubscription SceneDocument::SubscribeChanges(ChangeCallback callback)
{
    if (!callback) return InvalidChangeSubscription;
    const auto subscription = impl_->nextSubscription++;
    impl_->callbacks.emplace(subscription, std::move(callback));
    return subscription;
}

void SceneDocument::UnsubscribeChanges(ChangeSubscription subscription)
{
    impl_->callbacks.erase(subscription);
}

} // namespace SagaEditor
