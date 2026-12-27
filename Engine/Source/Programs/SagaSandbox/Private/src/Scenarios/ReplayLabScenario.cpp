// SPDX-License-Identifier: MPL-2.0
#include "SagaSandbox/Core/ScenarioRegistry.h"
#include "SagaEngine/Core/Platform/ProcessPaths.h"
#include "SagaSandbox/ReplayLabSession.h"
#include "SagaSandbox/UI/SwissTechnical.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string_view>
#include <type_traits>

namespace SagaSandbox
{
namespace
{
using namespace SagaEngine::Replay;
using SagaEngine::Math::Vec3;
using SagaEngine::ECS::EntityKey;

const char* ErrorText(WorldRecordResult result)
{
    switch (result)
    {
    case WorldRecordResult::Ok: return "";
    case WorldRecordResult::IoError: return "Cannot read file. Check the path and permissions.";
    case WorldRecordResult::UnsupportedVersion: return "Recording version is incompatible.";
    case WorldRecordResult::ChecksumMismatch: return "Checksum mismatch. The recording is damaged.";
    case WorldRecordResult::InvalidWorld: return "Cannot restore world. Check build and component registrations.";
    case WorldRecordResult::LimitReached: return "Recording exceeds playback limits.";
    default: return "Expected a valid .sagaworld or .saganet recording.";
    }
}

const char* EventName(NetEventKind kind)
{
    switch (kind)
    {
    case NetEventKind::Joined: return "Joined";
    case NetEventKind::Left: return "Left";
    case NetEventKind::OwnerChanged: return "Owner changed";
    case NetEventKind::Received: return "Received";
    case NetEventKind::Sent: return "Sent";
    case NetEventKind::Disconnected: return "Disconnected";
    }
    return "Unknown";
}

class ReplayLabScenario final : public IScenario
{
public:
    static constexpr ScenarioDescriptor kDescriptor{
        "replay_lab", "Replay Lab", "Network",
        "Scrub world and multiplayer recordings, trace actors and inspect network events."};

    const ScenarioDescriptor& GetDescriptor() const noexcept override { return kDescriptor; }
    bool OnInit() override
    {
        session.emplace();
        return Open(true);
    }
    void OnShutdown() override { session.reset(); }
    void OnPause() override { session->Player().Pause(); }

    void OnUpdate(float dt, std::uint64_t) override
    {
        auto& player = session->Player();
        if (player.Mode() != PlaybackMode::Playing || !(dt > 0.f) || !std::isfinite(dt)) return;
        const std::chrono::duration<double> elapsed{std::min(dt, 60.f) * speeds[speed]};
        Check(player.Advance(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed)));
    }

    void OnRenderDebugUI() override
    {
        const auto* vp = ImGui::GetMainViewport();
        const float top = Swiss::BarHeight() + 16;
        ImGui::SetNextWindowPos({vp->Pos.x + 16, vp->Pos.y + top}, ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize({std::min(980.f, vp->Size.x - 32), std::min(675.f, vp->Size.y - top - 16)},
                                 ImGuiCond_FirstUseEver);
        if (ImGui::Begin("Replay Lab###ReplayLab"))
        {
            Files();
            Transport();
            const auto space = ImGui::GetContentRegionAvail();
            const bool wide = space.x >= 760;
            const float height = wide ? std::max(260.f, space.y) : 275.f;
            if (ImGui::BeginChild("Map", {wide ? space.x * 0.53f : 0.f, height})) Map();
            ImGui::EndChild();
            if (wide) ImGui::SameLine();
            if (ImGui::BeginChild("Inspector", {0, height})) Inspector();
            ImGui::EndChild();
        }
        ImGui::End();
    }

private:
    std::optional<ReplayLabSession> session;
    char path[2048]{};
    std::string source, error;
    static constexpr float speeds[]{0.25f, 0.5f, 1.f, 2.f, 4.f};
    int speed = 2;
    bool xy = false;
    std::vector<float> markers;

    bool Open(bool demo)
    {
        WorldRecordResult result;
        try
        {
            std::string_view text{path};
            if (text.size() >= 2 && text.front() == '"' && text.back() == '"')
                text = text.substr(1, text.size() - 2);
            result = demo ? session->OpenDemo() :
                session->Load(SagaEngine::Core::PathFromUtf8(text));
        }
        catch (const std::filesystem::filesystem_error&)
        {
            error = "Invalid file path.";
            return false;
        }
        error = ErrorText(result);
        if (result != WorldRecordResult::Ok) return false;
        source = demo ? "Demo" : path;
        speed = 2;
        const auto& tape = session->Player().Recording();
        const auto first = *tape.TickAt(0);
        const auto span = static_cast<double>(std::max<std::uint64_t>(1, tape.Duration() - 1));
        // Collapse dense traffic into display columns once, outside the render loop.
        markers.clear();
        for (const auto& e : session->Events())
        {
            const float u = static_cast<float>((e.tick - first) / span);
            if (markers.empty() || u - markers.back() >= 1.f / 1024) markers.push_back(u);
        }
        return true;
    }

    void Files()
    {
        ImGui::SetNextItemWidth(std::max(120.f, ImGui::GetContentRegionAvail().x - 150.f));
        const bool enter = ImGui::InputTextWithHint("##file", "Trusted file path (.sagaworld or .saganet)",
            path, sizeof(path), ImGuiInputTextFlags_EnterReturnsTrue);
        ImGui::SameLine();
        if (ImGui::Button("Open") || enter) Open(false);
        ImGui::SameLine();
        if (ImGui::Button("Demo")) Open(true);
        if (!error.empty()) ImGui::TextColored(Swiss::Rgb(0xffae80), "%s", error.c_str());
        if (const auto* net = session->Network())
        {
            const auto& frame = *session->Frame();
            ImGui::Text("%s   /   %s   /   %zu players   /   %zu events", net->GameIdentity().c_str(),
                frame.localPlayer ? "Client" : "Server", frame.players.size(), session->Events().size());
        }
        else ImGui::TextUnformatted("World recording");
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s", source.c_str());
    }

    void Check(PlaybackResult result)
    {
        if (result == PlaybackResult::Ok) return;
        session->Player().Pause();
        error = "Playback could not restore this tick.";
    }

    void Transport()
    {
        auto& player = session->Player();
        const auto& tape = player.Recording();
        const ImS64 first = *tape.TickAt(0), last = *tape.TickAt(tape.FrameCount() - 1);
        ImS64 tick = *player.Tick();
        ImGui::BeginDisabled(first == last);
        ImGui::PushStyleColor(ImGuiCol_Button, Swiss::Rgb(0x1f5eff));
        const bool playing = player.Mode() == PlaybackMode::Playing;
        if (ImGui::Button(playing ? "Pause" : "Play", {72, 0}))
        {
            if (playing) player.Pause();
            else Check(player.Play());
        }
        ImGui::PopStyleColor();
        ImGui::SameLine();
        if (ImGui::Button("Reset")) Check(player.Stop());
        const float width = ImGui::GetContentRegionAvail().x;
        for (bool next : {false, true})
        {
            if (width > 520 || (!next && width > 340)) ImGui::SameLine();
            ImGui::BeginDisabled(next ? tick == last : tick == first);
            if (ImGui::Button(next ? "+1" : "-1")) Check(player.Step(next ? 1 : -1));
            ImGui::SameLine();
            if (ImGui::Button(next ? "Next snapshot" : "Prev snapshot") && !session->SeekNeighbor(next))
                error = "Snapshot unavailable.";
            ImGui::EndDisabled();
        }
        if (width > 635 || (width > 315 && width <= 520)) ImGui::SameLine();
        ImGui::SetNextItemWidth(95);
        ImGui::Combo("##speed", &speed, "0.25x\0" "0.5x\0" "1x\0" "2x\0" "4x\0");
        tick = *player.Tick();
        ImGui::SetNextItemWidth(-1);
        if (ImGui::SliderScalar("##clock", ImGuiDataType_S64, &tick, &first, &last, "Tick %lld",
                                ImGuiSliderFlags_AlwaysClamp))
        {
            player.Pause();
            Check(player.Seek(static_cast<std::uint32_t>(tick)));
        }
        ImGui::EndDisabled();
        const auto a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        for (float u : markers)
        {
            const float x = a.x + 2 + (b.x - a.x - 4) * u;
            ImGui::GetWindowDrawList()->AddLine({x, b.y - 4}, {x, b.y}, IM_COL32(255, 191, 105, 255), 2);
        }
        ImGui::TextDisabled("%.2f / %.2f s    %u Hz    Snapshot %u    %zu frames",
            (*player.Tick() - first + player.TickFraction()) / tape.Rate(),
            static_cast<double>(last - first) / tape.Rate(), tape.Rate(), *player.CheckpointTick(), tape.FrameCount());
    }

    void Follow(EntityKey key)
    {
        if (!session->Follow(key)) error = "Cannot extract a motion track for this actor.";
        else error.clear();
    }

    void Map()
    {
        const auto actors = session->Actors();
        const auto& player = session->Player();
        const auto& track = session->Track();
        const auto key = session->Selection();
        if (ImGui::SmallButton(xy ? "XY" : "XZ")) xy = !xy;
        ImGui::SameLine();
        if (key.id == SagaEngine::ECS::INVALID_ENTITY_ID) ImGui::TextDisabled("Select an actor to trace");
        else if (const auto pose = track.Sample(player))
            ImGui::Text("Ghost #%u.%u   %.2f   %.2f   %.2f", key.id, unsigned(key.version),
                        pose->position.x, pose->position.y, pose->position.z);
        else ImGui::TextDisabled("Ghost #%u.%u hidden", key.id, unsigned(key.version));

        const auto origin = ImGui::GetCursorScreenPos();
        const auto size = ImGui::GetContentRegionAvail();
        if (size.x < 60 || size.y < 60) return;
        ImGui::InvisibleButton("##plot", size);
        auto* draw = ImGui::GetWindowDrawList();
        const ImVec2 end{origin.x + size.x, origin.y + size.y};
        draw->PushClipRect(origin, end, true);
        draw->AddRectFilled(origin, end, IM_COL32(20, 21, 25, 255));
        constexpr auto grid = IM_COL32(43, 47, 55, 255);
        for (float x = 0; x < size.x; x += 32)
            draw->AddLine({origin.x + x, origin.y}, {origin.x + x, end.y}, grid);
        for (float y = 0; y < size.y; y += 32)
            draw->AddLine({origin.x, origin.y + y}, {end.x, origin.y + y}, grid);

        const auto vertical = [&](Vec3 p) -> double { return xy ? p.y : p.z; };
        double left = 0, right = 0, low = 0, high = 0;
        bool empty = true;
        const auto fit = [&](Vec3 p)
        {
            if (empty)
            {
                left = right = p.x;
                low = high = vertical(p);
                empty = false;
            }
            left = std::min(left, double(p.x));
            right = std::max(right, double(p.x));
            low = std::min(low, vertical(p));
            high = std::max(high, vertical(p));
        };
        // Keep draw lists bounded. The clipped actor list still exposes all transforms.
        const auto plotted = actors.first(std::min<std::size_t>(512, actors.size()));
        for (const auto& actor : plotted) fit(actor.position);
        for (const auto& sample : session->Trail())
            if (sample.position) fit(*sample.position);
        const double scale = std::min((size.x - 48) / std::max(1., right - left),
                                      (size.y - 48) / std::max(1., high - low));
        const auto point = [&](Vec3 p)
        {
            return ImVec2{origin.x + size.x / 2 + float((p.x - (left + right) / 2) * scale),
                          origin.y + size.y / 2 - float((vertical(p) - (low + high) / 2) * scale)};
        };

        constexpr auto cyan = IM_COL32(93, 229, 211, 255);
        if (track.Rate())
        {
            std::optional<ImVec2> previous;
            for (const auto& sample : session->Trail())
            {
                if (!sample.position) { previous.reset(); continue; }
                const auto pos = point(*sample.position);
                if (previous) draw->AddLine(*previous, pos,
                    sample.tick <= *player.Tick() ? cyan : IM_COL32(68, 104, 112, 255), 2);
                previous = pos;
            }
        }
        const auto mouse = ImGui::GetMousePos();
        const ReplayLabSession::Actor* closest = nullptr;
        float best = 14.f * 14.f;
        for (const auto& actor : plotted)
        {
            const auto pos = point(actor.position);
            const float dx = mouse.x - pos.x, dy = mouse.y - pos.y;
            if (dx * dx + dy * dy < best)
            {
                best = dx * dx + dy * dy;
                closest = &actor;
            }
            draw->AddCircleFilled(pos, 5, actor.owner ? IM_COL32(126, 165, 255, 255) : IM_COL32_WHITE, 10);
        }
        if (const auto pose = track.Sample(player)) draw->AddCircle(point(pose->position), 10, cyan, 20, 2);
        if (closest && ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("Actor #%u.%u   Owner %u", closest->key.id, unsigned(closest->key.version), closest->owner);
            if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) Follow(closest->key);
        }
        if (actors.empty() || actors.size() > plotted.size())
            draw->AddText({origin.x + 10, origin.y + 10}, IM_COL32_WHITE,
                          actors.empty() ? "No visible transforms" : "Showing first 512 actors");
        draw->PopClipRect();
    }

    void Inspector()
    {
        if (!ImGui::BeginTabBar("Details")) return;
        if (session->Network() && ImGui::BeginTabItem("Events"))
        {
            const auto events = session->Events();
            ImGui::TextDisabled("%s", events.empty() ? "No events recorded" : "Select a row to jump to its tick");
            if (ImGui::BeginChild("EventRows"))
            {
                ImGuiListClipper clip;
                clip.Begin(static_cast<int>(events.size()));
                while (clip.Step())
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                    {
                        const auto& e = events[i];
                        char row[160];
                        const int offset = std::snprintf(row, sizeof(row), "%u    %s    P%u", e.tick, EventName(e.kind), e.peer);
                        if (e.kind == NetEventKind::OwnerChanged)
                            std::snprintf(row + offset, sizeof(row) - offset, "    #%llu", static_cast<unsigned long long>(e.entity));
                        if (e.kind == NetEventKind::Received || e.kind == NetEventKind::Sent)
                            std::snprintf(row + offset, sizeof(row) - offset, "    ch%u    %u B    %s", e.channel,
                                          e.bytes, e.reliable ? "reliable" : "unreliable");
                        ImGui::PushID(i);
                        if (ImGui::Selectable(row, session->Player().Tick() == e.tick) && !session->SeekEvent(i))
                            error = "Event tick unavailable.";
                        ImGui::PopID();
                    }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("Actors"))
        {
            const auto actors = session->Actors();
            ImGui::TextDisabled("%zu visible    /    ID.version    Owner    X   Y   Z", actors.size());
            if (ImGui::BeginChild("ActorRows"))
            {
                ImGuiListClipper clip;
                clip.Begin(static_cast<int>(actors.size()));
                while (clip.Step())
                    for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i)
                    {
                        const auto& a = actors[i];
                        const auto key = session->Selection();
                        char row[180];
                        std::snprintf(row, sizeof(row), "#%u.%u    P%u    %.2f    %.2f    %.2f", a.key.id,
                                      unsigned(a.key.version), a.owner, a.position.x, a.position.y, a.position.z);
                        if (ImGui::Selectable(row, key.id == a.key.id && key.version == a.key.version)) Follow(a.key);
                    }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        if (const auto* frame = session->Frame(); frame && ImGui::BeginTabItem("State"))
        {
            ImGui::Text("Local P%u    /    %zu owners    /    %zu values", frame->localPlayer,
                        frame->owners.size(), frame->state.size());
            if (ImGui::BeginChild("StateRows", {}, 0, ImGuiWindowFlags_HorizontalScrollbar))
            {
                ImGui::TextUnformatted("Players");
                for (auto id : frame->players) { ImGui::SameLine(); ImGui::Text("P%u", id); }
                for (const auto& owner : frame->owners)
                    ImGui::Text("#%llu    Actor %u.%u    P%u", static_cast<unsigned long long>(owner.entity),
                                owner.key.id, unsigned(owner.key.version), owner.player);
                ImGui::Separator();
                for (const auto& item : frame->state)
                {
                    ImGui::Text("#%llu    %s.%s", static_cast<unsigned long long>(item.entity),
                                item.behavior.c_str(), item.key.c_str());
                    ImGui::SameLine();
                    std::visit([](const auto& v)
                    {
                        using T = std::decay_t<decltype(v)>;
                        if constexpr (std::is_same_v<T, std::string>) ImGui::TextUnformatted(v.c_str());
                        else if constexpr (std::is_same_v<T, bool>) ImGui::TextUnformatted(v ? "true" : "false");
                        else if constexpr (std::is_same_v<T, double>) ImGui::Text("%.9g", v);
                        else ImGui::Text("%d", v);
                    }, item.value);
                }
            }
            ImGui::EndChild();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
};
} // namespace

SAGA_SANDBOX_REGISTER_SCENARIO(ReplayLabScenario);
} // namespace SagaSandbox
