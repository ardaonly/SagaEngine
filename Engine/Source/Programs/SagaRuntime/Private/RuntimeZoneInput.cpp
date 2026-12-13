// SPDX-License-Identifier: MPL-2.0
#include "RuntimeZoneInput.h"
#include "RuntimeScriptSession.h"

#include <SagaEngine/ServerAuthority/ZoneServer.h>
#include <SagaEngine/Networking/Packet.h>
#include <asio.hpp>
#include <array>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>

namespace SagaRuntimeApp
{
namespace
{
namespace Input = SagaEngine::Input;
namespace Net = SagaEngine::Networking;
namespace Authority = SagaEngine::ServerAuthority;
using Clock = std::chrono::steady_clock;
using Tcp = asio::ip::tcp;
using namespace std::chrono_literals;

Authority::ZoneServerConfig LocalConfig()
{
    Authority::ZoneServerConfig config;
    config.zoneId = 1;
    config.port = 0;
    config.ioThreadCount = 1;
    config.maxClients = 1;
    config.tickRateHz = 60;
    return config;
}

Input::InputCommandLayout Layout(const RuntimeScriptInputPort::InputMap& map)
{
    using namespace Input;
    InputCommandLayout layout;
    const auto bind = [&](const std::string& id) {
        if (id == "Jump") layout.buttons.push_back({id, kButtonJump});
        if (id == "Interact") layout.buttons.push_back({id, kButtonInteract});
        if (id == "Sprint") layout.buttons.push_back({id, kButtonSprint, CommandTrigger::Hold});
        if (id == "Crouch") layout.buttons.push_back({id, kButtonCrouch, CommandTrigger::Hold});
        if (id == "Dodge") layout.buttons.push_back({id, kButtonDodge});
    };
    for (const auto& action : map.actions)
    {
        if (action.valueType == "Axis2D" && action.actionId == "Move") layout.move = action.actionId;
        if (action.valueType == "Axis2D" && action.actionId == "Look") layout.look = action.actionId;
        if (action.valueType == "Button") bind(action.actionId);
    }
    for (const auto& action : map.interactions) bind(action.actionId);
    return layout;
}

bool WouldBlock(const asio::error_code& ec)
{
    return ec == asio::error::would_block || ec == asio::error::try_again;
}
} // namespace

struct RuntimeZoneInput::Session
{
    Authority::ZoneServer server{LocalConfig()};
    asio::io_context io;
    Tcp::socket socket{io};
    std::thread worker;
    std::filesystem::path recording;
    std::array<std::uint8_t, Net::MAX_PACKET_SIZE> incoming{};
    std::size_t received = 0, sent = 0;
    bool failed = false;

    ~Session()
    {
        if (!worker.joinable()) return;
        server.RequestShutdown();
        worker.join();
    }

    std::uint64_t Tick() const { return server.GetStats().totalTicksProcessed.load(); }

    // Each call consumes at most one packet. Preserve partial TCP reads across frames.
    bool Read(Net::Packet& packet)
    {
        for (;;)
        {
            std::size_t target = Net::PACKET_HEADER_SIZE;
            if (received >= target)
            {
                constexpr auto field = offsetof(Net::PacketHeader, payloadSize);
                target += (std::size_t(incoming[field]) << 8) | incoming[field + 1];
                if (target > incoming.size()) { failed = true; return false; }
                if (received == target)
                {
                    received = 0;
                    failed = !Net::Packet::Deserialize(incoming.data(), target, packet);
                    return !failed;
                }
            }
            asio::error_code ec;
            received += socket.read_some(asio::buffer(incoming.data() + received, target - received), ec);
            if (!ec) continue;
            failed = !WouldBlock(ec);
            return false;
        }
    }

    // Flush retries the same command until the entire frame is accepted.
    bool Write(std::span<const std::uint8_t> bytes)
    {
        asio::error_code ec;
        sent += socket.write_some(asio::buffer(bytes.data() + sent, bytes.size() - sent), ec);
        if (ec && !WouldBlock(ec)) failed = true;
        if (failed || sent < bytes.size()) return false;
        sent = 0;
        return true;
    }

    bool SendCommand(std::span<const std::uint8_t> bytes)
    {
        if (failed) return false;
        if (!sent)
        {
            Input::InputCommand command{};
            if (Input::InputCommandSerializer::Deserialize(bytes.subspan(Net::kServerPacketFrameHeaderSize),
                    command) != Input::InputCommandSerializer::DeserializeResult::Ok)
            {
                failed = true;
                return false;
            }
            // A render hitch can generate several fixed ticks in a single frame.
            // Keep future commands pending until they enter the zone's window.
            if (command.simulationTick > Tick() + 4) return false;
        }
        return Write(bytes);
    }

    bool Open()
    {
        if (!server.Initialize()) return false;
        worker = std::thread([this] { server.Run(); });
        const auto deadline = Clock::now() + 5s;
        while (!server.IsRunning() && Clock::now() < deadline) std::this_thread::sleep_for(1ms);
        if (!server.IsRunning()) return false;
        socket.connect({asio::ip::address_v4::loopback(), server.GetBoundPort()});
        socket.set_option(Tcp::no_delay(true));
        socket.non_blocking(true);
        Net::Packet challenge;
        while (!Read(challenge))
        {
            if (failed || Clock::now() >= deadline) return false;
            std::this_thread::sleep_for(1ms);
        }
        std::size_t offset = 0;
        std::uint32_t version = 0;
        Net::ClientId id = 0;
        if (challenge.GetType() != Net::PacketType::HandshakeRequest ||
            !challenge.Read(version, offset) || version != Net::PROTOCOL_VERSION ||
            !challenge.Read(id, offset)) return false;
        if (server.RegisterControlledActor(id, 1, {}) != Authority::Simulation::ActorOwnershipResult::Registered)
            return false;
        std::array<std::uint8_t, Net::kServerPacketFrameHeaderSize + sizeof(version)> reply{};
        reply[0] = static_cast<std::uint8_t>(Net::kServerPacketFrameMagic);
        reply[1] = static_cast<std::uint8_t>(Net::kServerPacketFrameMagic >> 8);
        reply[2] = static_cast<std::uint8_t>(Net::PacketType::HandshakeResponse);
        reply[4] = sizeof(version);
        std::memcpy(reply.data() + Net::kServerPacketFrameHeaderSize, &version, sizeof(version));
        while (!Write(reply))
        {
            if (failed || Clock::now() >= deadline) return false;
            std::this_thread::sleep_for(1ms);
        }
        return true;
    }
};

RuntimeZoneInput::RuntimeZoneInput(RuntimeScriptInputPort& input) : input_(input) {}

RuntimeZoneInput::~RuntimeZoneInput()
{
    if (session_) input_.DisconnectInput();
}

bool RuntimeZoneInput::Fail(const char* message)
{
    error_ = message;
    if (session_) input_.DisconnectInput();
    session_.reset();
    return false;
}

bool RuntimeZoneInput::Start(const std::filesystem::path& recording)
{
    if (session_ || input_.CommandStream()) return false;
    error_.clear();
    acknowledged_ = 0;
    std::error_code ec;
    if (!recording.empty() && (std::filesystem::exists(recording, ec) || ec))
        return Fail("Choose a new path for input recording.");
    auto layout = Layout(input_.EffectiveMap());
    if (layout.move.empty() && layout.look.empty() && layout.buttons.empty())
        return Fail("Local zone needs Move, Look, Jump, Interact, Sprint, Crouch or Dodge.");
    try
    {
        session_ = std::make_unique<Session>();
        if (!session_->Open()) return Fail("Local zone handshake failed.");
        if (!input_.ConnectInput(std::move(layout), 1,
                [this](auto bytes) { return session_->SendCommand(bytes); }, session_->server.GetConfig().tickRateHz))
            return Fail("Cannot bind the local zone input layout.");
        session_->recording = recording;
        if (!recording.empty() && !input_.StartInputRecording())
            return Fail("Cannot start input recording.");
        return true;
    }
    catch (const std::system_error& e) { return Fail(e.what()); }
}

bool RuntimeZoneInput::Pump()
{
    if (!session_ || !input_.CommandStream()) return Fail("Local zone input disconnected.");
    for (unsigned n = 0; n < 128; ++n)
    {
        Net::Packet packet;
        if (!session_->Read(packet)) break;
        if (packet.GetType() != Net::PacketType::InputAck) continue;
        if (!input_.CommandStream()->History().GetUnackedCount() ||
            !input_.ReceiveInputAck(packet.GetSerializedData()) ||
            input_.CommandStream()->LastAck() != acknowledged_ + 1)
            return Fail("Local zone input acknowledgement mismatch.");
        ++acknowledged_;
    }
    if (session_->failed) return Fail("Local zone transport failed.");
    return true;
}

bool RuntimeZoneInput::Step(std::uint32_t localHz)
{
    if (!Pump()) return false;
    const auto tick = session_->Tick();
    if (!localHz || tick >= std::numeric_limits<std::uint32_t>::max() - 1 ||
        input_.CommandStream()->History().IsFull())
        return Fail("Local zone input clock or queue exhausted.");
    input_.StepNetworkInput(localHz, static_cast<std::uint32_t>(tick + 1));
    if (!input_.CommandStream() || session_->failed) return Fail("Local zone command submission failed.");
    return true;
}

bool RuntimeZoneInput::Finish()
{
    const auto deadline = Clock::now() + 5s;
    for (;;)
    {
        if (!Pump()) return false;
        input_.FlushNetworkInput();
        const auto& history = input_.CommandStream()->History();
        if (!history.GetPendingCount() && !history.GetUnackedCount()) break;
        if (Clock::now() >= deadline) return Fail("Timed out waiting for local zone input.");
        std::this_thread::sleep_for(1ms);
    }
    if (!session_->recording.empty())
    {
        const auto capture = input_.TakeInputRecording();
        if (!capture || capture->CaptureStatus() != Input::ReplayResult::Ok ||
            capture->Save(session_->recording) != Input::ReplayResult::Ok)
            return Fail("Cannot save the complete input recording.");
    }
    input_.DisconnectInput();
    session_.reset();
    return true;
}
} // namespace SagaRuntimeApp
