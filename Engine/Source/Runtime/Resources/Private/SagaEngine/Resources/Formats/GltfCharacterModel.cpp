// SPDX-License-Identifier: MPL-2.0
/// @file GltfCharacterModel.cpp
/// @brief Brings a GLB's animated character into the form a project keeps.

#include "SagaEngine/Resources/Formats/CharacterModel.h"

#include "GltfReader.h"
#include "SagaEngine/Math/Mat4.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
#include <string_view>
#include <utility>

namespace SagaEngine::Resources
{
namespace
{
using namespace Gltf;
using Animation::ChannelTarget;
using Math::Mat4;

constexpr std::size_t kNone = static_cast<std::size_t>(-1);
constexpr std::size_t kMaxSurfaces = 256;
constexpr float kCubicSamplesPerSecond = 30.0f;

/// A joint while the character is being read. There may be more of them than a
/// skeleton holds until the ones nothing follows are left out.
struct Slot
{
    std::string name;
    std::size_t parent = kNone;
    Math::Transform rest;
    Mat4 world;       ///< Where the file's default pose puts it.
    Mat4 inverseBind; ///< Only meaningful once bound.
    bool bound = false;
    bool used = false;
};

struct Influence
{
    std::array<std::size_t, 4> slots{};
    std::array<float, 4> weights{};
};

struct Piece
{
    StaticSurface surface;
    std::vector<Influence> influences;
};

Mat4 InverseOf(const Mat4& matrix, const char* problem)
{
    Mat4 inverse;
    if (!matrix.InverseChecked(inverse)) throw std::runtime_error(problem);
    return inverse;
}

bool NearlySame(const Mat4& a, const Mat4& b)
{
    for (int i = 0; i < 16; ++i)
        if (std::abs(a.data[i] - b.data[i]) > 2e-3f * (1.0f + std::abs(a.data[i]))) return false;
    return true;
}

/// Moves a surface into the character's space, normals and winding included.
void Place(StaticModel& model, const Mat4& matrix)
{
    const Math::Vec3 x{matrix.At(0, 0), matrix.At(1, 0), matrix.At(2, 0)};
    const Math::Vec3 y{matrix.At(0, 1), matrix.At(1, 1), matrix.At(2, 1)};
    const Math::Vec3 z{matrix.At(0, 2), matrix.At(1, 2), matrix.At(2, 2)};
    const float side = x.Dot(y.Cross(z)) < 0.0f ? -1.0f : 1.0f;
    // The cofactors turn normals as the inverse transpose does, at another length.
    const auto cx = y.Cross(z) * side, cy = z.Cross(x) * side, cz = x.Cross(y) * side;
    for (auto& vertex : model.vertices)
    {
        const auto at = matrix.TransformPoint({vertex[0], vertex[1], vertex[2]});
        const auto normal = (cx * vertex[3] + cy * vertex[4] + cz * vertex[5]).NormalizedOrZero(1e-20f);
        if (!std::isfinite(at.LengthSq())) throw std::runtime_error("the character is too large");
        vertex[0] = at.x; vertex[1] = at.y; vertex[2] = at.z;
        if (normal.LengthSq() > 0.0f) { vertex[3] = normal.x; vertex[4] = normal.y; vertex[5] = normal.z; }
    }
    if (side < 0.0f)
        for (std::size_t i = 0; i + 2 < model.indices.size(); i += 3)
            std::swap(model.indices[i + 1], model.indices[i + 2]);
}

/// The words of a clip's name: "Armature|RunFast_01" gives run, fast.
std::vector<std::string> Words(const std::string& name)
{
    std::vector<std::string> words(1);
    bool lower = false;
    for (const char character : name)
    {
        const bool upper = character >= 'A' && character <= 'Z';
        if (!upper && !(character >= 'a' && character <= 'z')) { words.emplace_back(); lower = false; continue; }
        if (upper && lower) words.emplace_back();
        lower = !upper;
        words.back().push_back(upper ? static_cast<char>(character - 'A' + 'a') : character);
    }
    return words;
}

bool AnyStartsWith(const std::vector<std::string>& words, std::initializer_list<std::string_view> starts)
{
    return std::any_of(words.begin(), words.end(), [&](const std::string& word)
        { return std::any_of(starts.begin(), starts.end(), [&](auto start) { return word.starts_with(start); }); });
}

/// glTF does not say whether a clip repeats. A known name decides first; then a
/// clip that ends in the pose it began with repeats. The project can change it.
bool ReadsAsLoop(const Animation::AnimationClip& clip, bool onlyClip)
{
    const auto words = Words(clip.name);
    if (AnyStartsWith(words, {"attack", "hit", "jump", "die", "death", "dead", "punch", "kick", "shoot", "throw",
                              "land", "slash", "cast", "react", "roll", "dodge", "open", "close"})) return false;
    if (onlyClip || AnyStartsWith(words, {"idle", "walk", "run", "jog", "sprint", "swim", "fly", "crawl", "climb",
                                          "strafe", "dance", "loop", "fall"})) return true;
    bool moves = false;
    for (const auto& channel : clip.channels)
    {
        if (channel.quatKeys.size() < 2) continue;
        moves = true;
        // Half of about five degrees, as the dot product sees it.
        if (std::abs(channel.quatKeys.front().value.Dot(channel.quatKeys.back().value)) < 0.99905f) return false;
    }
    return moves;
}

/// A track that holds one value keeps one key, and none when the rest pose
/// already has that value.
template <typename Key, typename Same>
bool Simplify(std::vector<Key>& keys, const decltype(Key::value)& rest, Same same)
{
    if (!std::all_of(keys.begin(), keys.end(), [&](const Key& key) { return same(key.value, keys.front().value); }))
        return true;
    keys.resize(1);
    return !same(keys.front().value, rest);
}

/// Cubic tracks become enough straight pieces to look the same.
void ReadCubicKeys(const Json& root, const Bytes& bin, const Json& sampler, Animation::AnimationChannel& channel,
                   float& duration, std::size_t& remaining)
{
    const bool rotation = channel.target == ChannelTarget::Rotation;
    const unsigned lanes = rotation ? 4 : 3;
    const auto times = ResolveAccessor(root, bin, sampler.at("input"), "SCALAR", 1, remaining);
    const auto values = ResolveAccessor(root, bin, sampler.at("output"), rotation ? "VEC4" : "VEC3", lanes,
                                        std::size_t{times.count} * 3, rotation ? Encoding::Rotation : Encoding::Float);
    if (values.count != std::size_t{times.count} * 3) throw std::runtime_error("animation key counts differ");
    const auto add = [&](float time, const std::array<float, 4>& v)
    {
        if (!remaining) throw std::runtime_error("too many animation keys");
        --remaining;
        if (rotation)
        {
            const Math::Quat turn{v[0], v[1], v[2], v[3]};
            if (!(turn.NormSq() > 1e-6f)) throw std::runtime_error("invalid cubic rotation");
            channel.quatKeys.push_back({time, turn.Normalized()});
        }
        else channel.vec3Keys.push_back({time, {v[0], v[1], v[2]}});
    };
    float previous = -1.0f;
    for (std::uint32_t k = 0; k < times.count; ++k)
    {
        const float time = times.Value(k, 0);
        if (time < 0.0f || time <= previous)
            throw std::runtime_error("animation times must be nonnegative and strictly increasing");
        // Each key holds its in-tangent, its value and its out-tangent.
        if (k > 0)
        {
            const float span = time - previous;
            const auto steps = static_cast<int>(std::clamp(std::ceil(span * kCubicSamplesPerSecond), 1.0f, 1024.0f));
            for (int step = 1; step < steps; ++step)
            {
                const float t = static_cast<float>(step) / static_cast<float>(steps), t2 = t * t, t3 = t2 * t;
                std::array<float, 4> v{};
                for (unsigned lane = 0; lane < lanes; ++lane)
                    v[lane] = (2 * t3 - 3 * t2 + 1) * values.Value(3 * k - 2, lane) +
                              (t3 - 2 * t2 + t) * span * values.Value(3 * k - 1, lane) +
                              (3 * t2 - 2 * t3) * values.Value(3 * k + 1, lane) +
                              (t3 - t2) * span * values.Value(3 * k, lane);
                add(previous + span * t, v);
            }
        }
        std::array<float, 4> v{};
        for (unsigned lane = 0; lane < lanes; ++lane) v[lane] = values.Value(3 * k + 1, lane);
        add(time, v);
        previous = time;
    }
    duration = std::max(duration, previous);
}

class CharacterReader
{
public:
    CharacterReader(const Json& root, const Bytes& bin, std::vector<std::string>* omissions)
        : root_(root), bin_(bin), omissions_(omissions), nodes_(ArrayField(root, "nodes")) {}

    /// False when the active scene shows no skinned mesh.
    bool Read(CharacterModel& result)
    {
        quantized_ = CheckExtensions(root_, omissions_);
        ReadNodes();
        if (std::none_of(meshNodes_.begin(), meshNodes_.end(), [&](auto id) { return nodes_[id].contains("skin"); }))
            return false;
        MakeSlots();
        // Skins first: a helmet follows a joint in the pose its skin gives it.
        for (const auto id : meshNodes_) if (nodes_[id].contains("skin")) ReadSkinned(id);
        for (const auto id : meshNodes_) if (!nodes_[id].contains("skin")) ReadRigid(id);
        const auto joints = WriteSkeleton(result);
        for (auto& piece : pieces_)
        {
            CharacterSurface surface{std::move(piece.surface), std::vector<SkinInfluence>(piece.influences.size())};
            for (std::size_t i = 0; i < piece.influences.size(); ++i)
            {
                surface.influences[i].weights = piece.influences[i].weights;
                for (std::size_t lane = 0; lane < 4; ++lane)
                    if (piece.influences[i].weights[lane] > 0.0f)
                        surface.influences[i].joints[lane] = joints[piece.influences[i].slots[lane]];
            }
            result.surfaces.push_back(std::move(surface));
        }
        ReadClips(result, joints);
        return true;
    }

private:
    struct Skin
    {
        std::vector<std::size_t> slots; ///< By the order of skin.joints.
        Mat4 place;                     ///< From the mesh's own space into the character's.
    };

    void Omit(const char* what)
    {
        if (!omissions_) throw std::runtime_error(what);
        if (std::find(omissions_->begin(), omissions_->end(), what) == omissions_->end())
            omissions_->emplace_back(what);
    }

    void ReadNodes()
    {
        parent_.assign(nodes_.size(), kNone);
        inScene_.assign(nodes_.size(), false);
        world_.resize(nodes_.size());
        slotOf_.assign(nodes_.size(), kNone);
        VisitNodes(root_, 128, [&](std::uint32_t id, std::optional<std::size_t> parent)
        {
            const auto& node = nodes_.at(id);
            if (!node.is_object()) throw std::runtime_error("invalid glTF node");
            if (parent) parent_[id] = order_[*parent];
            order_.push_back(id);
            inScene_[id] = true;
            const auto local = Mat4::FromTransform(LocalTransform(node));
            world_[id] = parent ? world_[parent_[id]] * local : local;
            if (node.contains("mesh")) meshNodes_.push_back(id);
        });
    }

    /// Joints, everything the clips move, and what stands above them.
    void MakeSlots()
    {
        std::vector<bool> needed(nodes_.size());
        for (const auto id : meshNodes_)
            if (nodes_[id].contains("skin"))
                for (const auto& joint : ArrayField(ArrayField(root_, "skins").at(Unsigned(nodes_[id]["skin"])), "joints"))
                    needed.at(Unsigned(joint)) = true;
        for (const auto& clip : ArrayField(root_, "animations"))
            for (const auto& channel : ArrayField(clip, "channels"))
                if (const auto node = TargetNode(channel); node != kNone) needed[node] = true;
        for (auto id = order_.rbegin(); id != order_.rend(); ++id)
            if (needed[*id] && parent_[*id] != kNone) needed[parent_[*id]] = true;
        for (const auto id : order_)
        {
            if (!needed[id]) continue;
            slotOf_[id] = slots_.size();
            slots_.push_back({Label(nodes_[id], "Node " + std::to_string(id + 1)),
                              parent_[id] == kNone ? kNone : slotOf_[parent_[id]],
                              LocalTransform(nodes_[id]), world_[id], {}, false, false});
        }
    }

    /// The node a channel moves, or none for morphs and nodes outside the scene.
    std::size_t TargetNode(const Json& channel) const
    {
        const auto& target = channel.at("target");
        if (!target.contains("node") || target.at("path") == "weights") return kNone;
        const auto node = Unsigned(target.at("node"));
        return inScene_.at(node) ? node : kNone;
    }

    /// The joint at `slot` with this inverse bind matrix. A joint that skins
    /// bind in different ways gets a twin that moves along with it.
    std::size_t Bind(std::size_t slot, const Mat4& inverseBind)
    {
        auto& joint = slots_[slot];
        if (!joint.bound)
        {
            joint.inverseBind = inverseBind;
            joint.bound = true;
            return slot;
        }
        if (NearlySame(joint.inverseBind, inverseBind)) return slot;
        for (std::size_t i = firstTwin_; i < slots_.size(); ++i)
            if (slots_[i].parent == slot && NearlySame(slots_[i].inverseBind, inverseBind)) return i;
        if (slots_.size() >= 4096) throw std::runtime_error("too many skin bindings");
        Slot twin{joint.name + " (skin)", slot, {}, joint.world, inverseBind, true, false};
        slots_.push_back(std::move(twin));
        return slots_.size() - 1;
    }

    const Skin& ReadSkin(std::uint32_t index)
    {
        if (const auto known = skins_.find(index); known != skins_.end()) return known->second;
        if (skins_.empty()) firstTwin_ = slots_.size();
        const auto& source = ArrayField(root_, "skins").at(index);
        const auto& joints = ArrayField(source, "joints");
        if (joints.empty() || joints.size() > 1024) throw std::runtime_error("invalid skin joint count");
        std::vector<Mat4> inverseBinds(joints.size());
        if (source.contains("inverseBindMatrices"))
        {
            const auto matrices = ResolveAccessor(root_, bin_, source.at("inverseBindMatrices"), "MAT4", 16, 65536);
            if (matrices.count < joints.size()) throw std::runtime_error("missing inverse bind matrices");
            for (std::uint32_t slot = 0; slot < joints.size(); ++slot)
            {
                auto& matrix = inverseBinds[slot];
                for (unsigned i = 0; i < 16; ++i) matrix.data[i] = matrices.Value(slot, i);
                if (std::abs(matrix.data[3]) + std::abs(matrix.data[7]) + std::abs(matrix.data[11]) > 1e-5f ||
                    std::abs(matrix.data[15] - 1.0f) > 1e-5f)
                    throw std::runtime_error("non-affine inverse bind matrix");
                matrix.data[3] = matrix.data[7] = matrix.data[11] = 0.0f;
                matrix.data[15] = 1.0f;
            }
        }
        Skin skin;
        std::vector<std::size_t> own;
        for (const auto& joint : joints)
        {
            const auto slot = slotOf_.at(Unsigned(joint));
            if (slot == kNone) throw std::runtime_error("a skin joint is outside the selected scene");
            own.push_back(slot);
        }
        // Exporters bind a skin in any space and size. Bring it into the scene's,
        // the way an earlier skin was when they share a joint.
        constexpr const char* flat = "a skin joint has no size";
        std::size_t shared = 0;
        while (shared < own.size() && !slots_[own[shared]].bound) ++shared;
        skin.place = shared < own.size()
            ? InverseOf(slots_[own[shared]].inverseBind, flat) * inverseBinds[shared]
            : slots_[own[0]].world * inverseBinds[0];
        const auto back = InverseOf(skin.place, flat);
        for (std::size_t i = 0; i < own.size(); ++i) skin.slots.push_back(Bind(own[i], inverseBinds[i] * back));
        return skins_.emplace(index, std::move(skin)).first->second;
    }

    std::vector<Influence> ReadInfluences(const Json& attributes, const Skin& skin)
    {
        std::vector<Influence> result;
        for (int set = 0; set < 2; ++set)
        {
            const auto joints = "JOINTS_" + std::to_string(set), weights = "WEIGHTS_" + std::to_string(set);
            if (!attributes.contains(joints) || !attributes.contains(weights))
            {
                if (set == 0) throw std::runtime_error("a skinned mesh has no joint weights");
                break;
            }
            const auto slots = ResolveAccessor(root_, bin_, attributes.at(joints), "VEC4", 4,
                                               StaticModel::kMaxVertices, Encoding::Joints);
            const auto amounts = ResolveAccessor(root_, bin_, attributes.at(weights), "VEC4", 4,
                                                 StaticModel::kMaxVertices, Encoding::Weights);
            if (set == 0) result.resize(slots.count);
            if (slots.count != result.size() || amounts.count != result.size())
                throw std::runtime_error("skin attribute counts differ");
            for (std::uint32_t i = 0; i < slots.count; ++i)
                for (unsigned lane = 0; lane < 4; ++lane)
                {
                    const auto weight = amounts.Value(i, lane);
                    if (!(weight > 0.0f)) continue;
                    const auto slot = static_cast<std::size_t>(slots.Value(i, lane));
                    if (slot >= skin.slots.size()) throw std::runtime_error("invalid joint index");
                    Add(result[i], skin.slots[slot], weight);
                }
        }
        for (auto& influence : result)
        {
            float sum = 0.0f;
            for (const auto weight : influence.weights) sum += weight;
            if (!(sum > 0.0f)) { influence = {{skin.slots[0]}, {1.0f}}; continue; }
            for (auto& weight : influence.weights) weight /= sum;
        }
        return result;
    }

    /// Keeps the four strongest joints, strongest first.
    void Add(Influence& influence, std::size_t slot, float weight)
    {
        for (std::size_t lane = 0; lane < 4; ++lane)
        {
            if (!(weight > influence.weights[lane])) continue;
            std::swap(weight, influence.weights[lane]);
            std::swap(slot, influence.slots[lane]);
        }
        if (weight > 0.0f) Omit("Each vertex follows its four strongest joints. Weaker ones are omitted.");
    }

    void ReadSkinned(std::uint32_t node)
    {
        const auto mesh = Unsigned(nodes_[node]["mesh"]), skinIndex = Unsigned(nodes_[node]["skin"]);
        if (!skinnedMeshes_.emplace(mesh, skinIndex).second) return;
        const auto& skin = ReadSkin(skinIndex);
        ForEachPrimitive(mesh, [&](const Json& primitive, Piece& piece, const std::vector<std::uint32_t>& sources)
        {
            const auto influences = ReadInfluences(primitive.at("attributes"), skin);
            for (const auto source : sources) piece.influences.push_back(influences.at(source));
            Place(piece.surface.model, skin.place);
        });
    }

    void ReadRigid(std::uint32_t node)
    {
        std::size_t holder = node;
        while (holder != kNone && slotOf_[holder] == kNone) holder = parent_[holder];
        std::size_t slot = holder == kNone ? kNone : slotOf_[holder];
        if (slot == kNone)
        {
            // Nothing moves this mesh: it stays where the file put it.
            if (still_ == kNone)
            {
                still_ = slots_.size();
                slots_.push_back({"Still", kNone, {}, {}, {}, true, false});
            }
            slot = still_;
        }
        const auto unplace = InverseOf(slots_[slot].world, "a mesh hangs on a joint without size");
        if (!slots_[slot].bound)
        {
            slots_[slot].inverseBind = unplace;
            slots_[slot].bound = true;
        }
        const auto place = InverseOf(slots_[slot].inverseBind, "a skin joint has no size") * unplace * world_[node];
        ForEachPrimitive(Unsigned(nodes_[node]["mesh"]),
            [&](const Json&, Piece& piece, const std::vector<std::uint32_t>& sources)
            {
                piece.influences.assign(sources.size(), {{slot}, {1.0f}});
                Place(piece.surface.model, place);
            });
    }

    template <typename Finish>
    void ForEachPrimitive(std::uint32_t meshIndex, Finish finish)
    {
        const auto& mesh = ArrayField(root_, "meshes").at(meshIndex);
        const auto meshName = Label(mesh, "Mesh " + std::to_string(meshIndex + 1));
        if (mesh.contains("weights")) Omit("Morph targets are omitted. The base shape is used.");
        const auto& primitives = ArrayField(mesh, "primitives");
        std::size_t number = 0;
        for (const auto& primitive : primitives)
        {
            const auto name = primitives.size() == 1 ? meshName : meshName + " " + std::to_string(++number);
            if (pieces_.size() == kMaxSurfaces) throw std::runtime_error("a GLB supports up to 256 unique surfaces");
            Piece piece;
            std::vector<std::uint32_t> sources;
            piece.surface = ReadSurface(root_, primitive, bin_, quantized_, name, omissions_, &sources);
            piece.surface.name = name;
            finish(primitive, piece, sources);
            vertices_ += piece.surface.model.vertices.size();
            indices_ += piece.surface.model.indices.size();
            imageBytes_ += piece.surface.model.albedoImage.size();
            if (vertices_ > 1048576 || indices_ > 6291456 || imageBytes_ > 32U * 1024U * 1024U)
                throw std::runtime_error("the combined geometry or textures are too large for one GLB");
            pieces_.push_back(std::move(piece));
        }
    }

    /// Writes the joints and returns each slot's joint.
    std::vector<std::uint8_t> WriteSkeleton(CharacterModel& result)
    {
        for (const auto& piece : pieces_)
            for (const auto& influence : piece.influences)
                for (std::size_t lane = 0; lane < 4; ++lane)
                    if (influence.weights[lane] > 0.0f) slots_[influence.slots[lane]].used = true;
        for (std::size_t i = slots_.size(); i-- > 0;)
            if (slots_[i].used && slots_[i].parent != kNone) slots_[slots_[i].parent].used = true;
        // Joints nothing follows, such as handles for an animator, only go when they do not fit.
        const bool all = slots_.size() <= Animation::kMaxBones;
        std::vector<std::uint8_t> joints(slots_.size(), Animation::kNoParent);
        auto& skeleton = result.rig.skeleton;
        for (std::size_t i = 0; i < slots_.size(); ++i)
        {
            const auto& slot = slots_[i];
            if (!all && !slot.used) continue;
            if (skeleton.joints.size() == Animation::kMaxBones)
                throw std::runtime_error("a character has at most 128 joints");
            joints[i] = static_cast<std::uint8_t>(skeleton.joints.size());
            auto& joint = skeleton.joints.emplace_back();
            joint.name = slot.name;
            if (slot.parent != kNone) joint.parent = joints[slot.parent];
            joint.restPosition = slot.rest.position;
            joint.restRotation = slot.rest.rotation;
            joint.restScale = slot.rest.scale;
            joint.inverseBindMatrix = slot.bound ? slot.inverseBind : slot.world.Inverse();
        }
        return joints;
    }

    void ReadClips(CharacterModel& result, const std::vector<std::uint8_t>& joints)
    {
        const auto& animations = ArrayField(root_, "animations");
        std::size_t remaining = CharacterModel::kMaxKeys;
        std::set<std::string> names;
        for (std::size_t i = 0; i < animations.size(); ++i)
        {
            if (result.rig.clips.size() == CharacterModel::kMaxClips)
            {
                Omit("A character keeps its first 256 animations.");
                break;
            }
            Animation::AnimationClip clip;
            if (!ReadClip(animations[i], result.rig.skeleton, joints, clip, remaining)) continue;
            // Blender names a clip after its armature too: "Armature|Run".
            auto name = Label(animations[i], "Animation " + std::to_string(i + 1));
            if (const auto bar = name.rfind('|'); bar != std::string::npos && bar + 1 < name.size())
                name = name.substr(bar + 1);
            clip.name = name;
            for (int copy = 2; !names.insert(clip.name).second; ++copy) clip.name = name + " " + std::to_string(copy);
            result.rig.clips.push_back(std::move(clip));
        }
        for (auto& clip : result.rig.clips) clip.looping = ReadsAsLoop(clip, result.rig.clips.size() == 1);
    }

    /// False for a clip that moves nothing of this character.
    bool ReadClip(const Json& source, const Animation::Skeleton& skeleton, const std::vector<std::uint8_t>& joints,
                  Animation::AnimationClip& clip, std::size_t& remaining)
    {
        const auto& samplers = ArrayField(source, "samplers");
        std::set<std::pair<std::uint8_t, ChannelTarget>> targets;
        for (const auto& input : ArrayField(source, "channels"))
        {
            const auto node = TargetNode(input);
            const auto joint = node == kNone ? Animation::kNoParent : joints[slotOf_[node]];
            if (input.at("target").value("path", "") == "weights")
                Omit("Morph targets are omitted. The base shape is used.");
            if (joint == Animation::kNoParent) continue;
            if (nodes_[node].contains("matrix")) throw std::runtime_error("animated glTF nodes must use TRS");
            Animation::AnimationChannel channel;
            channel.jointIndex = joint;
            const auto& path = input.at("target").at("path");
            if (path == "translation") channel.target = ChannelTarget::Position;
            else if (path == "rotation") channel.target = ChannelTarget::Rotation;
            else if (path == "scale") channel.target = ChannelTarget::Scale;
            else throw std::runtime_error("invalid skeletal animation target");
            if (!targets.emplace(joint, channel.target).second) throw std::runtime_error("duplicate animation channel");
            const auto& sampler = samplers.at(Unsigned(input.at("sampler")));
            if (sampler.value("interpolation", "LINEAR") == "CUBICSPLINE")
                ReadCubicKeys(root_, bin_, sampler, channel, clip.duration, remaining);
            else
                ReadKeys(root_, bin_, sampler, channel, clip.duration, remaining);
            clip.channels.push_back(std::move(channel));
        }
        if (clip.channels.empty()) return false;

        // A clip cut out of a longer timeline may begin late.
        float start = clip.duration;
        for (const auto& channel : clip.channels)
            start = std::min(start, channel.target == ChannelTarget::Rotation ? channel.quatKeys.front().time
                                                                              : channel.vec3Keys.front().time);
        clip.duration -= start;
        for (auto& channel : clip.channels)
        {
            for (auto& key : channel.vec3Keys) key.time -= start;
            for (auto& key : channel.quatKeys) key.time -= start;
        }
        std::vector<Animation::AnimationChannel> moving;
        for (auto& channel : clip.channels)
        {
            const auto& joint = skeleton.joints[channel.jointIndex];
            const bool moves = channel.target == ChannelTarget::Rotation
                ? Simplify(channel.quatKeys, joint.restRotation,
                    [](const Math::Quat& a, const Math::Quat& b) { return std::abs(a.Dot(b)) > 0.9999995f; })
                : Simplify(channel.vec3Keys,
                    channel.target == ChannelTarget::Position ? joint.restPosition : joint.restScale,
                    [](const Math::Vec3& a, const Math::Vec3& b)
                    { return (a - b).LengthSq() <= 1e-10f * (a.LengthSq() + 1e-6f); });
            if (moves) moving.push_back(std::move(channel));
        }
        clip.channels = std::move(moving);
        return true;
    }

    const Json& root_;
    const Bytes& bin_;
    std::vector<std::string>* omissions_;
    const Json& nodes_;
    bool quantized_ = false;
    std::vector<std::uint32_t> order_;     ///< Node ids, parents first.
    std::vector<std::size_t> parent_;      ///< By node id.
    std::vector<bool> inScene_;
    std::vector<Mat4> world_;
    std::vector<std::size_t> slotOf_;
    std::vector<std::uint32_t> meshNodes_;
    std::vector<Slot> slots_;
    std::size_t firstTwin_ = 0;
    std::size_t still_ = kNone;
    std::map<std::uint32_t, Skin> skins_;
    std::set<std::pair<std::uint32_t, std::uint32_t>> skinnedMeshes_;
    std::vector<Piece> pieces_;
    std::size_t vertices_ = 0, indices_ = 0, imageBytes_ = 0;
};
} // namespace

std::optional<CharacterModel> ImportGltfCharacterModel(const std::vector<std::uint8_t>& glb, std::string& problem,
                                                       std::vector<std::string>* omissions)
{
    problem.clear();
    if (omissions) omissions->clear();
    try
    {
        Gltf::Bytes bin;
        const auto root = Gltf::ReadGlb(glb, bin);
        const auto holds = [&](const char* key)
            { return root.contains(key) && root.at(key).is_array() && !root.at(key).empty(); };
        if (!holds("skins") || !holds("animations")) return std::nullopt;
        if (root.at("asset").at("version") != "2.0" || Gltf::ArrayField(root, "buffers").size() != 1)
            throw std::runtime_error("export a self-contained GLB 2.0 with one embedded buffer");
        CharacterModel model;
        if (!CharacterReader(root, bin, omissions).Read(model) || model.rig.clips.empty())
        {
            if (omissions) omissions->clear();
            return std::nullopt;
        }
        return model;
    }
    catch (const std::runtime_error& error)
    {
        problem = error.what();
    }
    catch (const std::exception&)
    {
        // A parser's own words may quote the file.
        problem = "the skin or animation data is damaged";
    }
    return std::nullopt;
}
} // namespace SagaEngine::Resources
