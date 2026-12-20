// SPDX-License-Identifier: MPL-2.0
/// @file RmlUiUiBackend.cpp
/// @brief RmlUi implementation of the minimal Saga runtime UI backend.

#include "RmlUiUiBackend.h"
#include "RmlUiRenderInterface.h"
#include "RmlUiInput.h"
#include "RmlUiVirtualFileInterface.h"

#include "SagaEngine/UI/IUiEventQueue.h"
#include "SagaEngine/UI/IUiResourceProvider.h"
#include "SagaEngine/UI/UiTypes.h"

#include <RmlUi/Core.h>
#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/ElementDocument.h>
#include <RmlUi/Core/ElementText.h>
#include <RmlUi/Core/Elements/ElementFormControl.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/Elements/ElementFormControlInput.h>
#include <RmlUi/Core/Elements/ElementFormControlTextArea.h>
#include <RmlUi/Core/Elements/ElementProgress.h>
#include <RmlUi/Core/Event.h>
#include <RmlUi/Core/EventListener.h>
#include <RmlUi/Core/FileInterface.h>
#include <RmlUi/Core/Input.h>
#include <RmlUi/Core/RenderInterface.h>
#include <RmlUi/Core/SystemInterface.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace SagaEngine::UI::Backends
{
namespace
{

namespace SagaUI = ::SagaEngine::UI;
namespace SagaInput = ::SagaEngine::Input;

const SagaUI::IUiBackend* g_rmlUiOwner = nullptr;

[[nodiscard]] std::filesystem::path ResolvePath(
    const std::filesystem::path& root,
    const std::filesystem::path& path)
{
    if (path.empty() || path.is_absolute() || root.empty())
    {
        return path;
    }

    return root / path;
}

/// Append UI diagnostics for backend-owned failure paths.
class DiagnosticCollector
{
public:
    explicit DiagnosticCollector(std::vector<SagaUI::UiDiagnostic>& diagnostics)
        : diagnostics_(diagnostics)
    {
    }

    void Add(
        SagaUI::UiDiagnosticCode code,
        SagaUI::UiDiagnosticSeverity severity,
        std::string message,
        std::filesystem::path path = {},
        SagaUI::UiDocumentHandle document = SagaUI::UiDocumentHandle::kInvalid)
    {
        diagnostics_.push_back(SagaUI::UiDiagnostic{
            code,
            severity,
            std::move(message),
            std::move(path),
            document,
        });
    }

private:
    std::vector<SagaUI::UiDiagnostic>& diagnostics_;
};

/// RmlUi system interface bridge for time and log diagnostics.
class RmlUiSystemInterface final : public Rml::SystemInterface
{
public:
    explicit RmlUiSystemInterface(DiagnosticCollector& diagnostics)
        : diagnostics_(diagnostics),
          start_(std::chrono::steady_clock::now())
    {
    }

    void ActivateKeyboard(Rml::Vector2f, float) override { editing = true; }
    void DeactivateKeyboard() override { editing = false; }
    bool editing = false;

    [[nodiscard]] double GetElapsedTime() override
    {
        const auto now = std::chrono::steady_clock::now();
        return std::chrono::duration<double>(now - start_).count();
    }

    [[nodiscard]] bool LogMessage(
        Rml::Log::Type type,
        const Rml::String& message) override
    {
        SagaUI::UiDiagnosticSeverity severity = SagaUI::UiDiagnosticSeverity::Info;
        if (type == Rml::Log::LT_ERROR || type == Rml::Log::LT_ASSERT)
        {
            severity = SagaUI::UiDiagnosticSeverity::Error;
        }
        else if (type == Rml::Log::LT_WARNING)
        {
            severity = SagaUI::UiDiagnosticSeverity::Warning;
        }

        diagnostics_.Add(
            SagaUI::UiDiagnosticCode::BackendMessage,
            severity,
            message);
        return true;
    }

private:
    DiagnosticCollector& diagnostics_;
    std::chrono::steady_clock::time_point start_;
};

/// Rooted RmlUi file interface for RML and RCSS document loads.
class RmlUiFileInterface final : public Rml::FileInterface
{
public:
    RmlUiFileInterface(std::filesystem::path root,
        const std::vector<std::filesystem::path>& verified, DiagnosticCollector& diagnostics)
        : root_(std::move(root)), diagnostics_(diagnostics)
    {
        restrictFiles_ = !verified.empty();
        for (const auto& path : verified)
        {
            std::error_code error;
            const auto canonical = std::filesystem::weakly_canonical(path, error);
            if (!error) verified_.insert(canonical);
        }
    }

    [[nodiscard]] Rml::FileHandle Open(const Rml::String& path) override
    {
        const std::filesystem::path resolved = ResolvePath(root_, path);
        std::error_code error;
        const auto canonical = restrictFiles_ ? std::filesystem::weakly_canonical(resolved, error) : resolved;
        if (restrictFiles_ && (error || !verified_.contains(canonical)))
        {
            diagnostics_.Add(SagaUI::UiDiagnosticCode::ResourceReadFailed,
                SagaUI::UiDiagnosticSeverity::Error, "UI resource is outside the file allowlist.", resolved);
            return {};
        }
        std::FILE* file = std::fopen(resolved.string().c_str(), "rb");
        if (!file && restrictFiles_)
            diagnostics_.Add(SagaUI::UiDiagnosticCode::ResourceReadFailed,
                SagaUI::UiDiagnosticSeverity::Error, "Could not open verified UI resource.", resolved);
        return reinterpret_cast<Rml::FileHandle>(file);
    }

    void Close(Rml::FileHandle file) override
    {
        if (file) std::fclose(reinterpret_cast<std::FILE*>(file));
    }

    [[nodiscard]] std::size_t Read(
        void* buffer,
        std::size_t size,
        Rml::FileHandle file) override
    {
        if (!file) return 0;

        return std::fread(buffer, 1, size, reinterpret_cast<std::FILE*>(file));
    }

    [[nodiscard]] bool Seek(
        Rml::FileHandle file,
        long offset,
        int origin) override
    {
        if (!file)
        {
            return false;
        }

        return std::fseek(reinterpret_cast<std::FILE*>(file), offset, origin) == 0;
    }

    [[nodiscard]] std::size_t Tell(Rml::FileHandle file) override
    {
        if (!file)
        {
            return 0;
        }

        const long position = std::ftell(reinterpret_cast<std::FILE*>(file));
        return position < 0 ? 0 : static_cast<std::size_t>(position);
    }

private:
    std::filesystem::path root_;
    std::set<std::filesystem::path> verified_;
    bool restrictFiles_ = false;
    DiagnosticCollector& diagnostics_;
};

/// RmlUi-backed implementation hidden behind the Saga UI backend contract.
class RmlUiBackend final : public SagaUI::IUiBackend
{
public:
    ~RmlUiBackend() override
    {
        Shutdown();
    }

    [[nodiscard]] bool Initialize(const SagaUI::UiBackendConfig& config) override
    {
        if (initialized_)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::BackendAlreadyInitialized,
                SagaUI::UiDiagnosticSeverity::Warning,
                "RmlUi backend is already initialized.");
            return true;
        }

        if (g_rmlUiOwner)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::BackendInitializeFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "Another RmlUi backend instance already owns RmlUi lifetime.");
            return false;
        }

        config_ = config;
        if (config_.virtualFileSystem)
            fileInterface_ = std::make_unique<RmlUiVirtualFileInterface>(config_, diagnosticStorage_);
        else
            fileInterface_ = std::make_unique<RmlUiFileInterface>(
                config_.assetRoot, config_.verifiedResourcePaths, diagnostics_);
        renderInterface_.Configure(config_.overlaySubmission, config_.viewport,
                                   fileInterface_.get(), &diagnosticStorage_);
        systemInterface_ =
            std::make_unique<RmlUiSystemInterface>(diagnostics_);

        Rml::SetFileInterface(fileInterface_.get());
        Rml::SetRenderInterface(renderInterface_.GetAdaptedInterface());
        Rml::SetSystemInterface(systemInterface_.get());

        if (!Rml::Initialise())
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::BackendInitializeFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "RmlUi failed to initialize.");
            Rml::SetFileInterface(nullptr);
            Rml::SetRenderInterface(nullptr);
            Rml::SetSystemInterface(nullptr);
            systemInterface_.reset();
            fileInterface_.reset();
            config_ = {};
            return false;
        }

        g_rmlUiOwner = this;

        if (!renderInterface_.Initialize())
        {
            diagnostics_.Add(SagaUI::UiDiagnosticCode::BackendInitializeFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "Saga overlay submission failed to initialize.");
            Shutdown();
            return false;
        }
        for (const auto& fontPath : config_.fontPaths)
        {
            if (!Rml::LoadFontFace(fontPath.generic_string()))
            {
                diagnostics_.Add(SagaUI::UiDiagnosticCode::FontLoadFailed,
                    SagaUI::UiDiagnosticSeverity::Error,
                    "RmlUi failed to load a verified font.", fontPath);
                Shutdown();
                return false;
            }
        }

        const Rml::Vector2i dimensions(
            static_cast<int>(config_.viewport.width),
            static_cast<int>(config_.viewport.height));
        context_ = Rml::CreateContext(config_.contextName.c_str(), dimensions);
        if (!context_)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::BackendInitializeFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "RmlUi failed to create the runtime UI context.");
            Shutdown();
            return false;
        }
        context_->SetDensityIndependentPixelRatio(config_.viewport.Density());

        AttachEventListeners();
        initialized_ = true;
        return true;
    }

    void Shutdown() override
    {
        if (g_rmlUiOwner != this)
        {
            return;
        }

        RemoveEventListeners();

        for (auto& [handle, document] : documents_)
        {
            (void)handle;
            if (document.document)
            {
                document.document->Close();
            }
        }
        documents_.clear();
        darkScheme_ = false;
        accessibility_ = {};
        context_ = nullptr;
        // RmlUi releases cached textures and geometry during shutdown. Keep
        // the Saga overlay alive until the last release callback has run.
        Rml::Shutdown();
        renderInterface_.Shutdown();
        Rml::SetFileInterface(nullptr);
        Rml::SetRenderInterface(nullptr);
        Rml::SetSystemInterface(nullptr);
        g_rmlUiOwner = nullptr;

        systemInterface_.reset();
        fileInterface_.reset();
        config_ = {};
        initialized_ = false;
        nextHandle_ = 1;
        lastRenderStats_ = SagaUI::UiRenderStats{};
    }

    [[nodiscard]] bool SetAccessibility(SagaUI::UiAccessibilityPreferences preferences) override
    {
        if (!context_ || preferences.textScale > SagaUI::UiTextScale::ExtraLarge) return false;
        if (preferences == accessibility_) return true;
        accessibility_ = preferences;
        for (auto& [_, state] : documents_)
            ApplyAccessibility(*state.document);
        return true;
    }

    [[nodiscard]] bool SetColorScheme(SagaUI::UiColorScheme scheme) override
    {
        if (!context_) return false;
        const bool dark = scheme == SagaUI::UiColorScheme::Dark;
        if (dark == darkScheme_) return true;
        darkScheme_ = dark;
        for (auto& [_, state] : documents_)
            state.document->SetClass("saga-dark", dark);
        return true;
    }

    [[nodiscard]] bool WantsTextInput(SagaUI::UiDocumentHandle handle) const noexcept override
    {
        // Closing an editing document can skip the system keyboard callback.
        // Only the current document's focused, editable control can own text.
        if (!context_ || !systemInterface_ || !systemInterface_->editing) return false;
        const auto it = documents_.find(handle);
        auto* field = dynamic_cast<Rml::ElementFormControl*>(context_->GetFocusElement());
        return it != documents_.end() && field && !field->IsDisabled() &&
            !field->HasAttribute("readonly") && field->GetOwnerDocument() == it->second.document &&
            (field->GetTagName() == "input" || field->GetTagName() == "textarea");
    }

    [[nodiscard]] SagaUI::UiInteractionSnapshot Interaction() const override
    {
        if (!context_) return {};
        const auto id = [](Rml::Element* element) -> std::string
        {
            return element ? element->GetId() : std::string{};
        };
        return {id(context_->GetHoverElement()), id(context_->GetFocusElement())};
    }

    void SetViewport(SagaUI::UiViewport viewport) override
    {
        const auto previous = config_.viewport;
        config_.viewport = viewport;
        renderInterface_.SetViewport(viewport);
        if (context_)
        {
            if (viewport.width != previous.width || viewport.height != previous.height)
                context_->SetDimensions(Rml::Vector2i(
                    static_cast<int>(viewport.width), static_cast<int>(viewport.height)));
            if (viewport.Density() != previous.Density())
                context_->SetDensityIndependentPixelRatio(viewport.Density());
        }
    }

    [[nodiscard]] SagaUI::UiDocumentHandle LoadDocument(
        const SagaUI::UiDocumentRequest& request) override
    {
        if (!RequireInitialized())
        {
            return SagaUI::UiDocumentHandle::kInvalid;
        }

        const std::filesystem::path resolved = Resolve(request);
        if (resolved.empty())
        {
            if (request.UsesDocumentId())
            {
                return SagaUI::UiDocumentHandle::kInvalid;
            }

            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::DocumentPathEmpty,
                SagaUI::UiDiagnosticSeverity::Error,
                "UI document path is empty.");
            return SagaUI::UiDocumentHandle::kInvalid;
        }

        // RmlUi can return a document even if a linked stylesheet failed.
        // Never present a partially loaded package as a successful screen.
        const auto firstDiagnostic = diagnosticStorage_.size();
        Rml::ElementDocument* document =
            context_->LoadDocument(resolved.generic_string().c_str());
        if (std::any_of(diagnosticStorage_.begin() + firstDiagnostic, diagnosticStorage_.end(),
            [](const auto& entry) { return entry.code == SagaUI::UiDiagnosticCode::ResourceReadFailed ||
                                           entry.code == SagaUI::UiDiagnosticCode::TextureLoadFailed; }))
        {
            if (document) document->Close();
            return SagaUI::UiDocumentHandle::kInvalid;
        }
        if (!document)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::DocumentLoadFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "RmlUi failed to load UI document.",
                resolved);
            return SagaUI::UiDocumentHandle::kInvalid;
        }

        const SagaUI::UiDocumentHandle handle =
            static_cast<SagaUI::UiDocumentHandle>(nextHandle_++);
        if (darkScheme_) document->SetClass("saga-dark", true);
        ApplyAccessibility(*document);
        DocumentState loadedDocument;
        loadedDocument.document = document;
        loadedDocument.path = resolved;
        documents_.emplace(handle, std::move(loadedDocument));
        DocumentState& state = documents_.at(handle);
        state.screenId = request.screenId;
        state.documentId = request.documentId;
        state.handle = handle;

        if (request.showImmediately)
        {
            document->Show();
        }

        return handle;
    }

    [[nodiscard]] bool UnloadDocument(
        SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* document = FindDocument(handle);
        if (!document)
        {
            return false;
        }

        document->document->Close();
        documents_.erase(handle);
        return true;
    }

    [[nodiscard]] bool ShowDocument(SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* document = FindDocument(handle);
        if (!document)
        {
            return false;
        }

        document->document->Show();
        return true;
    }

    [[nodiscard]] bool ShowOverlayDocument(SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* state = FindDocument(handle);
        if (!state) return false;
        auto* document = state->document;
        document->SetProperty("pointer-events", "none");
        document->SetProperty("focus", "none");
        document->Show(Rml::ModalFlag::None, Rml::FocusFlag::None);
        return true;
    }

    [[nodiscard]] bool ShowModalDocument(SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* state = FindDocument(handle);
        if (!state) return false;
        state->document->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::Auto);
        state->document->PullToFront();
        return true;
    }

    SagaUI::UiDocumentHandle ReloadModalDocument(
        SagaUI::UiDocumentHandle handle) override
    {
        constexpr auto invalid = SagaUI::UiDocumentHandle::kInvalid;
        auto* state = FindDocument(handle);
        if (!state || !state->document->IsVisible() || reloading_)
            return invalid;

        auto* old = state->document;
        auto* focus = context_->GetFocusElement();
        const auto mark = diagnosticStorage_.size();

        struct Guard
        {
            bool& flag;
            ~Guard() { flag = false; }
        } guard{reloading_};

        reloading_ = true;
        Rml::Factory::ClearStyleSheetCache();
        Rml::Factory::ClearTemplateCache();

        const auto next = LoadDocument(
            SagaUI::UiDocumentRequest::FromDocumentId(
                state->documentId, false, state->screenId));

        const auto reject = [&] {
            if (IsValid(next)) (void)UnloadDocument(next);
            diagnosticStorage_.resize(mark);
            return invalid;
        };

        const auto failed = [&] {
            return std::any_of(
                diagnosticStorage_.begin() + mark,
                diagnosticStorage_.end(),
                [](const auto& d) {
                    return d.severity != SagaUI::UiDiagnosticSeverity::Info;
                });
        };

        if (!IsValid(next) || failed()) return reject();

        auto* fresh = documents_.at(next).document;
        std::vector<std::pair<Rml::Element*, Rml::Element*>> pairs;
        std::unordered_map<Rml::String, Rml::Element*> ids;

        const auto visit = [&](auto&& self, Rml::Element* node,
                               bool collect) -> bool {
            const auto& id = node->GetId();
            if (!id.empty())
            {
                if (collect)
                {
                    if (!ids.emplace(id, node).second) return false;
                }
                else
                {
                    const auto it = ids.find(id);
                    if (it == ids.end() ||
                        it->second->GetTagName() != node->GetTagName())
                        return false;
                    pairs.emplace_back(node, it->second);
                    ids.erase(it);
                }
            }
            for (int i = 0; i < node->GetNumChildren(); ++i)
                if (!self(self, node->GetChild(i), collect)) return false;
            return true;
        };

        if (!visit(visit, fresh, true) || !visit(visit, old, false))
            return reject();

        if (old->GetId().empty()) pairs.emplace_back(old, fresh);

        Rml::Element* restore = nullptr;
        int start = 0, end = 0;

        for (const auto& [a, b] : pairs)
        {
            if (a == focus && a != old) restore = b;
            if (a->GetTagName() != "input" &&
                a->GetTagName() != "textarea") continue;

            const auto type = a->GetAttribute<Rml::String>("type", "text");
            if (type != b->GetAttribute<Rml::String>("type", "text"))
                return reject();

            auto* from = dynamic_cast<Rml::ElementFormControl*>(a);
            auto* to = dynamic_cast<Rml::ElementFormControl*>(b);
            if (!from || !to) return reject();

            if (a->GetTagName() == "input" &&
                type != "text" && type != "password") continue;

            to->SetValue(from->GetValue());

            if (a != focus) continue;
            Rml::String selected;

            if (auto* field = dynamic_cast<Rml::ElementFormControlInput*>(a))
                field->GetSelection(&start, &end, &selected);

            if (auto* area = dynamic_cast<Rml::ElementFormControlTextArea*>(a))
                area->GetSelection(&start, &end, &selected);
        }

        if (failed() || !ShowModalDocument(next)) return reject();

        if (restore)
        {
            (void)restore->Focus();

            if (auto* field =
                dynamic_cast<Rml::ElementFormControlInput*>(restore))
                field->SetSelectionRange(start, end);

            if (auto* area =
                dynamic_cast<Rml::ElementFormControlTextArea*>(restore))
                area->SetSelectionRange(start, end);
        }

        context_->Update();

        for (const auto& [a, b] : pairs)
        {
            b->SetScrollLeft(a->GetScrollLeft());
            b->SetScrollTop(a->GetScrollTop());
        }

        if (failed() ||
            (restore && context_->GetFocusElement() != restore) ||
            !UnloadDocument(handle))
        {
            (void)reject();
            RestoreModalFocus(handle);
            return invalid;
        }

        diagnosticStorage_.resize(mark);
        return next;
    }

    bool Navigate(SagaUI::UiDocumentHandle handle, SagaUI::UiNavigation command) override
    {
        using Nav = SagaUI::UiNavigation;
        auto* state = FindDocument(handle);
        if (!state || !state->document->IsVisible()) return false;
        auto* focused = context_->GetFocusElement();
        const auto center = [](Rml::Element& element) {
            return element.GetAbsoluteOffset(Rml::BoxArea::Border) +
                   element.GetBox().GetSize(Rml::BoxArea::Border) * 0.5f;
        };
        // Use live layout, including scrolling and scaling. Never keep element
        // pointers across an action, which can immediately unload this menu.
        Rml::ElementList controls;
        const auto visit = [&](auto&& self, Rml::Element& parent) -> void {
            for (int i = 0; i < parent.GetNumChildren(); ++i)
            {
                auto* item = parent.GetChild(i);
                if (!item->IsVisible() || item->HasAttribute("disabled") ||
                    item->IsPseudoClassSet("disabled")) continue;
                const auto& style = item->GetComputedValues();
                const auto size = item->GetBox().GetSize(Rml::BoxArea::Border);
                if (style.focus() == Rml::Style::Focus::Auto &&
                    style.tab_index() == Rml::Style::TabIndex::Auto &&
                    size.x > 0 && size.y > 0) controls.push_back(item);
                self(self, *item);
            }
        };
        visit(visit, *state->document);
        if (controls.empty()) return false;
        if (std::find(controls.begin(), controls.end(), focused) == controls.end())
            return controls.front()->Focus();
        if (command == Nav::Activate)
        {
            if (WantsTextInput(handle)) return false;
            focused->Click();
            return true;
        }

        const auto origin = center(*focused);
        const bool vertical = command == Nav::Up || command == Nav::Down;
        const float sign = command == Nav::Up || command == Nav::Left ? -1.f : 1.f;
        Rml::Element* target = nullptr;
        float best = 0;
        for (auto* item : controls)
        {
            const auto delta = center(*item) - origin;
            const float forward = sign * (vertical ? delta.y : delta.x);
            if (forward <= 0.5f) continue;
            const float sideways = vertical ? delta.x : delta.y;
            // Prefer the current row or column. DOM order breaks equal scores.
            const float score = forward * forward + 4.f * sideways * sideways;
            if (!target || score < best) { target = item; best = score; }
        }
        if (target && target->Focus())
            target->ScrollIntoView(command == Nav::Up || command == Nav::Left);
        return true;
    }

    void RestoreModalFocus(SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* state = FindDocument(handle);
        if (!state || !state->document->IsVisible()) return;
        auto* focus = context_->GetFocusElement();
        if (focus && focus->GetOwnerDocument() == state->document && focus != state->document)
            return;
        state->document->Show(Rml::ModalFlag::Modal, Rml::FocusFlag::Keep);
        state->document->PullToFront();
    }

    [[nodiscard]] bool HideDocument(SagaUI::UiDocumentHandle handle) override
    {
        DocumentState* document = FindDocument(handle);
        if (!document)
        {
            return false;
        }

        document->document->Hide();
        return true;
    }

    [[nodiscard]] bool SetDocumentProgress(SagaUI::UiDocumentHandle handle,
        std::string_view elementId, double value) override
    {
        auto* document = FindDocument(handle);
        if (!document || elementId.empty() || !std::isfinite(value) || value < 0 || value > 1)
            return false;
        auto* progress = dynamic_cast<Rml::ElementProgress*>(
            document->document->GetElementById(Rml::String(elementId)));
        if (!progress)
        {
            diagnostics_.Add(SagaUI::UiDiagnosticCode::ElementUpdateFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "Expected a progress element.", document->path, handle);
            return false;
        }
        progress->SetValue(static_cast<float>(value) * progress->GetMax());
        return true;
    }

    [[nodiscard]] bool SetDocumentElementText(SagaUI::UiDocumentHandle handle,
        std::string_view elementId, std::string_view text) override
    {
        DocumentState* document = FindDocument(handle);
        if (!document || elementId.empty()) return false;
        Rml::Element* element = document->document->GetElementById(
            Rml::String(elementId));
        if (!element)
        {
            diagnostics_.Add(SagaUI::UiDiagnosticCode::ElementUpdateFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "UI document element was not found.", document->path, handle);
            return false;
        }
        // State values are literal text. Never parse user or script data as markup.
        if (element->GetNumChildren() == 1)
        {
            if (auto* node = dynamic_cast<Rml::ElementText*>(element->GetFirstChild()))
            {
                node->SetText(Rml::String(text));
                return true;
            }
        }
        auto node = document->document->CreateTextNode(Rml::String(text));
        if (!node) return false;
        element->SetInnerRML("");
        if (!element->AppendChild(std::move(node))) return false;
        return true;
    }

    [[nodiscard]] std::optional<SagaUI::UiElementBounds>
        GetDocumentElementBounds(SagaUI::UiDocumentHandle handle,
                                 std::string_view elementId) const override
    {
        const auto found = documents_.find(handle);
        if (!initialized_ || found == documents_.end() || !found->second.document ||
            elementId.empty() || config_.viewport.width == 0 ||
            config_.viewport.height == 0 ||
            !std::isfinite(config_.viewport.pixelRatio) ||
            config_.viewport.pixelRatio <= 0.0F)
            return std::nullopt;
        if (!found->second.document->IsVisible()) return std::nullopt;
        Rml::Element* element = found->second.document->GetElementById(
            Rml::String(elementId));
        if (!element) return std::nullopt;
        const auto offset = element->GetAbsoluteOffset(Rml::BoxArea::Border);
        const auto size = element->GetBox().GetSize(Rml::BoxArea::Border);
        SagaUI::UiElementBounds bounds{
            offset.x, offset.y, size.x, size.y};
        if (!bounds.FitsViewport(config_.viewport.width, config_.viewport.height))
            return std::nullopt;
        return bounds;
    }

    void Update(double deltaSeconds) override
    {
        (void)deltaSeconds;
        if (RequireInitialized())
        {
            context_->Update();
        }
    }

    [[nodiscard]] bool Render() override
    {
        if (!RequireInitialized())
        {
            return false;
        }

        renderInterface_.BeginFrame();
        context_->Render();
        if (!renderInterface_.EndFrame(lastRenderStats_))
        {
            diagnostics_.Add(SagaUI::UiDiagnosticCode::RenderFailed,
                SagaUI::UiDiagnosticSeverity::Error,
                "Saga overlay submission rejected the RmlUi frame.");
            return false;
        }
        ++lastRenderStats_.frameIndex;
        return true;
    }

    [[nodiscard]] bool SubmitInput(const SagaUI::UiInputEvent& event) override
    {
        if (!RequireInitialized())
        {
            return false;
        }

        const int modifiers = ToRmlModifiers(event.modifiers);
        switch (event.type)
        {
        case SagaUI::UiInputEventType::Key:
            return SubmitKey(event, modifiers);
        case SagaUI::UiInputEventType::Text:
            return context_->ProcessTextInput(Rml::String(event.textUtf8));
        case SagaUI::UiInputEventType::MouseMove:
            return context_->ProcessMouseMove(event.x, event.y, modifiers);
        case SagaUI::UiInputEventType::MouseButton:
            return SubmitMouseButton(event, modifiers);
        case SagaUI::UiInputEventType::MouseWheel:
            return context_->ProcessMouseWheel(Rml::Vector2f(event.wheelX, event.wheelY), modifiers);
        default:
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::UnsupportedInput,
                SagaUI::UiDiagnosticSeverity::Warning,
                "UI input event type is not supported.");
            return false;
        }
    }

    [[nodiscard]] const std::vector<SagaUI::UiDiagnostic>& Diagnostics()
        const noexcept override
    {
        return diagnosticStorage_;
    }

    void ClearDiagnostics() noexcept override
    {
        diagnosticStorage_.clear();
    }

    [[nodiscard]] SagaUI::UiRenderStats LastRenderStats()
        const noexcept override
    {
        return lastRenderStats_;
    }

private:
    class EventBridgeListener final : public Rml::EventListener
    {
    public:
        EventBridgeListener(
            RmlUiBackend& owner,
            SagaUI::UiEventType eventType)
            : owner_(owner),
              eventType_(eventType)
        {
        }

        void ProcessEvent(Rml::Event& event) override
        {
            owner_.EmitUiEvent(event, eventType_);
        }

    private:
        RmlUiBackend& owner_;
        SagaUI::UiEventType eventType_;
    };

    /// Loaded RmlUi document state.
    struct DocumentState
    {
        Rml::ElementDocument* document = nullptr; ///< RmlUi-owned document.
        std::filesystem::path path; ///< Resolved document path.
        SagaUI::UiScreenId screenId;
        SagaUI::UiDocumentId documentId;
        SagaUI::UiDocumentHandle handle =
            SagaUI::UiDocumentHandle::kInvalid;
    };

    void AttachEventListeners()
    {
        clickListener_ = std::make_unique<EventBridgeListener>(
            *this,
            SagaUI::UiEventType::Click);
        submitListener_ = std::make_unique<EventBridgeListener>(
            *this,
            SagaUI::UiEventType::Submit);
        textChangedListener_ = std::make_unique<EventBridgeListener>(
            *this,
            SagaUI::UiEventType::TextChanged);
        focusGainedListener_ = std::make_unique<EventBridgeListener>(
            *this,
            SagaUI::UiEventType::FocusGained);
        focusLostListener_ = std::make_unique<EventBridgeListener>(
            *this,
            SagaUI::UiEventType::FocusLost);

        context_->AddEventListener("click", clickListener_.get());
        context_->AddEventListener("submit", submitListener_.get());
        context_->AddEventListener("change", textChangedListener_.get());
        context_->AddEventListener("focus", focusGainedListener_.get(), true);
        context_->AddEventListener("blur", focusLostListener_.get(), true);
    }

    void RemoveEventListeners()
    {
        if (context_)
        {
            if (clickListener_)
            {
                context_->RemoveEventListener("click", clickListener_.get());
            }
            if (submitListener_)
            {
                context_->RemoveEventListener("submit", submitListener_.get());
            }
            if (textChangedListener_)
            {
                context_->RemoveEventListener(
                    "change",
                    textChangedListener_.get());
            }
            if (focusGainedListener_)
            {
                context_->RemoveEventListener(
                    "focus",
                    focusGainedListener_.get(),
                    true);
            }
            if (focusLostListener_)
            {
                context_->RemoveEventListener(
                    "blur",
                    focusLostListener_.get(),
                    true);
            }
        }

        clickListener_.reset();
        submitListener_.reset();
        textChangedListener_.reset();
        focusGainedListener_.reset();
        focusLostListener_.reset();
    }

    void EmitUiEvent(
        Rml::Event& event,
        SagaUI::UiEventType eventType)
    {
        if (reloading_ || !config_.eventSink)
        {
            return;
        }

        Rml::Element* target = event.GetTargetElement();
        if (!target)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::InputRejected,
                SagaUI::UiDiagnosticSeverity::Warning,
                "RmlUi event target is missing.");
            return;
        }

        const Rml::String& rmlElementId = target->GetId();
        if (rmlElementId.empty())
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::InputRejected,
                SagaUI::UiDiagnosticSeverity::Warning,
                "RmlUi event target has no element id.");
            return;
        }

        DocumentState* document = FindDocumentByElement(*target);
        if (!document)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::InvalidDocumentHandle,
                SagaUI::UiDiagnosticSeverity::Warning,
                "RmlUi event target document is not tracked.");
            return;
        }

        SagaUI::UiEvent uiEvent; uiEvent.screenId = document->screenId;
        uiEvent.documentId = document->documentId;
        uiEvent.document = document->handle;
        uiEvent.elementId =
            SagaUI::UiElementId::FromString(std::string(rmlElementId));
        uiEvent.type = eventType;
        uiEvent.x = event.GetParameter<int>("mouse_x", 0);
        uiEvent.y = event.GetParameter<int>("mouse_y", 0);

        if (eventType == SagaUI::UiEventType::TextChanged)
        {
            uiEvent.text = ExtractElementText(*target);
        }

        if (!config_.eventSink->PushEvent(std::move(uiEvent)))
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::InputRejected,
                SagaUI::UiDiagnosticSeverity::Warning,
                "Saga UI event sink rejected a RmlUi event.",
                {},
                document->handle);
        }
    }

    [[nodiscard]] std::string ExtractElementText(Rml::Element& element) const
    {
        if (Rml::ElementFormControl* control =
                dynamic_cast<Rml::ElementFormControl*>(&element))
        {
            return std::string(control->GetValue());
        }

        return std::string(
            element.GetAttribute<Rml::String>("value", Rml::String()));
    }

    [[nodiscard]] DocumentState* FindDocumentByElement(Rml::Element& element)
    {
        Rml::ElementDocument* owner = element.GetOwnerDocument();
        if (!owner)
        {
            return nullptr;
        }

        for (auto& [handle, document] : documents_)
        {
            (void)handle;
            if (document.document == owner)
            {
                return &document;
            }
        }

        return nullptr;
    }

    [[nodiscard]] bool RequireInitialized()
    {
        if (initialized_ && context_)
        {
            return true;
        }

        diagnostics_.Add(
            SagaUI::UiDiagnosticCode::BackendNotInitialized,
            SagaUI::UiDiagnosticSeverity::Error,
            "RmlUi backend is not initialized.");
        return false;
    }

    [[nodiscard]] DocumentState* FindDocument(SagaUI::UiDocumentHandle handle)
    {
        if (!RequireInitialized())
        {
            return nullptr;
        }

        const auto it = documents_.find(handle);
        if (it == documents_.end())
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::InvalidDocumentHandle,
                SagaUI::UiDiagnosticSeverity::Error,
                "UI document handle is not loaded.",
                {},
                handle);
            return nullptr;
        }

        return &it->second;
    }

    [[nodiscard]] std::filesystem::path Resolve(
        const SagaUI::UiDocumentRequest& request)
    {
        if (request.UsesDocumentId())
        {
            if (!config_.resourceProvider)
            {
                diagnostics_.Add(
                    SagaUI::UiDiagnosticCode::DocumentLoadFailed,
                    SagaUI::UiDiagnosticSeverity::Error,
                    "UI document id cannot be resolved without a resource provider.");
                return {};
            }

            const SagaUI::UiResourceResolveResult result =
                config_.resourceProvider->ResolveDocument(request.documentId);
            if (!result.Succeeded())
            {
                diagnostics_.Add(
                    SagaUI::UiDiagnosticCode::DocumentLoadFailed,
                    SagaUI::UiDiagnosticSeverity::Error,
                    result.diagnostic,
                    result.path);
                return {};
            }

            return result.path;
        }

        return ResolvePath(config_.assetRoot, request.path);
    }

    [[nodiscard]] bool SubmitKey(
        const SagaUI::UiInputEvent& event,
        int modifiers)
    {
        const Rml::Input::KeyIdentifier key = ToRmlKey(event.key);
        if (key == Rml::Input::KI_UNKNOWN)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::UnsupportedInput,
                SagaUI::UiDiagnosticSeverity::Warning,
                "UI key input is not mapped to RmlUi.");
            return false;
        }

        if (event.pressed)
        {
            return context_->ProcessKeyDown(key, modifiers);
        }

        return context_->ProcessKeyUp(key, modifiers);
    }

    [[nodiscard]] bool SubmitMouseButton(
        const SagaUI::UiInputEvent& event,
        int modifiers)
    {
        const int button = ToRmlMouseButton(event.mouseButton);
        if (button < 0)
        {
            diagnostics_.Add(
                SagaUI::UiDiagnosticCode::UnsupportedInput,
                SagaUI::UiDiagnosticSeverity::Warning,
                "UI mouse button input is not mapped to RmlUi.");
            return false;
        }

        if (event.pressed)
        {
            return context_->ProcessMouseButtonDown(button, modifiers);
        }

        return context_->ProcessMouseButtonUp(button, modifiers);
    }

    void ApplyAccessibility(Rml::ElementDocument& document) const
    {
        document.SetClass("saga-text-125", accessibility_.textScale == SagaUI::UiTextScale::Large);
        document.SetClass("saga-text-150", accessibility_.textScale == SagaUI::UiTextScale::ExtraLarge);
        document.SetClass("saga-high-contrast", accessibility_.highContrast);
        document.SetClass("saga-reduced-motion", accessibility_.reducedMotion);
    }

    std::vector<SagaUI::UiDiagnostic> diagnosticStorage_;
    DiagnosticCollector diagnostics_{diagnosticStorage_};
    SagaUI::UiBackendConfig config_;
    std::unique_ptr<Rml::FileInterface> fileInterface_;
    std::unique_ptr<RmlUiSystemInterface> systemInterface_;
    std::unique_ptr<EventBridgeListener> clickListener_;
    std::unique_ptr<EventBridgeListener> submitListener_;
    std::unique_ptr<EventBridgeListener> textChangedListener_;
    std::unique_ptr<EventBridgeListener> focusGainedListener_;
    std::unique_ptr<EventBridgeListener> focusLostListener_;
    RmlUiRenderInterface renderInterface_;
    SagaUI::UiAccessibilityPreferences accessibility_;
    bool reloading_ = false;
    bool darkScheme_ = false;
    Rml::Context* context_ = nullptr;
    std::unordered_map<SagaUI::UiDocumentHandle, DocumentState> documents_;
    SagaUI::UiRenderStats lastRenderStats_;
    std::uint32_t nextHandle_ = 1;
    bool initialized_ = false;
};

} // namespace

std::unique_ptr<SagaUI::IUiBackend> CreateRmlUiUiBackend()
{
    return std::make_unique<RmlUiBackend>();
}

} // namespace SagaEngine::UI::Backends
