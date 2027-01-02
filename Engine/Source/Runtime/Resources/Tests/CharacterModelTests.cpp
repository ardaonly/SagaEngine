// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Animation/PoseEvaluator.h"
#include "SagaEngine/Resources/Formats/CharacterModel.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <bit>
#include <cmath>
#include <initializer_list>

namespace
{
using namespace SagaEngine;
using Resources::ImportGltfCharacterModel;
using Bytes = std::vector<std::uint8_t>;
using Json = nlohmann::json;

void Word(Bytes& bytes, std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8) bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

/// A body in centimetres under an armature a hundredth the size, as many
/// exporters write it, with a helmet that only hangs on the head.
struct Hero
{
    Json doc = Json::parse(R"({
        "asset":{"version":"2.0"}, "scenes":[{"nodes":[0,1]}],
        "nodes":[{"mesh":0,"skin":0,"translation":[50,0,0]},
                 {"name":"Armature","scale":[0.01,0.01,0.01],"children":[2]},
                 {"name":"Hip","translation":[0,100,0],"children":[3]},
                 {"name":"Head","translation":[0,50,0],"children":[4]},
                 {"name":"Helmet","mesh":1,"translation":[0,10,0]}],
        "skins":[{"joints":[2,3],"inverseBindMatrices":3}],
        "meshes":[{"name":"Body","primitives":[{"attributes":{"POSITION":0,"NORMAL":7,"JOINTS_0":1,"WEIGHTS_0":2}}]},
                  {"name":"Hat","primitives":[{"attributes":{"POSITION":0,"NORMAL":7}}]}],
        "buffers":[{"byteLength":300}],
        "bufferViews":[{"buffer":0,"byteLength":36},
            {"buffer":0,"byteOffset":36,"byteLength":36,"byteStride":12},
            {"buffer":0,"byteOffset":72,"byteLength":128},
            {"buffer":0,"byteOffset":200,"byteLength":8},
            {"buffer":0,"byteOffset":208,"byteLength":24},
            {"buffer":0,"byteOffset":232,"byteLength":32},
            {"buffer":0,"byteOffset":264,"byteLength":36}],
        "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":3},
            {"bufferView":1,"componentType":5123,"type":"VEC4","count":3},
            {"bufferView":1,"byteOffset":8,"componentType":5121,"normalized":true,"type":"VEC4","count":3},
            {"bufferView":2,"componentType":5126,"type":"MAT4","count":2},
            {"bufferView":3,"componentType":5126,"type":"SCALAR","count":2},
            {"bufferView":4,"componentType":5126,"type":"VEC3","count":2},
            {"bufferView":5,"componentType":5126,"type":"VEC4","count":2},
            {"bufferView":6,"componentType":5126,"type":"VEC3","count":3}],
        "animations":[
            {"name":"Armature|Walk","samplers":[{"input":4,"output":5}],
             "channels":[{"sampler":0,"target":{"node":2,"path":"translation"}}]},
            {"name":"Attack","samplers":[{"input":4,"output":6}],
             "channels":[{"sampler":0,"target":{"node":3,"path":"rotation"}}]}]
    })");

    Bytes Glb() const
    {
        auto text = doc.dump();
        while (text.size() % 4) text.push_back(' ');
        Bytes bytes;
        Word(bytes, 0x46546C67); Word(bytes, 2); Word(bytes, static_cast<std::uint32_t>(28 + text.size() + 300));
        Word(bytes, static_cast<std::uint32_t>(text.size())); Word(bytes, 0x4e4f534a);
        bytes.insert(bytes.end(), text.begin(), text.end());
        Word(bytes, 300); Word(bytes, 0x004e4942);
        const auto floats = [&](std::initializer_list<float> values)
            { for (const float v : values) Word(bytes, std::bit_cast<std::uint32_t>(v)); };
        floats({0,150,0, 10,150,0, 0,160,0});                    // Corners, in centimetres.
        for (int i = 0; i < 3; ++i) { Word(bytes, 0x00000001); Word(bytes, 0); Word(bytes, 0x000000ff); }
        floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,-100,0,1});         // Hip.
        floats({1,0,0,0, 0,1,0,0, 0,0,1,0, 0,-150,0,1});         // Head.
        floats({1,3});                                           // The clips begin late.
        floats({0,100,0, 0,200,0});
        floats({0,0,0,1, 0,0,1,0});                              // A half turn about Z.
        floats({0,0,1, 0,0,1, 0,0,1});
        return bytes;
    }
};

Math::Vec3 Skinned(const Resources::CharacterSurface& surface, std::size_t vertex,
                   const std::vector<Math::Mat4>& bones)
{
    const auto& v = surface.surface.model.vertices.at(vertex);
    Math::Vec3 sum{};
    for (std::size_t lane = 0; lane < 4; ++lane)
    {
        const auto& influence = surface.influences.at(vertex);
        if (influence.weights[lane] > 0)
            sum = sum + bones.at(influence.joints[lane]).TransformPoint({v[0], v[1], v[2]}) * influence.weights[lane];
    }
    return sum;
}

void ExpectNear(const Math::Vec3& a, const Math::Vec3& b)
{
    EXPECT_NEAR(a.x, b.x, 1e-4f);
    EXPECT_NEAR(a.y, b.y, 1e-4f);
    EXPECT_NEAR(a.z, b.z, 1e-4f);
}

TEST(CharacterModelTests, TheCharacterStandsAtItsRightSizeWithAndWithoutItsJoints)
{
    std::string problem;
    const auto hero = ImportGltfCharacterModel(Hero{}.Glb(), problem);
    ASSERT_TRUE(hero) << problem;
    ASSERT_EQ(hero->surfaces.size(), 2u);
    EXPECT_EQ(hero->surfaces[0].surface.name, "Body");
    EXPECT_EQ(hero->surfaces[1].surface.name, "Hat");
    ASSERT_EQ(hero->rig.skeleton.joints.size(), 3u);

    // A skinned mesh's own node does not move it, and centimetres became metres.
    const auto& body = hero->surfaces[0].surface.model.vertices;
    ExpectNear({body[1][0], body[1][1], body[1][2]}, {0.1f, 1.5f, 0});
    ExpectNear({body[1][3], body[1][4], body[1][5]}, {0, 0, 1});
    const auto& hat = hero->surfaces[1].surface.model.vertices;
    ExpectNear({hat[0][0], hat[0][1], hat[0][2]}, {0, 3.1f, 0});

    Animation::AnimationState state;
    Animation::PoseBuffer pose;
    Animation::EvaluatePose(hero->rig.skeleton, state, pose);
    ExpectNear(Skinned(hero->surfaces[0], 1, pose.skinMatrices), {0.1f, 1.5f, 0});
    ExpectNear(Skinned(hero->surfaces[1], 0, pose.skinMatrices), {0, 3.1f, 0});
}

TEST(CharacterModelTests, ClipsStartAtZeroAndMoveTheBodyAndWhatHangsOnIt)
{
    std::string problem;
    const auto hero = ImportGltfCharacterModel(Hero{}.Glb(), problem);
    ASSERT_TRUE(hero) << problem;
    const auto& clips = hero->rig.clips;
    ASSERT_EQ(clips.size(), 2u);
    EXPECT_EQ(clips[0].name, "Walk");
    EXPECT_TRUE(clips[0].looping);
    EXPECT_FLOAT_EQ(clips[0].duration, 2);
    EXPECT_EQ(clips[1].name, "Attack");
    EXPECT_FALSE(clips[1].looping);

    Animation::PoseBuffer pose;
    Animation::EvaluatePose(hero->rig.skeleton, {&clips[0], 1.0f}, pose);
    ExpectNear(Skinned(hero->surfaces[0], 1, pose.skinMatrices), {0.1f, 2.0f, 0});
    // The head turns upside down about (0, 1.5), and the helmet goes with it.
    Animation::EvaluatePose(hero->rig.skeleton, {&clips[1], 2.0f}, pose);
    ExpectNear(Skinned(hero->surfaces[0], 1, pose.skinMatrices), {-0.1f, 1.5f, 0});
    ExpectNear(Skinned(hero->surfaces[1], 0, pose.skinMatrices), {0, -0.1f, 0});
}

TEST(CharacterModelTests, CubicTracksPassThroughTheirKeysAndStayUsable)
{
    Hero hero;
    // Three values for each of two keys: in-tangent, value, out-tangent.
    hero.doc["animations"][0]["samplers"][0] = {{"input", 4}, {"output", 8}, {"interpolation", "CUBICSPLINE"}};
    hero.doc["bufferViews"].push_back({{"buffer", 0}, {"byteOffset", 208}, {"byteLength", 72}});
    hero.doc["accessors"].push_back({{"bufferView", 7}, {"componentType", 5126}, {"type", "VEC3"}, {"count", 6}});
    std::string problem;
    const auto model = ImportGltfCharacterModel(hero.Glb(), problem);
    ASSERT_TRUE(model) << problem;
    const auto& keys = model->rig.clips.at(0).channels.at(0).vec3Keys;
    EXPECT_GT(keys.size(), 30u);
    ExpectNear(keys.front().value, {0, 200, 0});
    EXPECT_FLOAT_EQ(keys.back().time, 2);
}

TEST(CharacterModelTests, AFileWithoutSkinOrAnimationIsNoCharacter)
{
    std::string problem = "before";
    Hero still;
    still.doc.erase("animations");
    EXPECT_FALSE(ImportGltfCharacterModel(still.Glb(), problem));
    EXPECT_TRUE(problem.empty());
    Hero rigid;
    rigid.doc["nodes"][0].erase("skin");
    EXPECT_FALSE(ImportGltfCharacterModel(rigid.Glb(), problem));
    EXPECT_TRUE(problem.empty());
    Hero broken;
    broken.doc["skins"][0]["joints"] = {2, 99};
    EXPECT_FALSE(ImportGltfCharacterModel(broken.Glb(), problem));
    EXPECT_FALSE(problem.empty());
}

TEST(CharacterModelTests, TheRigAndTheInfluencesSurviveBeingWrittenDown)
{
    std::string problem;
    const auto hero = ImportGltfCharacterModel(Hero{}.Glb(), problem);
    ASSERT_TRUE(hero) << problem;
    const auto text = Resources::EncodeCharacterRig(hero->rig);
    const auto read = Resources::DecodeCharacterRig(text);
    ASSERT_TRUE(read);
    EXPECT_EQ(Resources::EncodeCharacterRig(*read), text);
    EXPECT_EQ(read->skeleton.joints.at(2).name, "Head");
    EXPECT_EQ(read->skeleton.joints.at(2).parent, 1);
    EXPECT_EQ(read->clips.at(1).channels.size(), 1u);

    auto bad = Json::parse(text);
    bad["joints"][1]["parent"] = 2;
    EXPECT_FALSE(Resources::DecodeCharacterRig(bad.dump()));
    bad = Json::parse(text);
    bad["clips"][1]["name"] = "Walk";
    EXPECT_FALSE(Resources::DecodeCharacterRig(bad.dump()));
    bad = Json::parse(text);
    bad["clips"][0]["channels"][0]["joint"] = 3;
    EXPECT_FALSE(Resources::DecodeCharacterRig(bad.dump()));
    EXPECT_FALSE(Resources::DecodeCharacterRig("{}"));

    const auto& influences = hero->surfaces[0].influences;
    const auto skin = Resources::EncodeSkin(influences);
    const auto back = Resources::DecodeSkin(skin.jointsU8, skin.weightsF32, influences.size());
    ASSERT_EQ(back.size(), influences.size());
    EXPECT_EQ(back[2].joints, influences[2].joints);
    EXPECT_EQ(back[2].weights, influences[2].weights);
    EXPECT_TRUE(Resources::DecodeSkin(skin.jointsU8, skin.weightsF32, influences.size() + 1).empty());
}
} // namespace
