// SPDX-License-Identifier: MPL-2.0
/// @file KitItems.h
/// @brief The parts the Kit offers: ready-made Saga pieces, parts that
///        project packages bring, and the creator's own saved parts.

#pragma once

#include "SagaEditor/Kit/DrawingAppearance.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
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
    std::string kind;  ///< Its kind, such as "Character"; empty: what its components make it.
    std::string place; ///< For a top object: "PlayerTemplate" to be every player's own; empty: the World.
};

/// A model a saved part wears, carried with it so another project gets it:
/// the project's static-model source file, textures included.
struct KitModel
{
    std::string id;        ///< "saga.coin": the asset id its MeshRenderer names as "<id>.mesh".
    std::string assetJson; ///< The model.asset.json text.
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
    /// Models it carries, which a project that lacks them gets when the
    /// part is added (saved parts only).
    std::vector<KitModel> models;
    /// The project controls its C# reads, as input actions (JSON), which a
    /// project that lacks them gets (saved parts only).
    std::vector<std::string> controlActions;
    int version = 1; ///< How many times a saved part was updated, from 1.
};

/// The Saga section: game pieces with their behavior first, then plain objects.
[[nodiscard]] std::vector<KitItem> SagaKitItems();

/// %LOCALAPPDATA%\Saga\Backpack on Windows, ~/.local/share/Saga/Backpack
/// elsewhere. The same folder for every project.
[[nodiscard]] std::filesystem::path DefaultBackpackFolder();

/// The file a saved part keeps its card picture in, inside its folder.
inline constexpr const char* kKitItemPictureFile = "thumbnail.png";

/// The parts saved in `folder`, one .sagaitem folder each, by name, and
/// those in its folders, which keep their folder's name as subcategory.
/// A folder that cannot be read is listed in `problems`, if given.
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

/// A saved Canvas drawing or assembly with self-contained visual sources.
[[nodiscard]] bool CanCopyKitCanvas(const KitItem& item);

/// Place with fresh project-local model ids. Shared layers in this copy
/// still share a source. Undo removes the tree and keeps the new drawings.
[[nodiscard]] KitPlacement PlaceKitCanvasCopy(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                              const KitItem& item, std::optional<KitPlacementAt> at = std::nullopt);

/// One solid profile or face model under the selection, captured before
/// showing a color picker. Other uses are counted in the active scene.
struct CanvasColorEdit
{
    DrawingTarget target;
    std::string selection, source;
    std::array<double, 3> rgb{};
    std::size_t otherUses = 0;
    std::uint64_t sceneRevision = 0;
};

[[nodiscard]] std::optional<CanvasColorEdit> OpenCanvasColor(
    const EditorDocumentWorkspace& workspace, const std::string& selection);

/// Create a local color variant and assign it to just the captured renderer.
/// The original model and its other uses remain unchanged.
[[nodiscard]] std::string ApplyCanvasColor(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
    const CanvasColorEdit& edit, const std::array<double, 3>& rgb,
    std::function<void(const std::string&)> onReplay = {});

/// Attach a fresh drawing or group at the local origin of a World object.
/// No behavior, collider or renderer on the parent is changed.
[[nodiscard]] KitPlacement AttachKitCanvasCopy(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                               const KitItem& item, const std::string& parentId);

/// Replace one existing renderer with an independent My Kit drawing.
/// The result identifies the visible object, which may be a child of the selection.
[[nodiscard]] KitPlacement ApplyKitCanvasLook(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                              const KitItem& item, const DrawingTarget& target);

/// Places an existing project drawing on a new object. Undo affects only that object.
[[nodiscard]] KitPlacement PlaceKitDrawing(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                           const std::string& id, std::optional<KitPlacementAt> at = std::nullopt);

/// Gives an object of the open scene what the part brings: its behaviors
/// (its C# files first) when it has any, otherwise the look of its shape.
/// The object keeps its place, size and everything else; each behavior or
/// look is one undoable step. `entityId` is set on success.
[[nodiscard]] KitPlacement GiveKitItemTo(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                         const KitItem& item, const std::string& entityId);

/// The part with no behaviors: its objects without their BehaviorAttachment
/// components, and no C# files.
[[nodiscard]] KitItem KitItemWithoutBehavior(const KitItem& item);

/// The Kit's Screen object: what the player sees while playing.
inline constexpr const char* kGameScreenKey = "saga/game-screen";
/// The Kit's door to another scene of the game.
inline constexpr const char* kSceneDoorKey = "saga/scene-door";
/// The Kit's title screen, which leads into the game.
inline constexpr const char* kTitleScreenKey = "saga/title-screen";

/// Makes sure the open scene has the Kit's Screen object, which shows what
/// the game says with Say on the game screen, and shows there the numbers
/// the part keeps, such as its coins, lives or time, and the UI package's
/// screen when the part's C# uses its blocks. A part with nothing to
/// show changes nothing. Empty when nothing was added; otherwise a short note
/// on what now shows; `failure` says why not when the screen could not be set up.
[[nodiscard]] std::string ShowOnGameScreen(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                           const KitItem& item, std::string* failure = nullptr);

/// What in a behavior's C# the game screen shows, as ShowOnGameScreen reads
/// it from a part's scripts: a say, the UI package's blocks and the controls
/// they show a button for. Empty when there is nothing to show.
[[nodiscard]] std::string GameScreenCalls(const std::string& source);

/// Gets the project ready for `item` without adding it: the models it
/// carries and its C# files. Empty on success, otherwise why not.
[[nodiscard]] std::string PrepareKitItem(EditorDocumentWorkspace& workspace, const KitItem& item);

/// Saves the object and its children, with the C# files they run, as a
/// part named `name` in `folder`. An existing part with that name is
/// replaced. Empty on success, otherwise why it could not.
[[nodiscard]] std::string SaveToBackpack(const EditorDocumentWorkspace& workspace,
                                         const std::string& entityId, const std::string& name,
                                         const std::filesystem::path& folder);

/// What a part is saved as in My Kit.
struct KitSaveOptions
{
    std::string name;
    std::string folder;      ///< A folder inside My Kit, or empty for the top.
    std::string description; ///< What it does, in a sentence.
};

/// Saves the object and its children as a part, as above, in `options`'
/// folder of `backpack`, with what another project needs to use it: the C#
/// its behaviors run, the models it wears and the controls its C# reads.
/// With `keepVersion` an existing part of that name keeps its earlier
/// version, which RestoreSavedVersion brings back; otherwise it is replaced.
/// Empty on success, otherwise why it could not. `saved` gets the part's
/// folder.
[[nodiscard]] std::string SaveToBackpack(const EditorDocumentWorkspace& workspace, const std::string& entityId,
                                         const KitSaveOptions& options, const std::filesystem::path& backpack,
                                         bool keepVersion = false, std::filesystem::path* saved = nullptr);

/// Keep sibling objects together as one movable part. Scene links may not
/// point outside the selection and its children.
[[nodiscard]] std::string SaveSelectionToBackpack(const EditorDocumentWorkspace& workspace,
    const std::vector<std::string>& entityIds, const KitSaveOptions& options,
    const std::filesystem::path& backpack, bool keepVersion = false, std::filesystem::path* saved = nullptr);

/// My Kit's folders, by name.
[[nodiscard]] std::vector<std::string> BackpackFolders(const std::filesystem::path& backpack);

/// Renames a saved part, gives it a new description or moves it to another
/// folder of `backpack`. Empty on success, otherwise why it could not.
[[nodiscard]] std::string ChangeSavedPart(const KitItem& part, const KitSaveOptions& to,
                                          const std::filesystem::path& backpack,
                                          std::filesystem::path* moved = nullptr);

/// Moves a saved part out of My Kit into its bin, where RestoreSavedPart
/// can bring it back; the bin keeps the last few. The bin folder, or empty
/// with `problem` when it could not.
[[nodiscard]] std::filesystem::path DeleteSavedPart(const KitItem& part, const std::filesystem::path& backpack,
                                                    std::string* problem = nullptr);
[[nodiscard]] std::string RestoreSavedPart(const std::filesystem::path& binned,
                                           const std::filesystem::path& backpack);

/// The earlier versions a saved part keeps, newest first (version numbers).
[[nodiscard]] std::vector<int> SavedVersions(const KitItem& part);
/// Makes an earlier version current again; the current one is kept as a
/// version too. Empty on success.
[[nodiscard]] std::string RestoreSavedVersion(const KitItem& part, int version);

/// The file extension of a part shared as one file.
inline constexpr const char* kKitPartFileExtension = ".sagapart";

/// Writes a saved part, with its C#, models and picture, as one .sagapart
/// file someone else can import. Empty on success.
[[nodiscard]] std::string ExportSavedPart(const KitItem& part, const std::filesystem::path& file);

/// Store a Canvas model and its sources beside existing parts, never over them.
[[nodiscard]] std::string SaveCanvasPart(const KitItem& part, const std::filesystem::path& backpack,
                                         std::string* saved);

/// Adds a .sagapart file to `folder` of `backpack`, beside a part of the
/// same name rather than over it. Empty on success. `imported` gets the
/// part's name.
[[nodiscard]] std::string ImportPartFile(const std::filesystem::path& file, const std::filesystem::path& backpack,
                                         const std::string& folder = {}, std::string* imported = nullptr);

/// The project C# file that declares the behavior, or nullptr.
[[nodiscard]] const CSharpSourceDocument* FindBehaviorSource(
    const EditorDocumentWorkspace& workspace, const std::string& behaviorModuleId);

} // namespace SagaEditor
