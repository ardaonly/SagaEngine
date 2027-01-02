// SPDX-License-Identifier: MPL-2.0

#pragma once

#include "SagaRuntime/Play/ContentPack.hpp"
#include "SagaRuntime/Play/Foldlight.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaRuntime::Play
{
/// The one content version the engine's tools write and this player reads:
/// SagaProjectKit's PackageCompatibility.RuntimeVersion and the folder of
/// the engine's own packages under Engine/Distribution/Packages. A test keeps
/// the three the same, so a change to one can't slip past the others.
inline constexpr std::string_view kContentContractVersion = "0.0.11";

struct RuntimeDiagnostic
{
    std::string code;
    std::string message;
    std::string subject;
};

struct ArtifactIdentity
{
    std::string logicalId;
    std::string hash;
};

/// A scene the running game can switch to. The name is the scene file's name
/// without its extension, so scripts can ask for either the id or the name.
struct LaunchSceneIdentity
{
    ArtifactIdentity artifact;
    std::string name;
};

struct RuntimeBridgeIdentity
{
    std::string logicalReferenceId;
    std::string assemblyHash;
    std::string abi;
    std::string targetFramework;
    std::string runtimeCompatibility;
    std::string trust;
};

/// How the game's picture meets a window of another shape.
enum class GameScreenScaling
{
    /// The picture fills the window: a wider window shows more to the sides.
    Fill,
    /// The picture keeps the game's shape, with black bars beside or above it.
    KeepAspect,
};

/// How the game's window opens the first time a player starts it.
enum class GameWindowMode
{
    Windowed,
    Fullscreen,
};

/// The screen a project's game is made for, from the "screen" object of its
/// project file. A project without one plays as Saga games always did: 1280
/// by 720 pixels, in a window the player can resize, the picture filling it.
struct GameScreenSettings
{
    static constexpr std::uint32_t kMinimumSize = 160;
    static constexpr std::uint32_t kMaximumSize = 7680;

    /// The size the game is made for, in pixels; the window opens at it,
    /// smaller when the screen has less room.
    std::uint32_t width = 1280;
    std::uint32_t height = 720;
    GameScreenScaling scaling = GameScreenScaling::Fill;
    GameWindowMode window = GameWindowMode::Windowed;
    /// Whether the player may change the window's size.
    bool resizable = true;

    /// Width over height.
    [[nodiscard]] double Aspect() const noexcept
    { return height ? static_cast<double>(width) / static_cast<double>(height) : 16.0 / 9.0; }

    friend bool operator==(const GameScreenSettings&, const GameScreenSettings&) = default;
};

[[nodiscard]] std::string_view GameScreenScalingName(GameScreenScaling scaling) noexcept;
[[nodiscard]] std::string_view GameWindowModeName(GameWindowMode mode) noexcept;

/// Reads a "screen" object, given as JSON text. A field left out keeps its
/// default; an unknown field or a value out of range gives nullopt and says
/// why in `problem`, in words for the creator.
[[nodiscard]] std::optional<GameScreenSettings> ParseGameScreenSettings(
    std::string_view json, std::string& problem);

/// The "screen" object as JSON text, with every field.
[[nodiscard]] std::string GameScreenSettingsJson(const GameScreenSettings& settings);

struct CanonicalRuntimeLaunchManifest
{
    std::uint32_t schemaVersion = 1;
    std::string projectId;
    std::string projectHash;
    std::string playSessionId;
    std::string runtimeProfile = "Client";
    ArtifactIdentity scene;
    /// File name of the start scene, so a script can load it again by name.
    /// Optional; required when otherScenes is not empty.
    std::string sceneName;
    /// The project's other scenes. Empty for a single-scene game.
    std::vector<LaunchSceneIdentity> otherScenes;
    ArtifactIdentity input;
    ArtifactIdentity uiSet;
    /// The project's sound banks. Optional in every schema version; empty
    /// for a game without sound banks, which then plays no sound.
    ArtifactIdentity audioSet;
    ArtifactIdentity scriptAssembly;
    ArtifactIdentity scriptRuntimeConfig;
    ArtifactIdentity scriptAssemblyManifest;
    ArtifactIdentity scriptReferenceManifest;
    ArtifactIdentity behaviors;
    ArtifactIdentity behaviorModules;
    ArtifactIdentity behaviorArtifacts;
    ArtifactIdentity apiOperations;
    ArtifactIdentity namedActions;
    ArtifactIdentity capabilities;
    ArtifactIdentity packageGeneration;
    std::string packageGraphHash;
    std::string scriptSourceRevision;
    std::string scriptSourceSetHash;
    RuntimeBridgeIdentity runtimeBridge;
    std::vector<std::string> requiredRuntimeCapabilities;
    std::map<std::string, std::string> toolVersions;
    /// The project's screen. Optional in every schema version; a launch
    /// without it uses the defaults.
    std::optional<GameScreenSettings> screen;
};

struct CanonicalManifestResult
{
    std::optional<CanonicalRuntimeLaunchManifest> manifest;
    std::string canonicalBytes;
    std::string hash;
    std::vector<RuntimeDiagnostic> diagnostics;
    [[nodiscard]] bool Succeeded() const noexcept
    { return manifest.has_value() && diagnostics.empty(); }
};

[[nodiscard]] bool IsSha256(std::string_view value) noexcept;
[[nodiscard]] std::string Sha256Bytes(std::string_view bytes);
[[nodiscard]] std::string SerializeCanonical(
    const CanonicalRuntimeLaunchManifest& manifest);
[[nodiscard]] CanonicalManifestResult ParseCanonicalManifest(
    std::string_view bytes, std::string_view expectedHash = {});

struct RuntimeStartupReadyV1
{
    std::uint32_t schemaVersion = 1;
    std::string playSessionId;
    std::string canonicalLaunchManifestHash;
    std::string status = "Ready";
};

struct RuntimeStartupReadyParseResult
{
    std::optional<RuntimeStartupReadyV1> ready;
    std::vector<RuntimeDiagnostic> diagnostics;
    [[nodiscard]] bool Valid() const noexcept
    { return ready.has_value() && diagnostics.empty(); }
};

[[nodiscard]] std::string SerializeRuntimeStartupReadyV1(
    const RuntimeStartupReadyV1& ready);
[[nodiscard]] RuntimeStartupReadyParseResult ParseRuntimeStartupReadyV1(
    std::string_view bytes, std::string_view expectedPlaySessionId = {},
    std::string_view expectedCanonicalManifestHash = {});

struct CanonicalCollectibleState
{
    std::string collectibleId;
    std::string state;
};

/// Stable, host-independent semantic outcome of a gameplay run. The ordered
/// collections are significant; paths, clocks, frame timings, and display
/// state are deliberately excluded from this identity.
struct CanonicalGameplayState
{
    std::optional<std::string> scenarioIdentity;
    std::optional<std::string> completionPoint;
    std::vector<CanonicalCollectibleState> collectibles;
    std::vector<std::string> phases;
    std::optional<std::int64_t> score;
    std::int64_t activeCollectibles = 0;
    std::int64_t pendingRespawns = 0;
    std::optional<std::string> objectiveMatchResult;
    std::optional<std::string> packageGenerationId;
    std::optional<std::string> packageGenerationHash;
    std::optional<std::string> packageGraphHash;
    std::optional<std::string> activeImplementationIdentity;
};

struct GameplayStateIdentity
{
    std::optional<CanonicalGameplayState> state;
    std::string canonicalBytes;
    std::string hash;
    std::vector<RuntimeDiagnostic> diagnostics;
    [[nodiscard]] bool Valid() const noexcept
    { return state.has_value() && diagnostics.empty(); }
};

[[nodiscard]] std::string SerializeCanonicalGameplayState(
    const CanonicalGameplayState& state);
[[nodiscard]] GameplayStateIdentity ParseCanonicalGameplayState(
    std::string_view bytes, std::string_view expectedHash = {});

struct RuntimeResultV1
{
    std::uint32_t schemaVersion = 1;
    std::string playSessionId;
    std::string canonicalLaunchManifestHash;
    std::string status;
    std::string exitClassification;
    int exitCode = -1;
    std::string shutdownClassification;
    std::vector<RuntimeDiagnostic> startupDiagnostics;
    std::vector<RuntimeDiagnostic> runtimeDiagnostics;
    std::uint64_t framesExecuted = 0;
    std::uint64_t interactionActionCount = 0;
    std::string canonicalGameplayStateJson;
    std::string canonicalGameplayStateHash;
    std::string observedStateCanonicalJson;
    std::optional<std::string> logPath;
    std::optional<std::string> crashArtifactPath;

    [[nodiscard]] bool Successful() const noexcept
    { return status == "Succeeded" && exitCode == 0; }
};

struct RuntimeResultParseResult
{
    std::optional<RuntimeResultV1> result;
    std::vector<RuntimeDiagnostic> diagnostics;
    [[nodiscard]] bool Valid() const noexcept
    { return result.has_value() && diagnostics.empty(); }
};

[[nodiscard]] RuntimeResultParseResult ParseRuntimeResultV1(
    std::string_view bytes, std::string_view expectedPlaySessionId = {},
    std::string_view expectedCanonicalManifestHash = {});

/// A game that plays on despite a problem (a control it can't read, a screen
/// text nobody writes, a behavior that threw) writes one line per problem
/// to this file beside its result, as it happens, so the editor can show it
/// in Problems while the game still runs. "runtime-result-v1.json" gives
/// "play-warnings-v1.jsonl"; a player window's tag stays in the name.
[[nodiscard]] std::filesystem::path PlayWarningsPathFor(const std::filesystem::path& resultPath);

/// One warning as its line in the warnings file, newline included.
[[nodiscard]] std::string SerializePlayWarningLine(const RuntimeDiagnostic& warning);

/// The warnings in the whole lines of `text`. A last line still being
/// written (no newline yet) is left for the next read: `consumed` says how
/// many bytes were whole lines. A line that is no warning is skipped.
[[nodiscard]] std::vector<RuntimeDiagnostic> ParsePlayWarningLines(
    std::string_view text, std::size_t* consumed = nullptr);

struct ResolvedLocalLaunchEnvelope
{
    std::uint32_t schemaVersion = 1;
    std::string playSessionId;
    std::filesystem::path canonicalManifestPath;
    std::string canonicalManifestHash;
    std::filesystem::path runtimeExecutable;
    std::filesystem::path workingDirectory;
    std::map<std::string, std::filesystem::path> artifacts;
    std::map<std::string, std::string> environment;
    std::filesystem::path resultPath;
    std::filesystem::path logPath;
    std::filesystem::path stopPath;
    std::filesystem::path startupReadyPath;
    std::shared_ptr<const ContentPack> contentPack{};
};

[[nodiscard]] std::vector<RuntimeDiagnostic> ValidateLocalEnvelope(
    const ResolvedLocalLaunchEnvelope& envelope,
    const std::vector<std::filesystem::path>& approvedRoots);

struct RuntimeTransform
{
    std::array<double, 3> position{0.0, 0.0, 0.0};
    std::array<double, 4> rotation{0.0, 0.0, 0.0, 1.0};
    std::array<double, 3> scale{1.0, 1.0, 1.0};
};

struct RuntimeMeshRenderer
{
    ArtifactIdentity mesh;
    ArtifactIdentity material;
};

/// How a sprite is drawn. Its picture is the entity's MeshRenderer, a quad
/// with the picture as a see-through material.
struct RuntimeSprite
{
    bool flipX = false;
    bool flipY = false;
    /// Background 0, Middle 1, Foreground 2: a higher layer is drawn over
    /// a lower one.
    std::int32_t layer = 1;
    /// Inside a layer, a higher order is drawn over a lower one.
    std::int32_t order = 0;
    /// RGBA multiplied with the picture; white leaves it as it is.
    std::array<double, 4> color{1.0, 1.0, 1.0, 1.0};
    /// Seen from above: inside its layer, a sprite lower on the screen is
    /// drawn over one higher up, so who stands in front changes as they
    /// walk. The order then only breaks ties.
    bool sortByY = false;

    bool operator==(const RuntimeSprite&) const = default;
};

/// A moment in a clip that scripts can wait for.
struct RuntimeSpriteEvent
{
    /// The frame it happens on, from 1.
    std::size_t frame = 1;
    std::string name;

    bool operator==(const RuntimeSpriteEvent&) const = default;
};

/// A sprite's flipbook: named clips of pictures shown one after another.
struct RuntimeSpriteClip
{
    std::string name;
    double framesPerSecond = 8.0;
    bool loop = true;
    /// Each frame's picture, as a MeshRenderer would draw it.
    std::vector<RuntimeMeshRenderer> frames;
    /// Named moments, such as "hit" on the frame a sword lands, that
    /// scripts can wait for.
    std::vector<RuntimeSpriteEvent> events;

    bool operator==(const RuntimeSpriteClip&) const = default;
};

struct RuntimeSpriteAnimation
{
    std::vector<RuntimeSpriteClip> clips;
    /// The clip shown when nothing else is chosen.
    std::string playing;
    /// Shows the clip named "idle", "run", "jump" or "fall" that matches how
    /// the object moves, when the sprite has one.
    bool followMotion = false;
    /// Flips the sprite to face the way it moves across.
    bool faceMovement = false;
    /// Seen from above, as in a top-down game: following motion picks
    /// "walk-up", "walk-down" or "walk-side" by the way it walks, and
    /// "idle-up", "idle-down" or "idle-side" by the way it last faced,
    /// with "walk", "run" and "idle" for the ones it doesn't have.
    bool topDown = false;

    bool operator==(const RuntimeSpriteAnimation&) const = default;
};

struct RuntimeCharacterClip
{
    std::string name;
    bool loop = true;
};

/// An animated character: the models on the object and below it that carry
/// joint weights bend with these joints.
struct RuntimeCharacterAnimation
{
    /// The joints and animations, an animation.rig artifact.
    ArtifactIdentity rig;
    std::vector<RuntimeCharacterClip> clips;
    /// The clip it plays when nothing else is chosen.
    std::string playing;
    double speed = 1.0;
    /// The seconds it takes to go from one clip to another.
    double transition = 0.2;
};

/// How a 2D camera moves and shows its picture.
struct RuntimeCamera2D
{
    /// The object it follows; empty to stay where it was put.
    std::string followEntityId;
    /// Seconds it takes to catch up most of the way; 0 follows at once.
    double smoothing = 0.0;
    /// Where it looks from the followed object, in meters.
    std::array<double, 2> offset{0.0, 0.0};
    /// A box around the middle of the view the object moves in freely
    /// before the camera follows, in meters across and up.
    std::array<double, 2> deadZone{0.0, 0.0};
    /// Pixel art's pixels in one meter: the picture is enlarged by a whole
    /// number and the camera moves by whole pixels, so every pixel stays
    /// square and sharp. 0 shows the camera's size as it is.
    double pixelsPerUnit = 0.0;
    /// When it has bounds, the view never shows past them.
    bool bounded = false;
    std::array<double, 2> boundsMin{0.0, 0.0};
    std::array<double, 2> boundsMax{0.0, 0.0};

    bool operator==(const RuntimeCamera2D&) const = default;
};

/// How the screen fades when the game leaves a scene and when it arrives
/// in one: it turns to a color, the next scene is put in place, and the
/// color clears off it.
struct RuntimeSceneFade
{
    /// Seconds the screen takes to turn to the color as the game leaves.
    double fadeOut = 0.0;
    /// Seconds the color takes to clear off as the game arrives.
    double fadeIn = 0.0;
    /// The color in between, red, green and blue from 0 to 1.
    std::array<double, 3> color{0.0, 0.0, 0.0};

    bool operator==(const RuntimeSceneFade&) const = default;
};

/// A 2D joint from its object to another object, or to a fixed point in
/// the world. Points and the axis are in the object's own space, measured
/// from its position, as it stands when the joint is made.
struct RuntimeJoint2D
{
    /// Hinge, Distance, Slider, Wheel or Weld.
    std::string joint = "Hinge";
    /// The object it hangs on; empty pins it to the world.
    std::string connectedEntityId;
    std::array<double, 2> anchor{0.0, 0.0};
    /// Distance only: the far end, in the connected object's space, or from
    /// this object when it is pinned to the world.
    std::array<double, 2> connectedAnchor{0.0, 0.0};
    /// Slider and Wheel: the line it moves along.
    std::array<double, 2> axis{1.0, 0.0};
    bool collideConnected = false;
    /// Lower and upper: radians for a Hinge, meters for the others.
    std::optional<std::array<double, 2>> limit;
    /// Speed and the most force or torque it may use.
    std::optional<std::array<double, 2>> motor;
    /// Cycles a second and damping, 0 to 1 settling without a bounce.
    std::optional<std::array<double, 2>> spring;
    /// Newtons; 0 never breaks.
    double breakForce = 0.0;

    bool operator==(const RuntimeJoint2D&) const = default;
};

/// The most Joint2D components one object may have.
inline constexpr std::size_t kMaxJoints2DPerEntity = 8;

struct RuntimeScriptBehavior
{
    std::string attachmentId;
    std::string behaviorModuleId;
    std::string scriptArtifactLogicalId;
    std::vector<std::string> requiredCapabilities;
    std::string instanceConfigurationCanonicalJson;
    bool enabled = true;
    bool legacyCSharpTypeIdentity = false;
};

/// The behavior of `behaviorModuleId` among an entity's behaviors, or null.
[[nodiscard]] const RuntimeScriptBehavior* FindScriptBehavior(
    const std::vector<RuntimeScriptBehavior>& behaviors, std::string_view behaviorModuleId) noexcept;

struct RuntimeScriptActionBinding
{
    std::string inputActionId;
    std::string behaviorModuleId;
    std::string targetAttachmentId;
    std::string namedActionId;
};

struct RuntimeTriggerParticipant
{
    std::array<double, 3> bounds{1.0, 1.0, 1.0};
    std::string category;
};

struct RuntimeTriggerVolume
{
    std::array<double, 3> bounds{1.0, 1.0, 1.0};
    bool enabled = true;
    std::string acceptedCategory;
};

/// Physics body for an entity with a Collider. Without one the collider is static.
struct RuntimeRigidBody
{
    std::string bodyType = "Dynamic";  ///< Dynamic, Kinematic or Static.
    double mass = 1.0;
    double linearDamping = 0.01;
    double angularDamping = 0.05;
    double gravityScale = 1.0;
    bool fixedRotation = false;

    bool operator==(const RuntimeRigidBody&) const = default;
};

/// Collision shape. `size` is the full size of the shape's box: a sphere's
/// diameter is size[0], a capsule's diameter is size[0] and its full height size[1].
struct RuntimeCollider
{
    /// Box, Sphere or Capsule; in a 2D scene also Polygon or Edge.
    std::string shape = "Box";
    std::array<double, 3> size{1.0, 1.0, 1.0};
    std::array<double, 3> center{0.0, 0.0, 0.0};
    double friction = 0.5;
    double restitution = 0.0;
    bool isTrigger = false;
    std::uint32_t layer = 0;  ///< 0..31.
    /// A Polygon's corners (3 to 8, convex) or an Edge's line (2 to 256
    /// points), on the X/Y plane around the center, before scale.
    std::vector<std::array<double, 2>> points;
    /// 2D only: solid just for what comes down onto it from above.
    bool oneWay = false;

    bool operator==(const RuntimeCollider&) const = default;
};

/// Point or spot light. A spot shines along the entity's local -Y axis,
/// like DirectionalLight.
struct RuntimeLocalLight
{
    bool spot = false;
    std::array<double, 3> color{1.0, 1.0, 1.0};
    double intensity = 1.0;
    double range = 10.0;
    double innerConeDegrees = 20.0;  ///< Full cone angle at full brightness.
    double outerConeDegrees = 30.0;  ///< Full cone angle where light reaches zero.
};

struct RuntimeScriptEventBinding
{
    std::string eventType;
    std::string sourceEntityId;
    std::string targetEntityId;
    std::string behaviorModuleId;
    std::string targetAttachmentId;
    std::string namedActionId;
};

/// Where a scene object lives (scene schema 3; older scenes are all World).
enum class RuntimeScenePlace
{
    /// In play for everyone from the start.
    World,
    /// On the server only, out of play: not simulated, drawn or sent to
    /// players until a script copies it into the world.
    ServerStorage,
    /// Copied for each player who joins, and owned by that player.
    PlayerTemplate,
};

struct RuntimeSceneEntity
{
    std::string entityId;
    std::string name;
    /// What the object is: Group, Part, Sprite, PhysicsBody, Character,
    /// PlayerStart, TriggerZone, Camera, Light or Tilemap. Empty before scene
    /// schema 3.
    std::string kind;
    RuntimeScenePlace place = RuntimeScenePlace::World;
    std::optional<std::string> parentEntityId;
    RuntimeTransform transform;
    std::optional<RuntimeMeshRenderer> meshRenderer;
    std::optional<RuntimeSprite> sprite;
    std::optional<RuntimeSpriteAnimation> spriteAnimation;
    std::optional<RuntimeCharacterAnimation> characterAnimation;
    std::optional<RuntimeCamera2D> camera2D;
    /// How much the object moves with the camera, across and up: 1 is as
    /// the world does, 0 stays with the view, as a far sky does.
    std::optional<std::array<double, 2>> parallax;
    /// How the screen fades out of and into this entity's scene.
    std::optional<RuntimeSceneFade> sceneFade;
    /// Which way and how hard things fall in this entity's 2D scene, in
    /// meters a second each second; 0, 0 for a world seen from above.
    std::optional<std::array<double, 2>> gravity2D;
    /// Its 2D joints, in scene order (2D scenes only).
    std::vector<RuntimeJoint2D> joints2D;
    /// Every behavior attached to the entity, in scene order. One entity holds
    /// each behavior module at most once.
    std::vector<RuntimeScriptBehavior> scriptBehaviors;
    std::vector<RuntimeScriptActionBinding> actionBindings;
    std::optional<RuntimeTriggerParticipant> triggerParticipant;
    std::optional<RuntimeTriggerVolume> triggerVolume;
    std::vector<RuntimeScriptEventBinding> eventBindings;
    std::optional<RuntimeRigidBody> rigidBody;
    std::optional<RuntimeCollider> collider;
    std::optional<RuntimeLocalLight> localLight;
    bool active = true;
    /// Drawn when true. A hidden entity still runs its behaviors.
    bool visible = true;
    /// RGBA multiplied with the material color; white leaves it unchanged.
    std::array<double, 4> tint{1.0, 1.0, 1.0, 1.0};
    bool primaryCamera = false;
    double verticalFovDegrees = 60.0;
    /// Above zero for an orthographic (2D) camera: half the height it shows.
    double orthographicSize = 0.0;
    double nearClip = 0.1;
    double farClip = 1000.0;
    bool directionalLight = false;
    std::array<double, 3> lightColor{1.0, 1.0, 1.0};
    double lightIntensity = 1.0;
    bool castsShadows = false;
    std::optional<RuntimeFoldlight> foldlight;
};

struct RuntimeSceneArtifact
{
    std::uint32_t schemaVersion = 1;
    /// A 2D scene's bodies move on the X/Y plane and turn only around Z.
    bool twoDimensional = false;
    std::string artifactId;
    std::string contentHash;
    std::string sourceHash;
    std::vector<RuntimeSceneEntity> entities;
};

/// The scene's fade: the SceneFade of its first object that has one, or
/// none when the scene changes at once.
[[nodiscard]] inline const RuntimeSceneFade* SceneFadeOf(const RuntimeSceneArtifact& scene) noexcept
{
    for (const auto& entity : scene.entities)
        if (entity.sceneFade) return &*entity.sceneFade;
    return nullptr;
}

/// The pull of a 2D scene: the Gravity2D of its first object that has one,
/// or straight down at the usual strength.
[[nodiscard]] inline std::array<double, 2> Gravity2DOf(const RuntimeSceneArtifact& scene) noexcept
{
    for (const auto& entity : scene.entities)
        if (entity.gravity2D) return *entity.gravity2D;
    return {0.0, -9.81};
}

struct RuntimePhysicalBinding
{
    std::string device;
    std::string control;
    std::string displayLabel;
    std::string displayName;
    std::string direction;
    float deadZone = 0.15f;
    float saturation = 1.f;
    float exponent = 1.f;
    bool invertX = false;
    bool invertY = false;
};

struct RuntimeInputAction
{
    std::string actionId;
    std::string displayName;
    std::string runtimeRole;
    std::vector<RuntimePhysicalBinding> bindings;
    std::string context;
    bool consumeInput = true;
    std::string valueType = "Button";
};

struct RuntimeInputContext
{
    std::string contextId;
    int priority = 0;
    bool enabled = false;
    bool exclusive = false;
};

struct RuntimeInputInteraction
{
    std::string actionId;
    std::string type;
    std::vector<std::string> inputs;
    std::uint32_t durationMs = 0;
    std::uint32_t windowMs = 0;
};

struct RuntimeInputMapArtifact
{
    std::string artifactId;
    std::string contentHash;
    std::string sourceHash;
    std::vector<RuntimeInputAction> actions;
    std::vector<RuntimeInputContext> contexts;
    std::vector<RuntimeInputInteraction> interactions;
};

struct RuntimeUiResource
{
    std::string sourceId;
    std::filesystem::path path;
    std::string hash;
    std::string documentId;
    std::string family;
    std::string visibilityBehaviorId;
    std::string visibilityEntityId;
    std::string visibilityStateKey;
    std::string visibilityValueType;
    std::vector<std::string> visibilityEqualsAny;
};

struct RuntimeUiPromptBinding
{
    std::string actionId;
    std::string behaviorId;
    std::string elementId;
    std::string entityId;
    std::string falseLabel;
    std::string stateKey;
    std::string trueLabel;
    std::string visibility;
};

struct RuntimeUiSetArtifact
{
    std::uint32_t schemaVersion = 1;
    std::string artifactId;
    std::string contentHash;
    std::string sourceHash;
    std::string aggregateManifestHash;
    std::string screenId;
    std::vector<RuntimeUiResource> documents;
    std::vector<RuntimeUiResource> stylesheets;
    std::vector<RuntimeUiResource> templates;
    std::vector<RuntimeUiResource> fonts;
    std::vector<RuntimeUiResource> images;
    std::vector<RuntimeUiPromptBinding> prompts;
    struct TypedTextBinding
    {
        std::string behaviorId;
        std::string documentId;
        std::string elementId;
        std::string entityId;
        std::string format;
        std::string stateKey;
        std::string valueType;
    };
    struct ProgressBinding
    {
        std::string behaviorId;
        std::string documentId;
        std::string elementId;
        std::string entityId;
        std::string stateKey;
    };
    struct InputLabelBinding
    {
        std::string actionId;
        std::string documentId;
        std::string elementId;
        std::string format;
        bool activateOnClick = false;
    };
    std::vector<TypedTextBinding> textBindings;
    std::vector<InputLabelBinding> inputLabelBindings;
    std::vector<ProgressBinding> progressBindings;
    std::string defaultLanguage;
    std::map<std::string, std::map<std::string, std::string>> localizedText;
};

/// The project's sound banks as published by sagapack: each bank file and
/// clip checked against its hash, in the folders the banks expect.
struct RuntimeAudioSetArtifact
{
    std::string artifactId;
    std::string contentHash;
    std::string aggregateManifestHash;
    struct Bank
    {
        std::string bankId;
        std::filesystem::path path;
    };
    std::vector<Bank> banks;
    std::vector<std::filesystem::path> clips;
    /// Every event the banks define, sorted.
    std::vector<std::string> events;
};

template <typename T>
struct ArtifactLoadResult
{
    std::optional<T> value;
    std::vector<RuntimeDiagnostic> diagnostics;
    [[nodiscard]] bool Succeeded() const noexcept
    { return value.has_value() && diagnostics.empty(); }
};

[[nodiscard]] ArtifactLoadResult<RuntimeSceneArtifact> LoadRuntimeSceneArtifact(
    const std::filesystem::path& path, const ContentPack* pack = nullptr);
[[nodiscard]] ArtifactLoadResult<RuntimeInputMapArtifact> LoadRuntimeInputMapArtifact(
    const std::filesystem::path& path, const ContentPack* pack = nullptr);
[[nodiscard]] ArtifactLoadResult<RuntimeUiSetArtifact> LoadRuntimeUiSetArtifact(
    const std::filesystem::path& path, const ContentPack* pack = nullptr);
[[nodiscard]] ArtifactLoadResult<RuntimeAudioSetArtifact> LoadRuntimeAudioSetArtifact(
    const std::filesystem::path& path, const ContentPack* pack = nullptr);

class INamedActionTarget
{
public:
    virtual ~INamedActionTarget() = default;
    [[nodiscard]] virtual bool InvokeNamedAction(
        std::string_view behaviorModuleId, std::string_view namedActionId,
        std::string_view entityId) = 0;
};

class ScriptActionBindingDispatcher
{
public:
    explicit ScriptActionBindingDispatcher(INamedActionTarget& target) : target_(target) {}
    [[nodiscard]] std::vector<RuntimeDiagnostic> Build(const RuntimeSceneArtifact& scene);
    [[nodiscard]] std::vector<RuntimeDiagnostic> Dispatch(std::string_view inputActionId);
    [[nodiscard]] std::uint64_t DispatchCount() const noexcept { return dispatchCount_; }

private:
    struct BoundAction
    {
        std::string entityId;
        std::string behaviorModuleId;
        std::string namedActionId;
    };
    INamedActionTarget& target_;
    std::map<std::string, std::vector<BoundAction>> bindings_;
    std::uint64_t dispatchCount_ = 0;
};

class ScriptEventBindingDispatcher
{
public:
    explicit ScriptEventBindingDispatcher(INamedActionTarget& target) : target_(target) {}
    [[nodiscard]] std::vector<RuntimeDiagnostic> Build(const RuntimeSceneArtifact& scene);
    [[nodiscard]] std::vector<RuntimeDiagnostic> Dispatch(
        std::string_view eventType, std::string_view sourceEntityId);
    void Reset() noexcept { dispatchCount_ = 0; }
    [[nodiscard]] std::uint64_t DispatchCount() const noexcept { return dispatchCount_; }
    [[nodiscard]] std::size_t BindingCount() const noexcept;

private:
    struct BoundEvent
    {
        std::string targetEntityId;
        std::string behaviorModuleId;
        std::string namedActionId;
    };
    INamedActionTarget& target_;
    std::map<std::pair<std::string, std::string>, std::vector<BoundEvent>> bindings_;
    std::uint64_t dispatchCount_ = 0;
};
} // namespace SagaRuntime::Play
