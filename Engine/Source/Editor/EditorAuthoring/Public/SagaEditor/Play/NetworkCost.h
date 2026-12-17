// SPDX-License-Identifier: MPL-2.0
/// @file NetworkCost.h
/// @brief What each object and behavior really sends while a server Play
///        runs, said for a person, with a warning where it is expensive.
///
/// The game measures this itself (SagaRuntime --net-cost): once a second
/// the server and every player window write net-cost*.json beside their
/// Play result. Nothing here estimates; it reads those reports, names each
/// source, and flags the few that send at full rate to every player, with
/// the two usual ways out: send less often, or write that part with low
/// level networking.

#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace SagaEditor
{

/// One source from one report, as the game wrote it.
struct NetworkCostLine
{
    std::string kind;       ///< world, shared, rpc, sync, message, players, owner or moves.
    std::string entityId;   ///< Scene id; empty for the game itself.
    std::string name;       ///< Object name in the scene.
    std::string behavior;   ///< Behavior class that sent it; empty when none.
    std::string detail;     ///< Fields, shared key or channel.
    double bytesPerSecond = 0.0;
    double sendsPerSecond = 0.0;
    std::uint32_t recipients = 0;
    bool playerOwned = false; ///< A player moves this object (its character).
};

/// One process's report (format saga.net-cost/1).
struct NetworkCostReport
{
    std::string role;        ///< "server" or "player".
    std::string playerName;
    std::uint32_t players = 0;
    std::uint32_t sendRateHz = 0;
    double wireBytesPerSecond = 0.0;  ///< What its socket sent, headers included.
    std::vector<NetworkCostLine> lines;
};

[[nodiscard]] std::optional<NetworkCostReport> ParseNetworkCostReport(std::string_view json);
[[nodiscard]] std::optional<NetworkCostReport> ReadNetworkCostReport(
    const std::filesystem::path& path);

/// One thing the editor shows: a source, its cost and what to do about it.
struct NetworkCostItem
{
    std::string entityId;
    std::string name;      ///< Object name, or the behavior when it has none.
    std::string behavior;
    std::string what;      ///< "Movement (position, rotation)", "RPC calls", ...
    std::string sender;    ///< "Server" or the player window's name.
    double bytesPerSecond = 0.0;
    double sendsPerSecond = 0.0;
    std::uint32_t recipients = 0;
    std::string summary;   ///< "3.1 KB/s to 2 players".
    bool expensive = false;
    std::string warning;   ///< Why it is expensive; empty when it is not.
    std::vector<std::string> suggestions; ///< Send less often; write it with low level.
};

/// Everything one object sends, added up.
struct NetworkCostEntity
{
    double bytesPerSecond = 0.0;
    bool expensive = false;
    std::string summary;   ///< "3.1 KB/s"
    std::string warning;   ///< The first warning, when there is one.
};

struct NetworkCostView
{
    bool measured = false;          ///< At least one report was read.
    std::uint32_t players = 0;
    double totalBytesPerSecond = 0.0; ///< Server and players, headers included.
    std::vector<NetworkCostItem> items; ///< Most expensive first.
    std::map<std::string, NetworkCostEntity> byEntity;
    std::size_t warnings = 0;
};

/// Sends a second at or above this, to every player, count as every frame.
inline constexpr double kNetworkCostEveryFrameSends = 15.0;
/// One source sending at least this much is expensive whatever its rate.
inline constexpr double kNetworkCostHeavyBytesPerSecond = 8.0 * 1024.0;

/// Builds the view from the reports of one Play (server first).
[[nodiscard]] NetworkCostView DescribeNetworkCost(const std::vector<NetworkCostReport>& reports);
/// Reads whichever of the paths exist and describes them.
[[nodiscard]] NetworkCostView ReadNetworkCost(const std::vector<std::filesystem::path>& paths);

/// "640 B/s", "3.1 KB/s" or "1.2 MB/s".
[[nodiscard]] std::string FormatBytesPerSecond(double bytesPerSecond);

/// When the editor shows network cost: never, only where it is expensive,
/// or for every object that sends.
enum class NetworkCostVisibility { Off, Expensive, Always };

[[nodiscard]] std::optional<NetworkCostVisibility> ParseNetworkCostVisibility(std::string_view text);
[[nodiscard]] std::string_view NetworkCostVisibilityName(NetworkCostVisibility visibility) noexcept;

} // namespace SagaEditor
