// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Kit/PartPicture.h"
#include "SagaEditor/Documents/Document.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <bit>
#include <chrono>
#include <set>
#include <filesystem>
#include <fstream>

namespace
{
namespace fs = std::filesystem;
using namespace SagaEditor;

const char* kCube = R"({"type":"MeshRenderer","meshAssetId":"saga.primitive.cube.mesh","materialAssetId":"saga.primitive.cube.material"})";

std::string Transform(float x, float y, float z, float sx = 1, float sy = 1, float sz = 1)
{
    return R"({"type":"Transform","position":[)" + std::to_string(x) + "," + std::to_string(y) + "," +
           std::to_string(z) + R"(],"rotation":[0,0,0,1],"scale":[)" + std::to_string(sx) + "," +
           std::to_string(sy) + "," + std::to_string(sz) + "]}";
}

KitItem Part(std::vector<KitObject> objects)
{
    KitItem part;
    part.key = "mine/Test";
    part.displayName = "Test";
    part.objects = std::move(objects);
    return part;
}

std::uint8_t Alpha(const SagaModelImage& image, std::uint32_t x, std::uint32_t y)
{
    return image.rgba8[(std::size_t(y) * image.width + x) * 4 + 3];
}

std::size_t Covered(const SagaModelImage& image)
{
    std::size_t count = 0;
    for (std::size_t at = 3; at < image.rgba8.size(); at += 4) count += image.rgba8[at] > 200;
    return count;
}

std::string Base64(const std::vector<std::uint8_t>& bytes)
{
    static const char* letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string text;
    std::size_t i = 0;
    for (; i + 2 < bytes.size(); i += 3)
    {
        const unsigned n = (bytes[i] << 16) | (bytes[i + 1] << 8) | bytes[i + 2];
        text += {letters[n >> 18], letters[(n >> 12) & 63], letters[(n >> 6) & 63], letters[n & 63]};
    }
    if (i + 1 == bytes.size())
    {
        const unsigned n = bytes[i] << 16;
        text += {letters[n >> 18], letters[(n >> 12) & 63], '=', '='};
    }
    else if (i + 2 == bytes.size())
    {
        const unsigned n = (bytes[i] << 16) | (bytes[i + 1] << 8);
        text += {letters[n >> 18], letters[(n >> 12) & 63], letters[(n >> 6) & 63], '='};
    }
    return text;
}

void Put(std::vector<std::uint8_t>& bytes, std::uint32_t word)
{
    for (int shift = 0; shift < 32; shift += 8) bytes.push_back(std::uint8_t(word >> shift));
}
} // namespace

TEST(PartPictureTests, ACubeIsDrawnInTheMiddleOnAClearBackground)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    const auto picture = RenderPartPicture(Part({{"Cube", "[" + Transform(0, 0.5f, 0) + "," + kCube + "]", std::nullopt}}),
                                           meshes, PictureView{64});
    ASSERT_TRUE(picture);
    ASSERT_EQ(picture->width, 64u);
    ASSERT_EQ(picture->height, 64u);
    ASSERT_EQ(picture->rgba8.size(), 64u * 64u * 4u);
    EXPECT_EQ(Alpha(*picture, 0, 0), 0) << "the corners stay clear";
    EXPECT_EQ(Alpha(*picture, 63, 0), 0);
    EXPECT_EQ(Alpha(*picture, 32, 32), 255) << "the cube fills the middle";
    // Lit from the upper left: its faces are drawn in different shades of gray.
    std::set<int> shades;
    for (std::uint32_t y = 0; y < 64; ++y)
        for (std::uint32_t x = 0; x < 64; ++x)
            if (Alpha(*picture, x, y) == 255) shades.insert(picture->rgba8[(y * 64 + x) * 4] / 16);
    EXPECT_GE(shades.size(), 3u);
}

TEST(PartPictureTests, AllSixElevationsPickTheNearestSurfaceAndPreserveTheDragPlane)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    const auto* cube = meshes.Find("saga.primitive.cube.mesh");
    ASSERT_TRUE(cube);
    PictureFraming camera;
    const auto check = [&](AxisSnap axis, int depth, int sign, std::array<double, 3> motion)
    {
        camera.axis = axis;
        EXPECT_EQ(camera.PlaneDelta(2, 3), motion);
        PictureObject near{cube}, far{cube};
        near.world[12 + depth] = 3.f * sign;
        far.world[12 + depth] = -3.f * sign;
        PicturePicking picking;
        const auto image = RenderPicture({far, near}, PictureView{64}, &picking, camera);
        ASSERT_EQ(picking.hits.size(), 64u * 64u);
        EXPECT_EQ(picking.hits[32 * 64 + 32].object, 1);
        EXPECT_GT(Covered(image), 2500u);
        const auto unit = picking.hits[32 * 64 + 32].unitsPerFrame;
        picking.holdFrame = true;
        const auto other = RenderPicture({far}, PictureView{64}, &picking, camera);
        EXPECT_EQ(Covered(other), Covered(image));
        EXPECT_EQ(picking.hits[32 * 64 + 32].object, 0);
        EXPECT_FLOAT_EQ(picking.hits[32 * 64 + 32].unitsPerFrame, unit);
    };
    check(AxisSnap::Top, 1, 1, {2, 0, -3});
    check(AxisSnap::Bottom, 1, -1, {2, 0, 3});
    check(AxisSnap::Left, 0, -1, {0, 3, 2});
    check(AxisSnap::Right, 0, 1, {0, 3, -2});
    check(AxisSnap::Front, 2, 1, {2, 3, 0});
    check(AxisSnap::Back, 2, -1, {-2, 3, 0});
}

TEST(PartPictureTests, ZoomKeepsThePointUnderTheCursorAndFocusDoesNotHideOccluders)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    const auto* cube = meshes.Find("saga.primitive.cube.mesh");
    ASSERT_TRUE(cube);
    PictureObject left{cube}, right{cube};
    left.world[12] = -3;
    right.world[12] = 3;
    PictureFraming camera;
    camera.axis = AxisSnap::Front;
    camera.panX = 0.04;
    camera.panY = 0.10;
    PicturePicking picking;
    const PictureView view{96};
    (void)RenderPicture({left, right}, view, &picking, camera);
    const auto old = picking.scale;
    const auto x = picking.offsetX - 3 * old, y = picking.offsetY;
    camera.ZoomAt(2, x, y);
    (void)RenderPicture({left, right}, view, &picking, camera);
    EXPECT_FLOAT_EQ(picking.scale, old * 2);
    EXPECT_NEAR(picking.offsetX - 3 * picking.scale, x, 1.e-6);
    EXPECT_NEAR(picking.offsetY, y, 1.e-6);
    camera.ZoomAt(1.e4, x, y);
    EXPECT_DOUBLE_EQ(camera.zoom, 16);
    camera.ZoomAt(1.e-5, x, y);
    EXPECT_DOUBLE_EQ(camera.zoom, 0.25);
    camera = {};
    camera.axis = AxisSnap::Front;
    camera.fit = {left};
    PictureObject cover = left;
    cover.world[14] = 2;
    cover.world[0] = 0.25f;
    (void)RenderPicture({left, right, cover}, view, &picking, camera);
    ASSERT_EQ(picking.hits.size(), 96u * 96u);
    EXPECT_EQ(picking.hits[48 * 96 + 48].object, 2);
    EXPECT_EQ(picking.hits[48 * 96 + 22].object, 0);
}

TEST(PartPictureTests, WalkingMovesThePictureAndPickingTogetherWithoutRefitting)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    const auto* cube = meshes.Find("saga.primitive.cube.mesh");
    ASSERT_TRUE(cube);
    const PictureView view{96, 0, 0, false};
    PictureFraming framing;
    framing.perspectiveScale = 1;
    PicturePicking picking;
    const auto forward = [&](float x, float z)
    {
        framing.eye = std::array<float,3>{x, 0, z};
        return RenderPicture({PictureObject{cube}}, view, &picking, framing);
    };
    const auto first = forward(0, 4);
    ASSERT_EQ(picking.hits.size(), 96u * 96u);
    EXPECT_EQ(picking.hits[48 * 96 + 48].object, 0);
    EXPECT_GT(Covered(forward(0, 2)), Covered(first));
    const auto side = forward(1, 4);
    EXPECT_EQ(picking.hits[48 * 96 + 48].object, -1);
    EXPECT_EQ(picking.hits[48 * 96 + 24].object, 0);
    EXPECT_GT(Alpha(side, 24, 48), 200);
    const auto past = forward(0, -2);
    ASSERT_EQ(picking.hits.size(), 96u * 96u);
    EXPECT_EQ(Covered(past), 0u);
    EXPECT_EQ(picking.hits[48 * 96 + 48].object, -1);
}

TEST(PartPictureTests, AFaceCrossingTheEyeStillDrawsAndPicksItsVisibleHalf)
{
    PictureMesh tri;
    tri.vertices = {{-0.35f,-0.35f,-1,0,0,1,0,0}, {0.35f,-0.35f,-1,0,0,1,1,0},
                    {0,0.4f,0.3f,0,0,1,0,1}};
    tri.indices = {0,1,2};
    PicturePicking picking;
    PictureFraming framing;
    framing.eye = std::array<float,3>{};
    framing.perspectiveScale = 1;
    auto image = RenderPicture({PictureObject{&tri}}, PictureView{64,0,0,false}, &picking, framing);
    ASSERT_EQ(picking.hits.size(), 64u * 64u);
    EXPECT_EQ(picking.hits[32 * 64 + 32].object, 0);
    EXPECT_GT(Alpha(image, 32, 32), 200);
    EXPECT_EQ(picking.hits[63 * 64 + 32].object, -1);
}

TEST(PartPictureTests, ThePartFillsThePictureWhateverItsSize)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    const auto small = RenderPartPicture(Part({{"Cube", "[" + Transform(0, 0, 0, 0.1f, 0.1f, 0.1f) + "," + kCube + "]",
                                                std::nullopt}}), meshes, PictureView{64});
    const auto large = RenderPartPicture(Part({{"Cube", "[" + Transform(5, 0, 5, 40, 40, 40) + "," + kCube + "]",
                                                std::nullopt}}), meshes, PictureView{64});
    ASSERT_TRUE(small && large);
    EXPECT_NEAR(double(Covered(*small)), double(Covered(*large)), 64.0 * 64.0 * 0.03);
    EXPECT_GT(Covered(*small), 64u * 64u / 4) << "a tiny part is drawn large enough to read";
}

TEST(PartPictureTests, ChildrenFollowTheirParentAndTurningChangesTheView)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    // A long floor with a tall post at one end: a child of the floor, moved up.
    const auto tower = Part({{"Floor", "[" + Transform(0, 0, 0, 4, 0.2f, 1) + "," + kCube + "]", std::nullopt},
                             {"Post", "[" + Transform(0.4f, 6, 0, 0.1f, 10, 0.4f) + "," + kCube + "]", 0}});
    const auto objects = PartPictureObjects(tower, meshes);
    ASSERT_EQ(objects.size(), 2u);
    EXPECT_NEAR(objects[1].world[13], 1.2f, 1e-4f) << "the post's height is scaled by the floor";
    EXPECT_NEAR(objects[1].world[5], 2.0f, 1e-4f);
    const auto front = RenderPicture(objects, PictureView{48, 35});
    const auto side = RenderPicture(objects, PictureView{48, 125});
    ASSERT_FALSE(front.rgba8.empty());
    EXPECT_NE(front.rgba8, side.rgba8);
}

TEST(PartPictureTests, ALightOrAnUnknownMeshHasNothingToDraw)
{
    PictureMeshes meshes(nullptr, {}, nullptr);
    EXPECT_FALSE(RenderPartPicture(Part({{"Sun", "[" + Transform(0, 0, 0) + R"(,{"type":"DirectionalLight"}])",
                                          std::nullopt}}), meshes));
    EXPECT_FALSE(RenderPartPicture(Part({{"X", "[" + Transform(0, 0, 0) +
        R"(,{"type":"MeshRenderer","meshAssetId":"nowhere.mesh"}])", std::nullopt}}), meshes));
    EXPECT_EQ(meshes.Find("nowhere.mesh"), nullptr);
    EXPECT_NE(meshes.Find("saga.primitive.plane.mesh"), nullptr);
}

TEST(PartPictureTests, RejectsInvalidPackedDataInsteadOfPreviewingAnUncookableModel)
{
    const auto root = fs::temp_directory_path() /
        ("saga-buffers-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto folder = root / "Content" / "Models" / "part";
    fs::create_directories(folder);
    using Json = nlohmann::json;
    const Json geometry = {{"verticesF32", Base64(std::vector<std::uint8_t>(3 * 32))},
                           {"indicesU32", "AAAAAAEAAAACAAAA"}};
    const Json image = {{"width", 1}, {"height", 1}, {"rgba8", "/wAA/w=="}};
    const auto readable = [&](const Json& mesh, const Json& albedo) {
        const Json model = {{"schemaVersion", 1}, {"kind", "static-model"}, {"assetId", "part"},
                            {"geometry", mesh}, {"material", {{"albedo", albedo}}}};
        std::ofstream(folder / "model.asset.json") << model.dump();
        PictureMeshes meshes(nullptr, root, nullptr);
        return meshes.Find("part.mesh") != nullptr;
    };
    EXPECT_TRUE(readable(geometry, image));
    auto bad = geometry;
    bad["indicesU32"] = "AAAA!AAEAAAACAAAA";
    EXPECT_FALSE(readable(bad, image));
    bad["indicesU32"] = "AAAAAAEAAAADAAAA"; // index outside the vertex array
    EXPECT_FALSE(readable(bad, image));
    bad = geometry;
    bad["verticesF32"] = Base64(std::vector<std::uint8_t>(31));
    EXPECT_FALSE(readable(bad, image));
    std::vector<std::uint8_t> nonFinite;
    Put(nonFinite, 0x7fc00000u);
    nonFinite.resize(96);
    bad["verticesF32"] = Base64(nonFinite);
    EXPECT_FALSE(readable(bad, image));
    bad = image;
    bad["rgba8"] = "/wAA/x=="; // hidden low bits in the last digit
    EXPECT_FALSE(readable(geometry, bad));
    bad = image;
    bad["width"] = 4294967297ULL; // must not narrow to one pixel
    EXPECT_FALSE(readable(geometry, bad));
    EXPECT_FALSE(readable(geometry, nullptr));
    fs::remove_all(root);
}

TEST(PartPictureTests, AProjectsOwnModelIsReadWithItsColors)
{
    const auto root = fs::temp_directory_path() /
        ("saga-picture-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root / "Content" / "Models" / "red.box");
    // One triangle facing the viewer, all red from a 1x1 texture.
    std::vector<std::uint8_t> vertices, indices;
    for (const auto& v : std::vector<std::array<float, 8>>{{-1, 0, 0, 0, 0, 1, 0, 0}, {1, 0, 0, 0, 0, 1, 1, 0},
                                                           {0, 2, 0, 0, 0, 1, 0.5f, 1}})
        for (float lane : v) Put(vertices, std::bit_cast<std::uint32_t>(lane));
    for (std::uint32_t index : {0u, 1u, 2u}) Put(indices, index);
    const std::string json = R"({"schemaVersion":1,"assetId":"red.box","kind":"static-model","geometry":{"verticesF32":")" +
        Base64(vertices) + R"(","indicesU32":")" + Base64(indices) +
        R"("},"material":{"baseColor":[1,1,1,1],"albedo":{"width":1,"height":1,"rgba8":")" +
        Base64({255, 0, 0, 255}) + R"("}}})";
    std::ofstream(root / "Content" / "Models" / "red.box" / "model.asset.json") << json;
    PictureMeshes meshes(nullptr, root, nullptr);
    const auto* mesh = meshes.Find("red.box.mesh");
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->vertices.size(), 3u);
    EXPECT_EQ(mesh->texture.width, 1u);
    const auto picture = RenderPartPicture(Part({{"Red", "[" + Transform(0, 0, 0) +
        R"(,{"type":"MeshRenderer","meshAssetId":"red.box.mesh"}])", std::nullopt}}), meshes, PictureView{32, 0, 0, false});
    ASSERT_TRUE(picture);
    const auto* middle = &picture->rgba8[(16 * 32 + 16) * 4];
    EXPECT_EQ(middle[3], 255);
    EXPECT_GT(middle[0], 120);
    EXPECT_LT(middle[1], 20) << "red, from its texture";
    EXPECT_LT(middle[2], 20);
    fs::remove_all(root);
}

namespace
{
using Json = nlohmann::json;

class ProfilePictureTests : public ::testing::Test
{
protected:
    const fs::path project = fs::temp_directory_path() /
        ("saga-profile-picture-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const fs::path source = project / "Content/Models/sign/model.asset.json";
    const fs::path content = project / "generation";
    const std::string drawing = R"({"schemaVersion":2,"kind":"static-model","assetId":"sign",)"
        R"("geometry":{"profile":{"layerId":"sign","pivot":[0,0],"closed":true,"points":[)"
        R"({"id":"a","position":[-1,-1]},{"id":"b","position":[1,-1]},{"id":"c","position":[0,1]}]}},)"
        R"("material":{"baseColor":[1,0,0,1],"shaderDependency":"renderer.solid"},)"
        R"("provenance":{"license":"CC0-1.0","origin":"test","author":"Test"}})";
    Json manifest = {{"schemaVersion", 1}, {"domain", "assets"}, {"artifacts", Json::array()}};

    void Publish(const std::string& id, const std::string& type, const Json& payload)
    {
        Json entry = {{"artifactId", id}, {"artifactType", type}, {"sourceHash", HashDocumentBytes(drawing)}};
        Json object = entry;
        object["schemaVersion"] = 1;
        object["payload"] = payload;
        const auto bytes = object.dump();
        const auto hash = HashDocumentBytes(bytes);
        const auto path = "objects/" + hash.substr(7) + ".json";
        std::ofstream(content / path, std::ios::binary) << bytes;
        entry["fileHash"] = hash;
        entry["path"] = path;
        manifest["artifacts"].push_back(entry);
    }

    void SaveManifest() const
    {
        std::ofstream(content / "manifests/current.json", std::ios::binary) << manifest.dump();
    }

    void SetUp() override
    {
        fs::create_directories(source.parent_path());
        fs::create_directories(content / "objects");
        fs::create_directories(content / "manifests");
        std::ofstream(source, std::ios::binary) << drawing;
        std::vector<std::uint8_t> vertices, indices;
        for (const auto& v : std::vector<std::array<float, 8>>{{-1,-1,0,0,0,1,0,1},
                                                              {1,-1,0,0,0,1,1,1}, {0,1,0,0,0,1,0.5f,0}})
            for (float lane : v) Put(vertices, std::bit_cast<std::uint32_t>(lane));
        for (auto index : {0u, 1u, 2u}) Put(indices, index);
        Publish("sign.mesh", "renderer.mesh", {{"primitive", "triangles"}, {"verticesF32", Base64(vertices)},
                                               {"indicesU32", Base64(indices)}});
        Publish("sign.material", "renderer.material", {{"shader", "renderer.solid"}, {"baseColor", {1,0,0,1}}});
        SaveManifest();
    }

    void TearDown() override { fs::remove_all(project); }
};
} // namespace

TEST_F(ProfilePictureTests, OnlyThePublishedGenerationSuppliesTheCard)
{
    PictureMeshes pending(nullptr, project, nullptr);
    EXPECT_EQ(pending.Find("sign.mesh"), nullptr);
    EXPECT_TRUE(pending.TriedProfiles());
    PictureMeshes ready(nullptr, project, nullptr, content);
    const auto* mesh = ready.Find("sign.mesh");
    ASSERT_NE(mesh, nullptr);
    EXPECT_EQ(mesh->indices.size(), 3u);
    const auto image = RenderModelPicture("sign", ready, 64);
    ASSERT_TRUE(image);
    ASSERT_EQ(image->rgba8.size(), 64u * 64u * 4u);
    const auto* center = &image->rgba8[(32 * 64 + 32) * 4];
    EXPECT_GT(center[0], 120);
    EXPECT_EQ(center[1], 0);
    EXPECT_EQ(center[3], 255);
    EXPECT_EQ(Alpha(*image, 1, 1), 0);
}

TEST_F(ProfilePictureTests, SourceChangesAndIncompletePairsHaveNoPicture)
{
    std::ofstream(source, std::ios::binary) << drawing << "\n";
    PictureMeshes stale(nullptr, project, nullptr, content);
    EXPECT_EQ(stale.Find("sign.mesh"), nullptr);
    std::ofstream(source, std::ios::binary) << drawing;
    manifest["artifacts"].erase(1);
    SaveManifest();
    PictureMeshes missing(nullptr, project, nullptr, content);
    EXPECT_EQ(missing.Find("sign.mesh"), nullptr);
}

TEST_F(ProfilePictureTests, BadObjectOrManifestDoesNotBreakOtherCards)
{
    const auto file = content / manifest["artifacts"][0]["path"].get<std::string>();
    std::ofstream(file, std::ios::binary | std::ios::app) << " ";
    PictureMeshes damaged(nullptr, project, nullptr, content);
    EXPECT_EQ(damaged.Find("sign.mesh"), nullptr);
    manifest["artifacts"][0]["fileHash"] = 5;
    SaveManifest();
    PictureMeshes malformed(nullptr, project, nullptr, content);
    EXPECT_EQ(malformed.Find("sign.mesh"), nullptr);
    EXPECT_NE(malformed.Find("saga.primitive.cube.mesh"), nullptr);
}
