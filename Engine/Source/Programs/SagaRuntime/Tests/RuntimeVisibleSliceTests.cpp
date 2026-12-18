// SPDX-License-Identifier: MPL-2.0

#include "RuntimeStateStore.h"
#include "RuntimeUiPromptController.h"
#include "RuntimeUiSession.h"
#include "RuntimeScriptSession.h"

#include <gtest/gtest.h>
#include <chrono>

namespace
{
namespace Play = SagaRuntime::Play;
namespace Scripting = SagaEngine::Scripting;
using SagaRuntimeApp::RuntimeStateStore;
using SagaRuntimeApp::RuntimeUiPromptController;

Scripting::ScriptStateContext Context(std::uint64_t token = 9)
{
    return {{4}, {7}, "StarterArena.DoorController",
            "StarterArena.DoorController", token};
}

Play::RuntimeUiPromptBinding Prompt()
{
    return {"Interact", "StarterArena.DoorController", "interaction-prompt",
            "door-root", "Open Door", "door.target-open", "Close Door", "Always"};
}

Play::RuntimeInputMapArtifact Input(std::string label = "E")
{
    Play::RuntimeInputMapArtifact input;
    input.actions.push_back({"Interact", "Interact", "Gameplay",
        {{"Keyboard", label, label, "Keyboard " + label}}});
    return input;
}

RuntimeStateStore Store(std::string key = "door.target-open")
{
    return RuntimeStateStore({{"StarterArena.DoorController", {std::move(key)}}});
}

TEST(RuntimeStateStoreTests, PublishesMonotonicContextualSnapshots)
{
    auto store = Store();
    auto context = Context();
    store.OnInstanceActivated(context);
    EXPECT_EQ(store.KeyCount(), 0U);
    ASSERT_TRUE(store.SetBool(context, "door.target-open", false).Succeeded());
    EXPECT_EQ(store.KeyCount(), 1U);
    const auto closed = store.Snapshot(context.entity, context.behaviorId, "door.target-open");
    ASSERT_TRUE(closed.has_value());
    EXPECT_FALSE(closed->value);
    ASSERT_TRUE(store.SetBool(context, "door.target-open", true).Succeeded());
    EXPECT_EQ(store.KeyCount(), 1U);
    const auto opened = store.Snapshot(context.entity, context.behaviorId, "door.target-open");
    ASSERT_TRUE(opened.has_value());
    EXPECT_TRUE(opened->value);
    EXPECT_GT(opened->revision, closed->revision);
    EXPECT_EQ(opened->activeInstanceToken, context.activeInstanceToken);
}

TEST(RuntimeStateStoreTests, RejectsStaleAndDestroyedInstances)
{
    auto store = Store("light.enabled");
    auto current = Context();
    store.OnInstanceActivated(current);
    auto stale = Context(8);
    EXPECT_FALSE(store.SetBool(stale, "light.enabled", true).Succeeded());
    EXPECT_FALSE(store.SetBool(current, "untrusted.key", true).Succeeded());
    ASSERT_TRUE(store.SetBool(current, "light.enabled", true).Succeeded());
    store.OnInstanceDeactivated(stale);
    EXPECT_TRUE(store.Snapshot(current.entity, current.behaviorId,
                              "light.enabled").has_value());
    store.OnInstanceDeactivated(current);
    EXPECT_EQ(store.KeyCount(), 0U);
    EXPECT_FALSE(store.Snapshot(current.entity, current.behaviorId,
                               "light.enabled").has_value());
}

TEST(RuntimeUiPromptControllerTests, JoinsVerifiedDisplayLabelAndState)
{
    auto store = Store();
    auto context = Context();
    store.OnInstanceActivated(context);
    ASSERT_TRUE(store.SetBool(context, "door.target-open", false).Succeeded());
    EXPECT_EQ(RuntimeUiPromptController::Compose(
        Prompt(), Input("E"), store, context.entity), "[E] Open Door");
    ASSERT_TRUE(store.SetBool(context, "door.target-open", true).Succeeded());
    EXPECT_EQ(RuntimeUiPromptController::Compose(
        Prompt(), Input("F"), store, context.entity), "[F] Close Door");
}

TEST(RuntimeUiPromptControllerTests, SelectsDeviceAndFallsBackToKeyboard)
{
    auto store = Store();
    auto context = Context();
    store.OnInstanceActivated(context);
    ASSERT_TRUE(store.SetBool(context, "door.target-open", false).Succeeded());
    auto input = Input();
    auto& bindings = input.actions.front().bindings;
    bindings.insert(bindings.begin(), {"Gamepad", "South", "South", "Gamepad South"});
    EXPECT_EQ(RuntimeUiPromptController::Compose(
        Prompt(), input, store, context.entity, "Gamepad"), "[South] Open Door");
    EXPECT_EQ(RuntimeUiPromptController::Compose(
        Prompt(), input, store, context.entity, "Mouse"), "[E] Open Door");
}

TEST(RuntimeUiPromptControllerTests, FailsClosedForMissingActionOrState)
{
    auto store = Store();
    auto context = Context();
    store.OnInstanceActivated(context);
    auto input = Input();
    input.actions.front().actionId = "Jump";
    EXPECT_FALSE(RuntimeUiPromptController::Compose(
        Prompt(), input, store, context.entity).has_value());
    EXPECT_FALSE(RuntimeUiPromptController::Compose(
        Prompt(), Input(), store, context.entity).has_value());
}

namespace Render = SagaEngine::Render::Backend;

class UiSubmission final : public SagaEngine::Render::Backend::IRenderOverlaySubmission
{
public:
    Render::RenderOverlaySubmissionResult InitializeOverlay() override
    { return {Render::RenderOverlaySubmissionStatus::Success, {}}; }
    Render::RenderOverlayTextureHandle CreateOverlayTextureResource(
        const Render::RenderOverlayTextureDesc& desc, const std::uint8_t*) override
    {
        if (desc.width == 2 && desc.height == 1) ++iconUploads;
        return {nextTexture_++, 1};
    }
    std::size_t iconUploads = 0;
    void DestroyOverlayTextureResource(Render::RenderOverlayTextureHandle) override {}
    Render::RenderOverlaySubmissionResult SubmitOverlayFrame(
        const Render::RenderOverlayFrame&) override
    { return {Render::RenderOverlaySubmissionStatus::Success, {}}; }
    void ShutdownOverlay() override { ++shutdowns; }
    std::size_t shutdowns = 0;
private:
    std::uint32_t nextTexture_ = 1;
};

TEST(RuntimeUiSessionTests, StarterArenaBindsPromptAndCleansUpOnFailedRestart)
{
    const auto root = std::filesystem::path(SAGA_SOURCE_ROOT) / "Samples/StarterArena/Content/UI";
    Play::RuntimeUiSetArtifact ui;
    ui.screenId = "starter-arena.hud";
    ui.documents.push_back({{}, root / "HUD/interaction-prompt.rml", {}, "starter-arena.hud.document"});
    ui.stylesheets.push_back({{}, root / "HUD/interaction-prompt.rcss"});
    ui.fonts.push_back({{}, root / "ThirdParty/DejaVu/DejaVuSans.ttf"});
    ui.prompts.push_back(Prompt());
    auto input = Input("F");
    input.actions.front().bindings.push_back({"Gamepad", "South", "South", "Gamepad South"});
    const auto actor = Context();
    auto store = Store();
    store.OnInstanceActivated(actor);
    ASSERT_TRUE(store.SetBool(actor, "door.target-open", false).Succeeded());
    UiSubmission overlay;
    SagaRuntimeApp::RuntimeUiSession session;
    ASSERT_TRUE(session.Initialize(ui, input, store, actor.entity, overlay, 640, 360));
    EXPECT_EQ(session.PromptText(), "[F] Open Door");
    ASSERT_TRUE(session.SetInputDevice("Gamepad"));
    ASSERT_TRUE(session.PrepareLayout(640, 360, 1.0F, 1.0 / 60));
    EXPECT_EQ(session.PromptText(), "[South] Open Door");
    const auto base = session.PromptBounds();
    ASSERT_TRUE(base);
    ASSERT_TRUE(session.Render(0, 0, 0.016));
    EXPECT_FALSE(session.SubmitOverlay());
    ASSERT_TRUE(session.PrepareLayout(960, 540, 1.5F, 0.016));
    EXPECT_FLOAT_EQ(session.PixelRatio(), 1.5F);
    const auto larger = session.PromptBounds();
    ASSERT_TRUE(larger);
    EXPECT_GT(larger->height, base->height);
    ASSERT_TRUE(session.SubmitOverlay());
    ASSERT_TRUE(session.Render(960, 540, 0.016));
    EXPECT_FLOAT_EQ(session.PixelRatio(), 1.5F);
    auto missing = ui;
    missing.prompts.front().actionId = "missing";
    EXPECT_FALSE(session.Initialize(missing, input, store, actor.entity, overlay, 640, 360));
    EXPECT_TRUE(session.PromptText().empty());
    EXPECT_FALSE(session.SubmitOverlay());
    ASSERT_TRUE(store.SetBool(actor, "door.target-open", true).Succeeded());
    ASSERT_TRUE(session.Initialize(ui, input, store, actor.entity, overlay, 640, 360));
    EXPECT_EQ(session.PromptText(), "[F] Close Door");
    session.Shutdown();
    const auto afterShutdown = overlay.shutdowns;
    session.Shutdown();
    EXPECT_EQ(overlay.shutdowns, afterShutdown);
    {
        // Match the graphical adapter's early-return path with a borrowed overlay.
        SagaRuntimeApp::RuntimeUiSession scoped;
        ASSERT_TRUE(scoped.Initialize(ui, input, store, actor.entity, overlay, 640, 360));
    }
    EXPECT_EQ(overlay.shutdowns, afterShutdown + 1U);
}

TEST(RuntimeUiSessionTests, ButtonPulsesRespectContextsAndNeverReplaySharedKeys)
{
    using Port = SagaRuntimeApp::RuntimeScriptInputPort;
    using Op = Port::Operation;
    const auto actor = Context();
    Port port({}, {{actor.behaviorId, {{"Pause", {Op::Push, Op::Pop}}}}});
    auto input = Input();
    input.contexts.push_back({"Pause", 100, false, true});
    input.actions.push_back({"Resume", "Resume", "Gameplay", input.actions.front().bindings, "Pause"});
    ASSERT_TRUE(port.Configure(input));
    const std::vector<std::string> buttons{"Resume", "Resume", "Unknown"};
    EXPECT_TRUE(port.Poll({}, false, {}, nullptr, buttons).Presses().empty());
    ASSERT_TRUE(port.Context(actor, "Pause", Op::Push).value);
    const std::vector<std::string> hidden{"Interact"};
    EXPECT_TRUE(port.Poll({}, false, {}, nullptr, hidden).Presses().empty());
    const auto& pulse = port.Poll({}, false, {}, nullptr, buttons);
    EXPECT_EQ(pulse.Presses(), std::vector<std::string>{"Resume"});
    EXPECT_EQ(pulse.ReleaseEdges(), std::vector<std::string>{"Resume"});
    EXPECT_TRUE(port.Poll({}, true, {}, nullptr, buttons).Presses().empty());
    ASSERT_TRUE(port.Context(actor, "Pause", Op::Pop).value);
    EXPECT_TRUE(port.Poll({}, false, {}, nullptr, buttons).Presses().empty());
}

TEST(RuntimeUiSessionTests, ArenaRushSwitchesOnlyTheStateSelectedScreen)
{
    const auto source = std::filesystem::path(SAGA_SOURCE_ROOT) / "Samples/ArenaRush/Content/UI";
    // This test builds an artifact directly. Stage a cooked texture beside the HUD
    // without invoking the packager or writing generated files to the sample.
    const auto root = std::filesystem::temp_directory_path() /
        ("SagaHud-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const auto hud = root / "HUD";
    ASSERT_TRUE(std::filesystem::create_directories(hud));
    struct Cleanup
    {
        std::filesystem::path path;
        ~Cleanup() { std::error_code error; std::filesystem::remove_all(path, error); }
    } cleanup{root};
    for (const auto* folder : {"HUD", "MainMenu", "Results"})
        std::filesystem::copy(source / folder, root / folder, std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(source / "theme.rcss", root / "theme.rcss");
    const auto components = std::filesystem::path(SAGA_SOURCE_ROOT) / "Engine/Content/Runtime/UI/Components";
    std::filesystem::copy(components, root / "@saga", std::filesystem::copy_options::recursive);
    std::filesystem::copy_file(std::filesystem::path(SAGA_SOURCE_ROOT) /
        "Tests/Fixtures/RuntimeUi/two-pixels.dds", hud / "energy.dds");
    const auto actor = Context();
    RuntimeStateStore store(RuntimeStateStore::TypedWritePolicy{
        {actor.behaviorId, {{"phase", "String"}, {"energy", "Double"}}}});
    store.OnInstanceActivated(actor);
    Play::RuntimeUiSetArtifact ui;
    ui.schemaVersion = 2;
    ui.screenId = "arena-rush.ui";
    const auto add = [&](const char* id, const char* file, const char* phase)
    {
        Play::RuntimeUiResource doc;
        doc.documentId = id;
        doc.path = root / (std::string(file) + ".rml");
        doc.visibilityBehaviorId = actor.behaviorId;
        doc.visibilityStateKey = "phase";
        doc.visibilityEqualsAny = {phase};
        ui.documents.push_back(doc);
        ui.stylesheets.push_back({{}, root / (std::string(file) + ".rcss")});
    };
    add("menu", "MainMenu/main-menu", "PreStart");
    add("hud", "HUD/hud", "Running");
    ui.templates.push_back({{}, root / "@saga/mark.rml"});
    ui.stylesheets.push_back({{}, root / "@saga/rows.rcss"});
    ui.stylesheets.push_back({{}, root / "theme.rcss"});
    ui.images.push_back({{}, hud / "energy.dds"});
    add("results", "Results/results", "Won");
    ui.fonts.push_back({{}, source / "ThirdParty/DejaVu/DejaVuSans.ttf"});
    ui.textBindings.push_back({actor.behaviorId, "hud", "hud-phase", {}, "{value}", "phase", "String"});
    ui.progressBindings.push_back({actor.behaviorId, "hud", "hud-energy", {}, "energy"});
    ASSERT_TRUE(store.SetDouble(actor, "energy", 0.75).Succeeded());
    ui.inputLabelBindings.push_back({"Interact", "menu", "start-key", "{label}: Start", true});
    ui.defaultLanguage = "en";
    ui.localizedText["menu/start-key"] = {{"en", "{label}: Start"}, {"tr", "{label}: Ba\xc5\x9flat"}};
    ui.localizedText["menu/challenge-title"] = {{"en", "Challenge"}};
    ui.localizedText["hud/hud-phase"] = {{"en", "{value}"}, {"tr", "Durum: {value}"}};
    auto input = Input();
    input.actions.front().bindings.push_back({"Gamepad", "South", "South", "Gamepad South"});
    UiSubmission overlay;
    SagaRuntimeApp::RuntimeUiSession session;
    SagaRuntimeApp::RuntimeScriptInputPort port({});
    ASSERT_TRUE(port.Configure(input));
    ASSERT_TRUE(session.Initialize(ui, port.EffectiveMap(), store, actor.entity, overlay, 640, 360));
    for (const auto& doc : ui.documents)
    {
        ASSERT_TRUE(store.SetString(actor, "phase", doc.visibilityEqualsAny.front()).Succeeded());
        ASSERT_TRUE(session.PrepareLayout(800, 500, 1.5F, 0.016));
        EXPECT_EQ(session.VisibleDocuments(), std::vector<std::string>{doc.documentId});
        // State-driven documents, including the start prompt, keep gameplay bindings live.
        SagaEngine::Input::RawInputFrame raw;
        raw.keys.push_back({SagaEngine::Input::KeyCode::E, true, false, {}, 1});
        raw.keys.push_back({SagaEngine::Input::KeyCode::E, false, false, {}, 2});
        const auto& routed = session.RouteInput(raw, {});
        ASSERT_EQ(routed.gameplay.keys.size(), 2u);
        EXPECT_FALSE(routed.wantsTextInput);
        const auto& actions = port.Poll(routed.gameplay, false, {});
        EXPECT_EQ(actions.Presses(), (std::vector<std::string>{"Interact"}));
        EXPECT_TRUE(actions.Released().contains("Interact"));
        EXPECT_TRUE(actions.Held().empty());
        ASSERT_TRUE(session.SubmitOverlay());
        EXPECT_FALSE(session.SubmitOverlay());
        // The phase is shared across screens. Energy adds one independent source.
        EXPECT_EQ(session.LastBindingReport().sourceReads, 2u);
        EXPECT_EQ(session.LastBindingReport().progressWrites, doc.documentId == "menu" ? 1u : 0u);
        EXPECT_EQ(session.LastBindingReport().textWrites, 1u);
        ASSERT_TRUE(session.PrepareLayout(800, 500, 1.5F, 0.016));
        EXPECT_EQ(session.LastBindingReport().textWrites, 0u);
        EXPECT_EQ(session.LastBindingReport().progressWrites, 0u);
        EXPECT_EQ(session.LastBindingReport().visibilityChanges, 0u);
        ASSERT_TRUE(session.SubmitOverlay());
    }
    using namespace SagaEngine::Input;
    ASSERT_TRUE(store.SetString(actor, "phase", "PreStart").Succeeded());
    ASSERT_TRUE(session.Render(800, 500, 0.016));
    const auto button = session.ElementBounds("menu", "start-key");
    ASSERT_TRUE(button);
    ASSERT_TRUE(button->FitsViewport(800, 500));
    const auto x = static_cast<int>(button->x + button->width / 2);
    const auto y = static_cast<int>(button->y + button->height / 2);
    RawInputFrame click;
    click.mouseButtons = {{MouseButton::Left, true, x, y, 1, 3},
                          {MouseButton::Left, false, x, y, 1, 4}};
    const auto& pointer = session.RouteInput(click, {});
    EXPECT_TRUE(pointer.gameplay.mouseButtons.empty());
    EXPECT_EQ(session.ButtonActions(), std::vector<std::string>{"Interact"});
    const auto& clicked = port.Poll(pointer.gameplay, false, {}, &click, session.ButtonActions());
    EXPECT_EQ(clicked.Presses(), std::vector<std::string>{"Interact"});
    EXPECT_EQ(clicked.ReleaseEdges(), std::vector<std::string>{"Interact"});
    EXPECT_TRUE(clicked.Held().empty());
    (void)session.RouteInput({}, {});
    EXPECT_TRUE(session.ButtonActions().empty());

    auto both = click;
    both.keys = {{KeyCode::E, true, false, {}, 1}, {KeyCode::E, false, false, {}, 2}};
    const auto& routed = session.RouteInput(both, {});
    ASSERT_EQ(session.ButtonActions().size(), 1u);
    const auto& merged = port.Poll(routed.gameplay, false, {}, &both, session.ButtonActions());
    EXPECT_EQ(merged.Presses(), std::vector<std::string>{"Interact"});
    EXPECT_EQ(merged.ReleaseEdges(), std::vector<std::string>{"Interact"});

    RawInputFrame pad;
    pad.gamepadButtons = {{1, GamepadButton::South, true, 5}, {1, GamepadButton::South, false, 6}};
    SagaEngine::UI::UiInputFrameOptions controls;
    controls.gamepadNavigation = true;
    const auto& controller = session.RouteInput(pad, controls);
    const auto& pressed = port.Poll(controller.gameplay, false, {}, &pad, session.ButtonActions());
    EXPECT_EQ(pressed.Presses(), std::vector<std::string>{"Interact"});
    EXPECT_EQ(pressed.ReleaseEdges(), std::vector<std::string>{"Interact"});

    RawInputFrame down, up;
    down.mouseButtons.push_back(click.mouseButtons.front());
    up.mouseButtons.push_back(click.mouseButtons.back());
    (void)session.RouteInput(down, {});
    SagaEngine::UI::UiInputFrameOptions lost;
    lost.focused = false;
    (void)session.RouteInput({}, lost);
    ASSERT_TRUE(session.Render(800, 500, 0.016));
    (void)session.RouteInput(up, {});
    EXPECT_TRUE(session.ButtonActions().empty());
    (void)session.RouteInput(down, {});
    ASSERT_TRUE(store.SetString(actor, "phase", "Running").Succeeded());
    ASSERT_TRUE(session.Render(800, 500, 0.016));
    (void)session.RouteInput(up, {});
    EXPECT_TRUE(session.ButtonActions().empty());
    EXPECT_EQ(session.RouteInput(click, {}).gameplay.mouseButtons.size(), 2u);

    const auto visible = session.VisibleDocuments();
    ASSERT_TRUE(session.SetLanguage("tr"));
    ASSERT_TRUE(session.PrepareLayout(800, 500, 1.5F, 0.016));
    EXPECT_EQ(session.VisibleDocuments(), visible);
    EXPECT_EQ(session.LastBindingReport().visibilityChanges, 0u);
    ASSERT_TRUE(session.SubmitOverlay());
    ASSERT_TRUE(session.SetLanguage("tr"));
    ASSERT_TRUE(session.PrepareLayout(800, 500, 1.5F, 0.016));
    EXPECT_EQ(session.LastBindingReport().textWrites, 0u);
    ASSERT_TRUE(session.SubmitOverlay());
    EXPECT_EQ(overlay.iconUploads, 1u);
    store.OnInstanceDeactivated(actor);
    EXPECT_FALSE(session.PrepareLayout(800, 500, 1.5F, 0.016));
    EXPECT_EQ(session.LastBindingReport().error, SagaEngine::UI::UiBindingError::MissingValue);
    EXPECT_TRUE(session.VisibleDocuments().empty());
    EXPECT_FALSE(session.SubmitOverlay());
    session.Shutdown();
    EXPECT_TRUE(session.VisibleDocuments().empty());
}

} // namespace
