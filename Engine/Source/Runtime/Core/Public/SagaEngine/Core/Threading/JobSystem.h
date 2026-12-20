// SPDX-License-Identifier: MPL-2.0
#pragma once

#include <atomic>
#include <exception>
#include <condition_variable>
#include <functional>
#include <memory>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>
#include <cstdint>

namespace SagaEngine::Core {

class JobHandle {
public:
    JobHandle() = default;
    bool IsComplete() const;
    void Wait() const;

private:
    friend class JobSystem;
    struct Completion {
        std::atomic<bool> done{false};
        std::exception_ptr error;
    };
    std::shared_ptr<Completion> _counter;
};

class JobSystem {
public:
    explicit JobSystem(size_t threadCount = 0);
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    template<typename F>
    JobHandle Schedule(F&& job, std::vector<JobHandle> dependencies = {});

    void WaitForAll();
    size_t GetThreadCount() const { return _workers.size(); }
    size_t GetPendingJobCount() const;

private:
    void Enqueue(std::function<void()> job);
    void WorkerThread();

    std::vector<std::thread> _workers;
    std::queue<std::function<void()>> _jobQueue;
    mutable std::mutex _queueMutex;
    std::condition_variable _condition;
    std::atomic<bool> _shutdown{false};
    std::atomic<size_t> _pendingJobs{0};
};

template<typename F>
JobHandle JobSystem::Schedule(F&& job, std::vector<JobHandle> dependencies) {
    auto counter = std::make_shared<JobHandle::Completion>();
    Enqueue([deps = std::move(dependencies), func = std::forward<F>(job), counter]() mutable {
        try {
            for (const auto& dep : deps) dep.Wait();
            func();
        } catch (...) {
            counter->error = std::current_exception();
        }
        counter->done.store(true, std::memory_order_release);
        counter->done.notify_all();
    });

    JobHandle handle;
    handle._counter = counter;
    return handle;
}

} // namespace SagaEngine::Core
