// SPDX-License-Identifier: MPL-2.0
//
// Fixed scenes compared with reference pictures in Tests/GPU/Golden. Other GPU
// tests check single properties ("the middle is blue"); these catch any
// visible change: a shading, lighting, sky or depth bug shifts the picture.
// The references come from the Deep checks workflow's software renderer
// (Mesa lavapipe); see GoldenImage.h for how to add or update one.

#include "DiligentGpuTestFixture.h"
#include "Render/GoldenImage.h"

#include "SagaEngine/Math/Quat.h"

#include <cstdlib>
#include <filesystem>
#include <string>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;
namespace Golden = SagaTests::Render;

namespace
{
constexpr int kChannelTolerance = 12;      // out of 255, after halving
constexpr double kMaxDifferingShare = 0.005; // 0.5% of pixels

std::filesystem::path OutputDirectory()
{
    if (const char* configured = std::getenv("SAGA_GOLDEN_OUT"); configured && *configured)
        return configured;
    return std::filesystem::current_path() / "golden-images";
}

SagaEngine::Math::Mat4 Turned(float pitchDegrees, float yawDegrees, SagaEngine::Math::Vec3 position = {})
{
    constexpr float kRadians = 3.14159265f / 180.0f;
    const auto yaw = SagaEngine::Math::Quat::FromAxisAngle({0.0f, 1.0f, 0.0f}, yawDegrees * kRadians);
    const auto pitch = SagaEngine::Math::Quat::FromAxisAngle({1.0f, 0.0f, 0.0f}, pitchDegrees * kRadians);
    return SagaEngine::Math::Mat4::FromTranslation(position) *
           SagaEngine::Math::Mat4::FromQuat(yaw) * SagaEngine::Math::Mat4::FromQuat(pitch);
}
} // namespace

class GoldenImageGPU : public DiligentGPU
{
protected:
    void ExpectMatchesGolden(const std::string& name, const RenderFrameCapture& capture)
    {
        ASSERT_EQ(capture.pixels.size(), std::size_t(capture.rowPitch) * capture.height);
        const auto actual = Golden::HalveCapture(capture);
        const auto golden = std::filesystem::path(SAGA_SOURCE_ROOT) / "Tests/GPU/Golden" / (name + ".png");
        const auto out = OutputDirectory();
        const auto expected = Golden::ReadPng(golden);
        if (!expected)
        {
            ASSERT_TRUE(Golden::WritePng(out / (name + ".png"), actual));
            GTEST_SKIP() << "No reference picture for '" << name << "' yet. Wrote "
                         << (out / (name + ".png")).string()
                         << "; look at it and, if it is right, commit it as " << golden.string();
        }
        ASSERT_EQ(expected->width, actual.width) << name;
        ASSERT_EQ(expected->height, actual.height) << name;
        const auto difference = Golden::CompareImages(*expected, actual, kChannelTolerance);
        const auto share = double(difference.differingPixels) / double(actual.width * actual.height);
        if (share > kMaxDifferingShare)
        {
            (void)Golden::WritePng(out / (name + ".png"), actual);
            (void)Golden::WritePng(out / (name + ".diff.png"), difference.diff);
            ADD_FAILURE() << "'" << name << "' looks different: " << difference.differingPixels
                          << " pixels changed (largest channel change " << difference.largestChannelChange
                          << "). The new picture and a diff (white = changed) are in " << out.string()
                          << ". If the change is intended, replace " << golden.string() << " with it.";
        }
    }
};

TEST_F(GoldenImageGPU, UnlitTurnedCube)
{
    const auto mesh = m_Backend.CreateMesh(Golden::BuildIndexedCubeMeshAsset());
    SagaEngine::Render::TextureHandle texture = SagaEngine::Render::TextureHandle::kInvalid;
    const auto material = CreateSolidMaterial(301u, {40u, 80u, 255u, 255u}, &texture);
    ASSERT_NE(material, SagaEngine::Render::World::MaterialId::kInvalid);

    ExpectMatchesGolden("unlit-turned-cube",
        RenderAndCapture(Golden::MakeCamera(), MakeSingleDrawView(mesh, material, Turned(25.0f, 35.0f))));

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(texture);
    m_Backend.DestroyMesh(mesh);
}

TEST_F(GoldenImageGPU, NearQuadCoversPartOfFarQuad)
{
    const auto nearMesh = m_Backend.CreateMesh(Golden::BuildQuadMeshAsset(0.8f, 0.5f, "GoldenNearQuad"));
    const auto farMesh = m_Backend.CreateMesh(Golden::BuildQuadMeshAsset(1.1f, 0.0f, "GoldenFarQuad"));
    SagaEngine::Render::TextureHandle nearTexture = SagaEngine::Render::TextureHandle::kInvalid;
    SagaEngine::Render::TextureHandle farTexture = SagaEngine::Render::TextureHandle::kInvalid;
    const auto nearMaterial = CreateSolidMaterial(302u, {30u, 230u, 30u, 255u}, &nearTexture);
    const auto farMaterial = CreateSolidMaterial(303u, {230u, 30u, 30u, 255u}, &farTexture);

    RenderView view{};
    DrawItem nearItem{};
    nearItem.mesh = nearMesh;
    nearItem.material = nearMaterial;
    nearItem.model = SagaEngine::Math::Mat4::FromTranslation({-0.4f, 0.2f, 0.0f});
    DrawItem farItem{};
    farItem.mesh = farMesh;
    farItem.material = farMaterial;
    // Far first: depth testing, not draw order, must decide what is in front.
    view.drawItems.push_back(farItem);
    view.drawItems.push_back(nearItem);
    ExpectMatchesGolden("near-quad-covers-far-quad", RenderAndCapture(Golden::MakeCamera(), view));

    m_Backend.DestroyMaterial(nearMaterial);
    m_Backend.DestroyMaterial(farMaterial);
    m_Backend.DestroyTexture(nearTexture);
    m_Backend.DestroyTexture(farTexture);
    m_Backend.DestroyMesh(nearMesh);
    m_Backend.DestroyMesh(farMesh);
}

TEST_F(GoldenImageGPU, LitCubesUnderSunAndSky)
{
    const auto mesh = m_Backend.CreateMesh(Golden::BuildIndexedCubeMeshAsset());
    SagaEngine::Render::TextureHandle texture = SagaEngine::Render::TextureHandle::kInvalid;
    const auto material = CreateSolidMaterial(304u, {220u, 160u, 90u, 255u}, &texture,
                                              SagaEngine::Render::OpaqueShadingModel::LitDiffuse);
    ASSERT_NE(material, SagaEngine::Render::World::MaterialId::kInvalid);

    RenderView view{};
    for (const auto& [x, yaw] : {std::pair{-0.9f, 20.0f}, std::pair{0.9f, -40.0f}})
    {
        DrawItem item{};
        item.mesh = mesh;
        item.material = material;
        item.model = Turned(15.0f, yaw, {x, 0.0f, -0.5f});
        view.drawItems.push_back(item);
    }
    view.lighting.directionalEnabled = true;
    view.lighting.directional.direction = {-0.4f, -0.8f, -0.45f};
    view.lighting.directional.intensity = 1.5f;
    view.lighting.ambient.intensity = 0.15f;
    view.environment.sky.enabled = true;
    ExpectMatchesGolden("lit-cubes-under-sun-and-sky", RenderAndCapture(Golden::MakeCamera(), view));

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(texture);
    m_Backend.DestroyMesh(mesh);
}
