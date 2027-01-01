// SPDX-License-Identifier: MPL-2.0
#include "SagaEditor/VisualBlocks/ValuesPanel.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>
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
        // The UI package's screen keeps the font when it is still there.
        const bool uiScreen = std::any_of(documents.begin(), documents.end(), [](const Json& item)
        { return item.is_object() && item.value("path", std::string{}).rfind("@saga/ui", 0) == 0; });
        auto& fonts = ArrayIn(*config, "fonts");
        for (auto item = fonts.begin(); !uiScreen && item != fonts.end();)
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

std::string ShowUiScreen(const fs::path& projectRoot, const UiScreenRequest& request,
                         std::vector<std::string>* buttonSlots)
{
    if (request.behaviorId.empty() || request.entityId.empty()) return "The UI package's screen needs the Screen object.";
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
            return "The project's screen file uses the first format; the UI package's screen needs the second.";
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

    const auto ours = [](const Json& item)
    { return item.is_object() && item.value("documentId", std::string{}).rfind(kUiDocumentId, 0) == 0; };
    // Each piece shows while the Screen object writes "shown" under its key.
    const auto shownBy = [&](const std::string& stateKey)
    {
        return Json{{"behaviorId", request.behaviorId}, {"entityId", request.entityId},
                    {"equalsAny", Json::array({"shown"})}, {"stateKey", stateKey}, {"valueType", "String"}};
    };
    auto& documents = ArrayIn(config, "documents");
    const auto findDocument = [&](const std::string& documentId)
    {
        return std::find_if(documents.begin(), documents.end(), [&](const Json& item)
        { return item.is_object() && item.value("documentId", std::string{}) == documentId; });
    };
    const auto placeDocument = [&](const std::string& documentId, const std::string& path, const std::string& stateKey)
    {
        const Json document{{"documentId", documentId}, {"path", path}, {"visibility", shownBy(stateKey)}};
        if (auto item = findDocument(documentId); item != documents.end()) *item = document;
        else documents.push_back(document);
    };
    placeDocument(kUiDocumentId, "@saga/ui.rml", kUiShownKey);
    placeDocument(kUiMenuDocumentId, "@saga/ui-menu.rml", "saga.ui.menu");
    placeDocument(kUiTalkDocumentId, "@saga/ui-talk.rml", "saga.ui.talk");

    auto& styles = ArrayIn(config, "stylesheets");
    if (std::none_of(styles.begin(), styles.end(), [](const Json& item)
            { return item.is_object() && item.value("path", std::string{}) == "@saga/ui.rcss"; }))
        styles.push_back(Json{{"path", "@saga/ui.rcss"}});
    auto& fonts = ArrayIn(config, "fonts");
    if (std::none_of(fonts.begin(), fonts.end(), [](const Json& item)
            { return item.is_object() && item.value("family", std::string{}) == kFontFamily; }))
        fonts.push_back(Json{{"family", kFontFamily}, {"path", kFontPath}});

    // Real bars are progress bindings, which Play reads from the object of the
    // first text binding. A project whose own bars read another object keeps
    // the bars drawn with the font.
    auto& progress = ArrayIn(config, "progressBindings");
    const bool realBars = std::all_of(progress.begin(), progress.end(), [&](const Json& item)
    { return ours(item) || (item.is_object() && item.value("entityId", std::string{}) == request.entityId); });

    // What the screen binds, by document and element; anything else of ours is from an older screen and goes.
    std::set<std::pair<std::string, std::string>> texts, fills;
    auto& bindings = ArrayIn(config, "textBindings");
    std::vector<Json> added;
    const auto showText = [&](const std::string& documentId, const std::string& elementId, const std::string& stateKey)
    {
        texts.emplace(documentId, elementId);
        if (std::any_of(bindings.begin(), bindings.end(), [&](const Json& item)
            { return item.is_object() && item.value("documentId", std::string{}) == documentId &&
                     item.value("elementId", std::string{}) == elementId; }))
            return;
        added.push_back(Json{{"behaviorId", request.behaviorId}, {"documentId", documentId},
                             {"elementId", elementId}, {"entityId", request.entityId}, {"format", "{value}"},
                             {"stateKey", stateKey}, {"valueType", "String"}});
    };
    static constexpr const char* kPieces[] = {"title", "subtitle", "top-left", "top-right", "bottom-left", "bottom-right"};
    static constexpr const char* kColors[] = {"white", "yellow", "red", "green", "blue", "black"};
    static constexpr const char* kSizes[] = {"small", "normal", "large"};
    for (const char* piece : kPieces)
        for (const char* color : kColors)
            for (const char* size : kSizes)
                showText(kUiDocumentId, std::string("saga-ui-") + piece + "-" + color + "-" + size,
                         std::string("saga.ui.") + piece + "." + color + "." + size);
    showText(kUiDocumentId, "saga-ui-countdown", "saga.ui.countdown");
    showText(kUiMenuDocumentId, "saga-ui-menu-title", "saga.ui.menu.title");
    showText(kUiTalkDocumentId, "saga-ui-talk-name", "saga.ui.talk.name");
    showText(kUiTalkDocumentId, "saga-ui-talk-text", "saga.ui.talk.text");
    std::vector<Json> bars;
    for (int bar = 1; bar <= kUiBars; ++bar)
    {
        const auto number = std::to_string(bar);
        const auto documentId = kUiBarDocumentPrefix + number;
        if (!realBars)
        {
            showText(kUiDocumentId, "saga-ui-bar-" + number, "saga.ui.bar-" + number);
            if (auto item = findDocument(documentId); item != documents.end()) documents.erase(item);
            continue;
        }
        placeDocument(documentId, "@saga/ui-bar-" + number + ".rml", "saga.ui.bar-" + number + ".shown");
        showText(documentId, "saga-ui-bar-name", "saga.ui.bar-" + number + ".name");
        for (const char* color : kColors)
        {
            const auto element = std::string("saga-ui-bar-fill-") + color;
            fills.emplace(documentId, element);
            if (std::none_of(progress.begin(), progress.end(), [&](const Json& item)
                { return item.is_object() && item.value("documentId", std::string{}) == documentId &&
                         item.value("elementId", std::string{}) == element; }))
                bars.push_back(Json{{"behaviorId", request.behaviorId}, {"documentId", documentId},
                                    {"elementId", element}, {"entityId", request.entityId},
                                    {"stateKey", "saga.ui.bar-" + number + "." + color}});
        }
    }
    const auto stale = [&](const std::set<std::pair<std::string, std::string>>& keep)
    {
        return [&](const Json& item)
        {
            return ours(item) && !keep.contains({item.value("documentId", std::string{}),
                                                 item.value("elementId", std::string{})});
        };
    };
    bindings.erase(std::remove_if(bindings.begin(), bindings.end(), stale(texts)), bindings.end());
    progress.erase(std::remove_if(progress.begin(), progress.end(), stale(fills)), progress.end());
    for (auto& item : added) bindings.push_back(std::move(item));
    for (auto& item : bars) progress.push_back(std::move(item));
    if (realBars && !bindings.empty() && bindings.front().value("entityId", std::string{}) != request.entityId)
    {
        // Play reads every bar from the object of the first text binding: make it the Screen object.
        const auto first = std::find_if(bindings.begin(), bindings.end(), [&](const Json& item)
        { return ours(item) && item.value("entityId", std::string{}) == request.entityId; });
        if (first != bindings.end()) std::rotate(bindings.begin(), first, first + 1);
    }
    if (progress.empty()) config.erase("progressBindings");

    // A button is a document of its own, so it shows and hides by itself;
    // clicking it presses the control it is for.
    auto& labels = ArrayIn(config, "inputLabelBindings");
    const auto controlOn = [&](const std::string& documentId) -> std::string
    {
        for (const auto& label : labels)
            if (label.is_object() && label.value("documentId", std::string{}) == documentId)
                return label.value("actionId", std::string{});
        return {};
    };
    std::vector<std::string> left;
    for (const auto& control : request.buttons)
    {
        if (control.empty()) continue;
        bool placed = false;
        for (int slot = 1; slot <= kUiButtons && !placed; ++slot)
            placed = controlOn(kUiButtonDocumentPrefix + std::to_string(slot)) == control;
        if (placed) continue;
        int slot = 1;
        while (slot <= kUiButtons && findDocument(kUiButtonDocumentPrefix + std::to_string(slot)) != documents.end())
            ++slot;
        if (slot > kUiButtons)
        {
            left.push_back(control);
            continue;
        }
        const auto documentId = kUiButtonDocumentPrefix + std::to_string(slot);
        placeDocument(documentId, "@saga/ui-button-" + std::to_string(slot) + ".rml", documentId);
        labels.push_back(Json{{"actionId", control}, {"activateOnClick", true}, {"documentId", documentId},
                              {"elementId", "saga-ui-button"}, {"format", "{label}: " + control}});
    }
    // A button placed by an older screen keeps its place and shows by its place's key.
    for (int slot = 1; slot <= kUiButtons; ++slot)
    {
        const auto documentId = kUiButtonDocumentPrefix + std::to_string(slot);
        if (findDocument(documentId) != documents.end())
            placeDocument(documentId, "@saga/ui-button-" + std::to_string(slot) + ".rml", documentId);
        if (buttonSlots) buttonSlots->push_back(controlOn(documentId));
    }
    if (buttonSlots)
        while (!buttonSlots->empty() && buttonSlots->back().empty()) buttonSlots->pop_back();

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
    if (left.empty()) return {};
    std::string names;
    for (std::size_t index = 0; index < left.size(); ++index)
        names += (index == 0 ? "" : index + 1 == left.size() ? " and " : ", ") + left[index];
    return "The screen has room for " + std::to_string(kUiButtons) + " buttons, so " + names +
        " got none. Take a button off the screen file to make room.";
}

} // namespace SagaEditor
