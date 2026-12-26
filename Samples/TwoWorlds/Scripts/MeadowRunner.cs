// SPDX-License-Identifier: MIT

using System;
using SagaEngine.Scripting;

namespace TwoWorlds;

/// <summary>
/// A player for a 2D platformer: A and D or the arrow keys run, Space jumps.
/// It speeds up and slows down smoothly, a jump still works a moment after
/// running off a ledge and when Space is pressed just before landing, and
/// letting go of Space early makes a shorter hop. Coming in by a Scene Door,
/// it starts at the door it came through. The camera follows it, and falling
/// below the level sends it back to where it started.
/// </summary>
public sealed class MeadowRunner : SagaBehavior
{
    /// <summary>How fast the player runs.</summary>
    [SagaSetting("m/s", Min = 1, Max = 30)]
    public float RunSpeed = 7;

    /// <summary>How quickly it gets up to speed and stops again.</summary>
    [SagaSetting("m/s", Min = 1, Max = 200)]
    public float Acceleration = 60;

    /// <summary>How high a full jump goes.</summary>
    [SagaSetting("m", Min = 0.2f, Max = 12)]
    public float JumpHeight = 3;

    /// <summary>How many more jumps it has in the air: 1 for a double jump.</summary>
    [SagaSetting(Min = 0, Max = 3)]
    public int AirJumps = 0;

    /// <summary>How long after leaving a ledge a jump still works.</summary>
    [SagaSetting("s", Min = 0, Max = 0.5f)]
    public float LedgeTime = 0.1f;

    /// <summary>How long before landing a press of Space still jumps.</summary>
    [SagaSetting("s", Min = 0, Max = 0.5f)]
    public float EarlyJumpTime = 0.12f;

    /// <summary>Below this height the player has fallen out of the level.</summary>
    [SagaSetting("m", Min = -200, Max = 0)]
    public float FallHeight = -20;

    private const float FallGravity = 1.7f;
    private const float MaxFallSpeed = 30;
    private GameObject? view;
    private Vector3 viewOffset;
    private Vector3 start;
    private float speedX;
    private float speedY;
    private float sinceGround = 10;
    private float sinceJumpPress = 10;
    private int airJumpsLeft;
    private bool grounded;
    private bool rising;

    public override void OnStart()
    {
        ArriveAtEntry();
        start = Self.Position;
        // A new scene starts again from its own start, not from another
        // scene's checkpoint.
        Shared.Set("start.x", start.X);
        Shared.Set("start.y", start.Y);
        Shared.Set("start.z", start.Z);
        Shared.Set("start.set", 1);
        Shared.Set("checkpoint.set", 0);
        view = World.Find("main-camera");
        if (view.IsValid)
        {
            viewOffset = new Vector3(0, view.Position.Y - Self.Position.Y, view.Position.Z - Self.Position.Z);
            view.Position = Self.Position + viewOffset;
        }
    }

    public override void OnUpdate(float deltaTime)
    {
        if (!(deltaTime > 0)) return;
        var target = Input.Vector("Move").X * RunSpeed;
        var step = Acceleration * deltaTime;
        speedX = MathF.Abs(target - speedX) <= step ? target : speedX + MathF.Sign(target - speedX) * step;

        sinceJumpPress = Input.IsPressed("Jump") ? 0 : sinceJumpPress + deltaTime;
        sinceGround = grounded ? 0 : sinceGround + deltaTime;
        if (grounded) airJumpsLeft = AirJumps;
        var gravity = Gravity;
        var jumpSpeed = MathF.Sqrt(2 * gravity * JumpHeight);
        if (sinceJumpPress <= EarlyJumpTime)
        {
            if (sinceGround <= LedgeTime)
            {
                speedY = jumpSpeed;
                sinceGround = 10;
                sinceJumpPress = 10;
                rising = true;
            }
            else if (airJumpsLeft > 0)
            {
                speedY = jumpSpeed;
                airJumpsLeft--;
                sinceJumpPress = 10;
                rising = true;
            }
        }
        // Letting go of Space on the way up ends the jump early.
        if (rising && speedY > 0 && !Input.IsHeld("Jump"))
        {
            speedY *= 0.45f;
            rising = false;
        }
        speedY -= gravity * (speedY < 0 ? FallGravity : 1) * deltaTime;
        speedY = MathF.Max(speedY, -MaxFallSpeed);

        var moved = Self.Walk(speedX * deltaTime, speedY * deltaTime, 0);
        grounded = moved.Grounded;
        if (moved.HitCeiling && speedY > 0) speedY = 0;
        if (grounded && speedY < 0)
        {
            speedY = 0;
            rising = false;
        }

        if (Self.Position.Y < FallHeight)
        {
            Self.Position = start;
            speedX = 0;
            speedY = 0;
            Shared.Change("falls", 1);
        }
        // A camera with a 2D camera setting of its own follows by that instead.
        if (view is { IsValid: true })
        {
            view.Position = Vector3.Lerp(view.Position, Self.Position + viewOffset, MathF.Min(1, 8 * deltaTime));
        }
    }
}
