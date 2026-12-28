// SPDX-License-Identifier: MPL-2.0
/// @file Physics2DWorld.h
/// @brief The physics of a 2D scene: bodies on the X/Y plane, run on Box2D.
///
/// Layer  : SagaEngine / Physics
/// Purpose: A 2D scene's bodies move on the X/Y plane and turn only around
///          Z. PhysicsWorld can hold 3D bodies on a plane, but a 2D game
///          needs shapes that only exist in 2D (convex polygons, edges),
///          platforms that are solid from one side only and a character
///          mover that slides along slopes and walls. This world gives
///          those, on Box2D, behind the engine's own types: Box2D does not
///          appear in this header.
///
/// Design rules:
///   - Units are meters, seconds and kilograms; +Y is up, gravity pulls -Y.
///   - Handles are the engine's own numbers. Removed handles are never reused.
///   - One body holds one collider; an edge collider becomes one segment
///     per pair of points, all on the same body.
///   - Triggers are Box2D sensors: they report what overlaps them and never
///     push or block anything, including character moves and ray casts
///     that leave triggers out.
///   - A one-way platform blocks what comes from above it (its own +Y side)
///     and lets everything through from below and from the sides.
///   - Joints tie two bodies together, or one to a fixed point; a joint
///     with a break force goes away when pulled harder than that.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

namespace SagaEngine::Physics
{

struct Vec2f
{
    float x = 0.0f;
    float y = 0.0f;

    bool operator==(const Vec2f&) const = default;
};

enum class Body2DType : std::uint8_t
{
    Static,     ///< Never moves by itself; moved only by hand.
    Kinematic,  ///< Moves at the velocity it is given and pushes dynamic bodies.
    Dynamic,    ///< Falls, collides and is pushed.
};

enum class Shape2DType : std::uint8_t
{
    Box,
    Circle,
    Capsule,  ///< Upright: two half circles joined along the body's local Y.
    Polygon,  ///< Convex, 3 to 8 points. A concave outline becomes its hull.
    Edge,     ///< A line through 2 or more points, solid from both sides.
};

/// The most points a polygon collider may have.
inline constexpr std::size_t kMaxPolygon2DPoints = 8;
/// The most points an edge collider may have.
inline constexpr std::size_t kMaxEdge2DPoints = 256;

/// A collider's shape in body space.
struct Shape2DDesc
{
    Shape2DType type = Shape2DType::Box;
    Vec2f halfSize{0.5f, 0.5f};   ///< Box.
    float radius = 0.5f;          ///< Circle and Capsule.
    float halfHeight = 0.5f;      ///< Capsule: half the distance between its two circle centers.
    Vec2f offset{};               ///< Where the shape's center sits on the body.
    /// Polygon and Edge, in body space; the offset is added to each point.
    std::vector<Vec2f> points;
};

struct Body2DDesc
{
    Body2DType type = Body2DType::Dynamic;
    Shape2DDesc shape;
    Vec2f position{};
    float angle = 0.0f;           ///< Radians around Z, counterclockwise.
    float mass = 1.0f;            ///< Dynamic bodies only, kilograms.
    float friction = 0.5f;
    float restitution = 0.0f;     ///< Bounce, 0 to 1.
    float linearDamping = 0.0f;
    float angularDamping = 0.0f;
    float gravityScale = 1.0f;
    bool fixedRotation = false;
    bool isTrigger = false;
    /// Solid only for what comes from above the body (its local +Y side).
    bool oneWay = false;
    /// Swept against static bodies every step, for fast small objects.
    bool bullet = false;
    std::uint32_t layers = 1u;           ///< Which layers the body is on.
    std::uint32_t collidesWith = ~0u;    ///< Which layers it touches.
    std::uint32_t userData = 0;          ///< Handed back by queries and contacts.
};

enum class Body2DId : std::uint32_t
{
    kInvalid = 0,
};

struct Body2DState
{
    Body2DType type = Body2DType::Static;
    Vec2f position{};
    float angle = 0.0f;
    Vec2f velocity{};
    float angularVelocity = 0.0f;
    float gravityScale = 1.0f;
    bool awake = false;
    std::uint32_t userData = 0;
};

struct Ray2DHit
{
    bool hit = false;
    Body2DId body = Body2DId::kInvalid;
    std::uint32_t userData = 0;
    Vec2f point{};
    Vec2f normal{};
    float distance = 0.0f;
};

/// What a character move did. The character is an upright capsule.
struct Character2DMove
{
    Vec2f position{};
    Vec2f groundNormal{0.0f, 1.0f};
    bool grounded = false;
    bool hitWall = false;
    bool hitCeiling = false;
    /// The body it stands on, so a moving platform can carry it.
    Body2DId ground = Body2DId::kInvalid;
};

struct Character2DSettings
{
    float radius = 0.35f;
    float halfHeight = 0.55f;  ///< Half the distance between the capsule's circle centers.
    /// Where the capsule's center sits from the character's position.
    Vec2f offset{};
    /// Surfaces at most this steep count as ground: 0.7 is about 45 degrees.
    float minGroundNormalY = 0.7f;
    /// The character's own body, left out of the move.
    Body2DId self = Body2DId::kInvalid;
    std::uint32_t collidesWith = ~0u;
};

enum class Joint2DType : std::uint8_t
{
    Hinge,     ///< Turns around one point: a door, a pendulum, a flipper.
    Distance,  ///< Keeps two points apart: a rod, a spring, or with a limit a rope.
    Slider,    ///< Moves along one line and does not turn: a lift, a piston.
    Wheel,     ///< Turns freely and rides a sprung line: a car's wheel.
    Weld,      ///< Holds two bodies together, rigid or springy.
};

/// A joint between two bodies, or between a body and a fixed point in the
/// world. Places and directions are in world space, as the bodies stand
/// when the joint is made.
struct Joint2DDesc
{
    Joint2DType type = Joint2DType::Hinge;
    /// The body that hangs, turns or rides: the door, the wheel.
    Body2DId bodyA = Body2DId::kInvalid;
    /// What it hangs on: the frame, the car. kInvalid pins bodyA to a fixed
    /// point in the world instead.
    Body2DId bodyB = Body2DId::kInvalid;
    /// Where the joint is. Distance: the point on bodyA.
    Vec2f anchor{};
    /// Distance only: the point on bodyB, or on the world.
    Vec2f anchorB{};
    /// Slider and Wheel: the line bodyA moves along, which turns with bodyB.
    /// Need not be unit length.
    Vec2f axis{1.0f, 0.0f};
    /// Whether the two bodies still collide with each other.
    bool collideConnected = false;
    /// Hinge: angles in radians from how it was made (at most about ±178
    /// degrees). Slider and Wheel: meters along the axis. Distance: the
    /// shortest and longest it may get.
    bool limit = false;
    float lower = 0.0f;
    float upper = 0.0f;
    /// Hinge and Wheel turn at motorSpeed radians per second with up to
    /// maxMotorForce N·m; Slider and Distance move at meters per second
    /// with up to maxMotorForce newtons.
    bool motor = false;
    float motorSpeed = 0.0f;
    float maxMotorForce = 0.0f;
    /// A spring back to how the joint was made, cycles per second; 0 is
    /// none (rigid for Distance and Weld). A Distance joint with a limit and
    /// no spring is a rope: slack until it is longer than `upper`.
    float springHertz = 0.0f;
    /// 0 bounces forever, 1 settles without overshooting.
    float springDamping = 0.7f;
    /// The joint breaks when it pulls harder than this, newtons or N·m.
    /// 0 never breaks.
    float breakForce = 0.0f;
    float breakTorque = 0.0f;
};

enum class Joint2DId : std::uint32_t
{
    kInvalid = 0,
};

struct Joint2DState
{
    Joint2DType type = Joint2DType::Hinge;
    Body2DId bodyA = Body2DId::kInvalid;
    Body2DId bodyB = Body2DId::kInvalid;
    /// Hinge and Weld: how far bodyA has turned against bodyB since the
    /// joint was made, radians.
    float angle = 0.0f;
    /// Slider and Wheel: how far bodyA has moved along the axis, meters.
    /// Distance: its length now.
    float translation = 0.0f;
    /// What the joint pulls with now, newtons and N·m.
    Vec2f force{};
    float torque = 0.0f;
};

struct Physics2DConfig
{
    Vec2f gravity{0.0f, -9.81f};
    /// Solver sub-steps per Step; Box2D recommends 4.
    int subSteps = 4;
};

class Physics2DWorld
{
public:
    explicit Physics2DWorld(const Physics2DConfig& config = {});
    ~Physics2DWorld();
    Physics2DWorld(const Physics2DWorld&) = delete;
    Physics2DWorld& operator=(const Physics2DWorld&) = delete;
    Physics2DWorld(Physics2DWorld&&) noexcept;
    Physics2DWorld& operator=(Physics2DWorld&&) noexcept;

    /// Adds a body; kInvalid when its shape is degenerate or not finite.
    [[nodiscard]] Body2DId AddBody(const Body2DDesc& desc);
    void RemoveBody(Body2DId id);
    [[nodiscard]] bool Contains(Body2DId id) const noexcept;
    [[nodiscard]] std::optional<Body2DState> State(Body2DId id) const;
    [[nodiscard]] std::size_t BodyCount() const noexcept;

    /// Teleports a body. Dynamic bodies keep their velocity.
    void SetTransform(Body2DId id, Vec2f position, float angle);
    /// Moves a kinematic body to `position` and `angle` over the next step,
    /// by velocity, so what it bumps into is pushed.
    void MoveKinematic(Body2DId id, Vec2f position, float angle, float stepSeconds);
    void SetLinearVelocity(Body2DId id, Vec2f velocity);
    void SetAngularVelocity(Body2DId id, float radiansPerSecond);
    /// Newtons, over the next step.
    void ApplyForce(Body2DId id, Vec2f force);
    void ApplyForceAtPoint(Body2DId id, Vec2f force, Vec2f point);
    /// An instant change of momentum (N·s): a jump or a hit.
    void ApplyImpulse(Body2DId id, Vec2f impulse);
    void ApplyImpulseAtPoint(Body2DId id, Vec2f impulse, Vec2f point);
    /// N·m around Z, over the next step.
    void ApplyTorque(Body2DId id, float torque);
    void SetGravityScale(Body2DId id, float scale);
    /// Puts a dynamic body to sleep, still, or wakes it.
    void SetAwake(Body2DId id, bool awake);
    void SetLayers(Body2DId id, std::uint32_t layers, std::uint32_t collidesWith);

    void Step(float seconds);

    /// The closest body along the ray, leaving out `ignore` and, unless asked
    /// for, triggers. `direction` need not be unit length.
    [[nodiscard]] Ray2DHit Raycast(Vec2f origin, Vec2f direction, float maxDistance,
        std::uint32_t layers = ~0u, Body2DId ignore = Body2DId::kInvalid,
        bool includeTriggers = false) const;
    /// Bodies whose collider overlaps the circle, triggers left out.
    [[nodiscard]] std::vector<Body2DId> OverlapCircle(Vec2f centre, float radius,
        std::uint32_t layers = ~0u, Body2DId ignore = Body2DId::kInvalid) const;
    /// Bodies touching `id` now: solid contacts, and triggers it is inside
    /// or, for a trigger, what is inside it.
    [[nodiscard]] std::vector<Body2DId> Touching(Body2DId id) const;
    [[nodiscard]] std::uint32_t UserData(Body2DId id) const noexcept;
    /// Whether the body rests on something below it: a solid contact whose
    /// surface faces up at least `minNormalY` (0.7 is about 45 degrees).
    [[nodiscard]] bool Grounded(Body2DId id, float minNormalY = 0.7f) const;

    /// Walks an upright capsule from `position` by `displacement`, sliding
    /// along what it meets and never passing through it. The character's
    /// own body (settings.self) is left out of the move and put at the new
    /// position; the capsule sits at settings.offset from it.
    [[nodiscard]] Character2DMove MoveCharacter(Vec2f position, Vec2f displacement,
        const Character2DSettings& settings);

    /// Adds a joint; kInvalid when a body is missing, both are the same, or
    /// a value is not finite. Removing a body removes its joints.
    [[nodiscard]] Joint2DId AddJoint(const Joint2DDesc& desc);
    void RemoveJoint(Joint2DId id);
    [[nodiscard]] bool ContainsJoint(Joint2DId id) const noexcept;
    [[nodiscard]] std::size_t JointCount() const noexcept;
    [[nodiscard]] std::optional<Joint2DState> JointState(Joint2DId id) const;
    /// Turns a joint's motor on or off. Weld joints have none.
    void SetJointMotor(Joint2DId id, bool on, float speed, float maxForce);
    /// The joints that broke in the steps since the last call, oldest first.
    /// They are already gone.
    [[nodiscard]] std::vector<Joint2DId> TakeBrokenJoints();

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace SagaEngine::Physics
