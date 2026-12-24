// SPDX-License-Identifier: MPL-2.0
/// @file LocalSessionPanel.h
/// @brief The Play on this computer while it runs: what happened to the game,
///        or to the server and each player window, and what each object
///        sends over the network.
///
/// Qt-free header. EditorQt implements the panel (LocalSessionPanel.cpp).

#pragma once

#include "SagaEditor/Panels/IPanel.h"
#include "SagaEditor/Play/LocalSession.h"

#include <functional>
#include <memory>
#include <string>

namespace SagaEditor
{

class EditorDocumentWorkspace;
class SelectionManager;

// ─── Local Session Panel ─────────────────────────────────────────────────────

/// Two tabs: Events lists, with the time since Play started, when each
/// process started, ran, joined and stopped; Network lists what each object
/// sends, from the reports the game writes once a second. With an object
/// chosen, the Network tab follows it. While visible it asks its source for
/// the Play once a second.
///
/// When the creator asks for it, a server Play is recorded: once it stops,
/// Events also lists what each process kept in step, by game tick (a value
/// the server published, the same value a player received).
class LocalSessionPanel : public IPanel
{
public:
    using Source = std::function<LocalPlaySession()>;

    [[nodiscard]] static std::unique_ptr<LocalSessionPanel> Create();

    /// Where the Play comes from, usually the runtime process controller.
    virtual void SetSource(Source source) = 0;
    /// The chosen object is the one the Network tab follows; a row's object
    /// becomes the choice when the row is clicked.
    virtual void SetSelectionManager(SelectionManager* selection) = 0;
    virtual void SetDocumentWorkspace(EditorDocumentWorkspace* workspace) = 0;

    /// Reads the source now instead of waiting for the next tick.
    virtual void Refresh() = 0;

    /// Whether the next server Play records each process. Off until chosen,
    /// because recording a big game costs time on every tick.
    [[nodiscard]] virtual bool RecordNextPlay() const noexcept = 0;
    virtual void SetRecordNextPlay(bool record) = 0;

    [[nodiscard]] virtual const LocalSessionLog& Log() const noexcept = 0;
    /// What the last recorded Play's recordings say; empty before one.
    [[nodiscard]] virtual const LocalSessionRecordings& Recorded() const noexcept = 0;
    /// The line above the tabs, such as "Server and 2 players are running."
    [[nodiscard]] virtual std::string SummaryText() const = 0;
};

} // namespace SagaEditor
