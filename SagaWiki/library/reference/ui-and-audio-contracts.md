---
title: UI and audio contracts
status: bounded
owner: SagaWiki
reviewed_against: 0.0.11-post-cutover
---

# UI and audio contracts

Runtime UI and Audio are domain modules with backend-neutral contracts. UI turns logical resources and input events into screen state and named actions. Audio turns gameplay/audio events into queued backend work. Neither domain should expose its concrete vendor as the application contract.

## Saga Runtime UI pipeline

The current UI surface separates resource resolution, backend document work, screen lifecycle, event collection, input capture, action dispatch, and managed action handling:

```text
logical UI resource
  -> resource provider
  -> backend document handle
  -> screen manager state
  -> UI event queue
  -> action dispatcher
  -> named native or C# handler
```

`IUiResourceProvider` resolves logical document/style identifiers from content or package mounts. Logical identifiers keep callers independent of an unpacked directory layout. Missing identifiers, duplicate mounts, and invalid resource identities must remain diagnosable.

`IUiScreenManager` owns registered, loaded, visible, hidden, and unloaded screen state. Registration is not loading, and loading is not showing. Focused tests cover idempotent load behavior, preload policy, deterministic transitions, backend failure, and snapshots of the current states.

### File sources for runtime screens

A host can supply an existing `Resources::IVirtualFileSystem` in
`UiRuntimeBootstrapRequest::virtualFileSystem`. The same logical id
`UiDocumentId::FromContent("view/inventory")` works with each source.

| Source | Host configuration | Document |
| --- | --- | --- |
| Loose development files | `contentRoot` | `UI/view/inventory.rml` below the root |
| Verified native files | `verifiedDocuments` and `verifiedResourcePaths` | Exact artifact path from the launch host |
| Virtual files | The verified tables and `virtualFileSystem` | `/pack/view/inventory.rml` on the supplied mount |

Virtual paths start with a slash and use the UI resource naming rules for the remaining
segments. List each document, stylesheet, image and font explicitly. A relative stylesheet
such as `theme.rcss` resolves beside its referring document. Opening an unlisted or
missing linked stylesheet fails the verified screen load, even when the backend
returns a partially styled document. Startup diagnostics report the failing path.

The host owns integrity verification and mounts. The UI holds a shared reference to
the source until shutdown. Virtual reads never fall back to the host filesystem.
Each open file has an independent cursor. Manual screens read their documents on
demand. The adapter uses synchronous reads, so prepare remote or streamed
content in Resources before presenting a screen.

The Sandbox `rml_ui` scenario mounts development directories at `/ui` and `/fonts`.
These mounts exercise the read boundary without creating a package. SagaRuntime
continues to use the launch artifact's verified native file table.

### Images in runtime screens

ArenaRush uses a PNG source for the energy icon. To add an icon beside a HUD
document, follow the same three steps.

1. Add `{"id":"arena-rush.hud.energy","kind":"image","path":"Content/UI/HUD/energy.png"}`
   to the project's `uiDocuments` array.
2. Include `"images": [{"path":"HUD/energy.png"}]` in `Content/UI/runtime.ui.json`.
   Both schema versions accept this optional list.
3. Use `<img class="energy-icon" src="energy.dds"/>` in `HUD/hud.rml`. The path
   is relative to the document. Set the display size in its external stylesheet
   or let the image supply its intrinsic dimensions.

`sagapack compile-ui` accepts static, non-interlaced RGB8 and RGBA8 PNG files
up to 80 MiB and 4096 pixels per side. Use RGBA8 for transparency. The compiler
writes a single uncompressed RGBA8 DDS surface per image and hashes the cooked
bytes in the UI artifact. A missing or undeclared image reference stops publication.

SagaRuntime verifies the cooked resources and registers their paths with the
same file interface used for documents and styles. For a direct VFS mount,
provide the cooked file, as the Sandbox does with `/ui/pause.dds`. The Resources
importer checks the layout and byte count before upload. Repeated references to
one resolved source share a texture. The overlay releases it after pending draws.

### Modal navigation and passive overlays

`UiScreenDescriptor` keeps existing screens interactive by default. Set `modal = true`
to push a menu with `ShowScreen`. Only the top menu receives routed input. Closing it
retires its document and restores focus in the parent. Reopening a menu creates a new
handle. Discard events carrying a retired handle.

| Presentation | While a menu is open | After the final dismissal |
| --- | --- | --- |
| `UiOverlayPolicy::None` | Normal screen behavior, subject to modal input ownership | Previous valid capture can resume |
| `UiOverlayPolicy::Persistent` | Remains visible without taking focus | Remains visible |
| `UiOverlayPolicy::GameplayOnly` | A requested HUD stays loaded in `Suspended` state | Same handle becomes visible unless explicitly hidden or unloaded |

Choose an overlay policy only for passive content. Combining a passive overlay and
a modal on one descriptor fails registration. The screen snapshot includes the menu
stack from bottom to top. The live `MenuStack()` span is borrowed until the next
stack change.

- `NavigateBack` pops one menu. Its action binding takes no target. To require a
  deliberate choice, set `dismissOnBack = false` and bind an explicit `CloseScreen`.
- `ReturnToMenu` accepts the id of an open ancestor. It checks the target and all
  dismissal policies before popping anything. If a backend unload fails partway
  through, the remaining stack stays usable and the operation reports the failure.
- Set `UiInputFrameOptions::navigateBackOnEscape` to opt in. Host keyboard capture
  and shortcuts run first. An initial Escape consumes one press including repeats
  and release. With an empty stack, the host or gameplay handles Escape as usual.

In the Sandbox, open Settings, then press F3 to open Controls. Escape returns to
Settings. Return to pause menu closes both children. The Input tab shows the live
stack, and the gameplay hint reappears on resume.

### One-way data binding

Use `UiRuntimeContext::SetBindings` after registering screens. The host owns
the data. Its synchronous reader maps a scope and key to a boolean, signed
32-bit integer, finite double or string. Keep the reader free of UI mutations.
An empty set disconnects the reader. A rejected registration preserves the
previous set. Shutdown releases the reader before unloading documents.

Each `Update` reads each required key at most once before layout. Text bindings
substitute every `{value}` in the format and write literal text to a dedicated
element. Give that element no child controls. Direct writes to bound elements
are rejected. Unchanged values skip text writes until the document is loaded
again. Unloaded screens defer their fields until needed.

Visibility bindings accept a boolean or match a string against `equalsAny`.
The menu stack owns modal screens. A suspended gameplay HUD still counts as
requested until its visibility binding turns false. If a required value is
missing or invalid, the update stops before changing any targets. Backend
failures can occur after partial writes. A failed update blocks rendering until
recovery. Check `LastBindingReport()` for the key, target and operation counts.

SagaRuntime maps schema 2 behavior state into these bindings. Sandbox shares
the background value between Settings and the HUD. Its Input inspector shows
the last update's source reads, text writes and deferred fields.

### Connecting runtime buttons

A schema 2 input label can opt into clicks with \`"activateOnClick": true\`.
The target must be a leaf \`<button>\` with a unique ID in its document. Enable
\`pointer-events: auto\` on the button when the body disables pointer events.
Its action must be a button in the input map. Labels without the flag stay passive.

A visible button screen owns the pointer. Keyboard and controller bindings
continue through the active input contexts. A click contributes a press and
release for that action without simulating its current physical key. A physical
press and click on the same action in one poll produce a single activation.

ArenaRush uses exclusive Menu, Pause and Results contexts below Global.
The HUD has no clickable bindings. Losing focus during play suspends the timer
until Resume. Restart returns to the start menu.

### Reusable rows and project themes

In the Sandbox runtime UI scenario press F6 to open the component examples.
The first column has working Back and Switch theme buttons. The remaining
columns show hover, focus and disabled states. Escape or F6 returns to the
previous screen.

For a schema 2 project, list the shared resources in the UI configuration.

```json
{
  "templates": [{ "path": "@saga/mark.rml" }],
  "stylesheets": [{ "path": "@saga/rows.rcss" }, { "path": "theme.rcss" }]
}
```

Declare the project's theme in the project manifest as an RCSS file. The two
optional `@saga` files ship inside sagapack. They are hashed and copied only
when explicitly requested. The shared mark imports the row styles. A document
in the HUD subdirectory can use it like this.

```xml
<rml>
<head>
  <link type="text/template" href="../@saga/mark.rml"/>
  <link type="text/rcss" href="../theme.rcss"/>
</head>
<body>
  <div class="saga-stat"><template src="saga-mark"/><span id="score"></span></div>
  <div class="saga-stat"><template src="saga-mark"/><span id="time"></span></div>
</body>
</rml>
```

Use `saga-action` for an action button, `saga-setting` for a full row and
`saga-progress` for a progress element. When using only these classes,
link the stylesheet directly and omit the template. ArenaRush and
CoinRushArena supply separate theme files. Each defines the accent, text,
outline, surface, hover, gap, padding and type size with `--row-*` properties.
Repackage a project after changing its theme. Rebuild the managed tool stage
after editing the shared component files.

Custom templates are ordinary project RML files. Declare each as an `rml`
reference in the project and add its relative path to `templates`. Link every
template with `text/template` and every style with `text/rcss`. Paths in links
are relative to the file containing them. Repeated fragments should keep IDs
on their callers. A content slot with a fixed ID may appear once per document.
The packager checks required variable names across the document's linked
styles. Selector matching and computed values remain RmlUi's responsibility.

### Localizing runtime screens

A schema 2 UI set may include a `localization` object in its existing configuration.
The packager includes the catalog in the hashed UI payload. No extra file lookup
is required in the game. Each key names a text leaf as `documentId/elementId`.

```json
{
  "defaultLanguage": "en",
  "messages": {
    "arena-rush.main-menu.document/start-key": {
      "en": "{label}: Start Challenge",
      "tr": "{label}: Başlat"
    },
    "arena-rush.hud.document/hud-active": {
      "en": "{value} active {value:core|cores}",
      "tr": "Etkin çekirdek: {value}"
    }
  }
}
```

Use `{label}` for the current input binding and `{value}` for game state.
Numeric values also support `{value:duration}` for a countdown in minutes and
seconds, rounded up and clamped at zero. The two-form selector uses the first
form for an absolute value of one and the second otherwise. Languages such as
Turkish can keep a single noun form. Parameters stay literal even when they
contain markup or another placeholder. Use a child span for the caption of a
button that also contains a key hint.

Every key needs a translation in the default language. Missing variants use
that default. The packager rejects missing elements, compound targets and
invalid parameters. Runtime projects without a catalog keep their declared
formats. Language tags match exactly. Set `SAGA_UI_LANGUAGE=tr` in the
graphical runtime's environment before launch to try the Turkish ArenaRush
labels. Clear it for the project default.

In the Sandbox `rml_ui` scenario, press F4 or use Language in the View panel.
The scenario reads `Content/UI/messages.json` through its virtual mount and
uses the same `UiTextCatalogView` as the game. Changing language preserves
the menu stack, focused element and session note. This only affects game UI.

### Reading preferences

Use `UiRuntimeContext::SetAccessibility` to set text size, contrast and
reduced motion independently of `UiViewport` and `SetColorScheme`. Settings
apply to open documents and to documents loaded later. Passing the default
preferences restores the authored style. The Sandbox View panel exposes
the same three settings. Its UI scale control still scales the entire canvas.

| Graphical runtime environment | Project style hook |
|---|---|
| `SAGA_UI_TEXT_SCALE=125` or `150` | `saga-text-125` or `saga-text-150` on the body. Other values use the normal size. |
| `SAGA_UI_HIGH_CONTRAST=1` | `saga-high-contrast` |
| `SAGA_UI_REDUCED_MOTION=1` | `saga-reduced-motion` |

Use relative units for text in child elements and allow controls to wrap or
scroll. Style the focused state for both light and dark schemes. The motion
flag lets a project remove nonessential transitions. The engine does not
pause game simulation or automatically cancel project animations.

### Publishing HUD values from C#

A `SagaBehavior` can use `Screen` or `Context.Screen` during its lifecycle and
declared actions. The key identifies state on the current behavior instance.
Declare the same key, behavior and entity in `runtime.ui.json`. Use a string
literal or a compile-time constant so SagaScript can record the typed writes.

```csharp
Screen.Text("challenge.phase", "Running");
Screen.Number("challenge.score", 42);
Screen.Number("challenge.remaining-seconds", 18.5);
Screen.Flag("challenge.ready", true);
Screen.Bar("challenge.energy", 0.42);
```

These calls return whether the existing state port accepted the write. They
also work in headless sessions. The return value says nothing about document
visibility. Use `textBindings` for literal text, integers, doubles and booleans.
A string key can also select a screen through its existing visibility rule.
Use a finite fraction between zero and one for `Bar`. Out-of-range values
return false and leave the last published value intact.

Schema 2 optionally accepts a `progressBindings` array alongside `textBindings`.
For example, ArenaRush uses this entry for the HUD.

```json
{
  "behaviorId": "behavior://arena-rush/game-mode",
  "entityId": "game-mode",
  "stateKey": "challenge.energy",
  "documentId": "arena-rush.hud.document",
  "elementId": "hud-energy"
}
```

Use the UI set's state entity and a unique target. The reader expects a
`Double` state write. The RmlUi adapter maps the fraction to the declared
maximum of a `<progress>` element. An unchanged value skips the backend write.
Check `LastBindingReport().progressWrites` when debugging a HUD. The script
keeps no reference to a document, widget or renderer.

## Events, input capture, and actions

`IUiEventQueue` records bounded UI events in deterministic queue order. Events preserve screen, document, element, focus, and payload context where relevant. The queue does not execute gameplay or scripts by itself.

### Input ownership in a window

SagaRuntime and the Sandbox `rml_ui` scenario call `UiRuntimeContext::RouteInputFrame` once after polling and before resolving gameplay actions. The result is borrowed until the next poll. Pass its `gameplay` frame to action resolution. Keep the original frame for inspection. A window with no UI can still use the original input path.

- Request `desktopOrder` before polling to preserve ties across keyboard, committed UTF-8 text, pointer and controller samples. A missing or incomplete order falls back to stable timestamp order.
- The host reports mouse and keyboard capture independently. The host gets priority over shortcuts, the top modal menu and gameplay. Only the UI copy of an absolute pointer position is mapped to viewport pixels.
- A menu blocks gameplay keys even when a button has focus. OS text input follows an editable field. Switching focus to the debug UI, losing window focus or minimizing the surface suspends game text input.
- The context dispatches screen changes between samples in a poll. A release or auto-repeat cannot start an action in the next screen. When capture interrupts a held gameplay control, the filtered frame marks the release as cancelled. A cancelled release ends the action without completing a tap or firing a pending hold. Losing window focus cancels a drag and discards the poll, including a same-poll regain.
- Set `UiInputFrameOptions::gamepadNavigation` to let the top modal own controllers. SagaRuntime and Sandbox enable it. State-driven ArenaRush prompts and the StarterArena HUD retain gameplay bindings. Their visibility alone does not request capture.
- `hostGamepad` takes precedence over `gamepadShortcut` and menu navigation. Controller connections still reach Input. A held button must be released after capture changes. A displaced stick must return to neutral. Disconnecting a controller clears only that device's state.

### Directional focus and controller hints

A modal's arrow keys, D-pad and left stick move focus according to the controls' positions. Set `tab-index: auto` on focusable elements and use `autofocus` for the initial selection. Navigation skips hidden, disabled and zero-size controls. Enter or the south button activates the selection. Keyboard editing stays with a focused text field. Tab leaves the field. The east button uses the top screen's back policy.

A stick direction engages at 0.60 and rearms at 0.25. Holding a direction does not repeat it. `UiInputFrameResult::gamepadActive` drives menu hints. Connecting a controller or drifting near the centre does not change them. Gameplay prompts continue to use the action map's preferred device and verified display labels.

| Sandbox action | Keyboard | Controller |
| --- | --- | --- |
| Move focus | Arrows or Tab | D-pad or left stick |
| Activate | Enter | South (A) |
| Back | Escape | East (B) |
| Open pause menu from gameplay | Escape or F2 | Start |
| Toggle controls in a menu | F3 | North (Y) |
| Cycle background during gameplay | Space | South (A) |

ArenaRush uses its own action map. Start begins the challenge, West restarts, Select exits and South resumes in the pause context. During gameplay South retains its dash and sprint bindings.

In Sandbox, select **Input** in the Runtime UI panel to inspect ownership and hints. Open Settings and focus the text field, then click a button. Keyboard ownership should change from Text to Menu. Escape returns to the previous menu. Close the menu and press Space to increment the gameplay counter. F2 reopens the menu.

`IUiActionDispatcher` maps UI events to actions such as showing, hiding, or toggling a screen and emitting a named action. `IUiNamedActionHandler` resolves that semantic name to native behavior; `CSharpUiNamedActionHandler` is the controlled adapter into Runtime Scripting. Missing bindings and handlers produce deterministic diagnostics instead of accidentally invoking a similarly named method.

SagaRuntime and the Sandbox `rml_ui` scenario both call `BootstrapRuntimeUi`. Each host owns its own `UiRuntimeContext`. The screen manager owns loaded document handles. Screen-based text updates and bounds queries resolve the current handle, so closing and reopening a menu cannot leave callers holding a retired document. The context updates layout, submits the overlay and unloads screens before backend shutdown.

An explicit list of screens replaces the single startup screen. Preloaded screens load in declaration order. A manual screen loads on demand. If a preload fails, startup reports that screen and releases earlier loads.

Sandbox uses loose content and keeps ImGui diagnostics in the host. A packaged launch supplies verified document ids and exact resource paths. The bootstrapper rejects mixed mounts, duplicate paths and missing allowlist entries for documents or fonts. The runtime file adapter also checks stylesheet reads against that list. The launch host still verifies hashes.

`RuntimeUiSession` connects script state and input labels to the shared context. Version 2 UI sets preload screens hidden and apply the first state snapshot before drawing. ArenaRush uses this path for its main menu, HUD and results. Gameplay input mapping stays in the runtime frame loop.

StarterArena declares one `uiDocuments` screen in its project manifest. SagaPackager validates the RML, RCSS, descriptor, and project-owned font; publishes their content-addressed bytes; and replaces the UI selector only after the complete immutable generation validates. The schema-version-1 `runtime.ui-set` records resource hashes, screen/document identity, prompt binding, tool identity, and an aggregate manifest hash. Runtime launch schema version 2 pins that UI artifact beside scene and input. Headless startup validates the same bytes and hashes without creating an RmlUi context.

The interaction prompt is data-bound rather than sample text embedded in engine core. `RuntimeUiPromptController` combines the input artifact's normalized `displayLabel` with a verified script-state snapshot, producing text such as `[E] Open Door` or `[F] Close Door`. Missing actions, labels, bindings, stale instance tokens, or destroyed state fail closed. The prompt requests no input capture, so an allowed `Interact` event continues to gameplay; focus loss resets capture state.

## UI backend boundary

`IUiBackend` is the vendor-neutral document/render boundary. A null implementation supports focused tests and headless behavior. RmlUi is the current concrete integration.

`RmlUiUiBackend.h` and its implementation live under UI `Private/Backends`. Public UI contracts expose engine-owned types and failure information without RmlUi types, and architecture checks protect that vendor boundary. A private adapter test does not make RmlUi classes part of the installed SagaEngine API.

The UI backend may translate logical documents and input to the vendor. Render owns graphics submission and native graphics lifecycle. Input owns device collection. Scripting owns managed invocation. UI coordinates those ports without taking over their implementations.

The private RmlUi filesystem, system, and render adapters translate vendor geometry, textures, scissor rectangles, and compiled handles into Render-owned overlay submissions. Image textures, font atlases and compiled geometry use generation-safe handles. Resize, minimized frames, partial initialization failure, document failure, and repeated shutdown are bounded and diagnosable. The overlay is submitted after world rendering and before presentation.

## Runtime UI coordinates and scaling

After event polling, sample `IWindow::GetMetrics()` once per frame. Window dimensions use the same units as absolute pointer events. Pixel dimensions describe the swap chain. Check both even when moving between monitors leaves the logical size unchanged. A minimized surface skips GPU submission until a drawable extent returns.

`UiViewport` dimensions, `UiElementBounds`, pointer positions submitted to the UI and overlay clipping use physical pixels. Use `UiViewportMapping::Fit` and `MapPointer` on absolute window coordinates before hit testing. Preserve wheel deltas and relative input. Points outside a letterboxed preview must stay outside. A 1280 by 720 window backed by 1920 by 1080 pixels maps its center to (960, 540) regardless of player zoom.

`UiScalePolicy` defaults to native density. Fixed mode keeps a base density of one. Width, height, shortest-side and fit modes compare the drawable with a reference resolution (default 1920 by 1080). Fit uses the smaller ratio. These modes clamp the base between the configured minimum and maximum before applying user zoom. The final density is bounded to 0.125 through 16. Density affects authored `dp` lengths, including text. Authored `px` stays physical. Only the preview projection may rescale the completed game overlay.

In SagaSandbox, open `rml_ui` and use the diagnostics panel to preview resolution, DPI, scale mode and player zoom. The safe inset is a visual guide. Element outlines show the current menu's visible controls. Check the mapped pointer, hover, focus and draw counters while switching between Settings and Resume. Reset preview restores live metrics. ImGui retains the host display size and framebuffer scale throughout.

## Audio event path

The Audio public surface includes `AudioEngine`, `AudioEvent`, `AudioEventMapper`, `AudioQueue`, filters, shared audio types, and `IAudioBackend`.

An audio event is semantic intent: play, stop, update, or another declared operation against an audio identity. The mapper converts domain/event identity into backend-ready work. The queue decouples producers from backend processing and provides a location for ordering and capacity policy. Filters shape which events proceed without mutating their source owner.

`IAudioBackend` owns the narrow interaction with the selected audio implementation. `AudioEngine` coordinates the event path and backend lifetime; it should not expose vendor objects to gameplay callers. Asset decoding, resource streaming, and package identity remain Assets/Resources responsibilities even when Audio consumes their results.

### Sound banks in Play and exported games

A project's `audioBanks` are compiled by `sagapack compile-content` into one
`runtime.audio-set` artifact (`audio.banks`): every bank and clip is copied
into a content-addressed generation and listed with its hash. The launch
manifest names it as `audioSet` when the project has banks. The runtime checks
each file against its hash before the first frame and refuses a changed clip.

The runtime's sound session owns one `AudioEngine`. It loads the banks, puts
the listener on the primary camera every frame and moves spatial sounds with
the object that played them. Scripts reach it through `ISagaScriptSoundPort`
(`Play`, `Stop`, `IsPlaying`), guarded by the `World.Audio.Play` capability.
A headless run uses no device. Tests render the same session offline.

## Threading and lifetime

UI resources and backend document handles have explicit screen-manager lifetime. Callbacks must not retain a screen, script instance, or UI element after unload without an owning handle protocol. Event queues should be drained at a defined point so the same event is not dispatched twice.

Audio queues need bounded capacity and observable rejection/backpressure. Shutdown stops new submissions, drains or cancels according to policy, releases voices/resources, and destroys the backend last. A queued event is not proof that a sound played or reached an output device.

## Capability limits

Current UI tests establish logical resource resolution, screen transitions, event ordering, capture behavior, action routing, named C# invocation, and null/RmlUi failure boundaries. They do not prove accessibility completeness, localization, arbitrary RmlUi document compatibility, a finished game UI, or a stable UI extension SDK.

Current Audio code and Sandbox scenarios establish engine/event/backend foundations. They do not prove platform-wide device coverage, spatial-audio fidelity, streaming codecs, mixing quality, or production audio tooling. Manual audible output requires device/environment evidence distinct from a queue or backend unit result.
