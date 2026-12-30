// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Resources/Formats/GltfCharacter.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"
#include "SagaEngine/Resources/Formats/GltfMeshImporter.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <bit>
#include <initializer_list>
#include <limits>

namespace
{
using namespace SagaEngine;
using Resources::ImportGltfCharacter;
using Bytes = std::vector<std::uint8_t>;
using Json = nlohmann::json;

void Word(Bytes& bytes, std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

// The armature is not a skin joint. The child precedes its parent in both
// nodes and skin.joints. The mesh node's translation must not be baked in.
struct Rig
{
    Json doc = Json::parse(R"({
        "asset":{"version":"2.0"}, "scenes":[{"nodes":[0,3,4]}],
        "nodes":[{"mesh":0,"skin":0,"translation":[99,0,0]},
                 {"name":"Tip","translation":[0,1,0]},
                 {"name":"Hip","children":[1],"translation":[0,1,0]},
                 {"children":[2],"matrix":[1,0,0,0, 0,1,0,0, 0,0,1,0, 2,0,0,1]}, {}],
        "skins":[{"name":"Hero","skeleton":2,"joints":[1,2],"inverseBindMatrices":3}],
        "meshes":[{"primitives":[{"attributes":{"POSITION":0,"JOINTS_0":1,"WEIGHTS_0":2}}]}],
        "buffers":[{"byteLength":264}],
        "bufferViews":[{"buffer":0,"byteLength":36},
            {"buffer":0,"byteOffset":36,"byteLength":36,"byteStride":12},
            {"buffer":0,"byteOffset":72,"byteLength":128},
            {"buffer":0,"byteOffset":200,"byteLength":8},
            {"buffer":0,"byteOffset":208,"byteLength":24},
            {"buffer":0,"byteOffset":232,"byteLength":32}],
        "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":3},
            {"bufferView":1,"componentType":5123,"type":"VEC4","count":3},
            {"bufferView":1,"byteOffset":8,"componentType":5121,"normalized":true,"type":"VEC4","count":3},
            {"bufferView":2,"componentType":5126,"type":"MAT4","count":2},
            {"bufferView":3,"componentType":5126,"type":"SCALAR","count":2},
            {"bufferView":4,"componentType":5126,"type":"VEC3","count":2},
            {"bufferView":5,"componentType":5126,"type":"VEC4","count":2}],
        "animations":[
            {"name":"Walk","samplers":[{"input":4,"output":5},{"input":4,"output":6}],
             "channels":[{"sampler":0,"target":{"node":2,"path":"translation"}},
                         {"sampler":1,"target":{"node":1,"path":"rotation"}}]},
            {"name":"Run","samplers":[{"input":4,"output":5,"interpolation":"STEP"}],
             "channels":[{"sampler":0,"target":{"node":1,"path":"scale"}}]},
            {"name":"Idle","samplers":[{"input":4,"output":6,"interpolation":"LINEAR"}],
             "channels":[{"sampler":0,"target":{"node":2,"path":"rotation"}}]}]
    })");

    Bytes Glb(float end = 2, std::uint32_t weights = 0x003fbd00, std::uint32_t joints = 0x00010000) const
    {
        auto text = doc.dump();
        while (text.size() % 4) text.push_back(' ');
        Bytes bytes;
        Word(bytes, 0x46546C67); Word(bytes, 2); Word(bytes, static_cast<std::uint32_t>(28 + text.size() + 264));
        Word(bytes, static_cast<std::uint32_t>(text.size())); Word(bytes, 0x4e4f534a);
        bytes.insert(bytes.end(), text.begin(), text.end());
        Word(bytes, 264); Word(bytes, 0x004e4942);
        const auto floats = [&](std::initializer_list<float> values) {
            for (float v : values) Word(bytes, std::bit_cast<std::uint32_t>(v));
        };
        floats({0,0,0, 1,0,0, 0,1,0});
        for (int i = 0; i < 3; ++i)
        {
            Word(bytes, joints); Word(bytes, 0); Word(bytes, weights);
        }
        for (float y : {-2.f, -1.f})
            floats({1,0,0,0, 0,1,0,0, 0,0,1,0, -2,y,0,1});
        floats({0,end});
        floats({1,1,1, 3,1,1});
        floats({0,0,0,1, 0,0,1,0});
        return bytes;
    }
};

TEST(GltfCharacterTests, RemapsBindingsAndClipsAndPreservesAncestors)
{
    std::string error = "previous error";
    const auto model = ImportGltfCharacter(Rig{}.Glb(), error);
    ASSERT_TRUE(model) << error;
    EXPECT_TRUE(error.empty());
    const auto& skeleton = model->skeleton;
    ASSERT_EQ(skeleton.joints.size(), 3u);
    EXPECT_EQ(skeleton.name, "Hero");
    EXPECT_EQ(skeleton.joints[0].parent, Animation::kNoParent);
    EXPECT_EQ(skeleton.joints[1].parent, 0);
    EXPECT_EQ(skeleton.joints[2].parent, 1);
    EXPECT_EQ(skeleton.joints[2].name, "Tip");
    Math::Mat4 world[3];
    skeleton.ComputeRestPose(world);
    for (int i : {1,2})
    {
        const auto bind = world[i] * skeleton.joints[i].inverseBindMatrix;
        for (int j = 0; j < 16; ++j) EXPECT_FLOAT_EQ(bind.data[j], Math::Mat4{}.data[j]);
    }

    ASSERT_EQ(model->primitives.size(), 1u);
    EXPECT_FALSE(model->primitives[0].isStatic);
    const auto& vertices = model->primitives[0].lods[0].vertices;
    ASSERT_EQ(vertices.size(), 3u);
    EXPECT_EQ(vertices[0].position.x, 0);
    for (const auto& v : vertices)
    {
        EXPECT_EQ(v.boneIndices[0], 1);
        EXPECT_EQ(v.boneIndices[1], 2);
        EXPECT_FLOAT_EQ(v.boneWeights[0], 0.75f);
        EXPECT_FLOAT_EQ(v.boneWeights[1], 0.25f);
    }

    const auto& clips = model->clips;
    ASSERT_EQ(clips.size(), 3u);
    EXPECT_EQ(clips[0].name, "Walk");
    EXPECT_EQ(clips[0].duration, 2);
    ASSERT_EQ(clips[0].channels.size(), 2u);
    const auto& hip = clips[0].channels[0];
    const auto& tip = clips[0].channels[1];
    EXPECT_EQ(hip.jointIndex, 1);
    EXPECT_EQ(hip.target, Animation::ChannelTarget::Position);
    EXPECT_EQ(Animation::SampleVec3(hip.vec3Keys, 1).x, 2);
    EXPECT_EQ(tip.jointIndex, 2);
    EXPECT_EQ(tip.target, Animation::ChannelTarget::Rotation);
    ASSERT_EQ(tip.quatKeys.size(), 2u);
    EXPECT_FLOAT_EQ(tip.quatKeys[1].value.z, 1);
    EXPECT_EQ(clips[1].name, "Run");
    const auto& scale = clips[1].channels.at(0);
    EXPECT_EQ(scale.target, Animation::ChannelTarget::Scale);
    EXPECT_EQ(Animation::SampleVec3(scale.vec3Keys, 1.99f).x, 1);
    EXPECT_EQ(Animation::SampleVec3(scale.vec3Keys, 2).x, 3);
    EXPECT_EQ(clips[2].name, "Idle");
    EXPECT_EQ(clips[2].channels.at(0).jointIndex, 1);
}

TEST(GltfCharacterTests, SelectsSkinAndImportsEachBoundPrimitiveOnce)
{
    Rig rig;
    rig.doc["skins"].push_back(rig.doc["skins"][0]);
    rig.doc["nodes"][0]["skin"] = 1;
    rig.doc["nodes"][4] = rig.doc["nodes"][0];
    auto& primitives = rig.doc["meshes"][0]["primitives"];
    primitives.push_back(primitives[0]);
    rig.doc["skins"][1].erase("inverseBindMatrices");
    rig.doc.erase("animations");
    std::string error;
    EXPECT_FALSE(ImportGltfCharacter(rig.Glb(), error));
    const auto model = ImportGltfCharacter(rig.Glb(), error, 1);
    ASSERT_TRUE(model) << error;
    EXPECT_EQ(model->primitives.size(), 2u);
    EXPECT_TRUE(model->clips.empty());
    EXPECT_EQ(model->skeleton.joints.at(2).inverseBindMatrix.data[13], 0);
}

TEST(GltfCharacterTests, HandlesAnimatedPivotAndIgnoresChannelsOutsideTheRig)
{
    Rig rig;
    rig.doc.erase("scenes");
    rig.doc["nodes"][3].erase("matrix");
    auto& animations = rig.doc["animations"];
    animations[0].erase("name");
    animations[0]["channels"][0]["target"]["node"] = 3;
    animations[1]["channels"][0]["target"]["node"] = 4;
    std::string error;
    const auto model = ImportGltfCharacter(rig.Glb(), error);
    ASSERT_TRUE(model) << error;
    ASSERT_EQ(model->clips.size(), 2u);
    EXPECT_EQ(model->clips[0].name, "Animation 1");
    EXPECT_EQ(model->clips[0].channels.at(0).jointIndex, 0u);
    EXPECT_EQ(model->clips[1].name, "Idle");
}

TEST(GltfCharacterTests, ReadsEmbeddedGltfWithoutOpeningExternalUris)
{
    Rig rig;
    auto& doc = rig.doc;
    doc.erase("animations");
    doc["skins"][0].erase("inverseBindMatrices");
    doc["accessors"].get_ref<Json::array_t&>().resize(3);
    doc["bufferViews"].get_ref<Json::array_t&>().resize(2);
    doc["accessors"][1]["componentType"] = 5121;
    doc["accessors"][2]["componentType"] = 5123;
    doc["accessors"][2]["byteOffset"] = 4;
    // Triangle, then three interleaved UBYTE joint / normalized USHORT weight pairs.
    doc["buffers"][0] = {{"byteLength", 72}, {"uri", "data:application/gltf-buffer;base64,"
        "AAAAAAAAAAAAAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAEAAAAA//8AAAAAAAEAAAAA//8AAAAAAAEAAAAA//8AAAAA"}};
    std::string error;
    const auto read = [&] {
        const auto text = doc.dump();
        return ImportGltfCharacter({text.begin(), text.end()}, error);
    };
    const auto model = read();
    ASSERT_TRUE(model) << error;
    const auto& vertex = model->primitives.at(0).lods[0].vertices.at(0);
    EXPECT_EQ(vertex.boneIndices[0], 1u);
    EXPECT_FLOAT_EQ(vertex.boneWeights[0], 1);
    doc["buffers"][0]["byteLength"] = 71;
    EXPECT_FALSE(read());
    doc["buffers"][0]["uri"] = "other.bin";
    EXPECT_FALSE(read());
    EXPECT_NE(error.find("external"), std::string::npos);
}

TEST(GltfCharacterTests, RejectsInvalidRigInfluencesAndKeysWithoutReturningPartialResults)
{
    std::string error;
    const auto reject = [&](const Bytes& bytes) {
        EXPECT_FALSE(ImportGltfCharacter(bytes, error));
        EXPECT_FALSE(error.empty());
    };
    Rig rig;
    reject(rig.Glb(0));
    reject(rig.Glb(std::numeric_limits<float>::infinity()));
    reject(rig.Glb(2, 0));
    reject(rig.Glb(2, 0x0000ff00, 0x00020000));
    const auto invalid = [&](const char* pointer, Json value) {
        SCOPED_TRACE(pointer);
        Rig bad;
        bad.doc[Json::json_pointer(pointer)] = value;
        reject(bad.Glb());
    };
    invalid("/nodes/1/children", {2});
    invalid("/meshes/0/primitives/0/attributes/JOINTS_1", 1);
    invalid("/accessors/1/componentType", 5126);
    invalid("/accessors/4/sparse", Json::object());
    invalid("/skins/0/joints", {1,1});
    invalid("/skins/0/skeleton", 1);
    invalid("/skins/0/joints", std::vector<int>(Animation::kMaxBones + 1, 0));
    invalid("/accessors/1/normalized", true);
    invalid("/accessors/2/normalized", false);
    invalid("/accessors/2/count", 2);
    invalid("/accessors/3/count", 1);
    invalid("/bufferViews/2/byteLength", 127);
    invalid("/accessors/4/componentType", 5123);
    invalid("/accessors/5/count", 1);
    invalid("/animations/2/samplers/0/interpolation", "CUBICSPLINE");
    invalid("/animations/2/channels/0/sampler", 99);
    invalid("/animations/2/channels/0/target/node", 99);
}

TEST(GltfCharacterTests, ExistingMeshReaderStillDecodesIntegerIndicesAsStaticGeometry)
{
    Rig rig;
    rig.doc["meshes"][0]["primitives"][0]["indices"] = 1;
    rig.doc["accessors"][1]["type"] = "SCALAR";
    rig.doc["bufferViews"][1].erase("byteStride");
    const auto result = Resources::GltfMeshImporter::ImportFromBytes(rig.Glb(), "hero", 42);
    ASSERT_TRUE(result.success) << result.diagnostic;
    EXPECT_EQ(result.mesh.lods[0].indices, (std::vector<std::uint32_t>{0,1,0}));
    EXPECT_TRUE(result.mesh.isStatic);
    EXPECT_EQ(result.mesh.meshId, 42u);
    EXPECT_EQ(result.mesh.lods[0].vertices.at(0).boneWeights[0], 0);
}

TEST(GltfCharacterTests, StaticImportStillRequiresConsentToOmitSkinAndAnimation)
{
    const auto bytes = Rig{}.Glb();
    std::string error;
    EXPECT_FALSE(Resources::ImportStaticScene(bytes, error));
    std::vector<std::string> omissions;
    ASSERT_TRUE(Resources::ImportStaticScene(bytes, error, &omissions)) << error;
    EXPECT_EQ(omissions.size(), 2u);
}
} // namespace
