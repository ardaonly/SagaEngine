// SPDX-License-Identifier: MPL-2.0
/// @file SagaAssets.cpp
/// @brief Reading the Saga Assets catalog and copying assets into a project.

#include "SagaEditor/Kit/SagaAssets.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaEditor/Kit/ModelFormat.h"
#include "SagaEditor/Kit/ProjectSounds.h"
#include "SagaEditor/Documents/SourceDocuments.h"
#include "SagaEditor/Commands/UndoRedoStack.h"

#include "SagaEditor/SceneEditing/SceneDocumentTransaction.h"
#include "SagaEditor/Workspace/EditorDocumentWorkspace.h"
#include "SagaEngine/Resources/Formats/StaticModel.h"

#include <nlohmann/json.hpp>
#include <openssl/evp.h>
#include <openssl/sha.h>

#include <algorithm>
#include <bit>
#include <cctype>
#include <fstream>
#include <iomanip>
#include <map>
#include <set>
#include <sstream>
#include <system_error>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kSchema = "saga-assets";
constexpr const char* kImportSchema = "saga-asset-copy";

std::string Text(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string{};
}

std::string Lower(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
        [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

std::optional<std::string> ReadBytes(const fs::path& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) return std::nullopt;
    std::ostringstream bytes;
    bytes << file.rdbuf();
    return bytes.str();
}

// Inputs are bounded at import. EVP writes a trailing NUL.
std::string Base64(const std::vector<std::uint8_t>& bytes)
{
    std::string text(4 * ((bytes.size() + 2) / 3) + 1, '\0');
    const int count = EVP_EncodeBlock(reinterpret_cast<unsigned char*>(text.data()),
                                      bytes.data(), static_cast<int>(bytes.size()));
    text.resize(static_cast<std::size_t>(count));
    return text;
}

void AppendWord(std::vector<std::uint8_t>& bytes, std::uint32_t word)
{
    for (unsigned shift = 0; shift < 32; shift += 8)
        bytes.push_back(static_cast<std::uint8_t>(word >> shift));
}

Json ModelGeometry(const SagaEngine::Resources::StaticModel& model)
{
    std::vector<std::uint8_t> bytes;
    bytes.reserve(model.vertices.size() * SagaEngine::Resources::StaticModel::kPackedVertexBytes);
    for (const auto& vertex : model.vertices)
        for (float lane : vertex)
            AppendWord(bytes, std::bit_cast<std::uint32_t>(lane));
    Json geometry = {{"verticesF32", Base64(bytes)}};
    bytes.clear();
    for (auto index : model.indices)
        AppendWord(bytes, index);
    geometry["indicesU32"] = Base64(bytes);
    return geometry;
}

std::string Sha256Hex(std::string_view bytes)
{
    std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
    SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), digest.data());
    std::ostringstream hex;
    for (const auto byte : digest)
        hex << std::hex << std::setw(2) << std::setfill('0') << static_cast<int>(byte);
    return hex.str();
}

/// A catalog path stays inside the catalog folder: relative, no "..".
bool SafeRelative(const std::string& path)
{
    if (path.empty()) return false;
    const fs::path relative(path);
    if (relative.is_absolute() || relative.has_root_name()) return false;
    return std::none_of(relative.begin(), relative.end(),
        [](const fs::path& part) { return part == ".."; });
}

/// An asset id becomes a folder name, so it may only hold letters,
/// digits, '.', '-' and '_' and may not start or end with a dot.
bool SafeId(const std::string& id)
{
    if (id.empty() || id.front() == '.' || id.back() == '.')
        return false;
    return std::all_of(id.begin(), id.end(), [](unsigned char c)
    {
        return std::isalnum(c) || c == '.' || c == '-' || c == '_';
    });
}

std::optional<SagaAssetItem> ReadItem(const Json& raw, std::string& problem)
{
    SagaAssetItem item;
    item.id = Text(raw, "id");
    item.title = Text(raw, "title");
    item.category = Text(raw, "category");
    item.collection = Text(raw, "collection");
    item.source = Text(raw, "source");
    if (!SafeId(item.id) || item.title.empty())
    {
        problem = "An item has no usable id or title.";
        return std::nullopt;
    }
    if (const auto keywords = raw.find("keywords"); keywords != raw.end() && keywords->is_array())
        for (const auto& word : *keywords)
            if (word.is_string()) item.keywords.push_back(word.get<std::string>());
    if (const auto costumes = raw.find("costumes"); costumes != raw.end() && costumes->is_array())
        for (const auto& entry : *costumes)
        {
            SagaAssetCostume costume{Text(entry, "id"), Text(entry, "name"), Text(entry, "file"),
                entry.value("width", 0), entry.value("height", 0), Text(entry, "sha256")};
            if (!SafeRelative(costume.file))
            {
                problem = item.id + " has a costume outside the catalog folder.";
                return std::nullopt;
            }
            item.costumes.push_back(std::move(costume));
        }
    if (const auto models = raw.find("models"); models != raw.end() && models->is_array())
        for (const auto& entry : *models)
        {
            SagaAssetModel model{Text(entry, "id"), Text(entry, "name"), Text(entry, "file"),
                Text(entry, "preview"), entry.value("triangles", 0u), {}, Text(entry, "sha256")};
            if (const auto size = entry.find("dimensions");
                size != entry.end() && size->is_array() && size->size() == 3)
                for (std::size_t axis = 0; axis < 3; ++axis)
                    if ((*size)[axis].is_number()) model.dimensions[axis] = (*size)[axis].get<double>();
            if (!SafeRelative(model.file) || (!model.preview.empty() && !SafeRelative(model.preview)))
            {
                problem = item.id + " has a model outside the catalog folder.";
                return std::nullopt;
            }
            item.models.push_back(std::move(model));
        }
    if (const auto clips = raw.find("clips"); clips != raw.end() && clips->is_array())
        for (const auto& entry : *clips)
        {
            SagaAssetClip clip{Text(entry, "title"), entry.value("loop", false), {}};
            if (const auto steps = entry.find("steps"); steps != entry.end() && steps->is_array())
                for (const auto& step : *steps)
                    if (step.is_array() && step.size() == 2 && step[0].is_number_unsigned() &&
                        step[1].is_number_unsigned() && step[0].get<std::size_t>() < item.costumes.size())
                        clip.steps.emplace_back(step[0].get<std::size_t>(), step[1].get<std::uint32_t>());
            if (!clip.steps.empty()) item.clips.push_back(std::move(clip));
        }
    if (item.costumes.empty() && item.models.empty())
    {
        problem = item.id + " has neither a costume nor a model.";
        return std::nullopt;
    }
    return item;
}

std::vector<SagaAssetGroup> ReadGroups(const Json& root, const char* key)
{
    std::vector<SagaAssetGroup> groups;
    if (const auto list = root.find(key); list != root.end() && list->is_array())
        for (const auto& entry : *list)
            if (entry.is_object()) groups.push_back({Text(entry, "id"), Text(entry, "title")});
    return groups;
}

std::optional<Json> ReadCopyRecord(const fs::path& folder, const std::string& id)
{
    std::error_code error;
    const auto path = folder / "asset.json";
    if (!fs::is_directory(fs::symlink_status(folder, error)) ||
        !fs::is_regular_file(fs::symlink_status(path, error)))
        return std::nullopt;
    const auto bytes = ReadBytes(path);
    if (!bytes)
        return std::nullopt;
    auto record = Json::parse(*bytes, nullptr, false);
    if (!record.is_object() || Text(record, "schema") != kImportSchema ||
        !record.contains("schemaVersion") || record.at("schemaVersion") != 1 ||
        Text(record, "id") != id || !record.contains("files") ||
        !record.at("files").is_array() || record.at("files").empty())
        return std::nullopt;
    return record;
}

// Only replace files that still match the last import. Walk the directory
// itself so a name in a damaged record can never direct a read elsewhere.
std::string ReplacementProblem(const fs::path& folder, const Json& record)
{
    std::map<fs::path, std::string> expected;
    for (const auto& entry : record.at("files"))
    {
        const auto name = Text(entry, "file");
        if (name.empty() || !expected.emplace(name, Text(entry, "sha256")).second)
            return "The file list in asset.json is invalid.";
    }

    std::error_code error;
    for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
    {
        const auto name = it->path().filename();
        if (name == "asset.json")
            continue;
        const auto found = expected.find(name);
        if (found == expected.end() || !fs::is_regular_file(it->symlink_status(error)))
            return "The project folder contains files outside the original copy.";
        const auto bytes = ReadBytes(it->path());
        if (!bytes || Sha256Hex(*bytes) != found->second)
            return name.string() + " has changed or cannot be read.";
        expected.erase(found);
    }
    if (error)
        return "Saga could not check the project folder.";
    if (!expected.empty())
        return "A file from the original copy is missing.";
    return {};
}

using CopyFiles = std::vector<std::pair<std::string, std::string>>;

std::string WriteCopy(const fs::path& next, const CopyFiles& payload)
{
    std::error_code error;
    if (!fs::create_directory(next, error))
        return "Saga could not prepare the new copy.";
    for (const auto& [name, bytes] : payload)
    {
        std::ofstream file(next / name, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        file.close();
        if (!file)
            return "Saga could not write " + name + " into the project.";
    }
    return {};
}

std::string PublishCopy(const fs::path& target, const Json& record, const CopyFiles& payload)
{
    std::error_code error;
    const auto status = fs::symlink_status(target, error);
    if (!fs::status_known(status))
        return "Saga could not check the project folder.";

    const auto id = Text(record, "id");
    const bool replacing = fs::exists(status);
    std::optional<Json> prior;
    if (replacing)
    {
        prior = ReadCopyRecord(target, id);
        if (!prior)
            return "The folder has no matching Saga asset record.";
        if (*prior == record)
            return ReplacementProblem(target, *prior);
    }

    // No valid asset id starts with a dot. Never reuse a folder left by
    // another copy: it might still contain the only copy of the old files.
    const auto staging = target.parent_path() / ("." + id + ".copying");
    const auto next = staging / "next";
    const auto previous = staging / "previous";
    fs::create_directories(target.parent_path(), error);
    if (error || !fs::create_directory(staging, error))
        return "Saga could not start copying. Check " + staging.generic_string() + ".";

    auto problem = WriteCopy(next, payload);
    bool movedPrevious = false;
    if (problem.empty() && replacing)
    {
        fs::rename(target, previous, error);
        movedPrevious = !error;
        if (error)
            problem = "Saga could not move the earlier copy.";
        // Check what we actually moved, including edits made during the copy.
        else if (ReadCopyRecord(previous, id) != prior)
            problem = "The asset record changed while copying.";
        else
            problem = ReplacementProblem(previous, *prior);
    }
    if (problem.empty())
    {
        fs::rename(next, target, error);
        if (error)
            problem = "Saga could not put the new copy in place.";
    }
    if (!problem.empty() && movedPrevious)
    {
        fs::rename(previous, target, error);
        if (error)
            return problem + " Recover the earlier copy from " + previous.generic_string() + ".";
    }
    fs::remove_all(staging, error);
    return problem;
}
} // namespace

const SagaAssetItem* SagaAssetCatalog::Find(std::string_view id) const noexcept
{
    for (const auto& item : items)
        if (item.id == id) return &item;
    return nullptr;
}

const SagaAssetSource* SagaAssetCatalog::Source(std::string_view id) const noexcept
{
    for (const auto& source : sources)
        if (source.id == id) return &source;
    return nullptr;
}

std::string SagaAssetCatalog::CategoryTitle(std::string_view id) const
{
    for (const auto& category : categories)
        if (category.id == id) return category.title;
    return std::string(id);
}

fs::path SagaAssetCatalog::CardPicture(const SagaAssetItem& item, bool preferModel) const
{
    const bool model = !item.models.empty() && !item.models.front().preview.empty();
    if (model && (preferModel || item.costumes.empty())) return root / item.models.front().preview;
    if (!item.costumes.empty()) return root / item.costumes.front().file;
    return model ? root / item.models.front().preview : fs::path{};
}

std::optional<SagaAssetCatalog> LoadSagaAssetCatalog(const fs::path& root, std::string* problem)
{
    const auto fail = [problem](std::string why) -> std::optional<SagaAssetCatalog>
    {
        if (problem) *problem = std::move(why);
        return std::nullopt;
    };
    const auto bytes = ReadBytes(root / "catalog.json");
    if (!bytes) return fail("Saga Assets were not found in " + root.generic_string() + ".");
    const Json raw = Json::parse(*bytes, nullptr, false);
    if (raw.is_discarded() || !raw.is_object() || Text(raw, "schema") != kSchema ||
        raw.value("schemaVersion", 0) != 1)
        return fail("catalog.json is not a Saga Assets catalog this editor can read.");

    SagaAssetCatalog catalog;
    catalog.root = root;
    if (const auto sources = raw.find("sources"); sources != raw.end() && sources->is_array())
        for (const auto& entry : *sources)
            if (entry.is_object())
                catalog.sources.push_back({Text(entry, "id"), Text(entry, "title"), Text(entry, "license"),
                    Text(entry, "attribution"), Text(entry, "url")});
    catalog.categories = ReadGroups(raw, "categories");
    catalog.collections = ReadGroups(raw, "collections");
    if (const auto items = raw.find("items"); items != raw.end() && items->is_array())
        for (const auto& entry : *items)
        {
            std::string why;
            auto item = entry.is_object() ? ReadItem(entry, why) : std::nullopt;
            if (!item) return fail(why.empty() ? "catalog.json holds an item that is not an object." : why);
            if (catalog.Find(item->id)) return fail(item->id + " is listed twice.");
            if (!catalog.Source(item->source)) return fail(item->id + " names an unknown source.");
            catalog.items.push_back(std::move(*item));
        }
    return catalog;
}

std::vector<const SagaAssetItem*> SearchSagaAssets(const SagaAssetCatalog& catalog, std::string_view text,
                                                    std::string_view category)
{
    std::vector<std::string> words;
    std::istringstream stream{Lower(text)};
    for (std::string word; stream >> word;) words.push_back(word);

    std::vector<const SagaAssetItem*> found;
    for (const auto& item : catalog.items)
    {
        if (!category.empty() && item.category != category) continue;
        std::string haystack = Lower(item.title) + ' ' + Lower(catalog.CategoryTitle(item.category)) + ' ' +
            Lower(item.collection) + ' ' + Lower(item.id);
        for (const auto& keyword : item.keywords) haystack += ' ' + Lower(keyword);
        if (std::all_of(words.begin(), words.end(),
                [&](const std::string& word) { return haystack.find(word) != std::string::npos; }))
            found.push_back(&item);
    }
    return found;
}

namespace
{
// Catalog items and user files produce the same self-contained project model.
std::string EncodeModel(const SagaEngine::Resources::StaticModel& model, const std::string& id,
                        SagaModelDecoder decodeImage, Json provenance, std::string& output, bool flattenAlpha = false)
{
    Json material = {{"shaderDependency", "renderer.solid"}, {"baseColor", model.baseColor},
                     {"metallic", model.metallic}, {"roughness", model.roughness}};
    if (!model.albedoImage.empty())
    {
        auto image = decodeImage ? decodeImage(model.albedoImage) : std::nullopt;
        constexpr auto maxSide = SagaEngine::Resources::StaticModel::kMaxAlbedoSide;
        if (!image || !image->width || !image->height || image->width > maxSide || image->height > maxSide ||
            image->rgba8.size() != image->width * image->height * 4U)
            return "Expected a decodable PNG or JPEG texture up to 2048 by 2048 pixels.";
        if (flattenAlpha)
            for (std::size_t i = 3; i < image->rgba8.size(); i += 4) image->rgba8[i] = 255;
        material["albedo"] = {{"width", image->width}, {"height", image->height},
                              {"rgba8", Base64(image->rgba8)}};
    }
    const Json asset = {{"schemaVersion", 1}, {"assetId", id}, {"kind", "static-model"},
        {"geometry", ModelGeometry(model)}, {"material", std::move(material)},
        {"provenance", std::move(provenance)}};
    output = asset.dump();
    return {};
}

KitObject ModelObject(const std::string& name, std::optional<std::size_t> parent,
                      const SagaEngine::Math::Transform& local, const std::string& id)
{
    const auto& p = local.position;
    const auto& q = local.rotation;
    const auto& s = local.scale;
    auto components = Json::array({{{"type", "Transform"}, {"position", {p.x, p.y, p.z}},
                                    {"rotation", {q.x, q.y, q.z, q.w}}, {"scale", {s.x, s.y, s.z}}}});
    if (!id.empty())
        components.push_back({{"type", "MeshRenderer"}, {"meshAssetId", id + ".mesh"},
                              {"materialAssetId", id + ".material"}});
    return {name, components.dump(), parent};
}

KitItem ModelPart(const std::string& id, const std::string& title)
{
    KitItem part;
    part.displayName = title;
    part.objects.push_back(ModelObject(title, std::nullopt, {}, id));
    return part;
}

const ModelFormat* FormatOf(const fs::path& file)
{
    return ModelFormatForFile(SagaEngine::Core::PathToUtf8(file.filename()));
}

std::optional<SagaEngine::Resources::StaticScene> ReadModelScene(
    ModelReader reader, const std::vector<std::uint8_t>& bytes, std::string& problem,
    std::vector<std::string>* omissions)
{
    switch (reader)
    {
    case ModelReader::Glb:
        return SagaEngine::Resources::ImportStaticScene(bytes, problem, omissions);
    case ModelReader::Obj:
    {
        // Geometry-only OBJ has one identity node. Keep ignoring sidecars.
        const std::string_view text{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
        auto model = SagaEngine::Resources::ImportObjModel(text, problem);
        if (!model) return {};
        SagaEngine::Resources::StaticScene scene;
        scene.surfaces.push_back({std::move(*model), "Surface 1"});
        scene.nodes.push_back({std::nullopt, "Mesh 1", {}, {0}});
        return scene;
    }
    }
    problem = "The model reader is unavailable.";
    return {};
}

// Readers provide parent-first nodes and shared surface indices. Build the
// whole part locally so cancellation or a bad texture publishes nothing.
std::optional<KitItem> PrepareModelScene(const SagaEngine::Resources::StaticScene& scene,
                                         const ModelFormat& format, const fs::path& name,
                                         const std::string& hash, SagaModelDecoder decodePng,
                                         std::string& problem, const ModelSurfaceProgress& progress)
{
    const auto stem = SagaEngine::Core::PathToUtf8(name.stem());
    const auto singleId = format.SourceId(hash);
    const Json provenance = {{"license", "LicenseRef-Unspecified"}, {"author", "Unknown"},
                             {"origin", std::string(format.label) + " sha256:" + hash}};

    // Preserve the existing single-model id, bytes and selection. Otherwise
    // place the file's pivot, leaving even its top-level node transforms intact.
    const bool simple = scene.nodes.size() == 1 && scene.surfaces.size() == 1 &&
                        scene.nodes.front().local == SagaEngine::Math::Transform{};
    auto part = ModelPart(simple ? singleId : "", stem);
    part.fits2D = false;
    std::size_t total = 0;
    if (progress && !progress(0, scene.surfaces.size())) return {};
    part.models.reserve(scene.surfaces.size());
    for (const auto& surface : scene.surfaces)
    {
        // Stable scene order lets instances and repeated drops share each surface.
        const auto id = scene.surfaces.size() == 1 ? singleId :
            format.SourceId(Sha256Hex(hash + "/surface/" + std::to_string(part.models.size())));
        std::string data;
        problem = EncodeModel(surface.model, id, decodePng, provenance, data, surface.flattenAlpha);
        if (!problem.empty())
        {
            problem = part.displayName + " / " + surface.name + ": " + problem;
            return {};
        }
        total += data.size();
        if (total > 128U * 1024U * 1024U)
        {
            problem = "The combined model sources exceed 128 MiB. Split the model or reduce texture sizes.";
            return {};
        }
        part.models.push_back({id, std::move(data)});
        if (progress && !progress(part.models.size(), scene.surfaces.size())) return {};
    }
    if (simple) return part;

    // One renderer carries one mesh/material pair. Extra surfaces become
    // children without changing the parent indices of later nodes.
    std::vector<std::size_t> objectForNode;
    objectForNode.reserve(scene.nodes.size());
    for (const auto& node : scene.nodes)
    {
        const auto parent = node.parent ? objectForNode[*node.parent] : 0;
        const auto index = part.objects.size();
        objectForNode.push_back(index);
        const auto& surfaces = node.surfaces;
        const auto id = surfaces.size() == 1 ? part.models[surfaces.front()].id : std::string{};
        part.objects.push_back(ModelObject(node.name, parent, node.local, id));
        if (surfaces.size() > 1)
            for (const auto i : surfaces)
                part.objects.push_back(ModelObject(scene.surfaces[i].name, index, {}, part.models[i].id));
    }
    return part;
}

/// Keeps the model's source in the project once, as PlaceSagaModel says.
/// Empty on success, otherwise why it could not.
std::string RegisterSagaModel(EditorDocumentWorkspace& workspace, const SagaAssetCatalog& catalog,
                              const SagaAssetItem& item, SagaModelDecoder decodePng)
{
    const auto* source = catalog.Source(item.source);
    if (!SafeId(item.id) || item.title.empty() || item.models.empty() || !source ||
        source->license.empty() || source->attribution.empty())
        return "Expected a catalog model with its license and credit.";
    // The first variant is the default shown by the Kit preview and placement marker.
    const auto& entry = item.models.front();
    std::error_code error;
    const auto path = catalog.root / entry.file;
    if (!SafeRelative(entry.file) || !fs::is_regular_file(path, error) ||
        fs::file_size(path, error) > 32U * 1024U * 1024U || error)
        return "Expected a model file up to 32 MiB.";
    const auto bytes = ReadBytes(path);
    if (!bytes || Sha256Hex(*bytes) != entry.sha256)
        return "The model does not match its catalog hash.";

    std::string data;
    std::string problem;
    const auto model = SagaEngine::Resources::ImportStaticModel({bytes->begin(), bytes->end()}, problem);
    if (!model) return problem;
    problem = EncodeModel(*model, item.id, decodePng,
        {{"license", source->license}, {"author", source->attribution},
         {"origin", item.source + "/" + entry.file + " sha256:" + entry.sha256}}, data);
    if (!problem.empty()) return problem;
    return workspace.RegisterStaticModel(item.id, data);
}
} // namespace

std::optional<KitItem> ImportGlbPart(const fs::path& file, SagaModelDecoder decodePng, std::string& problem)
{
    const auto* format = FormatOf(file);
    if (!format || format->reader != ModelReader::Glb)
    {
        problem = "Choose one local .glb file.";
        return {};
    }
    return ImportLocalModelPart(file, decodePng, problem);
}

std::optional<KitItem> ImportLocalModelPart(const fs::path& file, SagaModelDecoder decodePng, std::string& problem,
                                            const ModelSurfaceProgress& progress, std::vector<std::string>* omissions)
{
    problem.clear();
    if (omissions) omissions->clear();
    std::error_code error;
    if (!FormatOf(file) || !fs::is_regular_file(file, error))
    {
        problem = "Choose one supported local 3D model file.";
        return {};
    }
    const auto size = fs::file_size(file, error);
    if (error || !size || size > 32U * 1024U * 1024U)
    {
        problem = "Expected a non-empty model file up to 32 MiB.";
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream input(file, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
    {
        problem = "Could not read the model. Check that it is available and has finished saving.";
        return {};
    }

    return ImportModelPartBytes(file.filename(), bytes, decodePng, problem, progress, omissions);
}

std::optional<KitItem> ImportModelPartBytes(const fs::path& name, const std::vector<std::uint8_t>& bytes,
                                            SagaModelDecoder decodePng, std::string& problem,
                                            const ModelSurfaceProgress& progress, std::vector<std::string>* omissions)
{
    problem.clear();
    if (omissions) omissions->clear();
    const auto* format = FormatOf(name);
    if (name.has_parent_path() || !format ||
        bytes.empty() || bytes.size() > 32U * 1024U * 1024U)
    {
        problem = "Expected a supported 3D model up to 32 MiB.";
        return {};
    }
    const auto scene = ReadModelScene(format->reader, bytes, problem, omissions);
    if (!scene) return {};
    // Reuse identical drops across folders. Different revisions of the same file
    // remain independent. Keep the full digest in the source, never a local path.
    const std::string_view raw{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    return PrepareModelScene(*scene, *format, name, Sha256Hex(raw), decodePng, problem, progress);
}

namespace
{
/// A quad on the X/Y plane facing +Z, `width` by `height` meters, its pivot
/// at the origin. The picture's top row is v = 0.
Json SpriteQuad(double width, double height, double pivotX, double pivotY)
{
    const auto left = static_cast<float>(-pivotX * width);
    const auto bottom = static_cast<float>(-pivotY * height);
    const auto right = left + static_cast<float>(width);
    const auto top = bottom + static_cast<float>(height);
    SagaEngine::Resources::StaticModel quad;
    quad.vertices = {
        {left, bottom, 0, 0, 0, 1, 0, 1}, {right, bottom, 0, 0, 0, 1, 1, 1},
        {right, top, 0, 0, 0, 1, 1, 0}, {left, top, 0, 0, 0, 1, 0, 0}};
    quad.indices = {0, 1, 2, 0, 2, 3};
    return ModelGeometry(quad);
}
}

std::optional<KitItem> ImportSpritePartBytes(const fs::path& name, const std::vector<std::uint8_t>& png,
                                             SagaModelDecoder decodePng, const SpriteImportOptions& options,
                                             std::string& problem)
{
    problem.clear();
    const auto ext = SagaEngine::Core::PathToUtf8(name.extension());
    if (name.has_parent_path() || Lower(ext) != ".png" ||
        png.empty() || png.size() > 32U * 1024U * 1024U)
    {
        problem = "Expected a PNG picture up to 32 MiB.";
        return {};
    }
    if (!(options.pixelsPerUnit >= 1.0 && options.pixelsPerUnit <= 10000.0) ||
        !(options.pivotX >= 0.0 && options.pivotX <= 1.0) || !(options.pivotY >= 0.0 && options.pivotY <= 1.0) ||
        options.rows < 1 || options.columns > 256 || options.rows > 256)
    {
        problem = "Expected 1 to 10000 pixels per meter, a pivot from 0 to 1 and at most 256 frames.";
        return {};
    }
    const auto image = decodePng ? decodePng(png) : std::nullopt;
    if (!image || !image->width || !image->height || image->width > 2048 || image->height > 2048 ||
        image->rgba8.size() != std::size_t{image->width} * image->height * 4U)
    {
        problem = "Expected a PNG picture up to 2048 by 2048 pixels.";
        return {};
    }
    auto cut = options;
    if (cut.columns == 0)
        cut.columns = cut.rows == 1 && image->width % image->height == 0 && image->width / image->height >= 2
            ? image->width / image->height : 1;
    if (cut.columns * cut.rows > 256)
    {
        problem = "Expected at most 256 frames.";
        return {};
    }
    if (image->width % cut.columns || image->height % cut.rows)
    {
        problem = "The picture does not split evenly into " + std::to_string(cut.columns) + " by " +
            std::to_string(cut.rows) + " frames.";
        return {};
    }
    const auto frameWidth = image->width / cut.columns;
    const auto frameHeight = image->height / cut.rows;
    const bool pixelArt = options.pixelArt.value_or(std::max(frameWidth, frameHeight) <= 64);
    // Hard pixels stay hard when the renderer smooths the enlarged picture.
    const auto longer = std::max(frameWidth, frameHeight);
    const auto scale = pixelArt ? std::max<std::uint32_t>(1, std::min<std::uint32_t>(256 / longer, 2048 / longer)) : 1;

    const std::string_view raw{reinterpret_cast<const char*>(png.data()), png.size()};
    const auto hash = Sha256Hex(raw);
    // The settings are part of what the sprite is: the same picture cut
    // another way is another sprite.
    std::ostringstream settings;
    settings << options.pixelsPerUnit << ' ' << options.pivotX << ' ' << options.pivotY << ' '
             << pixelArt << ' ' << cut.columns << ' ' << cut.rows;
    const auto id = "sprite." + Sha256Hex(hash + settings.str()).substr(0, 32);
    const std::string title = SagaEngine::Core::PathToUtf8(name.stem());

    KitItem part;
    part.displayName = title;
    part.fits2D = true;
    std::string firstFrame;
    std::size_t frameNumber = 0;
    for (std::uint32_t row = 0; row < cut.rows; ++row)
        for (std::uint32_t column = 0; column < cut.columns; ++column)
        {
            ++frameNumber;
            std::vector<std::uint8_t> pixels;
            pixels.reserve(std::size_t{frameWidth} * scale * frameHeight * scale * 4U);
            bool visible = false;
            for (std::uint32_t y = 0; y < frameHeight * scale; ++y)
                for (std::uint32_t x = 0; x < frameWidth * scale; ++x)
                {
                    const auto sourceX = column * frameWidth + x / scale;
                    const auto sourceY = row * frameHeight + y / scale;
                    const auto at = (std::size_t{sourceY} * image->width + sourceX) * 4U;
                    pixels.insert(pixels.end(), image->rgba8.begin() + static_cast<std::ptrdiff_t>(at),
                                  image->rgba8.begin() + static_cast<std::ptrdiff_t>(at + 4));
                    visible = visible || image->rgba8[at + 3] != 0;
                }
            if (!visible) continue;
            const auto frameId = cut.columns * cut.rows == 1 ? id : id + "-" + std::to_string(frameNumber);
            Json material = {{"shaderDependency", "renderer.solid"}, {"baseColor", {1, 1, 1, 1}},
                {"surface", "sprite"},
                {"albedo", {{"width", frameWidth * scale}, {"height", frameHeight * scale},
                            {"rgba8", Base64(pixels)}}}};
            const Json asset = {{"schemaVersion", 1}, {"assetId", frameId}, {"kind", "static-model"},
                {"geometry", SpriteQuad(frameWidth / options.pixelsPerUnit, frameHeight / options.pixelsPerUnit,
                                        options.pivotX, options.pivotY)},
                {"material", std::move(material)},
                {"provenance", {{"license", "LicenseRef-Unspecified"}, {"author", "Unknown"},
                                {"origin", "PNG sha256:" + hash}}}};
            part.models.push_back({frameId, asset.dump()});
            if (firstFrame.empty()) firstFrame = frameId;
        }
    if (firstFrame.empty())
    {
        problem = "The picture has no visible pixels.";
        return {};
    }
    auto components = Json::array({
        {{"type", "Transform"}, {"position", {0, 0, 0}}, {"rotation", {0, 0, 0, 1}}, {"scale", {1, 1, 1}}},
        {{"type", "Sprite"}, {"spriteAssetId", firstFrame}, {"color", {1, 1, 1, 1}},
         {"flipX", false}, {"flipY", false}, {"layer", "Middle"}, {"order", 0}}});
    // A sheet plays its frames, in order, as the sprite's first animation.
    if (part.models.size() > 1)
    {
        Json frames = Json::array();
        for (const auto& model : part.models) frames.push_back(model.id);
        components.push_back({{"type", "SpriteAnimation"},
            {"clips", Json::array({{{"name", "idle"}, {"frames", std::move(frames)},
                                    {"framesPerSecond", 10}, {"loop", true}}})},
            {"playing", "idle"}, {"followMotion", false}, {"faceMovement", false}});
    }
    part.objects.push_back({title, components.dump(), std::nullopt, "Sprite", "World"});
    return part;
}

std::optional<KitItem> ImportLocalSpritePart(const fs::path& file, SagaModelDecoder decodePng,
                                             const SpriteImportOptions& options, std::string& problem)
{
    problem.clear();
    std::error_code error;
    const auto size = fs::file_size(file, error);
    if (error || !fs::is_regular_file(file, error) || size == 0 || size > 32U * 1024U * 1024U)
    {
        problem = "Expected a non-empty PNG picture up to 32 MiB.";
        return {};
    }
    std::vector<std::uint8_t> bytes(static_cast<std::size_t>(size));
    std::ifstream input(file, std::ios::binary);
    if (!input.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())) ||
        input.peek() != std::char_traits<char>::eof() || input.bad())
    {
        problem = "Could not read the picture. Check that it is available and has finished saving.";
        return {};
    }
    return ImportSpritePartBytes(file.filename(), bytes, decodePng, options, problem);
}

KitPlacement PlaceImportedModel(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                const std::string& id, const std::string& title, std::optional<KitPlacementAt> at)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || scene->Dimension() != SceneDimension::ThreeD)
        return {{}, {}, "Open a 3D scene to place a model."};
    if (!workspace.HasImportedModel(id))
        return {{}, {}, "The imported model is missing or its project source is invalid."};
    return PlaceKitItem(workspace, journal, ModelPart(id, title.empty() ? id : title), std::nullopt, at);
}

KitPlacement PlaceSagaModel(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                            const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                            SagaModelDecoder decodePng, std::optional<KitPlacementAt> at)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || scene->Dimension() != SceneDimension::ThreeD)
        return {{}, {}, "Open a 3D scene to place a model."};
    if (auto problem = RegisterSagaModel(workspace, catalog, item, decodePng); !problem.empty())
        return {{}, {}, std::move(problem)};
    const auto* source = catalog.Source(item.source);

    const auto part = ModelPart(item.id, item.title);
    auto result = PlaceKitItem(workspace, journal, part, std::nullopt, at);
    if (result.entityId) result.note += " Credit: " + source->attribution;
    else result.failure += " The model source stays in the project.";
    return result;
}

namespace
{
/// The catalog item's first 2D look as a one-sprite part, named after the
/// asset and credited to its source. `metersTall` is the picture's height in
/// the scene; its origin is `pivotY` up from its bottom edge.
std::optional<KitItem> CostumeSprite(const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                                     SagaModelDecoder decodePng, double metersTall, double pivotY,
                                     std::string& problem)
{
    const auto* source = catalog.Source(item.source);
    if (!SafeId(item.id) || item.costumes.empty() || !source || source->license.empty() ||
        source->attribution.empty())
    {
        problem = item.title + " has no 2D look with its license and credit.";
        return {};
    }
    const auto& costume = item.costumes.front();
    const auto bytes = SafeRelative(costume.file) ? ReadBytes(catalog.root / costume.file) : std::nullopt;
    if (!bytes || Sha256Hex(*bytes) != costume.sha256)
    {
        problem = "The picture of " + item.title + " does not match its catalog hash.";
        return {};
    }

    SpriteImportOptions options;
    options.pixelsPerUnit = costume.height > 0 ? costume.height / metersTall : 100.0;
    options.pivotY = pivotY;
    options.rows = 1;
    options.columns = 1;
    const std::vector<std::uint8_t> png(bytes->begin(), bytes->end());
    auto part = ImportSpritePartBytes(fs::path(costume.file).filename(), png, decodePng, options, problem);
    if (!part) return {};
    if (part->models.size() != 1 || part->objects.size() != 1)
    {
        problem = "The picture of " + item.title + " could not be made into one sprite.";
        return {};
    }

    // The sprite is the catalog's. A picture cut another way is another sprite.
    const auto picked = part->models.front().id;
    const auto id = metersTall == 2.0 && pivotY == 0.0 ? item.id + ".sprite"
                                                        : item.id + ".sprite-" + picked.substr(7, 8);
    Json asset = Json::parse(part->models.front().assetJson, nullptr, false);
    if (!asset.is_object())
    {
        problem = "The picture of " + item.title + " could not be read.";
        return {};
    }
    asset["assetId"] = id;
    asset["provenance"] = {{"license", source->license}, {"author", source->attribution},
                           {"origin", item.source + "/" + costume.file + " sha256:" + costume.sha256}};
    part->models.front() = {id, asset.dump()};
    Json components = Json::parse(part->objects.front().componentsJson, nullptr, false);
    if (!components.is_array())
    {
        problem = "The picture of " + item.title + " could not be read.";
        return {};
    }
    for (auto& component : components)
        if (component.is_object() && component.value("spriteAssetId", std::string{}) == picked)
            component["spriteAssetId"] = id;
    part->objects.front().componentsJson = components.dump();
    part->objects.front().name = item.title;
    part->displayName = item.title;
    return part;
}
} // namespace

namespace
{
/// In a 2D scene a ready-made part wears its look's picture in place of its
/// block, as big as the block was, so a coin is a coin and not a grey square.
KitItem KitItemInTwoDimensions(const KitItem& part, const SagaAssetCatalog* catalog, SagaModelDecoder decodePng,
                               std::string* note)
{
    const auto* item = catalog ? catalog->Find(part.look) : nullptr;
    if (!item || item->costumes.empty()) return part;
    Json components = Json::parse(part.objects.front().componentsJson, nullptr, false);
    if (!components.is_array()) return part;
    const auto renderer = std::find_if(components.begin(), components.end(), [](const Json& component)
        { return component.is_object() && component.value("type", std::string{}) == "MeshRenderer"; });
    if (renderer == components.end()) return part;
    // The block's height on the screen is the picture's.
    double tall = 1.0;
    for (const auto& component : components)
        if (component.is_object() && component.value("type", std::string{}) == "Transform" &&
            component.contains("scale") && component["scale"].is_array() && component["scale"].size() == 3 &&
            component["scale"][1].is_number())
            tall = std::abs(component["scale"][1].get<double>());
    if (!(tall > 0.01)) tall = 1.0;
    std::string problem;
    const auto sprite = CostumeSprite(*catalog, *item, decodePng, 1.0, 0.5, problem);
    if (!sprite)
    {
        if (note) *note = "It keeps its shape: " + problem;
        return part;
    }
    const auto look = Json::parse(sprite->objects.front().componentsJson, nullptr, false);
    const auto picture = std::find_if(look.begin(), look.end(), [](const Json& component)
        { return component.is_object() && component.value("type", std::string{}) == "Sprite"; });
    if (picture == look.end()) return part;
    auto drawn = *picture;
    if (renderer->contains("color")) drawn["color"] = (*renderer)["color"];
    *renderer = std::move(drawn);
    // A flat picture is one unit tall at this scale; the block's own height stays its size.
    for (auto& component : components)
        if (component.is_object() && component.value("type", std::string{}) == "Transform" &&
            component.contains("scale") && component["scale"].is_array() && component["scale"].size() == 3)
        {
            component["scale"][0] = tall;
            component["scale"][2] = 1;
        }
    KitItem dressed = part;
    dressed.objects.front().componentsJson = components.dump();
    dressed.models.insert(dressed.models.end(), sprite->models.begin(), sprite->models.end());
    return dressed;
}
} // namespace

KitItem KitItemInScene(EditorDocumentWorkspace& workspace, const KitItem& part, const SagaAssetCatalog* catalog,
                       SagaModelDecoder decodePng, std::string* note)
{
    const auto* scene = workspace.ActiveScene();
    // A part that plays Saga's own sounds brings them into the project.
    if (catalog && workspace.Project() &&
        std::any_of(part.scripts.begin(), part.scripts.end(),
                    [](const KitScript& script) { return PlaysSagaSound(script.source); }))
    {
        if (auto problem = AddSagaSounds(workspace.Project()->rootPath, catalog->root / "Saga" / "Sounds");
            !problem.empty())
        {
            if (note) *note = "It plays no sound: " + problem;
        }
        // The project file was written beside the editor: read it again.
        else if (auto* project = workspace.ProjectSource(); project && !project->Snapshot().dirty)
            (void)project->Reload();
    }
    if (part.look.empty() || part.objects.empty() || !scene) return part;
    if (scene->Dimension() == SceneDimension::TwoD) return KitItemInTwoDimensions(part, catalog, decodePng, note);
    const auto* item = catalog ? catalog->Find(part.look) : nullptr;
    if (!item)
    {
        if (note) *note = "Its " + part.look + " model was not found, so it keeps its shape.";
        return part;
    }
    Json components = Json::parse(part.objects.front().componentsJson, nullptr, false);
    if (!components.is_array()) return part;
    // A part with no shape of its own, such as a template, only shows the model on its card.
    if (std::none_of(components.begin(), components.end(), [](const Json& component)
        { return component.is_object() && component.value("type", std::string{}) == "MeshRenderer"; }))
        return part;
    if (auto problem = RegisterSagaModel(workspace, *catalog, *item, decodePng); !problem.empty())
    {
        if (note) *note = "It keeps its shape: " + problem;
        return part;
    }
    bool dressed = false;
    for (auto& component : components)
    {
        if (!component.is_object()) continue;
        const auto type = component.value("type", std::string{});
        if (type == "Transform")
        {
            // The model has its own size and stands on its base.
            component["scale"] = {1, 1, 1};
            if (component.contains("position") && component["position"].is_array() &&
                component["position"].size() == 3)
                component["position"][1] = 0;
        }
        else if (type == "MeshRenderer")
        {
            component["meshAssetId"] = item->id + ".mesh";
            component["materialAssetId"] = item->id + ".material";
            dressed = true;
        }
    }
    if (!dressed) return part;
    // A collider takes the model's size, standing on its base like the model.
    if (!item->models.empty())
    {
        const auto& size = item->models.front().dimensions;
        if (size[0] > 0 && size[1] > 0 && size[2] > 0)
            for (auto& component : components)
                if (component.is_object() && component.value("type", std::string{}) == "Collider")
                {
                    component["size"] = {size[0], size[1], size[2]};
                    component["center"] = {0, size[1] / 2, 0};
                }
    }
    KitItem dressedPart = part;
    dressedPart.objects.front().componentsJson = components.dump();
    return dressedPart;
}

KitPlacement ReplaceSagaModelAppearance(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                        const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                                        const std::string& entityId, SagaModelDecoder decodePng)
{
    auto* scene = workspace.ActiveScene();
    if (!scene || scene->Dimension() != SceneDimension::ThreeD)
        return {{}, {}, "Open a 3D scene to change an object's appearance."};
    const auto* entity = scene->FindEntity(entityId);
    if (!entity) return {{}, {}, "Select an object in the scene first."};
    const auto name = entity->name.empty() ? entityId : entity->name;
    if (auto problem = RegisterSagaModel(workspace, catalog, item, decodePng); !problem.empty())
        return {{}, {}, std::move(problem)};
    SceneDocumentTransaction edit(*scene, journal);
    if (!edit.SetAppearance(entityId, item.id + ".mesh", item.id + ".material"))
        return {{}, {}, name + " already looks like " + item.title + "."};
    KitPlacement result;
    result.entityId = entityId;
    result.note = name + " now looks like " + item.title + " and keeps its behavior.";
    if (const auto* source = catalog.Source(item.source)) result.note += " Credit: " + source->attribution;
    return result;
}


KitPlacement PlaceSagaCostume(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                              const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                              SagaModelDecoder decodePng, std::optional<KitPlacementAt> at)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene || scene->Dimension() != SceneDimension::TwoD)
        return {{}, {}, "Open a 2D scene to place a picture."};
    std::string problem;
    auto part = CostumeSprite(catalog, item, decodePng, 2.0, 0.0, problem);
    if (!part) return {{}, {}, std::move(problem)};
    auto result = PlaceKitItem(workspace, journal, *part, std::nullopt, at);
    if (result.entityId)
        if (const auto* source = catalog.Source(item.source))
            result.note = item.title + " added. Credit: " + source->attribution;
    return result;
}

std::string AddStarterCharacter(EditorDocumentWorkspace& workspace, const SagaAssetCatalog& catalog,
                                SagaModelDecoder decodePng, std::string_view itemId)
{
    const auto* scene = workspace.ActiveScene();
    if (!scene) return "The new project has no scene.";
    const auto* item = catalog.Find(itemId);
    if (!item) return "Saga Assets have no " + std::string(itemId) + ".";
    // A fresh project opens with nothing to undo, so this step is not kept.
    UndoRedoStack journal;
    KitPlacementAt at;
    KitPlacement placed;
    if (scene->Dimension() == SceneDimension::TwoD)
    {
        at.twoDimensional = true;
        placed = PlaceSagaCostume(workspace, journal, catalog, *item, decodePng, at);
    }
    else
    {
        // Behind the player start, facing the camera, so a player does not
        // start inside it.
        at.position = {0.0f, 0.0f, -2.0f};
        placed = PlaceSagaModel(workspace, journal, catalog, *item, decodePng, at);
    }
    if (!placed.entityId) return placed.failure;
    if (!workspace.SaveAll()) return item->title + " was added, but the scene could not be saved.";
    return {};
}

fs::path SagaAssetProjectFolder(const SagaAssetItem& item)
{
    return fs::path("Content") / "SagaAssets" / item.id;
}

bool ProjectHasSagaAsset(const fs::path& projectRoot, const SagaAssetItem& item)
{
    if (!SafeId(item.id))
        return false;
    return ReadCopyRecord(projectRoot / SagaAssetProjectFolder(item), item.id).has_value();
}

SagaAssetImport ImportSagaAsset(const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                                const fs::path& projectRoot, SagaAssetParts parts)
{
    SagaAssetImport result;
    if (!SafeId(item.id))
    {
        result.failure = "The asset has no usable id.";
        return result;
    }
    const auto* source = catalog.Source(item.source);
    if (!source)
    {
        result.failure = item.title + " names an unknown source.";
        return result;
    }
    result.credit = source->attribution;

    struct Copy { std::string from; std::string hash; };
    std::vector<Copy> copies;
    if (parts != SagaAssetParts::Models)
        for (const auto& costume : item.costumes) copies.push_back({costume.file, costume.sha256});
    if (parts != SagaAssetParts::Costumes)
        for (const auto& model : item.models)
        {
            copies.push_back({model.file, model.sha256});
            if (!model.preview.empty()) copies.push_back({model.preview, {}});
        }
    if (copies.empty())
    {
        result.failure = parts == SagaAssetParts::Models ? item.title + " has no 3D model."
                                                         : item.title + " has no 2D costume.";
        return result;
    }

    // Read and check every file before anything is written.
    CopyFiles payload;
    std::set<std::string> names{"asset.json"};
    Json files = Json::array();
    for (const auto& copy : copies)
    {
        auto bytes = ReadBytes(catalog.root / copy.from);
        if (!bytes)
        {
            result.failure = "Saga could not read " + copy.from + ".";
            return result;
        }
        const std::string hash = Sha256Hex(*bytes);
        if (!copy.hash.empty() && hash != copy.hash)
        {
            result.failure = copy.from + " is damaged: its contents do not match the catalog.";
            return result;
        }
        const std::string name = fs::path(copy.from).filename().string();
        if (name.empty() || name.back() == '.' || name.back() == ' ' ||
            name.find_first_of(":\\") != std::string::npos || !names.insert(Lower(name)).second)
        {
            result.failure = "The asset contains an invalid or duplicate file name: " + name + ".";
            return result;
        }
        files.push_back({{"file", name}, {"sha256", hash}});
        payload.emplace_back(name, std::move(*bytes));
    }

    Json record = {
        {"schema", kImportSchema}, {"schemaVersion", 1},
        {"id", item.id}, {"title", item.title}, {"category", item.category},
        {"source", source->title}, {"license", source->license}, {"credit", source->attribution},
        {"files", files},
    };
    if (!source->url.empty()) record["url"] = source->url;
    if (parts != SagaAssetParts::Models && !item.clips.empty())
    {
        Json clips = Json::array();
        for (const auto& clip : item.clips)
        {
            Json steps = Json::array();
            for (const auto& [costume, ms] : clip.steps)
                steps.push_back({fs::path(item.costumes[costume].file).filename().string(), ms});
            clips.push_back({{"title", clip.title}, {"loop", clip.loop}, {"steps", steps}});
        }
        record["clips"] = clips;
    }
    payload.emplace_back("asset.json", record.dump(2) + "\n");

    result.folder = SagaAssetProjectFolder(item);
    result.failure = PublishCopy(projectRoot / result.folder, record, payload);
    if (!result.failure.empty())
    {
        result.failure = "Could not copy " + result.folder.generic_string() + ". " + result.failure;
        return result;
    }
    for (const auto& file : payload)
        result.files.push_back(result.folder / file.first);
    return result;
}

} // namespace SagaEditor
