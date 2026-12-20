// SPDX-License-Identifier: MPL-2.0
/// @file ResourceStreamingPipeline.cpp
/// @brief Async resource streaming pipeline implementation.

#include "SagaEngine/Resources/ResourceStreamingPipeline.h"
#include "SagaEngine/Core/Log/Log.h"
#include "SagaEngine/Core/Profiling/ProfilerMacros.h"

#include <algorithm>
#include <chrono>

namespace SagaEngine::Resources {

static constexpr const char* kTag = "ResourceStreaming";

// ─── Resource type names ──────────────────────────────────────────────────────

const char* ResourceTypeToString(ResourceType type) noexcept
{
    switch (type)
    {
    case ResourceType::Mesh:      return "Mesh";
    case ResourceType::Texture:   return "Texture";
    case ResourceType::Material:  return "Material";
    case ResourceType::Audio:     return "Audio";
    case ResourceType::Animation: return "Animation";
    case ResourceType::Config:    return "Config";
    default:                      return "Unknown";
    }
}

// ─── Construction ─────────────────────────────────────────────────────────────

ResourceStreamingPipeline::ResourceStreamingPipeline() = default;

ResourceStreamingPipeline::~ResourceStreamingPipeline()
{
    Shutdown();
}

void ResourceStreamingPipeline::Configure(StreamingPipelineConfig config) noexcept
{
    config_ = config;
    LOG_INFO(kTag, "Streaming pipeline configured: workers=%u, budget=%zuMB",
             config.workerThreadCount, config.memoryBudgetBytes / (1024 * 1024));
}

// ─── Lifecycle ────────────────────────────────────────────────────────────────

void ResourceStreamingPipeline::Start()
{
    if (running_.load())
    {
        LOG_WARN(kTag, "Pipeline already running.");
        return;
    }

    running_.store(true);
    activeWorkers_.store(0);

    const std::uint32_t threadCount = std::max(1u, config_.workerThreadCount);

    for (std::uint32_t i = 0; i < threadCount; ++i)
    {
        workerThreads_.emplace_back(&ResourceStreamingPipeline::WorkerThreadFunc, this);
    }

    LOG_INFO(kTag, "Streaming pipeline started with %u workers.", threadCount);
}

void ResourceStreamingPipeline::Shutdown()
{
    {
        std::lock_guard lock(requestMutex_);
        running_.store(false);
        pending_.clear();
        requestQueue_ = {};
    }
    requestCv_.notify_all();
    for (auto& thread : workerThreads_)
        if (thread.joinable()) thread.join();
    workerThreads_.clear();

    decltype(loadedResources_) retired;
    decltype(completedRequests_) abandoned;
    {
        std::scoped_lock lock(resourceMutex_, completionMutex_);
        retired.swap(loadedResources_);
        abandoned.swap(completedRequests_);
        currentMemoryUsage_ = 0;
        currentTick_ = lastBudgetEnforcementTick_ = 0;
    }
}

std::uint64_t ResourceStreamingPipeline::SubmitRequest(StreamRequest request)
{
    std::scoped_lock lock(requestMutex_, resourceMutex_);
    if (request.assetPath.empty()) return 0;
    if (auto it = loadedResources_.find(request.assetPath); it != loadedResources_.end())
    {
        if (it->second.type != request.type) return 0;
        it->second.lastUsedTick = std::max(currentTick_, request.submitTick);
        return nextRequestId_.fetch_add(1);
    }
    if (auto it = pending_.find(request.assetPath); it != pending_.end())
        return it->second.type == request.type ? it->second.requestId : 0;
    if (pending_.size() >= config_.maxPendingRequests) return 0;
    const auto id = request.requestId = nextRequestId_.fetch_add(1);
    pending_.emplace(request.assetPath, request);
    requestQueue_.push(std::move(request));
    requestCv_.notify_one();
    return id;
}

void ResourceStreamingPipeline::CancelRequest(std::uint64_t requestId)
{
    std::lock_guard lock(requestMutex_);
    std::erase_if(pending_, [=](const auto& item) { return item.second.requestId == requestId; });
    // Also bound the physical heap when cancelled requests outpace workers.
    if (!requestQueue_.empty())
    {
        decltype(requestQueue_) active;
        while (!requestQueue_.empty())
        {
            if (requestQueue_.top().requestId != requestId) active.push(requestQueue_.top());
            requestQueue_.pop();
        }
        requestQueue_.swap(active);
    }
}

std::shared_ptr<const LoadedResource> ResourceStreamingPipeline::GetResource(
    const std::string& assetPath) const
{
    std::unique_lock lock(resourceMutex_);
    auto it = loadedResources_.find(assetPath);
    if (it == loadedResources_.end()) return {};
    it->second.lastUsedTick = currentTick_;
    return std::make_shared<const LoadedResource>(it->second);
}

bool ResourceStreamingPipeline::IsResourceLoaded(const std::string& assetPath) const
{
    std::shared_lock<std::shared_mutex> lock(resourceMutex_);
    return loadedResources_.count(assetPath) > 0;
}

void ResourceStreamingPipeline::SetResourceLodTarget(
    const std::string& assetPath, std::uint32_t targetLod)
{
    std::unique_lock<std::shared_mutex> lock(resourceMutex_);
    auto it = loadedResources_.find(assetPath);
    if (it != loadedResources_.end())
    {
        if (it->second.targetLod == targetLod) return;
        it->second.targetLod = targetLod;
        if (it->second.currentLod != targetLod)
        {
            it->second.lodTransitionProgress = 0.f;
        }
    }
}

// ─── Per-frame updates ────────────────────────────────────────────────────────

void ResourceStreamingPipeline::Tick(std::uint64_t currentTick, float deltaTimeSec)
{
    SAGA_PROFILE_BLOCK("ResourceStreamingPipeline::Tick");
    std::vector<CompletionEntry> ready;
    {
        std::lock_guard lock(completionMutex_);
        ready.swap(completedRequests_);
    }
    {
        std::unique_lock lock(resourceMutex_);
        currentTick_ = currentTick;
    }
    for (auto& entry : ready)
    {
        {
            std::scoped_lock lock(requestMutex_, resourceMutex_);
            const auto it = pending_.find(entry.assetPath);
            if (it == pending_.end() || it->second.requestId != entry.requestId) continue;
            const auto type = it->second.type;
            pending_.erase(it);
            if (entry.data && entry.memoryBytes <= SIZE_MAX - currentMemoryUsage_)
            {
                auto& resource = loadedResources_[entry.assetPath];
                resource.assetPath = entry.assetPath;
                resource.type = type;
                resource.memoryBytes = entry.memoryBytes;
                resource.lastUsedTick = resource.loadedTick = currentTick;
                resource.owner = entry.data;
                resource.data = entry.data.get();
                currentMemoryUsage_ += entry.memoryBytes;
                entry.success = true;
            }
        }
        if (entry.success)
        {
            if (onLoaded_) onLoaded_(entry.requestId, entry.assetPath, entry.data.get());
        }
        else if (onFailed_) onFailed_(entry.requestId, entry.assetPath);
    }

    UpdateLodTransitions(deltaTimeSec, currentTick);

    // Enforce memory budget periodically
    if (currentTick - lastBudgetEnforcementTick_ >= config_.budgetEnforcementTickInterval)
    {
        EnforceMemoryBudget(currentTick);
        lastBudgetEnforcementTick_ = currentTick;
    }
}

// ─── Diagnostics ──────────────────────────────────────────────────────────────

std::size_t ResourceStreamingPipeline::GetPendingRequestCount() const noexcept
{
    std::lock_guard<std::mutex> lock(requestMutex_);
    return pending_.size();
}

std::size_t ResourceStreamingPipeline::GetLoadedResourceCount() const noexcept
{
    std::shared_lock<std::shared_mutex> lock(resourceMutex_);
    return loadedResources_.size();
}

std::size_t ResourceStreamingPipeline::GetCurrentMemoryUsage() const noexcept
{
    std::shared_lock<std::shared_mutex> lock(resourceMutex_);
    return currentMemoryUsage_;
}

std::uint32_t ResourceStreamingPipeline::GetActiveWorkerCount() const noexcept
{
    return activeWorkers_.load();
}

// ─── Worker thread ────────────────────────────────────────────────────────────

void ResourceStreamingPipeline::WorkerThreadFunc()
{
    activeWorkers_.fetch_add(1);

    while (running_.load())
    {
        StreamRequest request;

        {
            std::unique_lock<std::mutex> lock(requestMutex_);
            requestCv_.wait_for(lock, std::chrono::milliseconds(10), [this]()
            {
                return !requestQueue_.empty() || !running_.load();
            });

            if (!running_.load())
                break;

            if (requestQueue_.empty())
                continue;

            request = requestQueue_.top();
            requestQueue_.pop();
            const auto it = pending_.find(request.assetPath);
            if (it == pending_.end() || it->second.requestId != request.requestId) continue;
        }
        CompletionEntry entry{};
        entry.requestId = request.requestId;
        entry.assetPath = request.assetPath;
        try
        {
            if (loadFn_)
            {
                auto release = releaseFn_;
                if (auto* data = loadFn_(request.assetPath, entry.memoryBytes))
                    entry.data = std::shared_ptr<void>(data,
                        [release = std::move(release), bytes = entry.memoryBytes](void* ptr) {
                            if (release) release(ptr, bytes);
                        });
            }
        }
        catch (...) { LOG_WARN(kTag, "Resource load failed: %s", request.assetPath.c_str()); }
        std::lock_guard lock(completionMutex_);
        completedRequests_.push_back(std::move(entry));
    }
    activeWorkers_.fetch_sub(1);
}

// ─── Memory management ────────────────────────────────────────────────────────

void ResourceStreamingPipeline::EnforceMemoryBudget(std::uint64_t currentTick)
{
    SAGA_PROFILE_BLOCK("ResourceStreamingPipeline::EnforceMemoryBudget");

    while (GetCurrentMemoryUsage() > config_.memoryBudgetBytes)
    {
        if (!EvictLruResource())
            break; // Nothing left to evict
    }

    (void)currentTick;
}

bool ResourceStreamingPipeline::EvictLruResource()
{
    std::unique_lock<std::shared_mutex> lock(resourceMutex_);

    if (loadedResources_.empty())
        return false;

    // Find the least recently used resource
    auto lruIt = loadedResources_.end();
    std::uint64_t oldestTick = UINT64_MAX;

    for (auto it = loadedResources_.begin(); it != loadedResources_.end(); ++it)
    {
        if (it->second.lastUsedTick < oldestTick)
        {
            oldestTick = it->second.lastUsedTick;
            lruIt = it;
        }
    }

    if (lruIt == loadedResources_.end())
        return false;

    const std::string path = lruIt->first;
    const std::size_t memoryBytes = lruIt->second.memoryBytes;
    auto retired = std::move(lruIt->second.owner);
    currentMemoryUsage_ -= memoryBytes;
    loadedResources_.erase(lruIt);
    lock.unlock();
    retired.reset();
    if (onEvicted_)
        onEvicted_(path);

    return true;
}

// ─── LOD transitions ──────────────────────────────────────────────────────────

void ResourceStreamingPipeline::UpdateLodTransitions(float deltaTimeSec,
                                                      std::uint64_t currentTick)
{
    SAGA_PROFILE_BLOCK("ResourceStreamingPipeline::UpdateLodTransitions");

    std::unique_lock<std::shared_mutex> lock(resourceMutex_);

    for (auto& [path, resource] : loadedResources_)
    {
        if (resource.currentLod != resource.targetLod &&
            resource.lodTransitionProgress < 1.f)
        {
            resource.lodTransitionProgress +=
                deltaTimeSec / config_.lodTransitionDurationSec;

            if (resource.lodTransitionProgress >= 1.f)
            {
                resource.lodTransitionProgress = 1.f;
                resource.currentLod = resource.targetLod;
            }
        }

        (void)currentTick;
    }
}

} // namespace SagaEngine::Resources
