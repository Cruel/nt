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

## `project`

| Field | Type | Meaning |
| --- | --- | --- |
| `project.title` | string | Effective title; empty input falls back to `NovelTea`. |
| `project.subtitle` | string | Current title subtitle, including empty. |
| `project.start_label` | string | Effective Start label; empty input falls back to `Start`. |

Initial values are `NovelTea`, empty subtitle, and `Start`.

## `profile`

The active Player Profile has a read-only projection independent of gameplay revision.
See [Player Profile persistence](../runtime/PLAYER_PROFILES.md) for publication and recovery.

| Field | Type | Meaning |
| --- | --- | --- |
| `profile.available` | bool | An accepted profile snapshot is bound. |
| `profile.seen_count` | integer | Number of seen identities. |
| `profile.pending_durable_flush` | bool | Accepted progress is waiting for durable storage. |
| `profile.properties.<id>` | typed value | Current Profile Property, including nested objects and arrays. |
| `profile.unlocked.<id>` | bool | Whether the declared Unlock is unlocked. |
| `profile.unlocks` | array | All declared Unlocks, including locked entries. |

Each Unlock exposes `id`, `kind`, localized `title` and `description`, `unlocked`,
`has_asset`, `asset_id` and `asset_url`. The ID is the declared reference. The URL
resolves the current text locale and can be bound directly with `data-attr-src`.
Both strings are empty when there is no Asset. Filter on `unlocked` to hide locked artwork.

## `gameplay`

| Field | Type | Meaning |
| --- | --- | --- |
| `gameplay.available` | bool | A nonzero accepted gameplay UI revision is retained. |
| `gameplay.ui_hidden` | bool | Host-local Hide UI state; not part of gameplay, save, or rollback state. |
| `gameplay.auto_advance_active` | bool | Host-local Auto-Advance toggle. |
| `gameplay.skip_active` | bool | Hold or Toggle Skip currently admitted by the active line and profile policy. |
| `gameplay.current_line_seen` | bool | Current input-waiting text's authored identity is seen by the active profile. |
| `gameplay.can_rollback`, `gameplay.can_rollforward` | bool | Aliases of the accepted Text Log rollback availability. |
| `gameplay.mode` | string | Current typed runtime UI mode, else empty. |
| `gameplay.title` | string | First projected Map title when present, else empty. Map components consume typed Map projections directly rather than this scalar. |
| `gameplay.notification` | string | Typed runtime notification when nonempty, otherwise Interaction notification; empty when gameplay is unavailable. |
| `gameplay.can_continue` | bool | Current typed Continue availability. |
| `gameplay.active_text_available` | bool | Current ActiveText source is nonempty, with Scene then Dialogue then Room precedence. |
| `gameplay.scene.choices` | array | Current Scene choices in source order. These remain independent of Dialogue choices. |
| `gameplay.dialogue.available` | bool | A foreground or explicitly preserved Dialogue Window is available. |
| `gameplay.dialogue.foreground` | bool | Dialogue owns foreground input; false for a preserved child Scene. |
| `gameplay.dialogue.line_available` | bool | The foreground Dialogue has a nonempty revealing line. |
| `gameplay.room_description_available` | bool | Exploration has a nonempty description and owns the text surface. |
| `gameplay.dialogue.choices` | array | Current Dialogue choices in source order. |
| `gameplay.dialogue.presentation_mode` | string | Inherited mode of the current retained Dialogue entry. |
| `gameplay.dialogue.window_entries` | array | Retained Dialogue entries, oldest to newest. |
| `gameplay.dialogue.previous_line` | object | Transient replaced entry for crossfade presentation. |
| `gameplay.actors` | array | Visible Scene actors in source order. |
| `gameplay.room.available` | bool | Current view contains a Room. |
| `gameplay.room.has_enabled_exits` | bool | At least one Room exit is enabled. |
| `gameplay.room.exits` | array | All Room exits in source order, including disabled exits. |
| `gameplay.room.objects` | array | Visible Room placement occupants in placement then occupant order. |
| `gameplay.inventory.items` | array | Visible inventory items in source order. |
| `gameplay.interaction.has_selection` | bool | At least one subject is selected. |
| `gameplay.interaction.selected_subject_kind` | string | Kind of the unique selected subject, otherwise empty. |
| `gameplay.interaction.selected_subject_id` | string | Stable identity of the unique selected subject, otherwise empty; Feature identity remains owner-qualified. |
| `gameplay.interaction.actions` | array | Resolved subject-first Verb Offers while the ordinary Verb menu is open. |
| `gameplay.command_builder.active` | bool | A Command Builder occurrence is active. |
| `gameplay.command_builder.occurrence` | integer | Current nonzero Builder occurrence token, otherwise zero. |
| `gameplay.command_builder.capture_revision` | integer | Monotonic subject-capture revision for the active occurrence. |
| `gameplay.command_builder.captured_subject_kind` | string | Kind of the latest captured subject, otherwise empty. |
| `gameplay.command_builder.captured_subject_id` | string | Stable identity of the latest captured subject, otherwise empty; Feature identity remains owner-qualified. |
| `gameplay.command_builder.verb_id` | string | Default adapter Draft Verb ID, otherwise empty. |
| `gameplay.command_builder.label` | string | Layout-local Draft display label, otherwise empty. |
| `gameplay.command_builder.binding_order` | array | Stable Verb slot IDs in binding order for the local Draft. |
| `gameplay.command_builder.bound_slots` | array | Slot IDs currently bound by the local Draft. |
| `gameplay.command_builder.focused_slot` | string | First currently unbound slot in binding order for the default Draft; empty when complete/inactive. |
| `gameplay.command_builder.complete` | bool | The local Draft has a binding for every slot. |
| `gameplay.command_builder.watched` | array | Typed snapshots for exactly the subject references the Builder asked runtime to watch. |
| `gameplay.text_log.entries` | array | Text Log entries in source order. |
| `gameplay.text_log.can_rollback`, `.can_rollforward` | bool | Whether the current session can move in each direction. |

Collection members are exact:

- `gameplay.scene.choices[]` and `gameplay.dialogue.choices[]`: `id`, `label`, `enabled`, `seen`
  (live active-profile membership of the choice's authored identity, including explicit seen keys;
  false for untracked choices or no profile).
- `gameplay.dialogue.window_entries[]` and `gameplay.dialogue.previous_line`: `available`,
  `sequence`, `kind` (`line` or `choice`), `is_current`, `age` (sequence distance from the newest
  entry), `seen` (live active-profile membership of the entry's authored identity, including
  explicit seen keys; false for untracked entries or no profile), `presentation_mode`, `has_speaker`,
  `speaker_id`, `meta` (recursive read-only object), and `body_rml`. Only the current revealing
  entry uses ActiveText; its static body is empty. Other bodies use the same sanitized static RML
  as Text Log. The previous line is unavailable after a restore or explicit clear.
- `gameplay.actors[]`: `character_id`, `instance_id`, `pose_id`, `expression_id`,
  `presentation_complete`.
- `gameplay.room.exits[]`: `id`, `target_id`, `direction`, `label`, `enabled`, `glyph`.
  Direction tokens are exactly `northwest`, `north`, `northeast`, `west`, `custom`, `east`,
  `southwest`, `south`, and `southeast`; glyphs are `NW`, `N`, `NE`, `W`, `GO`, `E`, `SW`, `S`,
  and `SE`.
- `gameplay.room.objects[]`: `subject_kind` (`character` or `interactable`), `subject_id`, `label`,
  `enabled`, `selected`. Invisible occupants are omitted and duplicate subjects in distinct
  placements are preserved.
- `gameplay.inventory.items[]`: `id`, `display_name`, `enabled`, `selected`. Invisible items are
  omitted.
- `gameplay.interaction.actions[]`: `verb_id`, `slot_id`, `label`, `binding_order`, `rank`, `primary`, `enabled`. `slot_id` is the starting slot bound by the current subject-first Offer.
- `gameplay.command_builder.watched[]`: `subject_kind`, `subject_id`, `live`, `available`, `enabled`,
  `visible`, `room_id`, `traits`, `offers`. `traits` and `offers` contain stable IDs; `room_id` is
  empty when the subject has no effective Room. Feature `subject_id` preserves owner qualification.
- `gameplay.text_log.entries[]`: `sequence`, `kind` (`line`, `choice`, or `notification`),
  `occurrence_id` (decimal string identifying the visit), `jumpable` (exact checkpoint still reachable),
  `has_speaker`, `speaker_id`, `text`, `body_rml`. `body_rml` is engine-generated sanitized rich RML
  and, like Dialogue Window body RML, is intended for `data-rml`.

Static Dialogue Window and TextLog bodies resolve inline icons through the compiled Project
and the active text locale. Only the resolved, escaped `project:/` path, em dimensions, vertical
alignment and image tint reach the generated `img` element. The projection maps center to
`middle` and bottom to `text-bottom`. It strips object links, font and size tags, shader
effects and pacing controls. RuntimeUI retains texture leases for the active Dialogue Window
and for TextLog images that intersect the viewport and their ancestors’ clip regions after
layout. Scrolling, replacing entries or changing text locale updates the retained set.
Closing the log releases any log-only leases.

Clearing gameplay resets all gameplay scalars and arrays rather than leaving the prior declarative
state visible.

Scene and Dialogue choices intentionally remain independent. The dedicated Dialogue System Layout
Role binds `gameplay.dialogue.choices`, while the dedicated Scene Choice role binds
`gameplay.scene.choices`. A preserving child Scene may leave the retained Dialogue Window visible
but owns foreground text and Continue.

## `shell`

| Field | Type | Meaning |
| --- | --- | --- |
| `shell.available` | bool | RuntimeUI currently retains a shell view. |
| `shell.screen` | string | `none`, `title`, `pause`, `settings`, `save`, `load`, `text-log`, `licenses`, `confirmation`, or `debug`. |
| `shell.game_active` | bool | Current shell game-active state. |
| `shell.profiles_allow_multiple` | bool | The bound repository allows profile management. |
| `shell.profiles` | array | Entries expose `id`, `label` and `active`. Empty when multiple profiles are disabled. |
| `shell.status` | string | Current shell status text. |
| `shell.settings.ui_scale.enabled` | bool | Project UI-scale policy enabled. |
| `shell.settings.ui_scale.value` | number | Effective UI scale. |
| `shell.settings.ui_scale.minimum` | number | Project UI-scale minimum. |
| `shell.settings.ui_scale.default_value` | number | Runtime default UI scale. |
| `shell.settings.ui_scale.maximum` | number | Project UI-scale maximum. |
| `shell.settings.text_scale.enabled` | bool | Project text-scale policy enabled. |
| `shell.settings.text_scale.value` | number | Effective text scale. |
| `shell.settings.text_scale.minimum` | number | Project text-scale minimum. |
| `shell.settings.text_scale.default_value` | number | Runtime default text scale. |
| `shell.settings.text_scale.maximum` | number | Project text-scale maximum. |
| `shell.settings.volumes.master`, `.music`, `.ambience`, `.voice`, `.sfx` | number | Independent bus volumes from 0 to 1. |
| `shell.settings.text_reveal_speed` | number | Reveal-speed multiplier from 0.25 to 4; ignored when instant reveal is selected. |
| `shell.settings.text_reveal_instant` | bool | Instant reveal selected. |
| `shell.settings.auto_advance_delay_ms` | integer | Auto-advance delay from 0 to 10000 milliseconds. |
| `shell.settings.auto_wait_for_voice`, `.skip_unseen`, `.skip_after_choices`, `.touch_gestures_enabled` | bool | Player playback preferences. |
| `shell.settings.voice_locale` | string | Explicit Voice locale, or empty to follow Text Language. |
| `shell.settings.input_actions` | array | Effective action `id` and token strings `keyboard_first`, `keyboard_second`, `gamepad_first` and `gamepad_second`. Empty slots use empty strings. |
| `shell.settings.capturing_input`, `.capture_gamepad` | bool | A binding capture is active and whether it targets a gamepad. |
| `shell.settings.capture_action` | string | Action awaiting input, else empty. |
| `shell.voice_locales` | array | Available Voice locale options, separate from text locale options. |
| `shell.active_locale` | string | Current committed runtime locale. |
| `shell.locales` | array | Packaged Supported locale options with native/display names, directionality, and active state. |
| `shell.locale_change_pending` | bool | A locale transition has been accepted but has not committed or failed yet. |
| `shell.locale_change_result.available` | bool | A locale request has completed since the last request began. |
| `shell.locale_change_result.succeeded` | bool | The completed locale request committed successfully. |
| `shell.locale_change_result.requested_locale` | string | Locale tag requested by the completed request. |
| `shell.locale_change_result.diagnostic_code` | string | Stable failure code, empty after success. |
| `shell.locale_change_result.message` | string | Diagnostic detail for custom Settings UI, empty after success. |
| `shell.checkpoint.available` | bool | A checkpoint observation exists. |
| `shell.checkpoint.ready` | bool | Current checkpoint can be captured. |
| `shell.checkpoint.retained` | bool | A retained revision exists. |
| `shell.checkpoint.retained_revision` | string | Decimal retained revision, else empty. |
| `shell.checkpoint.replay_structural_generations` | integer | Structural replay distance, else zero. |
| `shell.checkpoint.replay_time_generations` | integer | Time replay distance, else zero. |
| `shell.checkpoint.replay_play_time_ms` | integer | Replay play-time distance in milliseconds, else zero. |
| `shell.checkpoint.thumbnail_available` | bool | Current checkpoint thumbnail availability. |
| `shell.checkpoint.thumbnail_capture_pending` | bool | Thumbnail capture is pending. |
| `shell.checkpoint.summary` | string | Human-readable checkpoint summary; unavailable fallback is `Checkpoint status unavailable.` |
| `shell.save_slots` | array | Every shell slot in source order, including autosave. |
| `shell.confirmation.active` | bool | A confirmation is active. |
| `shell.confirmation.prompt` | string | Confirmation prompt, else empty. |
| `shell.licenses.engine` | array | Engine/library entries with `label`, `index`, and `selected`. |
| `shell.licenses.project` | array | Game asset entries with the same shape. |
| `shell.licenses.selected_title` | string | Currently selected notice name. |
| `shell.licenses.selected_text` | string | Literal selected plain text, or empty when validation fails. |
| `shell.licenses.empty` | bool | No notice entries are available. |
| `shell.licenses.engine_missing` | bool | This target's engine inventory is absent. |
| `shell.licenses.invalid_inventory` | bool | An index or selected notice failed verification. |

The checkpoint summary format is exactly:

```text
{Ready to capture|Capture blocked} · retained {revision|none} · replay distance {structural} structural / {time} time / {play_ms} ms · thumbnail {pending|available|unavailable}
```

`pending` takes precedence over `available`.

Each `shell.save_slots[]` entry contains exactly `kind` (`autosave`, `quicksave` or `manual`), `number`
(zero for both reserved slots), `label`, `occupied`, `has_metadata`, `play_time_ms`, `project_version`, `detail`,
`thumbnail_available`, and `thumbnail_url`. Available thumbnails use a content-fingerprinted logical
URL below `project:/generated/shell/`; bytes remain native virtual-file resources and are never model
values. Save RML filters to manual slots. Load RML may render all slots and exposes Load only
for occupied slots.

Each `shell.locales[]` entry contains `locale`, `native_name`, `display_name`, `right_to_left`, and
`active`. Locale changes are result-bearing asynchronous presentation-environment transitions: the
old `shell.active_locale` remains authoritative while `locale_change_pending` is true, then the
result becomes available after commit or failure. A failed result does not change the active locale.

Clearing the shell resets its scalars, locale/result state, nested scale/checkpoint/confirmation state,
and arrays.

## Model Callbacks

RmlUi data-expression callback names are flat identifiers. The exact callbacks are:

```text
ui_continue()
ui_vn_control(action) # auto_advance, skip_toggle, hide_ui
ui_choose(kind, id)
ui_navigate_room(exit_id)
ui_toggle_subject(subject_kind, subject_id)
ui_clear_selection()
ui_invoke_interaction(verb_id)
ui_command_builder_submit()
ui_command_builder_rebind(slot_id)
ui_command_builder_cancel()

shell_start()
shell_pause()
shell_resume()
shell_open_settings()
shell_open_save()
shell_open_load()
shell_open_text_log()
shell_rollback()
shell_rollforward()
shell_text_log_jump(occurrence_id)
shell_quicksave()
shell_quickload()
shell_profile_create(id, label, optionalCopySettingsFromProfileId)
shell_profile_switch(id)
shell_profile_rename(id, label)
shell_profile_delete(id)
shell_open_licenses()
shell_select_license(index)
shell_scroll_license(direction)
shell_open_debug()
shell_close()
shell_return_to_title()
shell_quit()
shell_save_slot(number)
shell_load_slot(kind, number)
shell_set_ui_scale(value)
shell_set_text_scale(value)
shell_set_locale(locale)
shell_set_volume(bus, value)
shell_set_reveal_speed(value)
shell_set_reveal_instant()
shell_set_auto_delay(milliseconds)
shell_set_playback_flag(flag, enabled)
shell_set_voice_locale(locale)
shell_capture_binding(action, gamepad, slot)
shell_clear_binding(action, gamepad, slot)
shell_reset_action(action)
shell_reset_bindings()
shell_cancel_capture()
shell_confirm()
shell_cancel()
```

`ui_choose` accepts only `scene` or `dialogue`. `ui_toggle_subject` accepts only `character` or
`interactable`. `shell_save_slot` accepts only manual slots exposed by the current shell slot state.
`shell_load_slot` accepts `autosave` or `quicksave` with number zero or `manual` with an exposed manual slot,
and the selected slot must currently be occupied. `shell_set_locale` accepts only a packaged Supported
locale and requests an asynchronous locale-environment transition; it is not a gameplay mutation. Invalid kinds, hidden/unexposed or empty slots,
numbers, stale IDs, hidden/disabled targets, disallowed Layout contexts, and malformed arguments do
not dispatch typed commands.

Pass a jumpable Text Log row's `occurrence_id` directly to `shell_text_log_jump`.
Binding edits take an action ID, a gamepad boolean and a zero-based slot (0 or 1).
Profile management requires `shell.profiles_allow_multiple`. Switching in gameplay
and deleting a profile require confirmation. Delete the active profile only from Title.

`shell_scroll_license(direction)` is available only while the Licenses shell is open. Pass
`0` to scroll the selected notice upward or `1` to scroll it downward; the callback scrolls
by at least 160 CSS pixels (or 80% of the panel height). Replacement Licenses layouts must
provide an element with id `nt-license-text-scroll` in the invoking document as the scrolling
container. The action does not change the selected notice; it has no effect if the panel is absent.

The player preference callbacks dispatch typed Shell commands through `RuntimeUiActionGateway`.
Volume buses are `master`, `music`, `ambience`, `voice`, and `sfx`. Playback flags are
`auto_wait_for_voice`, `skip_unseen`, `skip_after_choices`, and `touch_gestures_enabled`.
An empty Voice locale follows Text Language; a nonempty value must be a listed option.
These preference callbacks are currently provided by the RmlUi data model only.

The other callbacks are thin adapters over the same `RuntimeUiActionGateway` path used by the equivalent
`Game.ui.*` or `Game.shell.*` Lua helper. `Game.ui.submit_command_builder()`,
`Game.ui.rebind_command_builder(slot_id)`, and `Game.ui.cancel_command_builder()` use the same
occurrence-bound path. Replacement Command Builder Layouts additionally use the Lua-only generic
transport `Game.ui.begin_command_builder(subjects?)`, `Game.ui.set_command_builder_watch(subjects)`,
and `Game.ui.submit_command_builder(verb_id, bindings)`. The Lua APIs remain available; the model
callbacks are not a second validation implementation.

The built-in Command Builder Draft is intentionally adapter-local transient state. Runtime publication
contains only the occurrence, capture revision, latest captured subject, and watched-reference
snapshots; save state and recorded gameplay do not serialize the partial Draft. Replacement Layouts
retain their own presentation/editing state. They can derive the subject-first starting subject and
Offer slot from `gameplay.interaction.selected_subject_kind`, `selected_subject_id`, and
`actions[].slot_id`, then use the generic `Game.ui` Builder transport to begin an occurrence, replace
its exact watched-reference set, and submit complete named bindings. Builder subject tables mirror
the projection as `{ kind = "...", id = "..." }`: Character and exact Interactable Instance subjects
use their stable ID, while Feature uses the projected owner-qualified `room:<owner>#<feature>` or
`interactable:<owner>#<feature>` ID. Binding rows are `{ slotId = "...", subject = <subject> }`.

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
projection and dispatch the exact Exit-backed navigation target. Hotspot identity remains
presentation-only: gameplay Layout code acts on published semantic subject/navigation APIs rather
than invoking a Hotspot directly.

## Custom Runtime Elements

Ordinary state-driven UI should use the data model. Three custom tags remain semantic exceptions:

- `nt-tr` is the live localization node. Local authoring uses `<nt-tr>source text</nt-tr>`; reusable
  Messages use `<nt-tr key="semantic.key" ...></nt-tr>`. Named runtime argument bindings use
  `arg-<name>` attributes and may contain normal RmlUi data expressions. Compilation removes the
  authored source or `key`, replaces it with the package-local `message` identity, and preserves the
  `arg-*` bindings on the live element. Runtime realization always goes through `MessageRealizer`, so
  rebinding the runtime locale updates mounted `nt-tr` nodes without remounting their Layouts. V1
  translatable inline presentation content is limited to text plus `span`, `em`, `strong`, `b`, `i`,
  `u`, `s`, and `br`; those inline tags may use `class` and `style`. Nested `nt-tr`, arbitrary
  interactive/layout elements, and inline plural/select grammar such as `nt-case` are invalid;
  complex grammar belongs in a named Message. NovelTea does not add localization-specific `data-*`
  attributes; RmlUi's existing `data-*` namespace remains available for ordinary data binding.
- `nt-active-text` is the mature engine-rendered ActiveText host. RuntimeUI updates only the first
  tag in the active document (Scene Text, Dialogue override/default, or exploration Game HUD);
  its RmlUi content box and computed presentation
  values feed engine shaping/rendering and native hit testing.
- `nt-map-view` consumes typed Map projections. RuntimeUI refreshes every matching occurrence in the
  active `game-hud` and `text-log` system documents and in mounted gameplay Layout documents. The
  `map` attribute selects a specific Map; omission is accepted when exactly one Map is authored.
  Each occurrence independently owns open/mode/focus/pan/zoom state and exposes semantic Location
  and Connection buttons independently of polygon hit testing. Persistence requires an explicit
  authored Layout State Slot and Layout-side `commit_state(...)`.

There is no `nt-text-log` current contract. Text Log is ordinary data-driven RML using
`gameplay.text_log.entries`.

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
custom-element exceptions, or built-in binding patterns must update this document and focused model
contract tests in the same change.
