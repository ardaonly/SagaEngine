// SPDX-License-Identifier: MPL-2.0
/// @file CharacterRig.cpp
/// @brief The project and package text of a character's joints, clips and influences.

#include "SagaEngine/Resources/Formats/CharacterModel.h"

#include "Base64.h"
#include "SagaEngine/Resources/Formats/LittleEndian.h"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <bit>
#include <cmath>
#include <set>
#include <stdexcept>
#include <utility>

namespace SagaEngine::Resources
{
namespace
{
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;
using Animation::ChannelTarget;

constexpr std::size_t kRestLanes = 10; ///< Position, rotation, scale.
constexpr std::size_t kBindLanes = 12; ///< The matrix's columns without its last row.
constexpr std::size_t kMaxChannels = std::size_t{Animation::kMaxBones} * 3;
constexpr double kMicrosPerSecond = 1'000'000.0;
constexpr std::int64_t kMaxDurationMicros = 3'600'000'000;
constexpr const char* kTargetNames[] = {"position", "rotation", "scale"};

std::string ToBase64(const Bytes& bytes)
{
    std::string text(4 * ((bytes.size() + 2) / 3) + 1, '\0'); // EVP writes a trailing NUL.
    const int count = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(text.data()), bytes.data(),
                                      static_cast<int>(bytes.size()));
    text.resize(static_cast<std::size_t>(count));
    return text;
}

void Append(Bytes& bytes, float value)
{
    const auto word = std::bit_cast<std::uint32_t>(value);
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<std::uint8_t>(word >> shift));
}

std::string PackFloats(const std::vector<float>& values)
{
    Bytes bytes;
    bytes.reserve(values.size() * sizeof(float));
    for (const float value : values) Append(bytes, value);
    return ToBase64(bytes);
}

std::vector<float> UnpackFloats(std::string_view text, std::size_t maxCount)
{
    Bytes bytes;
    if (!DecodeBuffer(text, maxCount * sizeof(float), bytes) || bytes.size() % sizeof(float))
        throw std::runtime_error("invalid packed numbers");
    std::vector<float> values(bytes.size() / sizeof(float));
    for (std::size_t i = 0; i < values.size(); ++i)
    {
        values[i] = ReadLeFloat(bytes.data() + i * sizeof(float));
        if (!std::isfinite(values[i])) throw std::runtime_error("packed numbers must be finite");
    }
    return values;
}

const std::string& Text(const Json& value, const char* key) { return value.at(key).get_ref<const std::string&>(); }

Json EncodeChannel(const Animation::AnimationChannel& channel)
{
    std::vector<float> times, values;
    for (const auto& key : channel.vec3Keys)
    {
        times.push_back(key.time);
        values.insert(values.end(), {key.value.x, key.value.y, key.value.z});
    }
    for (const auto& key : channel.quatKeys)
    {
        times.push_back(key.time);
        values.insert(values.end(), {key.value.x, key.value.y, key.value.z, key.value.w});
    }
    return {{"joint", channel.jointIndex},
            {"target", kTargetNames[static_cast<std::size_t>(channel.target)]},
            {"timesF32", PackFloats(times)}, {"valuesF32", PackFloats(values)}};
}

Math::Quat UnitQuat(const float* lanes)
{
    const Math::Quat turn{lanes[0], lanes[1], lanes[2], lanes[3]};
    if (std::abs(turn.NormSq() - 1.0f) > 0.02f) throw std::runtime_error("rotations must have unit length");
    return turn.Normalized();
}

Animation::AnimationChannel DecodeChannel(const Json& source, std::size_t jointCount, float duration,
                                          std::size_t& remaining)
{
    Animation::AnimationChannel channel;
    const auto joint = source.at("joint").get<std::uint32_t>();
    if (joint >= jointCount) throw std::runtime_error("a channel moves a missing joint");
    channel.jointIndex = static_cast<std::uint8_t>(joint);
    const auto& target = Text(source, "target");
    if (target == kTargetNames[0]) channel.target = ChannelTarget::Position;
    else if (target == kTargetNames[1]) channel.target = ChannelTarget::Rotation;
    else if (target == kTargetNames[2]) channel.target = ChannelTarget::Scale;
    else throw std::runtime_error("unknown channel target");

    const bool rotation = channel.target == ChannelTarget::Rotation;
    const std::size_t lanes = rotation ? 4 : 3;
    const auto times = UnpackFloats(Text(source, "timesF32"), remaining);
    const auto values = UnpackFloats(Text(source, "valuesF32"), remaining * lanes);
    if (values.size() != times.size() * lanes) throw std::runtime_error("channel keys differ in number");
    remaining -= times.size();
    float previous = 0.0f;
    for (std::size_t i = 0; i < times.size(); ++i)
    {
        // The duration is kept to the microsecond, so the last key may pass it slightly.
        if (times[i] < previous || times[i] > duration + 0.001f) throw std::runtime_error("channel keys out of order");
        previous = times[i];
        const auto* lane = values.data() + i * lanes;
        if (rotation) channel.quatKeys.push_back({times[i], UnitQuat(lane)});
        else channel.vec3Keys.push_back({times[i], {lane[0], lane[1], lane[2]}});
    }
    return channel;
}

CharacterRig ReadRig(const Json& source)
{
    CharacterRig rig;
    const auto& joints = source.at("joints");
    if (!joints.is_array() || joints.empty() || joints.size() > Animation::kMaxBones)
        throw std::runtime_error("a rig has 1 to 128 joints");
    const auto count = joints.size();
    const auto rest = UnpackFloats(Text(source, "restF32"), count * kRestLanes);
    const auto bind = UnpackFloats(Text(source, "inverseBindF32"), count * kBindLanes);
    if (rest.size() != count * kRestLanes || bind.size() != count * kBindLanes)
        throw std::runtime_error("joint transforms are missing");
    for (std::size_t i = 0; i < count; ++i)
    {
        auto& joint = rig.skeleton.joints.emplace_back();
        joint.name = Text(joints[i], "name");
        const auto parent = joints[i].at("parent").get<std::int64_t>();
        if (parent < -1 || parent >= static_cast<std::int64_t>(i))
            throw std::runtime_error("a joint comes after its parent");
        if (parent >= 0) joint.parent = static_cast<std::uint8_t>(parent);
        const auto* lane = rest.data() + i * kRestLanes;
        joint.restPosition = {lane[0], lane[1], lane[2]};
        joint.restRotation = UnitQuat(lane + 3);
        joint.restScale = {lane[7], lane[8], lane[9]};
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 3; ++row)
                joint.inverseBindMatrix.At(row, column) =
                    bind[i * kBindLanes + static_cast<std::size_t>(column * 3 + row)];
    }

    const auto& clips = source.at("clips");
    if (!clips.is_array() || clips.size() > CharacterModel::kMaxClips) throw std::runtime_error("too many clips");
    std::size_t remaining = CharacterModel::kMaxKeys;
    std::set<std::string> names;
    for (const auto& from : clips)
    {
        auto& clip = rig.clips.emplace_back();
        clip.name = Text(from, "name");
        if (clip.name.empty() || !names.insert(clip.name).second)
            throw std::runtime_error("every clip needs a name of its own");
        const auto micros = from.at("durationMicros").get<std::int64_t>();
        if (micros < 0 || micros > kMaxDurationMicros) throw std::runtime_error("invalid clip length");
        clip.duration = static_cast<float>(static_cast<double>(micros) / kMicrosPerSecond);
        clip.looping = from.at("loop").get<bool>();
        const auto& channels = from.at("channels");
        if (!channels.is_array() || channels.size() > kMaxChannels) throw std::runtime_error("too many channels");
        for (const auto& channel : channels)
            clip.channels.push_back(DecodeChannel(channel, count, clip.duration, remaining));
    }
    return rig;
}
} // namespace

std::string EncodeCharacterRig(const CharacterRig& rig)
{
    Json joints = Json::array(), clips = Json::array();
    std::vector<float> rest, bind;
    for (const auto& joint : rig.skeleton.joints)
    {
        joints.push_back({{"name", joint.name},
                          {"parent", joint.parent == Animation::kNoParent ? -1 : int{joint.parent}}});
        const auto& p = joint.restPosition;
        const auto& q = joint.restRotation;
        const auto& s = joint.restScale;
        rest.insert(rest.end(), {p.x, p.y, p.z, q.x, q.y, q.z, q.w, s.x, s.y, s.z});
        for (int column = 0; column < 4; ++column)
            for (int row = 0; row < 3; ++row) bind.push_back(joint.inverseBindMatrix.At(row, column));
    }
    for (const auto& clip : rig.clips)
    {
        Json channels = Json::array();
        for (const auto& channel : clip.channels) channels.push_back(EncodeChannel(channel));
        clips.push_back({{"name", clip.name}, {"loop", clip.looping},
                         {"durationMicros", std::llround(double{clip.duration} * kMicrosPerSecond)},
                         {"channels", std::move(channels)}});
    }
    return Json{{"joints", std::move(joints)}, {"restF32", PackFloats(rest)},
                {"inverseBindF32", PackFloats(bind)}, {"clips", std::move(clips)}}.dump();
}

std::optional<CharacterRig> DecodeCharacterRig(std::string_view json)
{
    try
    {
        return ReadRig(Json::parse(json));
    }
    catch (const std::exception&)
    {
        return std::nullopt;
    }
}

EncodedSkin EncodeSkin(const std::vector<SkinInfluence>& influences)
{
    Bytes joints;
    std::vector<float> weights;
    for (const auto& influence : influences)
    {
        joints.insert(joints.end(), influence.joints.begin(), influence.joints.end());
        weights.insert(weights.end(), influence.weights.begin(), influence.weights.end());
    }
    return {ToBase64(joints), PackFloats(weights)};
}

std::vector<SkinInfluence> DecodeSkin(std::string_view jointsU8, std::string_view weightsF32, std::size_t vertexCount)
{
    Bytes joints, weights;
    if (!vertexCount || vertexCount > StaticModel::kMaxVertices ||
        !DecodeBuffer(jointsU8, vertexCount * 4, joints) || joints.size() != vertexCount * 4 ||
        !DecodeBuffer(weightsF32, vertexCount * 4 * sizeof(float), weights) ||
        weights.size() != vertexCount * 4 * sizeof(float))
        return {};
    std::vector<SkinInfluence> result(vertexCount);
    for (std::size_t i = 0; i < vertexCount; ++i)
    {
        float sum = 0.0f;
        for (std::size_t lane = 0; lane < 4; ++lane)
        {
            const auto joint = joints[i * 4 + lane];
            const auto weight = ReadLeFloat(weights.data() + (i * 4 + lane) * sizeof(float));
            if (joint >= Animation::kMaxBones || !(weight >= 0.0f && weight <= 1.0f)) return {};
            result[i].joints[lane] = joint;
            result[i].weights[lane] = weight;
            sum += weight;
        }
        if (!(result[i].weights[0] > 0.0f) || std::abs(sum - 1.0f) > 0.01f) return {};
    }
    return result;
}
} // namespace SagaEngine::Resources
