# Runtime Documentation Overview

Feature subject identity, Hotspot hit testing, semantic target dispatch, Room-exit routing, and
pointer consumption are specified in
`docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md`.

## Purpose

Use this entrypoint before changing runtime state, playback, Lua scripting, runtime shell/layout flow, save/autosave behavior, package export, full-game preview, debugger, recorder, or test playback behavior.

## Current Documents

- [Native Compiled Project certification](certifications/NATIVE_COMPILED_PROJECT.md) describes
  C++ compiler and Flow Prediction ownership, the cold Project-to-wire
  certification command, and the boundary before native runtime preparation.
- [Native Prepared Runtime Artifact certification](certifications/NATIVE_PREPARED_RUNTIME_ARTIFACT.md)
  describes C++ artifact assembly, independent Feature Lab parity, quality and
  blocked-path tests, and the remaining physical export/invalidation boundary.
- [Native Runtime physical preparation](certifications/NATIVE_RUNTIME_PHYSICAL_PREPARATION.md)
  documents pinned source verification, native shader and video preparation,
  notices and cold package evidence.
- [Native Runtime cache lifecycle](certifications/NATIVE_RUNTIME_CACHE_LIFECYCLE.md)
  documents CLI cold-to-warm builds, safe native cache publication, regeneration
  and failure recovery for Test and Runtime Package commands.
- [Native CLI cold Feature Lab acceptance](certifications/NATIVE_FEATURE_LAB_COLD_ACCEPTANCE.md)
  certifies relocated, ScriptC-free 43-Test playback and real Runtime Package
  ZIP/export behavior from a cold native build.

- `docs/architecture/RUNTIME_EXECUTION_AND_CAPABILITY_SPEC.md` defines the target runtime-session,
  transaction, command/request, semantic capability, Lua-adapter, checkpoint-integration, and
  coherent-publication architecture that runtime implementation work must follow.
- `docs/runtime/STATE_AND_PLAYBACK.md` describes runtime input/output contracts, save policy, diagnostics, recorded playback, and remaining work.
- `docs/runtime/CINEMATIC_PLAYBACK.md` documents synchronized cinematic video media preparation, A/V clock and drift policy, Web autoplay unlock recovery, Scene/Lua defaults, deferred saves, and failure handling.
- `docs/runtime/PLAYER_PROFILES.md` describes the independent player profile persistence contracts and repository boundary.
- `docs/runtime/FEATURE_LAB_PERFORMANCE_DIAGNOSIS.md` records the Lab menu's prediction-requirement
  hotspot, actual WSL GPU identity, and the cache fix's measured verification.
- `docs/runtime/LUA_RUNTIME.md` describes Lua runtime direction and command API.
- `docs/runtime/DEVELOPER_DEBUGGING.md` defines the developer capability matrix, shared Devtools
  Snapshot/Console/Trace data plane, Lua `Debug.*`, RmlUi Debugger/native shortcuts, and the Feature
  Lab Rooms & Interactions diagnostic workflow.
- `docs/runtime/PACKAGE_EXPORT.md` describes runtime package layout, manifest, and editor hook.
- `docs/editor/preview/PREVIEW_AND_TEST_PLAYBACK.md` describes editor-side preview/test playback integration.
- `docs/editor/preview/ENGINE_PREVIEW_COMMUNICATION.md` describes preview iframe protocol and transport behavior.

## Feature Lab Baseline

- [Feature Lab baseline certification](certifications/FEATURE_LAB_BASELINE.md) records the
  comprehensive non-Map Project verification and its explicit acceptance limits. The Project
  catalog owns implemented checks, automation-only classifications and owner-deferred coverage;
  its accounting view is generated from catalog/Test data. Population planning is retired.

## Code Areas

- Backend-neutral runtime execution lives under `engine/src/runtime/` and public contracts under
  `engine/include/noveltea/runtime/`; both are owned by `noveltea_runtime`.
- The Lua adapter lives under `engine/src/script/lua/` and is owned by `noveltea_script_lua`.
- Host publication, preview, audio, and RmlUi realization are consumers under `noveltea_engine`, not
  runtime owners.
- Semantic script access is owned by `runtime::RuntimeCommandGateway`; runtime execution reaches Lua
  through `runtime::ScriptInvocationPort` and engine-issued capability profiles.
- Preview transport/protocol types live in editor shared/preview modules and the engine preview web wrapper.
- Full-game preview/debugger/recorder UI lives under editor renderer preview/test editor surfaces.
- Package/export builders live in editor main/shared services and runtime package code.

## Asset Progress and Presentation Publication

Runtime asset preparation is asynchronous and is serviced through
`AssetManager::service_asset_progress_on_owner()`, driven by the engine owner-frame loop. Request execution priority
and host-blocking urgency are separate contracts: `AssetRequestReason` controls preparation priority,
while `AssetRequestUrgency` determines whether pending work selects the engine's loading-frame job
budget. Mandatory publication and causal audio are Blocking; disposable cosmetic audio and editor
audio-preview requests remain Background while still using Demand priority. Deferred request
servicing belongs to `AssetManager`'s owner-frame progress boundary rather than to presentation consumers.

Mandatory presentation assets publish transactionally through `MandatoryPublicationScope`. A ready
lease set becomes a candidate, remains pinned while backend state is realized, and becomes current
only after explicit transaction commit. Commit rechecks the source generation; failure or RAII
rollback leaves the existing publication intact. Runtime may retain exactly one predecessor
publication while a finite visual operation still needs the old revision, then explicitly releases
that predecessor after the operation settles.

Runtime and focused editor preview own independent publication scopes. Runtime realization resolves
only runtime candidate/current/predecessor leases; focused-preview realization resolves only focused
candidate/current leases. A source refresh may therefore leave an older focused publication pinned
without allowing it to satisfy a newer runtime realization, and neither scope can replace or clear
the other's publication. See `docs/assets/OVERVIEW.md` for request, residency, prefetch, telemetry,
and lease-lifecycle details.

## Scene Runtime Boundary

Scene execution is an ordered Event cursor owned by each Flow invocation. A Scene invocation selects
its Stage once before its first runtime Event. `inherited` keeps the caller presentation,
`staged-room` resolves Room visual composition without changing Current Room, Location, Active Room
Context, Hotspots, eligible Interaction subjects, or Room lifecycle, and `blank` supplies an
invocation-local background/Layout presentation without requiring a Room.

Scene Stage presentation is projected from active Flow frames and is owner-qualified by the Scene
invocation. Child Scene presentation therefore overlays caller presentation and disappears when the
child frame returns. Dedicated `scene-text` and `scene-choice` System Layout Roles realize Scene
narration and Scene choices independently from the Game HUD and Dialogue UI. See
`docs/engine/SCENE.md` for the current authoring/compiled/Event contract.

## Flow Prediction Boundary

Speculative Flow prediction consumes compiler-generated `Flow Prediction Index` metadata carried by
the Compiled Project rather than rediscovering supported prediction topology from raw Scene,
Dialogue, Room Lifecycle, or Gameplay Command definitions at runtime. The metadata is optimization
only: it never drives canonical Flow execution, and a missing/unused prediction index leaves gameplay
correctness unchanged because mandatory asset publication remains independent.
This is the sole production speculative traversal boundary: there is no raw-definition
direct-next/adjacent fallback or compatibility bucket path alongside `runtime::FlowPredictor`.

`RuntimeSession` retains one requirement-discovery cache for its immutable Compiled Project. Its key
contains the normalized discovery context and active Scene/Dialogue/resident Room roots, including
navigation, invocation bindings/results, and suspended/detached Flow. Scene completion bookkeeping and
Dialogue reveal progress do not change semantic root identity; continuation, cue, effect, and wait
frontiers do. Global values and shared Condition facts are excluded from discovery input, and future
resident-Room speculation remains excluded from this authoritative prepass. The cache stores only
required property/Condition identities, including separately scoped invocation requirements. Every
publication rereads authoritative values and evaluates Conditions in the current binding context;
those live facts still reach the asset gate's existing changed-context/plan reconciliation boundary.
Ordinary clock publications therefore do not retraverse an unchanged prediction frontier or freeze
prediction facts. No persisted schema or mandatory asset-publication semantics change.

`runtime::FlowPredictor` exposes a read-only semantic projection over the generated index. In addition
to Scene and Dialogue entry roots, active Scene and Dialogue Flow can be rooted at their current
`SceneFramePosition` / `DialogueFramePosition`, and prospective Room entry is a first-class prediction
root. A separate resident-Room root is admitted only after a Room is Current; it names the currently
plausible Interaction/default/fallback programs and action Layouts without changing the memory pool or
making those paths part of adjacent-Room entry prediction. Prospective Scene prediction begins at
Scene entry and sees the invocation Stage once; active Scene prediction begins at the current step (or
terminal) and does not replay already-consumed Stage/Event dependencies. Scene control follows generated
sequential, ordered-Condition, and Choice edges rather than walking the raw Scene program. Awaited child
Scene/Dialogue Flow is traversed before the caller continuation, while a detached Scene contributes an
immediate parallel root whose deeper continuation is demoted relative to foreground work. Short
deterministic waits increase execution distance while retaining expected continuation; stronger waits
and player decisions retain later reachability but demote it to alternatives. This is semantic horizon
ranking, not a probability model.

Dialogue prediction uses the same horizon and projection semantics. Entry prediction introduces the
Dialogue's initially visible Stage/media state once. Execution-local slices cover the current line/cue
cursor, speaker and Stage/media Character presentation, voice/SFX/media dependencies, Gameplay Command
effect cursors, Call-Scene ordering, redirects, Choices, and completion Flow. A live effect cursor does
not replay effects that runtime has already consumed; a command that is currently awaiting completion is
treated as consumed before prediction resumes. Choice presentation is the expected frontier and viable
outcomes are alternatives. Lua remains opaque and may invalidate projected facts without executing.

The Runtime Session publishes the authoritative foreground Scene or Dialogue identity and execution
position alongside each immutable runtime publication. The host forwards that execution snapshot to
the mandatory-asset gate after publication succeeds, allowing speculative prefetch to rotate from the
live Flow position even when the rendered presentation snapshot is unchanged. These execution snapshots
are prediction input only; presentation reconciliation and mandatory correctness remain driven by their
existing authoritative contracts.

A Room publication carries an optional resident-Room prediction root derived from already-resolved
runtime UI state once that Room is semantically committed for prediction. A settled Current Room is
eligible, and an animated Room navigation becomes eligible as soon as its target Room commit succeeds,
even while the active Room transition is still awaiting presentation completion. Pre-commit Room
transition stages remain ineligible. Runtime reuses the Verb availability already resolved for the
publication and admits only Interaction/Verb programs whose slots have eligible committed-Room
subjects; it does not evaluate Interaction Guards merely to improve speculation. The same structural
matching query accepts an explicit Room plus eligible-subject set, so future-Room prediction can reuse
Current-Room selector semantics without constructing a hypothetical Room presentation. Its candidates
also retain the owning Verb, binding count, and whether structurally plausible primary one-click
activation exists, providing ranking metadata without evaluating Offer conditions. The predictor does
not re-evaluate Verb availability, execute Lua, or clone the Runtime Session: runtime supplies the
semantic program/Layout identities after the normal publication has resolved them. During the
post-commit transition wait, the resident root and target Room's prospective navigation roots are
combined with the still-active Room-transition prediction in the same speculative plan rather than
replacing it.
Resident dependencies are alternatives (`PossibleNext`) and provenance identifies the resident root
and committed Room. Re-publishing an identical resident root is a no-op for speculative generation
replacement, while a semantic change refreshes the one shared prefetch plan.

Ordinary Room exits continue through the same adaptive Flow-prediction horizon after a prospective
adjacent entry projects its successful lifecycle. The immediately adjacent exit still uses the
Runtime Session's authoritative guard facts and requirement collection. Later hops use compiled Room
structure plus already-admitted prediction facts; unavailable deeper guard facts remain alternatives
rather than triggering eager context discovery. Room-hop recursion shares the existing wave limit and
structural ceiling, treats sibling exits as independent paths, and cuts active Room cycles, so Warm
budget analysis can stop or enlarge the same speculative frontier without a separate prediction engine.

Runtime Session also publishes conservative resident-action candidates for future Rooms from the
current authoritative world placement and compiled Room/Interactable structure. This is a simple
whole-world structural pass: it does not execute Lua, synthesize a future Room presentation, or add a
property-dependency graph, and future resident actions are excluded from the authoritative prediction
requirement prepass. When a prospective or deeper Room handoff reaches one of those Rooms, its resident
hint and plausible actions join that same Flow traversal. Ranking remains entirely on the existing
`execution_distance` axis: future Room entry/presentation stays ahead of resident work at that horizon,
primary/default one-click actions use the resident horizon directly, direct secondary actions receive a
larger offset, and multi-binding command-building actions receive a still larger offset. A Current Room
uses the same action metadata from distance zero, so equivalent primary/default work is promoted when the
Room becomes Current. Room `entry-path` hints remain attached to entry/presentation distance while
`resident` hints follow the resident-action horizon.

Editor/tooling inspection has two deliberately different read-only views over this same machinery.
Outside a live Runtime Session, the editor may project the compiler-generated Flow Prediction Index
to show potential semantic slices, deterministic edges, alternatives, effective dependency groups,
wait/decision frontiers, and opaque commands; it must not evaluate Conditions or implement a second
prediction traversal in TypeScript. During Play/debug, asset-profiler generations expose the exact
normalized candidate plan consumed by the runtime prefetch planner, including ranking inputs,
estimated cost, confidence, and compact semantic provenance. These automatic entries are derived
tooling data only and are not editable Project data or a stable serialization contract for the index.

Projects may additionally author supplemental prefetch hints. Only the authored intent is persisted;
its effective expansion remains derived compiler/runtime data. Precise hints bind to a semantic Flow
Prediction point and inherit that point's prediction distance/confidence. The initial direct target
vocabulary is Asset, Scene, Dialogue, Room, and Layout. Asset/Layout targets introduce ordinary
semantic dependencies at the attachment distance, while Scene/Dialogue/Room targets enter the same
Flow predictor as synthetic roots at that distance rather than requesting a transitive eager-load
closure. Room convenience attachments provide two broader scopes: `entry-path`, evaluated for a
prospective successful Room entry, and `resident`, evaluated while the Room is current. Supplemental
hints have no numeric priority or private Condition language; ordinary planner ranking, Warm budget,
structural caps, and deduplication remain authoritative. When automatic and authored intent resolve
to one effective candidate, the planner keeps one operational request while retaining both provenance
paths for tooling.

Opaque Flow points also expose profiler-only frontier context for the logical prediction generation.
The request/orchestrator layer still reports an ordinary Demand `PrefetchMiss` without knowing about
Flow. In an editor-profiler build, the profiler may correlate that miss with the active generation
only when the missed request was not already present in the prediction plan and exactly one opaque
semantic frontier is available. The resulting opaque-prediction miss is optimization guidance only:
it does not affect Project validity, mandatory publication, gameplay execution, or residency policy.

Prospective Room entry composes the canonical successful transition order (source `before_leave`,
target `before_enter`, target Room presentation, source `after_leave`, target `after_enter` where
applicable) and deliberately excludes rejection programs. Compiler-lowered Gameplay Command summaries
can hand off to Scene or Dialogue and carry a narrow disposable projection of typed Global Property
mutations into later Conditions. Known Conditions select an expected branch; unknown or Lua-dependent
Conditions widen alternatives. Lua is never executed or analyzed, and an opaque Lua command discards
projected state while prediction continues through statically known Flow. Traversal detects cyclic
generated topology and terminates it without changing gameplay. This remains speculative metadata only;
it does not clone a Runtime Session or participate in authoritative execution.

## Agent Rules

Keep runtime command, Lua API, and preview protocol changes documented together. A protocol change that affects editor preview must update the relevant runtime doc and `docs/editor/preview/ENGINE_PREVIEW_COMMUNICATION.md`.

When adding runtime behavior that should be test-recordable, update the test/recorder docs and make clear whether saved authoring tests can currently replay it.

Do not add JavaScript/Duktape compatibility. Lua is the only runtime scripting target.
