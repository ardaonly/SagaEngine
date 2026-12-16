// SPDX-License-Identifier: MPL-2.0
/// @file DiligentGpuScopeTimer.cpp
/// @brief GPU timestamps around frames and timing scopes.

#include "SagaEngine/Graphics/Backends/Diligent/Runtime/DiligentGpuScopeTimer.h"

#include "DeviceContext.h"
#include "Query.h"
#include "RenderDevice.h"

#include "SagaEngine/Core/Profiling/GpuProfileTimeline.h"
#include "SagaEngine/Graphics/Frame/GpuTimingAccumulator.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <thread>
#include <vector>

#include "RefCntAutoPtr.hpp"

namespace SagaEngine::Graphics::Backends::Diligent::Runtime
{

namespace
{

/// More records than frames in flight, so the timer only skips a frame when
/// the GPU is far behind.
constexpr std::size_t kFrameRecords = 8;

/// An idle GPU answers in well under a millisecond; this only guards a
/// driver that never does.
constexpr auto kCalibrationTimeout = std::chrono::milliseconds(250);

struct ScopeRecord
{
    std::uint32_t nameId = 0;
    std::uint32_t beginQuery = 0;
    std::uint32_t endQuery = 0;
};

/// One timestamp read back from the GPU.
struct TimestampValue
{
    std::uint64_t counter = 0;
    std::uint64_t frequency = 0;
};

struct FrameRecord
{
    std::vector<::Diligent::RefCntAutoPtr<::Diligent::IQuery>> queries;
    std::uint32_t usedQueries = 0;
    std::vector<ScopeRecord> scopes;
    bool recording = false;
    bool pending = false;
    bool scopeOpen = false;
};

} // namespace

struct DiligentGpuScopeTimer::Impl
{
    ::Diligent::IRenderDevice* device = nullptr;
    ::Diligent::IDeviceContext* context = nullptr;
    bool supported = false;
    std::array<FrameRecord, kFrameRecords> records{};
    std::deque<std::size_t> pendingOrder;
    std::size_t next = 0;
    FrameRecord* active = nullptr;
    Private::GpuTimingAccumulator accumulator;
    Core::GpuProfileTimeline timeline;
    std::vector<Core::GpuProfileSpan> spans;

    /// Writes a timestamp into the record's next query and returns its index.
    [[nodiscard]] bool Stamp(FrameRecord& record, std::uint32_t& index)
    {
        if (record.usedQueries == record.queries.size())
        {
            ::Diligent::QueryDesc desc;
            desc.Name = "Saga GPU timestamp";
            desc.Type = ::Diligent::QUERY_TYPE_TIMESTAMP;
            ::Diligent::RefCntAutoPtr<::Diligent::IQuery> query;
            device->CreateQuery(desc, &query);
            if (!query)
            {
                return false;
            }
            record.queries.push_back(std::move(query));
        }
        index = record.usedQueries++;
        context->EndQuery(record.queries[index]);
        return true;
    }

    /// Reads every timestamp of a finished record. False when any is not
    /// ready yet; nothing is consumed then.
    [[nodiscard]] bool Read(FrameRecord& record, std::vector<TimestampValue>& out)
    {
        out.clear();
        for (std::uint32_t i = 0; i < record.usedQueries; ++i)
        {
            ::Diligent::QueryDataTimestamp data;
            if (!record.queries[i]->GetData(&data, sizeof(data), /*AutoInvalidate=*/false))
            {
                return false;
            }
            out.push_back({data.Counter, data.Frequency});
        }
        return true;
    }

    void CloseScope(FrameRecord& record)
    {
        record.scopeOpen = false;
        std::uint32_t endQuery = 0;
        if (!Stamp(record, endQuery))
        {
            record.scopes.pop_back();
            return;
        }
        record.scopes.back().endQuery = endQuery;
    }

    void Release(FrameRecord& record) noexcept
    {
        for (std::uint32_t i = 0; i < record.usedQueries; ++i)
        {
            record.queries[i]->Invalidate();
        }
        record.usedQueries = 0;
        record.scopes.clear();
        record.pending = false;
        record.recording = false;
        record.scopeOpen = false;
    }

    void ResolveFinished()
    {
        std::vector<TimestampValue> stamps;
        while (!pendingOrder.empty())
        {
            auto& record = records[pendingOrder.front()];
            if (!Read(record, stamps))
            {
                return;
            }
            Private::GpuTimedFrame frame;
            // Query 0 is the frame start, the last one its end.
            frame.beginTicks = stamps.front().counter;
            frame.endTicks = stamps.back().counter;
            frame.ticksPerSecond = stamps.front().frequency;
            spans.clear();
            for (const auto& scope : record.scopes)
            {
                const auto begin = stamps[scope.beginQuery].counter;
                const auto end = stamps[scope.endQuery].counter;
                frame.scopes.push_back({scope.nameId, begin, end});
                spans.push_back({accumulator.Name(scope.nameId), begin, end});
            }
            accumulator.AddFrame(frame, Private::GpuTimingAccumulator::Clock::now());
            timeline.Publish(spans);
            Release(record);
            pendingOrder.pop_front();
        }
    }

    /// Ties GPU ticks to the CPU clock for the profiler, once, at start-up.
    /// It waits for this one timestamp only, never for the whole GPU, and
    /// gives up after a short while; the profiler then has no GPU row.
    void Calibrate()
    {
        ::Diligent::QueryDesc desc;
        desc.Name = "Saga GPU clock calibration";
        desc.Type = ::Diligent::QUERY_TYPE_TIMESTAMP;
        ::Diligent::RefCntAutoPtr<::Diligent::IQuery> query;
        device->CreateQuery(desc, &query);
        if (!query)
        {
            return;
        }
        context->EndQuery(query);
        context->Flush();
        const auto giveUp = std::chrono::steady_clock::now() + kCalibrationTimeout;
        ::Diligent::QueryDataTimestamp stamp;
        while (!query->GetData(&stamp, sizeof(stamp), /*AutoInvalidate=*/true))
        {
            if (std::chrono::steady_clock::now() >= giveUp)
            {
                return;
            }
            std::this_thread::yield();
        }
        timeline.Calibrate("Saga GPU", stamp.Counter, stamp.Frequency);
    }
};

DiligentGpuScopeTimer::DiligentGpuScopeTimer() : m_Impl(std::make_unique<Impl>()) {}

DiligentGpuScopeTimer::~DiligentGpuScopeTimer() = default;

bool DiligentGpuScopeTimer::Initialize(::Diligent::IRenderDevice* device,
                                       ::Diligent::IDeviceContext* context)
{
    Shutdown();
    auto& impl = *m_Impl;
    impl.device = device;
    impl.context = context;
    impl.supported = device != nullptr && context != nullptr &&
                     device->GetDeviceInfo().Features.TimestampQueries ==
                         ::Diligent::DEVICE_FEATURE_STATE_ENABLED;
    impl.accumulator.SetSupported(impl.supported);
    if (impl.supported && !impl.timeline.IsCalibrated())
    {
        impl.Calibrate();
    }
    return impl.supported;
}

void DiligentGpuScopeTimer::Shutdown() noexcept
{
    auto& impl = *m_Impl;
    for (auto& record : impl.records)
    {
        record = FrameRecord{};
    }
    impl.pendingOrder.clear();
    impl.next = 0;
    impl.active = nullptr;
    impl.accumulator.Reset();
    impl.accumulator.SetSupported(false);
    impl.supported = false;
    impl.device = nullptr;
    impl.context = nullptr;
}

void DiligentGpuScopeTimer::BeginFrame()
{
    auto& impl = *m_Impl;
    if (!impl.supported)
    {
        return;
    }
    impl.ResolveFinished();
    impl.active = nullptr;

    auto& record = impl.records[impl.next];
    if (record.pending || record.recording)
    {
        // The GPU is still on frames that far back; leave this one out.
        return;
    }
    impl.next = (impl.next + 1u) % kFrameRecords;
    std::uint32_t frameBegin = 0;
    if (!impl.Stamp(record, frameBegin))
    {
        impl.Release(record);
        return;
    }
    record.recording = true;
    impl.active = &record;
}

void DiligentGpuScopeTimer::EndFrame()
{
    auto& impl = *m_Impl;
    if (!impl.active)
    {
        return;
    }
    auto& record = *impl.active;
    impl.active = nullptr;
    if (record.scopeOpen)
    {
        impl.CloseScope(record);
    }
    std::uint32_t frameEnd = 0;
    if (!impl.Stamp(record, frameEnd))
    {
        impl.Release(record);
        return;
    }
    record.recording = false;
    record.pending = true;
    impl.pendingOrder.push_back(static_cast<std::size_t>(&record - impl.records.data()));
}

void DiligentGpuScopeTimer::BeginScope(std::string_view name)
{
    auto& impl = *m_Impl;
    if (!impl.active || impl.active->scopeOpen || name.empty())
    {
        return;
    }
    auto& record = *impl.active;
    ScopeRecord scope;
    scope.nameId = impl.accumulator.InternName(name);
    if (!impl.Stamp(record, scope.beginQuery))
    {
        return;
    }
    record.scopes.push_back(scope);
    record.scopeOpen = true;
}

void DiligentGpuScopeTimer::EndScope()
{
    auto& impl = *m_Impl;
    if (!impl.active || !impl.active->scopeOpen)
    {
        return;
    }
    impl.CloseScope(*impl.active);
}

bool DiligentGpuScopeTimer::IsSupported() const noexcept
{
    return m_Impl->supported;
}

GraphicsGpuTimingReport DiligentGpuScopeTimer::Report() const
{
    return m_Impl->accumulator.Report();
}

} // namespace SagaEngine::Graphics::Backends::Diligent::Runtime
