// SPDX-License-Identifier: MPL-2.0

#include "SagaEditor/Kit/PartPicture.h"

#include <gtest/gtest.h>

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
