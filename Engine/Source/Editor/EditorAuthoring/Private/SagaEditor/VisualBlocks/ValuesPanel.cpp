// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/VisualBlocks/ValuesPanel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <optional>
#include <sstream>
#include <system_error>
#include <variant>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::ordered_json;
namespace fs = std::filesystem;

constexpr const char* kDocumentId = "saga.values";
constexpr const char* kDocumentPath = "@saga/values.rml";
constexpr const char* kStylesheetPath = "@saga/values.rcss";
constexpr const char* kFontPath = "@saga/DejaVuSans.ttf";
constexpr const char* kFontFamily = "DejaVu Sans";
constexpr const char* kNewConfigPath = "Content/UI/runtime.ui.json";

std::optional<Json> Read(const fs::path& path)
{
    std::ifstream input(path, std::ios::binary);
    if (!input) return std::nullopt;
    std::stringstream text;
    text << input.rdbuf();
    auto json = Json::parse(text.str(), nullptr, false);
    if (json.is_discarded() || !json.is_object()) return std::nullopt;
    return json;
}

/// Writes next to the file, then puts it in place, so a failed write leaves the old file whole.
bool Write(const fs::path& path, const Json& json)
{
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    const auto next = path.string() + ".saving";
    {
        std::ofstream output(next, std::ios::binary | std::ios::trunc);
        if (!output) return false;
        output << json.dump(2) << "\n";
        if (!output) return false;
    }
    fs::rename(next, path, error);
    if (error) fs::remove(next, error);
    return !error;
}

std::optional<fs::path> ProjectFile(const fs::path& root)
{
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(root, error))
        if (entry.is_regular_file() && entry.path().extension() == ".sagaproj") return entry.path();
    return std::nullopt;
}

/// "EmptyProject" becomes "empty-project": the start of a screen id.
std::string Slug(const std::string& name)
{
    std::string slug;
    for (std::size_t index = 0; index < name.size(); ++index)
    {
        const unsigned char c = static_cast<unsigned char>(name[index]);
        if (c >= 'A' && c <= 'Z')
        {
            if (index > 0 && !slug.empty() && slug.back() != '-') slug += '-';
            slug += static_cast<char>(c + 32);
        }
        else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) slug += static_cast<char>(c);
        else if (!slug.empty() && slug.back() != '-') slug += '-';
    }
    while (!slug.empty() && slug.back() == '-') slug.pop_back();
    return slug.empty() ? std::string("game") : slug;
}

/// The project's screen file: its path, its id, and whether the project names it yet.
struct Screen
{
    fs::path manifestPath;
    Json manifest;
    fs::path configPath;
    std::string screenId;
    bool named = false;
};

std::variant<Screen, std::string> FindScreen(const fs::path& root)
{
    const auto manifestPath = ProjectFile(root);
    if (!manifestPath) return std::string("The project file could not be found.");
    auto manifest = Read(*manifestPath);
    if (!manifest) return std::string("The project file could not be read.");
    Screen screen{*manifestPath, std::move(*manifest), {}, {}, false};
    if (screen.manifest.contains("uiDocuments") && screen.manifest["uiDocuments"].is_array())
        for (const auto& item : screen.manifest["uiDocuments"])
            if (item.is_object() && item.value("kind", std::string{}) == "ui-config")
            {
                screen.configPath = root / item.value("path", std::string{});
                screen.screenId = item.value("id", std::string{});
                screen.named = true;
                return screen;
            }
    screen.configPath = root / kNewConfigPath;
    screen.screenId = Slug(manifestPath->stem().string()) + ".ui";
    return screen;
}

Json& ArrayIn(Json& object, const char* name)
{
    if (!object.contains(name) || !object[name].is_array()) object[name] = Json::array();
    return object[name];
}

bool IsPanelBinding(const Json& binding, const WatchedValue& value)
{
    return binding.is_object() && binding.value("documentId", std::string{}) == kDocumentId &&
        binding.value("behaviorId", std::string{}) == value.behaviorId &&
        binding.value("entityId", std::string{}) == value.entityId &&
        binding.value("stateKey", std::string{}) == value.stateKey;
}

/// Braces start a placeholder in a screen text, so a label keeps none.
std::string Label(const std::string& label)
{
    std::string plain;
    for (const char c : label)
        if (c != '{' && c != '}') plain += c;
    return plain;
}
} // namespace

std::string WatchValue(const fs::path& projectRoot, const WatchedValue& value, const ValuesPanelSwitch& panel)
{
    if (value.behaviorId.empty() || value.entityId.empty() || value.stateKey.empty())
        return "Pick a variable of an object in the scene first.";
    if (panel.behaviorId.empty() || panel.entityId.empty()) return "The values panel needs the Game object.";
    auto found = FindScreen(projectRoot);
    if (auto* failure = std::get_if<std::string>(&found)) return *failure;
    auto& screen = std::get<Screen>(found);

    Json config;
    if (screen.named)
    {
        auto read = Read(screen.configPath);
        if (!read) return "The project's screen file could not be read.";
        config = std::move(*read);
        if (config.value("schemaVersion", 0) != 2)
            return "The project's screen file uses the first format; the values panel needs the second.";
    }
    else
    {
        std::error_code error;
        if (fs::exists(screen.configPath, error))
            return "Content/UI/runtime.ui.json is there, but the project does not name it.";
        config = Json{{"documents", Json::array()}, {"fonts", Json::array()},
                      {"inputLabelBindings", Json::array()}, {"schemaVersion", 2},
                      {"screenId", screen.screenId}, {"stylesheets", Json::array()},
                      {"textBindings", Json::array()}};
    }

    auto& bindings = ArrayIn(config, "textBindings");
    if (std::any_of(bindings.begin(), bindings.end(), [&](const Json& item) { return IsPanelBinding(item, value); }))
        return {};
    std::string element = value.elementId;
    std::string format = "{value}";
    std::vector<bool> used(kValuesPanelLines + 1, false);
    for (const auto& item : bindings)
        if (item.is_object() && item.value("documentId", std::string{}) == kDocumentId)
        {
            const auto element = item.value("elementId", std::string{});
            const std::string prefix = "saga-value-";
            if (element.rfind(prefix, 0) != 0) continue;
            const auto line = std::atoi(element.c_str() + prefix.size());
            if (line >= 1 && line <= kValuesPanelLines) used[static_cast<std::size_t>(line)] = true;
        }
    if (element.empty())
    {
        int line = 1;
        while (line <= kValuesPanelLines && used[static_cast<std::size_t>(line)]) ++line;
        if (line > kValuesPanelLines)
            return "The values panel shows " + std::to_string(kValuesPanelLines) + " values; take one off first.";
        element = "saga-value-" + std::to_string(line);
        format = Label(value.label.empty() ? value.stateKey : value.label) + ": {value}";
    }
    else if (std::any_of(bindings.begin(), bindings.end(), [&](const Json& item)
             { return item.is_object() && item.value("documentId", std::string{}) == kDocumentId &&
                      item.value("elementId", std::string{}) == element; }))
        return "Something else already shows in " + element + ".";
    bindings.push_back(Json{{"behaviorId", value.behaviorId}, {"documentId", kDocumentId},
                            {"elementId", element}, {"entityId", value.entityId},
                            {"format", format}, {"stateKey", value.stateKey},
                            {"valueType", value.valueType.empty() ? std::string("Double") : value.valueType}});

    // The panel shows while the Game object says so, which it does when the game starts.
    const Json visibility{{"behaviorId", panel.behaviorId}, {"entityId", panel.entityId},
                          {"equalsAny", Json::array({kValuesPanelShown})}, {"stateKey", kValuesPanelKey},
                          {"valueType", "String"}};
    auto& documents = ArrayIn(config, "documents");
    auto document = std::find_if(documents.begin(), documents.end(), [](const Json& item)
    { return item.is_object() && item.value("documentId", std::string{}) == kDocumentId; });
    if (document == documents.end())
        documents.push_back(Json{{"documentId", kDocumentId}, {"path", kDocumentPath}, {"visibility", visibility}});
    else (*document)["visibility"] = visibility;
    auto& styles = ArrayIn(config, "stylesheets");
    if (std::none_of(styles.begin(), styles.end(), [](const Json& item)
            { return item.is_object() && item.value("path", std::string{}) == kStylesheetPath; }))
        styles.push_back(Json{{"path", kStylesheetPath}});
    auto& fonts = ArrayIn(config, "fonts");
    if (std::none_of(fonts.begin(), fonts.end(), [](const Json& item)
            { return item.is_object() && item.value("family", std::string{}) == kFontFamily; }))
        fonts.push_back(Json{{"family", kFontFamily}, {"path", kFontPath}});
    (void)ArrayIn(config, "inputLabelBindings");

    if (!Write(screen.configPath, config)) return "The project's screen file could not be written.";
    if (!screen.named)
    {
        auto& references = ArrayIn(screen.manifest, "uiDocuments");
        references.push_back(Json{{"id", screen.screenId}, {"kind", "ui-config"}, {"path", kNewConfigPath}});
        if (!Write(screen.manifestPath, screen.manifest))
        {
            std::error_code error;
            fs::remove(screen.configPath, error);
            return "The project file could not be written.";
        }
    }
    return {};
}

std::string UnwatchValue(const fs::path& projectRoot, const WatchedValue& value)
{
    auto found = FindScreen(projectRoot);
    if (auto* failure = std::get_if<std::string>(&found)) return *failure;
    auto& screen = std::get<Screen>(found);
    if (!screen.named) return {};
    auto config = Read(screen.configPath);
    if (!config) return "The project's screen file could not be read.";
    auto& bindings = ArrayIn(*config, "textBindings");
    const auto before = bindings.size();
    for (auto item = bindings.begin(); item != bindings.end();)
        item = IsPanelBinding(*item, value) ? bindings.erase(item) : item + 1;
    if (bindings.size() == before) return {};
    const bool panelUsed = std::any_of(bindings.begin(), bindings.end(), [](const Json& item)
    { return item.is_object() && item.value("documentId", std::string{}) == kDocumentId; });
    if (!panelUsed)
    {
        // The panel goes with its last value; a screen that had nothing else goes too.
        auto& documents = ArrayIn(*config, "documents");
        for (auto item = documents.begin(); item != documents.end();)
            item = item->is_object() && item->value("documentId", std::string{}) == kDocumentId
                ? documents.erase(item) : item + 1;
        auto& styles = ArrayIn(*config, "stylesheets");
        for (auto item = styles.begin(); item != styles.end();)
            item = item->is_object() && item->value("path", std::string{}) == kStylesheetPath
                ? styles.erase(item) : item + 1;
        if (documents.empty())
        {
            auto& references = ArrayIn(screen.manifest, "uiDocuments");
            for (auto item = references.begin(); item != references.end();)
                item = item->is_object() && item->value("kind", std::string{}) == "ui-config"
                    ? references.erase(item) : item + 1;
            if (!Write(screen.manifestPath, screen.manifest)) return "The project file could not be written.";
            std::error_code error;
            fs::remove(screen.configPath, error);
            return {};
        }
        auto& fonts = ArrayIn(*config, "fonts");
        for (auto item = fonts.begin(); item != fonts.end();)
            item = item->is_object() && item->value("path", std::string{}) == kFontPath ? fonts.erase(item) : item + 1;
    }
    return Write(screen.configPath, *config) ? std::string{} : "The project's screen file could not be written.";
}

std::vector<std::string> WatchedKeys(const fs::path& projectRoot, const std::string& behaviorId,
                                     const std::string& entityId)
{
    std::vector<std::string> keys;
    auto found = FindScreen(projectRoot);
    auto* screen = std::get_if<Screen>(&found);
    if (!screen || !screen->named) return keys;
    const auto config = Read(screen->configPath);
    if (!config || !config->contains("textBindings") || !(*config)["textBindings"].is_array()) return keys;
    for (const auto& item : (*config)["textBindings"])
        if (item.is_object() && item.value("documentId", std::string{}) == kDocumentId &&
            item.value("behaviorId", std::string{}) == behaviorId && item.value("entityId", std::string{}) == entityId)
            keys.push_back(item.value("stateKey", std::string{}));
    return keys;
}

} // namespace SagaEditor
