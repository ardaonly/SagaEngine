// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Core/Threading/JobSystem.h"

#include <stdexcept>

namespace SagaEngine::Core {
namespace { thread_local JobSystem* currentPool = nullptr; }

bool JobHandle::IsComplete() const {
    return _counter ? _counter->done.load(std::memory_order_acquire) : true;
}

void JobHandle::Wait() const {
    if (!_counter) return;
    _counter->done.wait(false, std::memory_order_acquire);
    if (_counter->error) std::rethrow_exception(_counter->error);
}

JobSystem::JobSystem(size_t threadCount) {
    if (threadCount == 0) {
        threadCount = std::max(1u, std::thread::hardware_concurrency());
    }

    _workers.reserve(threadCount);
    try {
        for (size_t i = 0; i < threadCount; ++i)
            _workers.emplace_back(&JobSystem::WorkerThread, this);
    } catch (...) {
        {
            std::lock_guard lock(_queueMutex);
            _shutdown.store(true, std::memory_order_release);
        }
        _condition.notify_all();
        for (auto& worker : _workers) worker.join();
        throw;
    }
}

JobSystem::~JobSystem() {
    // Change the wait predicate under the same lock as WorkerThread.
    // Otherwise shutdown can notify between the predicate check and sleep.
    {
        std::lock_guard lock(_queueMutex);
        _shutdown.store(true, std::memory_order_release);
    }
    _condition.notify_all();
    for (auto& worker : _workers) {
        if (worker.joinable()) {
            worker.join();
        }
    }
}

void JobSystem::Enqueue(std::function<void()> job) {
    {
        std::unique_lock lock(_queueMutex);
        _jobQueue.push(std::move(job));
        _pendingJobs.fetch_add(1, std::memory_order_relaxed);
    }
    _condition.notify_one();
}

void JobSystem::WorkerThread() {
    currentPool = this;
    while (true) {
        std::function<void()> job;
        {
            std::unique_lock lock(_queueMutex);
            _condition.wait(lock, [this] {
                return _shutdown.load(std::memory_order_acquire) || !_jobQueue.empty();
            });

            if (_shutdown.load(std::memory_order_acquire) && _jobQueue.empty()) {
                return;
            }

            job = std::move(_jobQueue.front());
            _jobQueue.pop();
        }

        job();
        if (_pendingJobs.fetch_sub(1, std::memory_order_acq_rel) == 1) _pendingJobs.notify_all();
    }
}

void JobSystem::WaitForAll() {
    if (currentPool == this) throw std::logic_error("A worker cannot wait for its own job pool");
    while (const auto pending = _pendingJobs.load(std::memory_order_acquire))
        _pendingJobs.wait(pending, std::memory_order_acquire);
}

size_t JobSystem::GetPendingJobCount() const {
    return _pendingJobs.load(std::memory_order_acquire);
}

} // namespace SagaEngine::Core
