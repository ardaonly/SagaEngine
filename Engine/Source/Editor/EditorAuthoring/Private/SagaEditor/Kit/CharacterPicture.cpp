// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/Kit/CharacterPicture.h"

#include "SagaEngine/Animation/PoseEvaluator.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <charconv>
#include <fstream>
#include <limits>
#include <utility>

namespace SagaEditor
{
namespace fs = std::filesystem;
namespace
{
using Json = nlohmann::json;
using SagaEngine::Math::Mat4;
using SagaEngine::Math::Vec3;
constexpr std::string_view kFrameStart = "character\n";
constexpr std::string_view kRigEnd = ".rig";

/// The project's own file of a model, or nothing when its id or file is no good.
Json ReadModelFile(const fs::path& root, std::string_view id)
{
    if (root.empty() || id.empty() || id.front() == '.' || id.back() == '.' ||
        id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789-_.") !=
            std::string_view::npos) return {};
    const auto path = root / "Content" / "Models" / std::string(id) / "model.asset.json";
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::file_size(path, error) > 64U * 1024U * 1024U || error) return {};
    std::ifstream file(path, std::ios::binary);
    auto model = Json::parse(file, nullptr, false);
    return model.is_object() ? std::move(model) : Json{};
}

int WholeNumber(std::string_view text)
{
    int value = -1;
    const auto read = std::from_chars(text.data(), text.data() + text.size(), value);
    return read.ec == std::errc{} && read.ptr == text.data() + text.size() ? value : -1;
}
} // namespace

struct CharacterPictures::Surface
{
    const PictureMesh* mesh = nullptr;
    std::vector<SagaEngine::Resources::SkinInfluence> influences;
    PictureMesh posed; ///< The mesh as the joints last bent it, keeping its picture.

    void Pose(const std::vector<Mat4>& bones)
    {
        posed.vertices.resize(mesh->vertices.size());
        for (std::size_t i = 0; i < posed.vertices.size(); ++i)
        {
            const auto& from = mesh->vertices[i];
            Vec3 at{}, normal{};
            for (std::size_t lane = 0; lane < 4; ++lane)
            {
                const auto weight = influences[i].weights[lane];
                if (!(weight > 0.0f)) continue;
                const auto& bone = bones[influences[i].joints[lane]];
                at = at + bone.TransformPoint({from[0], from[1], from[2]}) * weight;
                normal = normal + bone.TransformDirection({from[3], from[4], from[5]}) * weight;
            }
            normal = normal.NormalizedOrZero(1e-20f);
            posed.vertices[i] = {at.x, at.y, at.z, normal.x, normal.y, normal.z, from[6], from[7]};
        }
    }
};

std::string CharacterFrame(const CharacterPose& pose)
{
    auto text = std::string(kFrameStart) + pose.rigAssetId + "\n" + std::to_string(pose.step) + "\n" +
                std::to_string(pose.steps) + "\n" + std::to_string(pose.models.size());
    for (const auto& model : pose.models) text += "\n" + model;
    // The clip comes last: its name is free text.
    return text + "\n" + pose.clip;
}

std::optional<CharacterPose> ParseCharacterFrame(std::string_view frame)
{
    if (!frame.starts_with(kFrameStart)) return std::nullopt;
    frame.remove_prefix(kFrameStart.size());
    bool whole = true;
    const auto next = [&]
    {
        const auto end = frame.find('\n');
        if (end == std::string_view::npos) { whole = false; return std::string_view{}; }
        const auto line = frame.substr(0, end);
        frame.remove_prefix(end + 1);
        return line;
    };
    CharacterPose pose;
    pose.rigAssetId = std::string(next());
    pose.step = WholeNumber(next());
    pose.steps = WholeNumber(next());
    const auto models = WholeNumber(next());
    for (int i = 0; whole && i < models; ++i) pose.models.emplace_back(next());
    pose.clip = std::string(frame);
    if (!whole || models < 1 || pose.step < 0 || pose.steps <= pose.step) return std::nullopt;
    return pose;
}

std::optional<SagaEngine::Resources::CharacterRig> ReadProjectRig(const fs::path& projectRoot,
                                                                 const std::string& rigAssetId)
{
    if (!rigAssetId.ends_with(kRigEnd)) return std::nullopt;
    const auto model = ReadModelFile(projectRoot, std::string_view(rigAssetId).substr(0, rigAssetId.size() - kRigEnd.size()));
    if (!model.contains("rig") || !model["rig"].is_object()) return std::nullopt;
    return SagaEngine::Resources::DecodeCharacterRig(model["rig"].dump());
}

CharacterPictures::CharacterPictures(fs::path projectRoot, PictureMeshes& meshes)
    : root_(std::move(projectRoot)), meshes_(meshes) {}

CharacterPictures::~CharacterPictures() = default;

const SagaEngine::Resources::CharacterRig* CharacterPictures::Rig(const std::string& rigAssetId)
{
    auto found = rigs_.find(rigAssetId);
    if (found == rigs_.end()) found = rigs_.emplace(rigAssetId, ReadProjectRig(root_, rigAssetId)).first;
    return found->second ? &*found->second : nullptr;
}

CharacterPictures::Surface* CharacterPictures::Find(const std::string& modelId, std::size_t jointCount)
{
    auto found = surfaces_.find(modelId);
    if (found == surfaces_.end())
    {
        std::unique_ptr<Surface> surface;
        const auto* mesh = meshes_.Find(modelId + ".mesh");
        const auto model = mesh ? ReadModelFile(root_, modelId) : Json{};
        if (model.contains("geometry") && model["geometry"].is_object())
        {
            const auto& geometry = model["geometry"];
            const auto joints = geometry.value("jointsU8", std::string{});
            const auto weights = geometry.value("weightsF32", std::string{});
            auto influences = SagaEngine::Resources::DecodeSkin(joints, weights, mesh->vertices.size());
            if (!influences.empty())
                surface = std::make_unique<Surface>(Surface{mesh, std::move(influences), *mesh});
        }
        found = surfaces_.emplace(modelId, std::move(surface)).first;
    }
    if (!found->second) return nullptr;
    const auto& influences = found->second->influences;
    const bool fits = std::all_of(influences.begin(), influences.end(), [&](const auto& influence)
        { return std::all_of(influence.joints.begin(), influence.joints.end(),
                             [&](auto joint) { return joint < jointCount; }); });
    return fits ? found->second.get() : nullptr;
}

std::optional<SagaModelImage> CharacterPictures::Render(const CharacterPose& pose, int size)
{
    const auto* rig = Rig(pose.rigAssetId);
    if (!rig || pose.steps < 1) return std::nullopt;
    const auto clip = std::find_if(rig->clips.begin(), rig->clips.end(),
                                   [&](const auto& candidate) { return candidate.name == pose.clip; });
    if (clip == rig->clips.end()) return std::nullopt;
    std::vector<Surface*> surfaces;
    for (const auto& id : pose.models)
        if (auto* surface = Find(id, rig->skeleton.joints.size())) surfaces.push_back(surface);
    if (surfaces.empty()) return std::nullopt;

    SagaEngine::Animation::PoseBuffer buffer;
    const auto poseAt = [&](float part)
        { SagaEngine::Animation::EvaluatePose(rig->skeleton, {&*clip, clip->duration * part}, buffer); };

    // A few moments of the clip say how much room it takes.
    auto clipPose = pose;
    clipPose.step = 0;
    if (measured_ != clipPose)
    {
        constexpr int kMoments = 4;
        constexpr auto kFar = std::numeric_limits<float>::max();
        room_ = {{{kFar, kFar, kFar}, {-kFar, -kFar, -kFar}}};
        for (int moment = 0; moment < kMoments; ++moment)
        {
            poseAt(static_cast<float>(moment) / kMoments);
            for (auto* surface : surfaces)
            {
                surface->Pose(buffer.skinMatrices);
                for (const auto& vertex : surface->posed.vertices)
                    for (std::size_t axis = 0; axis < 3; ++axis)
                    {
                        room_[0][axis] = std::min(room_[0][axis], vertex[axis]);
                        room_[1][axis] = std::max(room_[1][axis], vertex[axis]);
                    }
            }
        }
        measured_ = std::move(clipPose);
    }

    poseAt(static_cast<float>(pose.step) / static_cast<float>(pose.steps));
    std::vector<PictureObject> objects;
    for (auto* surface : surfaces)
    {
        surface->Pose(buffer.skinMatrices);
        objects.push_back({&surface->posed});
    }
    // Corners no triangle uses are never drawn, but the camera makes room for them.
    for (const auto& corner : room_)
        surfaces.front()->posed.vertices.push_back({corner[0], corner[1], corner[2], 0, 1, 0, 0, 0});
    PictureView view;
    view.size = size;
    auto picture = RenderPicture(objects, view);
    if (picture.rgba8.empty()) return std::nullopt;
    return picture;
}

} // namespace SagaEditor
