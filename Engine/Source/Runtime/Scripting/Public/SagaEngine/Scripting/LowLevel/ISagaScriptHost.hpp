// SPDX-License-Identifier: MPL-2.0
/// @file ISagaScriptHost.hpp
/// @brief Low-level SagaScript host and world contracts.

#pragma once

#include "SagaEngine/Scripting/Namespace.hpp"
#include "SagaShared/Scripting/ScriptDiagnosticPayload.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace SagaEngine::Scripting
{

struct ScriptPackageHandle
{
    std::uint64_t value = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return value != 0; }
};

struct ScriptInstanceHandle
{
    std::uint64_t value = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return value != 0; }
};

struct ScriptEntityHandle
{
    std::uint64_t value = 0;

    [[nodiscard]] constexpr bool IsValid() const noexcept { return value != 0; }
};

struct ScriptVector3
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
};

/// Rotation as a unit quaternion. Scripts see degrees; the engine stores this.
struct ScriptQuaternion
{
    float x = 0.0F;
    float y = 0.0F;
    float z = 0.0F;
    float w = 1.0F;
};

/// Linear RGBA color, each channel 0..1.
struct ScriptColor
{
    float r = 1.0F;
    float g = 1.0F;
    float b = 1.0F;
    float a = 1.0F;
};

struct ScriptClassId
{
    std::string value;

    [[nodiscard]] bool IsValid() const noexcept { return !value.empty(); }
};

struct ScriptPackageLoadRequest
{
    std::filesystem::path packageRoot;
    std::filesystem::path scriptArtifactManifest;
    std::string packageId;
};

struct VerifiedScriptFile
{
    std::filesystem::path path;
    std::string byteHash;
};

/// Exact SagaScript worker generation selected by a canonical runtime launch.
/// Paths are local transport; every identity/hash is canonical authority.
struct VerifiedScriptGenerationLoadRequest
{
    VerifiedScriptFile assembly;
    VerifiedScriptFile runtimeConfig;
    VerifiedScriptFile assemblyManifest;
    VerifiedScriptFile behaviorManifest;
    VerifiedScriptFile namedActionManifest;
    VerifiedScriptFile capabilityManifest;
    VerifiedScriptFile operationCatalog;
    std::string projectId;
    std::string projectHash;
    std::string sourceRevision;
    std::string sourceSetHash;
    std::string referenceManifestHash;
    std::string packageGraphHash;
    std::string packageGenerationId;
    std::string packageGenerationHash;
    std::string runtimeBridgeLogicalReferenceId;
    std::string runtimeBridgeHash;
    std::string runtimeBridgeAbi;
    std::string targetFramework;
    std::string runtimeCompatibility;
    std::string trust;
};

struct ScriptInstanceCreateRequest
{
    ScriptPackageHandle package;
    ScriptClassId classId;
    std::string scriptId;
    ScriptEntityHandle selfEntity;
    /// Canonical JSON object copied from the verified runtime scene artifact.
    std::string instanceConfigurationCanonicalJson = "{}";
};

enum class ScriptLifecycleMethod : std::uint8_t
{
    OnCreate,
    OnStart,
    OnUpdate,
    OnDestroy,
};

[[nodiscard]] constexpr std::string_view ToString(
    const ScriptLifecycleMethod method) noexcept
{
    switch (method)
    {
    case ScriptLifecycleMethod::OnCreate:
        return "OnCreate";
    case ScriptLifecycleMethod::OnStart:
        return "OnStart";
    case ScriptLifecycleMethod::OnUpdate:
        return "OnUpdate";
    case ScriptLifecycleMethod::OnDestroy:
        return "OnDestroy";
    }

    return "Unknown";
}

enum class ScriptLogLevel : std::uint8_t
{
    Info,
    Warn,
    Error,
};

[[nodiscard]] constexpr std::string_view ToString(
    const ScriptLogLevel level) noexcept
{
    switch (level)
    {
    case ScriptLogLevel::Info:
        return "Info";
    case ScriptLogLevel::Warn:
        return "Warn";
    case ScriptLogLevel::Error:
        return "Error";
    }

    return "Unknown";
}

struct ScriptLifecycleInvocation
{
    ScriptInstanceHandle instance;
    ScriptLifecycleMethod method = ScriptLifecycleMethod::OnCreate;
    double deltaTimeSeconds = 0.0;
};

enum class ScriptUiNamedActionEventType : std::uint8_t
{
    Click = 0,
    Submit,
    TextChanged,
    FocusGained,
    FocusLost,
};

struct ScriptUiNamedActionContext
{
    std::string actionId;
    std::string screenId;
    std::string elementId;
    ScriptUiNamedActionEventType eventType =
        ScriptUiNamedActionEventType::Click;
    std::string text;
};

struct ScriptUiNamedActionInvocation
{
    ScriptInstanceHandle instance;
    std::string methodName;
    ScriptUiNamedActionContext context;
};

/// Verified gameplay action invocation. The method name comes from the
/// SagaScript named-action manifest; actionId is the logical input identity.
struct ScriptNamedActionInvocation
{
    ScriptInstanceHandle instance;
    std::string methodName;
    std::string actionId;
};

using ScriptDiagnostic = SagaShared::Scripting::ScriptDiagnosticPayload;
using ScriptDiagnosticSink = std::function<void(const ScriptDiagnostic&)>;

struct ScriptHostOperationResult
{
    bool succeeded = false;
    std::vector<ScriptDiagnostic> diagnostics;

    [[nodiscard]] bool Succeeded() const noexcept { return succeeded; }
};

struct ScriptPackageLoadResult : ScriptHostOperationResult
{
    ScriptPackageHandle package;
};

struct ScriptInstanceCreateResult : ScriptHostOperationResult
{
    ScriptInstanceHandle instance;
};

struct ScriptEntityCreateResult : ScriptHostOperationResult
{
    ScriptEntityHandle entity;
};

struct ScriptEntityPositionResult : ScriptHostOperationResult
{
    ScriptVector3 position;
};

struct ScriptEntityVector3Result : ScriptHostOperationResult
{
    ScriptVector3 value;
};

struct ScriptEntityRotationResult : ScriptHostOperationResult
{
    ScriptQuaternion rotation;
};

struct ScriptEntityColorResult : ScriptHostOperationResult
{
    ScriptColor color;
};

/// Motion values of a body with a RigidBody.
enum class ScriptPhysicsVector : std::uint8_t
{
    Velocity = 0,        ///< Meters per second.
    AngularVelocity = 1, ///< Radians per second around each world axis.
};

/// How a push is applied to a body with a RigidBody.
enum class ScriptForceMode : std::uint8_t
{
    Force = 0,   ///< Newtons, spread over the next physics step.
    Impulse = 1, ///< Newton-seconds, applied at once; a jump or a hit.
    Torque = 2,  ///< Newton-meters around each world axis, over the next step.
};

/// Closest collider along a ray. A miss is a successful query with hit false.
struct ScriptRaycastResult : ScriptHostOperationResult
{
    bool hit = false;
    ScriptEntityHandle entity;
    ScriptVector3 point;
    ScriptVector3 normal;
    float distance = 0.0F;
};

/// Settings of a simulated body that a script can read and change. Each is
/// a number: 0 or 1 for the yes-or-no ones, layer bits for the layer ones.
enum class ScriptBodySetting : std::uint8_t
{
    GravityScale = 0, ///< 1 for normal gravity, 0 for none, 2 for double.
    Frozen = 1,       ///< 1: the body holds still and moves only with its transform.
    Asleep = 2,       ///< 1: the body rests until something touches or pushes it.
    Layers = 3,       ///< Collision layer bits the body is on.
    CollidesWith = 4, ///< Collision layer bits the body collides with.
    Mass = 5,         ///< Kilograms; read only.
    Grounded = 6,     ///< 1 when something solid is just below the body; read only.
};

struct ScriptBodySettingResult : ScriptHostOperationResult
{
    double value = 0.0;
};

/// Where a walking character ended up and what it bumped into.
struct ScriptCharacterMoveResult : ScriptHostOperationResult
{
    ScriptVector3 position;
    ScriptVector3 groundNormal{0.0F, 1.0F, 0.0F};
    bool grounded = false;
    bool hitWall = false;
    bool hitCeiling = false;
    bool crushed = false;
};

/// Entities an entity touches now, by handle.
struct ScriptEntityListResult : ScriptHostOperationResult
{
    std::vector<ScriptEntityHandle> entities;
};

/// Light on an entity with a DirectionalLight, PointLight or SpotLight.
/// Range applies to point and spot lights, cone angles (full angles, in
/// degrees) to spot lights only.
struct ScriptLight
{
    ScriptColor color;
    float intensity = 1.0F;
    float range = 0.0F;
    float innerConeDegrees = 0.0F;
    float outerConeDegrees = 0.0F;
};

struct ScriptLightResult : ScriptHostOperationResult
{
    ScriptLight light;
};

struct ScriptStateBoolResult : ScriptHostOperationResult
{
    bool value = false;
};

struct ScriptStateInt32Result : ScriptHostOperationResult
{
    std::int32_t value = 0;
};

struct ScriptStateDoubleResult : ScriptHostOperationResult
{
    double value = 0.0;
};

struct ScriptStateStringResult : ScriptHostOperationResult
{
    std::string value;
};

/// Host-verified identity attached to one managed state-port access.
/// The managed callback table remains unchanged; the native host supplies this
/// context from its active instance registry.
struct ScriptStateContext
{
    ScriptInstanceHandle instance;
    ScriptEntityHandle entity;
    std::string behaviorId;
    std::string scriptId;
    std::uint64_t activeInstanceToken = 0;
};

struct ScriptLogEvent
{
    ScriptInstanceHandle instance;
    std::string scriptId;
    ScriptLogLevel level = ScriptLogLevel::Info;
    std::string message;
};

using ScriptLogSink = std::function<void(const ScriptLogEvent&)>;

/// Script query flags are part of the bridge ABI, independent of native component IDs.
enum ScriptComponentMask : int
{
    ScriptTransform = 1,
    ScriptEntityState = 2,
    ScriptTint = 4,
    ScriptDirectionalLight = 8,
    ScriptLocalLight = 16,
    ScriptAllComponents = ScriptTransform | ScriptEntityState | ScriptTint |
                          ScriptDirectionalLight | ScriptLocalLight
};

class ISagaScriptWorld
{
public:
    virtual ~ISagaScriptWorld() = default;

    [[nodiscard]] virtual ScriptEntityCreateResult CreateEntity(
        const std::string& name) = 0;
    /// A copy of a live entity and its children, with the same live state,
    /// next to it under the same parent. Fails for a world that cannot copy.
    [[nodiscard]] virtual ScriptEntityCreateResult CloneEntity(ScriptEntityHandle) { return {}; }
    /// Clone package. One complete batch of equal, consecutive subtrees, or none.
    /// The first root and width identify all nodes before any script starts.
    [[nodiscard]] virtual ScriptEntityCreateResult CloneBatch(
        ScriptEntityHandle, int, bool, int&) { return {}; }

    [[nodiscard]] virtual ScriptHostOperationResult SetPosition(
        ScriptEntityHandle entity,
        ScriptVector3 position) = 0;

    [[nodiscard]] virtual ScriptEntityPositionResult GetPosition(
        ScriptEntityHandle entity) const = 0;

    [[nodiscard]] virtual ScriptEntityCreateResult FindEntity(
        const std::string&) const { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult SetActive(
        ScriptEntityHandle, bool) { return {}; }
    [[nodiscard]] virtual ScriptStateBoolResult GetActive(
        ScriptEntityHandle) const { return {}; }

    // A world that does not support one of these leaves the default, which
    // fails; the host turns the failure into a diagnostic for the script.
    [[nodiscard]] virtual ScriptHostOperationResult SetRotation(
        ScriptEntityHandle, ScriptQuaternion) { return {}; }
    [[nodiscard]] virtual ScriptEntityRotationResult GetRotation(
        ScriptEntityHandle) const { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult SetScale(
        ScriptEntityHandle, ScriptVector3) { return {}; }
    [[nodiscard]] virtual ScriptEntityVector3Result GetScale(
        ScriptEntityHandle) const { return {}; }
    /// Hidden entities keep running; only drawing stops.
    [[nodiscard]] virtual ScriptHostOperationResult SetVisible(
        ScriptEntityHandle, bool) { return {}; }
    [[nodiscard]] virtual ScriptStateBoolResult GetVisible(
        ScriptEntityHandle) const { return {}; }
    /// Read-only effective flags, including ancestors without script bindings.
    [[nodiscard]] virtual ScriptStateBoolResult GetActiveInHierarchy(
        ScriptEntityHandle) const { return {}; }
    [[nodiscard]] virtual ScriptStateBoolResult GetVisibleInHierarchy(
        ScriptEntityHandle) const { return {}; }
    /// Tint multiplied with the entity's material color.
    [[nodiscard]] virtual ScriptHostOperationResult SetColor(
        ScriptEntityHandle, ScriptColor) { return {}; }
    [[nodiscard]] virtual ScriptEntityColorResult GetColor(
        ScriptEntityHandle) const { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult DestroyEntity(
        ScriptEntityHandle) { return {}; }
    /// False once an entity is destroyed; behavior queries skip it. A world
    /// that never destroys entities keeps the default.
    [[nodiscard]] virtual bool Exists(ScriptEntityHandle) const { return true; }
    /// Optional client interaction channel. Offline worlds have no destination.
    [[nodiscard]] virtual bool RequestUse(ScriptEntityHandle) { return false; }
    [[nodiscard]] virtual ScriptEntityHandle Parent(ScriptEntityHandle) const noexcept { return {}; }
    [[nodiscard]] virtual ScriptEntityPositionResult GetWorldPosition(ScriptEntityHandle entity) const
    { return GetPosition(entity); }
    [[nodiscard]] virtual bool HasComponents(ScriptEntityHandle, int) const { return false; }
    [[nodiscard]] virtual std::vector<ScriptEntityHandle> QueryComponents(int) const { return {}; }
    [[nodiscard]] virtual std::vector<ScriptEntityHandle> QueryInChildren(
        ScriptEntityHandle, int, bool) const { return {}; }
    [[nodiscard]] virtual std::vector<ScriptEntityHandle> QueryInParents(
        ScriptEntityHandle, int, bool) const { return {}; }

    // Physics. Each fails for an entity without a simulated body.
    [[nodiscard]] virtual ScriptHostOperationResult SetPhysicsVector(
        ScriptEntityHandle, ScriptPhysicsVector, ScriptVector3) { return {}; }
    [[nodiscard]] virtual ScriptEntityVector3Result GetPhysicsVector(
        ScriptEntityHandle, ScriptPhysicsVector) const { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult ApplyForce(
        ScriptEntityHandle, ScriptForceMode, ScriptVector3) { return {}; }
    /// `direction` need not be unit length; `ignore` may be invalid.
    [[nodiscard]] virtual ScriptRaycastResult Raycast(ScriptVector3 /*origin*/,
        ScriptVector3 /*direction*/, float /*maxDistance*/, ScriptEntityHandle /*ignore*/) const
    { return {}; }
    /// The entities whose collider touches this entity's collider now.
    [[nodiscard]] virtual ScriptEntityListResult Touching(ScriptEntityHandle) const { return {}; }
    /// Walks the entity by `displacement`: it slides along walls, climbs
    /// gentle slopes and stops at the rest, then takes the new position.
    [[nodiscard]] virtual ScriptCharacterMoveResult MoveCharacter(
        ScriptEntityHandle, ScriptVector3 /*displacement*/) { return {}; }
    /// A setting of the entity's body. Fails without a body, for a value out
    /// of range and for the read-only settings.
    [[nodiscard]] virtual ScriptHostOperationResult SetBodySetting(
        ScriptEntityHandle, ScriptBodySetting, double /*value*/) { return {}; }
    [[nodiscard]] virtual ScriptBodySettingResult GetBodySetting(
        ScriptEntityHandle, ScriptBodySetting) const { return {}; }
    /// A force or an impulse at a world point, so the body also turns. Torque
    /// is not a mode here.
    [[nodiscard]] virtual ScriptHostOperationResult ApplyForceAtPoint(ScriptEntityHandle,
        ScriptForceMode, ScriptVector3 /*value*/, ScriptVector3 /*point*/) { return {}; }
    /// Entities whose collider overlaps the sphere, on any of the layers in
    /// `layers`, triggers left out. `ignore` may be invalid.
    [[nodiscard]] virtual ScriptEntityListResult OverlapSphere(ScriptVector3 /*centre*/,
        float /*radius*/, std::uint32_t /*layers*/, ScriptEntityHandle /*ignore*/) const { return {}; }
    /// Raycast that sees only colliders on the layers in `layers`.
    [[nodiscard]] virtual ScriptRaycastResult RaycastLayers(ScriptVector3 origin,
        ScriptVector3 direction, float maxDistance, ScriptEntityHandle ignore,
        std::uint32_t layers) const
    { return layers == ~0U ? Raycast(origin, direction, maxDistance, ignore) : ScriptRaycastResult{}; }

    // Lights. Each fails for an entity without a light.
    [[nodiscard]] virtual ScriptHostOperationResult SetLight(
        ScriptEntityHandle, const ScriptLight&) { return {}; }
    [[nodiscard]] virtual ScriptLightResult GetLight(ScriptEntityHandle) const { return {}; }
};

enum class ScriptLogicalInputState : std::uint8_t
{
    Pressed = 0,
    Held = 1,
    Released = 2,
};

// Disjoint operation codes share the existing (handle, id, operation, bool*) ABI.
enum class ScriptProfileOperation : int
{
    Active, Select, Binding, Rebind, ResetBinding, ResetProfile, BeginCapture, CancelCapture, Status
};

enum class ScriptProfileStatus : int
{
    Unavailable, Ok, Waiting, Cancelled, UnknownBinding, InvalidControl, Conflict,
    InvalidProfile, StorageError, Busy
};

struct ScriptProfileResult
{
    ScriptProfileStatus status = ScriptProfileStatus::Unavailable;
    std::string value;
};

enum class ScriptInputContextOperation : std::uint8_t
{
    Push = 3,
    Pop = 4,
    IsActive = 5,
    // The mouse cursor: locked, it is hidden and held in the window, and the
    // mouse only reports how far it moves. These ignore the context name.
    LockCursor = 6,
    UnlockCursor = 7,
    IsCursorLocked = 8,
};

struct ScriptInputVectorResult : ScriptHostOperationResult
{
    float x = 0.f;
    float y = 0.f;
};

/// Runtime-owned logical input snapshot. Implementations whitelist action ids.
class ISagaScriptInputPort
{
public:
    virtual ~ISagaScriptInputPort() = default;
    virtual ScriptProfileResult Profile(ScriptProfileOperation, const std::string&,
        const std::string&, const std::string&, const std::string&) { return {}; }
    [[nodiscard]] virtual ScriptStateBoolResult Context(
        const ScriptStateContext&, const std::string&, ScriptInputContextOperation) { return {}; }
    [[nodiscard]] virtual ScriptStateBoolResult Query(
        const ScriptStateContext&, const std::string& actionId,
        ScriptLogicalInputState state) const = 0;
    [[nodiscard]] virtual ScriptStateDoubleResult GetValue(
        const ScriptStateContext&, const std::string& actionId) const = 0;
    [[nodiscard]] virtual ScriptInputVectorResult GetVector(
        const ScriptStateContext&, const std::string&) const { return {}; }
    /// The object the player clicked this frame: the one under the cursor,
    /// or under the middle of the view while the cursor is locked. Invalid
    /// when there was no click or it hit nothing with a collider.
    [[nodiscard]] virtual ScriptEntityHandle Clicked() const { return {}; }
};

/// What a script asks of the game's sounds.
enum class ScriptSoundOperation : int
{
    Play = 0,      ///< The event for the player, from no place.
    PlayAt = 1,    ///< The event at an entity, following it while it plays.
    Stop = 2,
    IsPlaying = 3,
};

/// What a script asks of the game's mix (com.saga.audio). Each takes up to
/// eight numbers; the ones not named are not read.
enum class ScriptMixOperation : std::int32_t
{
    PlayMusic = 0,    ///< Event; seconds to fade over from the last music.
    StopMusic = 1,    ///< Seconds to fade out.
    PauseMusic = 2,   ///< 1 pauses it, 0 goes on.
    MusicPlaying = 3, ///< Event, or none for any music. Answers 1 or 0.
    /// Event, maybe an entity; volume, pitch, fade-in seconds, loop (1, 0 or
    /// -1 for the event's own), group (-1 for the event's own) and, above 0,
    /// how far away the entity's sound is heard. Answers the sound.
    Play = 4,
    SetVolume = 5,    ///< Sound; volume, seconds to get there.
    SetPitch = 6,     ///< Sound; pitch.
    FadeOut = 7,      ///< Sound; seconds.
    Pause = 8,        ///< Sound.
    Resume = 9,       ///< Sound.
    SetGroup = 10,    ///< Group (0 effects, 1 music, 2 speech, 3 UI, 4 all); volume, seconds.
    GetGroup = 11,    ///< Group. Answers its volume.
    Duck = 12,        ///< How loud music is under speech, seconds to get there.
    PauseAll = 13,    ///< 1 pauses what plays now, 0 goes on with it.
    // The Microphone package shares the sound port and has its own capability.
    MicEnable = 14,
    MicDisable = 15,
    MicListening = 16,
    MicUnavailable = 17,
    MicLevel = 18,    ///< 0..100.
    MicKeep = 19,     ///< Last N seconds, up to ten.
    MicHasClip = 20,
    MicPlay = 21,     ///< Optional entity, pitch and range in meters.
    MicStop = 22,
    MicClear = 23,
};

/// Optional sound engine supplied by the runtime. Events come from the
/// project's sound banks; ids are never 0, and 0 means nothing played.
class ISagaScriptSoundPort
{
public:
    virtual ~ISagaScriptSoundPort() = default;
    /// Plays an event, at `entity` when it is valid. Returns its play id, or
    /// 0 for an unknown event or when nothing can play.
    [[nodiscard]] virtual std::uint32_t Play(const std::string& event, ScriptEntityHandle entity) = 0;
    /// Stops a sound; false when it had already ended.
    virtual bool Stop(std::uint32_t play) = 0;
    [[nodiscard]] virtual bool IsPlaying(std::uint32_t play) const = 0;
    /// One request to the mix; `result` is 1 or 0 for whether it did
    /// something, unless the operation answers a value. False for a request
    /// that makes no sense.
    virtual bool Mix(ScriptMixOperation, ScriptEntityHandle, std::uint32_t /*play*/, const std::string& /*event*/,
                     const std::array<float, 8>& /*values*/, double& result)
    {
        result = 0.0;
        return true;
    }
};

/// What a script asks of an object's animation. The first five serve sprites
/// and characters, the others characters only.
enum class ScriptAnimationOperation : std::int32_t
{
    Play = 0,
    Stop = 1,
    IsPlaying = 2,
    Frame = 3,
    TakeEvent = 4,
    Keep = 5,       ///< Clip, speed: plays it until another is kept.
    Once = 6,       ///< Clip, speed: plays it once over what is kept.
    Pause = 7,
    Resume = 8,
    Pace = 9,       ///< How fast everything runs, from 0 to 10.
    NextChange = 10, ///< Seconds the change asked for next takes, from 0 to 5.
    Ended = 11,     ///< Clip: 1 once each time it came to its end.
    Progress = 12,  ///< How much of what shows is over, in kProgressParts.
};

/// Optional sprite animations supplied by the runtime: scripts play the
/// clips of an object's SpriteAnimation. Without it nothing plays, quietly.
class ISagaScriptAnimationPort
{
public:
    virtual ~ISagaScriptAnimationPort() = default;
    /// Plays the object's clip `clip` at `speed` (1 plays it as made). A clip
    /// that does not loop plays once, then the animation chooses its clip
    /// again. Playing the clip that already plays only changes its speed.
    /// False for an object without such a clip.
    virtual bool Play(ScriptEntityHandle entity, const std::string& clip, double speed) = 0;
    /// Gives the choice of clip back to the animation itself.
    virtual bool Stop(ScriptEntityHandle entity) = 0;
    /// Whether `clip` is the clip that shows now.
    [[nodiscard]] virtual bool IsPlaying(ScriptEntityHandle entity, const std::string& clip) const = 0;
    /// The frame of the clip that shows now, from 1; 0 before one shows.
    [[nodiscard]] virtual int Frame(ScriptEntityHandle entity) const = 0;
    /// True once each time the animation showed a frame with the event `name`.
    virtual bool TakeEvent(ScriptEntityHandle entity, const std::string& name) = 0;

    /// Answer of Character for an object without a character or such a clip.
    static constexpr int kNoSuchClip = -1;
    static constexpr int kProgressParts = 1000000;
    /// The operations from Keep on, for the object's character. `result` is 1
    /// or 0 for whether it did something, unless the operation answers a
    /// number. False for a request that makes no sense.
    virtual bool Character(ScriptAnimationOperation, ScriptEntityHandle, const std::string& /*clip*/,
                           double /*value*/, int& result)
    {
        result = 0;
        return true;
    }
};

/// What a script asks of the game's camera (com.saga.camera). Each takes up to
/// four numbers; the ones not named are not read.
enum class ScriptCameraOperation : std::int32_t
{
    Follow = 0,      ///< Entity to follow from where the camera stands now.
    ThirdPerson = 1, ///< Entity; meters behind, meters above, yaw in degrees.
    FirstPerson = 2, ///< Entity; unused, eye height in meters, yaw in degrees.
    Stop = 3,        ///< Leaves the camera where it is.
    Shake = 4,       ///< Strength from 0 to 1, seconds.
    Zoom = 5,        ///< How many times closer, seconds to get there.
    LookAt = 6,      ///< Entity; seconds.
    Turn = 7,        ///< Degrees around, degrees up.
    Set = 8,         ///< ScriptCameraSetting, one or two values.
    Read = 9,        ///< Changes nothing.
    Keep = 10,       ///< Entity; 1 to keep it in view while following, 0 to let go.
};

/// The camera's finer settings; matches the managed CameraSetting.
enum class ScriptCameraSetting : std::int32_t
{
    Smoothing = 0,       ///< Seconds the camera takes to catch up.
    DeadZone = 1,        ///< Meters the target may move before it follows.
    FieldOfView = 2,     ///< Degrees up and down; 0 for the scene's own.
    PitchLimits = 3,     ///< Lowest and highest tilt in degrees.
    Collision = 4,       ///< 0 lets a third person camera pass through walls.
    CollisionLayers = 5, ///< Low and high 16 bits of the layers that stop it.
    BoundsX = 6,         ///< Lowest and highest x the camera goes to, or a 2D one shows.
    BoundsY = 7,         ///< The same for y.
    BoundsZ = 8,         ///< The same for z; a 2D camera has none.
    NoBounds = 9,        ///< Back to the scene's own bounds.
    Framing = 10,        ///< Share of the view left free at each side, most times further out.
};

/// Optional camera control supplied by a runtime that draws. Without it
/// every request is accepted and nothing moves, as on a headless server.
class ISagaScriptCameraPort
{
public:
    virtual ~ISagaScriptCameraPort() = default;
    /// Takes one request. `result` gets the yaw, the pitch, the way of
    /// following (0 none, 1 follow, 2 third person, 3 first person) and the
    /// zoom after it. False for a request that makes no sense.
    virtual bool Command(ScriptCameraOperation operation, ScriptEntityHandle entity,
        const std::array<float, 4>& values, std::array<float, 4>& result) = 0;
};

/// Clock commands from com.saga.time. Keep in step with ClockOperation in C#.
enum class ScriptClockOperation : int { Speed, RealSeconds, SetSpeed, Resume, Freeze };
/// What a script asks of the game's graphics (com.saga.graphics). Each takes
/// up to four numbers; the ones not named are not read.
enum class ScriptGraphicsOperation : std::int32_t
{
    Apply = 0,        ///< A look; seconds. Replaces the last one.
    Change = 1,       ///< A look; seconds. Changes only what it names.
    Clear = 2,        ///< Seconds. Back to the scene's own look.
    AddVolume = 3,    ///< Entity, a look; meters it blends over, priority, weight. Answers its number.
    WeighVolume = 4,  ///< Volume; weight. Answers 1 or 0.
    RemoveVolume = 5, ///< Volume. Answers 1 or 0.
    Focus = 6,        ///< Entity or none; f-stop, seconds, meters without an entity.
    StopFocus = 7,    ///< Seconds. Answers 1 or 0.
    SetPlayer = 8,    ///< ScriptPlayerGraphics, value.
    GetPlayer = 9,    ///< ScriptPlayerGraphics. Answers its value.
    Emission = 10,    ///< Entity; red, green, blue, each times the strength, seconds.
    Surface = 11,     ///< Entity; ScriptSurfacePart, its value, seconds.
    ClearSurface = 12, ///< Entity; ScriptSurfacePart or -1 for all, seconds. Back to the material's own.
    LampShadows = 13, ///< Entity; 1 to cast shadows, 0 not to.
    /// Entity or none, an emitter; offset or place (3), 1 to stay there.
    /// The volume is the object whose picture it has, or 0. Answers its number.
    Emit = 14,
    StopEmitting = 15, ///< Entity, or its number as the volume; 1 for at once. Answers 1 or 0.
    /// Entity or none, a decal; place (3), 1 for under the entity. The volume
    /// is the object whose picture it has, or 0. Answers its number.
    PlaceDecal = 16,
    RemoveDecal = 17, ///< Its number as the volume, or 0 for all; seconds. Answers 1 or 0.
    AddLightArea = 18, ///< Entity; 0 for reflections or 1 for indirect light, meters it blends over. Answers its number.
    RemoveLightArea = 19, ///< Entity, or its number as the volume. Answers 1 or 0.
    RefreshLight = 20, ///< Draws the reflections and indirect light again now.
    RefreshLightEvery = 21, ///< Seconds between drawings, 0 for only when the light changes.
    // Webcam has a separate capability. Frames stay inside the runtime.
    WebcamEnable = 22,
    WebcamDisable = 23,
    WebcamReady = 24,
    WebcamUnavailable = 25,
    WebcamBrightness = 26,
    WebcamMotion = 27,
    WebcamLeft = 28,
    WebcamRight = 29,
    WebcamShow = 30,
    WebcamHide = 31,
    WebcamMirror = 32,
    // Slot zero reads the main window. Positive slots belong to this scene.
    WindowOpen = 33,
    WindowClose = 34,
    WindowIsOpen = 35,
    WindowReady = 36,
    WindowCamera = 37,
    WindowMove = 38,
    WindowResize = 39,
    WindowBorderless = 40,
    WindowOpacity = 41,
    WindowX = 42,
    WindowY = 43,
    WindowWidth = 44,
    WindowHeight = 45,
    WindowHasPosition = 46,
    WindowFocused = 47,
    WindowIsBorderless = 48,
    WindowGetOpacity = 49,
    WindowAvailable = 50,
};

/// A part of an object's surface; matches the managed SurfacePart.
enum class ScriptSurfacePart : std::int32_t
{
    Emission = 0,
    Metallic = 1,
    Roughness = 2,
    ClearCoat = 3,
    ClearCoatRoughness = 4,
};

/// The numbers of a look, in order; colors take three. Matches the managed
/// LookSetting. Each comes with a weight from 0, not asked for, to 1.
enum class ScriptLookSetting : std::int32_t
{
    SkyTop = 0,
    SkyHorizon = 3,
    SkyGround = 6,
    SunSize = 9,        ///< Degrees across.
    SunBrightness = 10,
    AmbientSky = 11,
    AmbientGround = 14,
    AmbientStrength = 17,
    FogColor = 18,      ///< The sky's horizon when not asked for.
    FogDensity = 21,
    FogHeightFalloff = 22,
    FogHeight = 23,
    FogStart = 24,
    FogMaxOpacity = 25,
    FogSunGlow = 26,
    ExposureAutomatic = 27,
    ExposureCompensation = 28, ///< Stops on top of the scene's own.
    ExposureDarkest = 29,
    ExposureBrightest = 30,
    ExposureToDark = 31,
    ExposureToBright = 32,
    Temperature = 33,
    Tint = 34,
    Saturation = 35,
    Contrast = 36,
    Highlights = 37,
    Shadows = 40,
    Midtones = 43,
    Bloom = 46,
    Vignette = 47,
    Grain = 48,
    ColorFringe = 49,
    FocusDistance = 50,
    FocusFStop = 51,
    MotionBlur = 52,
};
inline constexpr std::size_t kScriptLookSettings = 53;

/// The numbers of a particle emitter, in order; the managed ParticleEmitter
/// writes them.
enum class ScriptEmitterSetting : std::int32_t
{
    Direction = 0,
    Spread = 3, ///< Degrees from the direction.
    Rate = 4,
    Lifetime = 5,
    Variance = 6,
    Duration = 7,
    MaxParticles = 8,
    Speed = 9,
    Drag = 10,
    Acceleration = 11,
    StartSize = 14,
    EndSize = 15,
    StartColor = 16, ///< Four each, with how much they cover.
    EndColor = 20,
    Additive = 24,
    Lit = 25,
};
inline constexpr std::size_t kScriptEmitterSettings = 26;

/// The numbers of a decal, in order; the managed Decal writes them.
enum class ScriptDecalSetting : std::int32_t
{
    Normal = 0, ///< Of the surface it lies on.
    Width = 3,
    Height = 4,
    Depth = 5,
    Turn = 6, ///< Degrees on the surface.
    Color = 7, ///< Four, with how much it covers.
    Roughness = 11, ///< Negative for the surface's own, as the next.
    Metallic = 12,
    Seconds = 13,
    FadeSeconds = 14,
};
inline constexpr std::size_t kScriptDecalSettings = 15;

/// How many values an operation takes, besides its four numbers.
[[nodiscard]] constexpr std::size_t ScriptGraphicsValues(const ScriptGraphicsOperation operation) noexcept
{
    switch (operation)
    {
    case ScriptGraphicsOperation::Apply:
    case ScriptGraphicsOperation::Change:
    case ScriptGraphicsOperation::AddVolume: return kScriptLookSettings;
    case ScriptGraphicsOperation::Emit: return kScriptEmitterSettings;
    case ScriptGraphicsOperation::PlaceDecal: return kScriptDecalSettings;
    default: return 0;
    }
}

/// The player's own graphics settings; matches the managed PlayerGraphics.
enum class ScriptPlayerGraphics : std::int32_t
{
    Quality = 0,     ///< 0 low to 3 ultra.
    RenderScale = 1, ///< 50 to 100 percent.
    VSync = 2,
    Fullscreen = 3,
    Recommended = 4, ///< The quality this computer is best at; only read.
};

struct ScriptGraphicsRequest
{
    ScriptGraphicsOperation operation{};
    ScriptEntityHandle entity{};
    std::int32_t volume = 0;
    std::array<float, 4> numbers{};
    /// As many as ScriptGraphicsValues says; only looks have weights.
    std::span<const float> values;
    std::span<const float> weights;
    /// Where the entity of a new emitter or decal is in the world.
    ScriptVector3 position{};
};

/// Optional graphics control supplied by a runtime that draws. Without it
/// every request is accepted and nothing changes, as on a headless server.
class ISagaScriptGraphicsPort
{
public:
    virtual ~ISagaScriptGraphicsPort() = default;
    /// Takes one request. False for one that makes no sense.
    virtual bool Command(const ScriptGraphicsRequest& request, std::array<float, 4>& result) = 0;
};

/// What com.saga.subscene asks. Keep in step with SubsceneOperation in C#.
enum class ScriptSubsceneOperation : int
{
    Inside = 0,   ///< Answers the id of the scene this game plays as, or 0 for a game of its own.
    Open = 1,     ///< Scene name, and the id of an open scene it takes the place of. Answers its id.
    Close = 2,
    IsOpen = 3,   ///< Answers 1 or 0.
    SetSpeed = 4, ///< Times normal, 0 to 4; 0 stands still.
};

/// Optional scenes that play inside the running one.
class ISagaScriptSubscenePort
{
public:
    virtual ~ISagaScriptSubscenePort() = default;
    /// Takes one request. False for one it refuses; it says why itself.
    virtual bool Command(ScriptSubsceneOperation operation, std::int64_t id, const std::string& scene,
                         double value, double& result) = 0;
};

/// Generic runtime control requests, intentionally free of game-specific policy.
class ISagaScriptRuntimePort
{
public:
    virtual ~ISagaScriptRuntimePort() = default;
    virtual bool Clock(ScriptClockOperation, double, double&) { return false; }
    [[nodiscard]] virtual ScriptHostOperationResult RequestExit(
        const ScriptStateContext&) = 0;
    /// Asks to switch the game to another scene, by scene id or by the scene
    /// file's name. The port decides when; it reports a scene it refuses.
    [[nodiscard]] virtual ScriptHostOperationResult LoadScene(
        const ScriptStateContext&, const std::string&) { return {}; }
};

/// How this process takes part in a multiplayer game.
enum class ScriptNetRole : int
{
    Offline = 0, ///< Single player; every behavior runs here.
    Server = 1,  ///< Runs the rules and the objects no player owns.
    Client = 2,  ///< One player; runs the objects that player owns.
};

/// Player id 0 is the server, or nobody when it owns an object.
inline constexpr std::uint32_t kScriptServerPlayer = 0;
/// Send to every player at once.
inline constexpr std::uint32_t kScriptEveryPlayer = 0xFFFFFFFEu;

enum class ScriptNetEventKind : int
{
    PlayerJoined = 1,
    PlayerLeft = 2,
    Message = 3,
};

/// One thing that happened on the network since the scripts last asked.
struct ScriptNetEvent
{
    ScriptNetEventKind kind = ScriptNetEventKind::Message;
    std::uint32_t player = 0;   ///< Who joined or left, or who sent the message.
    std::uint16_t channel = 0;  ///< Message only.
    bool reliable = true;       ///< Message only.
    std::vector<std::uint8_t> bytes; ///< Message only.
};

/// The behavior a message comes from, so the host can say what each part of
/// a game costs to send. Both are empty when the sender is not known.
struct ScriptNetSender
{
    ScriptEntityHandle entity;  ///< The behavior's object.
    std::string_view behavior;  ///< The behavior's class id.
};

/// Optional multiplayer port supplied by the runtime. Offline Play passes
/// none, and scripts see a single player game. Messages are bytes on a
/// channel; the managed side builds remote calls and synced values on them.
class ISagaScriptNetPort
{
public:
    virtual ~ISagaScriptNetPort() = default;
    [[nodiscard]] virtual ScriptNetRole NetRole() const noexcept = 0;
    /// This process's player id; 0 on the server and before joining.
    [[nodiscard]] virtual std::uint32_t LocalPlayerId() const noexcept = 0;
    [[nodiscard]] virtual std::vector<std::uint32_t> PlayerIds() const = 0;
    /// Empty when no such player is in the game.
    [[nodiscard]] virtual std::string PlayerName(std::uint32_t player) const = 0;
    [[nodiscard]] virtual std::uint32_t OwnerOf(ScriptEntityHandle entity) const = 0;
    /// Server only. Hands an object to a player (0 takes it back). Fails on
    /// players and for objects made while playing.
    [[nodiscard]] virtual bool SetOwner(ScriptEntityHandle entity, std::uint32_t player) = 0;
    /// A player can send only to the server (0); the server to one player or
    /// kScriptEveryPlayer.
    [[nodiscard]] virtual bool SendBytes(std::uint32_t to, std::uint16_t channel,
        std::span<const std::uint8_t> bytes, bool reliable) = 0;
    /// SendBytes, naming the behavior that sends it. A host that measures
    /// what each behavior sends overrides this; by default the sender is
    /// not used.
    [[nodiscard]] virtual bool SendBytesFrom(const ScriptNetSender& sender, std::uint32_t to,
        std::uint16_t channel, std::span<const std::uint8_t> bytes, bool reliable)
    {
        (void)sender;
        return SendBytes(to, channel, bytes, reliable);
    }
    /// Takes the oldest event; false when there is none.
    [[nodiscard]] virtual bool NextEvent(ScriptNetEvent& event) = 0;
    /// Round trip to the server in milliseconds, or to a player on the server.
    [[nodiscard]] virtual float RoundTripMs(std::uint32_t player) const = 0;
};

/// Optional typed state port supplied by a host application. Implementations
/// remain responsible for whitelisting keys and operations.
class ISagaScriptStatePort
{
public:
    virtual ~ISagaScriptStatePort() = default;

    [[nodiscard]] virtual ScriptStateBoolResult GetBool(
        const std::string& key) const = 0;
    [[nodiscard]] virtual ScriptStateInt32Result AddInt32(
        const std::string& key,
        std::int32_t delta) = 0;
    [[nodiscard]] virtual ScriptHostOperationResult SetBool(
        const std::string& key,
        bool value) = 0;
    [[nodiscard]] virtual ScriptHostOperationResult SetString(
        const std::string& key,
        const std::string& value) = 0;

    [[nodiscard]] virtual ScriptStateInt32Result GetInt32(
        const std::string&) const { return {}; }
    [[nodiscard]] virtual ScriptStateDoubleResult GetDouble(
        const std::string&) const { return {}; }
    [[nodiscard]] virtual ScriptStateStringResult GetString(
        const std::string&) const { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult SetInt32(
        const std::string&, std::int32_t) { return {}; }
    [[nodiscard]] virtual ScriptHostOperationResult SetDouble(
        const std::string&, double) { return {}; }

    [[nodiscard]] virtual ScriptStateBoolResult GetBool(
        const ScriptStateContext&, const std::string& key) const
    {
        return GetBool(key);
    }
    [[nodiscard]] virtual ScriptStateInt32Result AddInt32(
        const ScriptStateContext&, const std::string& key, std::int32_t delta)
    {
        return AddInt32(key, delta);
    }
    [[nodiscard]] virtual ScriptHostOperationResult SetBool(
        const ScriptStateContext&, const std::string& key, bool value)
    {
        return SetBool(key, value);
    }
    [[nodiscard]] virtual ScriptHostOperationResult SetString(
        const ScriptStateContext&, const std::string& key, const std::string& value)
    {
        return SetString(key, value);
    }
    [[nodiscard]] virtual ScriptStateInt32Result GetInt32(
        const ScriptStateContext&, const std::string& key) const
    {
        return GetInt32(key);
    }
    [[nodiscard]] virtual ScriptStateDoubleResult GetDouble(
        const ScriptStateContext&, const std::string& key) const
    {
        return GetDouble(key);
    }
    [[nodiscard]] virtual ScriptStateStringResult GetString(
        const ScriptStateContext&, const std::string& key) const
    {
        return GetString(key);
    }
    [[nodiscard]] virtual ScriptHostOperationResult SetInt32(
        const ScriptStateContext&, const std::string& key, std::int32_t value)
    {
        return SetInt32(key, value);
    }
    [[nodiscard]] virtual ScriptHostOperationResult SetDouble(
        const ScriptStateContext&, const std::string& key, double value)
    {
        return SetDouble(key, value);
    }

    virtual void OnInstanceActivated(const ScriptStateContext&) {}
    virtual void OnInstanceDeactivated(const ScriptStateContext&) {}
};

class ISagaScriptHost
{
public:
    virtual ~ISagaScriptHost() = default;

    [[nodiscard]] virtual ScriptPackageLoadResult LoadPackage(
        const ScriptPackageLoadRequest& request) = 0;

    [[nodiscard]] virtual ScriptPackageLoadResult LoadVerifiedGeneration(
        const VerifiedScriptGenerationLoadRequest& request);

    [[nodiscard]] virtual ScriptInstanceCreateResult CreateInstance(
        ScriptPackageHandle package,
        const ScriptClassId& classId) = 0;

    [[nodiscard]] virtual ScriptInstanceCreateResult CreateInstance(
        const ScriptInstanceCreateRequest& request)
    {
        return CreateInstance(request.package, request.classId);
    }

    [[nodiscard]] virtual ScriptHostOperationResult InvokeLifecycle(
        const ScriptLifecycleInvocation& invocation) = 0;

    /// Calls OnUpdate on each instance in order and stops at the first one that
    /// fails. A host may make all the calls in one crossing into its runtime;
    /// the default calls InvokeLifecycle once per instance.
    [[nodiscard]] virtual ScriptHostOperationResult UpdateInstances(
        std::span<const ScriptInstanceHandle> instances,
        double deltaTimeSeconds);

    [[nodiscard]] virtual ScriptHostOperationResult InvokeUiNamedAction(
        const ScriptUiNamedActionInvocation& invocation);

    [[nodiscard]] virtual ScriptHostOperationResult InvokeNamedAction(
        const ScriptNamedActionInvocation& invocation);
};

namespace ScriptHostDiagnostics
{

inline constexpr const char* InvalidPackageHandle =
    "Script.Host.InvalidPackageHandle";
inline constexpr const char* InvalidInstanceHandle =
    "Script.Host.InvalidInstanceHandle";
inline constexpr const char* InvalidClassId =
    "Script.Host.InvalidClassId";
inline constexpr const char* ClassMissing =
    "Script.Host.ClassMissing";
inline constexpr const char* LifecycleFailed =
    "Script.Host.LifecycleFailed";
inline constexpr const char* ManifestMissing =
    "Script.Host.ManifestMissing";
inline constexpr const char* ManifestInvalid =
    "Script.Host.ManifestInvalid";
inline constexpr const char* ArtifactMissing =
    "Script.Host.ArtifactMissing";
inline constexpr const char* InvalidArtifactPath =
    "Script.Host.InvalidArtifactPath";
inline constexpr const char* PackageDestinationMismatch =
    "Script.Host.PackageDestinationMismatch";
inline constexpr const char* UnsupportedTargetFramework =
    "Script.Host.UnsupportedTargetFramework";
inline constexpr const char* InvalidArtifactHash =
    "Script.Host.InvalidArtifactHash";
inline constexpr const char* ArtifactHashMismatch =
    "Script.Host.ArtifactHashMismatch";
inline constexpr const char* InvalidAuthority =
    "Script.Host.InvalidAuthority";
inline constexpr const char* InvalidCapabilityMetadata =
    "Script.Host.InvalidCapabilityMetadata";
inline constexpr const char* CapabilityManifestMissing =
    "Script.Host.CapabilityManifestMissing";
inline constexpr const char* CapabilityManifestInvalid =
    "Script.Host.CapabilityManifestInvalid";
inline constexpr const char* CapabilityManifestMismatch =
    "Script.Host.CapabilityManifestMismatch";
inline constexpr const char* BehaviorManifestMismatch =
    "Script.Host.BehaviorManifestMismatch";
inline constexpr const char* NamedActionManifestMismatch =
    "Script.Host.NamedActionManifestMismatch";
inline constexpr const char* ReferenceIdentityMismatch =
    "Script.Host.ReferenceIdentityMismatch";
inline constexpr const char* RuntimeBridgeMismatch =
    "Script.Host.RuntimeBridgeMismatch";
inline constexpr const char* CapabilityGrantMissing =
    "Script.Host.CapabilityGrantMissing";
inline constexpr const char* CapabilityGrantUnexpected =
    "Script.Host.CapabilityGrantUnexpected";
inline constexpr const char* RuntimeConfigMissing =
    "Script.Host.RuntimeConfigMissing";
inline constexpr const char* RuntimeConfigInvalid =
    "Script.Host.RuntimeConfigInvalid";
inline constexpr const char* InstanceCreationFailed =
    "Script.Host.InstanceCreationFailed";
inline constexpr const char* ScriptCapabilityDenied =
    "Script.Host.ScriptCapabilityDenied";
inline constexpr const char* InvalidEntityHandle =
    "Script.Host.InvalidEntityHandle";
inline constexpr const char* ScriptWorldUnavailable =
    "Script.Host.ScriptWorldUnavailable";
inline constexpr const char* ScriptStatePortUnavailable =
    "Script.Host.ScriptStatePortUnavailable";
inline constexpr const char* UiNamedActionUnsupported =
    "Script.Host.UiNamedActionUnsupported";
inline constexpr const char* UiNamedActionMethodMissing =
    "Script.Host.UiNamedActionMethodMissing";
inline constexpr const char* UiNamedActionInvalidSignature =
    "Script.Host.UiNamedActionInvalidSignature";
inline constexpr const char* UiNamedActionReturnedFalse =
    "Script.Host.UiNamedActionReturnedFalse";
inline constexpr const char* NamedActionUnsupported =
    "Script.Host.NamedActionUnsupported";
inline constexpr const char* NamedActionMethodMissing =
    "Script.Host.NamedActionMethodMissing";
inline constexpr const char* NamedActionInvalidContract =
    "Script.Host.NamedActionInvalidContract";
inline constexpr const char* Int32BinaryMethodMissing =
    "Script.Host.Int32BinaryMethodMissing";
inline constexpr const char* Int32BinaryMethodInvalidSignature =
    "Script.Host.Int32BinaryMethodInvalidSignature";

} // namespace ScriptHostDiagnostics

inline ScriptHostOperationResult ISagaScriptHost::InvokeUiNamedAction(
    const ScriptUiNamedActionInvocation& invocation)
{
    ScriptHostOperationResult result;
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity =
        SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category =
        SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source =
        SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value =
        ScriptHostDiagnostics::UiNamedActionUnsupported;
    diagnostic.diagnostic.title = "UI named action unsupported";
    diagnostic.diagnostic.message =
        "SagaScript host does not support UI named action invocation.";
    diagnostic.metadata["instanceHandle"] =
        std::to_string(invocation.instance.value);
    diagnostic.metadata["methodName"] = invocation.methodName;
    diagnostic.metadata["actionId"] = invocation.context.actionId;
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}

inline ScriptHostOperationResult ISagaScriptHost::UpdateInstances(
    const std::span<const ScriptInstanceHandle> instances,
    const double deltaTimeSeconds)
{
    for (const auto instance : instances)
    {
        auto result = InvokeLifecycle(
            {instance, ScriptLifecycleMethod::OnUpdate, deltaTimeSeconds});
        if (!result.Succeeded())
        {
            return result;
        }
    }
    ScriptHostOperationResult result;
    result.succeeded = true;
    return result;
}

inline ScriptPackageLoadResult ISagaScriptHost::LoadVerifiedGeneration(
    const VerifiedScriptGenerationLoadRequest&)
{
    ScriptPackageLoadResult result;
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity = SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category = SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source = SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value = ScriptHostDiagnostics::ManifestInvalid;
    diagnostic.diagnostic.title = "Verified script generation unsupported";
    diagnostic.diagnostic.message = "SagaScript host does not consume verified worker generations.";
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}

inline ScriptHostOperationResult ISagaScriptHost::InvokeNamedAction(
    const ScriptNamedActionInvocation& invocation)
{
    ScriptHostOperationResult result;
    ScriptDiagnostic diagnostic;
    diagnostic.diagnostic.severity = SagaShared::Diagnostics::DiagnosticSeverity::Error;
    diagnostic.diagnostic.category = SagaShared::Diagnostics::DiagnosticCategory::Script;
    diagnostic.diagnostic.source = SagaShared::Diagnostics::DiagnosticSource::Runtime;
    diagnostic.diagnostic.code.value = ScriptHostDiagnostics::NamedActionUnsupported;
    diagnostic.diagnostic.title = "Named action unsupported";
    diagnostic.diagnostic.message = "SagaScript host does not support gameplay named action invocation.";
    diagnostic.metadata["instanceHandle"] = std::to_string(invocation.instance.value);
    diagnostic.metadata["methodName"] = invocation.methodName;
    diagnostic.metadata["actionId"] = invocation.actionId;
    result.diagnostics.push_back(std::move(diagnostic));
    return result;
}

} // namespace SagaEngine::Scripting
