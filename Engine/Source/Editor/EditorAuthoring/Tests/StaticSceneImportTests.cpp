// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <bit>
#include <cstdint>
#include <vector>

namespace
{
using namespace SagaEngine::Resources;
using Json = nlohmann::json;
using Bytes = std::vector<std::uint8_t>;

void Word(Bytes& bytes, std::uint32_t value)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(value >> shift));
}

// A strip with no normals and packed UVs. No editor window, image decoder
// or asset catalog is needed to inspect the actual converted vertices.
struct Quad
{
    Json doc = Json::parse(R"({
        "asset":{"version":"2.0"},"nodes":[{"mesh":0}],
        "meshes":[{"primitives":[{"mode":5,"attributes":{"POSITION":0,"TEXCOORD_0":1},"material":0}]}],
        "materials":[{}],"buffers":[{"byteLength":64}],
        "bufferViews":[{"buffer":0,"byteLength":48},{"buffer":0,"byteOffset":48,"byteLength":16}],
        "accessors":[{"bufferView":0,"componentType":5126,"type":"VEC3","count":4},
                     {"bufferView":1,"componentType":5123,"normalized":true,"type":"VEC2","count":4}]
    })");

    Bytes Glb() const
    {
        auto text = doc.dump();
        while (text.size() % 4) text.push_back(' ');
        Bytes result;
        Word(result, 0x46546C67); Word(result, 2); Word(result, static_cast<std::uint32_t>(28 + text.size() + 64));
        Word(result, static_cast<std::uint32_t>(text.size())); Word(result, 0x4e4f534a);
        result.insert(result.end(), text.begin(), text.end());
        Word(result, 64); Word(result, 0x004e4942);
        for (float value : {0.f,0.f,0.f, 1.f,0.f,0.f, 0.f,1.f,0.f, 1.f,1.f,0.f})
            Word(result, std::bit_cast<std::uint32_t>(value));
        Word(result, 0); Word(result, 65535); Word(result, 0xffff0000); Word(result, 0xffffffff);
        return result;
    }
};

TEST(StaticSceneImportTests, StripsAlternateWindingAndBackFacesReverseTheirNormals)
{
    Quad quad;
    quad.doc["materials"][0]["doubleSided"] = true;
    std::string problem;
    const auto bytes = quad.Glb();
    EXPECT_FALSE(ImportStaticModel(bytes, problem));
    const auto scene = ImportStaticScene(bytes, problem);
    ASSERT_TRUE(scene) << problem;
    ASSERT_EQ(scene->surfaces.size(), 1u);
    const auto& model = scene->surfaces[0].model;
    ASSERT_EQ(model.vertices.size(), 12u);
    EXPECT_EQ(model.indices, (std::vector<std::uint32_t>{0,1,2, 3,4,5, 6,8,7, 9,11,10}));
    for (std::size_t i = 0; i < model.vertices.size(); ++i)
    {
        const auto& v = model.vertices[i];
        EXPECT_EQ(v[5], i < 6 ? 1.f : -1.f);
        EXPECT_EQ(v[6], v[0]);
        EXPECT_EQ(v[7], v[1]);
    }
}

TEST(StaticSceneImportTests, FansKeepTheirHubAndBadAccessorsAreRejected)
{
    Quad quad;
    quad.doc["meshes"][0]["primitives"][0]["mode"] = 6;
    std::string problem;
    const auto scene = ImportStaticScene(quad.Glb(), problem);
    ASSERT_TRUE(scene) << problem;
    const auto& v = scene->surfaces.at(0).model.vertices;
    ASSERT_EQ(v.size(), 6u);
    EXPECT_EQ(v[3][0], v[0][0]);
    EXPECT_EQ(v[3][1], v[0][1]);
    EXPECT_EQ(v[4][1], 1.f);
    quad.doc["accessors"][1]["normalized"] = false;
    EXPECT_FALSE(ImportStaticScene(quad.Glb(), problem));
    quad.doc["accessors"][1]["normalized"] = true;
    quad.doc["bufferViews"][1]["byteLength"] = 15;
    EXPECT_FALSE(ImportStaticScene(quad.Glb(), problem));
}

TEST(StaticSceneImportTests, QuantizedPositionsAndNormalsRespectSignedRangesAndStride)
{
    Quad quad;
    auto& doc = quad.doc;
    doc["bufferViews"][0]["byteStride"] = 8;
    doc["accessors"][0]["componentType"] = 5120;
    doc["accessors"][0]["normalized"] = true;
    auto normals = doc["accessors"][0];
    normals["byteOffset"] = 4;
    doc["accessors"].push_back(normals);
    doc["meshes"][0]["primitives"][0]["attributes"]["NORMAL"] = 2;
    std::string problem;
    EXPECT_FALSE(ImportStaticScene(quad.Glb(), problem));
    doc["extensionsRequired"] = {"KHR_mesh_quantization"};
    auto bytes = quad.Glb();
    const auto start = bytes.size() - 64;
    for (unsigned i = 0; i < 4; ++i)
    {
        const auto base = start + 8 * i;
        bytes[base] = i % 2 ? 127 : 128;
        bytes[base + 1] = i >= 2 ? 127 : 128;
        bytes[base + 2] = 0;
        bytes[base + 4] = 0;
        bytes[base + 5] = 0;
        bytes[base + 6] = 96;
    }
    const auto scene = ImportStaticScene(bytes, problem);
    ASSERT_TRUE(scene) << problem;
    const auto& model = scene->surfaces.at(0).model;
    ASSERT_EQ(model.vertices.size(), 4u);
    EXPECT_EQ(model.vertices[0][0], -1.f);
    EXPECT_EQ(model.vertices[1][0], 1.f);
    EXPECT_EQ(model.vertices[0][5], 1.f);
    EXPECT_EQ(model.indices, (std::vector<std::uint32_t>{0, 1, 2, 2, 1, 3}));
}

TEST(StaticSceneImportTests, OnlyCallersThatReviewOmissionsGetASimplifiedModel)
{
    Quad quad;
    auto& material = quad.doc["materials"][0];
    material["alphaMode"] = "MASK";
    material["pbrMetallicRoughness"] = {{"baseColorFactor", {1, 0.5, 0.1, 0.2}}};
    material["emissiveFactor"] = {1, 0, 0};
    std::string problem;
    EXPECT_FALSE(ImportStaticScene(quad.Glb(), problem));
    std::vector<std::string> omissions;
    const auto scene = ImportStaticScene(quad.Glb(), problem, &omissions);
    ASSERT_TRUE(scene) << problem;
    ASSERT_EQ(omissions.size(), 2u);
    const auto& surface = scene->surfaces.at(0);
    EXPECT_TRUE(surface.flattenAlpha);
    EXPECT_EQ(surface.model.baseColor[1], 0.5);
    EXPECT_EQ(surface.model.baseColor[3], 1.0);
    quad.doc["extensionsRequired"] = {"KHR_draco_mesh_compression"};
    EXPECT_FALSE(ImportStaticScene(quad.Glb(), problem, &omissions));
    EXPECT_NE(problem.find("Draco"), std::string::npos);
}
}
