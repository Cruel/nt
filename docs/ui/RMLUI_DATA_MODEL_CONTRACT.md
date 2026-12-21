# RmlUi `noveltea` Data Model Contract

## Purpose

This document is the authoritative authored-RML contract for NovelTea runtime UI state and actions.
Every RuntimeUI-owned RmlUi context creates one context-local model named `noveltea`. Any full
document or Fragment may opt a subtree into that model with `data-model="noveltea"`; model
availability is independent of system Layout role.

System roles still own mounting, lifecycle, input/pause policy, shell routing, and built-in fallback
selection. They do not grant a separate data shape and do not trigger native population of element
IDs. IDs in the built-in RML are ordinary authored styling, focus, and test hooks.

The built-in examples are:

- `engine/assets/system/ui/title/default-title.rml`
- `engine/assets/system/ui/runtime/runtime_game.rml`
- `engine/assets/system/ui/runtime/dialogue.rml`
- `engine/assets/system/ui/runtime/vn-controls.rml` (shares `vn-buttons.rml` with Dialogue)
- `engine/assets/system/ui/menu/pause-menu.rml`
- `engine/assets/system/ui/menu/save-menu.rml`
- `engine/assets/system/ui/menu/load-menu.rml`
- `engine/assets/system/ui/menu/settings-menu.rml`
- `engine/assets/system/ui/menu/text-log.rml`
- `engine/assets/system/ui/menu/modal.rml`

## Binding Rules

Use normal RmlUi data binding inside an opted-in subtree: interpolation, `data-if`, `data-for`,
`data-class-*`, `data-style-*`, `data-attr-*`, `data-attrif-*`, and `data-event-*`. Creating the model
in a context does not opt arbitrary markup into it. Model values are read-only; mutations happen only
through the callbacks documented below or through the existing typed Lua capability surface.

RuntimeUI publishes one coherent projection and then dirties every live context model. RmlUi applies
the changes during the context's next normal update. Document reload and context recreation bind the
already-current projection; authored documents must not depend on native DOM repair or magic IDs.

Data visibility and command authority are separate. A Layout that can read `noveltea` state does not
gain gameplay or shell authority beyond the same typed mounted-Layout admission and validation paths
used by the corresponding Lua helpers.

## Authoritative Schema

The machine-checked, single-source contract for all four `noveltea` roots (`project`, `profile`,
`gameplay`, `shell`), nested projection structs and arrays, all flat `data-event-*` callbacks, the
`data-rml` allowlist, all registered `nt-*` custom components, and internal DOM attributes lives in:

- [`engine/contracts/rmlui-data-model.json`](../../engine/contracts/rmlui-data-model.json)

Live bi-directional C++ parity against `RuntimeUiDataModel` and `RuntimeUiComponentRegistry` is
enforced in `noveltea_ui_backend_tests` (`tests/ui/runtime_ui_data_model_tests.cpp` and
`tests/ui/rmlui_custom_components_tests.cpp`), including recursive verification of nested structs
and arrays and coverage of callbacks referenced in `engine/assets/system/ui/**/*.rml`. The
generated public reference is emitted to `.noveltea/agent/reference/rmlui-data-model.md`.

Do not duplicate field or callback tables in this document; keep only internal C++ runtime notes
below.

## Internal Notes

### History Icons and Texture Residency

Static Dialogue Window and TextLog bodies resolve inline icons through the compiled Project
and the active text locale. Only the resolved, escaped `project:/` path, em dimensions, vertical
alignment and image tint reach the generated `img` element. The projection maps center to
`middle` and bottom to `text-bottom`. It strips object links, font and size tags, shader
effects and pacing controls. RuntimeUI retains texture leases for the active Dialogue Window
and for TextLog images that intersect the viewport and their ancestors’ clip regions after
layout. Scrolling, replacing entries or changing text locale updates the retained set.
Closing the log releases any log-only leases.

RmlUi's file texture cache has its own lifetime separate from the typed asset lease, so
`RuntimeUiDataModel::Impl::reconcile_history_rml_paths()` explicitly releases retired
`project:/` texture paths when entries leave the active window or clipped viewport.

### Checkpoint Summary Format

The checkpoint summary format is exactly:

```text
{Ready to capture|Capture blocked} · retained {revision|none} · replay distance {structural} structural / {time} time / {play_ms} ms · thumbnail {pending|available|unavailable}
```

`pending` takes precedence over `available`.

### Lifecycle and Reset Behavior

Clearing gameplay resets all gameplay scalars and arrays rather than leaving the prior declarative
state visible. Clearing the shell resets its scalars, locale/result state, nested
scale/checkpoint/confirmation state, and arrays.

Scene and Dialogue choices intentionally remain independent. The dedicated Dialogue System Layout
Role binds `gameplay.dialogue.choices`, while the dedicated Scene Choice role binds
`gameplay.scene.choices`. A preserving child Scene may leave the retained Dialogue Window visible
but owns foreground text and Continue.

### Action Gateway and Command Builder Ownership

Most callbacks are thin adapters over the same `RuntimeUiActionGateway` path used by the equivalent
`Game.ui.*` or `Game.shell.*` Lua helper. Player preference callbacks (volumes, reveal speed, auto
delay, playback flags, subtitles, voice locale, and input bindings) are currently provided by the
RmlUi data model only.

The built-in Command Builder Draft is intentionally adapter-local transient state. Runtime publication
contains only the occurrence, capture revision, latest captured subject, and watched-reference
snapshots; save state and recorded gameplay do not serialize the partial Draft. Replacement Layouts
retain their own presentation/editing state and use the generic `Game.ui` Builder transport
(`begin_command_builder`, `set_command_builder_watch`, `submit_command_builder`).

A one-slot Offer can be submitted directly with its starting subject. The built-in adapter begins a
multi-slot Builder occurrence and progressively binds subsequent world/inventory subject activations,
updating only the exact bound subjects it currently watches. Its Draft can remove a bound slot with
`ui_command_builder_rebind(slot_id)`, which makes that slot eligible for the next captured subject and
immediately shrinks the runtime watch set. Runtime accepts watch and submission subjects only after
semantic capture for the active occurrence. Final submit carries the active occurrence and the
complete named bindings; runtime revalidates source authority and the entire command before Flow
starts.

Map navigation is owned by the `nt-map-view` semantic component path rather than the ordinary data
model callbacks. `Game.ui.navigate_map_connection(map_id, connection_id)` and
`Game.ui.navigate_map_location(map_id, location_id)` validate the currently published typed Map
projection and dispatch the exact Exit-backed navigation target.

### ActiveText Host Routing

`RuntimeUI::State::active_text_document()` selects the sole `<nt-active-text>` host document with
strict precedence: active Scene with text (`scene-text` role), otherwise no host if a Scene is
active without text; active Dialogue with a line (`dialogue` role, or per-Dialogue `layout` override
bound to `dialogue`), otherwise no host if Dialogue is active without a line; otherwise `game-hud`.

### Custom Element Registration and Introspection

`RuntimeUiDataModel` records its roots, nested structs, arrays, and callbacks through
`bind_root`, `register_struct`, `register_member`, and `bind_callback` inside
`engine/src/ui/rmlui/runtime_ui_data_model.cpp`, exposed via
`RuntimeUiDataModel::registered_schema()`. `RuntimeUiComponentRegistry` records registered tags via
`register_component` in `engine/src/ui/rmlui/rmlui_custom_components.cpp`, exposed via
`RuntimeUiComponentRegistry::registered_tags()`. Raw calls bypassing these helpers fail the parity
guards in `noveltea_ui_backend_tests`.

## Built-in Use

All built-in Title, Game HUD, Command Builder, Pause, Settings, Save, Load, Text Log, and Modal
documents opt into `noveltea`. The built-ins intentionally render only their current product surfaces; model availability
does not imply every field should be displayed. In particular, the current Game HUD does not add a
runtime-mode label, standalone Continue button, actor metadata list, Text Log, or Map merely because
those values/capabilities exist.

## Layout Asset URLs

Authored RML/RCSS source uses mounted namespace spelling such as `system|/path` and `project|/path`;
relative URLs resolve from the document. Project Layouts must declare referenced resources in their
dependency graph. Dynamic `thumbnail_url` is already a logical `project:/generated/shell/...` URL
because it is assigned after XML parsing by `data-attr-src`.

## Maintenance Rule

Any change to the `noveltea` model name, field schema, callback set, filtering/order/token rules,
custom-element exceptions, or internal bindings must update
`engine/contracts/rmlui-data-model.json` and pass `noveltea_ui_backend_tests` in the same change.
