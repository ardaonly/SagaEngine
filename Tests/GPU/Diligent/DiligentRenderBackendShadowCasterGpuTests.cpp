// SPDX-License-Identifier: MPL-2.0
// Shadow casters that need more than the plain pipeline: alpha tested ones,
// which drop their clipped texels, and skinned ones, which cast where their
// bones put them.
#include "DiligentGpuTestFixture.h"

#include <array>

using namespace SagaEngine::Render::Backend;
using namespace SagaEngine::Render::Scene;

namespace
{

namespace EngineRender = ::SagaEngine::Render;
using ::SagaEngine::Math::Mat4;

/// A lit receiver quad and a small cube above it, lit so the cube's shadow
/// falls on the quad.
[[nodiscard]] RenderView MakeCasterView(EngineRender::World::MeshId receiverMesh,
                                        EngineRender::World::MaterialId receiverMaterial,
                                        EngineRender::World::MeshId casterMesh,
                                        EngineRender::World::MaterialId casterMaterial,
                                        bool shadows)
{
    RenderView view{};
    view.lighting.directionalEnabled = true;
    view.lighting.shadowsEnabled = shadows;
    view.lighting.directional.direction = {0.35f, -0.15f, -1.0f};
    view.lighting.directional.intensity = 1.0f;
    view.lighting.ambient.intensity = 0.25f;

    DrawItem receiver{};
    receiver.mesh = receiverMesh;
    receiver.material = receiverMaterial;
    view.drawItems.push_back(receiver);

    DrawItem caster{};
    caster.mesh = casterMesh;
    caster.material = casterMaterial;
    caster.model = Mat4::FromTranslation({0.0f, 0.0f, 0.65f}) *
                   Mat4::FromScale({0.35f, 0.35f, 0.35f});
    view.drawItems.push_back(caster);
    return view;
}

[[nodiscard]] EngineRender::MaterialRuntime MakeAlphaTestedMaterial(
    std::uint64_t id, EngineRender::TextureHandle albedo, float baseAlpha)
{
    auto material = SagaTests::Render::MakeMaterial(id,
                                                    albedo,
                                                    EngineRender::MaterialCullMode::Back,
                                                    EngineRender::OpaqueShadingModel::LitDiffuse);
    material.renderQueue = EngineRender::MaterialRenderQueue::AlphaTest;
    material.alphaTestThreshold = 0.5f;
    material.baseColor.w = baseAlpha;
    return material;
}

} // namespace

TEST_F(DiligentGPU, AlphaTestedCasterDropsClippedTexelsFromTheShadow)
{
    const auto receiverMesh = m_Backend.CreateMesh(
        SagaTests::Render::BuildQuadMeshAsset(1.7f, 0.0f, "AlphaShadowReceiver"));
    const auto casterMesh = m_Backend.CreateMesh(
        SagaTests::Render::BuildIndexedCubeMeshAsset("AlphaShadowCaster"));
    ASSERT_NE(receiverMesh, EngineRender::World::MeshId::kInvalid);
    ASSERT_NE(casterMesh, EngineRender::World::MeshId::kInvalid);

    EngineRender::TextureHandle groundTex = EngineRender::TextureHandle::kInvalid;
    const auto groundMat = CreateSolidMaterial(
        470u, {210u, 210u, 210u, 255u}, &groundTex, EngineRender::OpaqueShadingModel::LitDiffuse);
    ASSERT_NE(groundMat, EngineRender::World::MaterialId::kInvalid);

    const auto clearPixels = SagaTests::Render::SolidTexturePixels({180u, 180u, 180u, 0u});
    const auto solidPixels = SagaTests::Render::SolidTexturePixels({180u, 180u, 180u, 255u});
    const auto clearTex = m_Backend.CreateTexture(1u, 1u, clearPixels.data());
    const auto solidTex = m_Backend.CreateTexture(1u, 1u, solidPixels.data());
    ASSERT_NE(clearTex, EngineRender::TextureHandle::kInvalid);
    ASSERT_NE(solidTex, EngineRender::TextureHandle::kInvalid);

    struct Case
    {
        const char* name;
        EngineRender::TextureHandle albedo;
        float baseAlpha;
        bool casts;
    };
    // Without an albedo the caster reads a white texture, so only its base
    // colour decides.
    const std::array<Case, 4> cases{{
        {"clear albedo", clearTex, 1.0f, false},
        {"solid albedo", solidTex, 1.0f, true},
        {"no albedo, clear base colour", EngineRender::TextureHandle::kInvalid, 0.0f, false},
        {"no albedo, solid base colour", EngineRender::TextureHandle::kInvalid, 1.0f, true},
    }};

    const auto camera = SagaTests::Render::MakeCamera();
    std::uint64_t id = 471u;
    for (const auto& testCase : cases)
    {
        SCOPED_TRACE(testCase.name);
        const auto casterMat = m_Backend.CreateMaterial(
            MakeAlphaTestedMaterial(id++, testCase.albedo, testCase.baseAlpha));
        ASSERT_NE(casterMat, EngineRender::World::MaterialId::kInvalid);

        const auto lit = RenderAndCapture(
            camera, MakeCasterView(receiverMesh, groundMat, casterMesh, casterMat, false));
        const auto shadowed = RenderAndCapture(
            camera, MakeCasterView(receiverMesh, groundMat, casterMesh, casterMat, true));
        const auto diagnostics = m_Backend.LastFrameDiagnostics();
        const auto darker = SagaTests::Render::FindDarkerPixelCentroid(lit, shadowed, 18.0f);

        EXPECT_EQ(diagnostics.shadowPassExecuted, 1u);
        // Each caster is drawn once into every cascade it reaches.
        EXPECT_EQ(diagnostics.shadowPassDrawCalls, 2u * diagnostics.shadowCascades);
        if (testCase.casts)
            EXPECT_GT(darker.count, 80u);
        else
            EXPECT_LT(darker.count, 10u);
        m_Backend.DestroyMaterial(casterMat);
    }

    m_Backend.DestroyMaterial(groundMat);
    m_Backend.DestroyTexture(groundTex);
    m_Backend.DestroyTexture(clearTex);
    m_Backend.DestroyTexture(solidTex);
    m_Backend.DestroyMesh(receiverMesh);
    m_Backend.DestroyMesh(casterMesh);
}

TEST_F(DiligentGPU, SkinnedCasterCastsWhereItsBonesPutIt)
{
    const auto receiverMesh = m_Backend.CreateMesh(
        SagaTests::Render::BuildQuadMeshAsset(1.9f, 0.0f, "SkinnedShadowReceiver"));
    // Every vertex follows bone 1, so bone 0 must not be what moves it.
    auto casterAsset = SagaTests::Render::BuildIndexedCubeMeshAsset("SkinnedShadowCaster");
    for (auto& vertex : casterAsset.lods[0].vertices)
    {
        vertex.boneIndices[0] = 1u;
        vertex.boneWeights[0] = 1.0f;
    }
    const auto casterMesh = m_Backend.CreateMesh(casterAsset);
    ASSERT_NE(receiverMesh, EngineRender::World::MeshId::kInvalid);
    ASSERT_NE(casterMesh, EngineRender::World::MeshId::kInvalid);

    EngineRender::TextureHandle tex = EngineRender::TextureHandle::kInvalid;
    const auto material = CreateSolidMaterial(
        480u, {215u, 215u, 215u, 255u}, &tex, EngineRender::OpaqueShadingModel::LitDiffuse);
    ASSERT_NE(material, EngineRender::World::MaterialId::kInvalid);

    // Bone 1 slides the cube along x; bone 0 stays zero.
    std::array<float, 32> bones{};
    const auto boneOffset = [&](float x) {
        const auto bone = Mat4::FromTranslation({x, 0.0f, 0.0f});
        std::copy(bone.Data(), bone.Data() + 16, bones.begin() + 16);
    };
    const auto makeView = [&](bool shadows) {
        auto view = MakeCasterView(receiverMesh, material, casterMesh, material, shadows);
        view.drawItems[1].boneMatrices = bones.data();
        view.drawItems[1].boneCount = 2u;
        return view;
    };

    const auto camera = SagaTests::Render::MakeCamera();
    boneOffset(-1.3f);
    const auto leftLit = RenderAndCapture(camera, makeView(false));
    const auto leftShadow = RenderAndCapture(camera, makeView(true));
    const auto diagnostics = m_Backend.LastFrameDiagnostics();
    boneOffset(1.3f);
    const auto rightLit = RenderAndCapture(camera, makeView(false));
    const auto rightShadow = RenderAndCapture(camera, makeView(true));

    const auto left = SagaTests::Render::FindDarkerPixelCentroid(leftLit, leftShadow, 18.0f);
    const auto right = SagaTests::Render::FindDarkerPixelCentroid(rightLit, rightShadow, 18.0f);
    EXPECT_EQ(diagnostics.shadowPassExecuted, 1u);
    // Each caster is drawn once into every cascade it reaches.
    EXPECT_EQ(diagnostics.shadowPassDrawCalls, 2u * diagnostics.shadowCascades);
    EXPECT_GT(left.count, 50u);
    EXPECT_GT(right.count, 50u);
    EXPECT_GT(right.x, left.x + 20.0f);

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(tex);
    m_Backend.DestroyMesh(receiverMesh);
    m_Backend.DestroyMesh(casterMesh);
}

TEST_F(DiligentGPU, SkinnedDrawBeforeAStaticOneKeepsBothPasses)
{
    const auto receiverMesh = m_Backend.CreateMesh(
        SagaTests::Render::BuildQuadMeshAsset(1.9f, 0.0f, "MixedShadowReceiver"));
    // Every vertex follows bone 0 in full.
    auto casterAsset = SagaTests::Render::BuildIndexedCubeMeshAsset("MixedShadowCaster");
    for (auto& vertex : casterAsset.lods[0].vertices)
        vertex.boneWeights[0] = 1.0f;
    const auto casterMesh = m_Backend.CreateMesh(casterAsset);
    ASSERT_NE(receiverMesh, EngineRender::World::MeshId::kInvalid);
    ASSERT_NE(casterMesh, EngineRender::World::MeshId::kInvalid);

    EngineRender::TextureHandle tex = EngineRender::TextureHandle::kInvalid;
    const auto material = CreateSolidMaterial(
        490u, {215u, 215u, 215u, 255u}, &tex, EngineRender::OpaqueShadingModel::LitDiffuse);
    ASSERT_NE(material, EngineRender::World::MaterialId::kInvalid);

    // An identity palette, so the skinned cube stays where its model puts it.
    const auto identity = Mat4::Identity();
    std::array<float, 16> bones{};
    std::copy(identity.Data(), identity.Data() + 16, bones.begin());

    // The skinned caster comes first, so the static receiver is bound after
    // a layout with bones in both the shadow pass and the opaque pass.
    const auto makeView = [&](bool shadows) {
        auto view = MakeCasterView(receiverMesh, material, casterMesh, material, shadows);
        std::swap(view.drawItems[0], view.drawItems[1]);
        view.drawItems[0].boneMatrices = bones.data();
        view.drawItems[0].boneCount = 1u;
        return view;
    };

    const auto camera = SagaTests::Render::MakeCamera();
    const auto lit = RenderAndCapture(camera, makeView(false));
    const auto shadowed = RenderAndCapture(camera, makeView(true));
    const auto diagnostics = m_Backend.LastFrameDiagnostics();
    const auto darker = SagaTests::Render::FindDarkerPixelCentroid(lit, shadowed, 18.0f);
    EXPECT_EQ(diagnostics.shadowPassExecuted, 1u);
    // Each caster is drawn once into every cascade it reaches.
    EXPECT_EQ(diagnostics.shadowPassDrawCalls, 2u * diagnostics.shadowCascades);
    EXPECT_EQ(diagnostics.mainPassDrawCalls, 2u);
    EXPECT_EQ(diagnostics.rejectedDrawItems, 0u);
    EXPECT_GT(darker.count, 50u);

    m_Backend.DestroyMaterial(material);
    m_Backend.DestroyTexture(tex);
    m_Backend.DestroyMesh(receiverMesh);
    m_Backend.DestroyMesh(casterMesh);
}
