// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Render/Assets/CookedRenderAssetLoader.h>
#include <SagaEngine/Render/Backend/IRenderBackend.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>

#include <array>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <vector>

namespace
{

std::string Sha256(const std::string& value)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    auto* context = EVP_MD_CTX_new();
    EXPECT_NE(context, nullptr);
    EXPECT_EQ(EVP_DigestInit_ex(context, EVP_sha256(), nullptr), 1);
    EXPECT_EQ(EVP_DigestUpdate(context, value.data(), value.size()), 1);
    EXPECT_EQ(EVP_DigestFinal_ex(context, digest.data(), &length), 1);
    EVP_MD_CTX_free(context);
    std::ostringstream output;
    output << "sha256:" << std::hex << std::setfill('0');
    for (unsigned int index = 0; index < length; ++index)
        output << std::setw(2) << static_cast<unsigned int>(digest[index]);
    return output.str();
}

std::filesystem::path WriteArtifact(std::string name, std::string type, nlohmann::json payload)
{
    auto document = nlohmann::json{
        {"schemaVersion", 1}, {"artifactId", "fixture." + name}, {"artifactType", type},
        {"contentHash", Sha256(payload.dump(2) + "\n")},
        {"sourceHash", "sha256:" + std::string(64, '1')}, {"payload", std::move(payload)}};
    const auto path = std::filesystem::temp_directory_path() / ("saga-cooked-" + name + ".json");
    std::ofstream(path) << document.dump(2) << '\n';
    return path;
}

nlohmann::json MeshPayload()
{
    return {{"primitive", "plane"},
            {"vertices", {{-1, 0, -1}, {1, 0, -1}, {1, 0, 1}, {-1, 0, 1}}},
            {"indices", {0, 1, 2, 0, 2, 3}}};
}

TEST(CookedRenderAssetLoader, LoadsValidatedMeshAndMaterial)
{
    const auto meshPath = WriteArtifact("mesh", "renderer.mesh", MeshPayload());
    const auto materialPath = WriteArtifact("material", "renderer.material",
                                             {{"baseColor", {0.2, 0.4, 0.8, 1.0}}, {"shader", "renderer.solid"}});
    EXPECT_TRUE(SagaEngine::Render::LoadCookedMeshArtifact(meshPath).Succeeded());
    EXPECT_TRUE(SagaEngine::Render::LoadCookedMaterialArtifact(materialPath,
        static_cast<SagaEngine::Render::ShaderTemplateHandle>(7u)).Succeeded());
    std::filesystem::remove(meshPath);
    std::filesystem::remove(materialPath);
}

TEST(CookedRenderAssetLoader, KeepsTheJointsOfACharacterAndReadsItsAnimations)
{
    using namespace SagaEngine::Render;
    nlohmann::json mesh = {{"primitive", "triangles"}, {"indicesU32", "AAAAAAEAAAACAAAA"},
        {"verticesF32", "AAAAAAAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAA"
                        "AACAPwAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/"},
        {"jointsU8", "AQAAAAIBAAAAAAAA"},
        {"weightsF32", "AACAPwAAAAAAAAAAAAAAAAAAQD8AAIA+AAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAA"}};
    auto path = WriteArtifact("skinned-model", "renderer.mesh", mesh);
    const auto loaded = LoadCookedMeshArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    const auto& vertex = loaded.asset.lods[0].vertices.at(1);
    EXPECT_EQ(vertex.boneIndices[0], 2);
    EXPECT_EQ(vertex.boneIndices[1], 1);
    EXPECT_FLOAT_EQ(vertex.boneWeights[0], 0.75f);
    EXPECT_FLOAT_EQ(vertex.boneWeights[1], 0.25f);
    mesh.erase("weightsF32");
    path = WriteArtifact("skinned-model", "renderer.mesh", mesh);
    EXPECT_FALSE(LoadCookedMeshArtifact(path).Succeeded());
    std::filesystem::remove(path);

    auto rig = nlohmann::json::parse(R"({
         "joints": [
          {
           "name": "Hip",
           "parent": -1
          },
          {
           "name": "Head",
           "parent": 0
          }
         ],
         "restF32": "AAAAAAAAgD8AAAAAAAAAAAAAAAAAAAAAAACAPwAAgD8AAIA/AACAPwAAAAAAAAA/AAAAAAAAAAAAAAAAAAAAAAAAgD8AAIA/AACAPwAAgD8=",
         "inverseBindF32": "AACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAgL8AAAAAAACAPwAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAwL8AAAAA",
         "clips": [
          {
           "name": "Walk",
           "loop": true,
           "durationMicros": 2000000,
           "channels": [
            {
             "joint": 0,
             "target": "position",
             "timesF32": "AAAAAAAAAEA=",
             "valuesF32": "AAAAAAAAgD8AAAAAAAAAAAAAAEAAAAAA"
            }
           ]
          }
         ]
        })");
    path = WriteArtifact("hero-rig", "animation.rig", rig);
    const auto character = LoadCookedRigArtifact(path);
    ASSERT_TRUE(character.Succeeded()) << character.diagnostics.front().message;
    EXPECT_EQ(character.artifactId, "fixture.hero-rig");
    EXPECT_EQ(character.contentHash, Sha256(rig.dump(2) + "\n"));
    ASSERT_EQ(character.rig.skeleton.joints.size(), 2u);
    ASSERT_EQ(character.rig.clips.size(), 1u);
    EXPECT_EQ(character.rig.clips[0].name, "Walk");
    EXPECT_FLOAT_EQ(character.rig.clips[0].duration, 2.0f);
    rig["clips"][0]["channels"][0]["joint"] = 9;
    path = WriteArtifact("hero-rig", "animation.rig", rig);
    EXPECT_FALSE(LoadCookedRigArtifact(path).Succeeded());
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, KeepsModelNormalsUvsAndAlbedoAndRejectsInvalidBuffers)
{
    using namespace SagaEngine::Render;
    // Three XY positions with deliberately non-face normals, followed by UVs.
    nlohmann::json mesh = {{"primitive", "triangles"}, {"indicesU32", "AAAAAAEAAAACAAAA"},
        {"verticesF32", "AAAAAAAAAAAAAAAAAAAAAAAAgD8AAAAAAAAAAAAAAAAAAIA/AAAAAAAAAAAAAAAA"
                        "AACAPwAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/AAAAAAAAAAAAAIA/"}};
    auto path = WriteArtifact("static-model", "renderer.mesh", mesh);
    const auto loaded = LoadCookedMeshArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    const auto& lod = loaded.asset.lods[0];
    ASSERT_EQ(lod.vertices.size(), 3u);
    ASSERT_EQ(lod.indices.size(), 3u);
    EXPECT_FLOAT_EQ(lod.vertices[0].normal.y, 1.0f);
    EXPECT_FLOAT_EQ(lod.vertices[1].uv0.u, 1.0f);
    EXPECT_FLOAT_EQ(lod.vertices[2].uv0.v, 1.0f);
    mesh["indicesU32"] = "AAAAAAEAAAADAAAA";
    path = WriteArtifact("static-model", "renderer.mesh", mesh);
    const auto outOfBounds = LoadCookedMeshArtifact(path);
    ASSERT_FALSE(outOfBounds.diagnostics.empty());
    EXPECT_EQ(outOfBounds.diagnostics.front().diagnosticId, "RenderArtifact.MeshBoundsInvalid");
    mesh["indicesU32"] = "AAAA!AAEAAAACAAAA";
    path = WriteArtifact("static-model", "renderer.mesh", mesh);
    const auto malformed = LoadCookedMeshArtifact(path);
    ASSERT_FALSE(malformed.diagnostics.empty());
    EXPECT_EQ(malformed.diagnostics.front().diagnosticId, "RenderArtifact.MeshPayloadInvalid");
    std::filesystem::remove(path);

    const auto shader = static_cast<ShaderTemplateHandle>(7u);
    nlohmann::json material = {{"baseColor", {1, 1, 1, 1}}, {"shader", "renderer.solid"},
        {"albedo", {{"width", 1}, {"height", 1}, {"rgba8", "/wAA/w=="}}}};
    path = WriteArtifact("model-surface", "renderer.material", material);
    auto surface = LoadCookedMaterialArtifact(path, shader);
    ASSERT_TRUE(surface.Succeeded());
    EXPECT_EQ(surface.albedoRgba, (std::vector<std::uint8_t>{255, 0, 0, 255}));
    Backend::NullRenderBackend backend;
    std::vector<TextureHandle> owned;
    ASSERT_TRUE(surface.UploadAlbedo(backend, owned));
    ASSERT_EQ(owned.size(), 1u);
    EXPECT_EQ(surface.material.textures[static_cast<std::size_t>(MaterialTextureSlot::Albedo)], owned.front());
    const auto handle = backend.CreateMaterial(surface.material);
    backend.DestroyMaterial(handle);
    backend.DestroyTexture(owned.front());

    material["albedo"]["rgba8"] = "/wAA/x==";
    path = WriteArtifact("model-surface", "renderer.material", material);
    EXPECT_FALSE(LoadCookedMaterialArtifact(path, shader).Succeeded());
    material["albedo"]["rgba8"] = "/wAA/w==";
    material["albedo"]["height"] = 2;
    path = WriteArtifact("model-surface", "renderer.material", material);
    EXPECT_FALSE(LoadCookedMaterialArtifact(path, shader).Succeeded());
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, ShadesSolidMaterialsWithMetalRoughness)
{
    using SagaEngine::Render::LoadCookedMaterialArtifact;
    using SagaEngine::Render::OpaqueShadingModel;
    using SagaEngine::Render::ShaderTemplateHandle;
    const auto handle = static_cast<ShaderTemplateHandle>(7u);

    const auto plainPath = WriteArtifact("surface-default",
                                         "renderer.material",
                                         {{"baseColor", {0.5, 0.5, 0.5, 1.0}},
                                          {"shader", "renderer.solid"}});
    const auto plain = LoadCookedMaterialArtifact(plainPath, handle);
    ASSERT_TRUE(plain.Succeeded());
    EXPECT_EQ(plain.material.shadingModel, OpaqueShadingModel::LitPBR);
    EXPECT_FLOAT_EQ(plain.material.metallic, SagaEngine::Render::kSolidDefaultMetallic);
    EXPECT_FLOAT_EQ(plain.material.roughness, SagaEngine::Render::kSolidDefaultRoughness);
    EXPECT_FLOAT_EQ(plain.material.clearCoat, 0.0f);
    EXPECT_FLOAT_EQ(plain.material.clearCoatRoughness, 0.1f);

    const auto metalPath = WriteArtifact("surface-metal",
                                         "renderer.material",
                                         {{"baseColor", {0.9, 0.7, 0.3, 1.0}},
                                          {"metallic", 1},
                                          {"roughness", 0.25},
                                          {"clearCoat", 1},
                                          {"clearCoatRoughness", 0.05},
                                          {"shader", "renderer.solid"}});
    const auto metal = LoadCookedMaterialArtifact(metalPath, handle);
    ASSERT_TRUE(metal.Succeeded());
    EXPECT_FLOAT_EQ(metal.material.metallic, 1.0f);
    EXPECT_FLOAT_EQ(metal.material.roughness, 0.25f);
    EXPECT_FLOAT_EQ(metal.material.clearCoat, 1.0f);
    EXPECT_FLOAT_EQ(metal.material.clearCoatRoughness, 0.05f);

    for (const char* key : {"roughness", "clearCoat", "clearCoatRoughness"})
    {
        for (const auto& bad : {nlohmann::json(1.5), nlohmann::json(-0.1), nlohmann::json("rough")})
        {
            const auto badPath = WriteArtifact(
                "surface-bad",
                "renderer.material",
                {{"baseColor", {1, 1, 1, 1}}, {key, bad}, {"shader", "renderer.solid"}});
            const auto rejected = LoadCookedMaterialArtifact(badPath, handle);
            ASSERT_FALSE(rejected.Succeeded()) << key << " " << bad.dump();
            EXPECT_EQ(rejected.diagnostics[0].diagnosticId,
                      "RenderArtifact.MaterialSurfaceInvalid");
            std::filesystem::remove(badPath);
        }
    }
    std::filesystem::remove(plainPath);
    std::filesystem::remove(metalPath);
}

TEST(CookedRenderAssetLoader, GivesEachSideOfABoxItsOwnNormal)
{
    // A unit box wound like the packager's primitives.
    const auto path = WriteArtifact("box", "renderer.mesh",
        {{"primitive", "box"},
         {"vertices", {{-0.5, -0.5, -0.5}, {0.5, -0.5, -0.5}, {0.5, 0.5, -0.5}, {-0.5, 0.5, -0.5},
                       {-0.5, -0.5, 0.5}, {0.5, -0.5, 0.5}, {0.5, 0.5, 0.5}, {-0.5, 0.5, 0.5}}},
         {"indices", {0, 2, 1, 0, 3, 2, 4, 5, 6, 4, 6, 7, 0, 1, 5, 0, 5, 4,
                      3, 7, 6, 3, 6, 2, 0, 4, 7, 0, 7, 3, 1, 2, 6, 1, 6, 5}}});
    const auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    const auto& lod = loaded.asset.lods[0];
    ASSERT_EQ(lod.vertices.size(), 36U);
    ASSERT_EQ(lod.indices.size(), 36U);
    int up = 0;
    for (const auto& vertex : lod.vertices)
    {
        // Every normal points out of the box, away from its centre.
        const auto& n = vertex.normal;
        const auto& p = vertex.position;
        EXPECT_NEAR(n.x * n.x + n.y * n.y + n.z * n.z, 1.0f, 1.0e-5f);
        EXPECT_GT(n.x * p.x + n.y * p.y + n.z * p.z, 0.0f);
        if (n.y > 0.99f) ++up;
    }
    EXPECT_EQ(up, 6) << "only the top side faces up";
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, GivesADetailedMeshCoarserLevelsWithTheirOwnNormals)
{
    // A welded sphere of radius 1 with 2,304 triangles, as the packager
    // cooks positions and indices.
    constexpr int kAround = 48;
    constexpr int kDown = 25;
    constexpr double kPi = 3.141592653589793;
    nlohmann::json vertices = nlohmann::json::array({{0.0, 1.0, 0.0}});
    for (int ring = 1; ring < kDown; ++ring)
        for (int step = 0; step < kAround; ++step)
        {
            const double theta = kPi * ring / kDown;
            const double phi = 2.0 * kPi * step / kAround;
            vertices.push_back({std::sin(theta) * std::cos(phi),
                                std::cos(theta),
                                std::sin(theta) * std::sin(phi)});
        }
    vertices.push_back({0.0, -1.0, 0.0});
    const int bottom = static_cast<int>(vertices.size()) - 1;
    const auto at = [](int ring, int step) { return 1 + (ring - 1) * kAround + step % kAround; };
    nlohmann::json indices = nlohmann::json::array();
    for (int step = 0; step < kAround; ++step)
    {
        for (const int index : {0,
                                at(1, step + 1),
                                at(1, step),
                                bottom,
                                at(kDown - 1, step),
                                at(kDown - 1, step + 1)})
            indices.push_back(index);
    }
    for (int ring = 1; ring + 1 < kDown; ++ring)
        for (int step = 0; step < kAround; ++step)
            for (const int index : {at(ring, step),
                                    at(ring, step + 1),
                                    at(ring + 1, step + 1),
                                    at(ring, step),
                                    at(ring + 1, step + 1),
                                    at(ring + 1, step)})
                indices.push_back(index);
    const auto path = WriteArtifact(
        "sphere",
        "renderer.mesh",
        {{"primitive", "sphere"}, {"vertices", vertices}, {"indices", indices}});
    const auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    ASSERT_GE(loaded.asset.lodCount, 3u);
    for (std::uint8_t level = 0; level < loaded.asset.lodCount; ++level)
    {
        SCOPED_TRACE(static_cast<int>(level));
        const auto& lod = loaded.asset.lods[level];
        if (level > 0)
        {
            EXPECT_LT(lod.indices.size(), loaded.asset.lods[level - 1].indices.size());
            EXPECT_GT(lod.screenDistanceThreshold,
                      loaded.asset.lods[level - 1].screenDistanceThreshold);
        }
        // Every level shades per face like the first, outwards.
        ASSERT_EQ(lod.vertices.size(), lod.indices.size());
        for (const auto& vertex : lod.vertices)
        {
            const auto& n = vertex.normal;
            const auto& p = vertex.position;
            EXPECT_NEAR(n.x * n.x + n.y * n.y + n.z * n.z, 1.0f, 1.0e-4f);
            EXPECT_GT(n.x * p.x + n.y * p.y + n.z * p.z, 0.0f);
        }
        ASSERT_EQ(lod.submeshes.size(), 1u);
        EXPECT_EQ(lod.submeshes[0].indexCount, lod.indices.size());
        EXPECT_EQ(lod.indexCountHint, lod.indices.size());
    }
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, GivesADetailedModelCoarserLevelsThatKeepItsNormals)
{
    // A smooth sphere of radius 1 cooked as a model: positions, normals and
    // texture coordinates packed as little-endian floats.
    constexpr int kAround = 48;
    constexpr int kDown = 25;
    constexpr float kPi = 3.14159265f;
    std::vector<float> packed;
    const auto add = [&](float x, float y, float z, float u, float v) {
        packed.insert(packed.end(), {x, y, z, x, y, z, u, v});
    };
    add(0.0f, 1.0f, 0.0f, 0.5f, 0.0f);
    for (int ring = 1; ring < kDown; ++ring)
        for (int step = 0; step < kAround; ++step)
        {
            const float theta = kPi * ring / kDown;
            const float phi = 2.0f * kPi * step / kAround;
            add(std::sin(theta) * std::cos(phi), std::cos(theta), std::sin(theta) * std::sin(phi),
                static_cast<float>(step) / kAround, static_cast<float>(ring) / kDown);
        }
    add(0.0f, -1.0f, 0.0f, 0.5f, 1.0f);
    const auto bottom = static_cast<std::uint32_t>(packed.size() / 8 - 1);
    const auto at = [](int ring, int step) {
        return static_cast<std::uint32_t>(1 + (ring - 1) * kAround + step % kAround);
    };
    std::vector<std::uint32_t> indices;
    for (int step = 0; step < kAround; ++step)
        indices.insert(indices.end(), {0u, at(1, step + 1), at(1, step), bottom, at(kDown - 1, step),
                                       at(kDown - 1, step + 1)});
    for (int ring = 1; ring + 1 < kDown; ++ring)
        for (int step = 0; step < kAround; ++step)
            indices.insert(indices.end(), {at(ring, step), at(ring, step + 1), at(ring + 1, step + 1),
                                           at(ring, step), at(ring + 1, step + 1), at(ring + 1, step)});
    const auto base64 = [](const void* data, std::size_t size) {
        std::string text(4 * ((size + 2) / 3), '\0');
        EVP_EncodeBlock(reinterpret_cast<unsigned char*>(text.data()),
                        static_cast<const unsigned char*>(data), static_cast<int>(size));
        return text;
    };
    const auto path = WriteArtifact("smooth-sphere", "renderer.mesh",
        {{"primitive", "triangles"},
         {"verticesF32", base64(packed.data(), packed.size() * sizeof(float))},
         {"indicesU32", base64(indices.data(), indices.size() * sizeof(std::uint32_t))}});
    const auto loaded = SagaEngine::Render::LoadCookedMeshArtifact(path);
    ASSERT_TRUE(loaded.Succeeded());
    ASSERT_GE(loaded.asset.lodCount, 3u);
    for (std::uint8_t level = 1; level < loaded.asset.lodCount; ++level)
    {
        SCOPED_TRACE(static_cast<int>(level));
        const auto& lod = loaded.asset.lods[level];
        EXPECT_LT(lod.indices.size(), loaded.asset.lods[level - 1].indices.size());
        // Shared, smooth vertices that keep the normals they were cooked with.
        EXPECT_LT(lod.vertices.size(), lod.indices.size());
        for (const auto& vertex : lod.vertices)
        {
            const auto& n = vertex.normal;
            const auto& p = vertex.position;
            EXPECT_NEAR(n.x, p.x, 1.0e-6f);
            EXPECT_NEAR(n.y, p.y, 1.0e-6f);
            EXPECT_NEAR(n.z, p.z, 1.0e-6f);
        }
        ASSERT_EQ(lod.submeshes.size(), 1u);
        EXPECT_EQ(lod.submeshes[0].indexCount, lod.indices.size());
    }
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, RejectsTamperedMalformedAndWrongTypeArtifacts)
{
    const auto path = WriteArtifact("tampered", "renderer.mesh", MeshPayload());
    auto document = nlohmann::json::parse(std::ifstream(path));
    document["payload"]["vertices"][0][0] = -2;
    std::ofstream(path) << document.dump(2) << '\n';
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(path).diagnostics[0].diagnosticId,
              "RenderArtifact.ContentHashMismatch");
    document["contentHash"] = "sha256:fixture";
    std::ofstream(path) << document.dump(2) << '\n';
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(path).diagnostics[0].diagnosticId,
              "RenderArtifact.HashMalformed");
    document["contentHash"] = Sha256(document["payload"].dump(2) + "\n");
    document["sourceHash"] = "sha256:source";
    std::ofstream(path) << document.dump(2) << '\n';
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(path).diagnostics[0].diagnosticId,
              "RenderArtifact.HashMalformed");
    document["sourceHash"] = "sha256:" + std::string(64, '1');
    document["artifactType"] = "renderer.material";
    std::ofstream(path) << document.dump(2) << '\n';
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(path).diagnostics[0].diagnosticId,
              "RenderArtifact.TypeMismatch");
    std::filesystem::remove(path);
}

TEST(CookedRenderAssetLoader, RejectsBoundsNonFiniteAndUnsupportedShader)
{
    auto bounds = MeshPayload();
    bounds["indices"][0] = 99;
    const auto boundsPath = WriteArtifact("bounds", "renderer.mesh", bounds);
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(boundsPath).diagnostics[0].diagnosticId,
              "RenderArtifact.MeshBoundsInvalid");
    auto nonFinite = MeshPayload();
    nonFinite["vertices"][0][0] = 1e100;
    const auto finitePath = WriteArtifact("finite", "renderer.mesh", nonFinite);
    EXPECT_EQ(SagaEngine::Render::LoadCookedMeshArtifact(finitePath).diagnostics[0].diagnosticId,
              "RenderArtifact.MeshNonFinite");
    const auto materialFinitePath = WriteArtifact("material-finite", "renderer.material",
        {{"baseColor", {1e100, 1, 1, 1}}, {"shader", "renderer.solid"}});
    EXPECT_EQ(SagaEngine::Render::LoadCookedMaterialArtifact(materialFinitePath,
        static_cast<SagaEngine::Render::ShaderTemplateHandle>(7u)).diagnostics[0].diagnosticId,
        "RenderArtifact.MaterialNonFinite");
    const auto shaderPath = WriteArtifact("shader", "renderer.material",
        {{"baseColor", {1, 1, 1, 1}}, {"shader", "sample.special"}});
    EXPECT_EQ(SagaEngine::Render::LoadCookedMaterialArtifact(shaderPath,
        static_cast<SagaEngine::Render::ShaderTemplateHandle>(7u)).diagnostics[0].diagnosticId,
        "RenderArtifact.ShaderUnsupported");
    std::filesystem::remove(boundsPath);
    std::filesystem::remove(finitePath);
    std::filesystem::remove(materialFinitePath);
    std::filesystem::remove(shaderPath);
}

TEST(CookedRenderAssetLoader, LoadsSagaPackagerProducedArtifact)
{
    const auto root = std::filesystem::temp_directory_path() / "saga-render-producer-consumer";
    std::filesystem::remove_all(root);
    auto tool = std::filesystem::path(SAGA_SOURCE_ROOT) / "Tools/SagaPackager/sagapack";
    const auto project = std::filesystem::path(SAGA_SOURCE_ROOT) / "Samples/StarterArena/StarterArena.sagaproj";
    std::ostringstream command;
#if defined(_WIN32)
    // cmd strips an opening quote from a command starting with a quoted executable.
    tool += ".cmd";
    command << "call ";
#endif
    command << std::quoted(tool.generic_string()) << " compile-assets --project " << std::quoted(project.generic_string())
            << " --out " << std::quoted(root.generic_string());
    ASSERT_EQ(std::system(command.str().c_str()), 0);
    const auto manifest = nlohmann::json::parse(std::ifstream(root / "manifests/current.json"));
    const auto iterator = std::find_if(manifest["artifacts"].begin(), manifest["artifacts"].end(),
        [](const auto& item) { return item["artifactType"] == "renderer.mesh"; });
    ASSERT_NE(iterator, manifest["artifacts"].end());
    const auto artifact = *iterator;
    EXPECT_TRUE(SagaEngine::Render::LoadCookedMeshArtifact(root / artifact["path"].get<std::string>()).Succeeded());
    std::filesystem::remove_all(root);
}

} // namespace
