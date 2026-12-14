// SPDX-License-Identifier: MPL-2.0
#include "RuntimeZoneInput.h"
#include "RuntimeInputBaseline.h"
#include "RuntimeScriptSession.h"

#include <SagaEngine/ServerAuthority/ZoneServer.h>
#include <SagaEngine/ServerAuthority/Simulation/MovementPrediction.h>
#include <SagaEngine/Networking/Packet.h>
#include <asio.hpp>
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <chrono>
#include <cstring>
#include <limits>
#include <thread>
#include <string_view>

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
    config.sendMovementState = true;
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
    const auto button = [&](std::string_view id) {
        return std::any_of(map.actions.begin(), map.actions.end(), [&](const auto& action) {
            return action.actionId == id && action.valueType == "Button";
        });
    };
    if (layout.move.empty() && button("MoveLeft") && button("MoveRight") &&
        button("MoveBack") && button("MoveForward"))
        layout.digitalMove = DigitalMoveBinding{"MoveLeft", "MoveRight", "MoveBack", "MoveForward"};
    return layout;
}

bool WouldBlock(const asio::error_code& ec)
{
    return ec == asio::error::would_block || ec == asio::error::try_again;
}
// FNV-1a over canonical little-endian words. Exclude wall time, absolute
// server ticks and connection IDs so fresh sessions can share a baseline.
class OutcomeTrace final : public Authority::IZoneServerListener
{
public:
    RuntimeInputBaseline baseline;

    void OnPlayerInput(const Authority::Simulation::AuthoritativeMovementResult& result) override
    {
        using Decision = Authority::Simulation::AuthoritativeMovementDecision;
        const auto& position = result.finalPosition;
        if (result.inputSequence != summary.commands + 1 || result.entityId != 1 ||
            !std::isfinite(position.x) || !std::isfinite(position.y) || !std::isfinite(position.z))
        {
            invalid = true;
            return;
        }
        baseline.Observe(result);
        ++summary.commands;
        if (result.decision == Decision::Clamped) ++summary.clamped;
        summary.x = position.x;
        summary.y = position.y;
        summary.z = position.z;
        Mix(static_cast<std::uint32_t>(result.decision));
        Mix(result.buttonMask);
        MixFloat(result.lookYaw);
        MixFloat(result.lookPitch);
        MixFloat(position.x);
        MixFloat(position.y);
        MixFloat(position.z);
    }

    // Read only after the tick thread has joined. An ACK alone can indicate
    // a rejection, so the accepted result count must match the entire tape.
    bool Complete(const Input::InputReplay& tape, std::uint32_t acks, ZoneInputReport& output)
    {
        if (!acks || tape.Commands().size() != acks) return false;
        summary.ticks = tape.Duration();
        if (invalid || summary.commands != acks)
        {
            // Only accepted results reach OnPlayerInput. At the first gap the
            // contiguous prefix stops growing, even if later commands succeed.
            output = summary;
            if (summary.commands < acks)
            {
                const auto commands = tape.Commands();
                const auto offset = commands[summary.commands].simulationTick - commands.front().simulationTick;
                output.difference = ZoneInputDifference{summary.commands + 1, offset, "zone.accepted", 1, 0};
            }
            return false;
        }
        Mix(tape.Rate());
        Mix(summary.commands);
        for (const auto& cmd : tape.Commands())
        {
            Mix(cmd.simulationTick - tape.Commands().front().simulationTick);
            Mix(cmd.buttons);
            Mix(static_cast<std::uint32_t>(cmd.moveX));
            Mix(static_cast<std::uint32_t>(cmd.moveY));
            Mix(static_cast<std::uint32_t>(cmd.lookX));
            Mix(static_cast<std::uint32_t>(cmd.lookY));
        }
        for (int shift = 60; shift >= 0; shift -= 4)
            summary.hash += "0123456789abcdef"[(hash >> shift) & 15];
        output = summary;
        return true;
    }

private:
    void Mix(std::uint32_t value) noexcept
    {
        for (unsigned i = 0; i < 4; ++i)
        {
            hash ^= (value >> (8 * i)) & 255u;
            hash *= 1099511628211ull;
        }
    }
    void MixFloat(float value) noexcept
    {
        Mix(value == 0 ? 0u : std::bit_cast<std::uint32_t>(value));
    }
    std::uint64_t hash = 14695981039346656037ull;
    ZoneInputReport summary;
    bool invalid = false;
};
} // namespace

struct RuntimeZoneInput::Session
{
    OutcomeTrace trace;
    Authority::ZoneServer server{LocalConfig()};
    Authority::Simulation::MovementPrediction prediction{
        [this] {
            Authority::Simulation::AuthoritativeMovementCoreConfig config;
            config.response = server.GetConfig().movementResponse;
            config.movementValidator.maxAcceleration = server.GetConfig().movementAcceleration;
            return config;
        }(), 1.f / server.GetConfig().tickRateHz};
    asio::io_context io;
    Tcp::socket socket{io};
    std::thread worker;
    std::filesystem::path recording;
    std::array<std::uint8_t, Net::MAX_PACKET_SIZE> incoming{};
    std::size_t received = 0, sent = 0;
    bool failed = false;

    ~Session() { Stop(); }

    void Stop()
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
            std::uint64_t generation = 0;
            if (bytes.size() < Net::kServerPacketFrameHeaderSize ||
                !Input::ZoneInputFrames::Decode(bytes.subspan(Net::kServerPacketFrameHeaderSize),
                                               command, generation) || !generation)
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

    bool Open(RuntimeScriptInputPort& input)
    {
        server.AddListener(&trace);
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
        // Never send an unbound first command, including during replay.
        while (Clock::now() < deadline)
        {
            Net::Packet packet;
            if (!Read(packet))
            {
                if (failed) return false;
                std::this_thread::sleep_for(1ms);
                continue;
            }
            if (packet.GetType() == Net::PacketType::InputBinding)
                return input.ReceiveInputBinding(packet);
        }
        return false;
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

bool RuntimeZoneInput::Prepare()
{
    if (session_ || input_.CommandStream())
    {
        error_ = "Input transport already active.";
        return false;
    }
    error_.clear();
    acknowledged_ = 0;
    prediction_ = {};
    report_ = {};
    auto layout = Layout(input_.EffectiveMap());
    if (layout.move.empty() && !layout.digitalMove && layout.look.empty() && layout.buttons.empty())
        return Fail("Local zone needs Move, four movement buttons, Look, Jump, Interact, Sprint, Crouch or Dodge.");
    try
    {
        session_ = std::make_unique<Session>();
        if (!input_.ConnectInput(std::move(layout), 1,
                [this](auto bytes) { return session_->SendCommand(bytes); }, session_->server.GetConfig().tickRateHz))
            return Fail("Cannot bind the local zone input layout.");
        return true;
    }
    catch (const std::system_error& e) { return Fail(e.what()); }
}

bool RuntimeZoneInput::Open()
{
    try
    {
        return session_->Open(input_) || Fail("Local zone handshake failed.");
    }
    catch (const std::system_error& e) { return Fail(e.what()); }
}

bool RuntimeZoneInput::Start(const std::filesystem::path& recording)
{
    if (!Prepare()) return false;
    std::error_code ec;
    if (!recording.empty() && (std::filesystem::exists(recording, ec) || ec))
        return Fail("Choose a new path for input recording.");
    session_->recording = recording;
    if (!recording.empty() && !input_.StartInputRecording())
        return Fail("Cannot start input recording.");
    return Open();
}

bool RuntimeZoneInput::Replay(const std::filesystem::path& file, std::string expected,
                              const InputBaselineOptions& baseline)
{
    if (!Prepare()) return false;
    Input::InputReplay tape;
    const auto hz = session_->server.GetConfig().tickRateHz;
    const auto& stream = *input_.CommandStream();
    const auto status = tape.Load(file, stream, hz);
    if (status != Input::ReplayResult::Ok) return Fail(Input::ReplayMessage(status));
    if (const auto error = session_->trace.baseline.Prepare(baseline, tape); !error.empty())
        return Fail(error.c_str());
    if (tape.Play(stream, hz) != Input::ReplayResult::Ok) return Fail("Cannot start input replay.");
    if (!Open()) return false;

    // Preserve sparse captures. A missing tick costs time but sends no command.
    // Keep the queue short even when the file is larger than the history ring.
    const auto origin = tape.Commands().front().simulationTick;
    auto base = session_->Tick() + 1;
    auto progress = Clock::now();
    auto lastTick = session_->Tick();
    auto lastAck = acknowledged_;
    for (const auto& source : tape.Commands())
    {
        const auto offset = source.simulationTick - origin;
        for (;;)
        {
            if (!Pump()) return false;
            input_.FlushNetworkInput();
            const auto tick = session_->Tick();
            const auto& history = stream.History();
            const auto outstanding = history.GetPendingCount() + history.GetUnackedCount();
            if (acknowledged_ != lastAck || (!outstanding && tick != lastTick))
                progress = Clock::now();
            lastTick = tick;
            lastAck = acknowledged_;
            if (Clock::now() - progress >= 5s) return Fail("Local zone stalled during input replay.");
            if (base + offset <= tick + 4 && outstanding < 8 && !history.IsFull())
            {
                // Rebase after a process stall without compressing later gaps.
                if (base + offset <= tick) base = tick + 1 - offset;
                if (base + offset > std::numeric_limits<std::uint32_t>::max() ||
                    (offset != tape.Cursor() && !tape.Seek(offset)) ||
                    !input_.QueueReplayTick(tape, static_cast<std::uint32_t>(base + offset)))
                    return Fail("Could not queue replay command.");
                Predict();
                input_.FlushNetworkInput();
                break;
            }
            std::this_thread::sleep_for(1ms);
        }
    }
    if (!Drain()) return false;
    if (tape.Mode() != Input::ReplayMode::Finished) return Fail("Incomplete input replay.");
    const bool complete = session_->trace.Complete(tape, acknowledged_, report_);
    const bool hashMatched = expected.empty() || expected == report_.hash;
    if (const auto error = session_->trace.baseline.Finish(report_, complete && hashMatched); !error.empty())
        return Fail(error.c_str());
    if (!complete) return Fail("Zone did not accept the complete input replay.");
    input_.DisconnectInput();
    session_.reset();
    if (!hashMatched)
    {
        error_ = "Input replay diverged: expected " + expected + ", got " + report_.hash;
        return false;
    }
    return true;
}

void RuntimeZoneInput::Predict()
{
    auto& prediction = session_->prediction;
    prediction.Predict(*input_.CommandStream());
    const auto& pos = prediction.Current().position;
    prediction_ = {prediction.Sequence(), prediction.Confirmed(), prediction.Corrections(),
                   prediction.Replayed(), pos.x, pos.y, pos.z};
}

bool RuntimeZoneInput::Pump()
{
    if (!session_ || !input_.CommandStream()) return Fail("Local zone input disconnected.");
    for (unsigned n = 0; n < 128; ++n)
    {
        Net::Packet packet;
        if (!session_->Read(packet)) break;
        if (packet.GetType() == Net::PacketType::InputBinding)
        {
            // Local recordings describe a single actor. Never splice a second
            // control lifetime into the trace or an unfinished TCP write.
            const auto current = input_.CommandStream()->ZoneGeneration();
            if (!input_.ReceiveInputBinding(packet) || input_.CommandStream()->ZoneGeneration() != current)
                return Fail("Unexpected actor change during local input session.");
            continue;
        }
        if (packet.GetType() != Net::PacketType::InputAck) continue;
        if (!input_.CommandStream()->History().GetUnackedCount() ||
            !input_.ReconcileMovement(session_->prediction, packet) ||
            input_.CommandStream()->LastAck() != acknowledged_ + 1)
            return Fail("Local zone input acknowledgement mismatch.");
        ++acknowledged_;
    }
    if (prediction_.confirmed != acknowledged_) Predict();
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
    Predict();
    return true;
}

bool RuntimeZoneInput::Drain()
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
    if (prediction_.confirmed != prediction_.sequence || prediction_.confirmed != acknowledged_)
        return Fail("Local prediction did not converge on the last acknowledged command.");
    session_->Stop();
    return true;
}

bool RuntimeZoneInput::Finish()
{
    if (!Drain()) return false;
    if (!session_->recording.empty())
    {
        const auto capture = input_.TakeInputRecording();
        if (!capture || capture->CaptureStatus() != Input::ReplayResult::Ok ||
            !session_->trace.Complete(*capture, acknowledged_, report_))
            return Fail("Zone did not accept the complete input recording.");
        std::error_code ec;
        if (std::filesystem::exists(session_->recording, ec) || ec ||
            capture->Save(session_->recording) != Input::ReplayResult::Ok)
            return Fail("Cannot save the complete input recording.");
    }
    input_.DisconnectInput();
    session_.reset();
    return true;
}
} // namespace SagaRuntimeApp
