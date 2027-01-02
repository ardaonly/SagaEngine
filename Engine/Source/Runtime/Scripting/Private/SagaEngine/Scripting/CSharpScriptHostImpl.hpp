// SPDX-License-Identifier: MPL-2.0
/// @file CSharpScriptHostImpl.hpp
/// @brief Private state and implementation declarations for CSharpScriptHost.

#pragma once

#include <SagaEngine/Scripting/CSharpScriptHost.hpp>
#include <SagaEngine/Replay/Ghost.h>
#include <SagaEngine/Scripting/OperationAdmission.hpp>
#include <array>
#include <coreclr_delegates.h>
#include <cstdint>
#include <filesystem>
#include <hostfxr.h>
#include <mutex>
#include <nlohmann/json_fwd.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace SagaEngine::Scripting
{

inline constexpr std::string_view kArtifactsManifestFileName = "script_artifacts.json";
inline constexpr std::string_view kBridgeTypeName =
    "SagaEngine.Scripting.RuntimeBridge.NativeBridge, SagaScript.RuntimeBridge";
inline constexpr std::size_t kBridgeErrorBufferSize = 2048;
inline constexpr std::int32_t kNativeCallbackTableVersion = 27;
inline constexpr std::string_view kCapabilityCreateEntity = "Gameplay.World.CreateEntity";
inline constexpr std::string_view kCapabilityTransformRead = "Gameplay.Transform.Read";
inline constexpr std::string_view kCapabilityTransformWrite = "Gameplay.Transform.Write";
inline constexpr std::string_view kCapabilityTransformReadWrite = "World.Transform.ReadWrite";
inline constexpr std::string_view kCapabilityStatePort = "Gameplay.State.ReadWrite";
inline constexpr std::string_view kCapabilityConfiguration = "Gameplay.Configuration.Read";
inline constexpr std::string_view kCapabilityInput = "Gameplay.Input.Read";
inline constexpr std::string_view kCapabilityEntityLookup = "Gameplay.World.FindEntity";
inline constexpr std::string_view kCapabilityEntityActive = "Gameplay.Entity.Active";
inline constexpr std::string_view kCapabilityRuntimeExit = "Runtime.Exit";
inline constexpr std::string_view kCapabilityClock = "Runtime.Time";
inline constexpr std::string_view kCapabilityAppearance = "World.Appearance.ReadWrite";
inline constexpr std::string_view kCapabilityDestroyEntity = "Gameplay.World.DestroyEntity";
inline constexpr std::string_view kCapabilityLoadScene = "Gameplay.World.LoadScene";
inline constexpr std::string_view kCapabilityInteraction = "Gameplay.Interaction.Request";
inline constexpr std::string_view kCapabilityPhysics = "World.Physics.ReadWrite";
inline constexpr std::string_view kCapabilitySound = "World.Audio.Play";
inline constexpr std::string_view kCapabilityCamera = "World.Camera.Control";
inline constexpr std::string_view kCapabilityMix = "World.Audio.Mix";
inline constexpr std::string_view kCapabilityGraphics = "World.Graphics.Control";
inline constexpr std::string_view kCapabilitySubscene = "World.Subscene.Control";

/// Four-float entity properties reached through one callback pair.
enum class EntityVectorProperty : int
{
    Rotation = 1, ///< Unit quaternion x, y, z, w.
    Scale = 2,    ///< x, y, z; w unused.
    Color = 3,    ///< r, g, b, a.
    Velocity = 4,        ///< m/s x, y, z; w unused.
    AngularVelocity = 5, ///< rad/s around x, y, z; w unused.
    Force = 6,           ///< Write only: newtons over the next step.
    Impulse = 7,         ///< Write only: newton-seconds at once.
    Torque = 8,          ///< Write only: newton-meters over the next step.
    LightColor = 9,      ///< r, g, b, intensity.
    LightShape = 10,     ///< range, inner cone degrees, outer cone degrees; w unused.
};
inline const SagaShared::Api::SagaOperationId kGetPositionOperation{
    "com.saga.gameplay.foundation/gameplay.highlevel/GameObject.TryGetPosition"};
inline const SagaShared::Api::SagaOperationId kSetPositionOperation{
    "com.saga.gameplay.foundation/gameplay.highlevel/GameObject.TrySetPosition"};

enum class BridgeStatus : int
{
    Ok = 0,
    InvalidArgument = 1,
    AssemblyLoadFailed = 2,
    ClassMissing = 3,
    ClassInvalid = 4,
    InstanceCreationFailed = 5,
    LifecycleMethodMissing = 6,
    LifecycleFailed = 7,
    ManagedException = 8,
    UiNamedActionMethodMissing = 9,
    UiNamedActionInvalidSignature = 10,
    UiNamedActionReturnedFalse = 11,
    Int32BinaryMethodMissing = 12,
    Int32BinaryInvalidSignature = 13,
    NamedActionMethodMissing = 14,
    NamedActionInvalidContract = 15,
};

enum class NativeCallbackStatus : int
{
    Ok = 0,
    InvalidArgument = 1,
    CapabilityDenied = 2,
    WorldUnavailable = 3,
    InvalidEntity = 4,
    OperationFailed = 5,
};

using NativeLogCallbackFn = int (*)(std::int64_t, int, const char*);
using NativeCreateEntityCallbackFn = int (*)(std::int64_t, const char*, std::int64_t*);
using NativeSetPositionCallbackFn = int (*)(std::int64_t, std::int64_t, float, float, float);
using NativeGetPositionCallbackFn = int (*)(std::int64_t, std::int64_t, float*, float*, float*);
using NativeGetStateBoolCallbackFn = int (*)(std::int64_t, const char*, int*);
using NativeAddStateInt32CallbackFn = int (*)(std::int64_t,
                                              const char*,
                                              std::int32_t,
                                              std::int32_t*);
using NativeSetStateBoolCallbackFn = int (*)(std::int64_t, const char*, int);
using NativeSetStateStringCallbackFn = int (*)(std::int64_t, const char*, const char*);
using NativeStatePortAvailableCallbackFn = int (*)(std::int64_t);
using NativeGetInt32CallbackFn = int (*)(std::int64_t, const char*, std::int32_t*);
using NativeGetDoubleCallbackFn = int (*)(std::int64_t, const char*, double*);
using NativeGetStringCallbackFn = int (*)(std::int64_t, const char*, char*, int);
using NativeQueryInputCallbackFn = int (*)(std::int64_t, const char*, int, int*);
using NativeFindEntityCallbackFn = int (*)(std::int64_t, const char*, std::int64_t*);
using NativeSetEntityActiveCallbackFn = int (*)(std::int64_t, std::int64_t, int);
using NativeGetEntityActiveCallbackFn = int (*)(std::int64_t, std::int64_t, int*);
using NativeSetStateInt32CallbackFn = int (*)(std::int64_t, const char*, std::int32_t);
using NativeSetStateDoubleCallbackFn = int (*)(std::int64_t, const char*, double);
using NativeRequestExitCallbackFn = int (*)(std::int64_t);
using NativeSetEntityVectorCallbackFn =
    int (*)(std::int64_t, std::int64_t, int, float, float, float, float);
using NativeGetEntityVectorCallbackFn = int (*)(std::int64_t, std::int64_t, int, float*);
using NativeDestroyEntityCallbackFn = int (*)(std::int64_t, std::int64_t);
/// Writes up to capacity entity handles and the total count of matching objects.
using NativeQueryEntitiesCallbackFn =
    int (*)(std::int64_t, const char*, int, std::int64_t, int, std::int64_t*, int, int*);
/// Reads or writes x, y, z for count entities in one call.
using NativeGetEntityPositionsCallbackFn = int (*)(std::int64_t, const std::int64_t*, int, float*);
using NativeSetEntityPositionsCallbackFn =
    int (*)(std::int64_t, const std::int64_t*, int, const float*);
/// origin[3], direction[3], max distance, entity to skip (0 for none). Writes
/// the hit entity (0 on a miss) and point[3], normal[3], distance.
using NativeRaycastCallbackFn =
    int (*)(std::int64_t, const float*, float, std::int64_t, std::int64_t*, float*);

struct NativeCallbackTable
{
    std::int32_t version = kNativeCallbackTableVersion;
    NativeLogCallbackFn log = nullptr;
    NativeCreateEntityCallbackFn createEntity = nullptr;
    NativeSetPositionCallbackFn setPosition = nullptr;
    NativeGetPositionCallbackFn getPosition = nullptr;
    NativeGetStateBoolCallbackFn getStateBool = nullptr;
    NativeAddStateInt32CallbackFn addStateInt32 = nullptr;
    NativeSetStateBoolCallbackFn setStateBool = nullptr;
    NativeSetStateStringCallbackFn setStateString = nullptr;
    NativeStatePortAvailableCallbackFn statePortAvailable = nullptr;
    NativeGetInt32CallbackFn getConfigurationInt32 = nullptr;
    NativeGetDoubleCallbackFn getConfigurationDouble = nullptr;
    NativeGetStringCallbackFn getConfigurationString = nullptr;
    NativeQueryInputCallbackFn queryInput = nullptr;
    NativeGetDoubleCallbackFn getInputValue = nullptr;
    NativeFindEntityCallbackFn findEntity = nullptr;
    NativeSetEntityActiveCallbackFn setEntityActive = nullptr;
    NativeGetEntityActiveCallbackFn getEntityActive = nullptr;
    NativeGetInt32CallbackFn getStateInt32 = nullptr;
    NativeGetDoubleCallbackFn getStateDouble = nullptr;
    NativeGetStringCallbackFn getStateString = nullptr;
    NativeSetStateInt32CallbackFn setStateInt32 = nullptr;
    NativeSetStateDoubleCallbackFn setStateDouble = nullptr;
    NativeRequestExitCallbackFn requestExit = nullptr;
    NativeSetEntityVectorCallbackFn setEntityVector = nullptr;
    NativeGetEntityVectorCallbackFn getEntityVector = nullptr;
    NativeSetEntityActiveCallbackFn setEntityVisible = nullptr;
    NativeGetEntityActiveCallbackFn getEntityVisible = nullptr;
    NativeDestroyEntityCallbackFn destroyEntity = nullptr;
    NativeQueryEntitiesCallbackFn queryEntities = nullptr;
    NativeGetEntityPositionsCallbackFn getEntityPositions = nullptr;
    NativeSetEntityPositionsCallbackFn setEntityPositions = nullptr;
    NativeRaycastCallbackFn raycast = nullptr;
    int (*getInputVector)(std::int64_t, const char*, float*) = nullptr;
    int (*inputProfile)(std::int64_t, int, const char*, const char*, const char*, const char*, char*, int, int*) = nullptr;
    int (*matchesEntity)(std::int64_t, std::int64_t, int) = nullptr;
    int (*getParent)(std::int64_t, std::int64_t, std::int64_t*) = nullptr;
    NativeGetPositionCallbackFn getWorldPosition = nullptr;
    /// Entity, then up to capacity handles of the entities it touches and
    /// their total count.
    int (*getTouching)(std::int64_t, std::int64_t, std::int64_t*, int, int*) = nullptr;
    /// Entity to copy; writes the copy's handle.
    int (*cloneEntity)(std::int64_t, std::int64_t, std::int64_t*) = nullptr;
    /// Whether an entity still exists; needs no capability.
    int (*entityExists)(std::int64_t, std::int64_t, int*) = nullptr;
    /// Entity and displacement; writes the new position and ground normal
    /// (6 floats) and flags: 1 grounded, 2 wall, 4 ceiling.
    int (*moveCharacter)(std::int64_t, std::int64_t, float, float, float, float*, int*) = nullptr;
    int (*requestUse)(std::int64_t, std::int64_t) = nullptr;

    // ── Multiplayer (version 12). Without a net port: offline, no players. ──
    /// Writes the role (ScriptNetRole) and this process's player id.
    int (*netInfo)(std::int64_t, int*, std::uint32_t*) = nullptr;
    /// Writes up to capacity player ids and how many players there are.
    int (*netPlayers)(std::int64_t, std::uint32_t*, int, int*) = nullptr;
    /// Player id, then a buffer for the player's name.
    int (*netPlayerName)(std::int64_t, std::uint32_t, char*, int) = nullptr;
    /// Entity; writes the player who owns it (0: the server).
    int (*netOwner)(std::int64_t, std::int64_t, std::uint32_t*) = nullptr;
    /// Server only: entity, then the player to own it (0 takes it back).
    int (*netSetOwner)(std::int64_t, std::int64_t, std::uint32_t) = nullptr;
    /// To (0 the server, 0xFFFFFFFE everyone), channel, bytes, length, reliable.
    int (*netSend)(std::int64_t, std::uint32_t, int, const std::uint8_t*, int, int) = nullptr;
    /// Takes the next event: kind (0 none, ScriptNetEventKind), player,
    /// channel, reliable, then a buffer and its capacity; writes the length.
    int (*netNextEvent)(std::int64_t, int*, std::uint32_t*, int*, int*, std::uint8_t*, int, int*) = nullptr;
    /// Player (0: the server); writes the round trip in milliseconds.
    int (*netRoundTrip)(std::int64_t, std::uint32_t, float*) = nullptr;

    // ── Physics package (version 13). One call serves many bodies. ──
    /// Entities and their count, what to do (PhysicsBatchKind), then three
    /// floats per entity or, with uniform 1, three for all of them; writes
    /// how many entities took it. Entities without a body are skipped.
    int (*physicsApplyBatch)(std::int64_t, const std::int64_t*, int, int, const float*, int, int*) = nullptr;
    /// Entities and their count, what to read (0 velocity, 1 angular
    /// velocity); writes three floats per entity, zeros for an entity without
    /// a body, and how many had one.
    int (*physicsReadBatch)(std::int64_t, const std::int64_t*, int, int, float*, int*) = nullptr;
    /// Entity, ScriptBodySetting, 1 to write or 0 to read, and the value in or out.
    int (*physicsBodySetting)(std::int64_t, std::int64_t, int, int, double*) = nullptr;
    /// Entity, 0 for a force or 1 for an impulse, then the vector and the
    /// world point (six floats).
    int (*physicsForceAtPoint)(std::int64_t, std::int64_t, int, const float*) = nullptr;
    /// Centre and radius (four floats), layer bits and an entity to skip;
    /// writes up to capacity entities and how many overlap.
    int (*physicsOverlapSphere)(
        std::int64_t, const float*, std::uint32_t, std::int64_t, std::int64_t*, int, int*) = nullptr;
    /// Rays (origin and direction, six floats each) and their count, the
    /// longest distance, layer bits and an entity to skip; writes per ray the
    /// entity hit (0 for a miss) and seven floats (point, normal, distance),
    /// and how many rays hit.
    int (*physicsRaycastBatch)(std::int64_t, const float*, int, float, std::uint32_t, std::int64_t,
        std::int64_t*, float*, int*) = nullptr;
    // Local motion only. xyz, quaternion xyzw, scale xyz, ten floats.
    int (*replayPose)(std::int64_t, int, double, float*, int) = nullptr;
    NativeGetEntityActiveCallbackFn getActiveInHierarchy = nullptr;
    NativeGetEntityActiveCallbackFn getVisibleInHierarchy = nullptr;
    /// Scene id or scene file name to switch the game to after this tick.
    int (*loadScene)(std::int64_t, const char*) = nullptr;

    // ── Sound (version 19) ──
    /// Event name, ScriptSoundOperation, entity (0 for none), play id; writes
    /// the play id for a play, or 1/0 for stop and is-playing.
    int (*sound)(std::int64_t, const char*, int, std::int64_t, int, int*) = nullptr;

    // ── Pointer (version 20) ──
    /// Writes the object clicked this frame, or 0.
    int (*clicked)(std::int64_t, std::int64_t*) = nullptr;

    // ── Sprite animation (version 21) ──
    /// Entity, ScriptAnimationOperation, clip or event name, speed; writes
    /// 1/0, or the frame for Frame.
    int (*animation)(std::int64_t, std::int64_t, int, const char*, double, int*) = nullptr;

    // ── Camera package (version 22) ──
    /// Entity (0 for none), ScriptCameraOperation, four numbers in and four out.
    int (*camera)(std::int64_t, std::int64_t, int, const float*, float*) = nullptr;

    // ── Audio package (version 23) ──
    /// Entity (0 for none), ScriptMixOperation, sound, event, eight numbers in and one out.
    int (*mix)(std::int64_t, std::int64_t, int, int, const char*, const float*, double*) = nullptr;

    // Game clock (version 24). Operation, argument and result.
    int (*clock)(std::int64_t, int, double, double*) = nullptr;

    // ── Graphics package (version 25) ──
    /// Entity (0 for none), ScriptGraphicsOperation, volume, four numbers, a
    /// look's values and weights with how many there are, four numbers out.
    int (*graphics)(std::int64_t, std::int64_t, int, int, const float*, const float*, const float*, int,
                    float*) = nullptr;

    // ── Subscene package (version 26) ──
    /// ScriptSubsceneOperation, id of an open scene (0 for none), scene name,
    /// argument and answer.
    int (*subscene)(std::int64_t, int, std::int64_t, const char*, double, double*) = nullptr;

    // Version 27. Clone a whole group. Outputs first handle and subtree width.
    int (*cloneBatch)(std::int64_t, std::int64_t, int, int, std::int64_t*, int*) = nullptr;
};

using BridgeLoadAssemblyFn = int (*)(const char*, char*, int, std::int64_t*);
using BridgeCreateInstanceFn = int (*)(std::int64_t,
                                       const char*,
                                       std::int64_t,
                                       std::int64_t,
                                       const NativeCallbackTable*,
                                       char*,
                                       int,
                                       std::int64_t*);
using BridgeInvokeLifecycleFn = int (*)(std::int64_t, int, float, char*, int);
using BridgeInvokeUpdateBatchFn =
    int (*)(const std::int64_t*, int, float, const int*, int*, char*, int);
using BridgeInvokeUiNamedActionFn = int (*)(
    std::int64_t, const char*, const char*, const char*, const char*, int, const char*, char*, int);
using BridgeInvokeNamedActionFn = int (*)(std::int64_t, const char*, const char*, char*, int);
using BridgeInvokeInt32BinaryMethodFn =
    int (*)(std::int64_t, const char*, std::int32_t, std::int32_t, std::int32_t*, char*, int);
using BridgeReleasePackageFn = int (*)(std::int64_t);
using BridgeBeginSceneFn = int (*)(std::int64_t);

[[nodiscard]] ScriptDiagnostic MakeDiagnostic(std::string code,
                                              std::string title,
                                              std::string message);
[[nodiscard]] std::filesystem::path NormalizeRoot(const std::filesystem::path& root);
[[nodiscard]] std::filesystem::path ResolvePackagePath(const std::filesystem::path& packageRoot,
                                                       const std::filesystem::path& path);
[[nodiscard]] bool HasStringField(const nlohmann::json& object, std::string_view field);
[[nodiscard]] std::string ReadStringField(const nlohmann::json& object, std::string_view field);
[[nodiscard]] std::vector<std::string> ReadStringArrayField(const nlohmann::json& object,
                                                            std::string_view field);
#if defined(_WIN32)
[[nodiscard]] std::wstring ToHostString(const std::filesystem::path& path);
[[nodiscard]] std::wstring ToHostString(std::string_view value);
#else
[[nodiscard]] std::string ToHostString(const std::filesystem::path& path);
[[nodiscard]] std::string ToHostString(std::string_view value);
#endif
[[nodiscard]] std::filesystem::path RuntimeBridgeFromEnvironment();
[[nodiscard]] std::filesystem::path DotnetRootFromEnvironment();
[[nodiscard]] std::string Sha256File(const std::filesystem::path& path);
[[nodiscard]] std::string BridgeError(const std::array<char, kBridgeErrorBufferSize>& buffer);
[[nodiscard]] std::string CodeForBridgeStatus(BridgeStatus status, std::string_view operation);
[[nodiscard]] std::string TitleForDiagnostic(std::string_view code);

struct CSharpScriptHost::Impl
{
    struct HostFxrApi
    {
        void* library = nullptr;
        hostfxr_initialize_for_runtime_config_fn initializeForRuntimeConfig = nullptr;
        hostfxr_get_runtime_delegate_fn getRuntimeDelegate = nullptr;
        hostfxr_close_fn close = nullptr;

        HostFxrApi() = default;
        HostFxrApi(const HostFxrApi&) = delete;
        HostFxrApi& operator=(const HostFxrApi&) = delete;
        HostFxrApi(HostFxrApi&& other) noexcept;
        HostFxrApi& operator=(HostFxrApi&& other) noexcept;
        ~HostFxrApi();
    };

    struct ManagedPackage
    {
        std::int64_t bridgeHandle = 0;
        std::filesystem::path assemblyPath;
    };

    using CapabilitySet = std::unordered_set<std::string>;

    struct PackageState
    {
        std::vector<ManagedPackage> managedPackages;
        std::unordered_map<std::string, CapabilitySet> grantedCapabilitiesByScriptId;
        std::shared_ptr<const SagaOperationCatalog> operationCatalog;
        std::string packageGenerationId;
        std::string packageGenerationHash;
    };

    struct InstanceIdentity
    {
        std::uint64_t entity = 0;
        std::string scriptId;

        bool operator==(const InstanceIdentity&) const = default;
    };

    struct InstanceIdentityHash
    {
        [[nodiscard]] std::size_t operator()(const InstanceIdentity& identity) const noexcept;
    };

    struct InstanceState
    {
        ScriptInstanceHandle instance;
        std::int64_t bridgeInstanceHandle = 0;
        std::int64_t contextHandle = 0;
        std::string classId;
        std::string scriptId;
        ScriptEntityHandle selfEntity;
        std::uint64_t activeInstanceToken = 0;
        CapabilitySet grantedCapabilities;
        std::shared_ptr<const SagaOperationCatalog> operationCatalog;
        std::string packageGenerationId;
        std::string packageGenerationHash;
        std::string instanceConfigurationCanonicalJson = "{}";
        /// Parsed once at creation; null when the configuration is not valid JSON.
        std::shared_ptr<const nlohmann::json> instanceConfiguration;
        /// Built once at creation and handed to the state and input ports.
        ScriptStateContext stateContext;
        Replay::GhostTrack replayTrack;
        /// Capability names already found granted. Grants are fixed for the
        /// instance's lifetime, so a hit never has to be looked up again.
        std::vector<std::string_view> grantedCapabilityHits;
        /// Operation ids the admission policy already allowed for this instance.
        std::vector<std::string> admittedOperationIds;
        std::vector<ScriptDiagnostic> pendingDiagnostics;
    };

    struct ArtifactEntry
    {
        std::filesystem::path assemblyPath;
        std::filesystem::path runtimeConfigPath;
        std::string scriptId;
        std::vector<std::string> grantedCapabilities;
    };

    explicit Impl(CSharpScriptHostOptions hostOptions);
    ~Impl();

    [[nodiscard]] ScriptPackageLoadResult LoadVerifiedGeneration(
        const VerifiedScriptGenerationLoadRequest& request);
    [[nodiscard]] ScriptPackageLoadResult LoadPackage(const ScriptPackageLoadRequest& request);
    [[nodiscard]] ScriptInstanceCreateResult CreateInstance(ScriptPackageHandle package,
                                                            const ScriptClassId& classId);
    [[nodiscard]] ScriptInstanceCreateResult CreateInstance(
        const ScriptInstanceCreateRequest& request);
    [[nodiscard]] ScriptHostOperationResult InvokeLifecycle(
        const ScriptLifecycleInvocation& invocation);
    [[nodiscard]] ScriptHostOperationResult UpdateInstances(
        std::span<const ScriptInstanceHandle> instances, double deltaTimeSeconds);
    [[nodiscard]] ScriptHostOperationResult InvokeUiNamedAction(
        const ScriptUiNamedActionInvocation& invocation);
    [[nodiscard]] ScriptHostOperationResult InvokeNamedAction(
        const ScriptNamedActionInvocation& invocation);
    [[nodiscard]] CSharpInt32BinaryMethodInvocationResult InvokeInt32BinaryMethod(
        const CSharpInt32BinaryMethodInvocation& invocation);
    [[nodiscard]] bool BeginScene(ISagaScriptWorld* world);
    [[nodiscard]] std::size_t InstanceCount() const noexcept
    { return instances.size(); }

    [[nodiscard]] std::string ResolveScriptId(const PackageState& package,
                                              const ScriptInstanceCreateRequest& request) const;
    [[nodiscard]] CapabilitySet ResolveGrantedCapabilities(const PackageState& package,
                                                           const std::string& scriptId) const;
    [[nodiscard]] InstanceState* FindInstanceByContext(std::int64_t contextHandle);
    [[nodiscard]] static const ScriptStateContext& StateContext(const InstanceState& state);

    void RecordDiagnostic(InstanceState& state, ScriptDiagnostic diagnostic);
    [[nodiscard]] bool RequireCapability(InstanceState& state,
                                         std::string_view capability,
                                         std::string_view operation);
    [[nodiscard]] bool AdmitOperation(InstanceState& state,
                                      const SagaShared::Api::SagaOperationId& operationId,
                                      std::string_view runtimeBinding);
    [[nodiscard]] bool RequireWorld(InstanceState& state, std::string_view operation);
    [[nodiscard]] bool RequireStatePort(InstanceState& state, std::string_view operation);
    void RecordInvalidEntityHandle(InstanceState& state,
                                   std::int64_t entityHandle,
                                   std::string operation);
    void RecordWorldDiagnostics(InstanceState& state, std::vector<ScriptDiagnostic> diagnostics);
    [[nodiscard]] NativeCallbackStatus LogFromManaged(std::int64_t contextHandle,
                                                      int level,
                                                      const char* message);
    [[nodiscard]] NativeCallbackStatus CreateEntityFromManaged(std::int64_t contextHandle,
                                                               const char* name,
                                                               std::int64_t* entityHandle);
    [[nodiscard]] NativeCallbackStatus SetPositionFromManaged(
        std::int64_t contextHandle, std::int64_t entityHandle, float x, float y, float z);
    [[nodiscard]] NativeCallbackStatus GetPositionFromManaged(
        std::int64_t contextHandle, std::int64_t entityHandle, float* x, float* y, float* z,
        bool worldSpace = false);
    [[nodiscard]] NativeCallbackStatus MatchesEntityFromManaged(std::int64_t, std::int64_t, int);
    [[nodiscard]] NativeCallbackStatus GetParentFromManaged(std::int64_t, std::int64_t, std::int64_t*);
    [[nodiscard]] NativeCallbackStatus GetStateBoolFromManaged(std::int64_t contextHandle,
                                                               const char* key,
                                                               int* value);
    [[nodiscard]] NativeCallbackStatus AddStateInt32FromManaged(std::int64_t contextHandle,
                                                                const char* key,
                                                                std::int32_t delta,
                                                                std::int32_t* value);
    [[nodiscard]] NativeCallbackStatus SetStateBoolFromManaged(std::int64_t contextHandle,
                                                               const char* key,
                                                               int value);
    [[nodiscard]] NativeCallbackStatus SetStateStringFromManaged(std::int64_t contextHandle,
                                                                 const char* key,
                                                                 const char* value);
    [[nodiscard]] NativeCallbackStatus GetConfigurationInt32FromManaged(
        std::int64_t, const char*, std::int32_t*);
    [[nodiscard]] NativeCallbackStatus GetConfigurationDoubleFromManaged(
        std::int64_t, const char*, double*);
    [[nodiscard]] NativeCallbackStatus GetConfigurationStringFromManaged(
        std::int64_t, const char*, char*, int);
    [[nodiscard]] NativeCallbackStatus QueryInputFromManaged(
        std::int64_t, const char*, int, int*);
    [[nodiscard]] NativeCallbackStatus InputProfileFromManaged(
        std::int64_t, int, const char*, const char*, const char*, const char*, char*, int, int*);
    [[nodiscard]] NativeCallbackStatus GetInputVectorFromManaged(
        std::int64_t, const char*, float*);
    [[nodiscard]] NativeCallbackStatus GetInputValueFromManaged(
        std::int64_t, const char*, double*);
    [[nodiscard]] NativeCallbackStatus FindEntityFromManaged(
        std::int64_t, const char*, std::int64_t*);
    [[nodiscard]] NativeCallbackStatus SetEntityActiveFromManaged(
        std::int64_t, std::int64_t, int);
    [[nodiscard]] NativeCallbackStatus GetEntityActiveFromManaged(
        std::int64_t, std::int64_t, int*);
    [[nodiscard]] NativeCallbackStatus GetStateInt32FromManaged(
        std::int64_t, const char*, std::int32_t*);
    [[nodiscard]] NativeCallbackStatus GetStateDoubleFromManaged(
        std::int64_t, const char*, double*);
    [[nodiscard]] NativeCallbackStatus GetStateStringFromManaged(
        std::int64_t, const char*, char*, int);
    [[nodiscard]] NativeCallbackStatus SetStateInt32FromManaged(
        std::int64_t, const char*, std::int32_t);
    [[nodiscard]] NativeCallbackStatus SetStateDoubleFromManaged(
        std::int64_t, const char*, double);
    [[nodiscard]] NativeCallbackStatus ClockFromManaged(std::int64_t, int, double, double*);
    static int ClockCallback(std::int64_t, int, double, double*) noexcept;
    [[nodiscard]] NativeCallbackStatus RequestExitFromManaged(std::int64_t);
    [[nodiscard]] NativeCallbackStatus LoadSceneFromManaged(std::int64_t, const char*);
    [[nodiscard]] NativeCallbackStatus SoundFromManaged(
        std::int64_t, const char*, int, std::int64_t, int, int*);
    [[nodiscard]] NativeCallbackStatus ClickedFromManaged(std::int64_t, std::int64_t*);
    [[nodiscard]] NativeCallbackStatus AnimationFromManaged(
        std::int64_t, std::int64_t, int, const char*, double, int*);
    [[nodiscard]] NativeCallbackStatus SetEntityVectorFromManaged(
        std::int64_t, std::int64_t, int, float, float, float, float);
    [[nodiscard]] NativeCallbackStatus GetEntityVectorFromManaged(
        std::int64_t, std::int64_t, int, float*);
    [[nodiscard]] NativeCallbackStatus SetEntityVisibleFromManaged(
        std::int64_t, std::int64_t, int);
    [[nodiscard]] NativeCallbackStatus GetEntityVisibleFromManaged(
        std::int64_t, std::int64_t, int*);
    [[nodiscard]] NativeCallbackStatus GetHierarchyFlagFromManaged(
        std::int64_t, std::int64_t, bool visibility, int*);
    [[nodiscard]] NativeCallbackStatus DestroyEntityFromManaged(std::int64_t, std::int64_t);
    [[nodiscard]] NativeCallbackStatus RaycastFromManaged(std::int64_t contextHandle,
        const float* ray, float maxDistance, std::int64_t ignoreEntity,
        std::int64_t* hitEntity, float* hitValues);
    [[nodiscard]] NativeCallbackStatus QueryEntitiesFromManaged(
        std::int64_t, const char*, int, std::int64_t, int, std::int64_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus QueryBehaviorEntitiesFromManaged(
        std::int64_t, const char*, std::int64_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus GetTouchingFromManaged(
        std::int64_t, std::int64_t, std::int64_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus CloneEntityFromManaged(
        std::int64_t, std::int64_t, std::int64_t*);
    [[nodiscard]] NativeCallbackStatus EntityExistsFromManaged(std::int64_t, std::int64_t, int*);
    [[nodiscard]] NativeCallbackStatus RequestUseFromManaged(std::int64_t, std::int64_t);
    [[nodiscard]] NativeCallbackStatus NetInfoFromManaged(std::int64_t, int*, std::uint32_t*);
    [[nodiscard]] NativeCallbackStatus NetPlayersFromManaged(std::int64_t, std::uint32_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus NetPlayerNameFromManaged(std::int64_t, std::uint32_t, char*, int);
    [[nodiscard]] NativeCallbackStatus NetOwnerFromManaged(std::int64_t, std::int64_t, std::uint32_t*);
    [[nodiscard]] NativeCallbackStatus NetSetOwnerFromManaged(std::int64_t, std::int64_t, std::uint32_t);
    [[nodiscard]] NativeCallbackStatus NetSendFromManaged(
        std::int64_t, std::uint32_t, int, const std::uint8_t*, int, int);
    [[nodiscard]] NativeCallbackStatus NetNextEventFromManaged(
        std::int64_t, int*, std::uint32_t*, int*, int*, std::uint8_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus NetRoundTripFromManaged(std::int64_t, std::uint32_t, float*);
    [[nodiscard]] NativeCallbackStatus PhysicsApplyBatchFromManaged(
        std::int64_t, const std::int64_t*, int, int, const float*, int, int*);
    [[nodiscard]] NativeCallbackStatus PhysicsReadBatchFromManaged(
        std::int64_t, const std::int64_t*, int, int, float*, int*);
    [[nodiscard]] NativeCallbackStatus PhysicsBodySettingFromManaged(
        std::int64_t, std::int64_t, int, int, double*);
    [[nodiscard]] NativeCallbackStatus PhysicsForceAtPointFromManaged(
        std::int64_t, std::int64_t, int, const float*);
    [[nodiscard]] NativeCallbackStatus PhysicsOverlapSphereFromManaged(
        std::int64_t, const float*, std::uint32_t, std::int64_t, std::int64_t*, int, int*);
    [[nodiscard]] NativeCallbackStatus PhysicsRaycastBatchFromManaged(std::int64_t, const float*, int,
        float, std::uint32_t, std::int64_t, std::int64_t*, float*, int*);
    [[nodiscard]] NativeCallbackStatus MoveCharacterFromManaged(
        std::int64_t, std::int64_t, float, float, float, float*, int*);
    [[nodiscard]] NativeCallbackStatus GetEntityPositionsFromManaged(
        std::int64_t, const std::int64_t*, int, float*);
    [[nodiscard]] NativeCallbackStatus SetEntityPositionsFromManaged(
        std::int64_t, const std::int64_t*, int, const float*);
    /// Shared admission for entity operations: valid instance, capability, world.
    [[nodiscard]] NativeCallbackStatus AdmitEntityOperation(
        std::int64_t contextHandle, std::int64_t entityHandle, std::string_view capability,
        std::string_view operation, InstanceState*& state);

    [[nodiscard]] static std::int64_t AllocateContextHandle(Impl* impl);
    static void ReleaseContextHandle(std::int64_t contextHandle);
    [[nodiscard]] static Impl* LookupContext(std::int64_t contextHandle);
    [[nodiscard]] static std::mutex& ContextRegistryMutex();
    [[nodiscard]] static std::unordered_map<std::int64_t, Impl*>& ContextRegistry();
    [[nodiscard]] static std::int64_t& NextContextHandle();

    static int LogCallback(std::int64_t contextHandle, int level, const char* message) noexcept;
    static int CreateEntityCallback(std::int64_t contextHandle,
                                    const char* name,
                                    std::int64_t* entityHandle) noexcept;
    static int SetPositionCallback(
        std::int64_t contextHandle, std::int64_t entityHandle, float x, float y, float z) noexcept;
    static int GetPositionCallback(std::int64_t contextHandle,
                                   std::int64_t entityHandle,
                                   float* x,
                                   float* y,
                                   float* z) noexcept;
    static int GetStateBoolCallback(std::int64_t contextHandle,
                                    const char* key,
                                    int* value) noexcept;
    static int AddStateInt32Callback(std::int64_t contextHandle,
                                     const char* key,
                                     std::int32_t delta,
                                     std::int32_t* value) noexcept;
    static int SetStateBoolCallback(std::int64_t contextHandle,
                                    const char* key,
                                    int value) noexcept;
    static int SetStateStringCallback(std::int64_t contextHandle,
                                      const char* key,
                                      const char* value) noexcept;
    static int StatePortAvailableCallback(std::int64_t contextHandle) noexcept;
    static int GetConfigurationInt32Callback(
        std::int64_t, const char*, std::int32_t*) noexcept;
    static int GetConfigurationDoubleCallback(
        std::int64_t, const char*, double*) noexcept;
    static int GetConfigurationStringCallback(
        std::int64_t, const char*, char*, int) noexcept;
    static int QueryInputCallback(std::int64_t, const char*, int, int*) noexcept;
    static int InputProfileCallback(
        std::int64_t, int, const char*, const char*, const char*, const char*, char*, int, int*) noexcept;
    static int GetInputVectorCallback(std::int64_t, const char*, float*) noexcept;
    static int GetInputValueCallback(std::int64_t, const char*, double*) noexcept;
    static int FindEntityCallback(std::int64_t, const char*, std::int64_t*) noexcept;
    static int SetEntityActiveCallback(std::int64_t, std::int64_t, int) noexcept;
    static int GetEntityActiveCallback(std::int64_t, std::int64_t, int*) noexcept;
    static int GetStateInt32Callback(
        std::int64_t, const char*, std::int32_t*) noexcept;
    static int GetStateDoubleCallback(std::int64_t, const char*, double*) noexcept;
    static int GetStateStringCallback(
        std::int64_t, const char*, char*, int) noexcept;
    static int SetStateInt32Callback(
        std::int64_t, const char*, std::int32_t) noexcept;
    static int SetStateDoubleCallback(std::int64_t, const char*, double) noexcept;
    static int RequestExitCallback(std::int64_t) noexcept;
    static int LoadSceneCallback(std::int64_t, const char*) noexcept;
    static int SoundCallback(std::int64_t, const char*, int, std::int64_t, int, int*) noexcept;
    static int ClickedCallback(std::int64_t, std::int64_t*) noexcept;
    static int AnimationCallback(std::int64_t, std::int64_t, int, const char*, double, int*) noexcept;
    [[nodiscard]] NativeCallbackStatus CameraFromManaged(
        std::int64_t, std::int64_t, int, const float*, float*);
    static int CameraCallback(std::int64_t, std::int64_t, int, const float*, float*) noexcept;
    [[nodiscard]] NativeCallbackStatus MixFromManaged(
        std::int64_t, std::int64_t, int, int, const char*, const float*, double*);
    [[nodiscard]] NativeCallbackStatus GraphicsFromManaged(std::int64_t, std::int64_t, int, int,
        const float*, const float*, const float*, int, float*);
    static int GraphicsCallback(std::int64_t, std::int64_t, int, int,
        const float*, const float*, const float*, int, float*) noexcept;
    [[nodiscard]] NativeCallbackStatus SubsceneFromManaged(
        std::int64_t, int, std::int64_t, const char*, double, double*);
    static int SubsceneCallback(std::int64_t, int, std::int64_t, const char*, double, double*) noexcept;
    static int MixCallback(std::int64_t, std::int64_t, int, int, const char*, const float*, double*) noexcept;
    static int SetEntityVectorCallback(
        std::int64_t, std::int64_t, int, float, float, float, float) noexcept;
    static int GetEntityVectorCallback(std::int64_t, std::int64_t, int, float*) noexcept;
    static int SetEntityVisibleCallback(std::int64_t, std::int64_t, int) noexcept;
    static int GetEntityVisibleCallback(std::int64_t, std::int64_t, int*) noexcept;
    static int GetActiveInHierarchyCallback(std::int64_t, std::int64_t, int*) noexcept;
    static int GetVisibleInHierarchyCallback(std::int64_t, std::int64_t, int*) noexcept;
    static int DestroyEntityCallback(std::int64_t, std::int64_t) noexcept;
    static int MatchesEntityCallback(std::int64_t, std::int64_t, int) noexcept;
    static int GetParentCallback(std::int64_t, std::int64_t, std::int64_t*) noexcept;
    static int GetWorldPositionCallback(std::int64_t, std::int64_t, float*, float*, float*) noexcept;
    static int QueryEntitiesCallback(
        std::int64_t, const char*, int, std::int64_t, int, std::int64_t*, int, int*) noexcept;
    static int QueryBehaviorEntitiesCallback(
        std::int64_t, const char*, std::int64_t*, int, int*) noexcept;
    static int GetTouchingCallback(
        std::int64_t, std::int64_t, std::int64_t*, int, int*) noexcept;
    static int CloneBatchCallback(std::int64_t, std::int64_t, int, int, std::int64_t*, int*) noexcept;
    [[nodiscard]] NativeCallbackStatus CloneBatchFromManaged(
        std::int64_t, std::int64_t, int, int, std::int64_t*, int*);
    static int CloneEntityCallback(std::int64_t, std::int64_t, std::int64_t*) noexcept;
    static int EntityExistsCallback(std::int64_t, std::int64_t, int*) noexcept;
    static int RequestUseCallback(std::int64_t, std::int64_t) noexcept;
    static int NetInfoCallback(std::int64_t, int*, std::uint32_t*) noexcept;
    static int NetPlayersCallback(std::int64_t, std::uint32_t*, int, int*) noexcept;
    static int NetPlayerNameCallback(std::int64_t, std::uint32_t, char*, int) noexcept;
    static int NetOwnerCallback(std::int64_t, std::int64_t, std::uint32_t*) noexcept;
    static int NetSetOwnerCallback(std::int64_t, std::int64_t, std::uint32_t) noexcept;
    static int NetSendCallback(
        std::int64_t, std::uint32_t, int, const std::uint8_t*, int, int) noexcept;
    static int NetNextEventCallback(
        std::int64_t, int*, std::uint32_t*, int*, int*, std::uint8_t*, int, int*) noexcept;
    static int ReplayPoseCallback(std::int64_t, int, double, float*, int) noexcept;
    static int NetRoundTripCallback(std::int64_t, std::uint32_t, float*) noexcept;
    static int PhysicsApplyBatchCallback(
        std::int64_t, const std::int64_t*, int, int, const float*, int, int*) noexcept;
    static int PhysicsReadBatchCallback(std::int64_t, const std::int64_t*, int, int, float*, int*) noexcept;
    static int PhysicsBodySettingCallback(std::int64_t, std::int64_t, int, int, double*) noexcept;
    static int PhysicsForceAtPointCallback(std::int64_t, std::int64_t, int, const float*) noexcept;
    static int PhysicsOverlapSphereCallback(
        std::int64_t, const float*, std::uint32_t, std::int64_t, std::int64_t*, int, int*) noexcept;
    static int PhysicsRaycastBatchCallback(std::int64_t, const float*, int, float, std::uint32_t,
        std::int64_t, std::int64_t*, float*, int*) noexcept;
    static int MoveCharacterCallback(
        std::int64_t, std::int64_t, float, float, float, float*, int*) noexcept;
    static int GetEntityPositionsCallback(std::int64_t, const std::int64_t*, int, float*) noexcept;
    static int SetEntityPositionsCallback(
        std::int64_t, const std::int64_t*, int, const float*) noexcept;
    static int RaycastCallback(
        std::int64_t, const float*, float, std::int64_t, std::int64_t*, float*) noexcept;

    [[nodiscard]] std::optional<std::vector<ArtifactEntry>> LoadArtifactEntries(
        const std::filesystem::path& manifestPath, ScriptPackageLoadResult& result);
    [[nodiscard]] bool ValidateRuntimeConfig(const std::filesystem::path& runtimeConfigPath,
                                             std::vector<ScriptDiagnostic>& diagnostics);
    [[nodiscard]] bool EnsureRuntime(const std::filesystem::path& runtimeConfigPath,
                                     std::vector<ScriptDiagnostic>& diagnostics);
    [[nodiscard]] std::optional<HostFxrApi> LoadHostFxr(std::vector<ScriptDiagnostic>& diagnostics);
    [[nodiscard]] bool LoadBridgeFunctions(std::vector<ScriptDiagnostic>& diagnostics);
    template <typename Function>
    [[nodiscard]] bool LoadBridgeFunction(std::string_view methodName,
                                          Function& function,
                                          std::vector<ScriptDiagnostic>& diagnostics);

    CSharpScriptHostOptions options;
    HostFxrApi hostfxr;
    load_assembly_and_get_function_pointer_fn loadAssemblyAndGetFunctionPointer = nullptr;
    BridgeLoadAssemblyFn loadAssembly = nullptr;
    BridgeCreateInstanceFn createInstance = nullptr;
    BridgeInvokeLifecycleFn invokeLifecycle = nullptr;
    BridgeInvokeUpdateBatchFn invokeUpdateBatch = nullptr;
    BridgeInvokeUiNamedActionFn invokeUiNamedAction = nullptr;
    BridgeInvokeNamedActionFn invokeNamedAction = nullptr;
    BridgeInvokeInt32BinaryMethodFn invokeInt32BinaryMethod = nullptr;
    BridgeReleasePackageFn releasePackage = nullptr;
    BridgeBeginSceneFn beginScene = nullptr;
    std::uint64_t nextPackageHandle = 1;
    std::uint64_t nextInstanceHandle = 1;
    std::uint64_t nextActiveInstanceToken = 1;
    std::unordered_map<std::uint64_t, PackageState> packages;
    std::unordered_map<std::uint64_t, InstanceState> instances;
    std::unordered_map<std::int64_t, std::uint64_t> contextToInstance;
    struct ClassMember
    {
        std::uint64_t instance = 0;
        ScriptEntityHandle entity;
    };
    struct ClassInstances
    {
        // world queries follow creation order but a parent lookup only needs the chain
        std::vector<ClassMember> ordered;
        std::unordered_map<std::uint64_t, std::size_t> countByEntity;
    };
    std::unordered_map<std::string, ClassInstances> instancesByClass;
    std::unordered_set<InstanceIdentity, InstanceIdentityHash> activeIdentities;
    /// Raised by RecordDiagnostic while an update batch runs, so the managed
    /// side stops after the instance whose engine call failed.
    int updateBatchAbort = 0;
    /// A network event a script's buffer was too small for, kept for its next call.
    std::optional<ScriptNetEvent> pendingNetEvent;
    bool updateBatchActive = false;
    std::vector<std::int64_t> updateBatchHandles;
    std::vector<InstanceState*> updateBatchStates;
};

} // namespace SagaEngine::Scripting
