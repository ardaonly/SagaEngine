// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Render/Assets/CookedRenderAssetLoader.h"

#include "SagaEngine/Render/Backend/IRenderBackend.h"
#include "SagaEngine/Render/Materials/MeshLodGenerator.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <limits>
#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <regex>
#include <sstream>
#include <string_view>
#include <utility>

namespace SagaEngine::Render
{
namespace
{

[[nodiscard]] MeshVec3 Subtract(const MeshVec3& a, const MeshVec3& b) noexcept
{
    return {a.x - b.x, a.y - b.y, a.z - b.z};
}

/// The outward normal of a triangle wound like the packager's primitives.
[[nodiscard]] MeshVec3 FaceNormal(const MeshVec3& a, const MeshVec3& b, const MeshVec3& c) noexcept
{
    const auto u = Subtract(b, a);
    const auto v = Subtract(c, a);
    const MeshVec3 cross{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const float length = std::sqrt(cross.x * cross.x + cross.y * cross.y + cross.z * cross.z);
    if (length <= 1.0e-12f) return {0.0f, 1.0f, 0.0f};
    return {cross.x / length, cross.y / length, cross.z / length};
}

/// Cooked primitives carry positions only. Gives each triangle its own corners
/// with the face's normal, so flat shapes such as boxes shade per side.
/// A mesh too large to split gets normals averaged at shared corners.
void ApplyFaceNormals(MeshLod& lod, std::size_t vertexBudget)
{
    if (lod.indices.size() <= vertexBudget)
    {
        std::vector<MeshVertex> flat;
        flat.reserve(lod.indices.size());
        for (std::size_t index = 0; index + 2 < lod.indices.size(); index += 3)
        {
            const auto& a = lod.vertices[lod.indices[index]];
            const auto& b = lod.vertices[lod.indices[index + 1]];
            const auto& c = lod.vertices[lod.indices[index + 2]];
            const auto normal = FaceNormal(a.position, b.position, c.position);
            for (const auto* corner : {&a, &b, &c})
            {
                auto vertex = *corner;
                vertex.normal = normal;
                flat.push_back(vertex);
            }
        }
        lod.vertices = std::move(flat);
        lod.indices.resize(lod.vertices.size());
        for (std::size_t index = 0; index < lod.indices.size(); ++index)
            lod.indices[index] = static_cast<std::uint32_t>(index);
        return;
    }
    std::vector<MeshVec3> sums(lod.vertices.size());
    for (std::size_t index = 0; index + 2 < lod.indices.size(); index += 3)
    {
        const auto normal = FaceNormal(lod.vertices[lod.indices[index]].position,
            lod.vertices[lod.indices[index + 1]].position, lod.vertices[lod.indices[index + 2]].position);
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            auto& sum = sums[lod.indices[index + corner]];
            sum = {sum.x + normal.x, sum.y + normal.y, sum.z + normal.z};
        }
    }
    for (std::size_t index = 0; index < lod.vertices.size(); ++index)
    {
        const auto& sum = sums[index];
        const float length = std::sqrt(sum.x * sum.x + sum.y * sum.y + sum.z * sum.z);
        if (length > 1.0e-12f)
            lod.vertices[index].normal = {sum.x / length, sum.y / length, sum.z / length};
    }
}

[[nodiscard]] std::uint64_t StableId(std::string_view value) noexcept
{
    std::uint64_t hash = 14695981039346656037ull;
    for (const unsigned char character : value)
    {
        hash ^= character;
        hash *= 1099511628211ull;
    }
    return hash;
}

template <typename Result>
void Fail(Result& result, std::string id, std::string message)
{
    result.diagnostics.push_back({std::move(id), std::move(message)});
}

[[nodiscard]] bool IsSha256(const std::string& value)
{
    static const std::regex pattern("^sha256:[0-9a-f]{64}$");
    return std::regex_match(value, pattern);
}

[[nodiscard]] std::string Sha256(const std::string& bytes)
{
    std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
    unsigned int length = 0;
    auto* context = EVP_MD_CTX_new();
    if (context == nullptr || EVP_DigestInit_ex(context, EVP_sha256(), nullptr) != 1 ||
        EVP_DigestUpdate(context, bytes.data(), bytes.size()) != 1 ||
        EVP_DigestFinal_ex(context, digest.data(), &length) != 1)
    {
        if (context != nullptr) EVP_MD_CTX_free(context);
        return {};
    }
    EVP_MD_CTX_free(context);
    std::ostringstream output;
    output << "sha256:" << std::hex << std::setfill('0');
    for (unsigned int index = 0; index < length; ++index)
        output << std::setw(2) << static_cast<unsigned int>(digest[index]);
    return output.str();
}

template <typename Result>
[[nodiscard]] bool ReadArtifact(
    const std::filesystem::path& path,
    std::string_view expectedType,
    nlohmann::json& document,
    Result& result, std::string_view bytes)
{
    std::ifstream input;
    if (bytes.empty()) input.open(path, std::ios::binary);
    if (bytes.empty() && !input)
    {
        Fail(result, "RenderArtifact.FileMissing", "Cooked render artifact cannot be opened.");
        return false;
    }
    try
    {
        if (bytes.empty()) input >> document;
        else document = nlohmann::json::parse(bytes);
    }
    catch (const nlohmann::json::exception& exception)
    {
        Fail(result, "RenderArtifact.ParseFailed", exception.what());
        return false;
    }
    if (document.value("schemaVersion", 0) != 1)
    {
        Fail(result, "RenderArtifact.SchemaUnsupported", "Cooked render artifact schemaVersion must be 1.");
        return false;
    }
    if (document.value("artifactType", std::string{}) != expectedType)
    {
        Fail(result, "RenderArtifact.TypeMismatch", "Cooked render artifact type does not match the requested loader.");
        return false;
    }
    if (!document.contains("artifactId") || !document["artifactId"].is_string() ||
        document["artifactId"].get<std::string>().empty() || !document.contains("payload"))
    {
        Fail(result, "RenderArtifact.IdentityInvalid", "Cooked render artifact identity or payload is missing.");
        return false;
    }
    const auto contentHash = document.value("contentHash", std::string{});
    const auto sourceHash = document.value("sourceHash", std::string{});
    if (!IsSha256(contentHash) || !IsSha256(sourceHash))
    {
        Fail(result, "RenderArtifact.HashMalformed", "Artifact hashes must use lowercase sha256:<64 hex> tokens.");
        return false;
    }
    const auto canonicalPayload = document["payload"].dump(2) + "\n";
    if (Sha256(canonicalPayload) != contentHash)
    {
        Fail(result, "RenderArtifact.ContentHashMismatch", "Artifact payload does not match contentHash.");
        return false;
    }
    return true;
}

/// Reads an optional number from 0 to 1. A missing key keeps `value`.
[[nodiscard]] bool ReadUnitInterval(const nlohmann::json& payload, const char* key, float& value)
{
    if (!payload.contains(key))
        return true;
    const auto& number = payload[key];
    if (!number.is_number())
        return false;
    const double read = number.get<double>();
    if (!(read >= 0.0 && read <= 1.0))
        return false;
    value = static_cast<float>(read);
    return true;
}

Resources::StaticGeometryResult ReadTriangles(
    const nlohmann::json& payload, MeshLod& lod, MeshVec3& lo, MeshVec3& hi)
{
    if (!payload.contains("verticesF32") || !payload["verticesF32"].is_string() ||
        !payload.contains("indicesU32") || !payload["indicesU32"].is_string())
        return Resources::StaticGeometryResult::InvalidBuffer;
    Resources::StaticModel model;
    const auto status = Resources::DecodeStaticModelGeometry(
        payload["verticesF32"].get_ref<const std::string&>(),
        payload["indicesU32"].get_ref<const std::string&>(), model);
    if (status != Resources::StaticGeometryResult::Success)
        return status;

    lod.indices = std::move(model.indices);
    lod.vertices.reserve(model.vertices.size());
    for (const auto& v : model.vertices)
    {
        auto& vertex = lod.vertices.emplace_back();
        vertex.position = {v[0], v[1], v[2]};
        vertex.normal = {v[3], v[4], v[5]};
        vertex.uv0 = {v[6], v[7]};
        lo = {std::min(lo.x, v[0]), std::min(lo.y, v[1]), std::min(lo.z, v[2])};
        hi = {std::max(hi.x, v[0]), std::max(hi.y, v[1]), std::max(hi.z, v[2])};
    }
    if (payload.contains("jointsU8") || payload.contains("weightsF32"))
    {
        if (!payload.contains("jointsU8") || !payload["jointsU8"].is_string() ||
            !payload.contains("weightsF32") || !payload["weightsF32"].is_string())
            return Resources::StaticGeometryResult::InvalidBuffer;
        const auto influences = Resources::DecodeSkin(payload["jointsU8"].get_ref<const std::string&>(),
            payload["weightsF32"].get_ref<const std::string&>(), lod.vertices.size());
        if (influences.empty()) return Resources::StaticGeometryResult::InvalidBuffer;
        for (std::size_t index = 0; index < influences.size(); ++index)
        {
            auto& vertex = lod.vertices[index];
            for (std::size_t lane = 0; lane < 4; ++lane)
            {
                vertex.boneIndices[lane] = influences[index].joints[lane];
                vertex.boneWeights[lane] = influences[index].weights[lane];
            }
        }
    }
    return Resources::StaticGeometryResult::Success;
}

bool ReadAlbedo(const nlohmann::json& image, CookedMaterialLoadResult& result)
{
    if (!image.is_object() || !image.contains("width") || !image["width"].is_number_unsigned() ||
        !image.contains("height") || !image["height"].is_number_unsigned() ||
        !image.contains("rgba8") || !image["rgba8"].is_string())
        return false;
    const auto width = image["width"].get<std::uint64_t>();
    const auto height = image["height"].get<std::uint64_t>();
    result.albedoRgba = Resources::DecodeStaticModelAlbedo(
        width, height, image["rgba8"].get_ref<const std::string&>());
    if (result.albedoRgba.empty())
        return false;
    result.albedoWidth = static_cast<std::uint32_t>(width);
    result.albedoHeight = static_cast<std::uint32_t>(height);
    return true;
}

} // namespace

bool CookedMaterialLoadResult::UploadAlbedo(Backend::IRenderBackend& backend,
                                            std::vector<TextureHandle>& owned)
{
    if (!Succeeded())
        return false;
    if (albedoRgba.empty())
        return true;
    Backend::TextureUploadDesc upload{};
    upload.width = albedoWidth;
    upload.height = albedoHeight;
    upload.rgba = albedoRgba.data();
    upload.colorSpace = Backend::TextureColorSpace::Srgb;
    const auto texture = backend.UploadTexture(upload);
    if (texture == TextureHandle::kInvalid)
        return false;
    owned.push_back(texture);
    material.textures[static_cast<std::size_t>(MaterialTextureSlot::Albedo)] = texture;
    return true;
}

CookedMeshLoadResult LoadCookedMeshArtifact(const std::filesystem::path& artifactPath, std::string_view bytes)
{
    CookedMeshLoadResult result;
    nlohmann::json document;
    if (!ReadArtifact(artifactPath, "renderer.mesh", document, result, bytes))
        return result;

    const auto& payload = document["payload"];
    const bool triangles = payload.is_object() && payload.contains("primitive") &&
                           payload["primitive"] == "triangles";
    if (!triangles && (!payload.is_object() || !payload.contains("vertices") ||
        !payload.contains("indices") || !payload["vertices"].is_array() || !payload["indices"].is_array()))
    {
        Fail(result, "RenderArtifact.MeshPayloadInvalid", "Mesh payload needs vertices and indices arrays.");
        return result;
    }

    const std::string artifactId = document["artifactId"].get<std::string>();
    MeshLod& lod = result.asset.lods[0];
    MeshVec3 minimum{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                     std::numeric_limits<float>::max()};
    MeshVec3 maximum{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                     std::numeric_limits<float>::lowest()};
    bool invalidIndex = false;
    try
    {
        if (triangles)
        {
            const auto status = ReadTriangles(payload, lod, minimum, maximum);
            invalidIndex = status == Resources::StaticGeometryResult::InvalidIndex;
            if (status == Resources::StaticGeometryResult::InvalidBuffer)
            {
                Fail(result, "RenderArtifact.MeshPayloadInvalid", "Invalid packed triangle data.");
                return result;
            }
        }
        else
        {
            for (const auto& vertexValue : payload["vertices"])
            {
                if (!vertexValue.is_array() || vertexValue.size() != 3)
                {
                    Fail(result, "RenderArtifact.MeshPayloadInvalid", "Mesh vertex must have three numbers.");
                    return result;
                }
                const auto x = vertexValue[0].get<double>();
                const auto y = vertexValue[1].get<double>();
                const auto z = vertexValue[2].get<double>();
                const auto finiteFloat = [](double value) {
                    return std::isfinite(value) && std::abs(value) <= std::numeric_limits<float>::max();
                };
                if (!finiteFloat(x) || !finiteFloat(y) || !finiteFloat(z))
                {
                    Fail(result, "RenderArtifact.MeshNonFinite", "Mesh vertices must contain finite values.");
                    return result;
                }
                MeshVertex vertex{};
                vertex.position = {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
                vertex.normal = {0.0f, 1.0f, 0.0f};
                vertex.tangent = {1.0f, 0.0f, 0.0f};
                lod.vertices.push_back(vertex);
                minimum.x = std::min(minimum.x, vertex.position.x);
                minimum.y = std::min(minimum.y, vertex.position.y);
                minimum.z = std::min(minimum.z, vertex.position.z);
                maximum.x = std::max(maximum.x, vertex.position.x);
                maximum.y = std::max(maximum.y, vertex.position.y);
                maximum.z = std::max(maximum.z, vertex.position.z);
            }
            for (const auto& index : payload["indices"])
            {
                const auto value = index.get<std::uint32_t>();
                if (value >= lod.vertices.size())
                {
                    invalidIndex = true;
                    break;
                }
                lod.indices.push_back(value);
            }
        }
    }
    catch (const nlohmann::json::exception& exception)
    {
        Fail(result, "RenderArtifact.MeshPayloadInvalid", exception.what());
        return result;
    }
    if (invalidIndex || lod.vertices.empty() || lod.indices.empty() ||
        lod.vertices.size() > kMaxMeshVerticesPerLod || lod.indices.size() > kMaxMeshIndicesPerLod)
    {
        Fail(result, "RenderArtifact.MeshBoundsInvalid", "Mesh payload is empty, over budget, or has invalid indices.");
        return result;
    }

    // Coarser levels come from the vertices and indices as cooked. Cooked
    // primitives then give each level its own face normals; models keep the
    // normals they were cooked with.
    result.asset.lodCount = 1;
    (void)GenerateMeshLods(result.asset);
    for (std::uint8_t level = 0; level < result.asset.lodCount; ++level)
    {
        auto& each = result.asset.lods[level];
        if (!triangles)
            ApplyFaceNormals(each, kMaxMeshVerticesPerLod);
        each.vertexCountHint = static_cast<std::uint32_t>(each.vertices.size());
        each.indexCountHint = static_cast<std::uint32_t>(each.indices.size());
        each.approxGpuBytes = each.vertices.size() * sizeof(MeshVertex) +
                              each.indices.size() * sizeof(std::uint32_t);
        each.submeshes = {{0u, each.indexCountHint, 0u, artifactId}};
    }
    result.asset.meshId = StableId(artifactId);
    result.asset.debugName = artifactId;
    result.asset.rootBounds.centre = {(minimum.x + maximum.x) * 0.5f,
                                      (minimum.y + maximum.y) * 0.5f,
                                      (minimum.z + maximum.z) * 0.5f};
    result.asset.rootBounds.halfExtents = {(maximum.x - minimum.x) * 0.5f,
                                           (maximum.y - minimum.y) * 0.5f,
                                           (maximum.z - minimum.z) * 0.5f};
    return result;
}

CookedRigLoadResult LoadCookedRigArtifact(const std::filesystem::path& artifactPath, std::string_view bytes)
{
    CookedRigLoadResult result;
    nlohmann::json document;
    if (!ReadArtifact(artifactPath, "animation.rig", document, result, bytes))
        return result;
    result.artifactId = document["artifactId"].get<std::string>();
    result.contentHash = document["contentHash"].get<std::string>();
    if (auto rig = Resources::DecodeCharacterRig(document["payload"].dump()))
        result.rig = std::move(*rig);
    else
        Fail(result, "RenderArtifact.RigPayloadInvalid", "The character's joints or animations are damaged.");
    return result;
}

CookedMaterialLoadResult LoadCookedMaterialArtifact(
    const std::filesystem::path& artifactPath,
    ShaderTemplateHandle solidShaderHandle, std::string_view bytes)
{
    CookedMaterialLoadResult result;
    nlohmann::json document;
    if (!ReadArtifact(artifactPath, "renderer.material", document, result, bytes))
        return result;

    const auto& payload = document["payload"];
    if (!payload.is_object() ||
        !payload.contains("baseColor") || !payload["baseColor"].is_array() ||
        payload["baseColor"].size() != 4 || solidShaderHandle == ShaderTemplateHandle::kInvalid)
    {
        Fail(result, "RenderArtifact.MaterialPayloadInvalid",
             "Material payload requires renderer.solid, RGBA baseColor, and a resolved shader handle.");
        return result;
    }
    if (payload.value("shader", std::string{}) != "renderer.solid")
    {
        Fail(result, "RenderArtifact.ShaderUnsupported", "Material shader identity must be renderer.solid.");
        return result;
    }
    try
    {
        const std::string artifactId = document["artifactId"].get<std::string>();
        result.material = MakeErrorMaterial();
        result.material.materialId = StableId(artifactId);
        result.material.shaderHandle = solidShaderHandle;
        // renderer.solid is a solid colour with metal/roughness shading, so
        // it catches the sun's highlight. Both values are optional in the
        // payload; the defaults read as plain painted plastic.
        result.material.shadingModel = OpaqueShadingModel::LitPBR;
        result.material.metallic = kSolidDefaultMetallic;
        result.material.roughness = kSolidDefaultRoughness;
        if (!ReadUnitInterval(payload, "metallic", result.material.metallic) ||
            !ReadUnitInterval(payload, "roughness", result.material.roughness) ||
            !ReadUnitInterval(payload, "clearCoat", result.material.clearCoat) ||
            !ReadUnitInterval(payload, "clearCoatRoughness", result.material.clearCoatRoughness))
        {
            Fail(result,
                 "RenderArtifact.MaterialSurfaceInvalid",
                 "metallic, roughness, clearCoat and clearCoatRoughness must be numbers from 0 to "
                 "1.");
            result.material = MakeErrorMaterial();
            return result;
        }
        if (payload.contains("albedo") && !ReadAlbedo(payload["albedo"], result))
        {
            Fail(result, "RenderArtifact.AlbedoInvalid", "Invalid RGBA8 base colour image.");
            return result;
        }
        // A sprite shows its picture as painted: unlit, see-through where
        // the picture is, from both sides, casting and taking no shadow.
        if (payload.contains("surface"))
        {
            if (payload["surface"] != "sprite")
            {
                Fail(result, "RenderArtifact.MaterialSurfaceInvalid",
                     "surface must be \"sprite\" when it is given.");
                result.material = MakeErrorMaterial();
                return result;
            }
            result.material.shadingModel = OpaqueShadingModel::Unlit;
            result.material.renderQueue = MaterialRenderQueue::Transparent;
            result.material.cullMode = MaterialCullMode::None;
            result.material.writesDepth = false;
            result.material.receivesShadows = false;
            result.material.castsShadows = false;
            result.material.receivesDecals = false;
        }
        const auto x = payload["baseColor"][0].get<double>();
        const auto y = payload["baseColor"][1].get<double>();
        const auto z = payload["baseColor"][2].get<double>();
        const auto w = payload["baseColor"][3].get<double>();
        result.material.vectors[0] = {static_cast<float>(x), static_cast<float>(y),
                                      static_cast<float>(z), static_cast<float>(w)};
        const auto& color = result.material.vectors[0];
        result.material.baseColor = color;
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) || !std::isfinite(w) ||
            std::abs(x) > std::numeric_limits<float>::max() || std::abs(y) > std::numeric_limits<float>::max() ||
            std::abs(z) > std::numeric_limits<float>::max() || std::abs(w) > std::numeric_limits<float>::max())
        {
            Fail(result, "RenderArtifact.MaterialNonFinite", "Material values must be finite.");
            result.material = MakeErrorMaterial();
        }
    }
    catch (const nlohmann::json::exception& exception)
    {
        Fail(result, "RenderArtifact.MaterialPayloadInvalid", exception.what());
    }
    return result;
}

} // namespace SagaEngine::Render
