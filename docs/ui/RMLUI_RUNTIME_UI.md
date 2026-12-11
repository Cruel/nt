# RmlUi Runtime UI

## Role

RmlUi is the general runtime UI layer. `RuntimeUI` is an engine-private publication adapter and
action gateway host for the shared `noveltea` data model, typed Layout events, and specialized custom
elements; applications use the public `Engine` facade instead.
Its private `RmlUiHost` owns RmlUi initialization and shutdown, system/file/render interfaces,
lifecycle-keyed contexts, clocks, SDL input translation, resize, and render submission. `RuntimeUI`
remains a presentation adapter only and is declared under `engine/src/ui/rmlui/` rather than the
application-facing include tree.

The backend-neutral runtime publishes one coherent `runtime::RuntimePublication`. `RuntimeUI` binds
its gameplay-UI view to RmlUi, consumes ordered runtime events, and sends closed
`RuntimeInputMessage` values through a host-provided callback. It never stores a runtime-session
pointer or owns Flow state, mutable gameplay state, compiled gameplay JSON, saves, presentation
operations, or completion queues.

RuntimeUI is a one-way publication consumer. It has no public typed-view or diagnostic read-back
API. Engine shell, preview, recorder, debugger, and protocol consumers retain the final
`RuntimePublication` at the host boundary and consume its gameplay view, presentation snapshot, and
observations directly.

Borrowed RmlUi document, element, and data-model pointers are not part of any application-facing API.
Backend-native inspection is limited to the private playback/test adapter; production engine callers
use stable document IDs and typed adapter operations.

## Data Model, Typed Views, and Inputs

`RuntimeUiDataModel` owns stable RmlUi-private projection storage for `project.*`, `gameplay.*`, and
`shell.*`. Every RuntimeUI-created RmlUi context attaches a context-local model named `noveltea`
before any document in that context is loaded. Full documents and Fragments opt in explicitly with
`data-model="noveltea"`; system role is not required and does not inject hidden model attributes.

The private `RuntimeUiActionGateway` consumes exactly one revisioned `RuntimeUiGameplayValues`
subview plus the current published shell-slot availability summary. It owns stale-revision rejection,
current gameplay-view retention, `Game.ui.*` installation, typed action validation (including exposed
save-slot membership and occupied load targets), mounted-Layout gameplay admission, ordered event
capture, and typed gameplay input/shell-command dispatch through the host-provided seam. RmlUi model
callbacks and equivalent Lua helpers converge on these same named native action methods rather than
duplicating validation.

Both SDL input and private selector playback capture typed actions while RmlUi dispatches the
originating event. Playback submits the captured inputs only after the event and its Layout
capability scope return, before the caller settles the next frame. Host publication or Layout
reconciliation must not run inline from a data-event callback: it may remove the document/context
and destroy the expression/controller that RmlUi is still executing.

`Game.startup_context()` is a loaded-session snapshot, not transient gameplay-view storage.
Clearing a stale UI subview during runtime replacement must retain the newly installed startup
context while Layout assets/publication are pending. `GameHost` resets it explicitly when detaching
the loaded session. This keeps repeated HUD show callbacks from treating a scenario launch as a
fresh home launch while additional Layouts load.

RuntimeUI projects Scene/Dialogue choices, Room exits/placements/controls, inventory, Text Log,
selection, Continue state, title metadata, settings/checkpoint/save-slot shell state, and other
ordinary UI values through the data model. RML authors its own loops, visibility, labels, classes,
attributes, styles, and callback bindings. There is no selector/index compatibility protocol or
generic controller-command adaptation; invalid or stale IDs/messages fail at the typed boundary.

Inventory rows project exact Interactable Instance and origin Definition identity, quantity,
stackability, presentation, and enabled/visible state for one owner-qualified Inventory. Activating an
Inventory row sends the same exact Interactable subject used by Room activation; RuntimeUI never
creates an aggregate Item/Stack subject. `Present Inventory` chooses its Layout through explicit
command override, Project default, then built-in compact fallback while preserving the exact Inventory
reference in the Mount inputs.

The contextual Verb Menu is distinct from the Command Builder. Opening it presents the resolved Verb
Offers for one exact subject; a multi-slot choice may then begin Command Builder capture. Contextual
Inventory/Verb/Layout mounts may carry the immutable activation Trigger Context, so authored Layouts
can anchor from pointer/source bounds without retaining DOM or world handles. Their occurrence-safe
Mount Context supplies self-dismiss and explicit child presentation; child lifetime follows the exact
parent occurrence, while the captured activation geometry remains independent of that parent/source
lifetime. Ordinary Inventory presentation participates in its replacement group, while an explicitly
contextual child Inventory may coexist.

The exact field and callback schema is defined in `docs/ui/RMLUI_DATA_MODEL_CONTRACT.md`.

## Custom Components

C++-backed custom elements are limited to the cases where ordinary data binding is insufficient:

- ActiveText keeps parsed rich text/data for the direct text renderer;
- MapView preserves strong Map/Room/Location/Connection/Exit IDs, normalized pointer geometry, and
  semantic accessible targets while keeping open/mode/focus/pan/zoom local to each element
  occurrence.

Text Log is ordinary data-driven RML over `gameplay.text_log.entries`; there is no current
`nt-text-log` component. Complex runtime widgets should use C++-backed RmlUi components only when
generic RML/data binding is insufficient.

## Rendering and Assets

The RmlUi bgfx adapter owns texture/material/render submission details. RmlUi `shader()` decorator Materials are submitted through the generated `rmlui-decorator` Material contract: projection, transform, translation, and the decorator texture are renderer-owned; the texture occupies its reserved stage with fixed clamp/linear sampling and cannot be supplied by authored Material texture data. The adapter and Material preview both use the contract's premultiplied-alpha composition convention. The asset-backed file interface resolves logical paths through `AssetManager`. Runtime layouts and their referenced assets/materials are collected by the compiled resource/package path.

Each rendered context has one explicit logical/raster contract. `RmlUiHost` owns the authoritative
`ResolvedContextMetrics` and passes the active context record's exact metrics to its plane adapter
immediately before `Context::Render()`. The adapter never independently derives a baseline context.
At the 100% baseline, RmlUi receives reference-sized logical dimensions, actual native UI
framebuffer dimensions for media queries, the native logical-to-raster ratio as its DP ratio, text
scale `1.0`, and the same scalar as the context-local font raster scale.

Font raster scale changes only glyph resources. The NovelTea RmlUi extension keeps logical font
metrics, advances, wrapping, and hit-test geometry at the authored size while the default FreeType
engine keys exact handles by logical and raster size and builds atlas pixels at the requested native
density. Density changes use `ReleaseFontRasterResources()` to discard stale density-specific font
resources without semantically dirtying text layout. This bounds exact-size cache growth to the
currently active density set.

Raster-origin snapping is owned by the NovelTea adapter submission boundary after logical-to-raster
transformation. It may snap a submitted run/geometry origin as one unit; it does not round glyph
advances or alter input coordinates. `rmlui-bgfx` remains generic and receives the configured
logical dimensions, framebuffer dimensions, projection scale, viewport, and scissor mapping.

The host also supplies an explicit final-output framebuffer for capture frames. During an ordinary
frame, non-debug RmlUi planes resolve to the normal final presentation target unless a transition or
postprocess surface has more specific ownership. During a screenshot capture frame, those same
non-debug planes resolve to the screenshot scene target so the captured presentation includes runtime
UI exactly once. Transition-local and postprocess-local targets retain precedence. The Debug plane is
never redirected into the screenshot target, so host/debug overlays remain outside captured game
content.

ActiveText may use the direct bgfx text renderer while remaining driven by the same typed published
state.

The ActiveText presenter obtains its system font exclusively through the asynchronous typed asset
path. It records the source generation for its pending request or retained lease, compares that value
with `AssetManager` during refresh, and releases/reissues the request after compiled-project font
configuration or project replacement advances the generation. Initialization order is therefore not
relied upon to keep the font alive.

Runtime locale changes keep mounted documents and their local/focus state intact. The owner-frame
transition first prepares the target font environment, then commits the typed runtime publication and
Message locale together; failure before commit restores the previous font fallback ordering and
leaves the previous active locale authoritative. The repository-owned RmlUi extension exposes
`SetFallbackFontFamilies(...)`, which replaces fallback priority among already-loaded families
without recreating contexts or documents. After a successful commit, RuntimeUI rebinds localization
and re-realizes every mounted `<nt-tr>` occurrence in place, causing live bound arguments to be read
again from the current data model. ActiveText uses a semantic occurrence key rather than realized text
bytes: locale replacement keeps playback instance, elapsed effect time, alpha/fade state, and
normalized overall reveal progress, then reshapes the new text and derives its current page/local
reveal from that normalized progress. Active Dialogue text is re-realized in place; already-crossed
semantic Cues stay consumed while pending Cues use the target locale's positions. The shell model
publishes pending and completed success/failure state for custom Settings Layouts.

## Universal RCSS Baseline

Every RmlUi `ElementDocument` instantiated through NovelTea's RuntimeUI document registry receives
two engine-owned baseline stylesheet layers before any template or document-authored RCSS:

1. `system:/ui/baseline/rmlui-html4.rcss` is a frozen verbatim copy of the stylesheet block from
   RmlUi's recommended HTML style sheet documentation.
2. `system:/ui/baseline/noveltea.rcss` contains NovelTea-specific universal defaults layered above
   that imported baseline.

The resulting cascade order is `RmlUi HTML4 -> NovelTea -> template RCSS -> document RCSS`. This
applies equally to built-in system documents, project Layouts, fragments after hosting, focused
previews, and internal RuntimeUI utility documents. Authors do not need to and should not explicitly
link either baseline file; ordinary authored RCSS overrides the baseline normally.

RuntimeUI parses the two immutable baseline assets once per UI session. Each loaded document receives
a fresh combined `StyleSheetContainer`, so media-query compilation remains document/context-local.
Failure to obtain or parse either required baseline prevents RuntimeUI document loading rather than
silently rendering without the contract.

The imported RmlUi file comes from
`https://github.com/mikke89/RmlUiDoc/blob/23cc335d8c67c12c706dee4b8ddec9416e4c4280/pages/rml/html4_style_sheet.md`
(the stylesheet code block; upstream file commit dated 2024-06-06). Its NovelTea copy has SHA-256
`6d29abc4a959f14dac3041ecce498c0aac98cbd9e141951c5749e12a02542d05`, enforced by a CTest check.
Do not modify that file for engine-specific styling; put such changes in `noveltea.rcss`. Refreshing
the upstream baseline is an explicit compatibility change and requires updating the pinned
provenance and hash together.

## Layout Events and Lua

Layout events use Lua bound directly to the active `runtime::RuntimeCapabilitySet`. Do not expose
arbitrary project or save JSON, dispatcher/controller pointers, or a second gameplay binding table.

Each realized document retains its typed mounted owner. RuntimeUI isolates gameplay-owned and
shell-owned documents into distinct authority contexts even when plane, clock, and input policy are
otherwise identical. While RmlUi dispatches an event for one context, RuntimeUI installs the
engine-issued `GameplayLayoutEvent` or `ShellLayoutEvent` capability set into `ScriptRuntime`, then
clears it immediately after dispatch. The sets are reissued after runtime
generation changes such as reset or load. Gameplay Layout events may use the admitted scoped
presentation, audio, state, and input commands without yielding. Shell Layout events remain
restricted to shell-safe game/save commands and cannot mutate gameplay presentation or variables.

Reusable gameplay Layout Mounts are isolated one occurrence per RuntimeUI lifecycle context even when
their plane, clock, input policy, and gameplay authority are otherwise compatible. RuntimeUI retains
the semantic `PresentationOwner`, stable Mount key, occurrence token, resolved read-only inputs, and
connected signal IDs beside the realized document; none of those identifiers are inferred from DOM
structure. During that document's event dispatch `Game.mount_context()` resolves the exact Mount.
`context:input(name)` reads the latest published typed value. `context:signal(name, payload)` sends a
semantic `LayoutSignalInput` through the normal runtime input sink; SessionState performs the final
owner/key/occurrence, connection, field, required-field, and type checks. Unload removes the context,
and replacement/load reconstruction receives a fresh occurrence token so delayed DOM events cannot
address the new realization.

System Layouts use the typed `Game.shell` table. It provides start/pause/resume, settings, save/load,
text-log, licenses, confirmation, return-to-title, quit, and optional debug-overlay commands. UI and text scale
have independent `set_ui_scale(value)` and `set_text_scale(value)` bindings; built-in settings Layouts
also use typed minimum/default/maximum bindings backed by the loaded project's exact policy ranges.
`Game.shell.state()` returns a read-only typed projection containing the current shell screen,
effective `ui_scale` and `text_scale`, the loaded-project accessibility policy, checkpoint readiness
and replay distance, retained-checkpoint/thumbnail status, and typed save-slot metadata. It does not
expose encoded save bytes, checkpoint ownership, a mutable JSON document, or a runtime-session
pointer. Built-in menu documents hide a scale control when its project policy disables it.
Project-authored system Layouts are resolved and mounted through the same policy path.

Hide UI is disposable RuntimeUI presentation state. It suppresses Game HUD, Dialogue, Scene Text
and Scene Choice documents, including authored replacements, independently of their mounted
visibility. Suppression and restoration do not dispatch authored Show/Hide lifecycle events or
submit gameplay inputs. Stages continue rendering and advancing their normal clocks. The host
input router gives hidden-UI restoration priority over gameplay and consumes the restoring
mouse, touch or key sequence (including Android Back). Shell entry and gameplay-session
replacement clear the suppression.

Auto-Advance and Hold/Toggle Skip share a disposable host playback controller. A line
occurrence is identified by the accepted session generation, input-wait handle and text
locale, rather than its authored segment ID or displayed string. Auto waits for the current
page's pacing completion and, if configured, the active line's Voice operations before
counting the configured delay on the gameplay clock. Voice activity is sampled by exact
operation ID from the audio adapter; a completion for an earlier wait cannot satisfy a
new wait. A voice-locale-only change preserves the existing operation and delay identity.
Auto and Skip advance via ActiveText's normal page/Continue admission, not the headless
FastForward command. Skip uses the active profile's authored seen identity, including
opt-out and explicit keys, and never chooses an option. Toggle Skip resumes after a Choice
only if the setting permits it and a choice selection was accepted. Opening a Shell screen
or leaving VN gameplay cancels the controls; manual Continue cancels Auto. These controls
do not serialize into checkpoints or change Rollforward availability merely by toggling.

The built-in Dialogue Layout includes the `nt-vn-controls` strip. A host-owned GameUi
fallback document supplies the same controls plus Next during Scene Text or when the
foreground authored Layout lacks a visible `nt-vn-controls` element. Authored Layouts
can provide their own complete strip using that ID and the existing RmlUi callbacks,
including `ui_vn_control('auto_advance')`, `ui_vn_control('skip_toggle')`, and
`ui_vn_control('hide_ui')`. The fallback is not a persisted Layout mount; Hide UI and
Shell entry suppress it along with the normal gameplay controls.

Licenses use the existing engine-owned AssetManager namespaces `system:/licenses/` and
`project:/licenses/`, not Lua filesystem access. The indexes are schema-checked, entries are
path-confined, and selected text is limited to one MiB and hash-verified before being published
through `shell.licenses`. RmlUi data binding renders its text literally rather than as RML.
Missing target engine inventories remain visibly unavailable instead of substituting other targets.
In editor Play preview, the prepared runtime package's Project notice index and physical source
texts are staged into the usual `project:/licenses/` namespace before the compiled project loads.
For exported Web players, target-specific engine notices are shipped as static system assets and
preloaded into the Emscripten system filesystem before the native player starts; the viewer never
fetches or parses these assets itself. The offline service worker caches that verified target set.

System role owns lifecycle, mounting, input/pause policy, and shell routing, not a separate DOM
population contract. The gameplay-owned `command-builder` role is the exception with a dedicated
semantic lifecycle: runtime publishes an occurrence token, captured subject revisions, and exact
watched-reference snapshots while the default RuntimeUI adapter retains only its transient partial
Draft. Subject activation during an occurrence is captured instead of executing ordinary exploration;
the default Draft can remove a bound slot for recapture and immediately resynchronizes its exact watch
set. Runtime rejects watch/submission subjects that were not semantically captured for the active
occurrence. Final confirmation sends the complete named bindings back through the occurrence-bound
runtime input, which revalidates source authority and the live command before Interaction Flow begins.
Project-authored replacements use the same publication and occurrence lifecycle, retain their own
Draft state, and use the generic `Game.ui.begin_command_builder`, `set_command_builder_watch`, and
complete `submit_command_builder` transport to report exact references and submit named bindings.
Built-in and project-authored documents in any RuntimeUI context can read the same `noveltea`
projection when they explicitly opt in. Copying a built-in RML/RCSS document into a
project Layout therefore preserves its declarative behavior as long as the copied model bindings and
typed callback expressions are retained; changing or removing an authored ID has no native
population consequence.

The world renderer remains the sole owner of Room and Scene backgrounds. Ordinary runtime UI state
does not use native `GetElementById()` population or generated choice/navigation/object/inventory/
save/load/text-log subtrees. Document reload and lifecycle-context recreation attach `noveltea`
before document load and reuse the latest projection state.

RmlUi source URLs use the mounted logical asset namespaces. Engine-owned fallback resources use
`system|/path`, which the file interface resolves to `system:/path`. Project Layout resources use
`project|/path`, which resolves to `project:/path`. A project image referenced from RML must also be
declared in the Layout's image dependencies so focused preview and package assembly include it. The
dependency declaration closes the resource graph; it does not rewrite an Asset ID into a URL inside
the RML source.

`docs/ui/RMLUI_DATA_MODEL_CONTRACT.md` is the authoritative inventory of the exact `noveltea` field
schema, model callbacks, projection semantics, and current custom-element exceptions.

Changing effective runtime scale values updates existing RmlUi contexts in place. The host applies
layout dimensions, media dimensions, DP ratio, text factor, and font raster scale before the next
context update and releases global font raster resources at most once. It does not recreate mounted
documents, reset gameplay, replace Layout identities, clear focus, or replace native document
listeners. Context scale-domain inheritance is added separately by the scale-domain workstream.

`RuntimeLayoutManager::evaluate_input_policy()` selects the strongest visible mounted input policy,
using plane, local order, and instance identity to break equal-policy ties. RuntimeUI groups mounted
documents by presentation plane, semantic composition group, contiguous compatibility run, clock
domain, input mode, mounted-owner authority, and effective UI/text scale domain. SDL events route
from the top visible context downward. A consumed event or modal context stops lower presentation
delivery; a block-gameplay context still permits lower presentation handling but blocks later
gameplay fallthrough through the mounted-policy admission result. Layout-originated
`Game.ui.*` gameplay commands use that same admission result; trusted lifecycle and acknowledgement
paths do not. Escape unmounts the topmost dismissible instance through its recorded owner, while a
higher non-dismissible modal shields lower Layouts.

### Built-in debugger

Devtools builds initialize RmlUi's built-in Debugger on a dedicated Debug-plane host-space context
after normal RmlUi/font setup. Its context dimensions equal the SDL host logical surface, its render
viewport is the complete host framebuffer, and pointer input is expressed in host logical coordinates.
It therefore does not inherit the Project reference frame, fitted game viewport, Project UI/text
scales, or the inspected Layout's scale policy. Host logical-to-framebuffer scale is used for raster
and font resolution only; the debugger's density-independent `dp` ratio is separately configurable by
devtools. Non-devtools builds do not initialize or expose it. The host retains the selected inspected
context independently from visibility. Hiding leaves that selection remembered while detaching the
inspection hook. Hiding explicitly hides the debugger-owned menu/info/log/data-model documents
because upstream `SetVisible(false)` only hides the menu.

Debugger-owned UI is not a NovelTea Layout. While visible, its dedicated host context receives input
before authored presentation contexts and does not pass debugger interaction through Layout-event
admission. A consumed debugger event stops lower presentation delivery through the normal front-to-back
RmlUi routing rule. Tooling commands still address inspected contexts by their exact internal RmlUi
context name, but Devtools Snapshots also publish a human-facing context label derived from the
presentation plane and mounted Layout/document identities. Native ImGui and editor Play tooling show
that label while preserving the internal name as the command identity. The dedicated debugger host
context itself is not offered as an inspectable runtime context.

### Cursor arbitration

RmlUi contexts do not mutate the native cursor. Their `cursor` callbacks publish transient desired
cursor state into the engine-owned cursor authority, which keeps request state separate from current
eligibility. RuntimeUI derives RmlUi eligibility from the same front-to-back pointer routing described
above, so a consumed or modal context shields lower cursor requests while a click-through context with
no cursor request leaves lower eligible requests available. Across request classes, the winning order
is frontmost eligible Layout-Mount Lua, admitted Runtime Session gameplay Lua, frontmost pointer-owning
RmlUi/RCSS, world Hotspot, Project Default, then native default. Native realization reports the
presentation it actually accepted back to the authority, so private test/debug inspection exposes the
true effective cursor and winning source/owner rather than a failed desired custom cursor.

Layout Lua uses the same `noveltea.presentation.cursor` API as gameplay Lua, but RuntimeUI attributes a
call made during Layout invocation to the exact live Mount occurrence rather than the Runtime Session.
A Mount request is retained while that occurrence is hidden, becomes eligible whenever it is visible
(regardless of `input: None`), and is discarded when the occurrence is replaced or unmounted. Visible
Mount requests arbitrate in deterministic front-to-back presentation order; they therefore outrank a
Runtime Session cursor without relying on call timing. Gameplay-owned cursor intent is itself eligible
only while Layout policy admits gameplay input, so a blocking shell/modal Layout suspends it and closing
the blocker reveals the same retained gameplay request again. `clear()` affects only the inferred owner.

The current native semantic vocabulary is `default`, `pointer`, `text`, `wait`, `progress`,
`crosshair`, `move`, `not-allowed`, `ns-resize`, `ew-resize`, `nesw-resize`, and `nwse-resize`.
Project cursor settings may override the semantic `default` and `pointer` targets and register reusable
named color cursors. A named RCSS value resolves through that Project registry; its source physical
Image Asset is eagerly prepared with the active Project and remains globally reachable even when no
Layout declares the image as a dependency. Focused Layout preview stages the same named registry and
source artwork explicitly, so `cursor: <named-id>` has the same resolution there as at runtime. If a
custom cursor cannot be decoded or realized, RuntimeUI records a typed diagnostic and the SDL realizer
uses the semantic native fallback instead of failing gameplay. Lua `default` and `pointer` use the same
Project semantic overrides as RCSS rather than bypassing customization.

`none` means hidden cursor and `auto` contributes no RmlUi request; legacy/private RmlUi spellings are
translated before publication. Pointer leave, focus loss, and movement into presentation bars clear
only transient RmlUi eligibility. A retained pointer position is re-evaluated during frame settlement,
so visibility, policy, or presentation changes can change the winning cursor without requiring fresh
physical mouse movement.

Native system-cursor creation, visibility, color-cursor creation, and `SDL_SetCursor` calls live only
in the SDL cursor realizer under `engine/src/platform/sdl/`; RmlUi's SDL system interface is limited
to translating the RmlUi callback into engine cursor intent alongside its clipboard/text-input
responsibilities. Equivalent custom requests from named cursors, RCSS images, Hotspots, and Lua all
reach this shared realization/cache path rather than source-specific native backends. Cache identity is
normalized to the resolved logical image plus realized dimensions, sampling, and realized hotspot, so
source-specific request metadata does not duplicate an equivalent native cursor. Cursor pixels and
hotspots remain in native image-pixel space; Project reference resolution and UI/text scale do not
rescale them, while downscaling maps and clamps a valid source hotspot inside the realized image and
SDL/platform DPI behavior remains authoritative.

Desktop and Web keep the same authored cursor contract and SDL-backed realization boundary. A platform
that refuses a custom cursor falls back diagnostically instead of invalidating gameplay, and a
pointerless/touch-only environment may effectively make native realization a no-op while semantic
cursor requests remain valid. Cursor handles and effective/native realization state never enter
gameplay, Runtime Session, save/checkpoint, recorder, or RmlUi document state.

## Lifecycle Domains

`RuntimeLayoutManager` owns typed mounted-instance policy and deterministic plane/local ordering. The
private RmlUi host creates contexts only for compatible plane/clock/input/owner/scale-domain runs
requested by RuntimeUI's document policy path. A new contiguous compatibility group is created when
a different lifecycle or scale policy is interleaved between otherwise compatible documents, while
the semantic composition group remains unchanged. The final context order can therefore reproduce
arbitrary mounted order without creating one context per document by default. Scale domain is an
identity discriminator only and is excluded from presentation sorting. The host
selects the engine's gameplay or unscaled absolute clock before every update, render, and routed input
dispatch. Frozen gameplay documents retain their animation time while unscaled menus continue. Each
presentation plane has a reserved bgfx view range; direct ActiveText sits above GameUi documents and
below menu/modal planes.

`PresentationLayoutReconciler` maps presentation-snapshot records to logical mounted instances, and
`LayoutRealizer` alone materializes compiled Layout documents and fragments through `AssetManager`.
The Layout `script.enabled` setting controls only the dedicated `layout.lua` component injected by
`LayoutRealizer`. It is not a whole-document script kill switch: authored RML event attributes,
inline or external `<script>` elements, templates, and their listener/load strings remain part of
the RML document whenever that document is mounted.
Policy replacement recreates realization in the target context while retaining NovelTea identity,
visibility, callback listeners, and focus by element ID.
Document/style reload recreates every built-in, custom, fragment, and memory-backed document in its
recorded lifecycle context, restores ordering and visibility, rebinds listeners, and renders from the
already-current `noveltea` projection. Borrowed RmlUi pointers remain private backend state rather
than facade contracts.
## Presentation boundary

`RuntimeUI` is not the presentation/audio operation broker. It remains the RmlUi publication/event
consumer and typed input source. `GameHost` dispatches the runtime session, routes the desired
presentation snapshot to `RuntimePresentationBridge`, applies the gameplay UI view, delivers events,
flushes backend work, and queues exact completion inputs for a later non-recursive dispatch.
Lifecycle, total ordering, checkpoint barriers, backend retry, and terminal decisions belong to the
coordinator. ActiveText reveal and fade are coordinator-owned causal phases advanced from gameplay
time, except at a locked Dialogue beat, where the committed semantic cursor
is reconstructible and the remaining pause timer is disposable. Independent
causal audio or presentation barriers still prevent checkpoint capture.
Local hover/focus/CSS animation remains disposable.
