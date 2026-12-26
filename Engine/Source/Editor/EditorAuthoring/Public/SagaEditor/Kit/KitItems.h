// SPDX-License-Identifier: MPL-2.0
/// @file KitItems.h
/// @brief The parts the Kit offers: ready-made Saga pieces, parts that
///        project packages bring, and the creator's own saved parts.

#pragma once

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace SagaEditor
{

class EditorDocumentWorkspace;
class UndoRedoStack;
class CSharpSourceDocument;

/// Where a part comes from, as the Kit's sections show it.
enum class KitSection
{
    Saga,     ///< Ready-made parts that come with Saga.
    Packages, ///< Parts that the project's packages bring.
    Mine,     ///< Parts the creator saved, shared by all their projects.
};

/// A C# file a part needs. It is copied into the project's script folder,
/// where the creator can read and change it; a file already there is kept.
struct KitScript
{
    std::string fileName; ///< "CollectibleCoin.cs".
    std::string source;
};

/// One object of a part. "{entity}" in an attachmentId stands for the id
/// the object gets in the scene.
struct KitObject
{
    std::string name;
    std::string componentsJson;            ///< JSON array, Transform first.
    std::optional<std::size_t> parent;     ///< Place of the parent in the part.
};

struct KitItem
{
    std::string key;          ///< "saga/coin", "mine/Red Door".
    KitSection section = KitSection::Saga;
    std::string displayName;
    std::string description;  ///< What it does, in one sentence.
    std::string tagline;      ///< What it does in two or three words, for its card.
    std::string iconRole;     ///< "player", "light"...; empty: by components.
    std::vector<KitObject> objects;
    std::vector<KitScript> scripts;
    bool steeredWithMove = false; ///< Reads the project's "Move" action.
    /// Other controls it reads: "Jump", "Look", "Use" or "Restart". Adding
    /// it puts the ones the project lacks into its controls file.
    std::vector<std::string> controls;
    std::filesystem::path folder; ///< The .sagaitem folder of a saved part.
    /// The Saga Assets model it wears in a 3D scene ("saga.coin"); empty:
    /// its own shape. A 2D scene keeps the shape.
    std::string look;
    /// The color its card picture gives its shape, when its behavior
    /// colors it in Play (Lava is orange). White keeps the shape's color.
    std::array<float, 3> cardTint{1, 1, 1};
    /// The card picture a saved part keeps (thumbnail.png), if it has one.
    std::filesystem::path picture;
    /// Where the Library shelves it: a ToolboxCategory id and one of its
    /// subcategories. Empty: the Library decides by what the part is.
    std::string category;
    std::string subcategory;
    std::string keywords; ///< Words a search finds it by, besides its name.
    bool fits2D = true;   ///< Works in a 2D scene.
    bool fits3D = true;   ///< Works in a 3D scene.
};

/// The Saga section: game pieces with their behavior first, then plain objects.
[[nodiscard]] std::vector<KitItem> SagaKitItems();

/// %LOCALAPPDATA%\Saga\Backpack on Windows, ~/.local/share/Saga/Backpack
/// elsewhere. The same folder for every project.
[[nodiscard]] std::filesystem::path DefaultBackpackFolder();

/// The file a saved part keeps its card picture in, inside its folder.
inline constexpr const char* kKitItemPictureFile = "thumbnail.png";

/// The parts saved in `folder`, one .sagaitem folder each, by name. A
/// folder that cannot be read is listed in `problems`, if given.
[[nodiscard]] std::vector<KitItem> LoadBackpack(const std::filesystem::path& folder,
                                                std::vector<std::string>* problems = nullptr);

/// What adding a part did.
struct KitPlacement
{
    std::optional<std::string> entityId; ///< The part's first object.
    std::string note;    ///< What it does in Play, or what was changed for it.
    std::string failure; ///< Why nothing was added.
};

/// Where a part goes when it is placed by pointing at the scene.
struct KitPlacementAt
{
    std::array<float, 3> position{}; ///< The point it stands on.
    float turnDegrees = 0.0f;        ///< Its turn: around the up axis in 3D, on the screen in 2D.
    bool twoDimensional = false;
};

/// A part's object components moved to `at`: its Transform's position is
/// shifted by the point, so a part that stands on its base keeps standing,
/// and its rotation is turned. An object with no Transform gets one.
[[nodiscard]] std::string MoveKitObject(const std::string& componentsJson, const KitPlacementAt& at);

/// How wide the part stands, in meters, for the mark shown while placing
/// it: its widest top object on the ground in 3D, on the screen in 2D.
/// Between 0.5 and 8; 1 when its size can not be read.
[[nodiscard]] float KitItemFootprint(const KitItem& item, bool twoDimensional);

/// Adds the part to the open scene as one undoable step, under `parent`
/// when given: its C# files first, then its objects. With `at`, its top
/// objects stand there.
[[nodiscard]] KitPlacement PlaceKitItem(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                        const KitItem& item, std::optional<std::string> parent,
                                        std::optional<KitPlacementAt> at = std::nullopt);

/// Gives an object of the open scene what the part brings: its behaviors
/// (its C# files first) when it has any, otherwise the look of its shape.
/// The object keeps its place, size and everything else; each behavior or
/// look is one undoable step. `entityId` is set on success.
[[nodiscard]] KitPlacement GiveKitItemTo(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                         const KitItem& item, const std::string& entityId);

/// The part with no behaviors: its objects without their BehaviorAttachment
/// components, and no C# files.
[[nodiscard]] KitItem KitItemWithoutBehavior(const KitItem& item);

/// Saves the object and its children, with the C# files they run, as a
/// part named `name` in `folder`. An existing part with that name is
/// replaced. Empty on success, otherwise why it could not.
[[nodiscard]] std::string SaveToBackpack(const EditorDocumentWorkspace& workspace,
                                         const std::string& entityId, const std::string& name,
                                         const std::filesystem::path& folder);

/// The project C# file that declares the behavior, or nullptr.
[[nodiscard]] const CSharpSourceDocument* FindBehaviorSource(
    const EditorDocumentWorkspace& workspace, const std::string& behaviorModuleId);

} // namespace SagaEditor
