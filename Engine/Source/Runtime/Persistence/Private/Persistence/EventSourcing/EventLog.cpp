// SPDX-License-Identifier: MPL-2.0
#include <SagaEngine/Persistence/EventSourcing/EventLog.h>
#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Core/Profiling/ProfilerMacros.h>
#include <chrono>
#include <thread>
#include <condition_variable>
#include <future>
#include <deque>
#include <algorithm>

namespace SagaEngine::Persistence {

struct EventLog::Impl {
    std::deque<EventRecord> queue;
    std::condition_variable completed;
    uint64_t attempts = 0;
    uint64_t failures = 0;
    bool paused = false;
    std::future<bool> response;
    size_t inFlight = 0;
    std::mutex queueMutex;
    std::condition_variable queueCV;
    std::thread workerThread;
    std::atomic<bool> shutdown{false};
    
    std::atomic<uint64_t> totalEvents{0};
    std::atomic<uint64_t> failedCommits{0};
    std::atomic<float> avgCommitLatencyMs{0.0f};
};

EventLog::EventLog(std::shared_ptr<IDatabase> database, const EventLogConfig& config)
    : _pimpl(std::make_unique<Impl>())
    , _database(std::move(database))
    , _config(config)
{
    if (!_config.batchSize || !_config.maxQueueSize || !_config.commitTimeoutMs || !_database || !_database->IsHealthy()) {
        LOG_ERROR("EventLog", "Invalid database instance");
        return;
    }

    _isHealthy.store(true, std::memory_order_release);
    _pimpl->workerThread = std::thread([this]() { WorkerLoop(); });
    LOG_INFO("EventLog", "Initialized (batch=%u, interval=%ums)", _config.batchSize, _config.flushIntervalMs);
}

EventLog::~EventLog() {
    if (IsHealthy() && !Flush())
        LOG_ERROR("EventLog", "Shutdown with uncommitted events");
    {
        std::lock_guard lock(_pimpl->queueMutex);
        _pimpl->shutdown.store(true, std::memory_order_release);
    }
    _pimpl->queueCV.notify_all();
    if (_pimpl->workerThread.joinable()) {
        _pimpl->workerThread.join();
    }
    LOG_INFO("EventLog", "Shutdown complete (total=%llu, failed=%llu)", 
        _pimpl->totalEvents.load(), _pimpl->failedCommits.load());
}

uint64_t EventLog::Append(const std::string& type, const std::vector<uint8_t>& data, EntityId entityId) {
    if (!IsHealthy() || type.size() > UINT32_MAX || data.size() > UINT32_MAX ||
        (_config.synchronousValidation && (type.empty() || !_database->IsHealthy()))) return 0;

    EventRecord record;
    record.type = type;
    record.data = data;
    record.entityId = entityId;
    record.timestamp = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();

    std::unique_lock lock(_pimpl->queueMutex);
    if (_pimpl->shutdown || _pimpl->queue.size() >= _config.maxQueueSize) return 0;
    const auto seq = _nextSequence.load();
    record.sequenceId = seq;
    _pimpl->queue.emplace_back(std::move(record));
    _nextSequence.store(seq + 1);
    ++_pimpl->totalEvents;
    lock.unlock();
    _pimpl->queueCV.notify_one();
    return seq;
}

bool EventLog::Flush() {
    if (!IsHealthy()) return false;
    std::unique_lock lock(_pimpl->queueMutex);
    const auto target = _nextSequence.load() - 1;
    const auto failures = _pimpl->failures;
    _pimpl->paused = false;
    _pimpl->queueCV.notify_one();
    _pimpl->completed.wait_for(lock, std::chrono::milliseconds(_config.commitTimeoutMs), [&] {
        return _committedSequence.load() >= target || _pimpl->failures != failures || _pimpl->shutdown;
    });
    return _committedSequence.load() >= target;
}

bool EventLog::ReplayFrom(uint64_t sequenceId, EventReplayCallback callback) {
    (void)callback;
    LOG_WARN("EventLog", "Replay from sequence %llu is unsupported by the database contract",
             sequenceId);
    return false;
}

EventLog::Stats EventLog::GetStatistics() const {
    Stats stats;
    stats.totalEvents = _pimpl->totalEvents.load(std::memory_order_acquire);
    {
        std::lock_guard lock(_pimpl->queueMutex);
        stats.pendingEvents = _pimpl->queue.size();
    stats.committedSequence = _committedSequence.load();
    }
    stats.failedCommits = _pimpl->failedCommits.load(std::memory_order_acquire);
    stats.avgCommitLatencyMs = _pimpl->avgCommitLatencyMs.load(std::memory_order_acquire);
    return stats;
}

void EventLog::WorkerLoop() {
    SAGA_PROFILE_BLOCK("EventLog::WorkerLoop");
    std::unique_lock lock(_pimpl->queueMutex);
    for (;;) {
        _pimpl->queueCV.wait(lock, [&] {
            return _pimpl->shutdown || (!_pimpl->paused && !_pimpl->queue.empty());
        });
        if (_pimpl->shutdown) break;
        // Keep the entire prefix charged against capacity until confirmed.
        const size_t count = _pimpl->inFlight ? _pimpl->inFlight :
            std::min<size_t>(_config.batchSize, _pimpl->queue.size());
        std::vector<EventRecord> batch(_pimpl->queue.begin(), _pimpl->queue.begin() + count);
        lock.unlock();
        const auto start = std::chrono::steady_clock::now();
        bool ok = false;
        try { ok = CommitBatch(batch); }
        catch (const std::exception& e) { LOG_ERROR("EventLog", "Commit failed: %s", e.what()); }
        const auto ms = std::chrono::duration<float, std::milli>(
            std::chrono::steady_clock::now() - start).count();
        lock.lock();
        const float average = _pimpl->avgCommitLatencyMs.load();
        _pimpl->avgCommitLatencyMs = average + (ms - average) / static_cast<float>(++_pimpl->attempts);
        if (ok) {
            _committedSequence.store(batch.back().sequenceId);
            _pimpl->queue.erase(_pimpl->queue.begin(), _pimpl->queue.begin() + count);
        } else {
            ++_pimpl->failures;
            _pimpl->failedCommits += count;
            _pimpl->paused = true;
        }
        _pimpl->completed.notify_all();
    }
}

bool EventLog::CommitBatch(std::vector<EventRecord>& batch) {
    SAGA_PROFILE_BLOCK("EventLog::CommitBatch");
    auto waitForReply = [&] {
        if (_pimpl->response.wait_for(std::chrono::milliseconds(_config.commitTimeoutMs)) !=
            std::future_status::ready) return false;
        _pimpl->inFlight = 0;
        return _pimpl->response.get();
    };
    // Preserve the original response across timeouts. Never issue a second
    // write while the database may still complete the first one.
    if (_pimpl->response.valid()) return waitForReply();
    if (!_database->IsHealthy()) return false;

    std::vector<uint8_t> buffer;
    size_t headerSize = sizeof(uint32_t);
    buffer.reserve(headerSize + (batch.size() * 128));

    uint32_t count = static_cast<uint32_t>(batch.size());
    buffer.insert(buffer.end(), 
        reinterpret_cast<const uint8_t*>(&count), 
        reinterpret_cast<const uint8_t*>(&count) + sizeof(count));

    for (const auto& evt : batch) {
        const auto appendField = [&](const auto& field) {
            const auto* first = reinterpret_cast<const uint8_t*>(&field);
            buffer.insert(buffer.end(), first, first + sizeof(field));
        };
        appendField(evt.entityId);
        appendField(evt.timestamp);
        uint32_t typeLen = static_cast<uint32_t>(evt.type.size());
        uint32_t dataLen = static_cast<uint32_t>(evt.data.size());
        
        buffer.insert(buffer.end(), 
            reinterpret_cast<const uint8_t*>(&evt.sequenceId), 
            reinterpret_cast<const uint8_t*>(&evt.sequenceId) + sizeof(evt.sequenceId));
        buffer.insert(buffer.end(), 
            reinterpret_cast<const uint8_t*>(&typeLen), 
            reinterpret_cast<const uint8_t*>(&typeLen) + sizeof(typeLen));
        buffer.insert(buffer.end(), evt.type.begin(), evt.type.end());
        buffer.insert(buffer.end(), 
            reinterpret_cast<const uint8_t*>(&dataLen), 
            reinterpret_cast<const uint8_t*>(&dataLen) + sizeof(dataLen));
        buffer.insert(buffer.end(), evt.data.begin(), evt.data.end());
    }

    auto completion = std::make_shared<std::promise<bool>>();
    auto response = completion->get_future();
    _database->AppendEvent("BATCH_COMMIT_V2", buffer, [completion](DatabaseStatus status) {
        completion->set_value(status.IsSuccess());
    });
    _pimpl->response = std::move(response);
    _pimpl->inFlight = batch.size();
    return waitForReply();
}

} // namespace SagaEngine::Persistence
