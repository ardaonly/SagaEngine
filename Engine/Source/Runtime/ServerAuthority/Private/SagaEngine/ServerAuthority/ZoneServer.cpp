// SPDX-License-Identifier: MPL-2.0
/// @file ZoneServer.cpp
/// @brief ZoneServer — local-only authoritative simulation harness.

#include "SagaEngine/ServerAuthority/ZoneServer.h"
#include "SagaEngine/Gameplay/GameplayBinding.h"
#include "SagaEngine/Input/Networking/InputCommandStream.h"
#include "SagaEngine/ServerAuthority/ConnectionManager.h"
#include "SagaEngine/Networking/NetworkTypes.h"
#include "SagaEngine/Simulation/SimulationTick.h"
#include "SagaEngine/Simulation/WorldState.h"
#include "SagaEngine/Core/Log/Log.h"
#include "SagaEngine/Diagnostics/DiagnosticSystem.hpp"

#include "SagaEngine/ECS/Components/TransformComponent.h"
#include "SagaEngine/ECS/ParallelSystemExecutor.h"
#include "SagaEngine/ServerAuthority/Gameplay/GameplayCommandDispatcher.h"
#include <map>

#include <asio.hpp>
#include <asio/steady_timer.hpp>

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <thread>
#include <unordered_set>
namespace SagaEngine::ServerAuthority
{

using namespace std::chrono_literals;

static constexpr const char* kTag = "ZoneServer";

struct ZoneServer::InteractionState
{
    using Kind = ::SagaEngine::Gameplay::Commands::InteractKind;
    struct Session
    {
        ECS::EntityHandle actor;
        uint64_t revision;
        uint64_t lastSequence{};
    };
    struct Rule
    {
        ECS::EntityHandle target;
        double reachSquared;
        ECS::SystemAccess access;
        InteractionHandler handler;
    };
    struct Request { ClientId client; Interaction command; };

    uint64_t nextRevision{1};
    Gameplay::GameplayCommandDispatcher dispatcher;
    std::unordered_map<ClientId, Session> sessions;
    std::map<std::pair<ECS::EntityId, Kind>, Rule> rules;
    std::vector<Request> pending;
    // only the tick thread queues and drains these ids
    std::unordered_set<ClientId> pendingBindings;

    InteractionState()
    {
        dispatcher.RegisterHandler<Interaction>([this](ClientId client, const Interaction& cmd, auto&) {
            const auto session = sessions.find(client);
            if (session == sessions.end() || session->second.revision != cmd.sessionRevision ||
                !cmd.sequence || cmd.sequence <= session->second.lastSequence ||
                cmd.targetEntity == ECS::INVALID_ENTITY_ID) return false;
            // queued only the world can change before the tick runs
            pending.push_back({client, cmd});
            session->second.lastSequence = cmd.sequence;
            return true;
        });
    }

    void Forget(ClientId client)
    {
        sessions.erase(client);
        dispatcher.ForgetClient(client);
        std::erase_if(pending, [client](const Request& request) { return request.client == client; });
    }
};

struct ZoneServer::NetworkRuntime
{
    explicit NetworkRuntime(ZoneServer& server)
        : owner(server)
        , workGuard(asio::make_work_guard(ioContext))
    {
    }

    void StartAccept();
    void HandleAccept(const asio::error_code& ec, asio::ip::tcp::socket socket);

    ZoneServer& owner;
    asio::io_context ioContext;
    asio::executor_work_guard<asio::io_context::executor_type> workGuard;
    std::unique_ptr<asio::ip::tcp::acceptor> acceptor;
    std::vector<std::thread> ioThreads;
    std::unique_ptr<ConnectionManager> connectionManager;
    // Protected by m_movementAuthorityMutex. Registration can precede TCP handshake completion.
    std::unordered_set<ClientId> pendingInputBindings;
};

// ─── Construction ─────────────────────────────────────────────────────────────

static Simulation::AuthoritativeMovementCommandIntakeConfig ZoneInputConfig(const ZoneServerConfig& zone)
{
    Simulation::AuthoritativeMovementCommandIntakeConfig config;
    config.inputAdapter.allowedButtons = zone.allowedInputButtons;
    config.inputAdapter.requireInputBinding = zone.requireInputBinding;
    auto& core = config.inputAdapter.movementCore;
    core.inputQueue.rejectOutOfOrder = true;
    core.inputQueue.alignToTick = true;
    core.maxCommandsPerClientPerTick = 1;
    core.response = zone.movementResponse;
    core.movementValidator.maxAcceleration = zone.movementAcceleration;
    return config;
}

ZoneServer::ZoneServer(ZoneServerConfig config)
    : m_interactions(std::make_unique<InteractionState>())
    , m_config(std::move(config))
    , m_networkRuntime(std::make_unique<NetworkRuntime>(*this))
    , m_actorOwnershipRegistry(
          std::make_unique<SagaEngine::ServerAuthority::Simulation::ActorOwnershipRegistry>())
    , m_movementCommandIntake(
          std::make_unique<Simulation::AuthoritativeMovementCommandIntake>(ZoneInputConfig(m_config)))
    , m_movementDirtyReplicationBridge(
          std::make_unique<SagaEngine::Replication::MovementDirtyReplicationBridge>())
{
    m_lastStatsLog = std::chrono::steady_clock::now();
}

ZoneServer::~ZoneServer()
{
    Destroy();
}

// ─── Lifecycle ────────────────────────────────────────────────────────────────

bool ZoneServer::Initialize()
{
    assert(!m_running.load(std::memory_order_relaxed) && "Initialize called on a running server");

    asio::error_code addressError;
    const auto bindAddress = asio::ip::make_address(m_config.bindAddress, addressError);
    if (addressError || !bindAddress.is_loopback())
    {
        LOG_ERROR(kTag,
                  "Refusing non-loopback bind address '%s'; hosted networking is not supported",
                  m_config.bindAddress.c_str());
        return false;
    }

    LOG_INFO(kTag, "Initializing zone %u (%s) on %s:%u — tick %u Hz, replication %u Hz",
             m_config.zoneId,
             m_config.zoneName.c_str(),
             m_config.bindAddress.c_str(),
             m_config.port,
             m_config.tickRateHz,
             m_config.replicationRateHz);

    if (!InitJobSystem())   return false;
    if (!InitSimulation())  return false;
    if (!InitInterest())    return false;
    if (!InitReplication()) return false;
    if (!InitNetworking())  return false;

    LOG_INFO(kTag, "Zone %u initialised successfully — bound to port %u",
             m_config.zoneId, m_boundPort.load());
    return true;
}

void ZoneServer::Run()
{
    assert(!m_running.load(std::memory_order_relaxed) && "Run called on an already running server");

    m_running.store(true, std::memory_order_release);
    m_shutdownRequested.store(false, std::memory_order_relaxed);

    const uint32_t ioThreadCount = (m_config.ioThreadCount == 0)
        ? std::max(1u, std::thread::hardware_concurrency())
        : m_config.ioThreadCount;

    LOG_INFO(kTag, "Zone %u starting io_context with %u thread(s)", m_config.zoneId, ioThreadCount);

    for (uint32_t i = 0; i < ioThreadCount; ++i)
    {
        m_networkRuntime->ioThreads.emplace_back([this, i]()
        {
            LOG_DEBUG(kTag, "IO thread %u started", i);
            try
            {
                m_networkRuntime->ioContext.run();
            }
            catch (const std::exception& ex)
            {
                LOG_ERROR(kTag, "IO thread %u threw exception: %s — restarting poll", i, ex.what());
                m_networkRuntime->ioContext.run();
            }
            LOG_DEBUG(kTag, "IO thread %u exited", i);
        });
    }

    m_networkRuntime->StartAccept();

    NotifyServerStarted();

    m_tickThread = std::thread([this]() { TickLoop(); });

    if (m_tickThread.joinable())
        m_tickThread.join();

    m_networkRuntime->workGuard.reset();
    m_networkRuntime->ioContext.stop();

    for (auto& t : m_networkRuntime->ioThreads)
        if (t.joinable()) t.join();

    m_networkRuntime->ioThreads.clear();

    NotifyServerStopped();

    LOG_INFO(kTag, "Zone %u Run() exited — ticks processed: %llu",
             m_config.zoneId,
             static_cast<unsigned long long>(m_stats.totalTicksProcessed.load()));
}

void ZoneServer::RequestShutdown()
{
    LOG_INFO(kTag, "Zone %u shutdown requested", m_config.zoneId);
    const bool wasRequested = m_shutdownRequested.exchange(
        true,
        std::memory_order_release);
    if (!wasRequested)
    {
        RecordShutdownRequestedLifecycle();
    }
}

void ZoneServer::Destroy()
{
    if (m_running.load(std::memory_order_acquire))
        RequestShutdown();

    if (m_replicationManager)
    {
        m_replicationManager->Shutdown();
        m_replicationManager.reset();
    }

    if (m_networkRuntime->connectionManager)
    {
        m_networkRuntime->connectionManager->Shutdown();
        m_networkRuntime->connectionManager.reset();
    }

    m_interactions->pending.clear();
    m_interactions->sessions.clear();
    m_interactions->pendingBindings.clear();
    m_interactions->rules.clear();
    m_interestManager.reset();
    m_worldState.reset();
    m_simTick.reset();

    m_running.store(false, std::memory_order_release);
}

void ZoneServer::SetDiagnostics(
    SagaEngine::Diagnostics::DiagnosticSystem* diagnostics) noexcept
{
    m_diagnostics = diagnostics;
    if (!m_diagnostics)
        return;

    m_diagnostics->Log().Log(
        SagaEngine::Core::Log::Level::Info,
        kTag,
        "Diagnostics attached to zone server",
        {{"zone_id", std::to_string(m_config.zoneId)},
         {"zone_name", m_config.zoneName}});
    RecordActiveControlledActorCount();
}

// ─── Init helpers ─────────────────────────────────────────────────────────────

bool ZoneServer::InitJobSystem()
{
    LOG_DEBUG(kTag, "Job system already initialised via engine core — skipping dedicated init");
    return true;
}

bool ZoneServer::InitSimulation()
{
    m_simTick  = std::make_unique<SagaEngine::Simulation::SimulationTick>(m_config.tickRateHz);
    m_worldState = std::make_unique<SagaEngine::Simulation::WorldState>();

    LOG_INFO(kTag, "Simulation initialised — %.4f ms fixed delta",
             (1.0 / static_cast<double>(m_config.tickRateHz)) * 1000.0);
    return true;
}

bool ZoneServer::InitInterest()
{
    using namespace SagaEngine::Replication::Interest;

    InterestConfig cfg;
    cfg.defaultRadius       = 500.0f;
    cfg.updateFrequency     = static_cast<float>(m_config.replicationRateHz);
    cfg.maxEntitiesPerClient = m_config.maxClients * 64;

    m_interestManager = std::make_unique<InterestManager>(cfg);
    LOG_INFO(kTag, "Interest manager initialised — default radius %.1f", cfg.defaultRadius);
    return true;
}

bool ZoneServer::InitReplication()
{
    using namespace SagaEngine::Replication;

    m_replicationManager = std::make_unique<ReplicationManager>();
    m_replicationManager->Initialize(m_config.maxClients);
    m_replicationManager->SetWorldState(m_worldState.get());
    m_replicationManager->SetInterestManager(m_interestManager.get());
    m_replicationManager->SetReplicationFrequency(
        static_cast<float>(m_config.replicationRateHz));

    LOG_INFO(kTag, "Replication manager initialised — %.1f Hz, max clients %u",
             static_cast<float>(m_config.replicationRateHz),
             m_config.maxClients);
    return true;
}

bool ZoneServer::InitNetworking()
{
    ConnectionManagerConfig connCfg;
    connCfg.maxClients            = m_config.maxClients;
    connCfg.heartbeatIntervalMs   = 1000;
    connCfg.connectionTimeoutMs   = 10000;
    connCfg.receiveBufferSize     = 65536;
    connCfg.sendQueueCapacity     = 4096;

    m_networkRuntime->connectionManager =
        std::make_unique<ConnectionManager>(
            connCfg, m_networkRuntime->ioContext);

    m_networkRuntime->connectionManager->SetOnClientConnected([this](ClientId clientId)
    {
        m_replicationManager->AddClient(clientId);
        if (m_config.requireInputBinding)
        {
            std::lock_guard lock(m_movementAuthorityMutex);
            if (m_movementCommandIntake->InputGeneration(clientId))
                m_networkRuntime->pendingInputBindings.insert(clientId);
        }
        m_stats.currentClientCount.fetch_add(1, std::memory_order_relaxed);
        RecordSessionConnectedLifecycle(clientId);
        NotifyClientConnected(clientId);
        LOG_INFO(kTag, "Client %llu connected — zone %u (%u total)",
                 static_cast<unsigned long long>(clientId),
                 m_config.zoneId,
                 m_stats.currentClientCount.load());
    });

    m_networkRuntime->connectionManager->SetOnClientDisconnected([this](ClientId clientId)
    {
        m_replicationManager->RemoveClient(clientId);
        (void)UnregisterControlledActor(clientId, Simulation::InputSession::End);
        const uint32_t prev = m_stats.currentClientCount.fetch_sub(1, std::memory_order_relaxed);
        if (prev == 0)
            m_stats.currentClientCount.store(0, std::memory_order_relaxed);
        RecordSessionDisconnectedLifecycle(clientId);
        NotifyClientDisconnected(clientId);
        LOG_INFO(kTag, "Client %llu disconnected — zone %u (%u remaining)",
                 static_cast<unsigned long long>(clientId),
                 m_config.zoneId,
                 m_stats.currentClientCount.load());
    });

    m_networkRuntime->connectionManager->SetOnPacketReceived([this](ClientId clientId,
                                                    const uint8_t* data,
                                                    std::size_t    size)
    {
        m_stats.totalPacketsReceived.fetch_add(1, std::memory_order_relaxed);
        m_stats.totalBytesReceived.fetch_add(size, std::memory_order_relaxed);
    });

    if (!m_networkRuntime->connectionManager->Initialize())
    {
        LOG_ERROR(kTag, "ConnectionManager initialization failed");
        return false;
    }

    asio::error_code ec;
    const asio::ip::address addr = asio::ip::make_address(m_config.bindAddress, ec);
    if (ec)
    {
        LOG_ERROR(kTag, "Invalid bind address '%s': %s",
                  m_config.bindAddress.c_str(), ec.message().c_str());
        return false;
    }

    const asio::ip::tcp::endpoint endpoint(addr, m_config.port);

    m_networkRuntime->acceptor = std::make_unique<asio::ip::tcp::acceptor>(m_networkRuntime->ioContext);
    m_networkRuntime->acceptor->open(endpoint.protocol(), ec);
    if (ec) { LOG_ERROR(kTag, "acceptor open: %s", ec.message().c_str()); return false; }

    m_networkRuntime->acceptor->set_option(asio::ip::tcp::acceptor::reuse_address(true), ec);
    m_networkRuntime->acceptor->bind(endpoint, ec);
    if (ec) { LOG_ERROR(kTag, "acceptor bind: %s", ec.message().c_str()); return false; }

    m_networkRuntime->acceptor->listen(asio::socket_base::max_listen_connections, ec);
    if (ec) { LOG_ERROR(kTag, "acceptor listen: %s", ec.message().c_str()); return false; }

    m_boundPort.store(
        m_networkRuntime->acceptor->local_endpoint().port(),
        std::memory_order_release);

    LOG_INFO(kTag, "TCP acceptor listening on %s:%u",
             m_config.bindAddress.c_str(), m_boundPort.load());
    return true;
}

// ─── Accept loop ──────────────────────────────────────────────────────────────

void ZoneServer::NetworkRuntime::StartAccept()
{
    if (!acceptor || !acceptor->is_open())
        return;

    acceptor->async_accept(
        [this](const asio::error_code& ec, asio::ip::tcp::socket socket)
        {
            HandleAccept(ec, std::move(socket));
        });
}

void ZoneServer::NetworkRuntime::HandleAccept(
    const asio::error_code& ec, asio::ip::tcp::socket socket)
{
    if (owner.m_shutdownRequested.load(std::memory_order_acquire))
        return;

    if (ec)
    {
        if (ec != asio::error::operation_aborted)
            LOG_WARN(kTag, "Accept error: %s — continuing accept loop", ec.message().c_str());
        StartAccept();
        return;
    }

    const uint32_t current = owner.m_stats.currentClientCount.load(std::memory_order_relaxed);
    if (current >= owner.m_config.maxClients)
    {
        LOG_WARN(kTag, "Client cap reached (%u/%u) — rejecting incoming connection from %s",
                 current, owner.m_config.maxClients,
                 socket.remote_endpoint(const_cast<asio::error_code&>(ec)).address().to_string().c_str());
        asio::error_code closeEc;
        socket.close(closeEc);
        StartAccept();
        return;
    }

    const std::string remoteAddr = [&]() -> std::string
    {
        asio::error_code remoteEc;
        const auto ep = socket.remote_endpoint(remoteEc);
        return remoteEc ? "<unknown>" : ep.address().to_string() + ":" + std::to_string(ep.port());
    }();

    LOG_DEBUG(kTag, "Incoming connection from %s", remoteAddr.c_str());

    asio::error_code nodelayEc;
    socket.set_option(asio::ip::tcp::no_delay(true), nodelayEc);

    connectionManager->AcceptSocket(std::move(socket));

    StartAccept();
}

void ZoneServer::DrainInputPackets(uint64_t tickIndex)
{
    if (!m_networkRuntime->connectionManager)
        return;

    m_networkRuntime->connectionManager->DrainInboundPackets(
        [this, tickIndex](ClientId clientId, const uint8_t* data, std::size_t size)
        {
            (void)ProcessRawInboundPacket(clientId, data, size, tickIndex);
        });
}

void ZoneServer::HandleNormalizedInboundPacket(
    const ::SagaEngine::Networking::NormalizedServerPacketView& packet, uint64_t tickIndex)
{
    if (m_config.enableDetailedPacketLog)
    {
        LOG_DEBUG(kTag,
                  "Normalized inbound packet from client %llu: type=%u, payload=%zu",
                  static_cast<unsigned long long>(packet.clientId),
                  static_cast<unsigned>(packet.packetType),
                  packet.payloadSize);
    }

    // An observer may change ownership. Admit movement under the original
    // binding first, then notify outside the movement lock.
    if (packet.packetType != Networking::PacketType::InputCommand || !m_movementCommandIntake)
        NotifyInboundPacketNormalized(packet);

    if (packet.packetType == Networking::PacketType::AuthorityRequest)
    {
        std::lock_guard lock(m_movementAuthorityMutex);
        const bool admitted = m_interactions->sessions.contains(packet.clientId);
        std::vector<uint8_t> reply;
        if (m_interactions->dispatcher.DispatchBlob(packet.clientId, admitted, packet.payload,
                                                   packet.payloadSize, reply) != Replication::RPCStatusCode::Ok)
            m_stats.totalPacketsRejected.fetch_add(1, std::memory_order_relaxed);
        return;
    }

    if (packet.packetType != SagaEngine::Networking::PacketType::InputCommand ||
        !m_movementCommandIntake)
    {
        return;
    }

    SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementCommandPacketView intakePacket;
    intakePacket.clientId = packet.clientId;
    intakePacket.packetType = packet.packetType;
    intakePacket.payload = packet.payload;
    intakePacket.payloadSize = packet.payloadSize;
    intakePacket.serverTick = tickIndex;
    intakePacket.recvTimeUnixMs = static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());

    Simulation::AuthoritativeMovementCommandIntakeResult intakeResult;
    {
        std::lock_guard lock(m_movementAuthorityMutex);
        intakeResult = m_movementCommandIntake->HandlePacket(intakePacket);
        m_lastMovementIntakeResult = intakeResult;
    }
    RecordMovementIntakeDiagnostics(intakeResult);
    NotifyInboundPacketNormalized(packet);
}

SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementTickReport
ZoneServer::TickMovementAuthority(uint64_t tickIndex, double fixedDelta)
{
    SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementTickReport report;
    RecordDiagnosticCounter("server.tick.count");
    if (!m_movementCommandIntake || fixedDelta <= 0.0 || !std::isfinite(fixedDelta))
    {
        std::lock_guard<std::mutex> lock(m_movementAuthorityMutex);
        m_lastMovementTickReport = report;
        return report;
    }

    {
        std::lock_guard lock(m_movementAuthorityMutex);
        auto& pending = m_networkRuntime->pendingInputBindings;
        auto& connections = m_networkRuntime->connectionManager;
        if (connections && !pending.empty())
        {
            std::erase_if(pending, [&](ClientId client) {
                if (!connections->IsConnected(client)) return false;
                const auto generation = m_movementCommandIntake->InputGeneration(client);
                if (!generation) return true;
                const auto frame = Input::ZoneInputFrames::Binding(generation);
                // Keep the grant pending if the connection's send queue is full.
                if (!connections->SendToClient(client, frame.data(), frame.size())) return false;
                m_stats.totalPacketsSent.fetch_add(1, std::memory_order_relaxed);
                m_stats.totalBytesSent.fetch_add(frame.size(), std::memory_order_relaxed);
                return true;
            });
        }
        report = m_movementCommandIntake->Tick(tickIndex, static_cast<float>(fixedDelta));
        if (m_movementDirtyReplicationBridge)
            m_movementDirtyReplicationBridge->RecordMovementTick(report, tickIndex);
        m_lastMovementTickReport = report;
    }

    // An acknowledgement retires a processed sequence, including a validator
    // rejection. Only accepted commands may drive game actions.
    for (const auto& result : report.results)
    {
        if (result.requestAck && m_networkRuntime->connectionManager)
        {
            const auto sequence = static_cast<uint32_t>(result.inputSequence);
            const auto tick = static_cast<uint32_t>(tickIndex);
            const auto& pos = result.finalPosition;
            const auto& vel = result.finalVelocity;
            const auto ack = m_config.sendMovementState && result.inputGeneration
                ? Input::ZoneInputFrames::AcknowledgeMotion(sequence, tick, result.inputGeneration,
                    {{pos.x, pos.y, pos.z}, {vel.x, vel.y, vel.z}})
                : Input::ZoneInputFrames::Acknowledge(sequence, tick, result.inputGeneration);
            if (m_networkRuntime->connectionManager->SendToClient(result.clientId, ack.data(), ack.size()))
            {
                m_stats.totalPacketsSent.fetch_add(1, std::memory_order_relaxed);
                m_stats.totalBytesSent.fetch_add(ack.size(), std::memory_order_relaxed);
            }
        }
        using Decision = Simulation::AuthoritativeMovementDecision;
        if (result.decision == Decision::Accepted || result.decision == Decision::Clamped)
        {
            ForEachListener([&](auto* listener) { listener->OnPlayerInput(result); });
        }
    }

    return report;
}

uint64_t ZoneServer::BeginGameplaySession(ClientId clientId, ECS::EntityHandle actor)
{
    std::lock_guard lock(m_movementAuthorityMutex);
    const auto owner = m_actorOwnershipRegistry->FindByClient(clientId);
    if (!m_worldState || !m_replicationManager || !owner || owner->actor != actor ||
        !m_worldState->IsValid(actor) || !m_worldState->HasComponent<ECS::TransformComponent>(actor) ||
        !m_interactions->nextRevision || !m_replicationManager->BeginEcsReplication(clientId, actor)) return 0;
    m_interactions->Forget(clientId);
    const auto revision = m_interactions->nextRevision++;
    m_interactions->sessions.emplace(clientId, InteractionState::Session{actor, revision});
    if (m_networkRuntime->connectionManager && m_networkRuntime->connectionManager->HasClient(clientId))
        m_interactions->pendingBindings.insert(clientId);
    return revision;
}

bool ZoneServer::BindInteraction(ECS::EntityHandle target, InteractionState::Kind kind, float reach,
                                 ECS::SystemAccess access, InteractionHandler handler)
{
    if (!m_worldState || !m_interestManager || !m_replicationManager || !handler ||
        !m_worldState->HasComponent<ECS::TransformComponent>(target) ||
        !std::isfinite(reach) || reach <= 0 || kind > InteractionState::Kind::PickUp) return false;
    const auto position = m_worldState->WorldTransform(target)->position;
    m_interactions->rules.insert_or_assign({target.id, kind},
        InteractionState::Rule{target, static_cast<double>(reach) * reach, std::move(access), std::move(handler)});
    m_interestManager->UpdateEntityPosition(target.id, {position.x, position.y, position.z});
    m_replicationManager->RegisterEcsEntity(target);
    return true;
}

void ZoneServer::CommitInteractions(double fixedDelta)
{
    std::vector<InteractionState::Request> requests;
    {
        std::lock_guard lock(m_movementAuthorityMutex);
        requests.swap(m_interactions->pending);
    }
    auto& world = *m_worldState;
    const auto active = [&](ECS::EntityHandle entity) {
        return world.StateInHierarchy(entity).active &&
               world.HasComponent<ECS::TransformComponent>(entity);
    };
    std::erase_if(m_interactions->rules, [&](const auto& entry) { return !world.IsValid(entry.second.target); });
    for (const auto& [client, cmd] : requests)
    {
        const auto binding = m_interactions->rules.find({cmd.targetEntity, cmd.kind});
        if (binding == m_interactions->rules.end()) continue;
        const auto rule = binding->second;
        const auto target = rule.target;
        if (target.version != cmd.targetGeneration || !active(target)) continue;

        const auto owner = m_actorOwnershipRegistry->FindByClient(client);
        if (!owner || !active(owner->actor)) continue;
        const auto actor = owner->actor;
        const auto delta = world.WorldTransform(actor)->position - world.WorldTransform(target)->position;
        const double distance = static_cast<double>(delta.x) * delta.x +
                                static_cast<double>(delta.y) * delta.y + static_cast<double>(delta.z) * delta.z;
        if (!std::isfinite(distance) || distance > rule.reachSquared) continue;

        // the actor comes from the server never from the request
        const auto stillOwned = [&] {
            const auto session = m_interactions->sessions.find(client);
            return session != m_interactions->sessions.end() && session->second.revision == cmd.sessionRevision &&
                   session->second.actor == actor && m_actorOwnershipRegistry->Owns(client, actor.id);
        };
        std::unique_lock lock(m_movementAuthorityMutex);
        if (!stillOwned()) continue;
        lock.unlock();

        ECS::ParallelSystemExecutor step(world);
        const auto job = step.AddBuffered("Interaction", rule.access,
            [&](ECS::SystemCommandBuffer& buffer, double) {
                if (!rule.handler(buffer, actor, target, cmd)) return false;
                // a disconnect during game code must cancel its buffered writes
                lock.lock();
                return stillOwned();
            });
        const bool committed = job != ECS::ParallelSystemHandle::kInvalid && step.Execute(fixedDelta);
        if (lock.owns_lock()) lock.unlock();
        if (committed) RecordDiagnosticCounter("server.interactions.committed");
    }
}

void ZoneServer::FlushReplication(uint64_t tickIndex)
{
    if (!m_replicationManager || !m_networkRuntime->connectionManager)
        return;

    const float dt = static_cast<float>(m_simTick->FixedDelta());
    m_replicationManager->GatherZoneUpdates(dt, tickIndex);

    auto& pending = m_interactions->pendingBindings;
    if (!pending.empty())
    {
        std::lock_guard lock(m_movementAuthorityMutex);
        std::erase_if(pending, [&](ClientId client) {
            const auto it = m_interactions->sessions.find(client);
            if (it == m_interactions->sessions.end()) return true;
            const auto& session = it->second;
            if (!m_worldState->IsValid(session.actor)) return true;
            const ::SagaEngine::Gameplay::GameplayBinding binding{
                {session.actor.id, session.actor.version}, session.revision};
            const auto bytes = binding.Encode();
            if (bytes.empty() || !m_networkRuntime->connectionManager->SendToClient(client, bytes.data(), bytes.size()))
                return false;
            m_stats.totalPacketsSent.fetch_add(1, std::memory_order_relaxed);
            m_stats.totalBytesSent.fetch_add(bytes.size(), std::memory_order_relaxed);
            return true;
        });
    }

    m_networkRuntime->connectionManager->ForEachConnectedClient(
        [this](ClientId clientId,
               ConnectionSendFn sendFn)
        {
            // the first snapshot must wait if the binding did not fit in the queue
            if (m_interactions->pendingBindings.contains(clientId)) return;
            m_replicationManager->SendZoneUpdates(clientId,
                [this, &sendFn](const uint8_t* data, std::size_t size)
                {
                    if (!sendFn(data, size)) return false;
                    m_stats.totalPacketsSent.fetch_add(1, std::memory_order_relaxed);
                    m_stats.totalBytesSent.fetch_add(size, std::memory_order_relaxed);
                    return true;
                });
        });
}

void ZoneServer::PumpNetworkIO()
{
    // poll() rather than run() — returns immediately when no handlers are ready.
    // This lets the tick thread touch Asio handlers (timers, completions) without
    // blocking on the next I/O event.
    m_networkRuntime->ioContext.poll();
}

SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult
ZoneServer::RegisterControlledActor(
    ClientId clientId,
    SagaEngine::ServerAuthority::Simulation::EntityId entityId,
    SagaEngine::ServerAuthority::Simulation::Vector3 initialPosition)
{
    if (!m_actorOwnershipRegistry || !m_movementCommandIntake)
        return SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult::NotFound;

    std::lock_guard lock(m_movementAuthorityMutex);
    const auto result = m_actorOwnershipRegistry->RegisterOwnership(
        clientId, entityId, initialPosition, m_worldState ? m_worldState->Resolve(entityId) : ECS::EntityHandle{});

    if (result != SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult::Registered)
        return result;

    if (!m_movementCommandIntake->RegisterActor(clientId, entityId, initialPosition))
    {
        (void)m_actorOwnershipRegistry->UnregisterClient(clientId);
        return SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult::NotFound;
    }

    if (m_config.requireInputBinding && m_networkRuntime->connectionManager &&
        m_networkRuntime->connectionManager->HasClient(clientId))
        m_networkRuntime->pendingInputBindings.insert(clientId);
    RecordActiveControlledActorCount();
    if (m_interestManager && m_replicationManager)
    {
        m_interestManager->UpdateEntityPosition(entityId,
            {initialPosition.x, initialPosition.y, initialPosition.z});
        m_interestManager->BindObserver(clientId, entityId);
        const auto actor = m_actorOwnershipRegistry->FindByClient(clientId)->actor;
        if (actor.IsValid()) m_replicationManager->RegisterEcsEntity(actor);
        else m_replicationManager->RegisterEntityForReplication(entityId);
    }
    RecordEntityCreatedLifecycle(clientId, entityId);
    return result;
}

SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult
ZoneServer::UnregisterControlledActor(ClientId clientId, Simulation::InputSession session)
{
    if (!m_actorOwnershipRegistry || !m_movementCommandIntake)
        return SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult::NotFound;

    std::lock_guard lock(m_movementAuthorityMutex);
    const auto existingActor = m_actorOwnershipRegistry->FindByClient(clientId);
    const auto result = m_actorOwnershipRegistry->UnregisterClient(clientId);
    if (result == Simulation::ActorOwnershipResult::NotFound && session == Simulation::InputSession::End)
        m_movementCommandIntake->UnregisterActor(clientId, session);
    if (result == SagaEngine::ServerAuthority::Simulation::ActorOwnershipResult::Unregistered)
    {
        m_interactions->Forget(clientId);
        if (m_replicationManager) m_replicationManager->EndEcsReplication(clientId);
        m_movementCommandIntake->UnregisterActor(clientId, session);
        m_networkRuntime->pendingInputBindings.erase(clientId);
        if (existingActor && m_movementDirtyReplicationBridge)
            m_movementDirtyReplicationBridge->DiscardEntity(existingActor->entityId);
        RecordActiveControlledActorCount();
        if (existingActor.has_value())
        {
            if (m_interestManager && m_replicationManager)
            {
                m_interestManager->UnbindObserver(clientId);
                m_interestManager->RemoveEntity(existingActor->entityId);
                m_replicationManager->UnregisterEntity(existingActor->entityId);
            }
            RecordEntityDestroyedLifecycle(clientId, existingActor->entityId);
        }
    }

    return result;
}

} // namespace SagaEngine::ServerAuthority
