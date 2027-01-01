# NovelTea RmlUi Data Binding

Use this reference when authoring RML that reads NovelTea runtime state or invokes NovelTea UI actions. It describes the public `noveltea` data model exposed to game Layouts and the RmlUi data-expression rules needed to use it safely.

For general RML/RCSS differences from browser HTML/CSS, read `.noveltea/agent/technical/RMLUI.md`. For NovelTea `nt-*` elements, read `.noveltea/agent/technical/RMLUI_CUSTOM_COMPONENTS.md`. For the exact generated field tree, callback signatures, argument domains, and custom components, read `.noveltea/agent/reference/rmlui-data-model.md`.

## Opt in explicitly

Every NovelTea runtime UI context provides one model named `noveltea`, but markup uses it only inside a subtree that explicitly declares it:

```xml
<section data-model="noveltea">
  <h1>{{ project.title }}</h1>
</section>
```

A full document can put `data-model="noveltea"` on `<body>`. A Fragment can put it on its own wrapper or another subtree. System Layout role does not change the model shape and is not required for access.

The model is read-only authoring state. Do not assign to `project`, `gameplay`, or `shell` values and do not treat `data-value`/`data-checked` as a way to persist changes into them. State changes go through the documented model callbacks below or the typed NovelTea Lua API.

Being able to read state does not grant command authority. A callback still obeys the active Layout's normal input/command admission rules; stale IDs, disabled targets, invalid arguments, or a Layout that is not allowed to issue the action do not become valid just because the state was visible.

## Supported RmlUi binding forms

These are the built-in binding forms available in the pinned RmlUi profile. `data-*` attributes and `{{ ... }}` are RmlUi syntax, not browser dataset/template syntax.

| Form                                              | Effect                                                                                                                                                                        |
| ------------------------------------------------- | ----------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `{{ expression }}` in text                        | Replaces the expression with text. The internal `data-text` view is added automatically; do not author `data-text` yourself.                                                  |
| `data-if="expression"`                            | Sets inline `display: none` when false; removes that inline display override when true. The element remains in the document.                                                  |
| `data-visible="expression"`                       | Sets inline `visibility: hidden` when false; removes that inline visibility override when true, preserving layout space.                                                      |
| `data-for="item : array"`                         | Repeats the element for an array. `data-for="item, i : array"` names both item and zero-based index. With only `data-for="array"`, aliases are `it` and `it_index`.           |
| `data-class-name="expression"`                    | Adds/removes class `name` according to the expression's boolean value.                                                                                                        |
| `data-style-property="expression"`                | Sets the named local RCSS property to the expression converted to text.                                                                                                       |
| `data-attr-name="expression"`                     | Sets attribute `name` to the expression converted to text.                                                                                                                    |
| `data-attrif-name="expression"`                   | Adds empty attribute `name` when true and removes it when false. Useful for `disabled`.                                                                                       |
| `data-rml="expression"`                           | Replaces the element's complete inner RML with the expression result. See the restrictions below.                                                                             |
| `data-alias-name="data.address"`                  | Creates a local alias `name` for an existing data address.                                                                                                                    |
| `data-event-click="..."` and other `data-event-*` | Runs an RmlUi assignment/event expression when that RmlUi event fires. NovelTea actions should call the documented callbacks below.                                           |
| `data-value="data.address"`                       | RmlUi two-way value binding. With `noveltea`, use it only if the read-side value behavior is useful; attempts to write the read-only NovelTea model do not define game state. |
| `data-checked="data.address"`                     | RmlUi two-way checked binding. The same read-only NovelTea restriction applies.                                                                                               |

For boolean HTML-like attributes, prefer `data-attrif-*` rather than converting a boolean through `data-attr-*`: RmlUi value conversion can produce textual `0`/`1`, while `data-attrif-disabled="!item.enabled"` correctly controls attribute presence.

## Data expressions are not JavaScript or Lua

RmlUi data expressions are a small expression language. Do not write JavaScript, Lua, browser template expressions, or arbitrary function calls in them.

Supported expression building blocks are:

- numeric literals such as `4`, `-2`, and `3.5`;
- single-quoted string literals such as `'manual'`;
- `true` and `false`;
- data addresses such as `gameplay.room.exits[0].label` and array `.size`;
- dynamic array indexing with `[expression]`;
- `!`, `*`, `/`, `+`, `-`, `==`, `!=`, `<`, `<=`, `>`, `>=`, `&&`, `||`;
- ternary `condition ? when_true : when_false`;
- parentheses;
- built-in transforms `to_lower`, `to_upper`, `round`, and `format`;
- transform piping, for example `value | format(2)` or `label | to_upper`.

`+` performs string concatenation when either operand is a string. There is no JavaScript `===`, optional chaining, nullish coalescing, template literal, object/array literal, arrow function, method-call, or general standard-library surface.

In ordinary view expressions, `name(...)` resolves a data transform, not a NovelTea command callback. NovelTea callbacks are event callbacks and belong in `data-event-*` assignment expressions.

Event expressions can invoke callbacks and can contain multiple statements separated by `;`. RmlUi also permits assignments in these expressions, but the NovelTea model is read-only, so do not use assignments to `project`, `gameplay`, or `shell`. Event parameters are exposed as `ev.<parameter>` for the current event; use only parameters defined by the relevant RmlUi event.

Inside `data-for`, the iterator and index aliases are scoped to each generated item. Avoid choosing iterator names that collide with top-level model variables.

## Structural ownership rules

Treat model-controlled document structure as declarative ownership:

- Do not manually add, remove, or reparent elements inside a `data-for` region. RmlUi owns the repeated elements and may reuse them as the array changes.
- Do not imperatively replace children owned by `data-rml`. A later model update can replace the complete inner RML again.
- Do not attach new `data-*` attributes dynamically and expect them to become bindings. Author bindings in the RML before the element is attached.
- Avoid mixing `data-for` with RmlUi elements that internally restructure children unless an existing NovelTea pattern proves the combination.
- If Layout Lua needs imperative DOM work, keep that work outside subtrees whose structure is controlled by `data-for` or `data-rml`; use `.noveltea/agent/technical/RMLUI_LUA.md` for the supported imperative RmlUi Lua surface.

`data-if` and `data-visible` do not own child structure: they control display/visibility of the existing element.

## `data-rml` is narrowly scoped in NovelTea

`data-rml` parses the expression result as markup and replaces the target's entire inner RML. It is not the normal way to display strings.

Within the `noveltea` model, the only fields intentionally designed for `data-rml` are:

```text
gameplay.text_log.entries[].body_rml
gameplay.dialogue.window_entries[].body_rml
gameplay.dialogue.previous_line.body_rml
```

`body_rml` is engine-generated sanitized rich RML. Use normal `{{ ... }}` interpolation for plain model strings such as `entry.text`, labels, titles, status, and notifications. Do not concatenate arbitrary game/user text into markup and feed it to `data-rml`, and do not depend on the generated structure inside `body_rml` as a stable authoring API.

Example:

```xml
<div data-for="entry : gameplay.text_log.entries">
  <div data-rml="entry.body_rml"></div>
</div>
```

## Exact model fields and callbacks

Do not rely on memorized field lists or callback signatures. The generated authoritative reference is:

- `.noveltea/agent/reference/rmlui-data-model.md` — all four model roots (`project`, `profile`, `gameplay`, `shell`), the Mount-local roots (`hud`, `hud_connected`, `activity_bounds`), nested projection types and arrays, every flat `data-event-*` callback with argument domains/prerequisites/disallowed contexts, all `nt-*` custom components, and internal bindings.

Key behavioral rules:

- `hud`, `hud_connected` and `activity_bounds` belong to one Mount. Two Mounts of the same Layout can show different values. See [Stage Controllers](STAGE_CONTROLLERS.md#hud-channel).
- Scene and Dialogue choices are projected independently. `gameplay.scene.choices` may temporarily overlay the game while `gameplay.dialogue.choices` remains available to the Dialogue layout underneath.
- `gameplay.dialogue.interrupts` lists the Line Interrupts of the active Dialogue. Draw buttons only where `hidden_from_built_in` and `requires_payload` are false, disable them when `enabled` is false, and call `ui_dialogue_interrupt(interrupt.id)`. An interrupt that requires a payload must come from a Layout Signal.
- `ui_statement_navigate('previous' | 'next')` works only while `gameplay.dialogue.can_previous` or `can_next` is true. `manual_advance` means Auto and Skip do not advance the Line.
- `gameplay.room.objects` and `gameplay.inventory.items` omit invisible entries; `gameplay.room.exits` includes disabled exits, so filter with `exit.enabled`.
- Clearing gameplay resets all gameplay scalars and arrays rather than leaving stale values visible.
- `profile` is read-only and independent of gameplay revision.
- Callback names are flat identifiers invoked from `data-event-*` expressions; invalid kinds, unexposed/empty slots, stale IDs, hidden/disabled targets, disallowed contexts, and malformed arguments do not dispatch typed commands.
- `ui_context_activate` is intended for `mousedown`; it opens the Verb Menu only for the secondary/right mouse button (`button == 1`).
- `shell_save_slot` accepts only exposed manual slots; `shell_load_slot` accepts `autosave` or `quicksave` with number `0`, or an exposed occupied `manual` slot.
- `shell_scroll_license(direction)` requires the Licenses screen to be open and looks up `#nt-license-text-scroll` in the invoking document (`0` scrolls up, nonzero scrolls down).
- Replacement Command Builder Layouts own their Draft and use `Game.ui.begin_command_builder(...)`, `Game.ui.set_command_builder_watch(...)`, and `Game.ui.submit_command_builder(verb_id, bindings)` as described in `.noveltea/agent/technical/LUA.md`.

Example:

```xml
<button data-for="choice : gameplay.dialogue.choices"
        data-attrif-disabled="!choice.enabled"
        data-event-click="ui_choose('dialogue', choice.id)">
  {{ choice.label }}
</button>
```

Map navigation is not a `noveltea` model callback. `nt-map-view` publishes semantic Location/Connection targets and Layout Lua uses `Game.ui.navigate_map_connection(map_id, connection_id)` or `Game.ui.navigate_map_location(map_id, location_id)` against the current published Map view. See `.noveltea/agent/technical/RMLUI_CUSTOM_COMPONENTS.md` for Map selection, mounted-Layout delivery, independent occurrences, and occurrence-local state persistence.
