// SPDX-License-Identifier: MPL-2.0
#include "SagaEngine/Persistence/Backends/PostgreSQL/PostgreSQLImpl.h"
#include <SagaEngine/Core/Log/Log.h>
#include <SagaEngine/Core/Profiling/ProfilerMacros.h>
#include <pqxx/pqxx>
#include <queue>
#include <thread>
#include <chrono>
#include <mutex>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <optional>

namespace {

using SagaEngine::Persistence::ComponentTypeId;
using SagaEngine::Persistence::DatabaseError;
using SagaEngine::Persistence::DatabaseStatus;

[[nodiscard]] DatabaseStatus Failure(DatabaseError error, std::string message)
{
    return DatabaseStatus::Failure(error, std::move(message));
}

[[nodiscard]] std::vector<std::byte> EncodeComponentTypes(
    const std::vector<ComponentTypeId>& componentTypes)
{
    std::vector<std::byte> encoded(componentTypes.size() * sizeof(ComponentTypeId));
    if (!encoded.empty()) {
        std::memcpy(encoded.data(), componentTypes.data(), encoded.size());
    }
    return encoded;
}

[[nodiscard]] std::optional<std::vector<ComponentTypeId>> DecodeComponentTypes(
    const pqxx::bytes& encoded)
{
    if ((encoded.size() % sizeof(ComponentTypeId)) != 0) {
        return std::nullopt;
    }
    std::vector<ComponentTypeId> result(encoded.size() / sizeof(ComponentTypeId));
    if (!encoded.empty()) {
        std::memcpy(result.data(), encoded.data(), encoded.size());
    }
    return result;
}

} // namespace

namespace SagaEngine::Persistence {

struct PostgreSQLDatabase::Impl {
    struct WriteRequest {
        bool erase = false;
        EntitySnapshot snapshot;
        DatabaseCallback callback;
        uint64_t enqueueTime;
    };
    
    std::vector<std::unique_ptr<pqxx::connection>> connectionPool;
    std::mutex poolMutex;
    std::queue<WriteRequest> writeQueue;
    std::mutex queueMutex;
    std::condition_variable queueCV;
    std::thread workerThread;
    std::atomic<bool> shutdown{false};
    std::atomic<uint32_t> pendingWrites{0};
    std::mutex latencyMutex;
    uint64_t reads = 0, writes = 0;
    float avgReadLatencyMs = 0, avgWriteLatencyMs = 0;
    void Measure(float sample, bool read) {
        std::lock_guard lock(latencyMutex);
        auto& mean = read ? avgReadLatencyMs : avgWriteLatencyMs;
        auto& count = read ? reads : writes;
        mean += (sample - mean) / static_cast<float>(++count);
    }
    DatabaseStatus Enqueue(WriteRequest request, uint32_t capacity) {
        {
            std::lock_guard lock(queueMutex);
            if (shutdown) return Failure(DatabaseError::Cancelled, "Database is shutting down");
            if (pendingWrites >= capacity) return Failure(DatabaseError::QueueFull, "Write queue full");
            writeQueue.push(std::move(request));
            ++pendingWrites;
        }
        queueCV.notify_one();
        return DatabaseStatus::Success();
    }
    
    bool InitializeSchema(pqxx::connection& conn) {
        try {
            pqxx::work txn{conn};
            
            txn.exec(R"(
                CREATE TABLE IF NOT EXISTS entities (
                    entity_id BIGINT PRIMARY KEY,
                    version BIGINT NOT NULL DEFAULT 1,
                    source_timestamp BIGINT NOT NULL DEFAULT 0,
                    snapshot_data BYTEA NOT NULL DEFAULT '\x'::bytea,
                    component_types BYTEA NOT NULL DEFAULT '\x'::bytea,
                    created_at TIMESTAMPTZ DEFAULT NOW(),
                    updated_at TIMESTAMPTZ DEFAULT NOW(),
                    is_deleted BOOLEAN NOT NULL DEFAULT FALSE
                )
            )");

            txn.exec("ALTER TABLE entities ADD COLUMN IF NOT EXISTS source_timestamp BIGINT NOT NULL DEFAULT 0");
            txn.exec("ALTER TABLE entities ADD COLUMN IF NOT EXISTS snapshot_data BYTEA NOT NULL DEFAULT '\\x'::bytea");
            txn.exec("ALTER TABLE entities ADD COLUMN IF NOT EXISTS component_types BYTEA NOT NULL DEFAULT '\\x'::bytea");
            
            txn.exec(R"(
                CREATE TABLE IF NOT EXISTS components (
                    id BIGSERIAL PRIMARY KEY,
                    entity_id BIGINT NOT NULL REFERENCES entities(entity_id) ON DELETE CASCADE,
                    component_type INTEGER NOT NULL,
                    component_data BYTEA NOT NULL,
                    version BIGINT NOT NULL DEFAULT 1,
                    created_at TIMESTAMPTZ DEFAULT NOW(),
                    UNIQUE(entity_id, component_type)
                )
            )");
            
            txn.exec(R"(
                CREATE TABLE IF NOT EXISTS event_log (
                    event_id BIGSERIAL PRIMARY KEY,
                    event_type VARCHAR(255) NOT NULL,
                    event_data BYTEA NOT NULL,
                    timestamp TIMESTAMPTZ DEFAULT NOW(),
                    entity_id BIGINT
                )
            )");
            
            txn.exec(R"(
                CREATE INDEX IF NOT EXISTS idx_components_entity ON components(entity_id)
            )");
            
            txn.exec(R"(
                CREATE INDEX IF NOT EXISTS idx_event_log_timestamp ON event_log(timestamp)
            )");
            
            txn.commit();
            return true;
        }
        catch (const std::exception& e) {
            LOG_ERROR("PostgreSQL", "Schema init failed: %s", e.what());
            return false;
        }
    }
};

PostgreSQLDatabase::PostgreSQLDatabase(const PersistenceConfig& config)
    : _pimpl(std::make_unique<Impl>())
    , _config(config)
{
}

PostgreSQLDatabase::~PostgreSQLDatabase() {
    Shutdown();
}

bool PostgreSQLDatabase::Initialize() {
    SAGA_PROFILE_BLOCK("PostgreSQL::Initialize");

    if (IsHealthy()) return true;
    _pimpl->shutdown.store(false, std::memory_order_release);
    _pimpl->connectionPool.clear();
    
    try {
        for (uint32_t i = 0; i < _config.maxConnectionPool && i < 1; ++i) {
            auto conn = std::make_unique<pqxx::connection>(_config.connectionString.c_str());
            if (conn->is_open()) {
                _pimpl->connectionPool.push_back(std::move(conn));
            }
        }
        
        if (_pimpl->connectionPool.empty()) {
            LOG_ERROR("PostgreSQL", "Failed to create database connections");
            return false;
        }
        
        if (!_pimpl->InitializeSchema(*_pimpl->connectionPool[0])) {
            return false;
        }
        
        _pimpl->workerThread = std::thread([this]() {
            ProcessWriteQueue();
        });
        
        _isHealthy.store(true, std::memory_order_release);
        LOG_INFO("PostgreSQL", "Initialized (pool=%zu)", _pimpl->connectionPool.size());
        return true;
    }
    catch (const std::exception& e) {
        LOG_ERROR("PostgreSQL", "Initialization failed: %s", e.what());
        return false;
    }
}

void PostgreSQLDatabase::Shutdown() {
    SAGA_PROFILE_BLOCK("PostgreSQL::Shutdown");

    _isHealthy.store(false, std::memory_order_release);
    {
        std::lock_guard lock(_pimpl->queueMutex);
        _pimpl->shutdown.store(true, std::memory_order_release);
    }
    _pimpl->queueCV.notify_all();
    
    if (_pimpl->workerThread.joinable()) {
        _pimpl->workerThread.join();
    }
    
    _pimpl->connectionPool.clear();

    LOG_INFO("PostgreSQL", "Shutdown (writes=%llu, errors=%llu)",
        _totalWrites.load(), _totalErrors.load());
}

void PostgreSQLDatabase::WriteEntity(const EntitySnapshot& snapshot, DatabaseCallback cb) {
    SAGA_PROFILE_BLOCK("PostgreSQL::WriteEntity");
    
    if (!_isHealthy.load(std::memory_order_acquire)) {
        if (cb) cb(Failure(DatabaseError::NotInitialized, "Database is not initialized"));
        _totalErrors.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    
    Impl::WriteRequest request;
    request.snapshot = snapshot;
    request.callback = cb;
    request.enqueueTime = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    auto status = _pimpl->Enqueue(std::move(request), _config.writeQueueSize);
    if (!status) {
        ++_totalErrors;
        if (cb) cb(std::move(status));
    }
}

void PostgreSQLDatabase::ReadEntity(EntityId entityId, EntityReadCallback cb) {
    SAGA_PROFILE_BLOCK("PostgreSQL::ReadEntity");

    if (!IsHealthy()) {
        if (cb) cb(Failure(DatabaseError::NotInitialized, "Database is not initialized"), std::nullopt);
        _totalErrors.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    auto startTime = std::chrono::steady_clock::now();
    
    DatabaseStatus status;
    std::optional<EntitySnapshot> value;
    auto complete = [&](DatabaseStatus result, std::optional<EntitySnapshot> data) {
        status = std::move(result);
        value = std::move(data);
    };
    [&] {
        try {
            std::lock_guard<std::mutex> lock(_pimpl->poolMutex);

            if (_pimpl->connectionPool.empty()) {
                complete(Failure(DatabaseError::BackendFailure, "No database connections"), std::nullopt);
                _totalErrors.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            pqxx::work txn{*_pimpl->connectionPool[0]};

            pqxx::result result = txn.exec_params(
                "SELECT entity_id, version, source_timestamp, snapshot_data, component_types "
                "FROM entities WHERE entity_id = $1 AND is_deleted = FALSE",
                static_cast<int64_t>(entityId)
            );

            auto endTime = std::chrono::steady_clock::now();
            float latency = std::chrono::duration<float, std::milli>(endTime - startTime).count();
            _pimpl->Measure(latency, true);
            _totalReads.fetch_add(1, std::memory_order_relaxed);

            if (result.empty()) {
                complete(Failure(DatabaseError::NotFound, "Entity was not found"), std::nullopt);
                return;
            }

            const auto data = result[0]["snapshot_data"].as<pqxx::bytes>();
            const auto encodedTypes = result[0]["component_types"].as<pqxx::bytes>();
            auto componentTypes = DecodeComponentTypes(encodedTypes);
            if (!componentTypes) {
                complete(Failure(DatabaseError::InvalidData, "Stored component type data is invalid"), std::nullopt);
                _totalErrors.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            EntitySnapshot snapshot;
            snapshot.entityId = result[0]["entity_id"].as<EntityId>();
            snapshot.version = result[0]["version"].as<uint64_t>();
            snapshot.timestamp = result[0]["source_timestamp"].as<uint64_t>();
            snapshot.data.reserve(data.size());
            for (const auto value : data) snapshot.data.push_back(std::to_integer<uint8_t>(value));
            snapshot.componentTypes = std::move(*componentTypes);
            complete(DatabaseStatus::Success(), std::move(snapshot));
        }
        catch (const std::exception& e) {
            LOG_ERROR("PostgreSQL", "Read failed: %s", e.what());
            complete(Failure(DatabaseError::BackendFailure, e.what()), std::nullopt);
            _totalErrors.fetch_add(1, std::memory_order_relaxed);
        }
    }();
    if (cb) cb(std::move(status), std::move(value));
}

void PostgreSQLDatabase::DeleteEntity(EntityId entityId, DatabaseCallback cb) {
    SAGA_PROFILE_BLOCK("PostgreSQL::DeleteEntity");

    if (!IsHealthy()) {
        if (cb) cb(Failure(DatabaseError::NotInitialized, "Database is not initialized"));
        _totalErrors.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    Impl::WriteRequest request;
    request.snapshot.entityId = entityId;
    request.erase = true;
    request.callback = cb;
    request.enqueueTime = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    auto status = _pimpl->Enqueue(std::move(request), _config.writeQueueSize);
    if (!status) {
        ++_totalErrors;
        if (cb) cb(std::move(status));
    }
}

void PostgreSQLDatabase::AppendEvent(const std::string& type, const std::vector<uint8_t>& data, DatabaseCallback cb) {
    SAGA_PROFILE_BLOCK("PostgreSQL::AppendEvent");

    if (!IsHealthy()) {
        if (cb) cb(Failure(DatabaseError::NotInitialized, "Database is not initialized"));
        _totalErrors.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    DatabaseStatus status;
    auto complete = [&](DatabaseStatus result) { status = std::move(result); };
    [&] {
        try {
            std::lock_guard<std::mutex> lock(_pimpl->poolMutex);

            if (_pimpl->connectionPool.empty()) {
                complete(Failure(DatabaseError::BackendFailure, "No database connections"));
                _totalErrors.fetch_add(1, std::memory_order_relaxed);
                return;
            }

            pqxx::work txn{*_pimpl->connectionPool[0]};

            pqxx::bytes_view dataView(
                reinterpret_cast<const std::byte*>(data.data()),
                data.size()
            );

            txn.exec_params(
                "INSERT INTO event_log (event_type, event_data) VALUES ($1, $2)",
                type,
                dataView
            );

            txn.commit();
            _totalWrites.fetch_add(1, std::memory_order_relaxed);

            complete(DatabaseStatus::Success());
        }
        catch (const std::exception& e) {
            LOG_ERROR("PostgreSQL", "AppendEvent failed: %s", e.what());
            complete(Failure(DatabaseError::BackendFailure, e.what()));
            _totalErrors.fetch_add(1, std::memory_order_relaxed);
        }
    }();
    if (cb) cb(std::move(status));
}

void PostgreSQLDatabase::ClearTestData(EntityId minId, EntityId maxId) {
    SAGA_PROFILE_BLOCK("PostgreSQL::ClearTestData");
    
    if (!_isHealthy.load(std::memory_order_acquire)) {
        LOG_WARN("PostgreSQL", "Cannot clear test data - database not healthy");
        return;
    }
    
    try {
        std::lock_guard<std::mutex> lock(_pimpl->poolMutex);
        
        if (_pimpl->connectionPool.empty()) {
            LOG_WARN("PostgreSQL", "No connections available for cleanup");
            return;
        }
        
        pqxx::work txn{*_pimpl->connectionPool[0]};
        
        txn.exec_params(
            "DELETE FROM components WHERE entity_id >= $1 AND entity_id < $2",
            static_cast<int64_t>(minId),
            static_cast<int64_t>(maxId)
        );

        txn.exec_params(
            "DELETE FROM entities WHERE entity_id >= $1 AND entity_id < $2",
            static_cast<int64_t>(minId),
            static_cast<int64_t>(maxId)
        );
        
        txn.commit();
        
        LOG_DEBUG("PostgreSQL", "Cleared test  [%u, %u)", minId, maxId);
    }
    catch (const std::exception& e) {
        LOG_ERROR("PostgreSQL", "ClearTestData failed: %s", e.what());
    }
}

void PostgreSQLDatabase::ProcessWriteQueue() {
    SAGA_PROFILE_BLOCK("PostgreSQL::WorkerThread");
    
    while (true) {
        Impl::WriteRequest request;
        
        {
            std::unique_lock<std::mutex> lock(_pimpl->queueMutex);
            _pimpl->queueCV.wait_for(lock, std::chrono::milliseconds(100), [this]() {
                return !_pimpl->writeQueue.empty() || _pimpl->shutdown.load(std::memory_order_acquire);
            });
            
            if (_pimpl->writeQueue.empty()) {
                if (_pimpl->shutdown.load(std::memory_order_acquire)) break;
                continue;
            }
            
            request = std::move(_pimpl->writeQueue.front());
            _pimpl->writeQueue.pop();
        }
        
        auto startTime = std::chrono::steady_clock::now();
        bool success = false;
        std::string error;
        
        try {
            std::lock_guard<std::mutex> lock(_pimpl->poolMutex);
            
            if (_pimpl->connectionPool.empty()) {
                error = "No connections";
            } else {
                pqxx::work txn{*_pimpl->connectionPool[0]};

                if (request.erase) {
                    txn.exec_params("UPDATE entities SET is_deleted = TRUE, updated_at = NOW() WHERE entity_id = $1",
                                    static_cast<int64_t>(request.snapshot.entityId));
                } else {
                const pqxx::bytes_view dataView(
                    reinterpret_cast<const std::byte*>(request.snapshot.data.data()),
                    request.snapshot.data.size());
                const auto encodedTypes = EncodeComponentTypes(request.snapshot.componentTypes);
                const pqxx::bytes_view componentTypesView(
                    encodedTypes.data(), encodedTypes.size());

                auto written = txn.exec_params(
                    R"(
                    INSERT INTO entities (
                        entity_id, version, source_timestamp, snapshot_data,
                        component_types, updated_at, is_deleted)
                    VALUES ($1, $2, $3, $4, $5, NOW(), FALSE)
                    ON CONFLICT (entity_id) DO UPDATE SET
                        version = $2,
                        source_timestamp = $3,
                        snapshot_data = $4,
                        component_types = $5,
                        updated_at = NOW(),
                        is_deleted = FALSE
                    WHERE entities.version <= EXCLUDED.version
                    )",
                    static_cast<int64_t>(request.snapshot.entityId),
                    static_cast<int64_t>(request.snapshot.version),
                    static_cast<int64_t>(request.snapshot.timestamp),
                    dataView,
                    componentTypesView
                );
                
                if (!written.affected_rows()) throw std::runtime_error("Stale entity version");
                // The snapshot blob is canonical. The legacy components table
                // cannot represent per-component byte ranges, so retaining rows
                // there would falsely duplicate the entire snapshot for every type.
                txn.exec_params(
                    "DELETE FROM components WHERE entity_id = $1",
                    static_cast<int64_t>(request.snapshot.entityId));
                
                }
                txn.commit();
                success = true;
            }
        }
        catch (const std::exception& e) {
            error = e.what();
            LOG_ERROR("PostgreSQL", "Write failed: %s", e.what());
        }
        
        auto endTime = std::chrono::steady_clock::now();
        float latency = std::chrono::duration<float, std::milli>(endTime - startTime).count();
        _pimpl->Measure(latency, false);
        
        if (success) _totalWrites.fetch_add(1, std::memory_order_relaxed);
        else _totalErrors.fetch_add(1, std::memory_order_relaxed);
        
        _pimpl->pendingWrites.fetch_sub(1, std::memory_order_relaxed);
        
        if (request.callback) try {
            request.callback(success
                ? DatabaseStatus::Success()
                : Failure(DatabaseError::BackendFailure, std::move(error)));
        } catch (...) { LOG_ERROR("Persistence", "Write callback threw"); }
    }
}

DatabaseStats PostgreSQLDatabase::GetStatistics() const {
    DatabaseStats stats;
    stats.totalWrites = _totalWrites.load(std::memory_order_acquire);
    stats.totalReads = _totalReads.load(std::memory_order_acquire);
    stats.totalErrors = _totalErrors.load(std::memory_order_acquire);
    {
        std::lock_guard lock(_pimpl->latencyMutex);
        stats.averageWriteLatencyMs = _pimpl->avgWriteLatencyMs;
        stats.averageReadLatencyMs = _pimpl->avgReadLatencyMs;
    }
    stats.pendingWrites = _pimpl->pendingWrites.load(std::memory_order_acquire);
    return stats;
}

} // namespace SagaEngine::Persistence
