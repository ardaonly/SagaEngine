// SPDX-License-Identifier: MPL-2.0
#include "PhysicsBenchmark.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace SagaSandbox::Bench
{
using namespace SagaEngine;

void Comparison::Start(Settings settings)
{
    Stop();
    m_error.clear();
    m_results = {};
    m_settings = settings;
    m_steps = 0;
    try
    {
        if (settings.count < 1 || settings.count > 10000 || settings.workers < 0 || settings.workers > 4 ||
            settings.collisionSteps < 1 || settings.collisionSteps > 16)
            throw std::invalid_argument("Invalid benchmark size, worker count or collision steps");

        const int height = settings.mixed ? 4 : 10;
        const int side = int(std::ceil(std::sqrt(double(settings.count) / height)));
        const float spacing = settings.mixed ? 1.35f : 1.7f;
        const float half = side * spacing * 0.5f + 8.f;
        m_bodies.reserve(settings.count + 1);
        Physics::RigidBodyDesc ground;
        ground.type = Physics::BodyType::Static;
        ground.shape = Physics::CollisionShape::Box(half, 0.5f, half);
        ground.position = {0, -0.5f, 0};
        ground.restitution = 0;
        m_bodies.push_back(ground);

        for (int i = 0; i < settings.count; ++i)
        {
            const int column = i / height;
            const float x = (column % side - (side - 1) * 0.5f) * spacing;
            const float z = (column / side - (side - 1) * 0.5f) * spacing;
            Physics::RigidBodyDesc body;
            body.shape = Physics::CollisionShape::Box(0.5f, 0.5f, 0.5f);
            body.position = {x, 0.55f + 1.04f * (i % height), z};
            body.restitution = 0;
            body.allowSleep = settings.sleep;
            if (settings.mixed)
            {
                body.position.y = 2.5f + 1.25f * (i % height);
                body.rotation = Math::Quat::FromAxisAngle(Math::Vec3::Back(), 0.2f * (i % 4));
                if (i % 3 == 1) body.shape = Physics::CollisionShape::Sphere(0.46f);
                if (i % 3 == 2) body.shape = Physics::CollisionShape::Capsule(0.25f, 0.25f);
            }
            m_bodies.push_back(body);
        }

        m_saga = std::make_unique<Physics::PhysicsWorld>();
        m_ids.reserve(m_bodies.size());
        for (const auto& body : m_bodies)
        {
            const auto id = m_saga->AddBody(body);
            if (id == Physics::BodyId::kInvalid) throw std::runtime_error("Saga body creation failed");
            m_ids.push_back(id);
        }
    }
    catch (const std::exception& e)
    {
        Stop();
        m_error = e.what();
    }
}

void Comparison::Stop()
{
    m_jolt.reset();
    m_saga.reset();
    m_ids.clear();
    m_bodies.clear();
}

Pose Comparison::Read(std::size_t index) const
{
    if (m_jolt)
    {
        const auto body = m_jolt->GetBody(m_ids.at(index));
        if (!body) throw std::runtime_error("Lost a Jolt body");
        return {body->position, body->rotation, !body->asleep};
    }
    const auto* body = m_saga->GetBody(m_ids.at(index));
    if (!body) throw std::runtime_error("Lost a Saga body");
    return {body->position, body->rotation, !body->asleep};
}

void Comparison::Tick()
{
    if (!Running()) return;
    try
    {
        using Clock = std::chrono::steady_clock;
        const auto begin = Clock::now();
        if (m_saga) m_saga->Step(StepSeconds);
        else m_jolt->Step();
        const auto elapsed = Clock::now() - begin;
        if (m_steps >= Warmup)
            m_times[m_steps - Warmup] = std::chrono::duration<double, std::milli>(elapsed).count();
        // The live plot reads a bounded sample outside the measured interval.
        for (std::size_t i = 0; i < m_heights.size(); ++i)
            m_heights[i] = i + 1 < m_bodies.size() ? Read(i + 1).position.y : 0.f;
        if (++m_steps == Warmup + Samples) FinishRun();
    }
    catch (const std::exception& e)
    {
        Stop();
        m_error = e.what();
    }
}

void Comparison::FinishRun()
{
    Result result;
    result.lowestCentre = std::numeric_limits<float>::max();
    for (std::size_t i = 1; i < m_bodies.size(); ++i)
    {
        const auto pose = Read(i);
        const auto q = pose.rotation;
        if (!pose.position.IsFinite() || !std::isfinite(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w))
            throw std::runtime_error("Non-finite transform; discarded timing");
        result.active += pose.active ? 1 : 0;
        result.lowestCentre = std::min(result.lowestCentre, pose.position.y);
    }
    std::sort(m_times.begin(), m_times.end());
    result.medianMs = (m_times[Samples / 2 - 1] + m_times[Samples / 2]) * 0.5;
    result.p95Ms = m_times[(95 * Samples + 99) / 100 - 1];
    result.p99Ms = m_times[(99 * Samples + 99) / 100 - 1];
    result.peakMs = m_times.back();
    result.complete = true;
    m_results[InJolt() ? 1 : 0] = result;
    if (m_saga)
    {
        m_saga.reset();
        m_ids.clear();
        m_steps = 0;
        const Physics::RigidBodyWorldConfig config{
            .capacity = static_cast<std::uint32_t>(m_bodies.size()),
            .workers = m_settings.workers,
            .collectContactEvents = false,
            .collisionSteps = m_settings.collisionSteps};
        m_jolt = std::make_unique<Physics::RigidBodyWorld>(config);
        for (const auto& desc : m_bodies)
        {
            const auto id = m_jolt->AddBody(desc);
            if (id == Physics::BodyId::kInvalid) throw std::runtime_error("Jolt body creation failed");
            m_ids.push_back(id);
        }
        m_jolt->OptimizeBroadPhase();
    }
    else Stop();
}
} // namespace SagaSandbox::Bench
