// SPDX-License-Identifier: MPL-2.0
/// @file Toolbox.h
/// @brief The Toolbox's library: every part and asset the editor offers in
///        one list, sorted into categories, found by search and filters,
///        and the creator's favorites and recently used ones.
///
/// Qt-free, so the Kit panel only draws what this decides.

#pragma once

#include "SagaEditor/Kit/KitItems.h"
#include "SagaEditor/Kit/SagaAssets.h"

#include <cstddef>
#include <filesystem>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// What a library entry is, which decides what choosing it does.
enum class ToolboxKind
{
    Piece,   ///< A ready-made part with its behavior.
    Object,  ///< A plain object: a shape, a light or a camera.
    Model,   ///< A Saga Assets item with a 3D model.
    Picture, ///< A Saga Assets item with 2D looks only.
    Saved,   ///< A part from My Kit.
};

/// A subcategory, or a theme: an id and the name people read.
struct ToolboxGroup
{
    std::string id;
    std::string title;
};

/// A top level category, in the order the Toolbox lists them.
struct ToolboxCategory
{
    std::string id;    ///< "gameplay".
    std::string title; ///< "Gameplay".
    std::vector<ToolboxGroup> subcategories;
};

/// The Toolbox's categories, the ones still empty included. The Kit lists
/// only those with entries.
[[nodiscard]] const std::vector<ToolboxCategory>& ToolboxCategories();
[[nodiscard]] const ToolboxCategory* FindToolboxCategory(std::string_view id);

struct ToolboxEntry
{
    std::string key;     ///< "saga/coin", "asset/saga.pearl", "mine/Red Door".
    ToolboxKind kind = ToolboxKind::Piece;
    std::string title;
    std::string tagline;      ///< Two or three words for its card.
    std::string description;  ///< One sentence.
    std::string category;     ///< A ToolboxCategory id.
    std::string subcategory;  ///< One of its subcategory ids, or empty.
    std::string theme;        ///< A collection id ("lighthouse-bay"), or empty.
    std::string themeTitle;
    std::vector<std::string> keywords;
    std::string source;       ///< Who made it ("KayKit"), or empty for Saga's own parts.
    bool hasBehavior = false; ///< Runs C# in Play.
    bool fits3D = true;
    bool fits2D = true;
    std::size_t order = 0;    ///< Its place in the library, for Recommended.
};

/// Every entry: the Saga parts first (pieces, then plain objects), then
/// the Saga Assets items in catalog order, then `saved` (My Kit).
[[nodiscard]] std::vector<ToolboxEntry> BuildToolboxEntries(const std::vector<KitItem>& parts,
                                                            const SagaAssetCatalog* catalog,
                                                            const std::vector<KitItem>& saved = {});

/// The creator's favorites and recently used entries, kept for every
/// project in one folder.
class ToolboxHistory
{
public:
    /// How many entries Recent keeps.
    static constexpr std::size_t kRecentLimit = 24;

    ToolboxHistory() = default;
    explicit ToolboxHistory(std::filesystem::path folder);

    /// Reads history.json from the folder; a missing or broken file is an
    /// empty history.
    void Load();
    /// Writes history.json. False when the folder can not be written.
    bool Save() const;

    /// Puts `key` first in Recent and saves.
    void Use(const std::string& key);
    /// Adds or removes a favorite and saves. Returns whether it is one now.
    bool ToggleFavorite(const std::string& key);
    void Forget(const std::string& key);

    [[nodiscard]] bool IsFavorite(const std::string& key) const { return favorites_.contains(key); }
    /// Newest first.
    [[nodiscard]] const std::vector<std::string>& Recent() const noexcept { return recent_; }
    /// In the order they were starred.
    [[nodiscard]] const std::vector<std::string>& Favorites() const noexcept { return favoriteOrder_; }
    /// 0 for the newest; nullopt when it was not used lately.
    [[nodiscard]] std::optional<std::size_t> RecentRank(const std::string& key) const;
    [[nodiscard]] const std::filesystem::path& Folder() const noexcept { return folder_; }

private:
    std::filesystem::path folder_;
    std::vector<std::string> recent_;
    std::vector<std::string> favoriteOrder_;
    std::set<std::string> favorites_;
};

/// %LOCALAPPDATA%\Saga\Toolbox on Windows, ~/.local/share/Saga/Toolbox
/// elsewhere: next to My Kit's folder.
[[nodiscard]] std::filesystem::path DefaultToolboxFolder();

enum class ToolboxSort
{
    Recommended, ///< Library order: Saga's parts, then the asset catalog.
    Name,        ///< A to Z.
    RecentlyUsed ///< Used lately first, then library order.
};

/// What the Toolbox is showing: a category (empty: everything), search
/// words and filters.
struct ToolboxQuery
{
    std::string text;
    std::string category;
    std::string subcategory;
    std::string theme;
    bool behaviorOnly = false;
    /// 2D or 3D: keep the entries that work in a scene of that kind.
    std::optional<bool> fitsTwoDimensional;
    bool favoritesOnly = false;
    ToolboxSort sort = ToolboxSort::Recommended;
};

/// One row of results under a heading.
struct ToolboxShelf
{
    std::string id;    ///< A category id, or a shelf's own id ("favorites").
    std::string title;
    std::vector<const ToolboxEntry*> entries;
};

/// True when every word of `text` is in the entry's title, tagline,
/// description, keywords, category, subcategory, theme or source, in any
/// letter case.
[[nodiscard]] bool ToolboxMatches(const ToolboxEntry& entry, std::string_view text);

/// The matching entries. With no category the results come in one shelf
/// for each category, in the category order; inside a category, one shelf
/// for each subcategory. Empty shelves are left out.
[[nodiscard]] std::vector<ToolboxShelf> SearchToolbox(const std::vector<ToolboxEntry>& entries,
                                                      const ToolboxQuery& query,
                                                      const ToolboxHistory* history = nullptr);

/// The Toolbox's first page: Favorites, Recently used, then hand-picked
/// shelves for making a game quickly, each with the entries that fit a
/// scene of that kind (2D when `twoDimensional`). Empty shelves are left out.
[[nodiscard]] std::vector<ToolboxShelf> ToolboxHome(const std::vector<ToolboxEntry>& entries,
                                                    const ToolboxHistory* history,
                                                    std::optional<bool> twoDimensional = std::nullopt);

/// A part the Library suggests, and why.
struct ToolboxSuggestion
{
    const ToolboxEntry* entry = nullptr;
    std::string reason; ///< "Opens the Locked Door", in a few words.
};

/// What to add next: first the parts that work with `lastAdded` (a Key
/// for a Locked Door, a Teleport Exit for a Teleporter), then what the
/// scene lacks for the parts it has (a player for coins to react to, a
/// checkpoint where there are dangers, solid ground for a jumping player,
/// a goal). `used` holds the Kit keys the scene uses. Nothing already used
/// is suggested, and at most `limit` come back.
[[nodiscard]] std::vector<ToolboxSuggestion> ToolboxSuggestions(const std::vector<ToolboxEntry>& entries,
                                                                const std::vector<std::string>& used,
                                                                const std::string& lastAdded,
                                                                std::optional<bool> twoDimensional = std::nullopt,
                                                                std::size_t limit = 6);

/// The themes the entries have, in catalog order.
[[nodiscard]] std::vector<ToolboxGroup> ToolboxThemes(const std::vector<ToolboxEntry>& entries);

[[nodiscard]] const ToolboxEntry* FindToolboxEntry(const std::vector<ToolboxEntry>& entries,
                                                   std::string_view key);

} // namespace SagaEditor
