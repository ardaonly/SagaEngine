// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeCameraRig.h
/// @brief What the Camera package (com.saga.camera) asks for, worked out once
///        a frame after every behavior ran.

#pragma once

#include <SagaEngine/Math/Quat.h>
#include <SagaEngine/Math/Vec3.h>
#include <SagaEngine/Scripting/CSharpScriptHost.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <vector>

namespace SagaRuntimeApp
{
class RuntimeWorld;
class RuntimePhysicsSession;

/// Follows an object, shakes, zooms and looks at things for the scripts of
/// one game. Scripts only leave requests here; Advance turns them into a
/// view. It runs after the behaviors, so the camera never trails what it
/// follows by a frame, whichever behavior ran first.
class RuntimeCameraRig final : public SagaEngine::Scripting::ISagaScriptCameraPort
{
public:
    using Vec3 = SagaEngine::Math::Vec3;
    using Quat = SagaEngine::Math::Quat;
    using Entity = SagaEngine::Scripting::ScriptEntityHandle;
    using Operation = SagaEngine::Scripting::ScriptCameraOperation;

    enum class Mode : int
    {
        Free = 0, ///< The camera stays where the scene or a script puts it.
        Follow = 1,
        ThirdPerson = 2,
        FirstPerson = 3,
    };

    struct Pose
    {
        Vec3 position{};
        Quat rotation = Quat::Identity();
    };

    /// What the next frame is drawn from, besides the camera's own settings.
    struct View
    {
        /// The camera with a look at something, without the shake.
        Pose pose;
        /// How many times closer than the scene's camera.
        float zoom = 1.0f;
        /// Up and down field of view in degrees; 0 keeps the scene's.
        float fieldOfView = 0.0f;
        /// The shake in meters for a 3D camera and in view heights for a 2D one.
        Vec3 shakeMove{};
        Quat shakeTurn = Quat::Identity();
        /// The view jumped, so nothing of the last frame may linger.
        bool cut = false;
    };

    /// How much the scene's camera sees, before the scripts change it.
    struct Lens
    {
        /// Half the height a camera without perspective shows; 0 with perspective.
        float halfHeight = 0.0f;
        /// How far up a camera with perspective sees at one meter.
        float tanHalfFov = 0.57735f;
        float aspect = 16.0f / 9.0f;
        /// Where a scene's own Camera 2D looks from what it follows.
        std::optional<Vec3> offset;
    };

    /// Where a camera may stand on one axis, or what a 2D one may show.
    struct Range
    {
        float low = -std::numeric_limits<float>::infinity();
        float high = std::numeric_limits<float>::infinity();
    };

    /// Where an object stands; nothing once it is gone.
    using Locate = std::function<std::optional<Vec3>(Entity)>;
    /// How far a ray gets before a solid collider on `layers` stops it.
    using CastRay = std::function<std::optional<float>(
        const Vec3& origin, const Vec3& direction, float length, Entity ignore, std::uint32_t layers)>;

    bool Command(Operation operation, Entity entity, const std::array<float, 4>& values,
                 std::array<float, 4>& result) override;

    /// Forgets everything: a new scene starts from its own camera.
    void Reset() noexcept;
    /// A player who asked for less motion gets no shake.
    void SetReducedMotion(bool reduced) noexcept { reducedMotion_ = reduced; }

    /// Works out the next view. `camera` is where the camera object stands
    /// now and `flat` says the scene is 2D.
    void Advance(const Pose& camera, bool flat, const Lens& lens, double seconds, const Locate& locate, const CastRay& cast);

    /// Whether the scripts asked for anything; the scene's camera draws
    /// exactly as it is until then.
    [[nodiscard]] bool InUse() const noexcept { return inUse_; }
    /// Where the camera object belongs, when the rig moves it.
    [[nodiscard]] const std::optional<Pose>& Placed() const noexcept { return placed_; }
    [[nodiscard]] const View& CurrentView() const noexcept { return view_; }
    /// What a scene's own Camera 2D has to follow instead, when a script chose.
    [[nodiscard]] std::optional<Vec3> FollowPoint() const noexcept;
    /// The bounds a script chose for x, y and z; nothing keeps the scene's own.
    [[nodiscard]] const std::optional<std::array<Range, 3>>& Bounds() const noexcept { return bounds_; }
    /// `from` moved toward what the camera looks at, as far as it got.
    [[nodiscard]] Vec3 TowardLook(const Vec3& from) const noexcept;

private:
    void Shake(float strength, float seconds) noexcept;
    void Turn(float yaw, float pitch) noexcept;
    bool Tune(int setting, float value, float other) noexcept;
    void Begin(Mode mode, Entity entity) noexcept;
    bool Keep(Entity entity, bool wanted);
    [[nodiscard]] Pose Place(const Pose& camera, bool flat, const Lens& lens, float seconds,
                             const Locate& locate, const CastRay& cast);
    [[nodiscard]] Vec3 Middle(const Vec3& target, bool flat, bool first, float seconds, const Locate& locate);
    [[nodiscard]] Vec3 Framed(Vec3 position, const Quat& rotation, const Vec3& target, const Lens& lens,
                              bool jumped, float seconds);
    [[nodiscard]] Vec3 HoldTarget(const Vec3& position, const Quat& rotation, const Vec3& target,
                                  const Lens& lens) const noexcept;
    [[nodiscard]] float TanHalfFov(const Lens& lens) const noexcept;
    [[nodiscard]] Vec3 Inside(Vec3 position, bool flat, const Lens& lens) const noexcept;
    [[nodiscard]] float FreeDistance(const Vec3& pivot, const Quat& rotation, const CastRay& cast) const;
    void AdvanceZoom(float seconds) noexcept;
    void AdvanceShake(bool flat, float seconds) noexcept;
    void AdvanceLook(bool flat, float seconds, const Locate& locate);

    bool inUse_ = false;
    bool reducedMotion_ = false;
    View view_;
    std::optional<Pose> placed_;

    Mode mode_ = Mode::Free;
    Entity target_{};
    bool started_ = false; ///< Whether this mode placed the camera once already.
    std::optional<Vec3> targetPoint_;
    Vec3 lastTarget_{};    ///< Where the target stood a frame ago.
    Vec3 anchor_{};        ///< The target, held back by the dead zone.
    Vec3 eased_{};         ///< Where the camera believes the target is.
    Vec3 offset_{};        ///< Follow: from the target to the camera.
    float distance_ = 5.0f;
    float height_ = 2.0f;
    float reach_ = 0.0f;   ///< Third person: how far back it stands now.
    float yaw_ = 0.0f;
    float pitch_ = 0.0f;

    /// Something else the camera keeps in view while it follows.
    struct Kept
    {
        Entity entity{};
        Vec3 point{};        ///< Where it was last seen.
        float weight = 0.0f; ///< How far the camera got with taking it in.
        bool wanted = true;
    };
    std::vector<Kept> kept_;
    float keptWeight_ = 0.0f; ///< The most any of them counts now.
    float spread_ = 1.0f;     ///< How many times further out the view is for them.

    // Settings of the low level; negative smoothing is the mode's own.
    float smoothing_ = -1.0f;
    float deadZone_ = 0.0f;
    float fieldOfView_ = 0.0f;
    float pitchMin_ = -80.0f;
    float pitchMax_ = 80.0f;
    bool collide_ = true;
    std::uint32_t layers_ = ~0u;
    std::optional<std::array<Range, 3>> bounds_;
    float margin_ = 0.1f;
    float farthest_ = 3.0f;

    float zoom_ = 1.0f;
    float zoomFrom_ = 1.0f;
    float zoomTo_ = 1.0f;
    float zoomLength_ = 0.0f;
    float zoomPassed_ = 0.0f;

    float shakeStrength_ = 0.0f;
    float shakeLength_ = 0.0f;
    float shakeLeft_ = 0.0f;
    float shakeClock_ = 0.0f;

    Entity look_{};
    float lookLeft_ = 0.0f;
    float lookWeight_ = 0.0f;
    std::optional<Vec3> lookPoint_;
};

/// Moves the game's camera on by `seconds`: reads the world, asks physics
/// what stands in the way and puts the camera object where it belongs.
/// `aspect` is the width of the game's picture over its height.
void AdvanceCamera(RuntimeCameraRig& rig, RuntimeWorld& world, RuntimePhysicsSession& physics, float aspect,
                   double seconds);

} // namespace SagaRuntimeApp
