// SPDX-License-Identifier: MPL-2.0
#include <gtest/gtest.h>

#include "SagaEngine/UI/RuntimeUiBootstrapper.h"
#include "SagaEngine/UI/UiBackendFactory.h"
#include "SagaEngine/UI/UiTextCatalog.h"
#include <RmlUi/Core/Elements/ElementFormControl.h>

#include <RmlUi/Core.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementProgress.h>

#include <filesystem>
#include <fstream>
#include <limits>

namespace
{
using namespace SagaEngine::UI;

class UiDataBindingTests : public ::testing::Test
{
protected:
    const UiScreenId hud = UiScreenId::FromString("hud");
    const UiScreenId menu = UiScreenId::FromString("menu");
    std::filesystem::path root;
    std::unique_ptr<UiRuntimeContext> ui;

    void SetUp() override
    {
        root = std::filesystem::temp_directory_path() / "SagaUiBindings" /
            ::testing::UnitTest::GetInstance()->current_test_info()->name();
        std::filesystem::create_directories(root / "UI");
        for (const auto& screen : {hud, menu})
        {
            std::ofstream file(root / "UI" / (screen.value + ".rml"));
            file << "<rml><head/><body><div id='a'></div><div id='b'>initial</div>"
                    "<progress id='bar' max='100' value='0'></progress></body></rml>";
        }
        UiRuntimeBootstrapRequest request;
        request.backend = Backends::CreateRmlUiUiBackend();
        request.viewport = {640, 360, 1.0f};
        request.contentRoot = root;
        request.contextName = "BindingTest";
        request.fontPaths = {std::filesystem::path(SAGA_SOURCE_ROOT) /
            "Samples/StarterArena/Content/UI/ThirdParty/DejaVu/DejaVuSans.ttf"};
        request.screens = {
            {hud, UiDocumentId::FromContent("hud"), UiScreenLoadPolicy::Preload, true,
                false, UiOverlayPolicy::GameplayOnly},
            {menu, UiDocumentId::FromContent("menu"), UiScreenLoadPolicy::Manual, false, true}
        };
        ui = BootstrapRuntimeUi(std::move(request)).context;
        ASSERT_TRUE(ui);
    }

    void TearDown() override
    {
        ui.reset();
        std::filesystem::remove_all(root);
    }

    // Inspect the actual text node, including literal markup and repeated tokens.
    static void ExpectText(const char* id, const std::string& expected)
    {
        auto* context = Rml::GetContext("BindingTest");
        ASSERT_NE(context, nullptr);
        auto* doc = context->GetDocument(0);
        ASSERT_NE(doc, nullptr);
        auto* element = doc->GetElementById(id);
        ASSERT_NE(element, nullptr);
        ASSERT_EQ(element->GetNumChildren(), 1);
        auto* node = dynamic_cast<Rml::ElementText*>(element->GetFirstChild());
        ASSERT_NE(node, nullptr);
        EXPECT_EQ(node->GetText(), expected);
    }
};

TEST_F(UiDataBindingTests, RepeatedRowsKeepDistinctSourcesWithTheSameFieldName)
{
    int right = 14;
    UiBindingSet set;
    set.read = [&](const UiDataKey& key) { return key.instance == "left" ? 7 : right; };
    set.text = {{hud, "a", {"actor", "score", "left"}},
                {hud, "b", {"actor", "score", "right"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().sourceReads, 2u);
    ExpectText("a", "7");
    ExpectText("b", "14");
    right = 15;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().textWrites, 1u);
    ExpectText("a", "7");
    ExpectText("b", "15");
}

TEST_F(UiDataBindingTests, ReadingPreferencesApplyToNewAndLoadedScreensAndResetIndependently)
{
    std::ofstream(root / "UI/menu.rml") <<
        "<rml><head/><body><button id='play' autofocus='autofocus' style='tab-index:auto;display:block;width:80px;height:30px'>Play</button></body></rml>";
    ASSERT_TRUE(ui->SetColorScheme(UiColorScheme::Dark));
    ASSERT_TRUE(ui->SetAccessibility({UiTextScale::Large, true, true}));
    ASSERT_TRUE(ui->Screens().ShowScreen(menu).Succeeded());
    ASSERT_TRUE(ui->Update(0));
    const auto handle = ui->Screens().LoadedDocument(menu);
    auto* context = Rml::GetContext("BindingTest");
    ASSERT_NE(context, nullptr);
    auto* document = context->GetDocument(1);
    ASSERT_NE(document, nullptr);
    ASSERT_EQ(ui->Interaction().focusedId, "play");
    ASSERT_TRUE(document->IsClassSet("saga-text-125"));
    EXPECT_TRUE(document->IsClassSet("saga-high-contrast"));
    EXPECT_TRUE(document->IsClassSet("saga-reduced-motion"));
    ASSERT_TRUE(ui->SetAccessibility({UiTextScale::ExtraLarge, false, true}));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_FALSE(document->IsClassSet("saga-text-125"));
    EXPECT_TRUE(document->IsClassSet("saga-text-150"));
    EXPECT_FALSE(document->IsClassSet("saga-high-contrast"));
    EXPECT_TRUE(document->IsClassSet("saga-reduced-motion"));
    EXPECT_FALSE(ui->SetAccessibility({static_cast<UiTextScale>(255)}));
    EXPECT_TRUE(document->IsClassSet("saga-text-150"));
    ASSERT_TRUE(ui->SetAccessibility({}));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_FALSE(document->IsClassSet("saga-text-150"));
    EXPECT_FALSE(document->IsClassSet("saga-reduced-motion"));
    EXPECT_TRUE(document->IsClassSet("saga-dark"));
    EXPECT_EQ(ui->Screens().LoadedDocument(menu), handle);
    EXPECT_EQ(ui->Interaction().focusedId, "play");
    EXPECT_EQ(context->GetDimensions(), Rml::Vector2i(640, 360));
}

TEST_F(UiDataBindingTests, SwitchingLanguagePreservesTheActiveTextFieldAndUtf8Input)
{
    std::ofstream(root / "UI/menu.rml") <<
        "<rml><head/><body><div id='title'>Settings</div>"
        "<input id='note' type='text' style='font-family:DejaVu Sans; width:300px' autofocus='autofocus'/></body></rml>";
    const UiMessages messages{{"menu/title", {{"en", "Settings"}, {"tr", "Ayarlar"}}}};
    const UiTextCatalogView catalog{messages, "en"};
    bool turkish = false;
    UiBindingSet set;
    set.text = {{menu, "title", {"text", "menu/title"}}};
    set.read = [&](const UiDataKey& key) -> std::optional<UiDataValue> {
        return std::string(catalog.Resolve(key.name, turkish ? "tr" : "en").text);
    };
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Screens().ShowScreen(menu).Succeeded());
    ASSERT_TRUE(ui->Update(0));
    const auto handle = ui->Screens().LoadedDocument(menu);
    auto* context = Rml::GetContext("BindingTest");
    ASSERT_NE(context, nullptr);
    auto* field = dynamic_cast<Rml::ElementFormControl*>(context->GetFocusElement());
    ASSERT_NE(field, nullptr);
    const std::string note = "\xc4\xb0\xc4\xb1\xc4\x9e\xc4\x9f\xc5\x9e\xc5\x9f"
                             "\xc3\x96\xc3\xb6\xc3\x9c\xc3\xbc\xc3\x87\xc3\xa7";
    SagaEngine::Input::RawInputFrame raw;
    // The input backend emits one Unicode scalar per event. Each test letter is two bytes.
    for (std::size_t i = 0; i < note.size(); i += 2)
        raw.text.push_back({{note[i], note[i + 1], 0}, i + 1});
    EXPECT_TRUE(ui->RouteInputFrame(raw).gameplay.text.empty());
    ASSERT_TRUE(ui->Update(0));
    ASSERT_EQ(field->GetValue(), note);
    for (const auto next : {true, false})
    {
        turkish = next;
        ASSERT_TRUE(ui->Update(0));
        EXPECT_EQ(ui->LastBindingReport().textWrites, 1u);
        ASSERT_EQ(ui->Screens().LoadedDocument(menu), handle);
        ASSERT_EQ(context->GetFocusElement(), field);
        EXPECT_EQ(field->GetValue(), note);
        auto* title = field->GetOwnerDocument()->GetElementById("title");
        ASSERT_NE(title, nullptr);
        auto* caption = dynamic_cast<Rml::ElementText*>(title->GetFirstChild());
        ASSERT_NE(caption, nullptr);
        EXPECT_EQ(caption->GetText(), turkish ? "Ayarlar" : "Settings");
        ASSERT_TRUE(ui->Update(0));
        EXPECT_EQ(ui->LastBindingReport().textWrites, 0u);
    }
}

TEST_F(UiDataBindingTests, SharesOneSampleAndOnlyWritesChangedFields)
{
    int reads = 0;
    std::int32_t score = 8;
    UiBindingSet set;
    set.read = [&](const UiDataKey&) { ++reads; return score; };
    set.text = {{hud, "a", {"actor", "score"}, "{value}/{value}", UiDataType::Int32},
                {hud, "b", {"actor", "score"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    EXPECT_FALSE(ui->Render());
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(reads, 1);
    EXPECT_EQ(ui->LastBindingReport().textWrites, 2u);
    ExpectText("a", "8/8");
    EXPECT_FALSE(ui->SetElementText(hud, "a", "override"));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(reads, 2);
    EXPECT_EQ(ui->LastBindingReport().textWrites, 0u);
    score = -9;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(reads, 3);
    ExpectText("b", "-9");
    ASSERT_TRUE(ui->SetBindings({}));
    EXPECT_TRUE(ui->SetElementText(hud, "a", "free"));
}

TEST_F(UiDataBindingTests, TreatsBothInitialAndChangedTextAsLiteral)
{
    std::string value = "<div id='injected'>Hello & {value}</div>";
    UiBindingSet set;
    set.read = [&](const UiDataKey&) { return value; };
    set.text = {{hud, "a", {"actor", "name"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Update(0));
    ExpectText("a", value);
    value = "<b>A</b> &amp; B";
    ASSERT_TRUE(ui->Update(0));
    ExpectText("a", value);
}

TEST_F(UiDataBindingTests, DefersUnloadedMenuAndReplaysSameValueOnReopen)
{
    UiBindingSet set;
    set.read = [](const UiDataKey&) { return true; };
    set.text = {{menu, "a", {"preview", "enabled"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    for (int i = 0; i < 2; ++i)
    {
        ASSERT_TRUE(ui->Update(0));
        EXPECT_EQ(ui->LastBindingReport().sourceReads, 0u);
        EXPECT_EQ(ui->LastBindingReport().deferred, 1u);
        ASSERT_TRUE(ui->Screens().ShowScreen(menu).Succeeded());
        ASSERT_TRUE(ui->Update(0));
        EXPECT_EQ(ui->LastBindingReport().textWrites, 1u);
        ASSERT_TRUE(ui->Screens().UnloadScreen(menu).Succeeded());
    }
}

TEST_F(UiDataBindingTests, VisibilityRespectsModalSuspensionAndAnExplicitHide)
{
    bool show = true;
    UiBindingSet set;
    set.read = [&](const UiDataKey&) { return show; };
    set.visibility = {{hud, {"actor", "show"}, {}}};
    set.text = {{hud, "b", {"actor", "show"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Update(0));
    ExpectText("b", "true");
    auto& screens = ui->Screens();
    ASSERT_TRUE(screens.ShowScreen(menu).Succeeded());
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().visibilityChanges, 0u);
    EXPECT_TRUE(screens.WantsVisible(hud));
    EXPECT_FALSE(screens.IsVisible(hud, screens.LoadedDocument(hud)));
    show = false;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().visibilityChanges, 1u);
    ASSERT_TRUE(screens.NavigateBack().Succeeded());
    EXPECT_FALSE(screens.WantsVisible(hud));
    show = true;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_TRUE(screens.IsVisible(hud, screens.LoadedDocument(hud)));
}

TEST_F(UiDataBindingTests, ValidatesAllSourcesBeforeChangingTheHudAndRetries)
{
    std::string phase = "play";
    std::optional<UiDataValue> score = 2.5;
    UiBindingSet set;
    set.read = [&](const UiDataKey& key) -> std::optional<UiDataValue>
    {
        if (key.scope == "game") return phase;
        return score;
    };
    set.visibility = {{hud, {"game", "value"}, {"play", "ready"}}};
    set.text = {{hud, "a", {"game", "value"}},
                {hud, "b", {"player", "value"}, "{value}", UiDataType::Double}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().sourceReads, 2u);
    ExpectText("b", "2.5");
    phase = "end";
    score.reset();
    EXPECT_FALSE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::MissingValue);
    EXPECT_EQ(ui->LastBindingReport().source.scope, "player");
    EXPECT_TRUE(ui->Screens().WantsVisible(hud));
    ExpectText("a", "play");
    EXPECT_FALSE(ui->Render());
    score = false;
    EXPECT_FALSE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::TypeMismatch);
    score = std::numeric_limits<double>::quiet_NaN();
    EXPECT_FALSE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::NonFiniteValue);
    score = 7.0;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_FALSE(ui->Screens().WantsVisible(hud));
    ExpectText("a", "end");
    ExpectText("b", "7");
}

TEST_F(UiDataBindingTests, InvalidReplacementPreservesReaderUntilShutdown)
{
    auto owner = std::make_shared<int>(5);
    std::weak_ptr<int> weak = owner;
    UiBindingSet set;
    set.read = [owner](const UiDataKey&) { return *owner; };
    set.text = {{hud, "a", {"actor", "level"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    owner.reset();
    UiBindingSet bad;
    bad.text = {{hud, "a", {"actor", "a"}}, {hud, "a", {"actor", "b"}}};
    EXPECT_FALSE(ui->SetBindings(bad));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::MissingReader);
    bad.read = [](const UiDataKey&) { return false; };
    EXPECT_FALSE(ui->SetBindings(bad));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::DuplicateTarget);
    bad.text.clear();
    bad.visibility = {{menu, {"actor", "menu"}, {}}};
    EXPECT_FALSE(ui->SetBindings(bad));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::InvalidTarget);
    ASSERT_TRUE(ui->Update(0));
    ExpectText("a", "5");
    ui->Shutdown();
    EXPECT_TRUE(weak.expired());
}

TEST_F(UiDataBindingTests, SamplesLazyFieldsBeforeShowingTheDocument)
{
    ASSERT_TRUE(ui->Screens().UnloadScreen(hud).Succeeded());
    bool show = false;
    std::optional<UiDataValue> title;
    UiBindingSet set;
    set.read = [&](const UiDataKey& key) -> std::optional<UiDataValue>
    {
        if (key.name == "show") return show;
        return title;
    };
    set.visibility = {{hud, {"game", "show"}, {}}};
    set.text = {{hud, "a", {"game", "title"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().deferred, 1u);
    show = true;
    EXPECT_FALSE(ui->Update(0));
    EXPECT_FALSE(IsValid(ui->Screens().LoadedDocument(hud)));
    title = std::string("Ready");
    ASSERT_TRUE(ui->Update(0));
    EXPECT_TRUE(ui->Screens().WantsVisible(hud));
    EXPECT_EQ(ui->LastBindingReport().visibilityChanges, 1u);
    EXPECT_EQ(ui->LastBindingReport().textWrites, 1u);
    ExpectText("a", "Ready");
}

TEST_F(UiDataBindingTests, ProgressSharesASampleAndPreservesLastValidValue)
{
    double ratio = 0.25;
    UiBindingSet bindings;
    bindings.read = [&](const UiDataKey&) { return ratio; };
    bindings.progress = {{hud, "bar", {"actor", "energy"}}};
    bindings.text = {{hud, "a", {"actor", "energy"}}};
    ASSERT_TRUE(ui->SetBindings(bindings));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().sourceReads, 1u);
    EXPECT_EQ(ui->LastBindingReport().progressWrites, 1u);
    auto* context = Rml::GetContext("BindingTest");
    ASSERT_NE(context, nullptr);
    auto* document = context->GetDocument(0);
    ASSERT_NE(document, nullptr);
    auto* bar = dynamic_cast<Rml::ElementProgress*>(document->GetElementById("bar"));
    ASSERT_NE(bar, nullptr);
    EXPECT_FLOAT_EQ(bar->GetValue(), 25.0f);
    EXPECT_FALSE(ui->SetElementText(hud, "bar", "override"));
    ASSERT_TRUE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().progressWrites, 0u);
    for (double invalid : {-0.01, 1.01})
    {
        ratio = invalid;
        EXPECT_FALSE(ui->Update(0));
        EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::ProgressOutOfRange);
        EXPECT_FLOAT_EQ(bar->GetValue(), 25.0f);
        ExpectText("a", "0.25");
    }
    ratio = 1;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_FLOAT_EQ(bar->GetValue(), 100.0f);
    ratio = 0;
    ASSERT_TRUE(ui->Update(0));
    EXPECT_FLOAT_EQ(bar->GetValue(), 0.0f);
    bindings.progress.front().element = "a";
    EXPECT_FALSE(ui->SetBindings(bindings));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::DuplicateTarget);
    bindings.text.clear();
    ASSERT_TRUE(ui->SetBindings(bindings));
    EXPECT_FALSE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::ProgressWriteFailed);
}

TEST_F(UiDataBindingTests, ReportsMissingElementAndBlocksRendering)
{
    UiBindingSet set;
    set.read = [](const UiDataKey&) { return true; };
    set.text = {{hud, "missing", {"actor", "active"}}};
    ASSERT_TRUE(ui->SetBindings(std::move(set)));
    EXPECT_FALSE(ui->Update(0));
    EXPECT_EQ(ui->LastBindingReport().error, UiBindingError::TextWriteFailed);
    EXPECT_EQ(ui->LastBindingReport().element, "missing");
    EXPECT_EQ(ui->LastBindingReport().screen, hud);
    EXPECT_FALSE(ui->Render());
}
} // namespace
