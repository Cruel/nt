# RmlUi Custom Components

The four elements written in C++: `nt-tr`, `nt-active-text`, `nt-map-view` and `nt-camera-feed`. How authors use them is in
[RmlUi Custom Components](../../editor/agent-kit/technical/RMLUI_CUSTOM_COMPONENTS.md) in the Agent Kit.

The code is in `engine/src/ui/rmlui/rmlui_custom_components.cpp`. `RuntimeUI` feeds the elements in
`runtime_ui.cpp`. Add one only when data binding cannot give the needed drawing, lifetime or input. Lists,
menus and the Text Log use the [`noveltea` model](RMLUI_DATA_MODEL_CONTRACT.md).

## `nt-tr`

Shows a Message and stays live.

- The compiler replaces inline text or `key` with a package `message` ID, and rejects missing or unknown
  `arg-*` attributes.
- Each time it is realized, it reads the current `arg-*` values, converts them to the declared types and
  calls `MessageRealizer`, which owns formatting, plurals and selection. Do not add grammar here.
- A locale change updates it without mounting the Layout again.
- Rich text allows only `span`, `em`, `strong`, `b`, `i`, `u`, `s` and `br`, with `class` and `style`.
- Built-in Layouts use reserved `noveltea.*` keys. The engine supplies their text, and a Project may
  override it.

## `nt-active-text`

Gives ActiveText a box and receives its clicks. It draws no text itself.

After `Rml::Context::Update()`, `RuntimeUI` takes the element's content box, text color and language, and
passes them to `ActiveTextPresenter`. Anything an author puts inside the element is removed. Only one
document hosts it at a time: see [ActiveText host](RMLUI_DATA_MODEL_CONTRACT.md#activetext-host). For
everything after the box, see [ActiveText](../rendering/ACTIVE_TEXT.md).

## `nt-map-view`

Draws one Map and handles its input. `map` names it, and may be left out when the Project has only one.

- `RuntimeUI` updates every occurrence in the Game HUD, the Text Log and mounted gameplay Layouts. Several
  can show the same Map.
- Each occurrence owns its `open`, `mode`, `focus`, `pan-x`, `pan-y` and `zoom`. Updating the Map does not
  reset them. A user change emits `mapstatechange`.
- These values are not saved. To keep one, a Layout declares a Layout State Slot and calls
  `commit_state(...)`.
- Locations and Connections are real buttons in authored order, with exact IDs. Keyboard, controller and
  assistive input use the buttons, never the shapes.
- Shapes are only for the pointer. A click is converted with the occurrence's pan and zoom, overlaps are
  settled by `pickOrder`, and the hit activates the same button.
- Clicking a Location navigates only when exactly one usable Exit leads to its Room.

## `nt-camera-feed`

Displays a declared `contract.feeds` port through the renderer-private Stage image route (`StageImageElement` / `MaterialShaderProvider`) in normal RmlUi draw order.

- Requires a `port` attribute (or dynamic `data-attr-port`) naming a declared port in `contract.feeds`. Literal references are validated at authoring and compile time; invalid dynamic references fail closed to the unavailable placeholder.
- Supports `fit` (`contain` default, `cover`, `stretch`), top-left normalized `crop-x`, `crop-y`, `crop-width`, `crop-height`, and independent `flip-x` and `flip-y` attributes through one invertible mapping in `engine/include/noveltea/core/camera_feed_mapping.hpp`.
- Admitted only in custom screen `GameUi` or `Modal` placements (including eligible Activity overlays) and isolated Layout focused preview. Rejected in fixed system roles, Dialogue Layout overrides, `Shell`, `WorldOverlay` targets, Canvas Layouts and `LayoutSurface` documents.
- Shows an unavailable placeholder (`data-feed-state="unavailable"`) whenever disconnected or ineligible. Multiple elements bound to one port (or multiple Mounts bound to one `{StageOccurrenceId, RenderSurfaceId}`) share the same retained `RenderSurfaceLease`. Tokens are retired and reissued on Layout remount, Stage occurrence change, context change, extent/format change, or RenderHost swap; steady-state frames reuse existing tokens with zero churn and zero work when no feeds are bound.
- Takes the pointer and focus only while its port and the producer both set `forwardInput`. `rmlui_camera_feed_input.cpp` inverts the element's transform, `fit`, crop and flips to producer pixels; singular and perspective transforms refuse input. See [Forwarded input](LAYOUT_MOUNTS.md#forwarded-input).
