# Lua Runtime

## Direction

Lua is the only runtime scripting language. `ScriptRuntime` owns the sandboxed Lua VM; unsafe OS
operations, IO, debug, package loading, `require`, `dofile`, and `loadfile` are unavailable. The only
admitted `os` operations are the wall-clock/calendar subset below.

Lua source remains opaque to the TypeScript authoring compiler after structural validation except
for the managed localization syntax described below. Native Lua certification runs for
preview/export readiness and again during compiled package load. Invalid inline Lua or Project-backed
Lua source prevents publication/session construction and reports structured diagnostics without
executing the script.

Controller-specific environments are separate from the ordinary Project Module export cache.
`ScriptRuntime::create_controller_environment()` creates a fresh import closure and cache per
environment, including the entry module and recursively imported helpers. Destroying that
environment or replacing the prepared Project invalidates it. Synchronous execution in these
environments has a fresh one-million-instruction / 50 ms Lua execution budget per call, shared by
entry, callback, and helper code executed in that call; script-created coroutines are unavailable.
Budget exhaustion is reported even if a protected Lua call attempts to catch the error.
An uncaught execution error or exhausted budget invalidates only the faulting environment;
other occurrences remain live. Controller environments cannot be installed as the VM-global
environment through the unguarded layout activation API.

The controller callback boundary issues `StageControllerActivity` for read-only gameplay queries
or a `StageControllerAmbient` capability set bound to a callback-local command buffer. The
transaction path validates buffered Property writes, authored transforms, Character and Interactable
location changes, drop and offscreen placement, quantity changes, instance creation, destruction
and configuration, Stage mounts and removals, Layout mounts and removals (including reserved
slots and finite fades), and desired or non-awaited audio changes against a candidate `SessionState` and the live Stage
occurrence registry before publishing the candidate. An invalid later command cannot commit an
earlier Property write. A batch changing dynamic Stage mounts, Layout mounts or desired audio retains
its entire predecessor for mandatory asset admission rollback. Lua gameplay reads use the committed
state throughout the callback. Callback failure discards the buffer rather than submitting it.

`noveltea.navigation.via_exit` and `noveltea.flow.*` admit one trailing transition per callback;
any further authoritative command returns an error. Transitions are validated without running Flow
code on the candidate. Room navigation (including a directed Room replacement) retains the entire
pre-batch state through before-hooks and mandatory asset admission. A false navigation guard rejects
the batch without running the ordinary navigation rejection program. Controller callbacks are
suspended while speculative Room state or a presentation admission is pending. External session
services are unavailable during controller-originated Room precommit; finite Layout fades are
unavailable during Room precommit. Child Flow calls require an
unblocked caller, and replacements may not abandon a causal blocker. Non-Room Flow transitions
commit their initial Flow state through presentation admission before running the new Flow; subsequent
Scene/Dialogue instructions are separate runtime work. World commands predict their results from
the buffered prefix and require identical results at dispatch. A callback may submit multiple
finite Layout fades, including before a trailing Flow transition. Their net changes share the same
publication admission and start together with their own durations; later mutations of the same
mounted Layout supersede its earlier transition intent. Awaited audio is unavailable;
non-awaited audio is released only after batch admission and is processed by the runtime step.

`ctx:emit_signal(name, payload)` buffers a typed Composition Signal from the controller's own
mounted Composition instance. A controller on a Composition mount uses that mount; a controller
inside a Composition uses its innermost containing instance. The payload table must match the
declared field names and types exactly (resource IDs are strings; vectors and RGBA colors are
numeric arrays). Read-only callbacks cannot buffer authoritative signals. Dispatch revalidates the
instance identity and contract, and resolves Scene signal waits on the candidate state. An exit
binding starts navigation through the same pre-batch rollback boundary, and cannot be combined
with another transition. Room Feature bindings resolve reachability, primary verb activation or
verb-menu selection on the candidate; interaction Flow executes after admission. While a Command
Builder is open, Feature routing captures the available subject on the candidate and restores the
previous capture on admission failure.

The native Replay boundary journals accepted nonempty controller batches while recording is
enabled (`BeginPlaybackInput`). A pending admission is not a recorded step; admission rejection
discards the journal candidate, and successful admission appends it exactly once. A driver can
copy `RuntimeSession::recorded_controller_batches()` before resetting the runtime, enter Replay
with `ReplayPlaybackInput`, and submit each `RecordedControllerBatch::replay_input()` at its
recorded semantic input boundary. Ordinals reject repeats and gaps. Replay rebinds process-local
Session, Room visit, and Stage occurrence IDs through exact semantic mount addresses and an
accepted-only one-to-one lifetime map; the normal live occurrence/key checks still apply after
rebinding. During Replay, controller presentation callbacks may run but the host discards their
ambient batches (including already queued live batches). `EndPlaybackInput` leaves Replay mode.
The journal is an in-memory typed stream, not yet a persisted editor test/Replay wire format.

`ctx.cursor.set(name)`, `ctx.cursor.set_image(assetId, options)`, and `ctx.cursor.clear()` are
disposable requests owned by the controller occurrence, available in both capability profiles.
They never write `SessionState` or enter the gameplay batch. Names use the existing gameplay
cursor vocabulary; image requests must be in the occurrence's exact admitted resource allowlist
and have a valid source-pixel hotspot. The hit subtree's innermost request wins, capture retains
its owner's request outside the hit, and an empty non-pass-through viewport can use its mounted
controller request. UI and explicit gameplay Lua cursor requests retain priority. Invalid requests
leave previous intent intact. Focus loss, UI admission loss, gameplay pause for gameplay-clock
controllers, actual unmount, and fault quarantine remove cursor eligibility. Direct declared and
inferred controller image dependencies and authored Composition image inputs are prepared when
binding the package, avoiding frame-time source reads; an unprepared image cannot be displayed.

Controller transient children use `ctx:spawn_node()`, `ctx:spawn_sprite(options)`,
`ctx:spawn_mesh(options)`, `ctx:spawn_text(options)`, `ctx:spawn_input_region(options)`,
and `ctx:spawn_composition(options)`. Each returns a disposable Node handle or `nil, errorCode`.
Options can include a `parent` Node handle from the same controller; the default is its root.
Children use the normal Node transform and visibility methods, and `node:destroy()` removes the
owned transient subtree. Transient handles cannot commit authored transforms. Expanded Composition
nodes count toward the controller's budget (default 512) and the global 2048-node budget.
All spawn methods accept optional `position`, `scale`, and `pivot` vectors
(`{x=...,y=...,z=...}`). The attachment-specific options are:

- Sprite: `asset` or `animation` (optional `motion`), `material`, and
  `bounds={x=...,y=...,width=...,height=...}`.
- Mesh: `primitive="box"` or `"plane"`, `size` vector, `texture`, and `material`.
  Meshes require World3D; material roles and rendering capabilities obey the ordinary Stage rules.
- Text: literal `text`, optional `style` and `material`, and `bounds`.
- Input Region: `id`, `shape="rect"` and `bounds`, or `shape="box"` with
  `minimum` and `maximum` vectors in World3D.
- Composition: `composition` ID, expanded with its authored/default input values.
  Access expanded children with `node:node("child/grandchild")`.

Resource IDs must be admitted for the owning controller, not merely present in the package.
Rejected requests do not modify the committed subtree. A rollback retires disposable handles and
voices even if the restored canonical Stage retains the same occurrence IDs. A new controller
environment mounts after the rollback settles; Save and successful continuous Stage retention
do not restart it.

`ctx:play_sfx(assetId, {clock="gameplay", gain=1, pan=0})` or
`ctx:play_sfx({asset=assetId, clock="unscaled"})` starts a non-looping disposable Sound Effect.
The default clock is the controller's clock. Gain is in [0, 1] and pan in [-1, 1].
Each controller may have at most 16 simultaneously active voices; a seventeenth request returns
`nil, "stage.sfx_voice_limit"` rather than interrupting an existing voice. Completed voices free
their slots. Playback requires an admitted, resident decoded Audio Asset and cannot trigger an
asset request, gameplay command, completion event, or checkpoint barrier. Gameplay-clock voices
pause with gameplay; unscaled voices continue. Actual owner retirement and session replacement
stop its voices, while Save alone does not.

The live gameplay host initializes a separate controller VM without running gameplay bootstrap
hooks. The module returns a table of optional `on_mount(ctx)`, `on_fixed_update(ctx, dt)`,
`on_update(ctx, dt)`, `on_key_down(ctx, key)`, `on_key_up(ctx, key)`, and
`on_action(ctx, action, pressed)` functions. `dt` is in
seconds. Key callbacks may return `true` to consume input. The host retires environments on
unmount or session replacement and quarantines a faulted occurrence without retiring siblings.

For example, the following moves a node using disposable controller samples:

```lua
local root
return {
    on_mount = function(ctx)
        root = assert(ctx:root())
    end,
    on_update = function(ctx, dt)
        local p = assert(root:position())
        p.x = p.x + ctx.input:axis('left', 'right') * 120 * dt
        assert(root:set_position(p))
    end,
}
```

`ctx:node('child/grandchild')` resolves a path relative to the controller's mounted root, never
an absolute or parent path. Handles may be retained between callbacks but are revalidated on
each access. `position`, `scale`, and `pivot` return `{x, y, z}` tables; the matching `set_*`
methods accept a table or three numbers. `rotation` returns a quaternion `{x, y, z, w}`;
`set_rotation` accepts Euler degrees (`x, y, z`) or a quaternion (four numbers or a table with
`w`). `billboard`/`set_billboard` use `none`, `y-axis`, and `full`. `visible`/`set_visible`
control disposable visibility and `set_admits_input(regionId, boolean)` controls a node's Input
Region. `commit_transform()` queues the evaluated local transform of a writable authored node;
it is not available under read-only authority. Parent-to-child sample merging gives the child
controller precedence on overlapping fields. Input polling uses `ctx.input:is_down(key)`,
`ctx.input:axis(negative, positive)` and `ctx.input:pointer()` (reference-pixel `{x, y}` or nil).
These are presentation-side APIs; no SDL keycodes or raw node addresses are exposed.

On a Stage Node with a Model attachment, `node:model_node(selector)` resolves a unique
Model Node name, binding key, or zero-based prepared node index in the selected subtree.
The returned handle's `local_matrix()` and `world_matrix()` return 16 column-major numbers.
They include earlier admitted Controller samples and the caller's own pending writes.
`set_position`, `set_scale`, and quaternion `set_rotation` write disposable local channels;
non-decomposable nodes and stage-owned roots reject writes. The handle's
`commit_transform()` instead queues the evaluated local TRS in the durable Controller batch.

On a mounted authored World3D Light, `node:set_light(patch)` applies sparse,
frame-local writes after Motion Tracks. Renew the patch on each advancing
Controller frame; the last sample is retained while that Controller clock is
paused. `node:commit_light(patch)` queues a durable sparse desired Light update
in an Ambient Controller batch. It is rejected in preview and read-only Stage
Activity mode. Neither method can create a Light or change its kind or shadow
configuration. The patch accepts `enabled`, sRGB hexadecimal `color` and
`groundColor`, `intensity`, `range`, `innerConeAngleDeg`, and
`outerConeAngleDeg`, subject to the Light kind. Disposable values are clamped
after blending; durable values must satisfy the saved Light contract.

`node:model_clip({action="play", clip="open", loop_mode="loop", clock="gameplay"})`
starts disposable Model Clip playback. The same method accepts `pause`, `resume`, `seek`
(with `seconds`), and `stop`. `commit_model_clip(options)` queues the corresponding
durable command, rather than changing disposable playback. Clip selectors are binding keys,
unique names, or zero-based indices; excluded clips fail closed. Disposable Model poses
cannot change authored tracked-region hit geometry. Durable commands are unavailable to
preview Controllers and modal Stage Activities.

For an external VRMA library, include `clip_asset = "library-asset-id"` with the
clip selector. External names and indices are scoped to that library, not the
mounted Model Asset. Declare the library in the Controller's Model dependencies
before requesting it.

The same Controller command accepts the humanoid actions described below. Only
the disposable `model_clip` command accepts a gaze target with `kind="pointer"`.
Pointer gaze follows a world point on the containing viewport's camera ray, one
metre from the camera (clamped to its clipping interval), and falls back to the
non-pointer gaze when the pointer leaves that viewport. It never changes picking.
`node:set_wind({x,y,z})` supplies a disposable world-space wind vector to a Model
with spring bones; `node:set_wind(nil)` removes that override. A World3D Stage may author
`springWind: [x, y, z]` as the default world-space wind for its spring-bone Models.
A nonzero Character Profile wind takes precedence over the Stage default; a
Controller occurrence override takes precedence over both (including explicit zero).
Wind remains disposable and does not change authoritative picking.

Use `node:morph_weight(key)` and `node:node_visibility(key)` to read the
current sampled Model values, including earlier Controller samples and the
caller's writes. Morph keys can address multiple selected meshes; a scalar
read returns the first physical channel in canonical mesh/target order.
`node:set_morph_weight(key, value)` and `node:set_node_visibility(key, visible)`
write disposable overrides. Weight must be finite and within [-4, 4]; visibility
must be a boolean. Unknown keys and non-Model targets reject. Queries return
`nil, error` on rejection; writes return `false, error`. The corresponding
`commit_morph_weight(key, value)` and `commit_node_visibility(key, visible)`
queue durable commands in the atomic Ambient Controller batch. Preview,
Activity and transient nodes cannot commit. Hiding a Model Node hides its
drawable subtree without removing joint transforms or explicit hit geometry.

`ctx:spawn_model({asset="door", scene="Main", roots={"door-node"},
textureOverrides={paint={baseColor="blue"}}})` instantiates a pinned Model Asset in a World Stage.
Omit `scene` and `sceneOrdinal` to use the default or sole scene; omit `roots` to include the whole scene.
For unnamed or duplicate scenes, use `sceneOrdinal={index=1, sourceRevision="sha256:…"}`
with the zero-based scene index and exact revision from Model inspection, instead of `scene`.
A stale revision rejects the spawn with `model.scene_stale`; inspect and explicitly reconfirm
the intended scene before changing the pin. Root selectors, Model Node queries and material
slots resolve binding keys first, then unambiguous source names in the entire selected glTF
scene. Selecting a subtree never makes an ambiguous or shadowed name available.
Use `materialOverrides={paint={material="toon",alphaMode="mask",alphaCutoff=0.5}}`
to replace a slot Material or adjust its inherited alpha/culling state. Sparse
`parameters`, named `textures`, and the nested five-channel `textureOverrides` map
follow the same slot precedence as authored Model occurrences. Material IDs and Images
explicitly supplied at spawn time require direct Controller dependency admission.
An optional `parent` is a live Stage Node handle. `position`, `scale` and `pivot` use the
same vector tables as other transient spawns. To attach explicit transient hit geometry,
pass `inputRegions={{id="grab", modelNode="door-node", shape="box",
minimum={x=-0.5,y=-0.5,z=-0.5}, maximum={x=0.5,y=0.5,z=0.5}}}`; these regions follow the
disposable Model pose. Models and override Images must be directly admitted by the owning
Controller's inferred or explicit dependencies. Asset-bound textures are readied transitively,
without becoming directly authorized spawn inputs. Each Model consumes the number of included
glTF nodes (at least one) from both transient node budgets; each Controller may own at most
64 live Models. Failed selection, budget, or presentation admission returns `nil, err`
without publishing the candidate.

For remappable controls, declare a Project Input Action in `project.yaml`, for example
`inputActions: {move_right: {keyboard: [right, d], gamepad: [gamepad_dpad_right]}}`.
Each device permits zero to two unique keys. Engine action IDs and F10 are reserved; wheel tokens
are not held Controller keys. Defaults cannot conflict within the Controller tier, but may share
VN-only bindings. Player overrides belong to the active profile, not the Project or Save File.
`ctx.input:is_action_down(action)` returns the current semantic held state during a callback;
unknown dynamically computed names return `nil, "stage.unknown_input_action"`. Direct literal
calls are checked by native Project compilation, including imported Controller modules.
`on_action(ctx, action, pressed)` receives semantic edges rather than the physical binding.
Use these APIs instead of raw key polling for remappable game controls.

Controller calls to `noveltea.stages.mount` also require the destination Stage to be in the
mounted occurrence's declared or statically inferred resource allowlist. The command is checked
again when its batch is admitted, independently of other Project resource closures.

Pointer events call `on_pointer_down(ctx, event)`, `on_pointer_move(ctx, event)`,
`on_pointer_up(ctx, event)` and `on_wheel(ctx, event)` after UI and Layout Surface admission. `event` contains reference
pixel `x` and `y`, the hit `region` ID, and boolean `primary`, `secondary`, and `touch` fields.
The innermost controller containing the hit Region receives first refusal. Returning `true`
consumes an event without capturing it. Call `ctx:capture_pointer()` during a pointer-down
callback to consume and capture the pointer, and `ctx:release_pointer()` to release a capture
owned by this Controller during a callback. Wheel events include `delta_x` and `delta_y` in
normalized scroll units. Captured movement and release keep the
original Region identity even outside its bounds. UI consumption, focus loss, gameplay pause
for gameplay-clock owners, unmount, and faults release capture.

Additional disposable node properties are `opacity()`/`set_opacity(value)`,
`text_reveal()`/`set_text_reveal(value)` (both in [0, 1]),
`text_content()`/`set_text_content(text)`, `zoom()`/`set_zoom(value)`,
`fov()`/`set_fov(degrees)`, and `material_parameter(name)`/`set_material_parameter(name, value)`.
`admits_input(regionId)` reads a Region's current controller override or authored default.
Text overrides are plain UTF-8 literals of at most 16 KiB, retaining the authored style and
bounds. Camera zoom is positive (Canvas zoom, or an orthographic magnification factor); FOV
applies only to perspective cameras. Material writes require an unambiguous mounted application
and a declared parameter of the matching type; vectors and colors use indexed component tables.
These samples are not saved and are removed with their controller occurrence. Property reads
resolve controller overrides before available sampled motion and authored literals. Text reads also
resolve authored message references in the current locale. Material parameters resolve from the
latest admitted CPU-side material sample, including renderer-derived standard facets and sampled
motion, before disposable controller overrides. For a node rendered in several outputs, the first
output containing its sample supplies the readback. No synchronous GPU readback is required.

## Canonical visibility and off-screen relocation

`noveltea.interactables.canonical_visibility(id)` returns a table containing `visible` and
`revision`, or `nil, error`. Visibility means intersection with the committed logical Camera
frustum at the project's reference resolution, not visibility through occluders or the current
window's aspect ratio. Authored ambient Motion Tracks are sampled at the committed logical
publication's clocks. Renderer-only motion samples and Reactive Drivers do not affect this query.

`noveltea.interactables.move_offscreen(id, roomId, mountSlotId, nodePath, revision)` returns
`true, nil` on success or `false, error`. The destination must be a claimed Stage Node path in
the destination Room. The source entity must be outside the canonical view at the exact
observation revision; pending mutations, stale observations, and unsettled transitions reject
the move. Room Location and placement are committed together. The API does not require the
destination to be off-screen. Use a fresh observation after any authoritative change.

## Developer Console API

Every Lua VM installs a small `Debug` facade with `Debug.info(...)`, `Debug.warn(...)`, and
`Debug.error(...)`. These calls are instrumentation only: they never alter gameplay control flow,
yield, throw, or grant additional runtime capabilities. Arguments use the same bounded print-style
summary policy as host `print(...)`: scalar values are rendered directly, arguments are tab-delimited,
and tables/functions/userdata are represented by non-recursive type summaries rather than traversed.
When source metadata is available, Console records also retain the Lua chunk/source and current line.

Developer-instrumented hosts attach that facade to the engine-owned bounded Console. Records carry a
monotonic sequence, severity, `lua` category, and current host/runtime generation identity. Ordinary
`print(...)` keeps its existing host log output and additionally mirrors an `info` Lua Console record
when that sink is attached. Frontend/RmlUi Lua uses the same sink as Project Lua, and replacement
Project `ScriptRuntime` instances created for load/reset inherit it, so runtime-generation changes do
not silently disconnect logging. Devtools-off/player builds still install the `Debug` table for source
compatibility, but with no sink its methods are harmless no-ops and `print(...)` retains only its
normal host behavior.

### Managed localization calls

Direct `Text.tr(sourceLiteral, args?, metadata?)`, `Text.msg(namedKeyLiteral, args?)`,
`Text.plural(selector, literalCases, metadata?)`, and `Text.select(selector, literalCases, metadata?)`
calls are the one narrow syntax-aware authoring transform. The source analyzer recognizes them
token-wise, so whitespace and comments do not matter, but aliases, constructed source/key
expressions, dynamic named keys, and dynamically constructed plural/select case tables are not
inferred as managed localization. `Text.tr`/selector metadata is a literal table whose `context` and
`note` values are read statically; tooling never executes Lua to discover localization metadata.
`Text.plural` accepts only literal CLDR category branches (`zero`, `one`, `two`, `few`, `many`,
`other`) and `Text.select` accepts literal exact-string branches; both require `other`. These local Lua
helpers intentionally expose one selector, while named Message patterns are recursive and may contain
multiple selectors.

The authoring compiler replaces recognized calls with package-local `Text.__message(messageId, args?)`
references, removes the managed source/key/translator metadata from the compiled Lua payload, and
leaves all unrelated Lua untouched. `Text.__message` is compiler/runtime ABI rather than authored API
and resolves through the canonical `MessageRealizer`. The second argument is exclusively the runtime
Message-argument table; the third `Text.tr` argument is exclusively static translator metadata, and
`nil` may occupy the second slot when only metadata is needed. Literal argument tables are checked
against the Message placeholder contract when their names are statically readable. Runtime values may
be strings, finite numbers, integers, booleans for printable arguments, or the narrower value admitted
by a declared `string`, `number`, `integer`, or `plural-number` argument. Formatting and placeholder
realization happen only in `MessageRealizer`; Lua does not implement locale formatting itself.

Focused Room preview still uses the same narrow managed-call lowering and injects a small
preview-local Message realization shim into its isolated Lua source rather than exposing authored
`Text.tr`, `Text.msg`, `Text.plural`, or `Text.select` at runtime. The shim carries the effective
default-locale Message text/pattern, runtime arguments, exact-select behavior, and plural-category
selection so dynamic selector previews remain representative without requiring a published Compiled
Project. Localization lowering remains a narrow source transform, not a general Lua parser, formatter,
optimizer, or minifier. A causal Dialogue/ActiveText Lua expression is evaluated at the occurrence
boundary; the realized string therefore captures the argument values for that semantic presentation
occurrence instead of becoming a live binding that can change later.

Typed Message-valued Properties expose an opaque Message reference to Lua rather than the authored
semantic key or a localized string. `Text.msg_ref(messageRef, args?)` accepts only that typed runtime
reference and realizes it through the same canonical Message pipeline. Passing an arbitrary string,
including a valid named Message key, is rejected; dynamic localization therefore requires an admitted
Message-valued Property/API result instead of reintroducing string-as-key semantics.

## Gameplay Gateway

Authored scripts and Layout events access gameplay solely through Lua bindings over the active
`runtime::RuntimeCapabilitySet`. The active execution kernel owns a
`runtime::RuntimeCommandGateway`, and `ScriptRuntime` attaches only the engine-issued
`RuntimeCapabilitySet` admitted for the current invocation. Bindings accept stable strong IDs and
typed values, then return explicit success, failure, or yield outcomes. Missing, disallowed, and
stale capability generations fail without dereferencing replaced runtime state.

The complete machine-checked inventory of public runtime, Layout, and Shell Lua namespaces,
signatures, argument domains, return conventions, yield rules, capability-profile matrices, and
internal-helper classifications lives in
[`engine/contracts/lua-api.json`](../../engine/contracts/lua-api.json). Rendered authoring
references and LuaLS stubs are generated into `.noveltea/agent/reference/lua-api.md` and
`.noveltea/agent/types/noveltea.lua`; see
[`editor/agent-kit/technical/LUA.md`](../../editor/agent-kit/technical/LUA.md) for sandbox, VM
separation, lifecycle, and yielding behavior.

Parity and execution-authority invariants across all eight non-controller
`RuntimeCapabilityProfile` values are enforced by `noveltea_script_lua_tests`
(`tests/script/script_runtime_tests.cpp`) and `noveltea_ui_tests`
(`tests/ui/runtime_ui_action_gateway_tests.cpp`).

Key implementation boundaries:

- Mutation functions return `(ok, error)`; query functions return `(value, error)` with `nil, nil`
  for legitimate absence; `Game.prop`/`noveltea.properties.get*` return `(value, present, error)`;
  `play_video*` returns `(ok, error, outcome)`; `Game.ui.*` and `Game.shell.*` return plain booleans
  (or a state table for `Game.shell.state()`).
- Cinematic video playback (`play_video`, `play_video_and_wait`, `set_video_volume`,
  `set_video_muted`) defaults to `wait=true`, Scene ownership, and embedded audio; see
  `docs/runtime/CINEMATIC_PLAYBACK.md`.
- Stage playback handles (`noveltea.presentation.stage_playback`) resolve live direct video or
  raster Animation occurrences; see
  [Stage playback controls](../engine/ANIMATION.md#stage-playback-controls).
- Gameplay cursor calls (`noveltea.presentation.cursor.*`) are transient host presentation state
  scoped to the Runtime Session (gameplay Lua) or exact live Layout Mount occurrence (Layout Lua).
  They are never serialized into SaveState/checkpoints or gameplay recordings.
- Dynamic Stage mounts persist in `presentation.desiredMountedStages` and require literal Stage IDs
  or `additionalDependencies.targets`. `noveltea.models` durable commands operate on mounted Stage
  Nodes; Stage/Room resolve drafts expose `set_light` and humanoid `model_command` writes that are
  recomputed and never saved.
- There is no dispatcher-backed second `Game.*` implementation. `GameBinding`,
  `bind_game_session`, `bind_runtime_host`, `bind_runtime_command_dispatcher`, generic entity
  tables, arbitrary save JSON access, and `RuntimeScriptExecutor` were deleted during the completed
  typed-runtime capability cutover.

## Structured Data Assets

Gameplay and frontend/Layout Lua expose the same `Data.load(assetId)` capability for registered JSON-backed `data` Assets. Resolution is by stable compiled Asset ID through the active Project Asset namespace; the API does not accept logical paths, filesystem paths, arbitrary JSON strings, or non-data Assets. The Project gameplay VM and the stable frontend/RmlUi VM each receive the active Project data-Asset registry, while isolated focused-preview environments receive only the data bindings staged for that preview candidate.

JSON parsing is native and bounded. A successful load converts the parsed value into ordinary Lua scalars/tables and creates a fresh value tree on every call, so mutation cannot leak into the Asset, another call, or another VM. JSON `null` is represented by the stable `Data.null` sentinel so object members and array positions survive conversion. Parse/load failures return `nil, error`; malformed JSON, unsupported numeric values, missing IDs, and unavailable sources fail without granting filesystem access. The API deliberately does not provide general JSON encode/decode functions.

Layout authors should declare JSON data used by a Layout in its explicit data dependencies. Those references participate in validation, focused-preview staging, unused-Asset pruning, and runtime-package inclusion without requiring static analysis of `Data.load(...)` source text.

## Wall-clock and Calendar Time

Gameplay and frontend/Layout Lua share the same restricted `os.time`, `os.date`, and `os.difftime`
bindings. Each `ScriptRuntimeConfig` can borrow a NovelTea
[`WallClock`](../../engine/include/noveltea/script/wall_clock.hpp) through VM shutdown. That provider
owns both epoch sampling and local/UTC calendar conversion, including local-time normalization and
DST policy; injection never changes process-global timezone or locale. Without an override, the
NovelTea system provider uses the host wall clock and timezone. Hosts/tests can supply the same frozen
provider to both VMs; isolated focused-preview environments retain their VM's provider.

`os.time()` (or `nil`) samples integer Unix epoch seconds. The table form uses local calendar time,
requires year/month/day, defaults to noon with zero minutes/seconds, honors the optional DST hint, and
updates the table with normalized calendar fields. `os.date` defaults to the current local time and
`%c`; a leading `!` selects UTC and `*t` returns standard Lua calendar fields (including one-based
weekday and year day). Formatting admits the portable C89-style conversions listed in the
[binding allowlist](../../engine/src/script/lua/bind_wall_clock.cpp), excluding timezone text/offset
conversions (`%Z`, `%z`) and platform-specific modifiers. Literal text, `%%`, and empty formats are
supported. Calendar results are restricted to years 1–9999 and the provider's representable range;
invalid fields, unsupported formats, and conversion failures raise ordinary Lua errors. Like standard
Lua, `os.time` treats an epoch result of -1 as failure. Host textual
formats use the host C locale; deterministic cross-host assertions should use numeric formats or
calendar tables. `os.difftime` returns the signed difference in seconds without integer overflow.

Wall-clock observations are external inputs, not checkpointed session state or elapsed time. Pausing,
advancing, resetting, or restoring gameplay does not advance or rewind the wall clock. Gameplay and
unscaled-presentation clocks continue to drive their existing Flow/presentation behavior independently.
`os.clock` remains unavailable, as before; it is not redefined as wall or gameplay time. No other
standard OS capabilities are installed, including environment access, filesystem mutation, process
execution/exit, temporary files, or locale mutation.

## Invocation and Yielding

Runtime execution invokes scripts only through `runtime::ScriptInvocationPort`. The Lua
`ScriptRuntime` adapter owns coroutine/backend state, while the execution kernel owns Flow blockers
and capability selection. Resume and cancellation require the exact invocation handle and matching
Flow owner. Suspended invocations also retain the exact capability profile and generation that
started them; mismatched resume authority fails without advancing or discarding the coroutine, and a
non-yielding profile cannot start a yield-capable invocation. Opaque Lua suspension is distinct from
engine-defined input, duration, presentation, audio, and child-flow waits. Cancellation and stale
handles return explicit errors.

Before `RuntimeCapabilityProfile::OnGameReady` is issued, the Project Hook Registry is completed and frozen. Direct compiled Room mappings and Bootstrap `hooks.register(...)` mappings use stable Script Module/named-export handlers and typed Room selectors. The native freeze step rejects duplicate selector/kind registrations, unsupported semantic kinds or hook kinds, malformed wildcards, missing modules/exports, and non-function exports; referenced handler modules are imported during this phase. Resolution is exact identity, then longest matching qualified-prefix selector, then catchall. Registry inspection retains source, capability profile, winner, and fallback information. Once frozen, no later invocation—including On Game Ready—may add or replace registrations.

`RuntimeCapabilityProfile::OnGameReady` is a synchronous read-only profile. RuntimeSession issues it only after the candidate/default/restored authoritative kernel exists, runs loaded module `on_ready` handlers, and clears it when the call returns. It admits gameplay queries but no command groups and no yielding. Initial session creation, reset, and successful load all pass through this lifecycle; failures are surfaced as `runtime.on_game_ready_failed` and the candidate kernel is not accepted. The host constructs each new-game, reset, and load candidate with its own fresh Project `ScriptRuntime`/Lua VM; the previously live Project VM remains untouched until the candidate is fully accepted, and is retired only after successful replacement. RmlUi/frontend Lua uses a separate stable VM and is not transplanted during gameplay-session replacement.

Script errors use `core::Result<..., ScriptError>` with stable error categories, chunk/source
identity, message, and traceback. No C++ exception crosses the runtime boundary.

## Focused Room preview environments

`ScriptRuntime` supports isolated environment handles for focused preview. Each candidate receives a
fresh `_G`, environment-local standard/API tables, the same restricted library profile, and
environment-bound load behavior. Failed and superseded candidates destroy their environment, so
globals or nested table mutations cannot leak into the committed owner or a later candidate.

The focused query provider exposes only the candidate-wide union of lexically discovered and explicit
fallback reads. Definition, Variable, property, and Interactable-location queries outside that
admission fail deterministically. Room composition receives a narrower draft-mutation subset for
Character and Interactable IDs while sharing the candidate read environment with conditions, text,
and mounted Layout Lua. Inline and Project-file-backed gameplay composition, dedicated Layout Lua,
event attributes, inline/external scripts, templates, direct-string `AddEventListener`, and direct-string `load` use
this contract. Computed dynamic code and generated RML remain explicit unsupported-analysis cases.

## Audio

Lua audio always uses compiled audio Asset IDs. Audio Purpose is independent from lifetime,
ownership, pause policy, causality, and skip policy; the closed Purpose set is `music`, `ambience`,
`voice`, `sound-effect`, and `ui-sound`. Transient playback options include `gain`, stereo `pan`,
`fade_ms`, `pause_policy`, and `skip_behavior`. Voice playback also accepts `speaker`
(an optional Character ID) and `speech_sync` (default true). For example,
`audio.play("greeting", "voice", {speaker="hero"})` drives the hero's Voice-based speaking
animation, and `speech_sync=false` excludes a bark or grunt from the speech meter without
changing playback or its completion semantics. Unattributed Voice playback contributes only
to global speech reactivity. The same options apply to `audio.play_and_wait`.
Persistent loops are desired state rather than a
transient `loop` option. Missing IDs, non-audio Assets, invalid Purpose/options, or unavailable
backend execution return an explicit diagnostic and do not silently succeed.

The active `RuntimeCapabilitySet` routes the request through `RuntimeCommandGateway`, and the active
runtime session produces a typed `AudioOperation`. The engine-owned `RuntimePresentationBridge` accepts and orders
that operation, then `RuntimeAudioAdapter`
resolves the compiled Asset through the active project and executes it through `AudioSystem`. Lua
closures never capture `RuntimeSession`, `AudioSystem`, an audio backend, an asset loader, or a
filesystem path.

The non-waiting functions return after the operation is accepted. `play_and_wait` and
`stop_and_wait` suspend the current yielding Lua invocation and resume only after the exact
operation ID, flow owner, and script invocation handle complete. Backend failure cancels the
matching invocation with a typed diagnostic. Immediate scripts and synchronous expressions still
cannot yield.

Each `audio.play(...)` call creates an independent transient playback instance with an explicit
semantic Owner. Calling it twice for the same Purpose does not interrupt the first sound.
`audio.stop(purpose)` and `audio.stop_and_wait(purpose)` target transient playback of that Purpose for
the same Owner; they do not mutate or silently stop persistent desired loops. Ending the Owner
cancels its transient work and removes its desired audio without transferring ownership. Causal,
awaited, synchronized, disposable, and skip behavior are separate typed dimensions. `audio.play_ui`
is always disposable UI Sound on unscaled presentation time and cannot become a gameplay barrier.

`noveltea.audio.seek(target, timeMs, options)` (also `audio.seek`) submits a Disposable seek
to existing playback, not a new playback or saved cursor. The target is an owner-qualified
desired instance (for example `"background-music"` or `{ instance = "radio", owner = "session" }`)
or a transient Purpose scope (`"voice"` or `{ purpose = "voice" }`). Explicit desired instance
tables disambiguate IDs that happen to equal Purpose names. Desired instances default to Session
ownership; transient scopes default to the active flow owner, or Session when no flow is active.
The optional options table may specify `owner` and, for named-Room ownership, `room`.
The offset must be a nonnegative safe integer number of milliseconds. Success returns
`{ ok = true, matched = N }, nil`; an empty transient scope returns zero matches, whereas a missing
desired instance or invalid arguments return `nil, err`. Pending preparation requests retain the
latest accepted offset on their exact playback generation. Live requests prime off-callback
and change the cursor at a safe PCM read boundary. Loop seeks at/past the loop end clamp to
the loop start (`audio.seek_out_of_range`); one-shot seeks at/past physical EOF complete the
original invocation (`audio.seek_clamped_eof`). Backend seek failure reports `audio.seek_failed`
and cancels an awaited one-shot, terminates a non-awaited one-shot, or retains a desired
loop's prior cursor.

Persistent looping Music and Ambience use `DesiredAudioInstanceId` records:

- `audio.set_loop(instance, asset, purpose, options)` upserts one exact Music or Ambience instance;
- `audio.set_music(asset, options)` uses the reserved `background-music` instance and replacement
  key as the convenience single-BGM policy;
- `audio.clear_loop(instance, options)` removes one exact desired instance;
- `audio.clear_purpose(purpose, options)` removes every desired instance of that Music or Ambience
  Purpose within the selected Owner;
- `audio.state(instance, options)` returns one desired record, or `nil, nil` when absent.

Desired-audio options support `gain`, stereo `pan`, `pause_policy`, `fade_in_ms`, `fade_out_ms`,
optional `replacement_key`, and the normal presentation Owner selection. Desired-loop declarations
accept `loop_range` (`"inherit"`, `"full"`, or `{ startMs = n, endMs = n }`). The `audio.state`
query returns the declared override. Playback requests `play`, `play_and_wait`, `set_loop`, and
`set_music` accept optional nonnegative integer `start_ms`; the initial offset is not save state.
The default Owner is
`session`; Scene, current-Room, and named-Room ownership are available through the same Owner options
used by scoped presentation APIs. Multiple Ambience instances may coexist. Desired records save
semantic identity, Owner, Purpose, Pause Policy, gain/pan configuration, and loop/replacement intent,
then reconstruct with fresh backend voices. Decoder state, sample position, backend handles, and fade
progress are never exposed or persisted.

Audio Filter declarations are independent of playback. Gameplay and Gameplay Layout callbacks
may use:

- `audio.set_filter(target, filter, options)` to upsert one declaring owner's filter kind.
- `audio.clear_filter(target, kind_or_nil, options)` to remove one kind or all kinds for that owner.
- `audio.filter_state(target, kind_or_nil, options)` to query committed state. A specific kind
  returns a filter table or `nil, nil`; omitting the kind returns a map keyed by kind (empty when
  no matching filters exist).

The target is `{kind="bus", purpose="music"}` (Music, Ambience, Voice, or SoundEffect;
UiSound is forbidden), or `{kind="instance", instance_id="radio", instance_owner="session"}`.
A string target is an instance shorthand. An omitted instance owner defaults to the declaring
owner, except `background-music` defaults to Session. Use `instance_room` for a named Room target.
Options select the declaring `owner` (default Session; Scene, Dialogue, current-Room, and
named-Room scopes are available), `room` for a named Room, and a mutation-only `fade_ms`
(integer 0–30000, default 0). Queries select `scope="effective"` (default) or `scope="owner"`;
the latter exposes stored declarations even when the target instance is absent.
The Dialogue scope is specific to Audio Filter declarations and targets; other Lua presentation
APIs retain their existing accepted owner scopes.

Filter tables use `kind="high-pass"` or `"low-pass"` with `cutoff_hz` (20–20000),
`order` (2 or 4, default 2), and `wet` (0–1, default 1). Reverb uses `kind="reverb"`,
`room_size`, `damping`, `wet` (default 0.35), and `width` (default 1), all 0–1.
Unknown fields, invalid values, and non-gameplay targets are rejected. For example:

```lua
local ok, err = audio.set_filter(
    {kind="instance", instance_id="radio", instance_owner="session"},
    {kind="low-pass", cutoff_hz=400, order=4},
    {owner="scene", fade_ms=250})
if not ok then error(err) end
```

Stage Controller callbacks cannot mutate Audio Filters. Changes are deferred through the
runtime command gateway; queries see committed state, not queued mutations.

Example:

```lua
local ok, err = audio.play_and_wait("door-opening", "sound-effect", {
    gain = 0.8,
    pan = -0.2,
    fade_ms = 50,
})
if not ok then
    error(err)
end

ok, err = audio.set_music("courtyard-theme", {
    gain = 0.7,
    fade_in_ms = 500,
    fade_out_ms = 750,
})
if not ok then
    error(err)
end
```

The deleted `audio.play_sfx`, `audio.play_track`, alias helpers, mixer-bus controls, and raw-path overloads
are not compatibility APIs.

The standalone `--demo rmlui` sandbox boots a small compiled-project fixture and uses the same
`audio.play(...)` API as a game. It does not install a separate demo-only audio API.

## Determinism, Map, layout, pause, and text log

Random state is owned by `SessionState` and persisted in the current save state inside Save File V1. Invalid ranges fail before
consuming a draw. Gameplay pause is session-only: it stops typed flow/time/input advancement before
the next instruction, remains visible in typed UI/debug views, permits control operations such as
resume and load, and is reset by save restoration.

Map activation is stateless presentation-wise: `noveltea.map.activate(map_id, connection_id)` verifies
that the authored Connection currently has an exit owned by the active Room and queues that exact
normal Navigation Attempt. It does not own focus/open/pan/zoom state and deliberately avoids
synchronously evaluating Lua Room guards while already executing Lua; the queued navigation attempt
runs the authoritative guard/rejection lifecycle. Reserved Layout calls mutate validated runtime
slots; custom Layout calls mutate stable owner-scoped mounted intent with the complete typed policy.
Direct Lua text-log entries require the `system` origin plus a compatible kind and markup; accepted
entries use the normal typed log and save path.

## Assets

Asset-backed chunks resolve through `AssetManager` logical paths. Package validation proves required
script resources exist, then certification loads each referenced chunk without side effects before
the runtime session starts.

## Rules

- Do not add JavaScript or compatibility shims.
- Do not expose arbitrary JSON project/save state.
- Do not capture legacy session/controller/dispatcher pointers in Lua closures.
- Do not capture renderer, audio, platform, or other backend service pointers in public Lua closures.
- Add gameplay helpers through `runtime::RuntimeCapabilitySet` and the Lua capability bindings with strong IDs, typed results, and representative
  failure-path tests.
