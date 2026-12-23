// SPDX-License-Identifier: MPL-2.0
/// @file RuntimeNetCost.h
/// @brief Measures what each part of a multiplayer game sends, so the editor
///        can show the cost next to the object or behavior that causes it.
///
/// Every message the game hands to the network is counted here once, with
/// the bytes it carries, how many players get it and who sent it: an object
/// the server keeps in step, a shared value such as the score text, or a
/// behavior's RPC, [Sync] values or own channel. Nothing is estimated: a
/// message to every player counts its bytes once per player.
///
/// Once a second the meter rolls its window and writes a small JSON report
/// next to the Play result (net-cost.json on the server, net-cost.player-1.json
/// on a player). The report also carries the bytes the socket really sent in
/// that second, packet headers, acknowledgements and resends included, so the
/// parts can be compared with the whole.

#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace SagaRuntimeApp
{

/// What carried the bytes.
enum class RuntimeNetCostKind : std::uint8_t
{
    World,   ///< An object's position, rotation, scale, colour or visibility.
    Shared,  ///< A shared value such as Screen.Text or a score.
    Rpc,     ///< A behavior's [Rpc.*] call.
    Sync,    ///< A behavior's [Sync] values.
    Message, ///< A behavior's own channel (low level ScriptNet.Send).
    Players, ///< Who joined and left.
    Owner,   ///< Who moves which object.
    Moves,   ///< A player's own character, sent to the server.
};

/// Detail of a World send for an object a player moves (its character).
inline constexpr std::string_view kNetCostPlayerOwned = "player";

[[nodiscard]] std::string_view RuntimeNetCostKindName(RuntimeNetCostKind kind) noexcept;

/// Fields of an object that went out (World only); same bits as the wire.
enum RuntimeNetCostField : std::uint8_t
{
    kCostFieldFlags = 1 << 0,
    kCostFieldPosition = 1 << 1,
    kCostFieldRotation = 1 << 2,
    kCostFieldScale = 1 << 3,
    kCostFieldColor = 1 << 4,
    kCostFieldDestroyed = 1 << 5,
    kCostFieldOutOfRange = 1 << 6,
};

/// One line of the report: one source, over the last window.
struct RuntimeNetCostLine
{
    RuntimeNetCostKind kind = RuntimeNetCostKind::World;
    std::string entityId;      ///< Scene id of the object; empty when none.
    std::string entityName;    ///< Its name in the scene.
    std::string behavior;      ///< Behavior class; empty when none.
    std::string detail;        ///< Fields, shared key or channel.
    double bytesPerSecond = 0.0;
    double sendsPerSecond = 0.0;  ///< Times it was sent, whatever the recipients.
    std::uint32_t recipients = 0; ///< Most players one send reached.
    bool playerOwned = false;     ///< World only: a player moves it (a character).
};

struct RuntimeNetCostReport
{
    std::string role;             ///< "server" or "player".
    std::string playerName;       ///< On a player: its name.
    std::uint32_t players = 0;    ///< Players in the game.
    std::uint32_t sendRateHz = 0; ///< How often the server sends the world.
    double seconds = 0.0;         ///< Length of the measured window.
    double wireBytesPerSecond = 0.0; ///< What the socket sent, headers included.
    double partsBytesPerSecond = 0.0; ///< Sum of the lines.
    std::vector<RuntimeNetCostLine> lines; ///< Most expensive first.
};

class RuntimeNetCostMeter
{
public:
    /// reportPath empty: measure only (tests), write nothing.
    RuntimeNetCostMeter(std::filesystem::path reportPath, std::string role,
                        std::uint32_t sendRateHz);

    /// Scene id and name of an entity by index (script handle - 1); empty
    /// when there is none. Asked once per source and window, so objects
    /// the game spawns while it plays are named too.
    using EntityLookup = std::function<std::pair<std::string, std::string>(std::size_t)>;
    void SetEntityLookup(EntityLookup lookup) { lookup_ = std::move(lookup); }
    /// Objects are counted by index, and another scene has others.
    void BeginScene() { window_.clear(); }
    void SetPlayerName(std::string name) { playerName_ = std::move(name); }

    /// Counts one send: bytes is what one recipient gets. A message sent to
    /// players one at a time in the same pass (the world, shared values)
    /// passes the same round for each, so it counts as one send to several.
    void Count(RuntimeNetCostKind kind, std::optional<std::size_t> entityIndex,
               std::string_view behavior, std::string_view detail, std::size_t bytes,
               std::uint32_t recipients, std::uint8_t worldFields = 0, std::uint64_t round = 0);

    /// Call once a frame. When a second has passed since the window began,
    /// closes it, keeps it as the latest report and writes the report file.
    /// wireBytesSent is the socket's running total of bytes sent.
    /// Returns true when a window closed.
    bool Tick(std::uint32_t nowMs, std::uint32_t players, std::uint64_t wireBytesSent);

    /// The last closed window; empty lines before the first second.
    [[nodiscard]] const RuntimeNetCostReport& Latest() const noexcept { return latest_; }
    [[nodiscard]] const std::filesystem::path& ReportPath() const noexcept { return path_; }

    /// The report as JSON (format saga.net-cost/1).
    [[nodiscard]] static std::string ToJson(const RuntimeNetCostReport& report);

    /// Where a Play process writes its report: next to its result file, as
    /// net-cost.json, or net-cost.<tag>.json for a player window.
    [[nodiscard]] static std::filesystem::path ReportPathFor(
        const std::filesystem::path& resultPath, std::string_view outputTag);

private:
    struct Key
    {
        RuntimeNetCostKind kind;
        std::size_t entity; ///< SIZE_MAX when none.
        std::string behavior;
        std::string detail;
        bool operator<(const Key& other) const
        {
            return std::tie(kind, entity, behavior, detail) <
                std::tie(other.kind, other.entity, other.behavior, other.detail);
        }
    };
    struct Tally
    {
        std::uint64_t bytes = 0;
        std::uint64_t sends = 0;
        std::uint32_t recipients = 0;
        std::uint8_t fields = 0;
        std::uint64_t lastRound = 0;
        std::uint32_t roundRecipients = 0;
        std::string entityId;
        std::string entityName;
    };

    void Write() const;

    std::filesystem::path path_;
    std::string role_;
    std::string playerName_;
    std::uint32_t sendRateHz_ = 0;
    EntityLookup lookup_;
    std::map<Key, Tally> window_;
    std::optional<std::uint32_t> windowStartMs_;
    std::uint64_t wireAtStart_ = 0;
    RuntimeNetCostReport latest_;
};

} // namespace SagaRuntimeApp
