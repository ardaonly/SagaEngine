// SPDX-License-Identifier: MPL-2.0
/// @file GltfMeshImporter.cpp
/// @brief glTF/GLB mesh importer producing `MeshAsset`.

#include "SagaEngine/Resources/Formats/GltfMeshImporter.h"
#include "GltfReader.h"

#include "SagaEngine/Math/PolarDecomposition.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"
#include "SagaEngine/Resources/Formats/LittleEndian.h"
#include "SagaEngine/Resources/Formats/StaticMeshNormals.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <stdexcept>
#include <utility>
#include <cstdio>

namespace SagaEngine::Resources {

namespace Gltf {

// ─── GLB constants ─────────────────────────────────────────────────────────

inline constexpr std::uint32_t kGlbMagic = 0x46546C67u; // "glTF"
inline constexpr std::uint32_t kGlbJsonChunkType = 0x4E4F534Au; // "JSON"
inline constexpr std::uint32_t kGlbBinChunkType  = 0x004E4942u; // "BIN\0"

// ─── glTF JSON helpers ─────────────────────────────────────────────────────

std::uint32_t Unsigned(const Json& v)
{
    if (!v.is_number_unsigned() || v.get<std::uint64_t>() > UINT32_MAX)
        throw std::runtime_error("invalid unsigned integer");
    return v.get<std::uint32_t>();
}

std::uint32_t Field(const Json& obj, const char* key, std::uint32_t fallback = 0)
{
    return obj.contains(key) ? Unsigned(obj.at(key)) : fallback;
}

float Accessor::Value(std::uint32_t element, unsigned axis) const
{
    const auto* p = data + element * stride + axis * width;
    if (width == 4)
    {
        const auto value = ReadLeFloat(p);
        if (!std::isfinite(value)) throw std::runtime_error("non-finite accessor value");
        return value;
    }
    int value = width == 1 ? p[0] : p[0] | (int{p[1]} << 8);
    const int range = width == 1 ? 256 : 65536;
    if (signedInteger && value >= range / 2) value -= range;
    if (!normalized) return static_cast<float>(value);
    const int maximum = signedInteger ? range / 2 - 1 : range - 1;
    return std::max(-1.f, static_cast<float>(value) / static_cast<float>(maximum));
}

Accessor ResolveAccessor(const Json& root, const std::vector<std::uint8_t>& bytes,
                         const Json& id, const char* type, std::size_t components,
                         std::size_t limit, Encoding encoding)
{
    const auto& a = root.at("accessors").at(Unsigned(id));
    const auto& view = root.at("bufferViews").at(Unsigned(a.at("bufferView")));
    const auto& buffer = root.at("buffers").at(0);
    const auto count = Unsigned(a.at("count"));
    const auto component = Unsigned(a.at("componentType"));
    const bool indices = encoding == Encoding::Index;
    const bool normalized = a.value("normalized", false);
    const bool signedInteger = component == 5120 || component == 5122;
    const bool unsignedInteger = component == 5121 || component == 5123;
    const bool packedUv = components == 2 && normalized && unsignedInteger;
    const bool packed = packedUv ||
        (encoding == Encoding::PositionOrUv && (signedInteger || unsignedInteger)) ||
        (encoding == Encoding::Direction && signedInteger && normalized) ||
        (encoding == Encoding::Joints && unsignedInteger && !normalized) ||
        (encoding == Encoding::Weights && unsignedInteger && normalized) ||
        (encoding == Encoding::Rotation && (signedInteger || unsignedInteger) && normalized);
    if (!count || count > limit || a.at("type") != type || a.contains("sparse") ||
        (normalized && !packed) || Unsigned(view.at("buffer")) != 0 || buffer.contains("uri"))
        throw std::runtime_error("unsupported accessor layout");
    const bool validComponent = indices ? unsignedInteger || component == 5125
        : packed || (component == 5126 && encoding != Encoding::Joints);
    if (!validComponent)
        throw std::runtime_error("unsupported component type");

    const std::size_t width = component <= 5121 ? 1 : component <= 5123 ? 2 : 4;
    const auto element = width * components;
    const std::size_t offset = Field(view, "byteOffset");
    const std::size_t local = Field(a, "byteOffset");
    const std::size_t span = Unsigned(view.at("byteLength"));
    const std::size_t length = Unsigned(buffer.at("byteLength"));
    const std::size_t stride = Field(view, "byteStride", static_cast<std::uint32_t>(element));
    if (length > bytes.size() || offset > length || span > length - offset ||
        local > span || element > span - local || stride < element || stride > 252 ||
        (view.contains("byteStride") && (indices || stride % 4)) ||
        offset % width || local % width || count - 1 > (span - local - element) / stride)
        throw std::runtime_error("accessor exceeds its buffer view or is misaligned");
    return {bytes.data() + offset + local, count, stride, width, signedInteger, normalized};
}

double UnitValue(const Json& value)
{
    const auto number = value.get<double>();
    if (!value.is_number() || !(number >= 0 && number <= 1))
        throw std::runtime_error("material factors must be numbers between zero and one");
    return number;
}

void CheckSingleModel(const Json& root)
{
    const auto& node = root.at("nodes").at(0);
    const auto& mesh = root.at("meshes").at(0);
    if (root.at("asset").at("version") != "2.0" || root.at("nodes").size() != 1 ||
        root.at("meshes").size() != 1 || mesh.at("primitives").size() != 1 ||
        Unsigned(node.at("mesh")) != 0 || node.contains("skin") || node.contains("matrix") ||
        node.contains("rotation") || node.contains("translation") || node.contains("scale") ||
        node.contains("children") || root.contains("animations") ||
        root.contains("extensionsRequired") || root.at("buffers").size() != 1)
        throw std::runtime_error("expected one static mesh with one primitive and baked transforms");

    if (root.contains("scenes"))
    {
        const auto& nodes = root.at("scenes").at(Field(root, "scene")).at("nodes");
        if (nodes.size() != 1 || Unsigned(nodes.at(0)) != 0)
            throw std::runtime_error("the default scene must contain the model");
    }
}

// Scene readers can expand topology. The asset catalog still requires
// baked triangle geometry and one single-sided material.
struct SceneSurface
{
    std::vector<std::string>* omissions = nullptr;
    bool quantized = false;
    bool doubleSided = false;
    bool flattenAlpha = false;
    std::string uvSet = "TEXCOORD_0";
    // The project has one UV channel. Bake the base colour binding once.
    std::optional<std::array<float, 6>> uvTransform;
};

template<std::size_t N>
std::array<float, N> Components(const Json& values);

void ReadTextureBinding(const Json& binding, const Json& attributes, SceneSurface& scene)
{
    auto channel = Field(binding, "texCoord");
    if (binding.contains("extensions"))
    {
        const auto& extensions = binding.at("extensions");
        if (!extensions.is_object() || extensions.size() != 1 || !extensions.contains("KHR_texture_transform"))
            throw std::runtime_error("unsupported base colour texture binding");
        const auto& transform = extensions.at("KHR_texture_transform");
        if (!transform.is_object()) throw std::runtime_error("invalid texture transform");
        channel = Field(transform, "texCoord", channel);
        const auto offset = transform.contains("offset") ? Components<2>(transform.at("offset"))
                                                          : std::array{0.f, 0.f};
        const auto scale = transform.contains("scale") ? Components<2>(transform.at("scale"))
                                                        : std::array{1.f, 1.f};
        const auto rotation = transform.value("rotation", 0.f);
        if (!std::isfinite(rotation)) throw std::runtime_error("invalid texture rotation");
        const auto c = std::cos(rotation), s = std::sin(rotation);
        scene.uvTransform = std::array{c * scale[0], -s * scale[1], offset[0],
                                       s * scale[0],  c * scale[1], offset[1]};
    }
    scene.uvSet = "TEXCOORD_" + std::to_string(channel);
    if (!attributes.contains(scene.uvSet))
        throw std::runtime_error("missing " + scene.uvSet + " for base colour texture");
}

// A missing report means that the caller cannot ask for a lossy conversion.
// Only fixed descriptions go into the report, never arbitrary file contents.
void Omit(std::vector<std::string>* report, const char* description)
{
    if (!report) throw std::runtime_error(description);
    if (std::find(report->begin(), report->end(), description) == report->end())
        report->emplace_back(description);
}

void ReadStaticSurface(const Json& root, const Json& primitive,
                       const std::vector<std::uint8_t>& bin, StaticModel& model, SceneSurface* scene)
{
    auto* report = scene ? scene->omissions : nullptr;
    if (primitive.contains("targets"))
        Omit(report, "Morph targets are omitted. The base shape is used.");
    if (primitive.contains("extensions") && primitive.at("extensions").contains("KHR_draco_mesh_compression") &&
        !root.at("accessors").at(Unsigned(primitive.at("attributes").at("POSITION"))).contains("bufferView"))
        throw std::runtime_error("Export this GLB without Draco compression.");
    const auto& attributes = primitive.at("attributes");
    if (!scene && !attributes.contains("NORMAL"))
        throw std::runtime_error("the mesh needs vertex normals");
    if (attributes.contains("COLOR_0"))
        Omit(report, "Vertex colours are omitted. Only the material colour and base texture are used.");
    if (!primitive.contains("material"))
        return;
    const auto& material = root.at("materials").at(Unsigned(primitive.at("material")));
    if (scene) scene->doubleSided = material.value("doubleSided", false);
    if (!scene && material.value("doubleSided", false))
        throw std::runtime_error("expected a single-sided catalog material");
    const auto alpha = material.value("alphaMode", "OPAQUE");
    if (alpha == "MASK" || alpha == "BLEND")
    {
        Omit(report, "Transparent and cutout surfaces become opaque.");
        if (scene) scene->flattenAlpha = true;
    }
    else if (alpha != "OPAQUE") throw std::runtime_error("invalid alpha mode");
    if (material.contains("normalTexture")) Omit(report, "Normal maps are omitted.");
    if (material.contains("occlusionTexture")) Omit(report, "Occlusion maps are omitted.");
    if (material.contains("emissiveTexture") ||
        (material.contains("emissiveFactor") && material.at("emissiveFactor") != Json::array({0, 0, 0})))
        Omit(report, "Emissive textures and glow are omitted.");
    if (material.contains("extensions") && !material.at("extensions").empty())
        Omit(report, "Advanced material effects are replaced by the base material.");
    if (!material.contains("pbrMetallicRoughness"))
        return;
    const auto& pbr = material.at("pbrMetallicRoughness");
    if (!pbr.is_object())
        throw std::runtime_error("expected scalar metal and roughness settings");
    if (pbr.contains("metallicRoughnessTexture"))
        Omit(report, "Metallic and roughness maps are replaced by constant values.");
    if (pbr.contains("metallicFactor"))
        model.metallic = UnitValue(pbr.at("metallicFactor"));
    if (pbr.contains("roughnessFactor"))
        model.roughness = UnitValue(pbr.at("roughnessFactor"));
    if (pbr.contains("baseColorFactor"))
    {
        const auto& color = pbr.at("baseColorFactor");
        if (!color.is_array() || color.size() != 4)
            throw std::runtime_error("expected four base colour components");
        for (std::size_t i = 0; i < 4; ++i)
            model.baseColor[i] = UnitValue(color.at(i));
    }
    if (!pbr.contains("baseColorTexture"))
        return;

    const auto& binding = pbr.at("baseColorTexture");
    if (scene) ReadTextureBinding(binding, attributes, *scene);
    else if (!attributes.contains("TEXCOORD_0") || Field(binding, "texCoord") != 0 ||
             binding.contains("extensions"))
        throw std::runtime_error("a textured model needs untransformed TEXCOORD_0");
    const auto& texture = root.at("textures").at(Unsigned(binding.at("index")));
    const auto& image = root.at("images").at(Unsigned(texture.at("source")));
    const bool jpeg = image.value("mimeType", "") == "image/jpeg";
    if (image.contains("uri") || (image.at("mimeType") != "image/png" && !(scene && jpeg)))
        throw std::runtime_error("embed the base colour texture as PNG or JPEG in the GLB");
    const auto& view = root.at("bufferViews").at(Unsigned(image.at("bufferView")));
    const auto limit = Unsigned(root.at("buffers").at(0).at("byteLength"));
    const auto offset = Field(view, "byteOffset");
    const auto size = Unsigned(view.at("byteLength"));
    if (Unsigned(view.at("buffer")) != 0 || limit > bin.size() || offset > limit ||
        size > limit - offset || size < 24 || size > 8U * 1024U * 1024U || view.contains("byteStride"))
        throw std::runtime_error("invalid embedded texture range or more than 8 MiB");
    const auto* data = bin.data() + offset;
    const bool jpegHeader = data[0] == 0xff && data[1] == 0xd8 && data[2] == 0xff;
    if (jpegHeader != jpeg) throw std::runtime_error("texture bytes do not match the declared image type");
    model.albedoImage.assign(bin.begin() + offset, bin.begin() + offset + size);
}

// ─── GLB Header ────────────────────────────────────────────────────────────

bool HasGlbHeader(const std::vector<std::uint8_t>& bytes)
{
    return bytes.size() >= 12 && ReadLe32(bytes.data()) == kGlbMagic &&
           ReadLe32(bytes.data() + 4) == 2 && ReadLe32(bytes.data() + 8) == bytes.size();
}

bool ExtractGlbChunks(const std::vector<std::uint8_t>& bytes,
                      std::vector<std::uint8_t>& outJson,
                      std::vector<std::uint8_t>& outBin)
{
    const auto totalLength = bytes.size();
    if (!HasGlbHeader(bytes))
        return false;

    // Parse chunks starting after the 12-byte header.
    std::size_t offset = 12;

    while (offset + 8 <= totalLength)
    {
        const auto chunkLength = ReadLe32(bytes.data() + offset);
        const auto chunkType = ReadLe32(bytes.data() + offset + 4);
        offset += 8;

        if (chunkLength % 4 || chunkLength > totalLength - offset ||
            (outJson.empty() && chunkType != kGlbJsonChunkType))
            return false;

        if (chunkType == kGlbJsonChunkType)
        {
            if (!outJson.empty()) return false;
            outJson.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                           bytes.begin() + static_cast<std::ptrdiff_t>(offset + chunkLength));
            // Null-terminate for safe string parsing.
            outJson.push_back('\0');
        }
        else if (chunkType == kGlbBinChunkType)
        {
            if (!outBin.empty()) return false;
            outBin.assign(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                          bytes.begin() + static_cast<std::ptrdiff_t>(offset + chunkLength));
        }

        offset += chunkLength;
    }

    return offset == totalLength && !outJson.empty();
}

// ─── Parse glTF JSON ───────────────────────────────────────────────────────

Render::MeshAsset ReadPrimitive(const Json& root, const Json& primitive,
                                const std::vector<std::uint8_t>& binData,
                                const std::string& sourcePath, std::uint64_t meshId, StaticModel* model,
                                SceneSurface* scene = nullptr)
{
    const auto mode = Field(primitive, "mode", 4);
    if (mode != 4 && (!scene || (mode != 5 && mode != 6)))
        throw std::runtime_error("expected triangles, a triangle strip or a triangle fan");
    if (model)
        ReadStaticSurface(root, primitive, binData, *model, scene);
    const auto& attributes = primitive.at("attributes");
    const bool quantized = scene && scene->quantized;
    const auto positions = ResolveAccessor(root, binData, attributes.at("POSITION"),
                                           "VEC3", 3, Render::kMaxMeshVerticesPerLod,
                                           quantized ? Encoding::PositionOrUv : Encoding::Float);
    const auto vertexCount = positions.count;
    if (model && vertexCount > StaticModel::kMaxVertices)
        throw std::runtime_error("a placed model supports up to 262144 vertices");
    auto attribute = [&](const char* name, const char* format, unsigned components) {
        if (!attributes.contains(name)) return Accessor{};
        const auto kind = components == 2 ? Encoding::PositionOrUv : Encoding::Direction;
        auto a = ResolveAccessor(root, binData, attributes.at(name), format, components,
                                 Render::kMaxMeshVerticesPerLod, quantized ? kind : Encoding::Float);
        if (a.count != vertexCount) throw std::runtime_error("attribute counts differ");
        return a;
    };
    const auto normals = attribute("NORMAL", "VEC3", 3);
    const auto tangents = attribute("TANGENT", "VEC4", 4);
    const auto uv = attribute(scene ? scene->uvSet.c_str() : "TEXCOORD_0", "VEC2", 2);
    Render::MeshAsset asset;
    asset.meshId = meshId;
    asset.debugName = asset.sourcePath = sourcePath;
    asset.lodCount = 1;
    asset.hasTangents = tangents.data != nullptr;
    asset.isStatic = asset.castsShadows = true;
    auto& lod = asset.lods[0];
    lod.screenDistanceThreshold = 0.0f;
    lod.vertexCountHint = vertexCount;
    lod.vertices.resize(vertexCount);

    Render::MeshVec3 boundsMin{}, boundsMax{};
    for (std::uint32_t i = 0; i < vertexCount; ++i)
    {
        const auto f = [i](const Accessor& a, unsigned axis) { return a.Value(i, axis); };
        auto& v = lod.vertices[i];
        v.position = {f(positions, 0), f(positions, 1), f(positions, 2)};
        if (i == 0) boundsMin = boundsMax = v.position;
        boundsMin.x = std::min(boundsMin.x, v.position.x);
        boundsMin.y = std::min(boundsMin.y, v.position.y);
        boundsMin.z = std::min(boundsMin.z, v.position.z);
        boundsMax.x = std::max(boundsMax.x, v.position.x);
        boundsMax.y = std::max(boundsMax.y, v.position.y);
        boundsMax.z = std::max(boundsMax.z, v.position.z);
        if (normals.data && normals.width != 4)
        {
            StaticMeshNormals::Vec3 unit{};
            if (!StaticMeshNormals::Normalize(unit, f(normals, 0), f(normals, 1), f(normals, 2)))
                throw std::runtime_error("invalid quantized normal");
            v.normal = {unit[0], unit[1], unit[2]};
        }
        else if (normals.data) v.normal = {f(normals, 0), f(normals, 1), f(normals, 2)};
        else v.normal = {0, 1, 0};
        if (tangents.data)
        {
            v.tangent = {f(tangents, 0), f(tangents, 1), f(tangents, 2)};
            v.handedness = f(tangents, 3);
        }
        else { v.tangent = {1, 0, 0}; v.handedness = 1; }
        if (uv.data)
        {
            const float u = f(uv, 0), t = f(uv, 1);
            if (scene && scene->uvTransform)
            {
                const auto& m = *scene->uvTransform;
                v.uv0 = {m[0]*u + m[1]*t + m[2], m[3]*u + m[4]*t + m[5]};
                if (!std::isfinite(v.uv0.u) || !std::isfinite(v.uv0.v))
                    throw std::runtime_error("texture transform exceeds coordinate range");
            }
            else v.uv0 = {u, t};
        }
    }

    const auto indices = primitive.contains("indices")
        ? ResolveAccessor(root, binData, primitive.at("indices"), "SCALAR", 1,
                          Render::kMaxMeshIndicesPerLod, Encoding::Index) : Accessor{};
    const auto inputCount = indices.data ? indices.count : vertexCount;
    if (inputCount < 3 || (mode == 4 && inputCount % 3)) throw std::runtime_error("incomplete triangle");
    if (model && (mode == 4 ? inputCount : (inputCount - 2) * 3ULL) > StaticModel::kMaxIndices)
        throw std::runtime_error("a placed model supports up to 524288 triangles");
    lod.indices.reserve(mode == 4 ? inputCount : (inputCount - 2) * 3);
    std::uint32_t a = 0, b = 0;
    for (std::uint32_t i = 0; i < inputCount; ++i)
    {
        std::uint32_t index = i;
        if (indices.data)
        {
            const auto* p = indices.data + indices.stride * i;
            if (indices.width == 4) index = ReadLe32(p);
            else if (indices.width == 2) index = std::uint32_t{p[0]} | (std::uint32_t{p[1]} << 8);
            else index = p[0];
        }
        if (index >= vertexCount) throw std::runtime_error("index out of range");
        if (mode == 4) lod.indices.push_back(index);
        else
        {
            // A strip alternates winding even across degenerate connectors.
            // A fan always keeps its first vertex as the hub.
            if (i >= 2 && a != b && b != index && a != index)
            {
                const bool flip = mode == 5 && i % 2;
                lod.indices.insert(lod.indices.end(), {flip ? b : a, flip ? a : b, index});
            }
            if (!i) a = index;
            else if (i >= 2 && mode == 5) a = b;
            b = index;
        }
    }
    if (lod.indices.empty()) throw std::runtime_error("no triangles in primitive");
    const auto indexCount = static_cast<std::uint32_t>(lod.indices.size());
    lod.indexCountHint = indexCount;
    Render::MeshSubmesh submesh;
    submesh.indexOffset = 0;
    submesh.indexCount  = indexCount > 0 ? indexCount : vertexCount;
    submesh.materialId  = 0;
    submesh.debugName   = "submesh_0";
    lod.submeshes.push_back(std::move(submesh));

    // Compute bounding box from actual vertex data.
    {
        asset.rootBounds.centre = {
            (boundsMin.x + boundsMax.x) * 0.5f,
            (boundsMin.y + boundsMax.y) * 0.5f,
            (boundsMin.z + boundsMax.z) * 0.5f
        };
        asset.rootBounds.halfExtents = {
            (boundsMax.x - boundsMin.x) * 0.5f,
            (boundsMax.y - boundsMin.y) * 0.5f,
            (boundsMax.z - boundsMin.z) * 0.5f
        };
    }

    // Compute approximate GPU size.
    lod.approxGpuBytes = static_cast<std::uint64_t>(lod.vertices.size()) * sizeof(Render::MeshVertex)
                       + static_cast<std::uint64_t>(lod.indices.size()) * sizeof(std::uint32_t);

    return asset;
}

GltfImportResult ParseGltfJson(const std::string& jsonText, const std::vector<std::uint8_t>& binData,
                               const std::string& sourcePath, std::uint64_t meshId)
{
    try
    {
        if (jsonText.find('\0') != std::string::npos) throw std::runtime_error("embedded NUL");
        const auto root = Json::parse(jsonText);
        const auto& first = root.at("meshes").at(0).at("primitives").at(0);
        return {true, ReadPrimitive(root, first, binData, sourcePath, meshId, nullptr), {}};
    }
    catch (const std::exception& error)
    {
        return {false, {}, std::string("GltfMeshImporter: ") + error.what()};
    }
}

Json ReadGlb(const std::vector<std::uint8_t>& glb, std::vector<std::uint8_t>& bin)
{
    std::vector<std::uint8_t> json;
    if (glb.size() > 32U * 1024U * 1024U || !ExtractGlbChunks(glb, json, bin) || bin.empty())
        throw std::runtime_error("Expected a self-contained GLB 2.0 model up to 32 MiB.");
    json.pop_back(); // ExtractGlbChunks appends a terminator.
    if (std::find(json.begin(), json.end(), 0) != json.end()) throw std::runtime_error("embedded NUL");
    return Json::parse(json);
}

// `sources` follows the vertices: the accessor element each one came from.
void GenerateFlatNormals(StaticModel& model, std::vector<std::uint32_t>& sources)
{
    // glTF specifies flat shading without NORMAL. Split shared corners so
    // adjacent faces keep their own normals, including along UV seams.
    const auto position = [&](std::uint32_t index)
    {
        const auto& v = model.vertices[index];
        return StaticMeshNormals::Vec3{v[0], v[1], v[2]};
    };
    std::vector<StaticModel::Vertex> vertices;
    std::vector<std::uint32_t> from;
    vertices.reserve(std::min(StaticModel::kMaxVertices, model.indices.size()));
    for (std::size_t i = 0; i < model.indices.size(); i += 3)
    {
        StaticMeshNormals::Vec3 normal{};
        if (!StaticMeshNormals::FaceNormal(position(model.indices[i]), position(model.indices[i + 1]),
                                           position(model.indices[i + 2]), normal)) continue;
        if (vertices.size() > StaticModel::kMaxVertices - 3)
            throw std::runtime_error("too many flat-shaded vertices; export the mesh with normals");
        for (std::size_t corner = 0; corner < 3; ++corner)
        {
            auto vertex = model.vertices[model.indices[i + corner]];
            std::copy(normal.begin(), normal.end(), vertex.begin() + 3);
            vertices.push_back(vertex);
            from.push_back(sources[model.indices[i + corner]]);
        }
    }
    if (vertices.empty()) throw std::runtime_error("cannot generate normals for a degenerate mesh");
    model.vertices = std::move(vertices);
    sources = std::move(from);
    model.indices.resize(model.vertices.size());
    for (std::size_t i = 0; i < model.indices.size(); ++i)
        model.indices[i] = static_cast<std::uint32_t>(i);
}

void AddBackFaces(StaticModel& model, std::vector<std::uint32_t>& sources)
{
    // Saga's static material is one-sided. A second winding needs its own
    // reversed normals for correct lighting from the back.
    if (model.vertices.size() > StaticModel::kMaxVertices / 2 ||
        model.indices.size() > StaticModel::kMaxIndices / 2)
        throw std::runtime_error("double-sided mesh exceeds the surface limit; split the mesh");
    const auto count = static_cast<std::uint32_t>(model.vertices.size());
    const auto indices = model.indices.size();
    model.vertices.reserve(2 * count);
    model.indices.reserve(2 * indices);
    for (std::size_t i = 0; i < count; ++i)
    {
        auto back = model.vertices[i];
        for (int axis = 3; axis < 6; ++axis) back[axis] = -back[axis];
        model.vertices.push_back(back);
        sources.push_back(std::uint32_t{sources[i]});
    }
    for (std::size_t i = 0; i < indices; i += 3)
        model.indices.insert(model.indices.end(), {count + model.indices[i], count + model.indices[i + 2],
                                                  count + model.indices[i + 1]});
}

StaticModel ReadModel(const Json& root, const Json& primitive, const std::vector<std::uint8_t>& bin,
                      SceneSurface* scene = nullptr, std::vector<std::uint32_t>* sources = nullptr)
{
    StaticModel model;
    auto mesh = ReadPrimitive(root, primitive, bin, {}, 0, &model, scene);
    auto& lod = mesh.lods[0];
    model.vertices.reserve(lod.vertices.size());
    for (const auto& vertex : lod.vertices)
    {
        const auto& p = vertex.position;
        const auto& n = vertex.normal;
        model.vertices.push_back({p.x, p.y, p.z, n.x, n.y, n.z, vertex.uv0.u, vertex.uv0.v});
    }
    model.indices = std::move(lod.indices);
    std::vector<std::uint32_t> from(model.vertices.size());
    std::iota(from.begin(), from.end(), 0u);
    if (scene && !primitive.at("attributes").contains("NORMAL")) GenerateFlatNormals(model, from);
    if (scene && scene->doubleSided) AddBackFaces(model, from);
    if (sources) *sources = std::move(from);
    return model;
}

StaticSurface ReadSurface(const Json& root, const Json& primitive, const Bytes& bin, bool quantized,
                          const std::string& name, std::vector<std::string>* omissions,
                          std::vector<std::uint32_t>* sources)
{
    SceneSurface options;
    options.omissions = omissions;
    options.quantized = quantized;
    StaticSurface surface;
    surface.model = ReadModel(root, primitive, bin, &options, sources);
    surface.flattenAlpha = options.flattenAlpha;
    if (surface.flattenAlpha) surface.model.baseColor[3] = 1.0;
    surface.name = name;
    if (primitive.contains("material"))
        surface.name = Label(root.at("materials").at(Unsigned(primitive.at("material"))), name);
    return surface;
}

template<std::size_t N>
std::array<float, N> Components(const Json& values)
{
    if (!values.is_array() || values.size() != N)
        throw std::runtime_error("invalid node transform length");
    std::array<float, N> result{};
    for (std::size_t i = 0; i < N; ++i)
    {
        if (!values.at(i).is_number() || !std::isfinite(values.at(i).get<float>()))
            throw std::runtime_error("expected a finite node transform");
        result[i] = values.at(i).get<float>();
    }
    return result;
}

Math::Quat UnitRotation(Math::Quat rotation, float tolerance)
{
    if (std::abs(rotation.NormSq() - 1.0f) > tolerance)
        throw std::runtime_error("expected a unit quaternion");
    return rotation.Normalized();
}

Math::Transform LocalTransform(const Json& node)
{
    if (node.contains("matrix"))
    {
        const auto m = Components<16>(node.at("matrix"));
        if (node.contains("translation") || node.contains("rotation") || node.contains("scale") ||
            m[3] != 0 || m[7] != 0 || m[11] != 0 || m[15] != 1)
            throw std::runtime_error("expected an affine matrix without TRS fields");

        // glTF stores columns. Keep a reflection in the signed scale, then
        // verify that the editor's TRS can reproduce the original basis.
        Math::AffineTransform affine;
        affine.position = {m[12], m[13], m[14]};
        affine.xAxis = {m[0], m[1], m[2]};
        affine.yAxis = {m[4], m[5], m[6]};
        affine.zAxis = {m[8], m[9], m[10]};
        auto linear = affine.Linear();
        if (linear.Determinant() < 0) linear.xAxis = linear.xAxis * -1.0f;
        if (const auto polar = Math::TryPolarDecompose(linear))
        {
            affine.rotation = polar->ClosestRotation();
            if (const auto local = affine.TryToTransform()) return *local;
        }
        throw std::runtime_error("the node matrix needs a non-singular transform without shear");
    }

    Math::Transform local;
    if (node.contains("translation"))
    {
        const auto t = Components<3>(node.at("translation"));
        local.position = {t[0], t[1], t[2]};
    }
    if (node.contains("rotation"))
    {
        const auto q = Components<4>(node.at("rotation"));
        local.rotation = UnitRotation({q[0], q[1], q[2], q[3]});
    }
    if (node.contains("scale"))
    {
        const auto s = Components<3>(node.at("scale"));
        local.scale = {s[0], s[1], s[2]};
    }
    return local;
}

std::string Label(const Json& entry, const std::string& fallback)
{
    const auto it = entry.find("name");
    if (it == entry.end()) return fallback;
    const auto& name = it->get_ref<const std::string&>();
    return name.empty() || name.size() > 256 || name.find('\0') != std::string::npos ? fallback : name;
}

const Json& ArrayField(const Json& parent, const char* key)
{
    const auto& list = parent.at(key);
    if (!list.is_array()) throw std::runtime_error(std::string("expected an array for ") + key);
    return list;
}

Render::MeshAsset ReadGeometry(const Json& root, const Json& primitive, const Bytes& bin,
                               bool quantized)
{
    SceneSurface options;
    options.quantized = quantized;
    return ReadPrimitive(root, primitive, bin, {}, 0, nullptr, &options);
}

bool CheckExtensions(const Json& root, std::vector<std::string>* omissions)
{
    bool quantized = false;
    if (root.contains("extensionsRequired"))
        for (const auto& extension : ArrayField(root, "extensionsRequired"))
        {
            if (extension == "KHR_draco_mesh_compression" || extension == "EXT_meshopt_compression" ||
                extension == "KHR_meshopt_compression")
                throw std::runtime_error("Export the GLB without Draco or meshopt compression.");
            if (extension == "KHR_texture_transform") continue;
            if (extension == "KHR_mesh_quantization")
                quantized = true;
            else if (extension == "KHR_materials_unlit")
                Omit(omissions, "Unlit materials will react to scene lighting.");
            else throw std::runtime_error("unsupported required GLB extension: " +
                extension.get<std::string>().substr(0, 80));
        }
    return quantized;
}

void VisitNodes(const Json& root, unsigned maxDepth, const NodeVisitor& visitNode)
{
    const auto& nodes = ArrayField(root, "nodes");
    std::vector<bool> visited(nodes.size());
    std::size_t nextSlot = 0;
    const auto visit = [&](auto&& self, std::uint32_t index, std::optional<std::size_t> parent,
                           unsigned depth) -> void
    {
        if (depth > maxDepth) throw std::runtime_error("GLB nodes are nested more than " +
                                                       std::to_string(maxDepth) + " levels deep");
        const auto& source = nodes.at(index);
        if (visited[index]) throw std::runtime_error("cyclic or repeated node in the selected scene");
        visited[index] = true;
        const auto slot = nextSlot++;
        visitNode(index, parent);
        if (source.contains("children"))
            for (const auto& child : ArrayField(source, "children"))
                self(self, Unsigned(child), slot, depth + 1);
    };
    if (root.contains("scenes") || root.contains("scene"))
    {
        const auto& selected = ArrayField(root, "scenes").at(Field(root, "scene"));
        for (const auto& index : ArrayField(selected, "nodes"))
            visit(visit, Unsigned(index), std::nullopt, 1);
    }
    else
    {
        // Scene-less exports use all parentless nodes, in file order.
        std::vector<bool> child(nodes.size());
        for (const auto& node : nodes)
            if (node.contains("children"))
                for (const auto& id : ArrayField(node, "children")) child.at(Unsigned(id)) = true;
        for (std::uint32_t i = 0; i < nodes.size(); ++i)
            if (!child[i]) visit(visit, i, std::nullopt, 1);
        if (nextSlot != nodes.size()) throw std::runtime_error("cycle in GLB nodes");
    }
}

StaticScene ReadScene(const Json& root, const std::vector<std::uint8_t>& bin, std::vector<std::string>* omissions)
{
    if (root.at("asset").at("version") != "2.0" || ArrayField(root, "buffers").size() != 1)
        throw std::runtime_error("export a self-contained GLB 2.0 with one embedded buffer");
    const bool quantized = CheckExtensions(root, omissions);
    if (root.contains("animations") && !ArrayField(root, "animations").empty())
        Omit(omissions, "Animation clips are omitted. Objects use their default transforms.");
    const auto& nodes = ArrayField(root, "nodes");
    const auto& meshes = ArrayField(root, "meshes");
    StaticScene scene;
    std::map<std::uint32_t, std::vector<std::size_t>> bindings;
    std::size_t vertices = 0, indices = 0, imageBytes = 0, objects = 1;

    // A mesh may be referenced by several nodes. Decode its primitives once.
    // Bound expanded data as small files can reuse the same accessors many times.
    const auto bindMesh = [&](std::uint32_t meshIndex, StaticSceneNode& node)
    {
        const auto& mesh = meshes.at(meshIndex);
        node.name = Label(mesh, "Mesh " + std::to_string(meshIndex + 1));
        const auto& primitives = mesh.at("primitives");
        if (!primitives.is_array() || primitives.empty())
            throw std::runtime_error("expected static mesh primitives");
        if (mesh.contains("weights")) Omit(omissions, "Morph targets are omitted. The base shape is used.");
        auto& surfaces = bindings[meshIndex];
        if (surfaces.empty())
        {
            if (primitives.size() > 256 - scene.surfaces.size())
                throw std::runtime_error("a GLB supports up to 256 unique surfaces");
            for (const auto& primitive : primitives)
            {
                const auto number = std::to_string(surfaces.size() + 1);
                StaticSurface surface;
                try
                {
                    surface = ReadSurface(root, primitive, bin, quantized, "Surface " + number, omissions);
                }
                catch (const std::exception& e)
                {
                    throw std::runtime_error(node.name + " / surface " + number + ": " + e.what());
                }
                vertices += surface.model.vertices.size();
                indices += surface.model.indices.size();
                imageBytes += surface.model.albedoImage.size();
                if (vertices > 1048576 || indices > 6291456 || imageBytes > 32U * 1024U * 1024U)
                    throw std::runtime_error("the combined geometry or textures are too large for one GLB");
                surfaces.push_back(scene.surfaces.size());
                scene.surfaces.push_back(std::move(surface));
            }
        }
        node.surfaces = surfaces;
        if (surfaces.size() > 1) objects += surfaces.size();
    };

    VisitNodes(root, 64, [&](std::uint32_t index, std::optional<std::size_t> parent) {
        const auto& source = nodes.at(index);
        if (!source.is_object() || source.contains("extensions"))
            throw std::runtime_error("expected a static node without extensions");
        if (source.contains("weights")) Omit(omissions, "Morph targets are omitted. The base shape is used.");
        if (source.contains("skin"))
        {
            const auto& skin = ArrayField(root, "skins").at(Unsigned(source.at("skin")));
            if (!source.contains("mesh") || ArrayField(skin, "joints").empty())
                throw std::runtime_error("invalid skin binding");
            Omit(omissions, "Skinning is omitted. The undeformed mesh may have a different pose or position.");
        }
        StaticSceneNode node;
        node.parent = parent;
        node.local = LocalTransform(source);
        if (source.contains("mesh")) bindMesh(Unsigned(source.at("mesh")), node);
        else node.name = "Node " + std::to_string(index + 1);
        node.name = Label(source, node.name);
        if (++objects > 512) throw std::runtime_error("a GLB supports up to 512 placed objects");
        scene.nodes.push_back(std::move(node));
    });
    if (scene.surfaces.empty()) throw std::runtime_error("the selected scene has no mesh");
    return scene;
}

} // namespace Gltf

using namespace Gltf;

// ─── ImportFromBytes ───────────────────────────────────────────────────────

GltfImportResult GltfMeshImporter::ImportFromBytes(
    const std::vector<std::uint8_t>& bytes,
    const std::string&               sourcePath,
    std::uint64_t                    meshId)
{
    if (bytes.empty())
    {
        return {false, {}, "GltfMeshImporter: empty byte input"};
    }

    // Detect GLB by magic header.
    if (bytes.size() >= 4 && ReadLe32(bytes.data()) == kGlbMagic)
    {
        std::vector<std::uint8_t> jsonChunk, binChunk;
        if (!ExtractGlbChunks(bytes, jsonChunk, binChunk))
            return {false, {}, "GltfMeshImporter: failed to extract GLB chunks"};

        std::string jsonText(reinterpret_cast<const char*>(jsonChunk.data()), jsonChunk.size() - 1);
        return ParseGltfJson(jsonText, binChunk, sourcePath, meshId);
    }

    // Assume JSON text (.gltf).
    std::string jsonText(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<std::uint8_t> emptyBin;
    return ParseGltfJson(jsonText, emptyBin, sourcePath, meshId);
}

// ─── ImportFromFile ────────────────────────────────────────────────────────

GltfImportResult GltfMeshImporter::ImportFromFile(
    const std::string& filePath,
    std::uint64_t      meshId)
{
    std::FILE* file = std::fopen(filePath.c_str(), "rb");
    if (!file)
        return {false, {}, "GltfMeshImporter: cannot open file '" + filePath + "'"};

    std::fseek(file, 0, SEEK_END);
    const long fileSize = std::ftell(file);
    std::rewind(file);

    if (fileSize <= 0)
    {
        std::fclose(file);
        return {false, {}, "GltfMeshImporter: empty file '" + filePath + "'"};
    }

    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(fileSize));
    if (std::fread(bytes.data(), 1, static_cast<std::size_t>(fileSize), file) != static_cast<std::size_t>(fileSize))
    {
        std::fclose(file);
        return {false, {}, "GltfMeshImporter: failed to read '" + filePath + "'"};
    }
    std::fclose(file);

    return ImportFromBytes(bytes, filePath, meshId);
}

std::optional<StaticModel> ImportStaticModel(const std::vector<std::uint8_t>& glb,
                                             std::string& problem)
{
    problem.clear();
    try
    {
        std::vector<std::uint8_t> bin;
        const auto root = ReadGlb(glb, bin);
        const auto& primitive = root.at("meshes").at(0).at("primitives").at(0);
        CheckSingleModel(root);
        return ReadModel(root, primitive, bin);
    }
    catch (const std::exception& error)
    {
        problem = std::string("GltfMeshImporter: ") + error.what();
        return std::nullopt;
    }
}

std::optional<StaticScene> ImportStaticScene(const std::vector<std::uint8_t>& glb,
                                             std::string& problem, std::vector<std::string>* omissions)
{
    problem.clear();
    if (omissions) omissions->clear();
    try
    {
        std::vector<std::uint8_t> bin;
        const auto root = ReadGlb(glb, bin);
        return ReadScene(root, bin, omissions);
    }
    catch (const std::exception& error)
    {
        problem = std::string("GltfMeshImporter: ") + error.what();
        return std::nullopt;
    }
}

} // namespace SagaEngine::Resources
