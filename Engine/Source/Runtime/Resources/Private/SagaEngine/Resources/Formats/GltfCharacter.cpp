// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Resources/Formats/GltfCharacter.h"

#include "Base64.h"
#include "GltfReader.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace SagaEngine::Resources
{
namespace Gltf
{
void ReadKeys(const Json& root, const Bytes& bin, const Json& sampler,
              Animation::AnimationChannel& channel, float& duration, std::size_t& remaining)
{
    const auto mode = sampler.value("interpolation", "LINEAR");
    if (mode != "LINEAR" && mode != "STEP")
        throw std::runtime_error("unsupported skeletal interpolation, export LINEAR or STEP");
    const bool rotation = channel.target == Animation::ChannelTarget::Rotation;
    const auto times = ResolveAccessor(root, bin, sampler.at("input"), "SCALAR", 1, remaining);
    const auto values = ResolveAccessor(root, bin, sampler.at("output"), rotation ? "VEC4" : "VEC3",
                                         rotation ? 4 : 3, times.count,
                                         rotation ? Encoding::Rotation : Encoding::Float);
    if (times.count != values.count) throw std::runtime_error("animation key counts differ");

    // The engine samples only linear tracks. Hold the old value through the
    // last representable float before each STEP transition.
    const auto addKey = [&](auto& keys, float time, const auto& value) {
        if (mode == "STEP" && !keys.empty())
        {
            const auto hold = std::nextafter(time, 0.f);
            if (hold > keys.back().time) keys.push_back({hold, keys.back().value});
        }
        keys.push_back({time, value});
    };
    const std::size_t count = mode == "STEP" ? 2 * times.count - 1 : times.count;
    if (count > remaining) throw std::runtime_error("too many animation keys");
    remaining -= count;
    if (rotation) channel.quatKeys.reserve(count);
    else channel.vec3Keys.reserve(count);
    // Rounding each component to a signed byte can change the squared
    // length by up to about 2/127. Normalize after checking that bound.
    const float tolerance = values.width == 1 ? 0.016f : 0.002f;
    float previous = -1;
    for (std::uint32_t i = 0; i < times.count; ++i)
    {
        const float time = times.Value(i, 0);
        if (time < 0 || time <= previous)
            throw std::runtime_error("animation times must be nonnegative and strictly increasing");
        previous = time;
        const Math::Vec3 v{values.Value(i, 0), values.Value(i, 1), values.Value(i, 2)};
        if (rotation)
            addKey(channel.quatKeys, time, UnitRotation({v.x, v.y, v.z, values.Value(i, 3)}, tolerance));
        else
            addKey(channel.vec3Keys, time, v);
    }
    duration = std::max(duration, previous);
}
} // namespace Gltf

namespace
{
using namespace Gltf;

Json ReadDocument(const Bytes& bytes, Bytes& bin)
{
    if (HasGlbHeader(bytes)) return ReadGlb(bytes, bin);

    if (bytes.empty() || bytes.size() > 32U * 1024U * 1024U ||
        std::find(bytes.begin(), bytes.end(), 0) != bytes.end())
        throw std::runtime_error("expected glTF JSON up to 32 MiB");
    auto root = Json::parse(bytes);
    auto& buffer = root.at("buffers").at(0);
    std::string_view uri = buffer.at("uri").get_ref<const std::string&>();
    constexpr std::string_view binary = "data:application/octet-stream;base64,";
    constexpr std::string_view gltf = "data:application/gltf-buffer;base64,";
    if (uri.starts_with(binary)) uri.remove_prefix(binary.size());
    else if (uri.starts_with(gltf)) uri.remove_prefix(gltf.size());
    else throw std::runtime_error("expected a base64 data URI, external glTF buffers are not opened");
    const auto length = Unsigned(buffer.at("byteLength"));
    if (!DecodeBuffer(uri, length, bin) || bin.size() != length)
        throw std::runtime_error("invalid embedded glTF buffer");
    buffer.erase("uri"); // The same accessor validation now applies as for a GLB BIN chunk.
    return root;
}

constexpr std::size_t kMaxPrimitives = 256;
using JointMap = std::vector<std::uint8_t>;

struct SkinBinding
{
    JointMap byNode; // glTF animation targets use node indices.
    JointMap bySlot; // JOINTS_0 and inverse bind matrices use skin.joints order.
    std::vector<std::uint32_t> meshes;
};

SkinBinding ReadSkeleton(const Json& root, const Bytes& bin, std::uint32_t skinIndex,
                         Animation::Skeleton& skeleton)
{
    const auto& skin = ArrayField(root, "skins").at(skinIndex);
    const auto& joints = ArrayField(skin, "joints");
    const auto& nodes = ArrayField(root, "nodes");
    if (joints.empty() || joints.size() > Animation::kMaxBones)
        throw std::runtime_error("invalid skin joint count");

    SkinBinding binding;
    binding.byNode.assign(nodes.size(), Animation::kNoParent);
    std::vector<bool> needed(nodes.size());
    for (const auto& joint : joints)
    {
        const auto id = Unsigned(joint);
        if (needed.at(id)) throw std::runtime_error("duplicate skin joint");
        needed[id] = true;
    }

    // Preserve transform-only ancestors as joints too. An animated armature
    // or intermediate pivot cannot be baked into a child's rest transform.
    struct Node { std::uint32_t id; std::optional<std::size_t> parent; };
    std::vector<Node> order;
    VisitNodes(root, Animation::kMaxBones, [&](std::uint32_t id, std::optional<std::size_t> parent) {
        order.push_back({id, parent});
        const auto& node = nodes.at(id);
        if (!node.is_object()) throw std::runtime_error("invalid glTF node");
        if (node.contains("skin") && Unsigned(node.at("skin")) == skinIndex)
        {
            const auto mesh = Unsigned(node.at("mesh"));
            if (std::find(binding.meshes.begin(), binding.meshes.end(), mesh) == binding.meshes.end())
            {
                if (binding.meshes.size() == kMaxPrimitives)
                    throw std::runtime_error("too many skinned meshes");
                binding.meshes.push_back(mesh);
            }
        }
    });
    if (binding.meshes.empty()) throw std::runtime_error("skin has no mesh in the selected scene");
    for (auto it = order.rbegin(); it != order.rend(); ++it)
        if (needed[it->id] && it->parent) needed[order[*it->parent].id] = true;

    skeleton.name = Label(skin, "Skin " + std::to_string(skinIndex + 1));
    for (const auto& [id, parent] : order)
    {
        if (!needed[id]) continue;
        if (skeleton.joints.size() >= Animation::kMaxBones)
            throw std::runtime_error("skin and its ancestors exceed the joint limit");
        if (!parent && !skeleton.joints.empty())
            throw std::runtime_error("skin joints require a common root");
        const auto& node = nodes.at(id);
        const auto local = LocalTransform(node);
        binding.byNode[id] = static_cast<std::uint8_t>(skeleton.joints.size());
        auto& joint = skeleton.joints.emplace_back();
        joint.name = Label(node, "Node " + std::to_string(id + 1));
        if (parent) joint.parent = binding.byNode[order[*parent].id];
        joint.restPosition = local.position;
        joint.restRotation = local.rotation;
        joint.restScale = local.scale;
    }

    const auto rootJoint = skin.contains("skeleton")
        ? binding.byNode.at(Unsigned(skin.at("skeleton"))) : 0;
    Accessor matrices{};
    if (skin.contains("inverseBindMatrices"))
    {
        matrices = ResolveAccessor(root, bin, skin.at("inverseBindMatrices"), "MAT4", 16, UINT32_MAX);
        if (matrices.count < joints.size()) throw std::runtime_error("missing inverse bind matrices");
    }
    for (const auto& joint : joints)
    {
        const auto index = binding.byNode[Unsigned(joint)];
        if (index == Animation::kNoParent) throw std::runtime_error("joint outside the selected scene");
        auto ancestor = index;
        while (ancestor != Animation::kNoParent && ancestor != rootJoint)
            ancestor = skeleton.joints[ancestor].parent;
        if (ancestor == Animation::kNoParent) throw std::runtime_error("invalid skin skeleton root");

        // Both glTF and Math::Mat4 are column-major. Omitted matrices mean identity.
        if (matrices.data)
        {
            const auto slot = static_cast<std::uint32_t>(binding.bySlot.size());
            auto& matrix = skeleton.joints[index].inverseBindMatrix;
            for (unsigned i = 0; i < 16; ++i) matrix.data[i] = matrices.Value(slot, i);
            if (matrix.data[3] || matrix.data[7] || matrix.data[11] || matrix.data[15] != 1.f)
                throw std::runtime_error("non-affine inverse bind matrix");
        }
        binding.bySlot.push_back(index);
    }
    return binding;
}

void ReadInfluences(const Json& root, const Bytes& bin, const Json& attributes,
                    const JointMap& bySlot, std::vector<Render::MeshVertex>& vertices)
{
    if (attributes.contains("JOINTS_1") || attributes.contains("WEIGHTS_1"))
        throw std::runtime_error("export at most four joint influences per vertex");
    const auto joints = ResolveAccessor(root, bin, attributes.at("JOINTS_0"), "VEC4", 4,
                                        vertices.size(), Encoding::Joints);
    const auto weights = ResolveAccessor(root, bin, attributes.at("WEIGHTS_0"), "VEC4", 4,
                                         vertices.size(), Encoding::Weights);
    if (joints.count != vertices.size() || weights.count != vertices.size())
        throw std::runtime_error("skin attribute counts differ from POSITION");

    for (std::uint32_t i = 0; i < joints.count; ++i)
    {
        auto& vertex = vertices[i];
        unsigned lane = 0;
        float sum = 0;
        for (unsigned j = 0; j < 4; ++j)
        {
            const auto slot = static_cast<std::uint32_t>(joints.Value(i, j));
            const auto weight = weights.Value(i, j);
            if (slot >= bySlot.size() || weight < 0 || weight > 1)
                throw std::runtime_error("invalid joint index or weight");
            // MeshVertex reserves a zero first weight for unskinned vertices.
            if (weight == 0) continue;
            vertex.boneIndices[lane] = bySlot[slot];
            vertex.boneWeights[lane++] = weight;
            sum += weight;
        }
        if (sum == 0) throw std::runtime_error("vertex has no joint influence");
        for (auto& weight : vertex.boneWeights) weight /= sum;
    }
}

void ReadMeshes(const Json& root, const Bytes& bin, const SkinBinding& binding, bool quantized,
                Render::SkinnedModel& model)
{
    std::size_t vertices = 0, indices = 0;
    const auto& meshes = ArrayField(root, "meshes");
    for (const auto id : binding.meshes)
    {
        const auto& mesh = meshes.at(id);
        const auto& primitives = ArrayField(mesh, "primitives");
        if (primitives.empty() || primitives.size() > kMaxPrimitives - model.primitives.size())
            throw std::runtime_error("invalid number of skinned primitives");
        for (const auto& primitive : primitives)
        {
            auto asset = ReadGeometry(root, primitive, bin, quantized);
            auto& lod = asset.lods[0];
            vertices += lod.vertices.size();
            indices += lod.indices.size();
            if (vertices > Render::kMaxMeshVerticesPerLod || indices > Render::kMaxMeshIndicesPerLod)
                throw std::runtime_error("combined skinned geometry exceeds the mesh limit");
            ReadInfluences(root, bin, primitive.at("attributes"), binding.bySlot, lod.vertices);
            asset.debugName = Label(mesh, "Mesh " + std::to_string(id + 1));
            asset.isStatic = false;
            model.primitives.push_back(std::move(asset));
        }
    }
}

void ReadClips(const Json& root, const Bytes& bin, const JointMap& byNode,
               std::vector<Animation::AnimationClip>& clips)
{
    if (!root.contains("animations")) return;
    const auto& animations = ArrayField(root, "animations");
    // Reusing a large sampler across many channels must not expand without bound.
    std::size_t remaining = 1'048'576;
    for (std::size_t i = 0; i < animations.size(); ++i)
    {
        const auto& source = animations.at(i);
        const auto& samplers = ArrayField(source, "samplers");
        const auto& channels = ArrayField(source, "channels");
        if (samplers.empty() || channels.empty()) throw std::runtime_error("empty animation");
        Animation::AnimationClip clip;
        clip.name = Label(source, "Animation " + std::to_string(i + 1));
        std::set<std::pair<std::uint8_t, Animation::ChannelTarget>> targets;
        for (const auto& input : channels)
        {
            const auto& target = input.at("target");
            const auto node = Unsigned(target.at("node"));
            const auto joint = byNode.at(node);
            const auto& path = target.at("path");
            if (joint == Animation::kNoParent || path == "weights") continue;
            if (root.at("nodes").at(node).contains("matrix"))
                throw std::runtime_error("animated glTF nodes must use TRS");

            auto& channel = clip.channels.emplace_back();
            channel.jointIndex = joint;
            if (path == "translation") channel.target = Animation::ChannelTarget::Position;
            else if (path == "rotation") channel.target = Animation::ChannelTarget::Rotation;
            else if (path == "scale") channel.target = Animation::ChannelTarget::Scale;
            else throw std::runtime_error("invalid skeletal animation target");
            if (!targets.emplace(joint, channel.target).second)
                throw std::runtime_error("duplicate animation channel");
            ReadKeys(root, bin, samplers.at(Unsigned(input.at("sampler"))), channel, clip.duration, remaining);
        }
        if (!clip.channels.empty()) clips.push_back(std::move(clip));
    }
}
} // namespace

std::optional<Render::SkinnedModel>
ImportGltfCharacter(const std::vector<std::uint8_t>& bytes, std::string& problem, std::uint32_t skinIndex)
{
    problem.clear();
    try
    {
        Gltf::Bytes bin;
        const auto root = ReadDocument(bytes, bin);
        if (root.at("asset").at("version") != "2.0" || Gltf::ArrayField(root, "buffers").size() != 1)
            throw std::runtime_error("expected glTF 2.0 with one embedded buffer");
        std::vector<std::string> materialOmissions;
        const bool quantized = Gltf::CheckExtensions(root, &materialOmissions);
        Render::SkinnedModel model;
        const auto binding = ReadSkeleton(root, bin, skinIndex, model.skeleton);
        ReadMeshes(root, bin, binding, quantized, model);
        ReadClips(root, bin, binding.byNode, model.clips);
        return model;
    }
    catch (const std::exception& error)
    {
        problem = std::string("ImportGltfCharacter: ") + error.what();
        return std::nullopt;
    }
}
} // namespace SagaEngine::Resources
