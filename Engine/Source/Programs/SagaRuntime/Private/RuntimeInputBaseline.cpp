// SPDX-License-Identifier: MPL-2.0
#include "RuntimeInputBaseline.h"

#include <SagaEngine/Input/Replay/InputReplay.h>
#include <SagaEngine/ServerAuthority/Simulation/AuthoritativeMovementCore.h>
#include <SagaRuntime/Play/RuntimePlayContracts.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <fstream>

namespace SagaRuntimeApp
{
namespace
{
namespace fs = std::filesystem;
using SagaEngine::Input::InputReplay;
using SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementDecision;

// Little-endian, versioned independently from the replay. One fixed-width row
// per accepted command. No absolute timestamps, network IDs or struct padding.
constexpr std::string_view Magic = "SAGAZON1";
constexpr std::size_t Header = 24, Digest = 7 + 64; // sha256: + hex
enum Column : std::uint32_t
{
    Tick, Buttons, MoveX, MoveY, LookX, LookY, Decision, AcceptedButtons,
    Yaw, Pitch, PositionX, PositionY, PositionZ, Columns
};
constexpr std::array<const char*, Columns> Names{
    "input.tickOffset", "input.buttons", "input.moveX", "input.moveY", "input.lookX", "input.lookY",
    "zone.decision", "zone.buttons", "zone.lookYaw", "zone.lookPitch",
    "zone.position.x", "zone.position.y", "zone.position.z"};
constexpr std::size_t Stride = Columns * 4;

std::uint32_t Read(std::string_view bytes, std::size_t offset) noexcept
{
    std::uint32_t result = 0;
    for (unsigned i = 0; i < 4; ++i)
        result |= std::uint32_t{static_cast<unsigned char>(bytes[offset + i])} << (8 * i);
    return result;
}

void Put(std::string& bytes, std::size_t offset, std::uint32_t value) noexcept
{
    for (unsigned i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<char>((value >> (8 * i)) & 255u);
}

double Display(std::uint32_t column, std::uint32_t value) noexcept
{
    if (column >= Yaw) return std::bit_cast<float>(value);
    if (column >= MoveX && column <= LookY)
        return SagaEngine::Input::FloatFromFixed(std::bit_cast<std::int32_t>(value));
    return value;
}

bool ValidRows(std::string_view bytes, std::uint32_t count)
{
    std::uint32_t previous = 0;
    for (std::uint32_t i = 0; i < count; ++i)
    {
        const auto row = Header + i * Stride;
        const auto tick = Read(bytes, row);
        if ((!i && tick) || (i && tick <= previous) || tick >= InputReplay::kMaxTicks) return false;
        previous = tick;
        const auto decision = Read(bytes, row + Decision * 4);
        if (decision != static_cast<std::uint32_t>(AuthoritativeMovementDecision::Accepted) &&
            decision != static_cast<std::uint32_t>(AuthoritativeMovementDecision::Clamped)) return false;
        for (auto field = std::uint32_t{Yaw}; field < Columns; ++field)
            if (!std::isfinite(Display(field, Read(bytes, row + field * 4)))) return false;
    }
    return true;
}

bool Publish(const fs::path& file, const std::string& bytes)
{
    const auto digest = SagaRuntime::Play::Sha256Bytes(bytes);
    if (digest.size() != Digest) return false;
    std::error_code ec;
    auto staging = file;
    staging += ".writing";
    if (!fs::create_directory(staging, ec)) return false;
    const auto temporary = staging / "baseline.tmp";
    std::ofstream out(temporary, std::ios::binary);
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    out.write(digest.data(), static_cast<std::streamsize>(digest.size()));
    out.close();
    // Atomic publish without replacing a file that appeared during replay.
    if (out) fs::create_hard_link(temporary, file, ec);
    const bool saved = out && !ec;
    fs::remove(temporary, ec);
    fs::remove(staging, ec);
    return saved;
}
} // namespace

std::string RuntimeInputBaseline::Prepare(const InputBaselineOptions& options, const InputReplay& tape)
{
    if (options.write.empty() && options.check.empty()) return {};
    if (!options.write.empty() && !options.check.empty()) return "Conflicting input baseline options.";
    const auto commands = tape.Commands();
    if (commands.empty() || commands.size() > InputReplay::kMaxTicks) return "Invalid baseline input.";
    const auto size = static_cast<std::uint32_t>(commands.size());
    output_ = options.write;
    if (!output_.empty())
    {
        std::error_code ec;
        if (output_.filename().empty() || fs::exists(output_, ec) || ec)
            return "Choose a new path for the input baseline.";
        count_ = size;
        bytes_.resize(Header + count_ * Stride);
        std::copy(Magic.begin(), Magic.end(), bytes_.begin());
        Put(bytes_, 8, static_cast<std::uint32_t>(tape.LayoutId()));
        Put(bytes_, 12, static_cast<std::uint32_t>(tape.LayoutId() >> 32));
        Put(bytes_, 16, tape.Rate());
        Put(bytes_, 20, count_);
    }
    else
    {
        std::ifstream in(options.check, std::ios::binary | std::ios::ate);
        if (!in) return "Cannot open input baseline.";
        const auto length = static_cast<std::streamoff>(in.tellg());
        if (length < static_cast<std::streamoff>(Header + Stride + Digest) ||
            length > static_cast<std::streamoff>(Header + InputReplay::kMaxTicks * Stride + Digest))
            return "Invalid input baseline size.";
        bytes_.resize(static_cast<std::size_t>(length) - Digest);
        std::string digest(Digest, '\0');
        in.seekg(0);
        if (!in.read(bytes_.data(), static_cast<std::streamsize>(bytes_.size())) ||
            !in.read(digest.data(), static_cast<std::streamsize>(Digest)) || !bytes_.starts_with(Magic))
            return "Invalid input baseline format.";
        if (SagaRuntime::Play::Sha256Bytes(bytes_) != digest) return "Input baseline checksum failed.";
        count_ = Read(bytes_, 20);
        if (!count_ || count_ > InputReplay::kMaxTicks || bytes_.size() != Header + count_ * Stride ||
            !ValidRows(bytes_, count_)) return "Invalid input baseline records.";
        const auto layout = Read(bytes_, 8) | (std::uint64_t{Read(bytes_, 12)} << 32);
        if (layout != tape.LayoutId() || Read(bytes_, 16) != tape.Rate())
            return "Input baseline layout or tick rate does not match.";
        if (count_ != size)
        {
            const auto first = std::min(count_, size);
            const auto tick = count_ > size ? Read(bytes_, Header + first * Stride)
                : commands[first].simulationTick - commands.front().simulationTick;
            difference_ = ZoneInputDifference{first + 1, tick, "input.present",
                count_ > size ? 1.0 : 0.0, count_ > size ? 0.0 : 1.0};
        }
    }
    for (std::uint32_t i = 0; i < std::min(count_, size); ++i)
    {
        const auto& cmd = commands[i];
        Field(i, Tick, cmd.simulationTick - commands.front().simulationTick);
        Field(i, Buttons, cmd.buttons);
        Field(i, MoveX, static_cast<std::uint32_t>(cmd.moveX));
        Field(i, MoveY, static_cast<std::uint32_t>(cmd.moveY));
        Field(i, LookX, static_cast<std::uint32_t>(cmd.lookX));
        Field(i, LookY, static_cast<std::uint32_t>(cmd.lookY));
    }
    return {};
}

void RuntimeInputBaseline::Field(std::uint32_t index, std::uint32_t column, std::uint32_t value) noexcept
{
    const auto row = Header + index * Stride;
    const auto offset = row + 4 * column;
    if (!output_.empty())
    {
        Put(bytes_, offset, value);
        return;
    }
    // An earlier authoritative difference supersedes a later input difference.
    // For the same command, report the input change before its consequences.
    if (difference_ && difference_->command <= index + 1) return;
    const auto expected = Read(bytes_, offset);
    if (expected != value)
        difference_ = ZoneInputDifference{index + 1, Read(bytes_, row), Names[column],
            Display(column, expected), Display(column, value)};
}

void RuntimeInputBaseline::Observe(
    const SagaEngine::ServerAuthority::Simulation::AuthoritativeMovementResult& result) noexcept
{
    if (!result.inputSequence || result.inputSequence > count_) return;
    const auto i = static_cast<std::uint32_t>(result.inputSequence - 1);
    const auto bits = [](float v) { return v == 0 ? 0u : std::bit_cast<std::uint32_t>(v); };
    Field(i, Decision, static_cast<std::uint32_t>(result.decision));
    Field(i, AcceptedButtons, result.buttonMask);
    Field(i, Yaw, bits(result.lookYaw));
    Field(i, Pitch, bits(result.lookPitch));
    Field(i, PositionX, bits(result.finalPosition.x));
    Field(i, PositionY, bits(result.finalPosition.y));
    Field(i, PositionZ, bits(result.finalPosition.z));
}

std::string RuntimeInputBaseline::Finish(ZoneInputReport& report, bool canPublish) const
{
    if (difference_ && (!report.difference || difference_->command <= report.difference->command))
        report.difference = difference_;
    if (report.difference)
        return "Input replay differs at command " + std::to_string(report.difference->command) +
            " (" + report.difference->field + ").";
    if (canPublish && !output_.empty() && !Publish(output_, bytes_))
        return "Cannot publish input baseline. Choose a new file on a volume supporting hard links.";
    return {};
}
} // namespace SagaRuntimeApp
