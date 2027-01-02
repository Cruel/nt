# RmlUi Runtime UI

How `RuntimeUI` hosts RmlUi: documents, contexts, input, scale, styles, Lua events and cursors.
Start at the [runtime UI guide](OVERVIEW.md). Model fields are in the
[data model contract](RMLUI_DATA_MODEL_CONTRACT.md), and Layout records are in [Layout](../engine/LAYOUT.md).

## Publication and actions

- `RuntimeUI` receives one gameplay view per `RuntimePublication`. It never holds a session pointer, Flow
  state or save data, and nothing reads its view back. Preview, recorder and debugger use the publication
  itself.
- `RuntimeUiDataModel` copies the view into the `noveltea` model. Each context gets the model before it
  loads a document, and documents opt in with `data-model="noveltea"`.
- `RuntimeUiActionGateway` checks every action: revision, IDs, save slots and Layout input policy. Model
  callbacks and `Game.ui.*` share its methods. A stale ID is rejected. It is never mapped to something
  similar.
- Actions raised during an RmlUi event are queued, and sent after the event returns. Publishing inside the
  event could destroy the document that RmlUi is still running.
- An Inventory row acts on the exact Interactable Instance, as a click in the Room does. There is no
  combined item or stack subject.
- Room descriptions are shown once per visit as ActiveText. That state is not saved.
- RmlUi pointers stay inside `engine/src/ui/rmlui/`. Other code uses document IDs and typed calls.

## Contexts, order and input

`RuntimeLayoutManager` orders mounted Layouts by plane and local order. `RmlUiHost` creates one RmlUi context
for each run of neighbors that share plane, composition group, clock, input mode, owner and scale domain.
`LifecycleContextKey` in `rmlui_lifecycle.hpp` is that list. Reusable gameplay Mounts always get their own
context, so their Lua state and signals stay apart.

- Each plane has its own bgfx views. ActiveText draws above Game UI and below menus and modals.
- Gameplay Layouts use the gameplay clock, so they freeze during a pause. Menus use unscaled time.
- Input goes from front to back. A consumed event or a modal context stops there. `block-gameplay` lets
  lower Layouts react, but not the game.
- `evaluate_input_policy()` picks the strictest visible Layout. `Game.ui.*` obeys the same result.
- Escape closes the top dismissible Layout. A modal in front that cannot be dismissed protects those below.
- Focus on the context root or on a document body is not keyboard capture. Only a focused element in a
  visible document takes keys from the game. RmlUi keeps focus on an element after it is hidden, so the check
  includes the element and its parents.
- A LayoutSurface panel owns at most one captured `(document occurrence, pointer, button)` at a time; a
  second contact cannot move hover, replace capture or complete the press. `RmlUiDocumentRegistry` assigns a
  monotonic instance ID so replacing a panel under the same name never inherits hover, capture or focus.
  Deliberate primary activation focuses a visible control separately from hover, routes keyboard/text input
  to the focused panel context (below DevTools, pointer lock, Shell menus and Hide UI), and clears held
  input on handoff. Escape cancels capture, blurs the panel, restores prior eligible focus and consumes its
  release before dismissal or Exploration. Panel leave, touch cancellation, loss of focus/admission/owner,
  suspension and window leave cancel capture without firing a click; passive Save, unrelated publications
  and rejected candidates preserve live capture, while Load or Rollback clears disposable input.
- A camera feed that forwards input has the same capture and focus rules, but `RuntimeUI` only maps the
  point. The host delivers the event to the producer's Stage Controllers. See
  [Forwarded input](LAYOUT_MOUNTS.md#forwarded-input).
- Menus block gameplay input. The exceptions are rollback and rollforward from the Pause and Text Log screens,
  and jumps from the Text Log. `HostInputRouter` admits them, and the runtime still checks the target.
- Reloading a document, or changing its policy, keeps its Mount identity, visibility, listeners and focus
  by element ID.

## Scale and drawing

`ResolvedContextMetrics` holds a context's logical size, framebuffer size, scale and text factor. The host
sets it before update and render. The adapter never works it out itself.

- UI and text scale changes update contexts in place. Documents, focus and gameplay are kept.
- Font raster scale changes glyph sharpness only. Wrapping, advances and hit areas keep the authored size.
  Old glyphs are freed with `ReleaseFontRasterResources()`.
- `rmlui_bgfx_noveltea_adapter.cpp` may snap a whole run of text to pixels, but never single glyphs.
- Screenshots include the runtime UI once, and never the debug plane.
- RCSS `shader()` Materials follow [Material](../engine/MATERIAL.md).
- Room and Scene backgrounds belong to the world renderer, never to a Layout.

## Baseline styles

Every document gets two engine style sheets before its own: `rmlui-html4.rcss`, then `noveltea.rcss`, in
`engine/assets/system/ui/baseline/`. The full order is baseline, NovelTea, template, document. Layouts must
not link them. If either is missing, no document loads.

The baseline makes `body` ignore the pointer and turns it on again for the elements directly inside. Empty
space in a Layout therefore lets clicks through, unless an element covers it or the input mode blocks them.

`rmlui-html4.rcss` is an exact copy of
[RmlUi's HTML4 style sheet](https://github.com/mikke89/RmlUiDoc/blob/23cc335d8c67c12c706dee4b8ddec9416e4c4280/pages/rml/html4_style_sheet.md),
and a test checks its hash. Put engine styles in `noveltea.rcss`. To take a newer copy, change this link and
the hash in `tests/cmake/rmlui_html4_baseline_hash.cmake` together.

## Asset URLs

- `system|/path` is an engine file under `engine/assets/system/`.
- `project|/path` is a Project file. Declare the Asset in the Layout's dependencies too, or previews and
  packages will miss it. The declaration does not turn Asset IDs into URLs.
- Relative URLs start from the document.

## Layout events and Lua

While RmlUi runs an event, `ScriptRuntime` holds the capability set of that document's owner, either
`GameplayLayoutEvent` or `ShellLayoutEvent`. While a Stage Activity runs, gameplay Layouts get the read-only
`ActivityLayoutEvent` instead. It is cleared right after. Shell Layouts can use `Game.shell` for
menus, saves and settings, but cannot change gameplay. A Layout never gets project JSON, save bytes or
session pointers. Functions are listed in the [Lua binding reference](../runtime/LUA_BINDING_REFERENCE.md).

- `Game.mount_context()` returns the current Mount. `context:input(name)` reads its latest published value.
- `context:signal(name, payload)` sends `LayoutSignalInput`. The session checks owner, Mount, occurrence,
  connection and field types.
- Every new Mount gets a new occurrence token, so a late event cannot reach its replacement.
- `script.enabled` controls only the Layout's `layout.lua`. Event attributes and `<script>` in RML still
  run.

## Contextual menus

The Verb Menu shows the resolved Verb Offers for one subject. Choosing a Verb that needs more subjects
starts the Command Builder. A contextual Mount keeps the click position and source bounds it was opened with,
even if the source disappears. A child Mount closes with its parent. `Present Inventory` takes its Layout
from the command, then the Project default, then the built-in one.

## Command Builder

The gameplay session owns the occurrence and the watched references. The Layout owns only the unfinished
draft. While it is open, clicking a subject fills a slot instead of starting an Interaction.

`Game.ui.begin_command_builder`, `set_command_builder_watch` and `submit_command_builder` are the only path,
for the built-in Layout and for replacements. The session accepts only subjects captured in this
occurrence, and checks the command again when it is submitted. Leaving the Room or Flow that owns the
builder closes it.

## Hide UI, Auto and Skip

These are player controls that are never saved.

- **Hide UI** suppresses the Game HUD, Dialogue, Scene Text and Scene Choice documents, including authored
  ones. It sends no show or hide events and no gameplay input. Stages keep running. The next click, touch or
  key only restores the UI. Opening a menu or replacing the session also restores it.
- **Auto and Skip** live in `engine/src/host/vn_playback_controller.hpp`. They advance through ActiveText's
  normal page and Continue path, not `FastForward`. Auto waits for the text, and for that line's voice if
  the setting asks for it. A voice from an earlier line never counts.
- Skip never picks a choice, and stops at unseen lines unless the player allows them. After a choice,
  toggled Skip goes on only if the player's setting allows it.
- Opening a menu, or leaving Dialogue and Scene text, cancels both. Continuing by hand cancels Auto.
- The buttons are in an element named `nt-vn-controls`. If the front Layout has no visible element with that
  ID, the host shows its own strip.

## Language changes

A locale change keeps documents, focus and playback. The host prepares the new fonts first, then commits the
view and the Message locale together. If that fails, the old locale and fonts stay. Then every `nt-tr` is
rendered again with its current arguments, and ActiveText continues at the same share of the line. Dialogue
cues that were already passed do not run again. Cues and localized audio are updated only after the commit, so
a failed change triggers neither.

## Licenses

The licenses menu shows texts from `system:/licenses/` and `project:/licenses/`. Each text is limited to 1 MiB,
checked against its hash and shown literally. A missing engine list is shown as missing, never replaced by
another platform's. Web players load these files before the engine starts.

## Cursors

RmlUi, Lua, Hotspots and Stage Controllers only request a cursor. `CursorAuthority`
(`engine/src/host/cursor_presentation.cpp`) picks one, and `engine/src/platform/sdl/sdl_cursor_realizer.cpp`
sets it. The first match wins:

1. A Layout drawn on a Stage surface
2. Lua in a Layout, front to back
3. Lua in the gameplay session, while Layouts admit gameplay input
4. RCSS `cursor` under the pointer
5. A Stage Controller
6. A Hotspot
7. The Project default, then the system default

- A Lua request belongs to the Mount or session that made it. `clear()` removes only that one. A hidden
  Mount's request waits, and an unmounted one is dropped.
- `auto` makes no request, and `none` hides the cursor. Named Project cursors work the same in RCSS and Lua.
- The choice is made again every frame, so it can change while the mouse stays still.
- Cursor images do not follow UI scale. An image that cannot be used falls back to a system cursor, with a
  diagnostic.
- Cursor state is never saved.

## Built-in Layouts

Defaults for every [System Layout role](../engine/LAYOUT.md) except the debug overlay are in
`engine/assets/system/ui/`: `title/`, `menu/` and `runtime/`. `rmlui_document_registry.cpp` maps roles to
files. They also use the `noveltea` model, so a Project can copy one and change it. Element IDs carry no
native behavior, except `nt-vn-controls`.

Keep them working defaults, not demonstrations: use only the space the task needs, hide controls that have
no valid action, and send typed actions.

## Debugger

Developer builds add RmlUi's debugger in its own context at window size, outside the game's scale and Layout
rules. It gets input before other Layouts. Hiding it remembers the inspected context. Tools show a readable
context name but send the internal one.
