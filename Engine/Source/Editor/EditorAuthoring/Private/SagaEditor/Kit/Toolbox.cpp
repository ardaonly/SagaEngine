// SPDX-License-Identifier: MPL-2.0
/// @file Toolbox.cpp
/// @brief The Toolbox's library: categories, search, shelves and history.

#include "SagaEditor/Kit/Toolbox.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <map>
#include <set>
#include <sstream>
#include <system_error>
#include <utility>

namespace SagaEditor
{
namespace
{
using Json = nlohmann::json;
namespace fs = std::filesystem;

constexpr const char* kHistoryFile = "history.json";

/// Where each ready-made part sits, by its id.
struct PartPlace
{
    const char* id;
    const char* category;
    const char* subcategory;
};

constexpr PartPlace kPartPlaces[] = {
    {"player", "gameplay", "players"},
    {"coin", "gameplay", "pickups"},
    {"door", "gameplay", "doors"},
    {"checkpoint", "gameplay", "goals"},
    {"goal", "gameplay", "goals"},
    {"lava", "gameplay", "hazards"},
    {"chaser", "gameplay", "hazards"},
    {"jump-pad", "gameplay", "movement"},
    {"speed-pad", "gameplay", "movement"},
    {"moving-platform", "gameplay", "movement"},
    {"spinning-cube", "gameplay", "movement"},
    {"floating-cube", "gameplay", "movement"},
    {"cube", "basics", "shapes"},
    {"plane", "basics", "shapes"},
    {"light", "basics", "lights"},
    {"camera", "basics", "cameras"},
};

/// Words a search for a part should find besides its name.
constexpr std::pair<const char*, const char*> kPartWords[] = {
    {"player", "character hero avatar controls walk spawn"},
    {"coin", "money collectible pickup score gold"},
    {"door", "gate entrance open slide"},
    {"checkpoint", "save respawn spawn flag"},
    {"goal", "finish end win flag level"},
    {"lava", "kill brick danger floor hazard trap fire"},
    {"chaser", "enemy monster follow danger npc"},
    {"jump-pad", "bounce trampoline spring launch boost"},
    {"speed-pad", "boost dash conveyor push"},
    {"moving-platform", "elevator lift slide obby"},
    {"spinning-cube", "rotate turn spin"},
    {"floating-cube", "hover bob float"},
    {"cube", "block box part brick wall"},
    {"plane", "floor ground baseplate"},
    {"light", "sun daylight lighting"},
    {"camera", "view look"},
};

/// The catalog's categories, as the Toolbox files them.
const PartPlace kAssetPlaces[] = {
    {"characters", "characters", ""},
    {"backgrounds", "images", "backgrounds"},
    {"interface", "images", "interface"},
    {"pickups", "models", "collectibles"},
};

/// The hand-picked shelves of the first page, by entry key.
struct HomeShelf
{
    const char* id;
    const char* title;
    std::vector<const char*> keys;
    const char* category = nullptr; ///< Or the first entries of this category.
};

const std::vector<HomeShelf>& HomeShelves()
{
    static const std::vector<HomeShelf> shelves{
        {"templates", "Start from a whole game", {}, "templates"},
        {"start", "Start a game",
         {"saga/player", "saga/jumping-player", "saga/baseplate", "saga/object.light", "saga/object.camera",
          "saga/spawn-point", "saga/checkpoint", "saga/goal", "saga/restart-key"}},
        {"obstacles", "Build an obstacle course",
         {"saga/jump-pad", "saga/moving-platform", "saga/falling-platform", "saga/blinking-platform", "saga/lava",
          "saga/spinning-bar", "saga/spike-trap", "saga/laser-gate", "saga/crusher", "saga/conveyor-belt",
          "saga/fall-zone", "asset/kaykit.Primitive_Slope", "asset/kaykit.Primitive_Stairs"}},
        {"collect", "Things to collect",
         {"saga/coin", "saga/big-star", "saga/extra-life", "saga/key", "saga/treasure-chest", "saga/speed-boost",
          "saga/shield", "saga/mystery-gift", "saga/respawning-coin", "saga/extra-time"}},
        {"rules", "Rules and puzzles",
         {"saga/round-timer", "saga/coin-goal", "saga/lives", "saga/switch", "saga/pressure-plate",
          "saga/switch-door", "saga/coop-plate", "saga/coop-door", "saga/locked-door", "saga/coin-gate", "saga/teleporter", "saga/teleport-exit"}},
        {"dress", "Dress up the scene",
         {"asset/saga.tree", "asset/saga.palm", "asset/mix.shrub", "asset/mix.rocks", "asset/saga.lamp",
          "asset/saga.seat", "asset/saga.lighthouse", "asset/saga.cafe", "asset/kaykit.Barrel_A",
          "asset/kaykit.Box_A", "asset/kenney.cactus", "asset/kenney.background_color_hills"}},
        {"characters", "Characters", {}, "characters"},
    };
    return shelves;
}

std::string Lower(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lower;
}

std::vector<std::string> Words(std::string_view text)
{
    std::vector<std::string> words;
    std::istringstream stream{std::string(text)};
    for (std::string word; stream >> word;) words.push_back(Lower(word));
    return words;
}

std::string GroupTitle(const std::vector<SagaAssetGroup>& groups, const std::string& id)
{
    for (const auto& group : groups)
        if (group.id == id) return group.title;
    return {};
}

const PartPlace* PlaceOfPart(const std::string& id)
{
    for (const auto& place : kPartPlaces)
        if (id == place.id) return &place;
    return nullptr;
}

std::string PartWords(const std::string& id)
{
    for (const auto& [key, words] : kPartWords)
        if (id == key) return words;
    return {};
}

/// "saga/object.cube" and "saga/cube" both name the part "cube".
std::string PartId(const std::string& key)
{
    std::string id = key.rfind("saga/", 0) == 0 ? key.substr(5) : key;
    if (id.rfind("object.", 0) == 0) id = id.substr(7);
    return id;
}

std::string SubcategoryTitle(const ToolboxCategory& category, const std::string& id)
{
    for (const auto& group : category.subcategories)
        if (group.id == id) return group.title;
    return {};
}

std::size_t SubcategoryIndex(const ToolboxCategory& category, const std::string& id)
{
    for (std::size_t index = 0; index < category.subcategories.size(); ++index)
        if (category.subcategories[index].id == id) return index;
    return category.subcategories.size();
}

void Sort(std::vector<const ToolboxEntry*>& entries, ToolboxSort sort, const ToolboxHistory* history)
{
    const auto byOrder = [](const ToolboxEntry* a, const ToolboxEntry* b) { return a->order < b->order; };
    if (sort == ToolboxSort::Name)
    {
        std::stable_sort(entries.begin(), entries.end(), [](const ToolboxEntry* a, const ToolboxEntry* b)
            { return Lower(a->title) < Lower(b->title); });
        return;
    }
    std::stable_sort(entries.begin(), entries.end(), byOrder);
    if (sort != ToolboxSort::RecentlyUsed || !history) return;
    std::stable_sort(entries.begin(), entries.end(), [history](const ToolboxEntry* a, const ToolboxEntry* b)
    {
        const auto ra = history->RecentRank(a->key);
        const auto rb = history->RecentRank(b->key);
        if (ra && rb) return *ra < *rb;
        return ra.has_value() && !rb.has_value();
    });
}

bool Fits(const ToolboxEntry& entry, std::optional<bool> twoDimensional)
{
    if (!twoDimensional) return true;
    return *twoDimensional ? entry.fits2D : entry.fits3D;
}
} // namespace

const std::vector<ToolboxCategory>& ToolboxCategories()
{
    static const std::vector<ToolboxCategory> categories{
        {"gameplay", "Gameplay",
         {{"players", "Players"}, {"pickups", "Pickups"}, {"doors", "Doors and switches"},
          {"hazards", "Hazards and enemies"}, {"movement", "Moving parts"}, {"goals", "Checkpoints and goals"},
          {"rules", "Game rules"}}},
        {"basics", "Basics", {{"shapes", "Shapes"}, {"lights", "Lights"}, {"cameras", "Cameras"}}},
        {"models", "Models",
         {{"buildings", "Buildings"}, {"props", "Props"}, {"platforming", "Platforming"}, {"nature", "Nature"},
          {"collectibles", "Collectibles"}, {"vehicles", "Vehicles"}, {"roads", "Roads"}, {"street", "Street"},
          {"equipment", "Equipment"}, {"interactive", "Interactive"}}},
        {"characters", "Characters", {}},
        {"effects", "Effects", {{"sky", "Sky and weather"}, {"particles", "Particles"}, {"lighting", "Lighting"}}},
        {"audio", "Audio", {{"music", "Music"}, {"sounds", "Sounds"}}},
        {"ui", "UI", {{"hud", "Score and timers"}, {"messages", "Messages"}}},
        {"images", "Images", {{"backgrounds", "Backgrounds"}, {"interface", "Interface"}}},
        {"templates", "Templates", {}},
        {"my-kit", "My Kit", {}},
    };
    return categories;
}

const ToolboxCategory* FindToolboxCategory(std::string_view id)
{
    for (const auto& category : ToolboxCategories())
        if (category.id == id) return &category;
    return nullptr;
}

std::vector<ToolboxEntry> BuildToolboxEntries(const std::vector<KitItem>& parts,
                                              const SagaAssetCatalog* catalog,
                                              const std::vector<KitItem>& saved)
{
    std::vector<ToolboxEntry> entries;
    const auto addPart = [&entries](const KitItem& part, bool mine)
    {
        ToolboxEntry entry;
        entry.key = part.key;
        entry.title = part.displayName;
        entry.tagline = part.tagline;
        entry.description = part.description;
        entry.hasBehavior = !part.scripts.empty();
        if (mine)
        {
            entry.kind = ToolboxKind::Saved;
            entry.category = "my-kit";
            entry.subcategory = part.subcategory; // its folder in My Kit
            entry.keywords = Words(part.subcategory);
        }
        else
        {
            const auto id = PartId(part.key);
            const auto* place = PlaceOfPart(id);
            entry.kind = part.scripts.empty() ? ToolboxKind::Object : ToolboxKind::Piece;
            entry.category = place ? place->category : (part.scripts.empty() ? "basics" : "gameplay");
            entry.subcategory = place ? place->subcategory : "";
            if (!part.category.empty())
            {
                entry.category = part.category;
                entry.subcategory = part.subcategory;
            }
            entry.keywords = Words(PartWords(id) + " " + part.keywords);
            entry.fits2D = part.fits2D;
            entry.fits3D = part.fits3D;
            if (part.section == KitSection::Packages) entry.source = "Package";
        }
        entry.order = entries.size();
        entries.push_back(std::move(entry));
    };
    for (const auto& part : parts) addPart(part, false);
    if (catalog)
        for (const auto& item : catalog->items)
        {
            ToolboxEntry entry;
            entry.key = "asset/" + item.id;
            entry.kind = item.models.empty() ? ToolboxKind::Picture : ToolboxKind::Model;
            entry.title = item.title;
            entry.tagline = item.models.empty() ? (item.costumes.size() > 1 ? "2D looks" : "2D picture")
                                                : "3D model";
            entry.category = "models";
            entry.subcategory = item.category;
            for (const auto& place : kAssetPlaces)
                if (item.category == place.id)
                {
                    entry.category = place.category;
                    entry.subcategory = place.subcategory;
                }
            entry.theme = item.collection;
            entry.themeTitle = GroupTitle(catalog->collections, item.collection);
            entry.keywords = item.keywords;
            entry.keywords.push_back(Lower(GroupTitle(catalog->categories, item.category)));
            for (const auto& source : catalog->sources)
                if (source.id == item.source) entry.source = source.title;
            entry.fits3D = !item.models.empty();
            entry.fits2D = !item.costumes.empty();
            entry.order = entries.size();
            entries.push_back(std::move(entry));
        }
    for (const auto& part : saved) addPart(part, true);
    return entries;
}

// ─── History ─────────────────────────────────────────────────────────────────

ToolboxHistory::ToolboxHistory(fs::path folder) : folder_(std::move(folder)) {}

void ToolboxHistory::Load()
{
    recent_.clear();
    favoriteOrder_.clear();
    favorites_.clear();
    std::ifstream file(folder_ / kHistoryFile, std::ios::binary);
    if (!file) return;
    Json json;
    try { json = Json::parse(file); }
    catch (const Json::exception&) { return; }
    if (!json.is_object()) return;
    const auto read = [&json](const char* name, std::vector<std::string>& into)
    {
        if (!json.contains(name) || !json[name].is_array()) return;
        for (const auto& key : json[name])
            if (key.is_string() && !key.get<std::string>().empty() &&
                std::find(into.begin(), into.end(), key.get<std::string>()) == into.end())
                into.push_back(key.get<std::string>());
    };
    read("recent", recent_);
    read("favorites", favoriteOrder_);
    if (recent_.size() > kRecentLimit) recent_.resize(kRecentLimit);
    favorites_.insert(favoriteOrder_.begin(), favoriteOrder_.end());
}

bool ToolboxHistory::Save() const
{
    if (folder_.empty()) return false;
    std::error_code error;
    fs::create_directories(folder_, error);
    const Json json = {{"schemaVersion", 1}, {"recent", recent_}, {"favorites", favoriteOrder_}};
    std::ofstream file(folder_ / kHistoryFile, std::ios::binary | std::ios::trunc);
    file << json.dump(2) << "\n";
    return static_cast<bool>(file);
}

void ToolboxHistory::Use(const std::string& key)
{
    if (key.empty()) return;
    recent_.erase(std::remove(recent_.begin(), recent_.end(), key), recent_.end());
    recent_.insert(recent_.begin(), key);
    if (recent_.size() > kRecentLimit) recent_.resize(kRecentLimit);
    (void)Save();
}

bool ToolboxHistory::ToggleFavorite(const std::string& key)
{
    if (key.empty()) return false;
    const bool now = !favorites_.contains(key);
    if (now)
    {
        favorites_.insert(key);
        favoriteOrder_.push_back(key);
    }
    else
    {
        favorites_.erase(key);
        favoriteOrder_.erase(std::remove(favoriteOrder_.begin(), favoriteOrder_.end(), key), favoriteOrder_.end());
    }
    (void)Save();
    return now;
}

void ToolboxHistory::Forget(const std::string& key)
{
    const auto before = recent_.size() + favoriteOrder_.size();
    recent_.erase(std::remove(recent_.begin(), recent_.end(), key), recent_.end());
    favoriteOrder_.erase(std::remove(favoriteOrder_.begin(), favoriteOrder_.end(), key), favoriteOrder_.end());
    favorites_.erase(key);
    if (recent_.size() + favoriteOrder_.size() != before) (void)Save();
}

std::optional<std::size_t> ToolboxHistory::RecentRank(const std::string& key) const
{
    const auto found = std::find(recent_.begin(), recent_.end(), key);
    if (found == recent_.end()) return std::nullopt;
    return static_cast<std::size_t>(found - recent_.begin());
}

fs::path DefaultToolboxFolder()
{
    return DefaultBackpackFolder().parent_path() / "Toolbox";
}

// ─── Search ──────────────────────────────────────────────────────────────────

bool ToolboxMatches(const ToolboxEntry& entry, std::string_view text)
{
    const auto words = Words(text);
    if (words.empty()) return true;
    std::string haystack = Lower(entry.title + " " + entry.tagline + " " + entry.description + " " +
                                 entry.category + " " + entry.subcategory + " " + entry.themeTitle + " " +
                                 entry.source);
    if (const auto* category = FindToolboxCategory(entry.category))
        haystack += " " + Lower(category->title + " " + SubcategoryTitle(*category, entry.subcategory));
    for (const auto& keyword : entry.keywords) haystack += " " + Lower(keyword);
    for (const auto& word : words)
    {
        if (haystack.find(word) != std::string::npos) continue;
        // "coins" finds the coin, "doors" the door.
        if (word.size() > 3 && word.back() == 's' &&
            haystack.find(word.substr(0, word.size() - 1)) != std::string::npos)
            continue;
        return false;
    }
    return true;
}

std::vector<ToolboxShelf> SearchToolbox(const std::vector<ToolboxEntry>& entries, const ToolboxQuery& query,
                                        const ToolboxHistory* history)
{
    std::vector<const ToolboxEntry*> found;
    for (const auto& entry : entries)
    {
        // My Kit has its own tab; the library holds what Saga brings.
        if (entry.kind == ToolboxKind::Saved && query.category != "my-kit") continue;
        if (!query.category.empty() && entry.category != query.category) continue;
        if (!query.subcategory.empty() && entry.subcategory != query.subcategory) continue;
        if (!query.theme.empty() && entry.theme != query.theme) continue;
        if (query.behaviorOnly && !entry.hasBehavior) continue;
        if (!Fits(entry, query.fitsTwoDimensional)) continue;
        if (query.favoritesOnly && (!history || !history->IsFavorite(entry.key))) continue;
        if (!ToolboxMatches(entry, query.text)) continue;
        found.push_back(&entry);
    }
    Sort(found, query.sort, history);

    std::vector<ToolboxShelf> shelves;
    if (query.category.empty())
    {
        for (const auto& category : ToolboxCategories())
        {
            ToolboxShelf shelf{category.id, category.title, {}};
            for (const auto* entry : found)
                if (entry->category == category.id) shelf.entries.push_back(entry);
            if (!shelf.entries.empty()) shelves.push_back(std::move(shelf));
        }
        return shelves;
    }
    const auto* category = FindToolboxCategory(query.category);
    if (!category) return shelves;
    if (!query.subcategory.empty() || category->subcategories.empty())
    {
        const auto title = query.subcategory.empty() ? category->title
                                                     : SubcategoryTitle(*category, query.subcategory);
        ToolboxShelf shelf{query.subcategory.empty() ? category->id : query.subcategory, title, found};
        if (!shelf.entries.empty()) shelves.push_back(std::move(shelf));
        return shelves;
    }
    // One shelf for each subcategory, in their order; entries with none last.
    std::map<std::size_t, ToolboxShelf> bySubcategory;
    for (const auto* entry : found)
    {
        const auto index = SubcategoryIndex(*category, entry->subcategory);
        auto& shelf = bySubcategory[index];
        if (shelf.id.empty())
        {
            shelf.id = index < category->subcategories.size() ? category->subcategories[index].id : category->id;
            shelf.title = index < category->subcategories.size() ? category->subcategories[index].title
                                                                 : "More " + Lower(category->title);
        }
        shelf.entries.push_back(entry);
    }
    for (auto& [index, shelf] : bySubcategory) shelves.push_back(std::move(shelf));
    return shelves;
}

std::vector<ToolboxShelf> ToolboxHome(const std::vector<ToolboxEntry>& entries, const ToolboxHistory* history,
                                      std::optional<bool> twoDimensional)
{
    std::vector<ToolboxShelf> shelves;
    const auto fromKeys = [&](const char* id, const char* title, const std::vector<std::string>& keys,
                              std::size_t limit)
    {
        ToolboxShelf shelf{id, title, {}};
        for (const auto& key : keys)
        {
            const auto* entry = FindToolboxEntry(entries, key);
            if (entry && Fits(*entry, twoDimensional)) shelf.entries.push_back(entry);
            if (shelf.entries.size() == limit) break;
        }
        if (!shelf.entries.empty()) shelves.push_back(std::move(shelf));
    };
    if (history)
    {
        fromKeys("favorites", "Favorites", history->Favorites(), ToolboxHistory::kRecentLimit);
        fromKeys("recent", "Recently used", history->Recent(), 12);
    }
    for (const auto& home : HomeShelves())
    {
        std::vector<std::string> keys(home.keys.begin(), home.keys.end());
        if (home.category)
            for (const auto& entry : entries)
                if (entry.category == home.category) keys.push_back(entry.key);
        fromKeys(home.id, home.title, keys, 12);
    }
    return shelves;
}

namespace
{
struct Partner
{
    const char* part;
    const char* partner;
    const char* reason;
};

/// Parts that work together, and what the second does for the first.
/// "saga/solid-block" in the used keys stands for any solid ground.
constexpr Partner kPartners[] = {
    {"saga/coin", "saga/coin-goal", "Wins once enough coins are in"},
    {"saga/coin", "saga/round-timer", "Collect them against the clock"},
    {"saga/coin", "saga/big-star", "Worth five coins"},
    {"saga/respawning-coin", "saga/coin-gate", "Opens once enough are in"},
    {"saga/key", "saga/locked-door", "The Key opens it"},
    {"saga/key", "saga/treasure-chest", "The Key opens it"},
    {"saga/locked-door", "saga/key", "Opens the Locked Door"},
    {"saga/treasure-chest", "saga/key", "Opens the Treasure Chest"},
    {"saga/switch", "saga/switch-door", "Opens while the Switch is on"},
    {"saga/coop-plate", "saga/coop-door", "Link two plates in the door settings"},
    {"saga/coop-door", "saga/coop-plate", "Add two plates for the Co-op Door"},
    {"saga/pressure-plate", "saga/switch-door", "Opens while the plate is pressed"},
    {"saga/switch-door", "saga/switch", "Opens the Switch Door"},
    {"saga/switch-door", "saga/pressure-plate", "Opens the Switch Door"},
    {"saga/teleporter", "saga/teleport-exit", "Where the Teleporter sends you"},
    {"saga/teleport-exit", "saga/teleporter", "Sends the player to the exit"},
    {"saga/coin-gate", "saga/coin", "Collect these to open the gate"},
    {"saga/lava", "saga/checkpoint", "Where the player comes back"},
    {"saga/lava", "saga/shield", "Safe from lava for a while"},
    {"saga/chaser", "saga/shield", "Safe from the chaser for a while"},
    {"saga/chaser", "saga/lives", "Three tries before game over"},
    {"saga/spike-trap", "saga/checkpoint", "Where the player comes back"},
    {"saga/spinning-bar", "saga/jumping-player", "Jump over the bar"},
    {"saga/falling-platform", "saga/fall-zone", "Catches the player who falls"},
    {"saga/blinking-platform", "saga/fall-zone", "Catches the player who falls"},
    {"saga/lives", "saga/extra-life", "One more life to pick up"},
    {"saga/round-timer", "saga/extra-time", "More seconds to pick up"},
    {"saga/round-timer", "saga/coin-goal", "Something to win before time is up"},
    {"saga/jumping-player", "saga/baseplate", "Solid ground to stand on"},
    {"saga/jumping-player", "saga/checkpoint", "Where the player comes back"},
    {"saga/first-person-player", "saga/baseplate", "Solid ground to stand on"},
    {"saga/side-scroller-player", "saga/solid-block", "Something to run and jump on"},
    {"saga/checkpoint", "saga/goal", "The finish"},
    {"saga/finish-line", "saga/speed-pad", "Faster runs to the line"},
    {"saga/speed-boost", "saga/round-timer", "A race against the clock"},
};

bool UsesAny(const std::set<std::string>& used, std::initializer_list<const char*> keys)
{
    return std::any_of(keys.begin(), keys.end(), [&used](const char* key) { return used.contains(key); });
}
} // namespace

std::vector<ToolboxSuggestion> ToolboxSuggestions(const std::vector<ToolboxEntry>& entries,
                                                  const std::vector<std::string>& usedKeys,
                                                  const std::string& lastAdded,
                                                  std::optional<bool> twoDimensional, std::size_t limit)
{
    const std::set<std::string> used(usedKeys.begin(), usedKeys.end());
    std::vector<ToolboxSuggestion> suggestions;
    const auto suggest = [&](const char* key, const std::string& reason)
    {
        if (suggestions.size() >= limit || used.contains(key)) return;
        const auto* entry = FindToolboxEntry(entries, key);
        if (!entry || !Fits(*entry, twoDimensional)) return;
        if (std::any_of(suggestions.begin(), suggestions.end(),
                        [entry](const ToolboxSuggestion& kept) { return kept.entry == entry; })) return;
        suggestions.push_back({entry, reason});
    };
    for (const auto& partner : kPartners)
        if (lastAdded == partner.part) suggest(partner.partner, partner.reason);

    // What the scene's parts need around them.
    const bool gameplay = std::any_of(used.begin(), used.end(), [&entries](const std::string& key)
    {
        const auto* entry = FindToolboxEntry(entries, key);
        return entry && entry->category == "gameplay";
    });
    if (!gameplay) return suggestions;
    const bool player = UsesAny(used, {"saga/player", "saga/jumping-player", "saga/first-person-player",
                                       "saga/side-scroller-player"});
    if (!player) suggest("saga/player", "The parts here react to the player");
    if (UsesAny(used, {"saga/lava", "saga/chaser", "saga/spike-trap", "saga/spinning-bar", "saga/laser-gate",
                       "saga/crusher", "saga/patrolling-enemy", "saga/fall-zone"}) &&
        !UsesAny(used, {"saga/checkpoint", "saga/spawn-point"}))
        suggest("saga/checkpoint", "Dangers here send the player back to it");
    if (UsesAny(used, {"saga/jumping-player", "saga/first-person-player", "saga/side-scroller-player"}) &&
        !UsesAny(used, {"saga/baseplate", "saga/solid-block"}))
        suggest("saga/baseplate", "Jumping players need solid ground");
    if (UsesAny(used, {"saga/coin", "saga/respawning-coin", "saga/big-star"}) &&
        !UsesAny(used, {"saga/coin-goal", "saga/goal", "saga/finish-line"}))
        suggest("saga/coin-goal", "Wins once enough coins are in");
    if (!UsesAny(used, {"saga/goal", "saga/finish-line", "saga/coin-goal"}))
        suggest("saga/goal", "Gives the game a finish");
    // A partner whose job the scene already has done is left out.
    const bool won = UsesAny(used, {"saga/goal", "saga/finish-line", "saga/coin-goal"});
    const bool ground = UsesAny(used, {"saga/baseplate", "saga/solid-block"});
    const bool comeBack = UsesAny(used, {"saga/checkpoint", "saga/spawn-point"});
    for (const auto& key : usedKeys)
        for (const auto& partner : kPartners)
        {
            const std::string_view name = partner.partner;
            if (key != partner.part || (won && name == "saga/coin-goal") ||
                (ground && (name == "saga/baseplate" || name == "saga/solid-block")) ||
                (comeBack && name == "saga/checkpoint"))
                continue;
            suggest(partner.partner, partner.reason);
        }
    return suggestions;
}

std::vector<ToolboxGroup> ToolboxThemes(const std::vector<ToolboxEntry>& entries)
{
    std::vector<ToolboxGroup> themes;
    for (const auto& entry : entries)
    {
        if (entry.theme.empty()) continue;
        if (std::none_of(themes.begin(), themes.end(), [&](const ToolboxGroup& group) { return group.id == entry.theme; }))
            themes.push_back({entry.theme, entry.themeTitle.empty() ? entry.theme : entry.themeTitle});
    }
    return themes;
}

const ToolboxEntry* FindToolboxEntry(const std::vector<ToolboxEntry>& entries, std::string_view key)
{
    for (const auto& entry : entries)
        if (entry.key == key) return &entry;
    return nullptr;
}

} // namespace SagaEditor
