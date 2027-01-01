# RmlUi `noveltea` Data Model Contract

How Layouts read game state and call actions. Field and callback names are in
[`engine/contracts/rmlui-data-model.json`](../../engine/contracts/rmlui-data-model.json), and nowhere else.
Do not copy its tables into this document. For authors, see
[RmlUi Data Binding](../../editor/agent-kit/technical/RMLUI_DATA_BINDING.md).

## Binding Rules

- Every `RuntimeUI` context has a model named `noveltea`, with shared roots `project`, `profile`, `gameplay`
  and `shell`, plus mount-local sibling roots `hud`, `hud_connected` and `activity_bounds` (isolated per
  context, defaulting to `{}`, `false` and an unavailable full-screen rectangle). A document or Fragment opts in with `data-model="noveltea"`. System role does not
  matter.
- A connected Stage Controller fills `hud` at most once per frame, without a gameplay publication. Only changed
  fields are replaced, but RmlUi can dirty only a whole root, so expressions on `hud` are evaluated again.
  See [HUD Channel connections](LAYOUT_MOUNTS.md#hud-channel-connections).
- Values are read-only. Changes go through model callbacks or Lua.
- Reading a value gives no right to act. A callback passes the same Layout and permission checks as the
  equivalent Lua function.
- One publication updates all contexts together. RmlUi applies it at its next update. A new or reloaded
  document starts with the current values.
- Element IDs in built-in documents are for styles, focus and tests, not for native code. The exception is
  [`nt-vn-controls`](RMLUI_RUNTIME_UI.md#hide-ui-auto-and-skip).

## Changing the Contract

1. Change the projection struct or callback in `engine/src/ui/rmlui/runtime_ui_data_model.cpp`, always
   through `bind_root`, `register_struct`, `register_member` or `bind_callback`. Register custom elements
   with `register_component` in `rmlui_custom_components.cpp`.
2. Change `engine/contracts/rmlui-data-model.json` in the same change.
3. Run `noveltea_ui_backend_tests`. It compares code and contract in both directions, including nested
   fields, and checks the callbacks used by the built-in documents. A direct RmlUi call that skips the
   helpers fails it.

The Agent Kit and the website build their references from the same file. Player preference callbacks,
such as volume and reveal speed, exist only in the model and have no Lua function.

## Behavior to Keep

### Clearing

When a game or the shell goes away, every value and array is reset, so no old state stays visible.

### Dialogue and Scene choices

They stay separate: `gameplay.dialogue.choices` for the Dialogue role, `gameplay.scene.choices` for the
Scene Choice role. A child Scene may leave the Dialogue Window visible, but the Scene owns text and
Continue.

### ActiveText host

Only one document shows ActiveText. `RuntimeUI::State::active_text_document()` picks it:

1. If a Scene is active, the `scene-text` document, or none when the Scene has no text.
2. If a Dialogue is active, the `dialogue` document or the Dialogue's own Layout, or none without a line.
3. Otherwise, the `game-hud` document.

It uses the first `nt-active-text` in that document.

### Text Log and Dialogue Window text

Their `body_rml` is escaped RML made by native code. It is one of the few fields allowed in `data-rml`.
Links, fonts, sizes, Materials and pacing are removed.

Inline icons need two things released, because RmlUi has its own texture cache beside the asset lease:

- `update_history_icons()` keeps leases for the open Dialogue Window, and for Text Log images inside the
  visible area. Closing the log releases its leases.
- `reconcile_history_rml_paths()` drops retired `project:/` textures from RmlUi.

### Checkpoint summary

`shell.checkpoint.summary` has exactly this form. `pending` wins over `available`:

```text
{Ready to capture|Capture blocked} · retained {revision|none} · replay distance {structural} structural / {time} time / {play_ms} ms · thumbnail {pending|available|unavailable}
```

### Command Builder draft

The unfinished draft belongs to the Layout. It is never published, saved or recorded. In the built-in
Layout, `ui_command_builder_rebind(slot_id)` frees a slot for the next click and stops watching the old
subject at once. A Verb with one slot is submitted directly. See
[Command Builder](RMLUI_RUNTIME_UI.md#command-builder).

### Maps

Map navigation goes through [`nt-map-view`](RMLUI_CUSTOM_COMPONENTS.md#nt-map-view) or
`Game.ui.navigate_map_connection` and `navigate_map_location`, not a model callback.
