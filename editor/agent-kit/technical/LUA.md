# NovelTea Lua Authoring Reference

Use this reference when writing NovelTea Script Modules or Layout Lua. It assumes normal Lua competence and documents only NovelTea's dialect, sandbox, public authoring APIs, execution contexts, and restrictions.

NovelTea uses separate Lua VMs for gameplay Script Modules and frontend/RmlUi Layout Lua. Each gameplay session receives a fresh Project VM and executes the Project's selected Bootstrap Module there. Layout Lua runs in the stable frontend VM instead, so Project-bootstrap globals are not visible to Layout scripts. The frontend VM executes NovelTea's engine-owned `system:/scripts/bootstrap.lua` during engine initialization; standard Layout toolbox helpers documented here are therefore available to Layout Lua without importing an engine script. Engine/runtime capabilities remain native bindings.

## Runtime profile

NovelTea requires **Lua 5.5.0 exactly**. Authoring compatibility is defined by NovelTea's runtime bindings and sandbox, not by whatever Lua version happens to be installed on the authoring machine.

The normal authored runtime opens only these Lua libraries:

```text
base
coroutine
table
string
math
utf8
```

The following normal Lua facilities are deliberately unavailable:

```text
io
debug
package
require
dofile
loadfile
```

NovelTea provides only the restricted calendar subset `os.time`, `os.date`, and `os.difftime`. It does not expose environment access, process control, filesystem mutation, temporary files, locale mutation, `os.clock`, or other standard OS facilities. These calendar functions use NovelTea's injectable wall-clock provider, so gameplay and Layout Lua observe the same host/frozen clock without changing process-global timezone state.

There is no filesystem/module-loader escape hatch through NovelTea APIs. `print(...)` is replaced by NovelTea's host logger and writes a `[lua]` diagnostic line rather than targeting a browser console or terminal abstraction owned by the game.

The base-library `load` function exists in the normal runtime. Focused preview environments replace it with an environment-bound version: loaded code stays in that candidate environment and an explicit foreign environment is rejected. Do not build game behavior around sharing globals between focused-preview candidates.

`math.random` and `math.randomseed` are replaced when runtime capabilities are active. They use NovelTea's saved deterministic session generator rather than Lua's independent default generator. `math.randomseed(seed)` accepts the single non-negative NovelTea seed; `math.random()` and its one-/two-bound integer forms delegate to `noveltea.random`.

The `coroutine` library being present does **not** mean every authored invocation may yield. Yield authority is an engine-selected execution-context rule described below.

## Source ownership and execution

A `.lua` file does not execute merely because it exists in the project. Lua source participates only through an explicitly owned Script Module, Layout Lua source, expression/effect/instruction reference, or another documented invocation site. The Project names one Bootstrap Module by stable Script Module ID.

Script Modules do not autorun. A fresh Project VM synchronously imports only the configured Bootstrap Module; that module may explicitly import other modules by stable ID, and module initialization must finish without yielding before the initial Room/Scene/Dialogue flow begins. Imports are cached once per VM and missing modules/exports, cycles, or failed initialization are hard errors.

Bootstrap can register Room lifecycle handlers with `hooks.register('room', hook_kind, selector, module_id, export_name)`. Supported selectors are an exact Room identity, a trailing qualified-prefix wildcard such as `chapter.*`, or catchall `*`. Resolution is exact, then longest matching qualified prefix, then catchall. Direct Room mappings and Bootstrap registrations share one registry; duplicate mappings for the same hook kind and selector fail. Before On Game Ready, NovelTea imports all referenced handler modules, validates the named exports as functions, and freezes the registry. Later code cannot mutate it.

A loaded Script Module can opt into **On Game Ready** by exporting `on_ready = function() ... end`. NovelTea runs these handlers after authoritative state exists on initial session creation, reset, and successful restoration. Imported dependencies run first; otherwise handlers use stable Script Module ID order. On Game Ready is synchronous, query-only, and cannot initialize a previously unloaded module. It may inspect authoritative gameplay state and rebuild transient/module-local Lua state, but gameplay mutations and yielding fail. There is no separate effectful New Game Hook.

`import` is a **Script Module environment helper**, not a gameplay-VM global. Sharing one gameplay VM does not make it available to Scene Lua or other independently owned Lua snippets. Hook registration is narrower still: `hooks.register` succeeds only during the bootstrap phase, including module initialization reached synchronously from Bootstrap, and the registry is frozen before On Game Ready.

| Lua site                                                   | `import('module-id')`                                                                              | `hooks.register(...)`                              |
| ---------------------------------------------------------- | -------------------------------------------------------------------------------------------------- | -------------------------------------------------- |
| Bootstrap / module initialization reached during Bootstrap | Available; first import may initialize the target module.                                          | Available during the bootstrap phase.              |
| Later ordinary Script Module export or Room-hook handler   | Available in that module's environment.                                                            | Rejected because bootstrap registration has ended. |
| `on_ready` export                                          | Available only for modules already loaded before On Game Ready; it cannot initialize a new module. | Rejected; the registry is frozen.                  |
| Scene expression, effect, or `run-lua` Event               | Not available.                                                                                     | Registration is rejected outside Bootstrap.        |
| Layout Lua / RML event Lua                                 | Not available; Layout code runs in the separate frontend VM.                                       | Not available as a gameplay hook registry.         |

A Script Module may validly be both imported by another module and named as a Room-hook handler; those are independent references to the same module identity, not conflicting roles. Scene Lua cannot directly reuse a Script Module export through `import`. Put durable coordination in typed gameplay state/APIs rather than copying a module value into a global: Project globals are transient and are rebuilt, not restored, across save/load and session replacement.

Conditions and text expressions are synchronous. Effect/explicit script instructions can yield only when their authored invocation is declared yield-capable and the engine admits the corresponding capability profile.

Lua VM/coroutine state is not save-game state. Do not use globals as durable game variables. Persist game state through NovelTea Variables, Properties, desired presentation/audio state, and the other typed runtime APIs below.

## IDs and result conventions

Unless a signature explicitly says otherwise, an `*_id` argument is the stable ID from the corresponding NovelTea record or nested authored object. Pass IDs, not display labels, editor names, file paths, resource URLs, array positions, or generic JSON objects.

Nested IDs are also stable authoring identities: Room exit IDs, slot-claim placement IDs, Input Region IDs, map location/connection IDs, Character pose/expression/idle IDs, and similar arguments must come from the owning record's authored IDs.

Several presentation APIs also accept an author-chosen stable `instance` ID. Reusing the same owner + instance identifies the same desired record for replace/query/clear behavior. Treat these as semantic IDs, not transient counters.

Most typed NovelTea calls use one of these conventions:

```lua
-- mutation
local ok, err = some_mutation(...)
-- success: true, nil
-- failure: false, "diagnostic message"

-- query
local value, err = some_query(...)
-- success: value, nil
-- legitimate absence where supported: nil, nil
-- failure: nil, "diagnostic message"
```

`noveltea.properties.get` is intentionally different because an explicitly present `nil` value must be distinguishable from an unset Property:

```lua
local value, present, err = noveltea.properties.get(owner_kind, owner_id, property_id)
```

`Game.ui.*` and `Game.shell.*` are Layout-event helpers and return plain success booleans (or a direct state table for `Game.shell.state()`), not the `(value, error)` convention.

Runtime scalar values accepted by `Game.set_prop` and `noveltea.properties.set` are exactly `nil`, boolean, finite number/integer, or string. Tables/functions/userdata are not generic persisted runtime values.

## Invocation capability profiles

NovelTea selects capabilities from the invocation site. Code must not assume that every globally visible function is authorized in every context.

| Invocation             | Author-visible authority                                                                                              | Yield?                                            |
| ---------------------- | --------------------------------------------------------------------------------------------------------------------- | ------------------------------------------------- |
| Gameplay Script        | All normal gameplay queries and mutations below; definition lookup remains query-only.                                | Yes, when the invocation itself is yield-capable. |
| On Game Ready          | All normal gameplay queries, but no gameplay mutation; intended for rebuilding transient/module-local Lua state.      | No.                                               |
| Synchronous expression | Query-only access to definitions, Properties, Room/Character/Interactable state, Game state, and Text Log state.      | No.                                               |
| Stage/Room resolution  | Same query surface as a synchronous expression plus admitted presentation-draft commands. | No.                                               |
| Gameplay Layout event  | Normal gameplay queries/mutations plus current `Game.ui.*` Layout input helpers.                                      | No.                                               |
| Shell Layout event     | Narrow runtime capability surface for Save/Game operations plus current `Game.shell.*` shell helpers.                 | No.                                               |
| Tooling/preview host   | Engine/editor-owned tooling profile.                                                                                  | Do not depend on it in shipped game code.         |

A function can therefore exist in the Lua table but fail because the current invocation does not possess that capability, because its capability generation is stale, or because the target is not currently valid. Handle returned errors instead of using API presence as an authority check.

## Host helpers

These helpers are always part of NovelTea's Lua host surface:

```text
noveltea.log(value)         -- write one [lua] diagnostic line
noveltea.echo(value)        -- host string representation
noveltea.lua_version()      -- Lua runtime version string
noveltea.sol_version()      -- bound sol2 version string
```

They are diagnostics/convenience helpers, not gameplay state APIs.

## Project definitions and gameplay identity references

The following look up compiled project definitions by stable ID and return small immutable `summary, error` values:

```text
noveltea.project.scene(scene_id)
noveltea.project.dialogue(dialogue_id)
noveltea.project.verb(verb_id)
noveltea.project.interaction(interaction_id)
noveltea.project.map(map_id)
```

A summary contains `id` and, when available, `display_name`. This is not a generic project-record reflection API.

Rooms, Characters, Interactables, and Features instead use capability-bound identity references:

```text
noveltea.project.room(room_id) -> reference, error
noveltea.project.character(character_id) -> reference, error
noveltea.project.interactable(interactable_id) -> reference, error
noveltea.project.feature(owner_kind, owner_id, feature_id) -> reference, error
```

A reference retains only typed semantic identity (`kind` plus stable `id`; Feature IDs are owner-qualified). It does **not** retain a session, command gateway, or prior invocation capability. Every method resolves through the capability active at call time, so keeping a reference in a module/global cannot preserve stronger authority into a later invocation or replaced session.

```text
reference.kind
reference.id
reference:prop(property_id) -> value, present, error
reference:set_prop(property_id, value) -> ok, error
reference:unset_prop(property_id) -> ok, error
reference:location() -> location, error              # Character / Interactable
reference:set_location(location) -> ok, error       # Character / Interactable
```

`set_prop`, `unset_prop`, and `set_location` fail in read-only profiles such as On Game Ready and synchronous expressions. Room/Feature references intentionally have no Location operation.

All Character/Interactable `set_location` forms are request-style mutations. A successful `ok` means the target was accepted and the deferred runtime command was queued; it does **not** mean authoritative world Location changed before the call returned. A `location()` read in the same Lua invocation may therefore still observe the pre-request Location. The runtime applies queued commands after control returns to its command-drain boundary; observe the authoritative result from a later runtime invocation/continuation after that drain, and treat any diagnostic raised while the deferred command executes as the mutation failure.

## Variables and Properties

Variable is the editor-facing name for a Global Property. At runtime there is one Property system; globals are addressed through `Game` and identity-scoped Properties use the owner-qualified API.

```text
Game.prop(property_id) -> value, present, error
Game.set_prop(property_id, value) -> ok, error
Game.unset_prop(property_id) -> ok, error
```

A Global Property always has an authored default. `Game.unset_prop` removes only the runtime override and reveals that default again. An explicitly assigned nullable `nil` is a value, not an unset operation.

Identity-scoped Properties on top-level gameplay owners use a closed owner-kind vocabulary:

```text
room
character
interactable
```

```text
noveltea.properties.get(owner_kind, owner_id, property_id) -> value, present, error
noveltea.properties.set(owner_kind, owner_id, property_id, value) -> ok, error
noveltea.properties.unset(owner_kind, owner_id, property_id) -> ok, error
```

Feature Properties use the Feature's stable owner-qualified identity rather than a bare Feature ID:

```text
noveltea.properties.get_feature(owner_kind, owner_id, feature_id, property_id) -> value, present, error
noveltea.properties.set_feature(owner_kind, owner_id, feature_id, property_id, value) -> ok, error
noveltea.properties.unset_feature(owner_kind, owner_id, feature_id, property_id) -> ok, error
```

For Feature calls, `owner_kind` is `room` or `interactable`. Use `unset`/`unset_feature` to remove a runtime override. Do not infer "unset" solely from `value == nil`; inspect the `present` return.

## Character and Interactable location

Character Location is semantic world presence, independent of Room presentation placement:

```text
noveltea.characters.location(character_id) -> location, error
noveltea.characters.set_location(character_id, location) -> ok, error
```

Character Location is one of:

```lua
{ kind = "unplaced" }
{ kind = "room", room = "room-id" }
```

Interactables use the same Room/Unplaced forms and may additionally be contained by an owner-qualified Inventory:

```text
noveltea.interactables.location(interactable_id) -> location, error
noveltea.interactables.set_location(interactable_id, location) -> ok, error
noveltea.interactables.quantity(interactable_id) -> quantity, error
noveltea.interactables.create_quantity(definition_id, quantity, location) -> mutation, error
noveltea.interactables.split(interactable_id, quantity) -> mutation, error
noveltea.interactables.merge(receiver_id, donor_id) -> mutation, error
noveltea.interactables.transfer(interactable_id, quantity, target_location) -> mutation, error
noveltea.interactables.add_quantity(definition_id, quantity, location) -> mutation, error
noveltea.interactables.consume(interactable_id, quantity) -> mutation, error
noveltea.interactables.aggregate_definition(definition_id, source_location?) -> quantity, error
noveltea.interactables.transfer_definition(definition_id, quantity, source_location, target_location) -> mutation, error
noveltea.interactables.consume_definition(definition_id, quantity, source_location?) -> mutation, error
noveltea.navigation.via_exit(room_id, exit_id) -> ok, error
```

Interactable Location is one of:

```lua
{ kind = "unplaced" }
{ kind = "room", room = "room-id" }
{
    kind = "inventory",
    inventory = {
        id = "owner-local-inventory-id",
        owner = { kind = "project" },
    },
}
```

Inventory IDs are local to their owner. The complete owner vocabulary is:

```lua
{ kind = "project" }
{ kind = "character", character = "character-id" }
{ kind = "interactable", interactable = "interactable-id" }
{ kind = "room-feature", room = "room-id", feature = "feature-id" }
{ kind = "interactable-feature", interactable = "interactable-id", feature = "feature-id" }
```

Moving an Interactable into an Inventory derives membership from Location; there is no separate pickup/drop membership state. Room Location does not select a placement slot. Characters render through Stage cast entries and Interactables through Room mount slot claims or committed dynamic placements, so presentation placement can vary or repeat without changing semantic identity Location.

Every live Interactable has a positive integer quantity. Non-stackable definitions always use
quantity `1`; stackable definitions may impose a Stack limit. Quantity mutations return a table with
`quantity`, `surviving`, `changed`, `created`, and `ended` fields. `create_quantity` always creates new
exact identities and never coalesces. `split` preserves the source identity and creates one new exact
identity. `merge` preserves the receiver and ends the donor only when their immutable origin and
effective semantic state are compatible. Exact `transfer` never coalesces; a partial transfer creates
one new identity at the target Location. `add_quantity` is the fungible convenience: it may fill only
compatible default-state identities at the requested Location before creating the minimum new stacks.
`consume` reduces one exact identity and ends it at zero. The `*_definition` aggregate helpers use
deterministic exact-ID ordering; when `source_location` is supplied they consider only quantities at
that exact semantic Location, which is the intended form for Inventory-scoped aggregate operations.

## Flow control

```text
noveltea.flow.start_transient_scene(scene_id)
noveltea.flow.start_transient_dialogue(dialogue_id)
noveltea.flow.call_scene(scene_id)
noveltea.flow.call_dialogue(dialogue_id)
noveltea.flow.replace_scene(scene_id)
noveltea.flow.replace_dialogue(dialogue_id)
noveltea.flow.replace_room(room_id)
noveltea.flow.return_to_caller()
noveltea.flow.end_flow()
```

All are mutation calls returning `ok, error`.

`call_*` starts a child flow that returns to its caller. `replace_*` replaces the current flow target. `return_to_caller` and `end_flow` are explicit tail-flow outcomes. `start_transient_*` requests the corresponding transient flow behavior rather than making the referenced record a permanent implicit entrypoint.

For simple user-facing runtime communication:

```text
noveltea.notify(message) -> ok, error
```

## Room resolution-only visibility

These two commands are for Room resolution Lua only:

```text
noveltea.room_presentation.set_character_visible(character_id, visible) -> ok, error
noveltea.room_presentation.set_interactable_visible(interactable_id, visible) -> ok, error
```

They mutate only the admitted Room resolution draft. Do not use them as a general runtime visibility API; ordinary gameplay scripts should use the appropriate persistent/runtime presentation model instead.

## Stage and Room resolution

Register Room resolvers with `hooks.register('room', 'resolve', selector, module_id, export_name)`.

Bootstrap registers a pure Stage resolver with
`hooks.register('stage', 'resolve', selector, module_id, export_name)`.
The selector matches the standalone Stage record ID, using the same exact,
qualified-prefix and catchall precedence as Room hooks. Each mounted Stage
receives a fresh draft before Room resolution. Its handler arguments are the
context (including `target`, `room`, and the Room-local `slot`) and the draft API:

```lua
return {
  resolve = function(ctx, draft)
    assert(draft.set_node_visible(ctx.slot, 'door', true))
    assert(draft.set_node_position(ctx.slot, 'props/table', 12, 20, 0))
  end
}
```

Paths address authored nodes in the Stage hierarchy, separated by `/`. A Stage
resolver can only mutate its own mount's draft; Room resolution can use
`noveltea.stage_presentation.set_node_visible` and `set_node_position` to refine
any mounted draft. Both hooks have read-only gameplay capabilities, and must
not yield or modify persistent gameplay. Explicit desired transforms override
the derived positions. Derived values are recomputed, not saved as persistent
overrides or used as occurrence identities.

For state-dependent scenery, register a Room `resolve` handler (direct Room `scriptHooks`
mapping or Bootstrap registration) and derive the Node's visibility from gameplay state:

```lua
return {
  resolve = function()
    local enabled, present, err = Game.prop('door-open')
    assert(not err, err)
    assert(present and type(enabled) == 'boolean')
    assert(noveltea.stage_presentation.set_node_visible('default', 'door/open', enabled))
    assert(noveltea.stage_presentation.set_node_visible('default', 'door/closed', not enabled))
  end
}
```

Here `door-open` is a declared boolean Global Property, `default` is the mount slot, and
`door/open` and `door/closed` are authored Node paths. Set both branches so repeated resolution
has no dependence on prior draft state.

## Deterministic random

```text
noveltea.random.seed(non_negative_integer) -> ok, error
noveltea.random.integer(minimum, maximum) -> integer, error
noveltea.random.number() -> number, error
```

Invalid ranges/seeds fail without consuming a random draw. The generator is session state and is saved/restored.

The normal convenience wrappers are:

```text
math.random()
math.random(maximum)
math.random(minimum, maximum)
math.randomseed(seed)
```

They raise a Lua error if the underlying NovelTea random operation fails.

## Map

```text
noveltea.map.activate(map_id, map_connection_id) -> ok, error
```

Maps project authored Rooms and authoritative Room Exits; Lua does not own a separate presented-Map state. `activate` verifies that the named authored Connection has an Exit owned by the active Room, then queues that exact normal Navigation Attempt. The navigation pipeline performs the authoritative can-leave, Exit-condition, can-enter, rejection, and lifecycle-hook behavior.

Map view state such as open/full-map mode, focus, pan, and zoom belongs to each `nt-map-view` Layout occurrence. It is not gameplay/session state. A Layout may persist selected view state only through its declared Layout State Slot and `Game.mount_context():commit_state(...)`.

## Layout state

Reserved gameplay Layout slots are exactly:

```text
hud
dialogue-box
overlay
custom
```

```text
noveltea.layouts.get(slot) -> layout_id_or_nil, error
noveltea.layouts.set(slot, layout_id) -> ok, error
noveltea.layouts.clear(slot) -> ok, error
```

Custom mounted Layouts use an author-chosen stable instance ID:

```text
noveltea.layouts.mount(instance_id, layout_id, options?) -> ok, error
noveltea.layouts.unmount(instance_id, options?) -> ok, error
noveltea.layouts.mounted(instance_id, options?) -> state_or_nil, error
```

The common owner selector is:

```lua
{
    owner = "scene" | "session" | "current-room" | "room",
    room = "room-id", -- required when selecting a named room
}
```

For Layout/presentation calls the default owner is `current-room` unless noted otherwise. Scene ownership resolves the nearest active Scene, including while that Scene is blocked in a child Dialogue.

`mount` additionally accepts:

```lua
{
    plane = "world-background" | "world-content" | "world-overlay" |
            "game-ui" | "menu-overlay" | "modal" | "transition" | "debug",
    order = 0,
    clock = "gameplay" | "unscaled-presentation",
    input = "none" | "normal" | "block-gameplay" | "modal",
    pause = "continue" | "pause-while-visible",
    visible = true | false,
    dismiss_on_escape = true | false,
    composition = "world" | "interface" | "debug",
    ui_scale = "inherit" | "ignore",     -- optional
    text_scale = "inherit" | "ignore",   -- optional

    inputs = {                             -- optional, keyed by declared Layout input ID
        title = "Inventory",              -- scalar literal: nil / boolean / finite number / string
        score = { variable = "score" },   -- read-only Variable binding
        room_name = {
            property = "name",
            target = { kind = "room", id = "foyer" },
        },
        mode = { facet = "runtime-mode" },
    },
    signals = { "accepted", "cancelled" }, -- optional connected Layout Signal IDs

    transition = "immediate" | "fade",   -- optional
    duration_ms = positive_integer,       -- required for fade
    skippable = true | false,             -- fade default true
}
```

Property binding targets use `global`, `room`, `character`, `interactable`, `room-feature`, or `interactable-feature`; Feature targets additionally carry `feature`. Standard facets are `runtime-mode`, `current-room`, and `gameplay-paused`. Inputs are read-only: bound values are re-resolved after settled gameplay changes. A mount request must satisfy the referenced Layout contract, and invalid replacements leave the prior Mount unchanged.

`mount(...) -> ok, error` reports whether the request was admitted into the current ordered runtime command batch; it is not a synchronous settlement result. Argument/owner/option errors known at the Lua call fail immediately, but contract checks that require the authoritative ordered mutation (for example, resolved typed Layout inputs) may reject later when that batch settles. An immediate `ok == true` therefore must not be used as proof that the replacement became authoritative. Observe the settled Mount/state/publication, or use a focused negative runtime test that asserts the rejection diagnostic and unchanged prior Mount. `commit_state(...)` is different: it validates the complete Slot value at the occurrence-bound state mutation boundary before returning success.

Defaults are `game-ui`, order `0`, `gameplay`, `normal`, `continue`, visible, no Escape dismissal, and `interface`. `unmount` accepts the owner selector plus the same immediate/fade transition fields.

`mounted()` returns `nil, nil` if that instance is absent; otherwise the state table can contain:

```text
layout
plane
ui_scale       (when explicitly overridden)
text_scale     (when explicitly overridden)
order
clock
input
pause
visible
dismiss_on_escape
composition
```

The returned state describes desired authored Layout state, not an RmlUi document or renderer handle.

During a realized Layout event, `Game.mount_context()` returns the exact engine-owned Mount occurrence for the document currently dispatching the event. Outside an active semantic Mount event it returns `nil`. The context exposes read-only inputs, connected typed signal output, and engine-owned Layout Slot state when the Layout declares a State Shape:

```lua
local mount = Game.mount_context()
local title = mount:input("title")
local room_state = mount:state("room")
local committed = mount:commit_state("room", { page = 2, filters = { "active" } })
local cleared = mount:clear_state("room")
local signalled = mount:signal("accepted", { choice = 2 })
local dismissed = mount:dismiss()
local trigger = mount:trigger()
local hint = mount:position_hint()
local anchor = mount:anchor(240, 180, "nearest", "bottom", "start", 8, 8, 0, 0)
local child = mount:present_child("context-details")
local child = mount:present_child_inventory()
```

`mount.document_id` identifies the realized RmlUi document and `mount.occurrence` is the runtime occurrence token. `input(name)` returns the current resolved scalar value or `nil`. `signal(name, payload?)` returns a boolean and succeeds only for a signal connected by the owner and a payload matching the Layout contract. `state(scope)` returns the current validated Slot value for `visit`, `room`, `flow`, or `session` when that scope is valid for the Mount owner; when no explicit Slot value exists, the Layout State Shape default is returned. `commit_state(scope, value)` validates the complete value against the declared recursive State Shape and atomically replaces that Slot. `clear_state(scope)` removes the explicit Slot so the default becomes visible again. `dismiss()` requests generic self-dismiss using the exact Mount occurrence, so a stale/replaced document cannot dismiss a newer occurrence with the same semantic key.

Contextual Layouts may also receive an immutable activation Trigger Context. `trigger()` returns the captured pointer/source-bounds geometry transformed into the receiving Layout's logical coordinate space plus its logical viewport, or `nil` when no Trigger Context exists. The geometry is a snapshot: it does not retain or expose an RmlUi element/world occurrence and does not track later movement. `position_hint()` derives a recommended top-left origin from Trigger Context in current Layout logical pixels: pointer when present, otherwise source-bounds center, otherwise viewport center. It returns `nil` when no Trigger Context exists. `anchor(width, height, source?, side?, alignment?, gap?, padding?, offsetX?, offsetY?)` resolves a popup origin from Trigger Context. `source` is `pointer` (default), `source`, or `nearest`; `side` is `top`, `right`, `bottom` (default), or `left`; `alignment` is `start` (default), `center`, or `end`. `gap`, `padding`, `offsetX`, and `offsetY` default to `0`. The result is viewport-adjusted and returned as `{ x, y }`, or `nil` without Trigger Context. `present_child(layout_id, instance_id?)` presents any Layout as an explicit child of this exact Mount occurrence and carries the same Trigger Context; omitting `instance_id` allocates a unique contextual key. `present_child_inventory()` is the Player Inventory convenience form and allows coexistence with other contextual Inventory presentations. Removing the parent cascades to every child Layout.

## Standard `Layout.*` toolbox

The engine-owned frontend bootstrap exposes pure-Lua helpers intended for Layout authoring. They are globally available to Layout Lua in the stable frontend/RmlUi VM and require no `<script>` include.

```lua
Layout.clamp_to_viewport(element, x, y, padding?)
    -> { x = number, y = number, clamped_x = boolean, clamped_y = boolean }
```

`element` must be a live RmlUi Element attached to a document/context. The helper reads its settled `offset_width`/`offset_height`, clamps the requested top-left `x`/`y` into the owning context's viewport, and leaves the element untouched. `padding` defaults to `0` and must be finite and non-negative. `x` and `y` must be finite. If the element is too large to fit inside the padded viewport on an axis, the returned coordinate for that axis is the padding edge. Assign the returned coordinates yourself, for example `element.style.left = position.x .. "px"`.

Layout Slot values may contain only the declared persistable scalar/array/object tree. Persisted `null` values are exposed as `mount.null`, which is the explicit sentinel to use when a nullable value must survive inside a Lua array or object without becoming Lua `nil` and disappearing. Lua tables with metatables, cycles, functions, threads, userdata/DOM objects, sparse or mixed array keys, undeclared object fields, invalid key types, or non-finite numbers are rejected. Slot state belongs to the engine, not to the Lua VM or RmlUi document. Unmounting does not clear a still-live Slot: visit Slots expire with the Active Room Context, room Slots with their Room lifetime, flow Slots with the owning Flow frame, and session Slots with the runtime session.

Signals and Slot mutations enter NovelTea's ordered runtime input pipeline; operations carrying a retired occurrence token are rejected as stale after unmount, replacement, load, reset, or owner termination. The occurrence token is runtime correlation state, not save-game state. Save/checkpoint data retains only validated Slot values and semantic scope ownership, never arbitrary Lua tables, DOM/focus state, animation state, or backend handles.

## Scoped presentation

Background, actor, prop, and environment APIs use the same owner selector described above and identify authored resources by stable IDs.

### Background

```text
noveltea.presentation.set_background(options?) -> ok, error
noveltea.presentation.clear_background(options?) -> ok, error
noveltea.presentation.background(options?) -> state_or_nil, error
```

`set_background` options can include:

```text
owner / room
asset: Asset ID
material: Material ID
color: color string
fit: cover | contain | stretch | center
```

`background()` returns the currently desired `asset`, `material`, and/or `color` fields that are present.

### Actor

```text
noveltea.presentation.set_actor(instance_id, character_id, profile_id, pose_id, expression_id, options?) -> ok, error
noveltea.presentation.clear_actor(instance_id, options?) -> ok, error
noveltea.presentation.actor(instance_id, options?) -> state_or_nil, error
```

Actor options:

```text
owner / room
position: left | center | right | custom
idle: Character idle ID
visible: boolean
offset_x, offset_y: number
scale: number
```

`profile_id` selects the Character Presentation Profile that owns the requested Pose and Expression. The actor query returns `character`, `pose`, `expression`, `visible`, and `scale` for an existing desired actor.

### Prop

```text
noveltea.presentation.set_prop(instance_id, options?) -> ok, error
noveltea.presentation.clear_prop(instance_id, options?) -> ok, error
noveltea.presentation.prop(instance_id, options?) -> state_or_nil, error
```

Prop options can include `owner`/`room`, `asset`, `material`, `plane`, `order`, `visible`, and numeric `x`, `y`, `width`, `height`. `placement_room` and `placement_id` are an optional pair and must be provided together when anchoring to an authored Room slot-claim placement.

The prop query returns present `asset`/`material` plus `order`, `visible`, `x`, `y`, `width`, and `height`.

### Environment

```text
noveltea.presentation.set_environment(instance_id, material_id, options?) -> ok, error
noveltea.presentation.clear_environment(instance_id, options?) -> ok, error
noveltea.presentation.stop_environments(stop_key, options?) -> ok, error
noveltea.presentation.environment(instance_id, options?) -> state_or_nil, error
```

Environment options can include:

```text
owner / room
asset: optional Asset ID
stop_key: stable semantic stop-group ID (defaults to instance_id)
plane: world-background | world-content | world-overlay
clock: gameplay | unscaled-presentation
x, y, width, height: normalized bounds (defaults 0, 0, 1, 1)
order: integer
scroll_x, scroll_y: number
opacity: number
visible: boolean
```

`stop_environments` removes all matching desired environments for the selected owner. `environment()` returns `material`, optional `asset`, `stop_key`, `order`, `visible`, and `opacity`.

### Interactable motion selection

```text
noveltea.presentation.set_motion_selection(target, motion_id, policy, options?) -> ok, error
noveltea.presentation.clear_motion_selection(target, options?) -> ok, error
```

Targets are `{kind='interactable-definition', id='definition-id'}` or
`{kind='interactable', id='instance-id'}`. Use the normal Presentation owner options. Exact Instance
intent takes precedence over Definition intent; clearing reveals the underlying authored selection.
The target must resolve to an Animation Visual containing the named motion.

Policy requires `['repeat']='once'|'loop'`, positive finite `rate`, and
`clock='gameplay'|'unscaled-presentation'`; optional `initial_marker` names `start`, `end`, or an
authored motion-local marker. Optional `loop_range={start='marker', ['end']='marker'}` requires loop
repetition and existing markers with strictly increasing absolute motion times. Playback traverses
any initial intro once, then wraps at the exclusive range end. Omitting the range loops the whole
motion. Lua's `repeat` keyword requires bracket notation in a table literal.
These commands persist desired motion/policy, not elapsed playback, frame, pause, seek, or decoder
state. Reconstruction starts at semantic start/marker. Character semantic state remains authoritative;
Character and static-image targets are not admitted here.

For one finite gameplay motion on a visible placed Interactable occurrence, use:

```text
noveltea.presentation.play_motion(interactable_id, motion_id, policy, options?) -> ok, error
noveltea.presentation.play_motion_and_wait(interactable_id, motion_id, policy, options?) -> ok, error
```

These require an Animation Visual, `repeat='once'`, no `loop_range`, and the same finite positive-rate
motion policy described above. `play_motion_and_wait` is available only from a yield-capable gameplay
Script invocation and resumes when that exact presentation operation completes. This is an ephemeral
finite operation; it does not replace the persistent desired motion selection API above.

### Interactable Material selection

```text
noveltea.presentation.set_material_selection(target, material_id, options?) -> ok, error
noveltea.presentation.clear_material_selection(target, options?) -> ok, error
noveltea.presentation.material_selection(target, options?) -> state_or_nil, error
```

Runtime Material selection targets are `{kind='interactable-definition', id='definition-id'}` or
`{kind='interactable', id='instance-id'}`. Concrete Instance runtime selection outranks the authored
Instance Material specialization, which outranks Definition runtime selection and the authored
Definition application. Clearing a runtime selection removes only that sparse desired-state layer and
reveals the next lower selection; it does not mutate authored data or delete dormant Material-keyed
parameter state. `material_selection()` returns the selected Material identity for that runtime layer,
or `nil, nil` when no override exists.

### Material parameters

```text
noveltea.presentation.set_material_parameter(target, material_id, parameter, value, options?) -> ok, error
noveltea.presentation.bind_material_parameter(target, material_id, parameter, binding, options?) -> ok, error
noveltea.presentation.clear_material_parameter(target, material_id, parameter, options?) -> ok, error
noveltea.presentation.material_parameter(target, material_id, parameter, options?) -> state_or_nil, error
```

Material parameter state is sparse semantic desired state. `target.kind` may be `material` for
Material-wide state, `interactable-definition` for Definition-scoped state, `interactable` for one
concrete Instance, or one of the presentation-occurrence targets `background`, `scene-actor`,
`scoped-actor`, `prop`, `environment`, `reserved-layout`, `scoped-layout`, `room-overlay`, or
`postprocess`. The remaining target fields identify that scope/occurrence (for example `id`,
`slot_id`, `instance_id`, `slot`, `room`, and `overlay_id`). Actor targets also accept
`layer = 'pose' | 'expression'`.

Values are typed from the selected Material's Shader uniform declaration: boolean, integer, finite
float, a 2/3/4-element numeric vector table, or `{r, g, b, a}` color. Renderer-bound uniforms are
not writable. `options.clock` is `gameplay` or `unscaled-presentation`.

Bindings are explicit and authoritative until cleared or replaced:

```lua
{ kind = 'standard-facet', facet = 'occurrence-time' }
{ kind = 'property', property = 'some-property', target = { kind = 'global' } }
```

Standard facets are `occurrence-time`, `paint-width`, `paint-height`, `viewport-width`,
`viewport-height`, and `camera-zoom`. A direct assignment cannot silently replace an active
binding. `material_parameter()` returns the semantic value or binding plus Material, parameter, and
clock; it never returns a shader program, uniform handle, texture, framebuffer, or tween object.

### Postprocess effects

```text
noveltea.presentation.set_postprocess(instance_id, material_id, options?) -> ok, error
noveltea.presentation.clear_postprocess(instance_id, options?) -> ok, error
noveltea.presentation.postprocess(instance_id, options?) -> state_or_nil, error
```

Postprocess effects are owner-scoped desired instances with stable semantic identity. Options include
`owner`/`room`, `scope = 'world' | 'full-game-viewport'`, integer `order`,
`clock = 'gameplay' | 'unscaled-presentation'`, and `visible`. At most four effects may be active in
each scope. Order is deterministic. Effect uniforms are controlled through the Material parameter
APIs using `{kind='postprocess', instance_id='...'}`.

These presentation APIs express engine-owned desired state. They do not expose backend nodes, renderer objects, or animation handles.

## Audio

Audio always takes compiled audio Asset IDs, never file paths. Audio Purpose is independent from
ownership, lifetime, pause behavior, and causality. Purpose tokens are:

```text
sound-effect
music
voice
ambience
ui-sound
```

Transient playback:

```text
audio.play(asset_id, purpose, options?) -> ok, error
audio.play_and_wait(asset_id, purpose, options?) -> ok, error
audio.stop(purpose, options?) -> ok, error
audio.stop_and_wait(purpose, options?) -> ok, error
audio.play_ui(asset_id, options?) -> ok, error
```

Transient play options support `gain`, stereo `pan` (`-1` to `1`), `fade_ms`,
`pause_policy` (`gameplay`, `owner`, or `unscaled`), and `skip_behavior` (`suppress`, `stop`, or
`play`). Persistent Music/Ambience belongs in desired audio below rather than a transient `loop`
flag. Stop uses `fade_ms`. `audio.play_ui` is always non-awaited, disposable UI Sound on unscaled
presentation time and accepts `gain` and `pan`; it cannot gate gameplay.

Each `audio.play` creates an independent transient instance owned by the current admitted presentation
scope. `audio.stop(purpose)` stops transient playback with that Purpose for the same owner; it does
not clear desired persistent loops. Ending an owner cancels its remaining transient audio and removes
its desired audio; ownership is never transferred implicitly.

`play_and_wait` and `stop_and_wait` are the standard engine-coordinated yielding operations. Use them only in a gameplay Script invocation that is actually allowed to yield. After accepting the audio request they suspend the current Lua coroutine until that exact operation completes; using them from a synchronous expression, Room resolution, or Layout event is invalid.

Persistent desired Music/Ambience:

```text
audio.set_loop(instance_id, asset_id, purpose, options?) -> ok, error
audio.set_music(asset_id, options?) -> ok, error
audio.clear_loop(instance_id, options?) -> ok, error
audio.clear_purpose(purpose, options?) -> ok, error
audio.state(instance_id, options?) -> state_or_nil, error
```

`set_loop`/`clear_*`/`state` use the common owner selector, but default to `session` rather than `current-room`. Desired-audio options support:

```text
gain
pan                     (-1 to 1)
pause_policy            gameplay | owner | unscaled
fade_ms                 (fallback for both fade directions)
fade_in_ms
fade_out_ms
replacement_key         (stable semantic ID)
owner / room
```

Desired loop Purposes are Music or Ambience. `set_music` is the single-BGM convenience policy: it
uses the reserved `background-music` desired instance/replacement identity with Music Purpose.

Project Settings define the static master and per-Purpose mix/mute policy plus optional Voice ducking.
Normal gameplay Lua does not expose live master/Purpose gain or mute mutation. Per-instance `gain`,
loop replacement, transient stop, and Voice ducking are separate controls and are not substitutes for
a live mixer surface.

`audio.state()` returns `asset`, `purpose`, `gain`, `pan`, `fade_in_ms`, `fade_out_ms`, and optional
`replacement_key`. Desired audio is reconstructible save state: identity, owner, Purpose, Pause
Policy, gain/pan policy, loop intent, and replacement policy are authoritative, while decoder/sample
position and in-progress fade phase are disposable backend realization.

The underlying `audio._play` and `audio._stop` transport helpers are implementation details used by the public wrappers above. Do not author against underscore-prefixed audio functions.

## Text Log

```text
noveltea.text_log.append(kind, origin, text, markup?, speaker_id?) -> ok, error
noveltea.text_log.clear() -> ok, error
```

Closed vocabularies:

```text
kind: line | choice | notification
origin: system                    (the only direct-Lua origin)
markup: plain | active-text       (default plain)
speaker_id: optional Character ID
```

Accepted entries enter the normal typed Text Log/save path. There is no arbitrary rich-RML injection API here.

## General `Game.*` gameplay helpers

These helpers operate on current gameplay state and use typed validation:

```text
Game.startup_context() -> persistable_value
Game.restart(startup_context?, show_title?) -> ok, error
Game.continue() -> ok, error
Game.choose(index) -> ok, error
Game.navigate(index) -> ok, error
Game.select_object(interactable_id) -> ok, error
Game.clear_selection() -> ok, error
Game.run_action(verb_id, slot_bindings?) -> ok, error
Game.save(manual_slot_number) -> ok, error
Game.load(manual_slot_number) -> ok, error
Game.autosave() -> ok, error
Game.pause() -> ok, error
Game.resume() -> ok, error
Game.paused() -> boolean, error
Game.locale() -> locale_tag, error
```

`Game.startup_context()` returns the persistable context supplied when the current fresh session was created. It is loaded-session metadata: replacing, remounting, or repeatedly showing gameplay RuntimeUI documents does not consume or clear it. It changes when a new session is created (for example through `Game.restart`) and is cleared when that session is detached. `Game.restart(context, show_title)` requests a fresh Project session with that context; it does not preserve gameplay state from the replaced session. Use startup context for explicit fresh-run routing such as authored test/reference scenario launch rather than as ordinary Room navigation.

`Game.locale()` is a read-only query for the active runtime locale. Locale selection belongs to player/shell preference surfaces rather than gameplay mutation APIs, and loading a save does not restore a saved locale.

`Game.choose` and `Game.navigate` are deliberately **zero-based**, despite ordinary Lua sequence conventions. They index the current effective runtime choices/navigation entries, so stale or out-of-range indices fail.

`Game.run_action` accepts a table keyed by stable Verb slot ID. Each value is one exact Interaction subject:

```lua
{
    object = { kind = "interactable", id = "interactable-id" },
    recipient = { kind = "character", id = "character-id" },
    target = {
        kind = "feature",
        ownerKind = "room", -- or "interactable"
        ownerId = "room-or-interactable-id",
        featureId = "owner-local-feature-id",
    },
}
```

Interactable subjects use `{ kind = "interactable", id = "instance-id" }`. Feature subjects are always owner-qualified; a bare Feature ID is never a runtime identity. Every required Verb slot must be bound exactly once, each subject must satisfy the slot's Subject Selectors, and current subject eligibility is validated. The same exact live subject may fill multiple slots. Hotspots are not callable gameplay subjects: pointer geometry resolves to one of these semantic subjects (or a Room Exit) before runtime input is dispatched.

`Game.save`/`Game.load` address manual slots. Autosave has its dedicated `Game.autosave()` operation rather than manual slot `0` semantics.

## Gameplay Layout `Game.ui.*`

Gameplay Layout Lua/event handlers use the current Runtime UI input surface:

```text
Game.ui.continue()
Game.ui.choose_scene(scene_choice_id)
Game.ui.choose_dialogue(dialogue_choice_id)
Game.ui.navigate_room(exit_id)
Game.ui.navigate_map_connection(map_id, map_connection_id)
Game.ui.navigate_map_location(map_id, map_location_id)
Game.ui.toggle_interactable(interactable_id)
Game.ui.toggle_character(character_id)
Game.ui.primary_activate(subject_kind, subject_id)
Game.ui.open_verb_menu(subject_kind, subject_id)
Game.ui.present_player_inventory()
Game.ui.clear_selection()
Game.ui.invoke_interaction(verb_id)
Game.ui.begin_command_builder(subjects?)
Game.ui.set_command_builder_watch(subjects)
Game.ui.submit_command_builder()
Game.ui.submit_command_builder(verb_id, bindings)
Game.ui.rebind_command_builder(slot_id)
Game.ui.cancel_command_builder()
```

These return plain booleans. They are validated against the currently published gameplay view, not just ID syntax: hidden/disabled/stale choices, exits, Map connections/locations, subjects, or interactions fail. `primary_activate` requests semantic Primary Activate for a currently eligible `character` or `interactable`; `open_verb_menu` explicitly opens that subject's ordinary resolved Verb Offer menu and never auto-selects a primary Offer. While the Command Builder occurrence is active, subject activation is captured for that occurrence rather than executing the ordinary subject-first action.

The zero-argument `submit_command_builder()` and `rebind_command_builder(slot_id)` are conveniences for the built-in RuntimeUI Draft. A replacement Command Builder owns its Draft and uses the generic occurrence-bound transport: `begin_command_builder(subjects?)` starts construction from zero or more runtime-selected subjects, `set_command_builder_watch(subjects)` replaces the exact watched-reference set, and `submit_command_builder(verb_id, bindings)` submits the replacement's complete Draft. Builder subject tables deliberately match the `noveltea` projection as `{ kind = "...", id = "..." }`, so a replacement can pass projected identities back without reconstructing hidden native state. Character and Interactable Instance IDs are their stable IDs. Feature IDs are the projected owner-qualified form `room:<owner>#<feature>` or `interactable:<owner>#<feature>`. `bindings` is an ordered sequence of `{ slotId = "slot-id", subject = <builder-subject-table> }`. Runtime accepts watched and submitted subjects only after semantic capture for the active occurrence and performs final live/selector/authority validation. `cancel_command_builder()` terminates the current occurrence.

Replacement Layouts obtain subject-first starting information from `gameplay.interaction.selected_subject_kind`, `gameplay.interaction.selected_subject_id`, and each resolved action's `slot_id`; capture updates arrive through `gameplay.command_builder.capture_revision` and the latest captured subject. The partial Draft itself remains Layout-local. Use these APIs in gameplay Layout event code rather than assuming the general `Game.*` index-based UI conveniences are equivalent.

Map Location convenience succeeds only when runtime projection finds exactly one actionable Exit-backed Connection from the active Room to that Location's Room. It dispatches that exact Exit rather than performing direct Room travel. `nt-map-view` pointer geometry ultimately targets these same semantic Location/Connection controls, so non-pointer activation is independent of polygon hit testing.

## Shell Layout `Game.start` and `Game.shell.*`

Runtime shell documents have their own UI command surface. `Game.start()` starts the game from the shell/title context. The `Game.shell` table contains:

```text
Game.shell.pause()
Game.shell.resume()
Game.shell.open_settings()
Game.shell.open_save()
Game.shell.open_load()
Game.shell.open_text_log()
Game.shell.open_licenses()
Game.shell.open_debug()
Game.shell.close()
Game.shell.return_to_title()
Game.shell.quit()
Game.shell.save(manual_slot_number)
Game.shell.load(manual_slot_number)
Game.shell.load_autosave()
Game.shell.set_ui_scale(value)
Game.shell.set_text_scale(value)
Game.shell.set_ui_scale_minimum()
Game.shell.set_ui_scale_default()
Game.shell.set_ui_scale_maximum()
Game.shell.set_text_scale_minimum()
Game.shell.set_text_scale_default()
Game.shell.set_text_scale_maximum()
Game.shell.confirm()
Game.shell.cancel()
Game.shell.state()
```

Command functions return plain booleans and remain subject to current shell-screen/slot/confirmation authority. In particular, save/load helpers do not make hidden, empty, or invalid slots valid.

`Game.shell.state()` returns a direct read-only table for the current shell view. When available it includes:

```text
screen
game_active
ui_scale
text_scale
status
accessibility.ui_scale.{enabled, minimum, maximum}
accessibility.text_scale.{enabled, minimum, maximum}
slots[]: { autosave, number, occupied, thumbnail_available, play_time_ms?, project_version? }
checkpoint_ready? / checkpoint_retained? / thumbnail_available?
replay_structural_generations? / replay_time_generations? / replay_play_time_ms?
confirmation_prompt?
```

Do not use `Game.shell.*` as a general Script Module shell-control API. It is installed/removed with Runtime UI shell integration and is intended for shell Layout code.

## Yielding rules

Only an engine-issued yield-capable gameplay Script invocation may remain suspended. Synchronous expressions, startup execution, focused preview execution, Room resolution, gameplay Layout events, and shell Layout events must complete synchronously.

A direct `coroutine.yield()` in a non-yielding invocation is invalid even though the coroutine library is available. Prefer engine-defined yielding APIs such as `audio.play_and_wait`/`audio.stop_and_wait` so suspension is correlated with an engine operation.

Suspended Lua VM state itself is not serialized. Saving is therefore not a license to suspend on arbitrary private coroutine protocol. Engine-defined waits are the only suspension mechanisms that can participate in runtime flow/save rules.

## Focused preview differences

Focused authoring preview runs candidate code in an isolated environment with its own `_G` and cloned standard/API tables. Failed/superseded candidates are destroyed. Global or nested-table mutations therefore do not leak into a later preview candidate.

Focused preview also admits only the query/mutation subset the editor can safely realize. A call that works in a full gameplay Script may correctly fail in focused preview because the candidate was not granted that authority. Write authored behavior against the documented invocation contract, not against incidental preview internals.

## Do not assume

- No unrestricted `os`, `io`, `debug`, `package`, `require`, `dofile`, or `loadfile`; only `os.time`, `os.date`, and `os.difftime` are exposed from the OS library.
- No arbitrary filesystem paths, renderer/audio backend handles, generic project JSON, or save JSON.
- No implicit Script Module autorun.
- No arbitrary yielding just because `coroutine` exists.
- No future/legacy `Game.*` or `noveltea.*` names beyond those documented here.
- No raw-path audio APIs, deleted audio aliases such as `audio.play_sfx`/`audio.play_track`, or generic bus-control compatibility layer.
- No reliance on Lua globals as persistent save state.
- No assumption that a syntactically valid stable ID is currently authorized or enabled.

When a runtime API call fails, propagate or handle its returned diagnostic rather than silently substituting a guessed compatibility behavior.
