// SPDX-License-Identifier: MPL-2.0
/// @file SagaAssets.h
/// @brief Saga Assets: the ready-made characters, props, models and
///        backdrops that come with Saga (content/editor/sagaassets), and
///        copying the ones a creator picks into their project.

#pragma once

#include "SagaEditor/Kit/KitItems.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEditor
{

/// A 2D look of an asset (a PNG). The first one is the default.
struct SagaAssetCostume
{
    std::string id;     ///< "saga.pearl.blink".
    std::string name;   ///< "Blink".
    std::string file;   ///< Relative to the catalog folder.
    int width = 0;
    int height = 0;
    std::string sha256;
};

/// A 3D model of an asset (a GLB) with its preview picture.
struct SagaAssetModel
{
    std::string id;
    std::string name;
    std::string file;    ///< Relative to the catalog folder.
    std::string preview; ///< A small PNG, relative to the catalog folder.
    std::uint32_t triangles = 0;
    std::array<double, 3> dimensions{}; ///< Width, height, depth in meters.
    std::string sha256;
};

/// A short animation made of costumes: (costume index, milliseconds).
struct SagaAssetClip
{
    std::string title;
    bool loop = false;
    std::vector<std::pair<std::size_t, std::uint32_t>> steps;
};

struct SagaAssetSource
{
    std::string id;          ///< "saga", "kenney", "kaykit".
    std::string title;
    std::string license;     ///< SPDX id: "CC-BY-4.0", "CC0-1.0".
    std::string attribution; ///< The credit line to keep with the files.
    std::string url;
};

struct SagaAssetItem
{
    std::string id;         ///< "saga.pearl".
    std::string title;      ///< "Pearl".
    std::string category;   ///< "characters".
    std::string collection; ///< "lighthouse-bay".
    std::string source;     ///< A SagaAssetSource id.
    std::vector<std::string> keywords;
    std::vector<SagaAssetCostume> costumes;
    std::vector<SagaAssetModel> models;
    std::vector<SagaAssetClip> clips;
};

/// A category or a collection: an id and the name people read.
struct SagaAssetGroup
{
    std::string id;
    std::string title;
};

struct SagaAssetCatalog
{
    std::filesystem::path root; ///< The folder that holds catalog.json.
    std::vector<SagaAssetSource> sources;
    std::vector<SagaAssetGroup> categories;
    std::vector<SagaAssetGroup> collections;
    std::vector<SagaAssetItem> items;

    [[nodiscard]] const SagaAssetItem* Find(std::string_view id) const noexcept;
    [[nodiscard]] const SagaAssetSource* Source(std::string_view id) const noexcept;
    [[nodiscard]] std::string CategoryTitle(std::string_view id) const;
    /// The picture a card shows: the model preview in a 3D project when
    /// there is one, otherwise the first costume. Empty when there is none.
    [[nodiscard]] std::filesystem::path CardPicture(const SagaAssetItem& item,
                                                    bool preferModel = true) const;
};

/// Reads `root`/catalog.json. Empty, with the reason in `problem` if
/// given, when the file is missing or is not a Saga Assets catalog.
[[nodiscard]] std::optional<SagaAssetCatalog> LoadSagaAssetCatalog(
    const std::filesystem::path& root, std::string* problem = nullptr);

/// The items whose title, keywords, category or collection contain every
/// word of `text` (any letter case), in catalog order. `category`, when
/// not empty, keeps only that category.
[[nodiscard]] std::vector<const SagaAssetItem*> SearchSagaAssets(
    const SagaAssetCatalog& catalog, std::string_view text, std::string_view category = {});

/// Tightly packed RGBA8 in PNG row order, decoded by the editor host.
struct SagaModelImage
{
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> rgba8;
};
using SagaModelDecoder = std::optional<SagaModelImage> (*)(const std::vector<std::uint8_t>&);

/// Prepare one local static GLB without changing the project or the source file.
/// Multiple meshes and materials form one tree with shared model sources.
/// The host can do this off-thread, then place the part in a 3D scene with PlaceKitItem.
[[nodiscard]] std::optional<KitItem> ImportGlbPart(const std::filesystem::path& file, SagaModelDecoder decodePng,
                                                  std::string& problem);

/// Worker-side callback. Reports zero before encoding and advances once per
/// finished surface. Return false to discard the import before placement.
using ModelSurfaceProgress = std::function<bool(std::size_t prepared, std::size_t total)>;

/// Read a local GLB or OBJ on a worker. OBJ imports geometry without external materials.
/// Pass an omissions list only if the host can request confirmation before placement.
[[nodiscard]] std::optional<KitItem> ImportLocalModelPart(const std::filesystem::path& file,
                                                         SagaModelDecoder decodePng, std::string& problem,
                                                         const ModelSurfaceProgress& progress = {},
                                                         std::vector<std::string>* omissions = nullptr);

/// The name supplies only a display name and format. Never open a path from an archive.
[[nodiscard]] std::optional<KitItem> ImportModelPartBytes(const std::filesystem::path& name,
                                                         const std::vector<std::uint8_t>& bytes,
                                                         SagaModelDecoder decodePng, std::string& problem,
                                                         const ModelSurfaceProgress& progress = {},
                                                         std::vector<std::string>* omissions = nullptr);

/// How a picture becomes sprites.
struct SpriteImportOptions
{
    /// Picture pixels in one meter of the scene.
    double pixelsPerUnit = 100.0;
    /// Where the sprite's origin sits on the picture, 0 to 1 from its
    /// bottom left corner; the middle by default.
    double pivotX = 0.5;
    double pivotY = 0.5;
    /// Pixel art keeps hard square pixels: the picture is enlarged without
    /// smoothing before it is stored. Left empty, a picture of 64 pixels or
    /// less on its longer side counts as pixel art.
    std::optional<bool> pixelArt;
    /// A sheet of equal frames, read left to right and top to bottom. Frames
    /// with no visible pixel are left out. 0 columns reads a strip of square
    /// frames side by side, as wide as it is tall times the frame count, and
    /// any other picture as one frame.
    std::uint32_t columns = 1;
    std::uint32_t rows = 1;
};

/// Prepare sprites from a PNG without changing the project: one static
/// model per frame, each a flat quad with the picture as a see-through
/// material. The part places the first frame as a Sprite object; with more
/// than one frame, it also plays them all as its "idle" animation.
[[nodiscard]] std::optional<KitItem> ImportSpritePartBytes(const std::filesystem::path& name,
                                                          const std::vector<std::uint8_t>& png,
                                                          SagaModelDecoder decodePng,
                                                          const SpriteImportOptions& options,
                                                          std::string& problem);

/// Read a local PNG, as ImportSpritePartBytes says.
[[nodiscard]] std::optional<KitItem> ImportLocalSpritePart(const std::filesystem::path& file,
                                                          SagaModelDecoder decodePng,
                                                          const SpriteImportOptions& options,
                                                          std::string& problem);

/// Use the converted project source even when the original file is gone.
[[nodiscard]] KitPlacement PlaceImportedModel(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                              const std::string& id, const std::string& title,
                                              std::optional<KitPlacementAt> at = std::nullopt);

/// Register the source once and add an undoable instance to a 3D scene.
/// Undo removes the instance, keeping the source for other scenes and redo.
/// With `at`, the model stands there, turned; otherwise at the origin.
[[nodiscard]] KitPlacement PlaceSagaModel(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                          const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                                          SagaModelDecoder decodePng,
                                          std::optional<KitPlacementAt> at = std::nullopt);

/// Give an object in the active 3D scene the model's look, as one undoable
/// step. The model's source is kept as PlaceSagaModel keeps it; the object
/// keeps its place, size and behaviors. `entityId` is set on success.
[[nodiscard]] KitPlacement ReplaceSagaModelAppearance(EditorDocumentWorkspace& workspace,
                                                      UndoRedoStack& journal,
                                                      const SagaAssetCatalog& catalog,
                                                      const SagaAssetItem& item,
                                                      const std::string& entityId,
                                                      SagaModelDecoder decodePng);

/// Add the asset to the active 2D scene as a sprite of its first costume,
/// as one undoable step: two meters tall, standing on its feet at `at`, or
/// at the origin. The picture is kept in the project once as the sprite
/// "<id>.sprite", with the asset's license and credit, as a placed model is.
[[nodiscard]] KitPlacement PlaceSagaCostume(EditorDocumentWorkspace& workspace, UndoRedoStack& journal,
                                            const SagaAssetCatalog& catalog, const SagaAssetItem& item,
                                            SagaModelDecoder decodePng,
                                            std::optional<KitPlacementAt> at = std::nullopt);

/// The character every new project opens with.
inline constexpr std::string_view kStarterCharacterId = "saga.sagox";

/// Puts the starter character in a new project's open scene and saves the
/// project: its model in a 3D scene, a little behind the player start, and
/// its first costume as a sprite in a 2D scene, in the middle. The new
/// project has nothing to undo afterwards. Empty when done, otherwise why
/// not; the project then stays as it was made and still opens.
[[nodiscard]] std::string AddStarterCharacter(EditorDocumentWorkspace& workspace,
                                              const SagaAssetCatalog& catalog,
                                              SagaModelDecoder decodePng,
                                              std::string_view itemId = kStarterCharacterId);

/// The part as it goes into the open scene: in a 3D scene a part with a
/// look wears that Saga Assets model, kept in the project once as
/// PlaceSagaModel keeps it, standing on its base at its own size. In a 2D
/// scene, or when the model can not be used, the part keeps its shape;
/// `note`, when given, then says why.
[[nodiscard]] KitItem KitItemInScene(EditorDocumentWorkspace& workspace, const KitItem& part,
                                     const SagaAssetCatalog* catalog, SagaModelDecoder decodePng,
                                     std::string* note = nullptr);

/// Which files of an asset to copy.
enum class SagaAssetParts
{
    All,      ///< Costumes and models.
    Costumes, ///< Only the 2D looks.
    Models,   ///< Only the 3D models and their previews.
};

/// What copying an asset into a project did.
struct SagaAssetImport
{
    std::filesystem::path folder;              ///< Relative to the project.
    std::vector<std::filesystem::path> files;  ///< Copied or reused, relative to the project.
    std::string credit;  ///< The attribution line, for the creator to keep.
    std::string failure; ///< Why nothing was copied.
};

/// The folder in a project that holds an asset: Content/SagaAssets/<id>.
[[nodiscard]] std::filesystem::path SagaAssetProjectFolder(const SagaAssetItem& item);

/// Copies the chosen files of `item` into `projectRoot`/Content/SagaAssets/
/// <id>/, checking each file's SHA-256, with an asset.json that records the
/// title, the source, the license, the credit line, the clips and each
/// file's hash. An identical copy is reused. A new selection replaces
/// an intact copy of the same id. Untracked files, edited payloads and
/// unrelated folders block replacement and are reported in failure.
[[nodiscard]] SagaAssetImport ImportSagaAsset(const SagaAssetCatalog& catalog,
                                              const SagaAssetItem& item,
                                              const std::filesystem::path& projectRoot,
                                              SagaAssetParts parts = SagaAssetParts::All);

/// True for a matching project copy record. Import checks the file hashes.
[[nodiscard]] bool ProjectHasSagaAsset(const std::filesystem::path& projectRoot,
                                       const SagaAssetItem& item);

} // namespace SagaEditor
