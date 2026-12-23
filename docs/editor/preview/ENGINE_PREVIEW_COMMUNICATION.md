# Engine Preview Communication

This document describes how the Electron editor communicates with the
Emscripten NovelTea engine preview, and what to change when adding new preview
commands or runtime events.

## Overview

The editor embeds the Web-only build of `apps/editor_preview` in an iframe. It does not
embed or reparent the native SDL window.

There are two Emscripten HTML hosts:

- `web/shell.html`: normal web sandbox/game shell. This remains the general web
  loading path and may expose normal runtime/demo boot options.
- `web/widget.html`: editor-only preview widget shell. This is used by
  `editor/scripts/build-engine-preview.mjs` through `NOVELTEA_WEB_SHELL_FILE`.
  It is intentionally narrow: canvas, MessageChannel handshake, resize, and
  typed preview-document application. It should not load default game/runtime UI
  or expose the full runtime demo toolbar.

There are two communication layers:

- Electron IPC: used for privileged preview setup and editor-tooling helper calls. Preview-session
  creation/reload is guarded by the owning editor-frame boundary and the current opaque
  `projectSessionId`; main derives the Project manifest from that session rather than accepting a
  renderer-selected Project root.
- MessageChannel: used for live editor-to-engine commands and engine-to-editor
  events.

Editor-owned keyboard shortcuts use Electron's
`webContents.before-input-event` adapter (`docs/editor/HOTKEYS.md`) rather than
the preview MessageChannel. The main process classifies the actual focused
child frame via `classifyPreviewShortcutFrame` (`edit`, `interactive`,
`passive-preview`, or `unrelated`) using the authenticated session origin/token
and the `previewShortcuts` query parameter synchronized over
`set-preview-shortcut-mode`:

- **`interactive`** (Play, Layout, Dialogue, Scene, Preview mode, Settings
  viewport demo): main returns immediately so runtime **Input Actions**,
  `StageController`s, and RmlUi controls retain 100% keyboard ownership.
- **`edit`** (Stage, Composition, Room Edit): main intercepts bound `window.*`
  and modifier/function-key renderer commands and forwards semantic
  `EditorHotkeyId` values over typed preload IPC, while unmodified keys stay
  with the viewport input owner so RMB+`WASD/QE` Fly and `Space` pan precede
  tool shortcuts.
- **`passive-preview`** (visual-only Character, Material, Typography, and Model
  Asset Inspector canvases): main intercepts bound `window.*` and modifier
  `global`/`workbench` shortcuts without leaking unmodified keys or
  `viewport.*` commands.

Effective `viewport.*` bindings are synced in
`StageViewportEditConfig.viewportShortcuts` so both `<StageViewportInputSurface>`
(`hostInput: true`) and `web/widget.html` (`!hostInput`) match user overrides
identically.

Zustand remains the authoritative editor-side state. The engine owns runtime
state needed for rendering and hit testing.

Runtime debug snapshots are derived from the host-retained coherent `RuntimePublication`, not from a
RuntimeUI state lookup. They include the publication and presentation revisions, published
observation count, desired actor/interactable/prop/environment/Layout/audio counts, and the
publication's checkpoint observation. `gameplayPaused` comes from the publication's typed gameplay
view and represents semantic gameplay pause only; it is not iframe visibility, editor preview
suspension, audio-device pause, or a modal-layout heuristic. These fields are validated at the shared
preview-protocol boundary.

## Workbench Preview Lifetime

The Play editor is registered as a persistent workbench editor with a
`dedicated-while-open` preview. Its editor subtree, iframe, MessageChannel, and
runtime are owned by the stable workbench host layer rather than by the current
tab group. Moving or edge-docking the tab changes only measured placement and
explicit group location; it must not recreate the iframe or reload the preview
session.

Inactive Play hosts remain mounted but hidden, inert, and presentation-paused.
Closing the tab, closing or switching the project, or resetting the workbench
still tears the host down. Built-in derived entity editors remain active-only,
but each open tab retains one lazily created `dedicated-while-open` iframe in the
stable workbench preview layer. Switching tabs, moving between groups, and edge
docking remount the editor as needed without recreating that iframe. Explicit
`pooled-per-tab-group` previews remain supported for semantic host reuse; the
group is a logical pool key while the physical iframe remains workbench-owned.
The full lifecycle and placement contract is documented in
`docs/editor/workbench/PERSISTENT_EDITOR_HOSTS.md`.

A newly claimed lease must wait for that iframe's `ready` event before
sending its mode or typed document/environment payload. A warm host retains its
ready state while inactive, so returning to a tab does not introduce another
startup wait.

Play treats each native `ready` event as a bootstrap generation. The editor publishes its controls
context during the React layout phase, but the Play owner still queues a ready generation until a
ready controls context exists. It loads the current compiled runtime project first and requests a
debug snapshot only after that load succeeds. A missing or runtime-blocked project therefore reports
its actual compiler diagnostics instead of issuing a misleading snapshot request against an
unloaded runtime. Initial connection is not treated as a visibility reactivation; refresh-on-visible
commands run only after a host has actually transitioned from hidden to visible.

Runtime compilation uses a clone with editor-only state reset. Diagnostics under `/editor/**` remain
authoring diagnostics, but they do not prevent Play or runtime-package publication, consistent with
the validation-boundary matrix. Runtime-owned content errors continue to block normally.

Dedicated derived hosts also retain the identity of their last successfully committed preview
content. Editor remount is not itself a replay boundary: when the rebuilt desired document has the
same identity, reclaim reveals the existing frame without another document load, focused apply, or
asset-staging pass. A changed desired revision or an actual iframe/transport replacement remains a
replay boundary.

Focused apply sequence ownership is host-scoped rather than editor-scoped. Every lease obtains its
next sequence from its host, so reconnect and reclaim remain strictly monotonic against the native
presenter even though each editor mount owns a separate freshness coordinator.

A claimed derived-preview host remains browser-visible while its first focused candidate is being
prepared, but is rendered transparent and rejects pointer input until publication. Do not hide that
iframe with CSS `visibility: hidden`: Chromium suspends its animation-frame loop, which prevents Web
native owner-thread asset finalization from advancing and deadlocks the first candidate before
`focused-document-applied`. During this unpublished interval the activity contract is
`active=true, visible=false`; active hosts retain their configured frame cadence so preparation can
complete. Successful publication changes the host to opaque and interactive. A rejected new-root
candidate remains transparent.

When a dedicated derived host becomes inactive, the editor releases its lease and sends
`set-preview-activity(active=false, visible=false)`. The Web shell pauses the Emscripten main loop,
so the retained iframe performs no native simulation, asset pumping, or rendering. MessageChannel
delivery and the browsing context remain available for later reclaim. The host remains offscreen at
its last measured dimensions rather than collapsing to zero; otherwise the widget would publish a
real `1x1` resize and replace the retained bgfx/RmlUi presentation surface. Reactivation resumes on
the next animation frame and force-reapplies the current surface tuple even when its dimensions did
not change, keeping RmlUi centering and native pointer transforms synchronized with the restored
on-screen iframe. This is distinct from `active=true, visible=false`, which is reserved for candidate
preparation and must continue ticking.

Focused Layout pointer events are dispatched through the committed focused Lua environment rather
than through a running game session. Gameplay-owned Layout callbacks receive the restricted
`GameplayLayoutEvent` capability profile used during focused realization. Preview-local Layout State
commits and clears are consumed by the focused semantic Mount, including Room-overlay Mounts in
focused Room preview. Other gameplay-state inputs and shell commands remain passive or blocked.

## Electron IPC

The renderer asks the Electron main process for a preview session through the
typed preload API:

```ts
window.noveltea.getEnginePreviewSession();
window.noveltea.reloadEnginePreview();
window.noveltea.openProject(projectPath);
window.noveltea.validateProject(project);
window.noveltea.listPlaybackTests(project);
window.noveltea.runPlaybackTest(project, testId);
window.noveltea.exportPackage(project, outputPath, options);
```

The main process starts a loopback-only HTTP server bound to `127.0.0.1` on an
OS-assigned port. In development it serves:

```text
build/web-editor-preview/apps/editor_preview
```

The main process returns:

```ts
interface EnginePreviewSession {
  url: string;
  origin: string;
  sessionToken: string;
}
```

The token is included in the iframe URL. The renderer does not receive generic
IPC, filesystem access, or arbitrary server controls.

Project load, import, validation, playback, raw entity edits, and package
export are handled by the bundled standalone `noveltea` executable through its private native bridge. The
Electron main process spawns the helper with JSON on stdin and returns the
helper's JSON response through typed preload IPC. This keeps Electron and Node dependencies out of
the backend-neutral runtime modules; the helper uses the explicit engine/content protocol boundary.

## MessageChannel Handshake

`web/widget.html` reads `sessionToken` from the iframe URL and sends a bootstrap
hello to the parent window:

```ts
{
  type: 'noveltea-preview-hello',
  version: 1,
  sessionToken
}
```

The React editor validates:

- `event.source === iframe.contentWindow`
- `event.origin === session.origin`
- protocol version
- session token

After validation, React creates a `MessageChannel`, transfers one port to the
iframe, and keeps the other. All live communication after that uses the
dedicated port.

The initial hello may use `'*'` as the bootstrap target origin because the
iframe does not know the Electron parent origin. The editor must continue to
validate source, origin, version, and token before accepting it. After the
preview origin is known, do not use wildcard origins for further messages.

## Editor And Engine Flow

The renderer sends typed runtime, document-preview, activity, resize, audio, and profiler commands
over the dedicated `MessagePort`. `web/widget.html` validates and translates each command to a
narrow export owned by `apps/editor_preview`. Engine events return over the same port and update the
relevant editor store or preview session. No sandbox demo state participates in this protocol.

## Important Files

- Protocol types and validators:
  - `editor/src/shared/preview-protocol.ts`
- React MessageChannel controller:
  - `editor/src/renderer/hooks/use-engine-preview.ts`
- Preview manager/session policy:
  - `editor/src/renderer/preview/preview-types.ts`
  - `editor/src/renderer/preview/preview-manager.ts`
  - `editor/src/renderer/preview/preview-manager-store.ts`
- Preview iframe component:
  - `editor/src/renderer/components/engine-preview.tsx`
- Editor state:
  - `editor/src/renderer/stores/workspace-store.ts`
- Electron preview server:
  - `editor/src/main/engine-preview-server.ts`
- Typed Electron API:
  - `editor/src/shared/electron-api.ts`
  - `editor/src/shared/ipc-channels.ts`
  - `editor/src/preload.ts`
- Editor helper service and native CLI boundary:
  - `editor/src/main/services/editor-tool-service.ts`
  - `editor/src/shared/noveltea-cli-subprocess.ts`
  - `tools/editor_tool/tooling_native.cpp`
- Emscripten normal web shell:
  - `web/shell.html`
- Emscripten editor preview widget shell:
  - `web/widget.html`
- C++ preview event bridge:
  - `engine/include/noveltea/preview_bridge.hpp`
  - `engine/src/preview/preview_bridge.cpp`
- C exports used by JavaScript:
  - `apps/editor_preview/editor_preview_app.cpp`
- Emscripten exported symbols:
  - `apps/editor_preview/CMakeLists.txt`

## Current Protocol

Editor to preview:

- `play`
- `stop`
- `runtime-reset`
- `runtime-load-compiled-project`
- `runtime-install-prepared-video`
- `runtime-install-placeholder-video`
- `runtime-start`
- `runtime-stop`
- `runtime-step`
- `runtime-continue`
- `runtime-fast-forward-to-input`
- `runtime-dialogue-choice`
- `runtime-scene-choice`
- `runtime-navigate`
- `runtime-select-subjects`
- `runtime-primary-activate`
- `runtime-open-verb-menu`
- `runtime-clear-subject-selection`
- `runtime-run-interaction`
- `runtime-request-debug-snapshot`
- `devtools-request-snapshot`
- `devtools-clear-console`
- `devtools-clear-trace`
- `runtime-request-asset-profiler`
- `runtime-set-variable`
- `runtime-reset-variable`
- `runtime-give-object`
- `runtime-remove-inventory-object`
- `runtime-teleport-room`
- `runtime-create-instance`
- `runtime-replace-instance-configuration`
- `runtime-clear-instance-configuration`
- `runtime-destroy-instance`
- `runtime-retarget-room-exit`
- `load-preview-document`
- `update-preview-document`
- `set-preview-mode`
- `request-preview-state`
- `set-engine-settings`
- `set-preview-activity`
- `set-preview-wheel-routing`
- `request-preview-snapshot`

`runtime-navigate` carries the exact current `exitId`, not a direction ordinal. Runtime debug
snapshots expose each available navigation input as `{ exitId, direction, label, enabled }`. The
preview validates that the identified exit still belongs to the active Room and is enabled before
submitting `NavigateRoomInput`; direction remains presentation metadata only.

`runtime-dialogue-choice` and `runtime-scene-choice` carry exact semantic IDs (`edgeId` and
`optionId`). Runtime debug snapshots publish these choices as `{ kind, id, label, enabled }`; no
index-based preview or recorder path is retained.

`runtime-primary-activate` and `runtime-open-verb-menu` each carry one exact semantic subject. They
remain distinct through the TypeScript protocol, web bridge, C export, preview controller, and Runtime
Session. Primary Activate may execute one unique immediately-complete primary Verb Offer; absent or
ambiguous primary behavior opens the ordinary menu. Open Verb Menu only opens that menu and never
auto-selects a primary Offer. Debug snapshots publish the complete resolved `verbOffers` set plus
`verbMenuOpen`; menu `actions` are populated only while the menu is open.

`runtime-run-interaction` remains the direct complete-command surface and carries exact named
`bindings`. It does not require a discoverable Offer and is intentionally independent from
subject-first discovery.

The Play inspector's Interaction resolver panel consumes this existing debug snapshot rather than
introducing a second preview protocol. For the currently selected subject it explains authored Offer
candidates and compares them with the native snapshot's resolved `verbOffers`, which is authoritative
for the concrete running state. For complete selected commands it explains selector-containment
tiers, priorities, known Guard outcomes from snapshot variables, ambiguity, shadowing, and fallback.
Lua predicates and runtime facts not represented in the debug snapshot remain visibly conditional;
the tooling never fabricates a result merely to make the explanation complete. Runtime-created
subjects can still be analyzed by the exact family and identity already present in the snapshot.

Runtime Gameplay Instance tooling uses the same semantic gateway as authored Lua. Create messages
identify `instanceKind`, a kind-specific source kind, and a stable source ID: Interactable creation
requires `definition` plus an Interactable Definition ID, while Room and Character creation use
`archetype`, `compiled`, or `effective`. Configuration replacement for every Instance kind remains
the explicit `archetype`, `compiled`, or `effective` structural operation. Clear, destroy, and
Room-exit retarget commands address exact typed identities. Successful commands settle the Runtime
Session before the preview publishes the result; failed validation leaves the prior session world
unchanged.

The Play preview loads the normal title screen. Starting the preview runtime is routed through the
runtime shell's `StartGameShellCommand`, which starts gameplay, hides the modal title Layout, and
shows the Game HUD as one operation. Native preview commands report success only for `Handled`
runtime input; `Unhandled` is a rejected command rather than a successful no-op.

### Ephemeral Preview Player V1

Play's Player Profile control is available when the widget advertises
`preview-player-v1`. The preview host never binds a player's durable Profile
storage or external save slots. A successful compiled-project load starts with
default Profile progression and Runtime User Settings, plus fresh in-memory save
slots. Runtime session replacements within that loaded game (such as gameplay
reset, save restoration, or rollback) preserve accepted Profile progression and
settings. A failed candidate load preserves the previous committed state.

The MessageChannel connection carries a fresh `previewPlayerLeaseId` UUID.
`preview-player-handle` obtains a `preview-player-handle-result` containing that
lease ID, the transport generation, and the native session and backend
generations. Every `preview-player-request` carries that exact handle, an
operation, a request ID, and version 1. The widget rejects an obsolete lease or
transport generation before calling the native export. It forwards the original
session/backend generations (never substituted with the latest values) in the
strict `noveltea.editor.preview-player-request` version 1 JSON envelope. Native
admission rejects retired session/backend generations without mutation.

Operations:

- `preview.profile.seed`: atomically merges the supplied unlocks, typed properties,
  and seen targets using the same seed decoder and native semantic validation as
  headless playback. Scene Choice targets are
  `{kind:"scene-choice",recordId,stepId,optionId}`.
- `preview.profile.reset`: reloads the compiled project at the title, replacing
  progression, settings, rollback history, and preview save slots with defaults.
- `preview.settings.setVoiceLocale`: sets a supported text or declared audio-only
  locale, or `null` to follow the text locale, through the runtime preference path.
- `preview.rollback.inspect`: reads effective capture enablement, current backward
  and forward availability/depth, retained bytes, and configured memory budget.
  Depth is zero when traversal in that direction is unavailable.
- `preview.rollback.setEnabled`: changes only preview-session capture, respecting
  the Project's authored policy. Disabling clears retained history. The result
  contains the same inspection fields as inspect.

The native `noveltea.editor.preview-player-response` version 1 envelope contains
the post-operation session/backend generations, `ok`, diagnostics, and a typed
result on success (empty for non-inspection operations). The widget returns it
as `preview-player-result`, echoing the request handle and request ID. The
editor rejects mismatched or malformed replies and cancels pending player
requests on transport/runtime replacement. Only a successful Profile Reset
may return a strictly newer native handle; the editor reinspects using that
handle. Profile operations do not enter CommandBus or modify authored sources.

Focus moving between the embedded game canvas and editor-owned inspector controls does not suspend
the preview host. Preview suspension is controlled explicitly through `set-preview-activity`; SDL
focus loss inside the embedded widget is not equivalent to a standalone player losing platform
focus. Standalone runtime hosts retain the normal focus-loss suspension behavior.

Preview to editor:

- `ready`
- `capabilities`
- `command-result`
- `preview-state`
- `preview-snapshot`
- `runtime-debug-snapshot`
- `devtools-snapshot`
- `devtools-console-delta`
- `devtools-trace-delta`
- `runtime-asset-profiler`
- `runtime-debug-event`
- `runtime-fast-forward-result`
- `preview-diagnostic`
- `preview-object-selected`
- `preview-object-hovered`
- `preview-interacted`
- `preview-wheel`
- `fps-counter`
- `object-clicked`
- `runtime-error`

Coordinates are normalized from `0` to `1`, independent of canvas pixel size.

The widget also publishes `runtime-debug-snapshot` without a request ID whenever the active,
visible runtime's semantic debugger state changes. The comparison covers current entity/Room,
runtime mode, waiting and available-input state, variables, inventory, selection, diagnostics, and
Dialogue presentation state. `dialoguePresentation` contains the current Stage Slots (including
speaker-sync/speaking state and resolved Character presentation) and Media Slots;
publication-only revision churn does not produce debugger traffic. Checkpoint/save observation state
also participates in this semantic comparison so editor checkpoint readiness changes are published
without a separate polling path. Replay-distance play time is quantized to whole-second buckets only
for change detection; the emitted snapshot retains the exact engine-reported millisecond value. This
keeps barrier/readiness/failure transitions on the normal preview polling cadence without turning
continuously advancing play time into 10 Hz editor traffic. The publication summary also
contains `gameplayInstances`, a stable list of live Room, Character, and Interactable identities with
declared/runtime ownership and provenance (`declared`, `archetype`, `compiled-definition`, or
`clone`) plus optional source metadata. This lets editor tooling inspect runtime-created identities
without treating renderer occurrences as gameplay authority. Explicit `runtime-request-debug-snapshot`
remains available for initial synchronization and manual refresh.

### Shared Devtools Snapshot transport

The optimized `web-editor-preview` build enables `NOVELTEA_ENABLE_DEVTOOLS` even though it does not
compile Dear ImGui. At startup the widget asks the native engine for its versioned devtools
capabilities instead of hard-coding them in JavaScript. The current capability set contributed by
the devtools layer is `devtools-snapshot-v1`, `rmlui-debugger-v1`, `devtools-console-v1`,
`devtools-trace-v1`, `devtools-debug-report-v1`, `runtime-debug-snapshot-v1`, `runtime-debug-mutations-v1`, and
`runtime-fast-forward-v1`; later debugger features add their own independently versioned
capabilities.

`devtools-request-snapshot` calls the narrow `noveltea_devtools_snapshot()` export and emits
`devtools-snapshot` with the same request ID. Alongside host/input/RmlUi/stage/tooling/runtime state,
the payload includes `rmluiDebugger` with availability, visibility, and the exact currently selected
RmlUi context name. RmlUi context observations include their NovelTea lifecycle identity,
plane/clock/input/owner/scale-domain values, resolved context/raster metrics, recent input
processing/consumption, and hover/focus element identity with owning document ID. Runtime fields are
not copied to the root or re-encoded into a second gameplay-debugger DTO. Existing consumers may
continue using `runtime-debug-snapshot` directly. Play requests both contracts when supported: the
narrow runtime snapshot remains authoritative for runtime-only tooling, while the broader snapshot
drives the Input Routing, RmlUi State, and Stage inspector sections. The current V1 Stage
snapshot contains mounted node occurrences, authored record/path identities, restorable mount
keys with their owners and composition-instance paths, parent occurrences, attachment kinds,
active camera outputs with their viewport and Render Surface identities, and evaluated
column-major world matrices per camera. The geometric pointer hit includes local and world
positions, ray distance for World picking, UV and surface normal where available. The Room
hotspot observations remain in the Stage payload for semantic target and cursor inspection.
The canonical host payload also requires `gpu`, `videoHardware`, and `videoOccurrences`; they are
preserved in debug reports and available to editor tooling without scraping native logs. Rendering
acceleration is distinct from hardware video decoding; availability, confirmed current-world
backend use, and software-fallback reasons follow
`docs/runtime/DEVELOPER_DEBUGGING.md`. The replaced host shape without these fields is rejected
under the current development V1 contract.

When `rmlui-debugger-v1` is advertised, Play tooling controls the engine-owned built-in RmlUi
Debugger through `devtools-set-rmlui-debugger { visible, context }`. The widget calls the narrow
`noveltea_devtools_set_rmlui_debugger()` export, rejects unknown context names, emits a fresh
`devtools-snapshot` on success, and then acknowledges the command. React does not reproduce the
Debugger's DOM/style/data-model inspector; it only exposes visibility and inspected-context controls
for the native RmlUi Debugger hosted by the runtime. Hiding it detaches the upstream inspection hook
while retaining the selected context name, so outline rendering cannot remain active behind a
`visible=false` snapshot.

The structured Console is a separate cursor-based data plane rather than another snapshot section.
The engine retains roughly the latest 1000 Console records with monotonically increasing sequence
IDs, a debugger-global sequence shared with Trace for cross-stream correlation, frame identity,
severity, category, optional Lua source/line, and the host/runtime generation that produced each
record. Host/runtime generation transitions are retained records themselves, so reset/reload
boundaries remain visible instead of clearing history. `noveltea_devtools_console_delta(afterSequence)` returns
records newer than the cursor plus `earliestRetainedSequence`, `latestSequence`, `historyGap`, and
`lostRecordCount`. Sequence and generation IDs cross the JavaScript boundary as canonical unsigned
decimal strings so 64-bit values are not truncated by JavaScript numbers. Console strings are made
valid UTF-8 at the engine boundary; invalid Lua bytes are represented as `\\xNN`, keeping Console
polling and debug-report JSON transport safe under the no-exceptions build. Candidate project-runtime
logs are buffered until replacement outcome is known: committed bootstrap logs are published only
after the new runtime generation is active, while failed-candidate logs use `lua-candidate` without a
runtime generation and therefore cannot masquerade as output from the still-running session.

While Play is active and visible, `web/widget.html` persists the last accepted Console sequence and
polls this delta surface independently from snapshot fingerprinting. Non-empty deltas or explicit
retention gaps are pushed as `devtools-console-delta`. Semantic debugger mutation activity is
published into the engine Console before this transport step; the editor does not maintain a
parallel mutation-history feed. Accepted and rejected mutations therefore appear consistently in
editor, native, and exported-report Console views, with variable old/new values and rejection reasons
when available. Preview-protocol acknowledgements and snapshot churn remain excluded.
`devtools-clear-console` calls the narrow native clear export, clears
retained engine history without resetting the monotonic sequence, and advances the widget cursor to
the returned latest sequence so cleared records cannot reappear on the next poll.

Pointer routing uses a second cursor-based developer data plane, the engine-owned Trace. Its bounded
records carry monotonic per-stream sequence IDs, debugger-global sequence IDs, and host/runtime
generations and correlate one logical pointer
event across host/reference projection, RmlUi processing and consumption, governing Layout admission,
gameplay admission/block reason, and world Hotspot evaluation. Mouse/touch motion with unchanged
semantic routing state is coalesced into one retained record with repetition, first/current local and
global sequence identity, and first/last-frame
metadata while the latest coordinates continue to update. Mouse-button and wheel events remain
explicit, so alternating button/wheel outcomes cannot disappear into motion coalescing.
Host/runtime-generation transitions and debugger-originated mutations are distinct Trace record
kinds. Debugger mutations additionally carry a structured source frontend and semantic operation so
editor tooling cannot be confused with natural gameplay input.

The Devtools Snapshot owns the complementary current-state view: projected pointer/admission state,
cheap public RmlUi context metrics and hover/focus identity including computed `pointer-events`, and
canonical world Hotspot observations including eligibility, target availability/identity,
cursor/highlight intent, hit/hover/press, capture state, and prepared hit-target metadata. Prepared
metadata includes whether the Hotspot reached the canonical hit-target set, its hit-test and authored
input order, shape kind/shape coordinates, and owner-space hit bounds. This current state continues
changing even when repeated pointer motion coalesces into an existing Trace record.

Trace attribution is event-scoped. RmlUi hover/focus ownership is attached only when the host routed
that logical event through RmlUi, so an event consumed earlier by developer UI cannot inherit the
previous event's `recentEventProcessed`/`recentEventConsumed` context. World evaluation similarly
reports only geometry/hit work actually performed for that event; merely receiving an inadmissible or
cancelled pointer event is not itself a hit-test.
The spatial routing observation records the admitted Stage pick and the candidate LayoutSurface
document before dispatch, the documents actually dispatched in event order, and whether the
panel consumed the event. A candidate is not necessarily a dispatched document (for example,
another pointer may own capture). Motion over
the same occurrence and region coalesces while retaining the latest complete intersection.

`noveltea_devtools_trace_delta(afterSequence)` returns newer retained records plus
`earliestRetainedSequence`, `latestSequence`, `historyGap`, and `lostRecordCount`; sequence and
generation IDs remain canonical unsigned-decimal strings across JavaScript. While Play is active and
visible, the widget polls this stream independently and emits `devtools-trace-delta`. The editor's
Play-only Trace pane filters the retained stream, may freeze/autoscroll its local view while capture
continues, reports lost history, and clears both local and native history through
`devtools-clear-trace`. Native ImGui renders the same engine Trace instead of maintaining another
instrumentation log.

When `devtools-debug-report-v1` is advertised, Play Inspector exposes one **Export Debug Report**
action. `devtools-request-debug-report` invokes `noveltea_devtools_debug_report()` and returns one
`devtools-debug-report` payload before the matching command acknowledgement. The report is encoded
directly from the typed engine-owned debugger data plane and contains Format V1 metadata,
engine version/build configuration/target/host/renderer identity, advertised capabilities, the current Devtools Snapshot,
current runtime diagnostics, the public RmlUi context/debugger summary, and retained Console/Trace
delta envelopes captured from sequence `0`. The Console and Trace envelopes deliberately retain
`earliestRetainedSequence`, `latestSequence`, `historyGap`, and `lostRecordCount`, so an exported bug
report states when older history has already been evicted instead of implying complete history.
Generation and sequence IDs keep their existing canonical decimal-string wire representation. The
editor downloads the received object as timestamped JSON; it does not reconstruct the artifact from
React panels, rendered text, or local Console/Trace stores.

When developer instrumentation is compiled out, the native devtools capability/snapshot/debugger
and debug-report exports are not exposed, the Console and Trace delta/clear exports are likewise absent, these
devtools capabilities are not advertised, and this transport is unavailable.
Ordinary diagnostics and runtime logging remain independent of the developer-only boundary.
See `docs/runtime/DEVELOPER_DEBUGGING.md` for the complete host capability matrix, native shortcut
behavior, and the Rooms & Interactions pointer-routing acceptance workflow built on this transport.

`set-engine-settings` applies live host configuration to an already-running preview. Its optional
settings are `showFpsCounter`, `fpsCap`, `rmluiRasterSnap`, and `assetMemoryPolicy`. Raster snapping
accepts `all`, `geometry`, `text`, or `none`; changing it updates the existing RmlUi render interfaces
without rebuilding or reloading the preview iframe. `assetMemoryPolicy` carries the already-resolved
simulation target, preset marker, prepared-CPU/GPU/audio/temporary byte limits, and Warm-prefetch
percentage. Project policy IDs never cross this boundary.

The asset-memory setting is owned by the Play simulator rather than the generic focused-preview
preferences. Applying it reconfigures the existing residency manager on its owner thread and does not
invalidate current gameplay state or prediction generations. New admissions use the new policy
immediately; already-running preparation may finish and final speculative residency is evaluated
against the current policy. The other settings remain editor preferences and none of these settings
modify exported player defaults.

### Asset profiler transport

Editor preview builds compiled with `NOVELTEA_ENABLE_EDITOR_ASSET_PROFILER=1` advertise
`asset-profiler-v1`. The capability is omitted unless both native exports exist. Ordinary Web/player
builds therefore expose neither profiler commands nor a misleading empty profiler state.

The editor requests either a complete owning snapshot or a sequence-based delta:

```ts
type AssetProfilerRequest =
  | {
      version: 1;
      type: 'runtime-request-asset-profiler';
      requestId: string;
      mode: 'full';
    }
  | {
      version: 1;
      type: 'runtime-request-asset-profiler';
      requestId: string;
      mode: 'delta';
      sessionId: string;
      afterSequence: string;
    };
```

Delta cursors are canonical unsigned-decimal strings. Full requests forbid cursor fields. Successful
requests emit `runtime-asset-profiler` with the same `requestId`, followed by the normal successful
`command-result`. Native unavailable/session/cursor/validation failures use only the failed
`command-result` path and emit a preview diagnostic; they do not emit a partial profiler payload.

The widget calls only the two narrow native exports
`noveltea_asset_profiler_snapshot()` and `noveltea_asset_profiler_delta(session, sequence)`. It parses
their typed `{ok,payload|error}` JSON envelope, verifies the current full/delta outer shape, and then
posts the owning payload. The shared renderer protocol performs the exact recursive
validation before data can reach editor profiler state. All `uint64_t` values remain decimal strings
through this boundary, including values larger than JavaScript's safe-integer range. The complete
wire DTO and retained-event rules are documented in `ASSET_PROFILER_HANDOFF.md`.

Prefetch-generation changes include the runtime planner's exact normalized `predictionPlan` for that
generation. The renderer displays this live plan as received; it does not recompute prediction from
the Project. Static authoring inspection instead projects the generated Compiled Project Flow
Prediction Index and treats Condition branches as potential alternatives rather than live results.
Both surfaces are derived/read-only and remain separate from focused-preview mandatory asset
collection.

Authored supplemental prefetch intent is stored in Project source and compiled into the same Flow
Prediction Index. Static tooling may show the lowered attachment/target beside the derived slice, but
only the authored hint is editable. During Play, authored paths are visible through
`supplementalHintId` on runtime prediction provenance; the renderer must not independently expand the
hint or issue eager asset requests.

Opaque-miss guidance follows the same authority boundary. The runtime/profiler side correlates a
Demand miss with an unambiguous opaque frontier from the active prediction generation and sends that
semantic attachment point over the profiler protocol. The editor may match the point against the
current compiler-generated static projection and, when the missed request safely resolves to a
supported authored target, offer `Add prefetch hint here`. Activating that control is an explicit
author command using the ordinary persisted supplemental-hint model. No miss automatically changes
Project data, and the renderer does not run a second predictor to infer where the miss originated.

The renderer controller owns request cadence and permits only one profiler request in flight. Opening
or revealing Asset Performance requests a full snapshot when no cursor exists, then polls deltas from
the last accepted sequence. Hiding the panel stops polling but leaves the engine session intact.
Responses are accepted only when their preview instance, request ID, session, and sequence are still
current. A session change, stale cursor failure, or `historyGap` discards derived editor history and
requests a replacement full snapshot. Preview replacement, project closure, and host teardown cancel
the controller and clear the store so a late iframe response cannot repopulate a new session.

Authored Layout preview display configuration is part of the atomic `load-preview-document` or
`update-preview-document` command. The `environment` field is a sibling of `document`, not metadata
inside the authored Layout record. It carries the effective profile name and native resolution, the
authored Layout scale policy, and the current project reference resolution, world-raster policy, bar
color, and accessibility policy. The widget forwards the document kind, document data, and
environment to the native typed decoder. The engine uses the effective profile native resolution as
the authored preview presentation reference, retains the project display and accessibility policy
from the same environment, and transactionally commits presentation and RuntimeUI context metrics
before `LayoutRealizer` loads the document in its resolved `LayoutScaleDomain`. Layout loads without
the complete environment are rejected; non-Layout previews must not carry it.

There is no separate display-profile command. Project/custom profile controls are editor-owned and
affect an authored Layout only by rebuilding the environment sent with that Layout load or update.
The command succeeds only after the environment and document have been accepted together.

The authored environment is temporary to the Layout preview. The engine snapshots the prior
presentation and runtime user scales before the first authored load, reuses that baseline across
authored updates, and restores it transactionally before a non-Layout preview document is loaded.

Custom profile controls remain editor-owned inputs to the authored environment. The iframe still
fills its current preview placeholder without React-side aspect fitting or transforms. The widget
reports its actual surface, coalesces resize observations to the latest complete tuple, suppresses
duplicate engine resizes, and leaves viewport fitting and presentation bars to the engine.
Stage and Composition Edit mode instead uses the entire widget as a native workspace viewport.
Its presentation extent is derived from the actual host size without changing Project reference
resolution or persisted Camera settings. Canvas editing preserves uniform scale, draws the
camera's reference rectangle as a guide, and permits drawing and picking beyond that guide.
World editing uses the actual workspace aspect ratio with the existing vertical lens. Returning
to Preview restores the authored presentation fit, input boundary, and Camera; workspace
navigation remains disposable. Render-surface outputs continue to use their own authored lenses.
The optional Stage camera inset is editor-only: it samples the same native Stage resources and
disposable authored transforms/bounds, without applying the workspace lens or editor overlays.
Screen camera/flatten targets are separately leased and released when the inset is disabled;
authored offscreen producers remain shared. The inset image and its border are submitted in the
same native bgfx view using the same framebuffer rectangle; there is no inset-specific DOM visual.
The editor sends only visibility and persisted size/edge/offset settings and forwards ordinary
viewport input. The native editor viewport controller derives geometry from the engine's admitted
logical extent and authored reference resolution, owns hit-testing, drag capture, edge snapping,
wheel scaling and interruptible Twink smoothing, and returns only durable preference edits.
Native hit-testing uses the animated rectangle; there is no geometry feedback channel or
duplicate TypeScript placement model. Camera surfaces use the target raster extent during
interpolation to avoid per-frame allocation.
A shared user preference
stores independent Canvas2D and World3D visibility flags and shared percentage of the largest
fitted authored-aspect rectangle, edge and normalized offset (its toggle shortcut lives in the
central hotkey registry as `viewport.toggleCameraPreview`); no Project data or absolute pixel
position is persisted. The viewport settings
demo uses the same native inset and drag control. Preview mode has no inset.
CSS-size-stable DPR changes are genuine resize transactions: the widget keeps the same iframe,
document, and runtime state, updates the backing buffer and host framebuffer metrics, and lets RmlUi
and ActiveText rerasterize against the newly committed context environment.
`runtime-load-compiled-project` carries only an opaque `artifactHandle`, in addition
to the existing request envelope. The widget fetches its authorized manifest from
`__runtime-prepared/<handle>/manifest` and the exact gameplay, metadata and resource
bytes from indexed routes under that same capability. It verifies the declared
byte sizes and SHA-256 digests before installing them into the Emscripten
`project:/` mount and invoking the existing native load ABI. Compiled Project
objects, host paths and inline runtime metadata are not message fields. The
capability is revoked when released or when the Project session changes.

Play with the default editor video quality uses **Wait when needed**. Startup
includes verified cached media and omits unready clips. Explicit export-quality
previews prepare the selected distribution recipe. Saved exports and `.ntpkg`
runtime packages retain strict validation.

When gameplay first demands an unready video, `MandatoryAssetGate`
suspends gameplay progression and publishes `deferredVideoWait`
(`sessionGeneration`, `waitGeneration`, `assetIds`) on `runtime-debug-snapshot`.
The editor prioritizes the demanded clip in `VideoImportQueue`, stages the ready
media under `__runtime-video/<handle>/manifest`, and sends
`runtime-install-prepared-video` with the exact `(sessionGeneration, waitGeneration)`
fence. The host checks both generations and the demanded physical Asset ID before
installation. Finite Animation motions use the prepared endpoint before starting
their clock or delivering markers. A stopped, reset or superseded wait cannot
accept late results.

If a demanded clip
is cancelled or failed, Play offers inline recovery (**Resume preparation** /
**Retry preparation**, **Open Background Tasks**, **Reset Play**) while keeping
Stage editing independent.

Testers can independently switch Play's pending-video mode from the default
**Wait when needed** to **Use placeholders** without changing **Editor quality**
or **Export quality**. In **Use placeholders** mode, only unavailable videos are
simulated; ready cached clips always install real media via
`runtime-install-prepared-video`. Before sending
`runtime-install-placeholder-video` with the exact
`(sessionGeneration, waitGeneration)` fence, the editor probes verified timing
metadata (`sampleTimesMs`, `endpointMs`) and validates authored markers and
trims. Missing timing or invalid markers/trims surface an explicit
`simulation-unavailable` diagnostic with recovery actions rather than inventing
a fallback duration. Active simulated clips are listed in `simulatedVideos` on
`runtime-debug-snapshot` and indicated non-blockingly so the Stage remains
usable. When real media finishes preparing mid-simulation, Play promotes it via
`runtime-install-prepared-video`, clearing the placeholder entry while
preserving Stage/cinematic position, controls, and emitted markers without
duplicate cues. Placeholder simulation is strictly editor-only: non-deferred
packages and exports unconditionally reject `install_placeholder_video`, and
placeholders are never stored in `PreparedMediaCatalog` or delivered as runtime
media.

The renderer-side `PreviewManager` owns preview session records, bounded entity
preview requests, manager diagnostics, replay state, and thumbnail request/cache
state. The low-level hook remains the MessageChannel transport adapter.

Authoring-preview messages are explicit typed protocol messages. Engines or
shells that do not yet implement a mode should return a failed `command-result`
or a `preview-diagnostic`; they should not accept generic eval or arbitrary JSON
commands.

Full-game preview does not transport presentation interpolation state. Background/actor/Layout and
world-composition operations are engine-owned, revision-bound coordinator work. `runtime-reset` and
successful project replacement terminate transient realization and reconcile the current target
snapshot. Backend validation or resource failures are forwarded through `runtime-error` or
`preview-diagnostic`; preview transport must not fabricate a completed acknowledgement.

## Editor-Managed Authoring Previews

### Application-owned viewport demonstration

`BuiltinViewportPreview` is a lazy, independently mounted consumer of the
ordinary `EnginePreviewHost`, `useEnginePreview`, native focused-document and
Stage input paths. It does not claim a Project host-pool lease or primary Play
session. The owning settings category mounts it on entry, passes visibility
while retained, and unmounts it on exit. The initial candidate is active but
visually concealed until the document and Edit configuration acknowledge.
Hidden hosts use the ordinary native activity suspension; the existing FPS
policy applies when visible. No idle-render optimization is introduced.

The closed `builtin:viewport-demo` source uses the same engine distribution
and HTTP listener as Project previews but a distinct origin and capability.
The built-in document is a typed, resource-free World3D or Canvas2D Stage with local
`builtin:viewport-demo:<uuid>` identity. The wire field
`projectInstanceId` identifies the focused document only; it does not grant
Project session authority. Native picking, gizmos, camera controls, hover,
speculative transforms and retirement are unchanged. A local destination
queues released transforms in order, merging sparse values onto the last
acknowledged node and sending certified StageTransformDelta messages. Reset
invalidates outstanding local operations, clears overlays and reapplies the
fixture before restoring the workspace camera. No Project CommandBus,
undo, Save Unit, graph refresh, asset staging or authoring diagnostics are
involved. The demo includes an independently selectable read-only nested
Composition, dark mesh, editable box and occluder. Projection changes also
reset the temporary scene; Reset scene restores perspective, Transform,
World orientation, initial selection and camera without resetting preferences.
The Canvas2D fixture uses only local rectangular bounds and a Canvas camera.
Bounds releases publish a new local focused document with the retired overlay ID;
transforms use the same delta path as World3D. The Settings space selector
shows one native host at a time and binds its controls to that space's
independent saved profile. Switching spaces disposes the previous demo. Hiding the category suspends retained
hosts; unmounting a host disposes its context. The built-in widget ingress
admits resource-free Canvas2D bounds and the local `readonly-box` Composition
with primitive-only geometry and the validated viewport style command;
it still rejects Project-backed resources, arbitrary Composition references
and runtime commands. The ingress regression uses the actual demo document
producer to catch drift between the fixture and its allowlist.

Editor Settings → Viewport owns the demos and the application-wide
`worldViewportStyle` and `canvasViewportStyle` preferences. The existing
user-config service normalizes and saves them in `config.json`; a legacy
shared style seeds both profiles when the Canvas profile is absent. style-only writes coalesce over 150 ms, while
native delivery coalesces at animation-frame boundaries. Both the demo and
resident Stage/Composition preview hosts consume both profiles atomically over
`set-stage-viewport-style`, independently of focused-document publication,
leases and camera state. Each output uses the profile matching its space;
legacy single-style commands apply the supplied value to both. The native
bridge defers style admission during a
gesture. Hit-region visibility is local to the Settings component and never
sent as true to a project host or serialized. The tolerance label reports
logical-pixel padding derived from the configured radius. Small outputs
clip oversized handles instead of reducing the radius.
Pressing the tolerance slider temporarily enables the same native hit-region
diagnostic throughout the pointer gesture, including stationary holds. After
release (or the last non-pointer value change), it holds for 2 seconds, then
fades out over 500 ms,
independently of the checkbox. The native overlay owns the fade clock and
uses the Twink-backed `animation::TweenService` (SineInOut easing), not a
gameplay or scene animation clock. No per-frame messages or additional pick
geometry are computed by the editor. A new adjustment cancels the fade immediately.
Translucent native gizmos resolve the nearest surface in a depth-only pass
before blending color with separate source-over alpha factors. Rotation
rings share indexed vertices and smooth normals. This avoids rear-face
alpha accumulation and visible segment seams without an extra render
target or a separate picking representation.
Room adoption belongs to #684, not the legacy Room adapter.

`editor/scripts/certify-builtin-viewport.cjs` runs the real Electron native
preview witness against the supplied engine build. It checks lazy no-Project
admission, native pointer hover/drag, two real releases with the first delta
held at the MessageChannel boundary, speculative pixel changes before
acknowledgment, ordered retirement, cancellation, concurrent Project preview,
capability revocation, retained visibility, reset, frame detachment and
remount. It mounts the real Settings controls and additionally verifies
native pixel changes from the size slider and hit-region toggle, default
restoration and unchanged focused-document revision/publication count.
Unit tests additionally cover visibility changes during admission, stale
acknowledgments, shared preferences and retained Stage/Composition delivery.

`node editor/scripts/certify-packaged-builtin-viewport.mjs` runs the
Linux packaged-editor witness using the latest package (or a supplied
executable), its real main process, guarded preload, CSP and engine files.
The proof host is mounted through a test-only DevTools connection until the
Settings consumer lands; there is no production test route. The witness opens
a real scratch Project, starts a concurrent Project preview, drags the demo
gizmo, verifies the saved manifest and native working revision are unchanged,
then closes the Project and disposes the demo.

On the software-rendered Xvfb host using packaged engine resources, one
run measured 509 ms from lazy mount to ready, 505 ms for remount and 15,520
changed viewport pixels before acknowledgment. A separate packaged-app
witness admitted the demonstration in 993 ms. The isolated witness observed
one, two, three and two live frames before mount, after admission, alongside
the Project preview and after disposal respectively. The demo renderer
process exited; the shared GPU-process working set was approximately 169,
267, 311 and 290 MiB at those boundaries. These are process-level RSS
snapshots, not per-context GPU allocations, performance targets or hardware
benchmarks. Chromium and the driver may retain shared caches.

### Project Stage previews

Stage record tabs use the focused `stage-preview` document route and a dedicated
derived preview host, not the legacy Room WebGL renderer. The Layers tree
distinguishes nodes authored directly in the Stage from Composition-owned
descendants, which can be inspected but not written from the Stage tab.

Stage and Composition tabs show a noninteractive preparation notice after 400 ms,
centered in an empty viewport or above a retained preview during refresh. The timer
measures the entire wait for the focused document, including native preparation
and application. When a layer references an Animation with video, the notice
explains that preparation may take minutes. The editor has no per-encoder progress
signal. The Scene Tree and Inspector remain available while the preview loads.

For Stage and Composition tabs, main requests the selected physical Video Assets
from the [import queue](../MEDIA_TOOLS.md). During preparation the native host
projects each unavailable Animation motion onto one opaque image frame in the
private preview document. The play icon shows dots while pending and an alert
on failure. The failure notice identifies the Asset to inspect or replace.
The Animation canvas, Stage nodes and authored motion references stay intact.

The focused coordinator watches pending Asset IDs across transform deltas.
A terminal status triggers preparation from the latest admitted working revision.
The existing native document application rebinds the active gesture and selection.
No Project command is submitted. Changing the focused target or replacing the
document cancels the previous watch. Save and Undo operate on the authored graph.

Stage model gaze and IK target references use a searchable occurrence hierarchy
or a temporary viewport selection mode. Picking consumes the occurrence path
without changing the inspector selection or submitting a transform command.
Composition boundaries are converted into the structured node address. Valid
gaze and IK edits commit automatically; incomplete configurations remain local drafts.

The Stage viewport transaction boundary captures the acknowledged project
instance, session, project revision, native working revision, and direct
authored node ID path at gesture start. A release submits a sparse local
transform change as one manual-save CommandBus command. Admission rechecks
the captured revisions inside the native command queue. Cancel and Undo/Redo
invalidate unsubmitted gestures synchronously; acknowledged commands follow
normal history and Save Unit rules.

The Edit mode supports native Canvas and World node manipulation using the
configurable `viewport.*` bindings (default `Q`/`W`/`E`/`R`/`T`/`V`/`F`/`P`;
see `docs/editor/HOTKEYS.md`); colored axis handles constrain the gesture and the
Inspector receives sparse position, authored YXZ rotation, scale, or pivot values.
Translation is world-space with inverse-parent conversion, while rotation
composes quaternions and scale changes the authored local axes. The native
selection outline uses the sampled output geometry; picking reports stable
occurrence paths (including explicit Composition boundaries). Private nodes
remain read-only except for a single explicitly exposed, invertible vector
input handle on a direct Stage mount.
The lease-scoped `set-stage-viewport-edit` configuration binds the native
focused document revision and stable authored node path. The widget maps
pointer coordinates through the native fitted viewport; `ViewportEditOverlay`
inverts the evaluated Canvas view and parent transform. Each pointer update
samples a disposable transform in the renderer using committed resource
leases; the committed Stage snapshot and gameplay picking remain unchanged.
In the Electron editor, a lease-scoped transparent input surface in the
top-level renderer owns the gesture while Stage Edit is configured. Like the
workbench tab drag sensor, it listens on the owner document without an explicit
pointer grab; mouse compatibility events provide an alternate input path.
It sends normalized viewport input through the established MessageChannel,
without per-sample acknowledgments or main-process IPC. The iframe owns the
native overlay and renderer, not mouse capture; this avoids lost motion in
Chromium out-of-process iframes under WSLg/X11 and window scaling differences.
The standalone widget retains its local pointer path. Genuine focus loss and
pointer cancellation discard an unreleased gesture.
The widget reports `stage-viewport-drag` begin, throttled update, release,
and cancel events with the configuration, lease and drag identities. A native
begin identifies its exact picked writable node; the editor changes selection
without reconfiguring the active gesture. A click without meaningful motion
selects without committing. Only
release requests a CommandBus transaction. An effective release promotes its
disposable transform into an ordered native overlay queue and immediately
unlocks the next gesture. Picking and manipulation use the current composed
pose, not the last acknowledged Project. The editor mirrors sparse transforms
for Inspector readouts and dispatches one native command per release in FIFO
order, chaining only revisions proven to originate from that queue.
A certified delta or compatible full focused replacement retires the applied
prefix while retaining newer releases and the active sample. Rejection or an
unrelated mutation invalidates the dependent chain. Focus loss and Escape
cancel the active gesture without discarding already released transforms.
Save and close barriers await released commands before inspecting dirty state;
Undo and Redo additionally clear speculative samples before history traversal.

Canvas2D and World3D selection support Shift-toggle and a native marquee over
projected bounds. World3D projects bounds clipped to the camera depth range,
uses projected pivots for non-renderable nodes, and admits partial overlap
without a visibility-depth test. Selection events carry ordered occurrence paths; the last
path identifies the Inspector selection. A group begin binds the full selection,
and its tagged group release carries one sparse transform per selected hierarchy
root: position for Move, position and rotation for Rotate, or position and
scale for Scale. Canvas2D permits group Move only. The native overlay validates
every selected member before moving anything,
including members whose ancestors are also selected. CommandBus submits the
root edits as one atomic patch. World3D group translation uses a shared
camera-facing plane through the selection centroid. World3D manipulation
orientation is independent of Stage space; World rotation and axis scaling
that cannot preserve authored TRS latch Local orientation at single-node gesture admission,
reported as `localFallback: true` on the begin event. World3D groups instead
share one frozen orthonormal World or Local frame and do not fall back to
individual local axes. Handles requiring shear on any selected root are omitted.
Group Local uses the active (last-selected) node's authored world X direction
and orthogonalized Y direction; their cross product gives a right-handed Z.
The centroid averages every selected member's authored world pivot, but a
selected descendant of a selected ancestor receives no separate authored edit.
Group scale uses one positive multiplicative factor, including for snapping;
it scales both relative positions and affected authored scale components,
preserving signs and pivot values. Pivot editing remains single-node only.
A writable bounded direct node with an
invertible projected transform can instead emit a tagged bounds intent from
one of eight projected corner and edge handles. The native manipulator uses
logical-pixel-sized handles and directional cursors; crossed edges clamp to a
positive extent, Shift locks corner aspect ratio, Alt anchors the center, and
the two modifiers compose before clamping. Shift-drag on a free Move locks the
dominant world axis rather than toggling selection. Exterior corner zones and
the Rotate ring measure angular motion in the frozen parent basis; Scale axis
drags follow their projected local directions. Bounds edits retain
their speculative sprite geometry, outline and Inspector sample until full
focused-document admission retires the release; they are not certified
transform-only deltas. The disposable frame uses existing sprite leases,
never modifies committed gameplay input geometry, and does not allocate
replacement textures. Empty bounds and Room placement Layout placeholders
are drawn as editor-only frames, not as gameplay attachments.

World3D defaults to Transform (combined Move and Rotate, including the view-axis
roll ring; the wire tool remains `select`); its explicit Move,
Rotate, and Scale tools expose native indexed arrow, planar, ring, and cube
handles. The editor derives size from the evaluated camera's clip-space
depth and logical screen size, independent of perspective/orthographic
zoom, viewport resizing and the framebuffer's device-pixel ratio. The nominal
radius is 80 logical pixels by default, with no viewport-size cap. Oversized
handles are clipped to the output. Axes point
in the positive effective manipulation frame rather than flipping toward the camera. Native
ray-sphere, ray-capsule, finite cone, quad and ray-plane ring-band tests
identify candidate handles; indexed triangle intersections refine the
actual visible depth. Shafts are guides only. If no visible interactive
triangle is hit, the picker ranks eligible projected handle edges by screen
distance, depth and stable priority, using the same effective radius and
padding for hover and admission. A capsule chain handles grazing rotation
rings. Move and Scale have no center handle or hidden center pick region;
direct object manipulation supplies free translation and uniform scale.
The dedicated Pivot tool retains its explicit pivot handle. Axis arrows,
scale cubes and planar handles remain visible at all camera angles, with
constant configured opacity.
Axis and plane picks are disabled when alignment makes their gestures
unsafe (axis within 8 degrees of the view, plane normal dot <= .15).
Axis rotation rings always draw a single camera-facing semicircle; the
outer view-axis roll ring remains full, with 85% of the nominal gizmo
radius and half the axis-ring thickness. Arrow shafts extend from 3% to
94% of the nominal radius, with short heads extending to 110%. Planar
squares span 16–29% of each axis, with unchanged independent pick padding.
Plane selectors use the flat color of the perpendicular axis. The unlit,
subdued camera-parallel roll ring has a fixed screen-space radius, independent
of camera angle or pivot position. Its nominal radius also drives picking
and the rotation sweep. World gizmos use the effective workspace scene projection
for drawing, picking, hit diagnostics and drag admission. Orthographic Edit
uses a signed depth interval around the workspace eye, expanding with the
visible extent; zooming out does not push gizmos or the ground grid through
the authored near plane. Picking rays start at the same effective near plane.
The authored camera preview, offscreen outputs and runtime retain their
authored clipping planes. The scene camera
supplies world units per pixel at the pivot. Under perspective, individual
handles are uniformly reduced about the pivot when their projected extent
would exceed the nominal arrow length or the inside of the roll ring,
preserving their actual projected axis direction. Grazing-angle admission
uses the eye-to-pivot direction in perspective and the camera direction
in orthographic projection. Constrained Move and Pivot
gestures invert the scene projection on the frozen
world/local axis or plane, preserving the grab offset from the projected
pivot. Axis drags follow the nearest point on the projected constraint
line; plane drags follow the pointer in both dimensions. Singular or
depth-clipped updates retain the last finite sample until the cursor
returns to a valid region. Scene picking and direct object dragging keep
the original scene camera. No extra render target or camera instance is needed.
There are no angle-driven tweens,
hysteresis or rear-half transitions. The existing uniform style-opacity
depth prepass remains in use.
Wheel input is normalized to CSS pixels (16 pixels per line, viewport height
per page). The native workspace camera accumulates logarithmic wheel deltas
in one Twink SmoothDamp controller (40 ms critical response time constant,
maximum speed of 12 log units/s, absolute settling tolerances of 0.0001
position and 0.001 velocity).
The controller advances before each engine tick, retains velocity across
retargets, and uses the existing camera navigation solver. Canvas zoom stays
pointer-anchored; World zoom retains its per-camera dolly reference across settled
wheel bursts, including with no selection. A selected pivot can replace the
reference on a new burst; explicit pan/orbit/look/fly, framing, and reset
invalidate it. The reference follows the same focused-root and camera lifetime
as the workspace view, rather than the lifetime of the smoothing controller.
Perspective dolly uses
signed forward depth rather than the Euclidean orbit radius, with a continuous
logarithmic-to-linear response near and beyond the target (minimum travel scale
of ten near-clip distances, at least 0.1 world units). Sustained wheel bursts
can pass the target without stalling, and reversing input reverses the dolly.
Gesture starts,
camera resets/framing, deconfiguration, generation changes, and output
viewport changes discard pending zoom while keeping the already applied
camera pose. This does not publish authored camera edits.
Workspace cameras are scoped to the focused semantic root, not the input
lease. Reclaiming the same root preserves camera-only overrides while clearing
old gesture authority. Deconfiguration restores the authored Preview camera;
a dormant camera snapshot can be restored on re-entry to the same document
generation, but not for another root or unproven camera occurrence identities.
Rotation
sweeps wrap per complete signed revolution, while accumulated rotation and
numeric readout remain unwrapped. RMB during a left-button gesture cancels
through the existing Escape path; the remaining button chord is swallowed
until release, preventing an accidental commit or Fly start. Idle RMB Fly
is unchanged.
The selected hierarchy's centroid is the group Move, Rotate and Scale anchor.
Rotation eligibility requires that conjugating the world rotation generator
by each selected root's parent basis yields a skew-symmetric unit generator;
axis/planar scale requires each authored world axis to lie in one eigenspace
of the shared scale projector. Uniform scale needs only an invertible parent.
Each sampled root transform is checked against the desired world affine map
within the native numerical tolerance before the complete group sample is
published. A failed sample rejects the gesture atomically. The disposable
gesture retains the camera and admitted authored TRS frame, not a copy of
the output's draw list, and planar moves, axis scale, and rotation-ring
samples remain in that frame until release or cancellation. Authored local
TRS layers reconstruct the parent hierarchy before camera-facing billboard
transforms, including when an ancestor is billboarded.

`set-stage-viewport-style` independently updates editor-only viewport appearance:
logical gizmo radius (36–200), thickness multiplier (0.25–2.5), opacity
(0.25–1), additional hit tolerance (0–0.25 of effective radius, minimum
three logical pixels when nonzero), selection mode (silhouette, bounds, both),
logical outline width (1–10), editable/read-only RGB hex colors and occluded
bounds visibility. The initial style uses 80, 1.5, 1, 0.1, both, 2,
`#ff9d32`, `#b38aff`, and visible occluded bounds. Canvas2D uses its independent profile: its default 42-logical-pixel axis/ring
radius is scaled by its configured nominal radius relative to 80, and handle
sizes, stroke thickness and hit padding use the same derived metrics for
drawing, hover and admission. Selection colors/width apply to Canvas bounds
and sprite edges. Canvas bounds use a centered stroke with half the
configured logical width on either side of the authored boundary; resize
markers remain centered on that boundary. Winding-aware joins and clipping
also support mirrored and sheared bounds. World silhouette strokes extend
the configured width outward only and retain their depth classification
and dark exterior contrast border. Depth-aware silhouette/bounds mode and occluded
bounds controls remain World3D-specific. Size changes do not resize authored
bounds. The eight Canvas resize markers use a light fill and dark frame,
painted above the outlines, with an eight-logical-pixel minimum size.
The resize pick radius covers the visible square plus the configured
padding; hovering uses the editable selection hue. Canvas hit diagnostics show the native circular and annular admission
regions. The transient
`showHitRegions` flag belongs to the preview, not the authored document.
Style updates do not reconfigure the edit lease; active gestures defer style
replacement until completion. The selection mask replays depth once and
classifies oriented hierarchy-root bounds in a secondary editor-only color
attachment; the composite uses configurable colors and a contrasting border.

The editor-only renderer accepts indexed mesh draw lists through a narrow
compile-gated submission seam. Two shared depth-cleared views (regular and
foremost handles) precede debug and screenshot readback, with no editor
Render Surface allocation. Later World viewport rectangles clip earlier
gizmo draws into disjoint rectangles; per-draw clip-space placement
keeps the view count independent of the number of Stage outputs. The
`editor_gizmo` shader is loaded lazily from the isolated editor shader
tree and is not a runtime asset. Hover highlighting follows the same
lease-correlated pointer path as cursor feedback, including explicit
clear on pointer leave. Preview unregisters the overlay draw callbacks.

Overlapped World gizmos are composed in output order with ordinary color and
outlines, rather than clipped by the entire later viewport. Picking and gesture
admission sample retained raster coverage and evaluated opacity in that same
order. The stacked-output witnesses certify transparent clears and texture
alpha cutouts, including matching visible and pickable earlier handles.

The focused editor overlay registration owns both the screen callback and
one World frame callback. The latter returns `EditorWorldOverlayFrame` once
per realized Stage sample: per-output depth-mask/grid requests go to
`Renderer::set_editor_world_overlays` before Stage surface submission;
indexed gizmos remain separate and go to `Renderer::draw_editor_gizmos`
after World composition, postprocess and Game UI underlays. Gizmos do not
depend on the mask pool or allocate World surfaces. The XZ workspace grid
is an analytic editor-only backdrop, independent of the authored camera
depth interval. It chooses decimal subdivisions from the projected ground
footprint, blends adjacent levels during navigation, and emphasizes primary
lines every ten secondary divisions. Minor lines fade before their projected spacing becomes crowded, and the
grid fades near an edge-on view rather than at a fixed world distance.
The colored world axes remain anchored at the origin. This visual spacing
does not change transform snapping. The unified hover path
clears both states before each pick and returns on a gizmo hit before
testing the underlying scene.

World3D Edit also shows screen-sized Light attachment icons. Passive icons
share the output's alpha-tested depth mask and a bounded viewport pick proxy;
selected icons and kind-specific direction, range, cone, and directional
shadow-volume guides use the front authoring overlay. The guides are not
attachment handles: edit Light properties in the Inspector and use ordinary
node TRS tools to position or aim a Light. Preview and runtime captures have
no Light authoring overlays.

Canvas Pivot Edit is a lease configuration flag (default off) for a single
writable Canvas2D Stage or standalone Composition selection. Both position
and pivot must be unbound and writable, including during speculative replay.
Its crosshair uses the gesture-start evaluated transform
and Canvas parallax basis. Dragging it emits the atomic pair
`{ position, pivot }` with `position' = position + R * S * (pivot' - pivot)`,
so the projected geometry remains stationary. The wire admits only one sparse
transform field or that exact pair; a group intent remains position-only.
The pair is promoted, replayed, retired, and persisted together as one
CommandBus entry, including via the certified direct transform delta. The raw
pivot tool remains available for mounted Composition pivot inputs and World3D;
those gestures and numeric Inspector pivot edits do not perform compensation.

The host accepts project-local Image Asset, Animation and Composition drags.
It forwards normalized host coordinates with the record identity through
the lease-scoped input channel. The widget invokes
`noveltea_viewport_project_canvas_point` and reports a revision-bound
`stage-viewport-drop` event containing the native Stage-space point. The
Stage editor admits one undoable root-node creation through CommandBus,
rejecting stale revisions, unsupported records and World3D drops. Image
and Animation bounds preserve aspect ratio around the projected point.

Workspace navigation uses view-only camera overrides: middle-drag or Space+drag pans,
Canvas wheel zoom anchors the point under the cursor, right-drag orbits a World selection, and Shift+right-drag looks
around. WASD/QE Fly movement is owned by a held right mouse button, with Shift
boost; release, cancellation, blur and visibility loss clear held keys.
Idle Edit keys Q/W/E/R select tools, T changes orientation, V changes Canvas
Pivot Edit, F frames selection (or visible nodes), and Escape cancels or clears
selection. Multi-selection uses a World-oriented Move gesture only; returning
to a single selection restores the previously chosen tool and orientation.
Frame fits native evaluated bounds with a 15% inset on each viewport edge;
empty-selection fitting honors sampled motion visibility, including hidden
ancestors. An explicitly selected occurrence remains eligible for framing.
Canvas Reset view fits the reference canvas with unit zoom and zero
pan/rotation, and World Reset view restores the authored camera. Workspace
camera views follow stable authored camera addresses within
the same focused Project and Stage across native document generations, so the
first frame of the replacement (including pre-publication GPU surface
admission) uses the existing workspace lens. The renderer
evaluates the camera with the same scene geometry and
resources, without changing authored camera nodes, offscreen RenderSurface
producers, gameplay picking, or Command History. Preview mode clears the
overlay and restores authored cameras and interactive keyboard/pointer input.

`StageEditor` opens in Edit. The registration at
`EngineTooling::set_focused_stage_overlay` is the existing generic engine
tooling seam, not a new editor renderer implementation. It is bound to the
admitted Project, Stage, lease (route ID), and native generation. Updating the
same registration advances its generation and replaces its draw callback without
canceling gameplay or Layout pointer state again. The bridge retains readable
occurrence addresses separately from writable authored paths and rebinds the
pending speculative suffix after same-revision replay or recognized retirement.
A changed full document with unretired releases and no recognized retirement
discards those releases after successful publication; rejected documents do not
clear the admitted overlay. Rejected same-owner configuration requests restore
the last acknowledged configuration, even when requests overlap. Leaving Edit
explicitly clears the registration and workspace lens.

Idle pointer motion uses the unacknowledged direct iframe MessageChannel,
coalesced to the newest normalized point per animation frame. The
`stage-viewport-input` hover variant carries a positive safe-integer
`hoverEpoch`, finite coordinates in [0, 1], and modifier booleans.
`stage-viewport-hover` returns only the scoped epoch and a closed cursor enum.
The host surface rejects replies outside the current route, configuration, and
epoch; pointer leave, gesture takeover, configuration changes, and Preview
invalidate the epoch immediately. The host's scoped hover-clear input also
removes native handle highlighting on pointer leave. Applying a cursor updates the DOM style
without a React render or an Electron main-process request.

The optional snap configuration carries enabled, moveStep, rotateStepDeg,
and scaleStep (strictly positive finite native floats). Ctrl/Cmd inverts
snapping for the current sample. The native overlay applies precision,
quantization, constraints and bounds/scale clamping to the disposable
gesture. Normalized bounds convert their dimensionless deltas through the
evaluated Canvas axes to logical snap units before applying constraints.
Drag begin and throttled updates carry optional handle, deltaSummary
and localFallback metadata; the React input surface displays these without
main-process IPC or an engine text overlay.

`NOVELTEA_ENABLE_EDITOR_VIEWPORT` links the concrete overlay and its WASM exports
into the editor-preview application, not the player target. Release symbol
audits distinguish the existing generic EngineTooling registration and disposable
sampling seam from the concrete editor-preview overlay implementation and exports.
Editor-only shader programs use the separate `NovelTeaEditorShaderManifest.cmake`,
the `editor-shaders` cache kind, and the private editor-preview asset tree at
`/assets/system/editor-viewport`; runtime staging copies only the runtime manifest.
The
Electron main process recognizes Edit using the focused preview frame's
session origin/token and Edit marker before consuming shortcuts. Interactive
preview frames retain keyboard input.

See [the World overlay certification record](../../architecture/certifications/editor-viewport-world-overlays.md)
for the #695 automated evidence, open gates, and maintainer Linux/WSLg
physical-display checklist. A headless run is not a substitute for either
physical-display sign-off.

Editor-authored preview content is sent over the MessageChannel protocol. It is
not passed through startup arguments such as `--rmlui-document` and it is not
looked up from project assets unless the preview document explicitly references
an asset-mode source.

Room, Layout, and Shader editor previews use the focused-document path. The renderer sends
`apply-focused-editor-document` with an immutable document revision and an explicit resource
manifest. `web/widget.html` validates and stages the manifest, projects only native-visible fields,
and calls the typed `noveltea_preview_apply_editor_document` boundary. The older
`load-preview-document` / `update-preview-document` bridge remains only for preview kinds that have
not migrated; Room, Layout, and Shader code must not add dependencies on it. Room preview has no
generated-RML fallback, retired Room builder, recursive
project-object asset scan, compiled-project load, or iframe reload path.

Authoring hosts are visual-only engine instances. Their iframe URL includes `audio=0`, which
`web/widget.html` translates to the native `--no-audio` run argument. This prevents every open
preview tab from opening a separate miniaudio/WebAudio output device while preserving audio in the
Play preview through its explicit opt-in. All preview iframes share one loopback server session;
reloading one iframe remounts that iframe against the stable session and must not rotate the token
used by peer hosts.

The focused Room environment carries project reference resolution, world-raster policy, bar color,
and accessibility scale policies through native decoding and environment preparation. The built-in
focused Game HUD resolves from the canonical packaged path
`system:/ui/runtime/runtime_game.rml`.
Focused Room `world.animations` carries bounded immutable Animation resources referenced by
Environment, Interactable, and resolved Character-layer `visual` selections (image or Animation, with
nullable selected motion and required nullable `playback` policy). Each motion carries required
`markers` (unique non-reserved IDs and absolute motion milliseconds). Missing policy/marker fields,
invalid policies, unresolved initial markers, and invalid optional marker-bounded `loopRange`
(start/end marker IDs with increasing times, loop repetition only) reject the candidate. Environment,
Interactable, and Character-layer entries carry canonical nullable `visual`; replaced Environment
`assetId` and Interactable/Character `spriteAssetId` fields are rejected rather than translated.
Hotspot entries carry nullable `occurrenceId` (Room Hotspots use null) and nullable `sourceAssetId`;
Animation Hotspots use logical canvas dimensions and no fixed source Asset. The builder includes frame
Assets in the normal manifest, requesting retained CPU coverage for every selected `visual-alpha` frame. Native decoding rejects invalid canvas
sizes, non-positive/non-integer frame durations, empty motions/frames, duplicate Animation or local
motion IDs, and missing default/selected motions. Manifest closure covers image Visuals and every
included Animation frame; missing entries fail before candidate publication. Prepared video motions
have one explicit `prepared-media` resource with `kind: 'video'`, linear sampling, a generated
`prepared-video-…-stream` Asset identity, required integer `width`/`height` (1–8192), and matching
private `.noveltea/build/prepared-media/` WebM logical/fetch paths. All semantic frame-duration
entries reference that stream identity; PNG resources are not staged for focused video. The current
V1 shape replaces the PNG-only projection atomically and rejects image-kind or dimensionless
prepared-media entries. These resources must not be projected as `authoring-asset` entries.
Focused publication prepares only the selected initial/marker sample through the same typed
prepared-video request builder as world presentation; subsequent samples use native persistent
sessions or browser decoding with ordinary asynchronous residency.

The focused presenter uses the production resource resolver and Stage backend under focused
mandatory leases. Successful prepared publication preserves compatible live Animation occurrence
epochs, including backend-local pause/seek anchors; unrelated edits therefore do not restart playback. Replacement or backend reconstruction
starts at semantic start/initial marker. Frozen Room documents do not transport a
playback phase. Authored Stage documents optionally select a fixed sample time. See
[Animation realization](../../rendering/ANIMATION_AND_TWEENING.md#raster-animation-realization).

Focused Room Hotspot documents preserve authored `target: { kind: 'none' }` so the editor can keep
draft geometry visible and selectable. Native decoding accepts that closed target variant, but the
focused presenter omits it from runtime presentation Hotspots; it therefore performs no pointer hit
testing, condition evaluation for pointer behavior, semantic selection, or Exit navigation.

`FocusedPreviewCoordinator` is the sole freshness owner for migrated roots. It consumes immutable
project publications, the previous/current graph union, adapter inputs, lease
generation/capabilities, and resource staging state. The graph union preserves invalidation when a
relationship was removed or moved and therefore exists only in the previous graph. The coordinator
coalesces updates to one in-flight apply and one latest pending state, deduplicates canonical
revisions, replays after reconnect, and accepts completion or diagnostics only for the current
project/root/lease/apply sequence. Adapter/build failures publish a manager diagnostic for the
focused target. Same-root failure keeps the committed visual; new-root failure keeps the host hidden.
Current apply failures do not automatically resubmit the identical document every animation frame;
the next immutable publication, ready event, or lease replay is the retry boundary. Focused applies
use a 30-second transport timeout rather than the generic five-second command timeout because native
mandatory-asset preparation completes asynchronously.

Native Layout and Shader application uses the same prepared-publication rule as Room. Candidate RML
documents are realized under hidden, generation-scoped IDs while the committed documents stay
visible. Layout display-environment changes and Shader environment restoration are prepared as
commit closures; candidate materials are bound only during preparation. After every fallible source,
Lua, document, material, Shader-program, and resource step succeeds, publication consists only of
non-failing environment/material/document/lease swaps. Mandatory typed leases are owned by the
shared `MandatoryPublicationScope` using the independent `FocusedPreview` scope kind. The ready
transaction pins the complete candidate while Layout/world realization runs; destruction rolls it
back automatically, and explicit commit is the only path that replaces the focused published lease
set. Source-generation advancement therefore cannot publish stale focused assets and does not disturb
the current focused publication. Deferred mandatory requests progress through the shared owner-frame
asset-progress orchestrator rather than a focused-preview scheduler hook. A rejected candidate
unloads only its hidden documents and leaves the prior environment, Lua environment, material project,
virtual-file state, leases, and visual owner unchanged. The focused path must not call the legacy
mutating standalone document routine as its final commit.

NovelTea's dedicated RmlUi Lua-listener lifetime patch makes inline event listeners retain the Lua
state and listener-function table from document creation.
Focused Layout publication may replace the active Lua global environment before RmlUi performs its
deferred destruction of an unloaded document. Listener dispatch and destruction therefore must not
look up `EVENTLISTENERFUNCTIONS` through the mutable current environment; doing so can address the
wrong table or pass a non-table to `luaL_unref`, corrupting the WebAssembly renderer process.

RmlUi memory-document base URLs use parser-compatible `scheme://path` syntax even though canonical
engine asset identities remain `scheme:/path`. This conversion is presentation-boundary-only and
must not alter manifest identities or asset-manager paths.

A successful focused Room, Layout, or Shader publication also retires the legacy standalone preview
document used by Character, Dialogue, Scene, and Material previews. This retirement happens only at
the non-failing publication boundary, after focused candidate preparation succeeds. Without it, a
host can correctly apply Room state while the previously loaded legacy RML document remains above
the focused world and HUD, making the stale preview appear to persist.

Authored `stage-preview` data uses schema `noveltea.stage-preview` and carries
compiled Stage definitions, reachable Compositions, ordered `{slotId, stageId}` objects in `mounts`
(unique slots; multiple slots may reference the same Stage definition),
the preview environment, animation and Material catalogs, and referenced Layout
preview definitions for LayoutSurface producers. The verified manifest is the
resource admission authority. An optional integer `sampleTimeMs` (0–86400000)
selects a fixed preview clock; null or omission uses the host clock. The
`room-preview` transport shares the native Stage presenter (`FocusedPreviewPresenter`)
and does not emit the retired `roomResolution` acknowledgment field.

Every Room preview requires `spatial` with compiled Stage definitions, ordered
mount slots, reachable Compositions, Motion Tracks, Animations, and LayoutSurface
definitions. An empty stack is explicit; an absent stack is rejected. The Room
supplies the sole environment, Material catalog and resource
manifest; duplicate image dependencies union their alpha-coverage requirements.
The native presenter expands each slot under the Room identity, keeping
occurrences stable across slot reordering, and admits the complete stack with
the Room's resolved gameplay metadata and Layouts in one transaction. The
full-stack Room viewport
lease admits only native mount picking for the exact project, Room, and
publication revision. The native pick returns the mount slot, Stage ID, and
optional Composition ID; a single click selects the mount, and double-click
opens the owning record. A replacement publication revokes the lease until the
renderer admits the new proof. Room picking never grants Stage transform or camera mutation authority.
Transparent stacked Stage outputs follow one unified native visibility and
ownership contract across reverse output-order picking, hover, gesture
admission, and GPU overlay/gizmo compositing: transparent empty World space and
alpha holes never hide or block earlier targets or handles, while opaque
coverage in a later output occludes earlier picks, hover, gestures, and
overlapped 2D/3D overlays (with overlapped 3D World gizmos rendered into
on-demand pooled color+depth surfaces and composited immediately after their
owning output).

Room slot picking samples known raster coverage and evaluated draw opacity from
the last admitted native input frame, including repeated mount occurrences. The
Room manifest retains coverage for drawable raster images and animation frames;
custom shader output, flattened surfaces, and arbitrary World mesh UV coverage
are not inferred from source-image alpha, so unknown coverage remains
conservative.

`RoomEditor` uses `RoomNativeViewport` for full-stack preview and mount navigation.
Opening an Inline Stage embeds the shared Stage editor in the Room tab. The focused
Stage identity is `room:<roomId>:<inlineId>`; the edit owner and save unit remain
the Room record. Standalone Stage and Composition selections instead navigate to
their own editor. Inline and standalone geometry use the same native
`ViewportEditOverlay` and Stage gesture transaction path, including revision-bound
gesture admission, speculative overlay retirement, and undoable release commands.
There is no separate implicit Room Canvas editing protocol, Room gesture FIFO, or
legacy Room selection overlay. The former #684 implicit Room edit parity backlog
is superseded by this shared Stage editing authority.

For an already resident authored Stage, `set-focused-preview-sample-time` carries
the acknowledged native `applySequence` as `generation`, a strictly increasing
`requestSeq`, and a nullable `sampleTimeMs`. This command is independent of
focused document publication: it does not stage a manifest, advance the document
revision or resource generation, or enter the authoring command history. Native
acceptance requires the current committed generation, no pending replacement,
and a newer request sequence. A numeric sample sets both presentation clocks to
that time with zero-based motion epochs and disables reactive offsets. Null
returns to the host clock with fresh live epochs. The Stage Editor retains the
playhead separately from the document's initial sample. While an edit awaits
acknowledgment, the editor suspends playhead sends and disables controller
commands without clearing the resident clock. After acknowledgment it restores
the playhead unless the host retained Live Play or Live Paused for that
generation. An explicit scrub still takes control of the clock.

The Typography workspace uses the same generation-fenced resident command for
interactive Text Style cards. An explicitly admitted `textStylePlayback` card
prepares all shaped pages and their native pacing plans before publication.
The optional `textPlaybackAction` is `sample` (seek from the beginning),
`advance` (advance the resident clock), `click` (deliver one semantic click)
or `replay` (reset at zero). These actions require an explicit clock sample;
they never mutate the project. Seeking reconstructs the playback state without
inventing clicks across hard waits. Authored Stage Text and static CLI cards
continue to use static markup and their existing reveal semantics.

The shared Stage and Composition Motion Track timeline uses this resident
transport for its play/pause, looping, zoom and deterministic scrub controls.
Its selection, range, playhead and drag drafts are transient renderer state;
only an accepted authoring edit enters CommandBus history. Inline tracks are
owned by the active Stage or Composition Save Unit. Referenced reusable Motion
Tracks are inspect-only in that timeline; Open preset navigates to their own
record editor and Save Unit. Keyframe and marker retiming is committed once on
release, with invalid timestamps rejected and Escape discarding the draft.
Canonical segment trees, easing, markers and playback policies are stored in
the existing Motion Track YAML schema, not in an editor-specific model.
The timeline cancels active drafts on focus loss, project/session replacement,
or a changed native working revision. Released commands remain registered for
Save/Undo flush until acknowledgment, even if their editor tab unmounts.
Playback coalesces the latest requested sample into one scheduled frame rather
than canceling a pending dispatch on every renderer update.
Analytic oscillations display their scheduled interval. An ordered-target stagger
displays each occurrence at its actual offset, while editing the first lane
changes the single canonical template shared by every occurrence.

The native round-trip witness runs automatically in the editor test job with
the qualified CLI and native authoring addon. To run it locally with built
binaries, set `NOVELTEA_CLI_PATH` and `NOVELTEA_AUTHORING_NODE_ADDON` to their
absolute paths and run:

```sh
pnpm -C editor run test src/renderer/test/motion-track-native-roundtrip.test.tsx
```

It replays the actual timeline's CommandBus patches through C++ ProjectSession,
asserts that each Save writes only its owning record, and checks CLI validation,
formatting idempotence, and inspection of the reopened physical YAML.

Standalone Composition previews use a distinct `composition-preview` owner
and `noveltea.composition-preview` schema. The request carries reachable
Composition and Motion Track definitions plus a `compositionContext` containing
the Composition ID, preview space, and sparse ephemeral input values. It does
not carry authored Stages or mounts. The native presenter constructs the
transient Stage and primary camera, and validates and expands the Composition
mount using the runtime binding pipeline. The Canvas camera uses the Project
reference resolution; the World camera uses the default perspective projection
and frames the expanded geometry after input evaluation (Z=10 for an empty
preview). Test values and space selection are preview-only controls;
mounted Stage Inspector overrides instead commit sparse values to the owning
Stage via CommandBus.

The Composition Contract panel authors declarations and bindings as one
Composition-owned command. Inputs have required typed defaults, optional
editor hints, and opt-in handles limited to exactly one direct vector position,
scale, or pivot binding. Signal declarations and Input Region emission payloads
support typed literals and assignable input references. The draft is isolated
from preview test values and cannot overwrite a newer admitted Composition.

Standalone Composition Edit uses the same native viewport, speculative
release queue, marquee and bounds tools as Stage Edit. Its native scope is
derived from the committed Composition owner, never from the widget's
selection. Only nodes authored directly in that Composition are editable:
the synthetic camera and root mount are excluded from selection paths, and
nested Composition descendants remain read-only. A transform channel bound
to an input cannot be overwritten by a direct node gesture.

Stage Edit's mounted input handles use the native expanded node's binding
provenance. Position, scale and pivot handles map to exactly one declared
direct vector input on a public Stage mount; vec2 handles preserve the
unbound Z component. A handle release carries the qualified occurrence path
and sparse transform sample. The CommandBus resolves the contract again and
stores only the corresponding sparse input override in the owning Stage.
Private node bounds, rotation, nested bindings and mixed-private group
gestures cannot write through this path. Speculative releases retire against
matching owner/revision publications and retain distinct sibling identities.
If motion or a finite override drives the bound channel, the native handle
is disabled rather than baking the evaluated motion pose into the authored
input; the typed Inspector remains available.

For a consecutive Stage-only transform publication with the same owner, input
revision, Shader variant, transport and native-certified semantic graph generation,
the focused coordinator may send `apply-stage-transform-delta` instead of
building the document. Its version-1 native envelope uses
`protocol: 'noveltea.stage-transform-delta'`, the request/apply sequence and
resource stage generation, and a `delta` containing the Project instance, Stage
record, exact base/next revision, retired overlay IDs and unique direct Stage
node addresses with their complete authored transforms. The next revision is a
SHA-256 token chained to the previously applied revision and the exact edit.
Missing graph certification, an intervening revision, changes outside direct
transform fields, or a rejected native delta select full document replacement.

Delta application prepares the geometry against the existing mounted occurrence
identities and resource leases, then commits the new base and revision together.
No manifest staging or resource admission occurs. Workspace camera overrides and
unretired speculative samples remain separate from the authored base. The
widget uses the existing focused-document-applied acknowledgment with the same
resource generation; a failed delta is recoverable and does not publish a
failure banner. The coordinator requires the resident native graph proof
introduced by #672/#673; incomplete evidence selects full replacement. The
multi-gesture overlay queue is supplied separately by #675.

The editor-only Stage transient patch lane is distinct from an authoritative
transform delta. MessageChannel commands `apply-stage-transient-patch`,
`clear-stage-transient-patch`, and `mark-stage-transient-committed` carry a
Project instance, Stage record, committed SHA-256 base revision, focused apply
generation and monotonically increasing request sequence. An apply additionally
identifies a Stage Node by its ordered `nodePath` and supplies a bounded list
of RFC 6902 `add`, `replace` or `remove` operations, whose RFC 6901 paths are
relative to that node. The widget forwards apply and clear through the typed
version-1 envelope to the editor-viewport-only native exports. Native validates
the envelope, patch bounds, compiled Stage semantics, resource leases and
mounted graph compatibility before reconciling the frame in place. The committed
Stage document, revision and generation remain unchanged; a rejected patch does
not reset the preview or mutate its authoritative state. Clear restores that
committed frame in place. A later authoritative Stage apply or transform delta
supersedes the native transient preview. When a scrub is committed without
immediately clearing WASM, `mark-stage-transient-committed` clears the widget's
active uncommitted scrub record without touching the displayed native pose; if
a new uncommitted drag is still active when an earlier authoritative apply
completes in the widget, the widget synchronously replays that active drag onto
the new revision before the next paint (except when a retiring viewport gizmo
transform delta supersedes a conflicting `/transform` scrub), and translates a
racing `clear-stage-transient-patch` for the drag's original generation onto
the replayed generation. This channel is not a general runtime/gameplay
mutation API, and does not admit new resources or require property-specific
native/editor enumeration.

Overlay retirement acknowledges the exact dispatched IDs against their
originating Stage transaction queue, independently of the current renderer
Project revision. A verified older apply on the same Project, Stage, lease
and transport remains the actual native base for the next delta even when a
newer desired revision arrived during application. It retires only that
apply's overlay prefix without publishing stale freshness or visibility.
Lease/transport replacement and unverified acknowledgments cannot authorize
retirement or reuse of that base.

To certify the real optimized Web preview delta ABI and measure warm native
application latency in Electron, build and run:

```sh
cmake --build --preset web-editor-preview --target noveltea-editor-preview
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs
```

The harness uses 100 measured applications after 10 warmups for each of a
minimal Canvas Stage and World Stage, requiring native WASM p95 below 5 ms.
It separately measures active native gesture sampling and requires p95 below
1 ms. Consecutive speculative gestures can start before the prior native
acknowledgment; a revision-preserving working-source import probe does not
discard their samples. Confirmed external changes and uncertain import
failures still invalidate the gesture queue.
It also exercises widget acknowledgments, stale-base rejection, real pointer
gesture retirement, selection pixel readback, native hover, Preview transition,
and full replacement after rejection. To exercise the real reference-B World
Stage (including the Layout surface, images, and material), additionally export
and extract a native package, and pass the extracted directory to the witness:

```sh
build/cli/linux/noveltea --project tests/projects/spatial-reference-b \
  package export --output /tmp/reference-b.ntpackage --allow-localization-warnings
cmake -E make_directory /tmp/reference-b
(cd /tmp/reference-b && cmake -E tar xf /tmp/reference-b.ntpackage)
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs \
  ../build/web-editor-preview/apps/editor_preview /tmp/reference-b
```

This is not a
packaged-editor or large-Project performance qualification; see the
[#676 scale and acceptance report](../../archive/reports/SPATIAL_EDIT_PERFORMANCE_676.md).

For #715, the same harness can apply a real interactive native preparation
instead of constructing its own Stage document. Build the host
`noveltea-focused-preparation-certify` target and optimized Web preview first.
For example, with the host build in `build/linux-debug`:

```sh
scratch=$(mktemp -d)
build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify \
  --emit-interactive-witness tests/projects/spatial-reference-a stage layered en "$scratch"
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs \
  ../build/web-editor-preview/apps/editor_preview "$scratch" --native-prepared-only
rm -rf "$scratch"
```

The witness checks the exact staged bytes against the native manifest, applies
the native document twice, and verifies stable resource generation. For a Stage,
it also applies chained transform deltas from the native full-document revision
and rejects stale replay. Room, Composition and Layout subjects can use the
same witness. This exercises the optimized WASM/widget boundary, not the
independent packaged-editor matched-host latency acceptance gate.

For #848, exercise real Feature Lab VRM expression and morph transient patches,
clear, and authoritative commit/undo/redo document publication during live playback:

```sh
scratch=$(mktemp -d)
build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify \
  --emit-interactive-witness tests/projects/feature-lab stage lab-humanoid-models en "$scratch" essl-300
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs \
  ../build/web-editor-preview/apps/editor_preview "$scratch" --native-prepared-only --feature-lab-vrm-scrub
rm -rf "$scratch"
```

This witness checks live controller mode, host generation and Stage occurrence
continuity. Native Stage backend tests separately check clip epochs, spring and
damping retention; StageEditor tests check CommandBus history and cancellation.

The focused native envelope is closed and versioned:

```ts
{
  protocol: 'noveltea.focused-editor-document',
  protocolVersion: 1,
  requestId,
  applySequence,
  projectInstanceId,
  resourceStageGeneration,
  kind: 'room-preview' | 'stage-preview' | 'layout-preview' | 'shader-preview',
  recordId,
  revision: 'sha256:...',
  resourceRevision: 'sha256:...',
  resources: [
    {
      resourceId: 'asset:background',
      sourceKind: 'authoring-asset',
      logicalPath: 'project:/assets/background.png',
      contentHash: 'sha256:...',
      byteSize: 1234,
      kind: 'image',
      assetId: 'background',
    },
  ],
  data: {},
}
```

For standalone Stage Hotspot Focus, the native Stage document may contain
`hotspotFocus: { nodePath: string[], regionId: string }`. The path identifies a direct
Canvas Visual node in the sole mounted Stage (not a Composition instance), and the region ID
must identify one of its Input Regions. The native decoder rejects unresolved or incompatible
selections. In the detached preview definitions only, the selected region admits input so an
unwired region can show its exact, undilated mask and HotspotOverlay Material. Staged region
edits and the selection belong to the focused preview document; applying it neither saves the
Stage nor creates a gameplay target. Done commits through the owning Stage Save Unit; Cancel
discards the draft.

The editor-facing manifest carries semantic usage roles plus one source-owned fetch authority.
Authoring Assets require the main-owned `noveltea-asset://source/` URL in `fetchUrl`; compiled Shader
outputs and private prepared-media streams require `fetchProjectRelativePath`. These fields are used only by the web staging layer and
are omitted from the native projection.
Compiled Shader entries identify the stage and one closed renderer variant (`glsl-330`, `essl-300`,
or `metal`) and carry verified binary hash, byte size, and compile-input fingerprint metadata in
the authoring record/cache output. Metadata-bearing outputs are admitted only when their fingerprint
matches the current normalized authoring input. Runtime paths are canonicalized once: the native
logical path remains `project:/shaders/...`, while the web fetch path is
`.noveltea/build/shaders/...`. Authoring validation rejects non-canonical paths and two stages that
claim the same output path for one variant.

Resource staging is generation-based and fail closed. Every fetched response is bounded while
streaming, checked against declared `Content-Length` when present, checked for exact byte count, and
SHA-256 verified before publication. Candidate files live under a project-instance/generation root.
Logical `project:/` links are prepared first and published as one rollback-capable transaction; a
failed multi-resource swap restores all previously reachable links and leaves the committed map and
generation unchanged. A successful publication removes resources omitted by the new manifest. The
native apply is attempted only after staging commits. Room, Layout, and Shader candidates all pass
their resources through the mandatory typed-asset gate before changing visuals. Candidate material
definitions are bound while material and Shader-program preparation tasks are created, so a Room
candidate cannot resolve against the previously committed material project. Only native `applied` or
`unchanged` completion confirms the editor command.

Focused command supersession begins at MessageChannel ingress. The widget assigns the next apply
sequence and aborts the prior staging fetch before the command enters the sequential drain. This is
required because a slow Layout fetch must not prevent a newer Room command from establishing itself
as the latest desired owner; publication itself remains sequential and rollback-capable.

The ready handshake includes a positive host generation and the active closed Shader variant. A
host lease accepts completions only from its current generation. Focused request limits are
shared between TypeScript and C++: 16 MiB request bytes, 4 MiB source strings, 16 KiB ordinary
strings, JSON depth 64, 512 Layouts, 16,384 resources, 8,192 array items, and 8,192 admission items per
source. Resource bytes are separately limited to 128 MiB per resource and 512 MiB in aggregate.

The embedded engine iframe should be treated as a neutral rendering surface. In
practice this is handled by `web/widget.html`, not `web/shell.html`:

```text
Editor tab
-> builds typed PreviewDocument from current editor state
-> EnginePreview(chrome="minimal", previewDocument=..., previewMode=...)
-> useEnginePreview().setPreviewMode(mode)
-> useEnginePreview().loadPreviewDocument(document, environment)
-> web/widget.html validates the document kind
-> web/widget.html forwards document kind/data and the optional typed environment
-> C++ preview decoder validates the boundary payload
-> PreviewHost applies the RmlUi/shader/runtime preview
```

The legacy-shaped example below illustrates the Layout data carried inside the focused document's
`data` field; the outer command is `apply-focused-editor-document`, not a startup argument:

```ts
{
  version: 1,
  type: 'load-preview-document',
  requestId,
  document: {
    kind: 'layout-preview',
    recordId: layoutId,
    revision,
    data: {
      layoutKind: 'document' | 'fragment',
      scalePolicy: { ui: 'inherit' | 'ignore', text: 'inherit' | 'ignore' },
      rml: { sourceMode: 'inline', sourceText: '...' },
      rcss: { sourceMode: 'inline', sourceText: '...' },
      lua: { sourceMode: 'inline', sourceText: '...' },
      script: { enabled: true, namespace: 'layout_preview' },
      mount: { defaultParent: 'nt-layout-preview-mount' },
      dependencies: { images: [], fonts: [], stylesheets: [], scripts: [], materials: [] },
      preview: { background: 'dark' },
    },
  },
  environment: {
    profile: {
      name: 'project',
      nativeResolution: { width: 1920, height: 1080 },
      scalePolicy: { ui: 'inherit', text: 'inherit' },
    },
    project: {
      referenceResolution: { width: 1920, height: 1080 },
      worldRasterPolicy: 'capped',
      barColor: '#000000',
      accessibility: {
        uiScale: { enabled: true, minimum: 0.75, maximum: 2 },
        textScale: { enabled: true, minimum: 0.75, maximum: 2 },
      },
    },
  },
}
```

The Layout record does not carry authored preview dimensions. The iframe/canvas follows the current
preview host size, and the engine owns presentation fitting inside that surface. The command-level
environment must agree with the Layout's authored `scalePolicy`; the editor derives both from the
same current record before transport.

For `layoutKind: 'document'`, the shell/runtime uses the supplied RML as the
preview document and injects the inline RCSS into the document head for the
current bridge. For `layoutKind: 'fragment'`, the shell/runtime wraps the
fragment in an internal host document and injects the RCSS there. Lua source is
part of the preview document shape and should be applied by the runtime bridge;
until that bridge is complete, the source should still be transported in the
same document rather than moved to startup flags.

Shader previews use the same pattern: the shader editor builds a
`shader-preview` document and the runtime bridge applies it to an internal
centered-square RmlUi template. Internal templates may be bundled under
`editor/assets/internal-preview`, but those templates are implementation
details. User-edited RML/RCSS/Lua remains data owned by the editor and sent over
the focused document path.

Embedded authoring previews should use `EnginePreview` with `chrome="minimal"`.
That variant has no runtime demo toolbar, no global latest-preview replay, and
no shared editor-preview document state. Each layout/shader editor passes its
own `previewDocument` directly so switching tabs does not replay a previous
shader or layout document. The full runtime preview tab may still use the default
`chrome="runtime"` variant with runtime controls and primary preview replay.

### Embedded preview wheel ownership

Pooled derived authoring previews use `wheelPolicy="editor-scroll"` by default.
Their iframe hosts live in an absolute preview layer rather than inside the
editor's logical scroll hierarchy, so ordinary browser scroll chaining cannot
identify the correct editor container.

`web/widget.html` installs a capture-phase, non-passive wheel listener before
the generated Emscripten script. For `editor-scroll` previews, that listener
calls `preventDefault()` and `stopImmediatePropagation()` before SDL's canvas
listener runs, then sends a typed `preview-wheel` event over the existing
preview `MessageChannel`.

Each pooled claim configures the iframe with `set-preview-wheel-routing`, which
includes the current lease ID as the wheel route ID. The iframe includes that
route ID in every `preview-wheel` event. This lets the pool reject messages
queued by a previous owner after a warm host has been reassigned.

The renderer verifies that the route ID still identifies the current, visible,
active `editor-scroll` lease. It then resolves the corresponding `PreviewPane`
placeholder and applies the delta to its nearest eligible scroll
ancestor, chaining residual movement outward at scroll boundaries. Routing must
start from the placeholder, never from the absolute iframe host. Pixel deltas
remain fractional; line and page deltas are normalized in the renderer.

Dedicated full-game/runtime previews use `preview-input`, so their wheel input
continues to reach SDL/RmlUi normally. Ctrl/Meta-modified wheel gestures are
left on the preview input path instead of being converted into editor scrolling.

Do not route embedded-preview wheel input through Electron's
`webContents.before-mouse-event`. That event was not delivered consistently for
wheel input under the supported WSLg development environment. The iframe-side
listener avoids native coordinate hit testing and does not depend on iframe
focus.

Startup flags remain valid for coarse engine boot configuration only, such as
`--preview-widget`, `--demo none`, `--no-imgui`, or test fixtures. They should
not be used for editor owned content like the current layout's RML, RCSS, or Lua
source. The `--preview-widget` flag suppresses automatic loading of the default
runtime UI so the widget does not flicker from the game/sandbox layout to the
editor-provided preview document.

## Adding Editor To Engine Commands

Example: add `set-background-color`.

1. Add the typed message to `EditorToPreviewMessage` in
   `editor/src/shared/preview-protocol.ts`.

```ts
| {
    version: 1;
    type: 'set-background-color';
    requestId: string;
    color: { r: number; g: number; b: number };
  }
```

2. Update the runtime validator in `preview-protocol.ts`. Do not rely only on
   TypeScript; iframe messages are untrusted at runtime.

3. Add a method in `use-engine-preview.ts`.

```ts
setBackgroundColor: (color) =>
  send({ type: 'set-background-color', color })
```

4. Handle the command in `web/widget.html`.

```js
} else if (message.type === 'set-background-color') {
  Module._noveltea_preview_set_background_color(
    message.color.r,
    message.color.g,
    message.color.b
  );
  send({
    version: 1,
    type: 'command-result',
    requestId: message.requestId,
    ok: true
  });
}
```

5. Add a narrow exported C function.

```cpp
extern "C" EMSCRIPTEN_KEEPALIVE
void noveltea_preview_set_background_color(float r, float g, float b)
{
    if (noveltea::g_preview_engine) {
        noveltea::g_preview_engine->set_background_color(r, g, b);
    }
}
```

6. Add the exported symbol in `apps/editor_preview/CMakeLists.txt`.

```cmake
'_noveltea_preview_set_background_color'
```

7. Implement the engine method and renderer behavior.

Keep commands explicit. Do not add a generic JSON command interpreter.

## Adding Engine To Editor Events

Example: add `object-hovered`.

1. Add the event type to `PreviewToEditorMessage` in
   `editor/src/shared/preview-protocol.ts`.

2. Update `isPreviewToEditorMessage()`.

3. Add a C++ bridge declaration.

```cpp
void emit_object_hovered(
    const char* object_id,
    preview_bridge::NormalizedPosition pointer_position);
```

4. Implement the bridge in `engine/src/preview/preview_bridge.cpp` with
   `EM_JS`, `EM_ASM`, or an equivalent Emscripten mechanism.

Use `UTF8ToString` for C strings. Do not interpolate JSON manually from
arbitrary string data.

5. Call the bridge from engine logic.

6. Handle the event in React and/or Zustand.

```ts
if (message.type === 'object-hovered') {
  setLastPreviewEvent(message);
}
```

## Security Rules

- Use Electron IPC only for privileged setup, such as preview session creation.
- Use MessageChannel for live preview commands and events.
- Keep `contextIsolation: true`, `nodeIntegration: false`, and Electron
  sandboxing enabled.
- Do not expose `ipcRenderer`, generic `send`, generic `invoke`, filesystem
  APIs, or arbitrary HTTP server controls.
- Bind the preview server only to `127.0.0.1`.
- Do not use Electron `webview`, `BrowserView`, `WebContentsView`, native
  child-window embedding, WebSockets, or a separate backend service for this
  preview path.
- Validate all incoming protocol messages at runtime.

## WSL2 And WebGL Notes

When running the editor from WSL2, Electron may blocklist hardware WebGL or use
a weak GPU path. The editor main process currently opts into Chromium fallback
paths with:

```ts
app.commandLine.appendSwitch('ignore-gpu-blocklist');
app.commandLine.appendSwitch('enable-unsafe-swiftshader');
```

These are for the local development editor preview. The engine preview still
uses the normal Emscripten/bgfx canvas path.

### Detached Controller resource catalog

Interactive Stage, Composition and Room documents containing Controllers may include a
`controllerResources` projection. It is prepared from the admitted working
snapshot, and travels inside the existing opaque focused-document `data`
envelope. It includes compiled Asset, Script Module, Layout and Material
interface declarations, named cursor IDs, and read-only initial authored
gameplay evidence: scalar Global and entity Properties, definition summaries,
and Character and Interactable locations. Query-only records are source-fenced
independently of the rendering closure; they do not contribute executable
scripts or presentation assets. Message-valued Properties and live gameplay
state are not projected. Localization and spatial definitions are shared
with the document's render data. The native decoder rebuilds the canonical
feature-contract graph and rejects missing Controller Script Modules; the catalog
does not grant gameplay mutations or bootstrap execution authority. Static CLI
render documents never receive this execution catalog. Its presence alone does
not mount or tick a Controller.


### Declarative Model Asset audition

The source-pinned Model Asset preview accepts optional logical `morphWeights`,
`nodeVisibility`, and named `layers` in addition to its scene selection. Layers
declare clip, layer, blend policy, mask, rate, loop mode, pause and optional
`fadeMs` (0–10000); named layers and the legacy single clip ordinal cannot be
combined. Native preparation resolves selectors against the same prepared asset
and scene as the synthetic Model attachment. Only the resolved fade policy
travels separately in the focused Stage document's `previewInputs.modelLayers`.
No audition state is written to Project records or Save data.

Live audition publications retain compatible clip phases and use ModelPlayback's
disposable layer crossfades. A changed asset or scene starts fresh. Fixed-time
samples instead use the declared clips without transition history, so scrubbing
is independent of the order of earlier preview requests.

Model and Model Character audition may additionally supply
`expressionWeights` (named VRM expressions in the range 0–1) and
`externalVrma: { assetId, clip }`. The external animation is a pinned resource
dependency of the transient preview, and native preparation resolves it through
the same humanoid binding and retargeting rules as authored clips. Model Asset
auditions cannot combine an external clip with local clip selections.

Spatial focused previews accept `springBonePreview: 'neutral' | 'live'`
(default `neutral`). Edit and fixed-time Scrub always use the evaluated upstream
pose without retained spring state and with MToon UV time zero. Explicit Live
Play advances the normal native presentation clocks; the live spring policy
enables the existing fixed-step solver, whereas neutral does not. In Live
Paused the gameplay clock stops but the unscaled presentation clock continues.
Compatible Stage edits, including expression and transform changes, preserve
model playback and secondary physics in place. A full replacement, such as
a change of model asset or preview mode, resets them. The viewport's selected
gaze and IK target helpers are transient Edit overlays.

### Declarative Model Character audition

The `character-preview` focused root accepts the Character identity, Profile,
Pose, Expression, optional Appearance, Idle and Gesture, display preference,
sample time and optional speech level (0–1). It is restricted to Model-backed
Profiles; legacy layered 2D Character previews keep their original path.
The native preparation service pins the Character graph and constructs a private
compiled camera/anchor Stage and cast. The presenter builds a fresh inert
SessionState and resolves the cast through RoomStageProjection; no project
bootstrap or gameplay Lua is executed. Gesture selection uses the normal
Character Gesture contract and samples its finite clip and fade envelope, but
never emits gameplay cues. Live speech uses only the declared synthetic signal.
Fixed-time scrubbing and omitted speech levels keep automatic speech and blink
neutral. All audition values and clocks are disposable, never authored or saved.

### Focused Controller playback

Stage, Composition and Room Preview expose an independent Controller toolbar. Edit,
document replacement and timeline sampling retire the disposable Controller
VMs and restore the authored Stage. Neutral previews never mount Controllers.
Play starts a detached host, with a scoped read-only query provider and a
preview-local clock. Pause freezes that clock and clears input; Play without
new inputs resumes the same host. Reset retires transient occurrences and
controller samples. The Activity contract declares input types rather than
authored defaults; the toolbar starts with editable type-appropriate sample
values. Room Preview runs mounted Controllers without a modal Activity contract.
No Activity completion enters the gameplay Flow scheduler.

The V1 `set-focused-controller-mode` command carries the admitted focused
document generation, a monotonically increasing request sequence, an action
(`play`, `pause`, or `reset`) and, for a new Play, a compiled typed input map.
The native decoder and presenter reject stale generations, duplicate sequences,
invalid input types and attempts to play static documents. Native
`focused-controller-state` events report the generation and authoritative
mode (`neutral`, `live-play`, `live-paused`), plus a terminal Activity
settlement and its typed scalar payload where applicable. An Activity
settlement freezes the preview rather than navigating to a gameplay branch.
The renderer ignores state events from other document generations.

Inspect reads the native DevTools report, including Controller mode, transient
Stage nodes, and fault quarantine details. Console and Trace retain native
read-only mutation rejection diagnostics, local Composition signals and
Activity settlements. Refresh requests a new snapshot; the inspector also
refreshes on mode changes.

Controller SFX use only admitted audio assets and preview-owned resource
leases and voices. Explicit Play with audio assets lazily enables the host's
audio device; ordinary authoring previews do not initialize it. Pause freezes
both clock domains, and Reset, replacement, or host deactivation retires all
preview voices and leases. The initialized device is retained until host
shutdown.

An admitted focused working preparation overtaken by a newer working revision in the same
Project session returns a superseded disposition without publishing resources. The coordinator
retains its last acknowledged preview and processes the next desired revision. Project/session
changes and invalid source evidence remain errors.

### Preview keyboard ownership

Authenticated interactive frames (including the Settings viewport demo) retain keyboard input. Passive visual previews forward only bound global, workbench and window modifier chords. Edit frames forward editor commands, while the viewport input owner handles viewport commands using the required effective binding map in each edit configuration. Bare Escape cancels an active gesture independently of that map; idle selection clearing uses the configured Cancel binding.
