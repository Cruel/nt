# Internal Host Contracts

Date: 2026-07-17

Status: Current private host contract reference.

## Purpose

These contracts define the narrow typed seams used by the extracted host owners. They do not create a
service locator or change runtime, presentation, Layout, preview, checkpoint, or transition semantics.

The contracts are private implementation headers under `engine/src/host/` so normal application
consumers do not acquire a second public host API while `Engine` remains the application-facing
facade.

## Runtime dispatch and publication

`runtime_host_contracts.hpp` defines `HostRuntimeDiagnosticRecord`, pairing a retained
`core::Diagnostic` with the `HostFrameStage` that emitted it. `GameHost` returns
`runtime::RuntimeDispatchResult` directly without an intermediate host copy; an accepted result
means only that the runtime disposition is not `Failed`, and does not imply that a new publication
was produced. Events and diagnostics remain ordered output from the same dispatch and must not cause
recursive dispatch. `GameHost` pushes immutable gameplay UI projections through `RuntimeUiHost` and
retains its latest publication, observations, and ordered events for direct read-only inspection.

`HostInputRouter` remains the sole RmlUi/Layout admission authority. After it projects host pointer
coordinates and admits gameplay, `WorldHotspotController` performs backend-neutral hit testing and
primary-pointer capture against the committed world generation. Hotspot identity remains internal to
that presentation gesture; successful release returns the resolved semantic target. Interaction
subjects are dispatched through ordinary subject-selection input and Room Exits through ordinary
navigation, so pointer and non-pointer paths share one runtime identity. UI admission changes,
focus/window/touch cancellation, presentation replacement, reset, preview pause, and shutdown cancel
world hover/press/capture state before any runtime work is submitted. Focused authoring previews keep
this controller disabled.

The semantic action routing seam accepts an explicit host action context (Hide UI, Shell, modal
Stage Activity, VN, or Exploration), current player settings, action catalog, and context
generation. Devtools retains first refusal, followed by unhide, Shell, modal cancel/Back,
RuntimeUI and scroll ownership, VN actions, then Controller actions. System Back is a separate
normalized event rather than a remappable Escape token. A semantic key claim owns its physical
press/release sequence across context changes; held actions are released once when the context,
binding overrides, or generation changes, and cancellation does not create a fresh press in the
new context. Synchronize at publication/frame boundaries even when no new input arrives.
Touch actions are decided only on release after the entire single-finger sequence remains
unclaimed; scroll ownership is determined at the initial RmlUi hit. ActiveText owns a tap
(including embedded interaction objects) but yields a swipe: crossing the tap radius cancels
the RmlUi press before the eventual release, without synthesizing a click. Other non-scrollable
UI controls retain tap ownership and do not become swipe targets. Multi-touch Devtools
capture cancels the pending gesture. Touch-generated compatibility mouse events cannot emit a
second gameplay action. Gesture classification uses logical host pixels (12-pixel tap radius,
48-pixel minimum swipe, dominant axis at least 1.25 times the other axis).

The live runtime supplies the committed action context and consumes
`HostInputRouteResult::input_actions`, including release events. The inactive context retains
the existing detached focused-preview raw key path. Continue passes through the RuntimeUI
ActiveText admission path; modal Cancel resolves the Activity's escape behavior. Shell
navigation uses canonical semantic navigation rather than a second physical input route.
SettingsMenu capture runs after Devtools but before Shell navigation, claims the captured
physical sequence, and commits a typed binding edit through the active profile repository.
The remaining VN playback actions are an explicit consumer boundary for the playback owner.

## Layout realization

`layout_realization_contracts.hpp` keeps logical mounted Layout state in the existing presentation
contracts and adds host-only realization requests:

- realize or update one stable mounted instance from a built-in, logical asset path, fragment, or
  memory source;
- remove one stable realization; or
- recreate current realizations after a backend generation change.

Every request carries a host generation. Realize requests also carry the source presentation
revision, mounted instance identity/policy, composition group, document identity, and typed source.
Results distinguish creation, replacement, update, removal, recreation, no-op, stale rejection, and
failure and retain typed diagnostics. This is the seam later owned by `LayoutRealizer`; it is not a
second logical Layout manager.

## Generations and frame stages

`host_lifecycle_contracts.hpp` defines:

- monotonic `HostGeneration` and `BackendGeneration` identifiers used to reject stale completions,
  Layout realizations, and captures; and
- stable `HostFrameStage` identifiers in execution order for diagnostics and characterization tests.

The frame-stage vocabulary records orchestration order only. It does not make lower runtime or
presentation modules aware of SDL, bgfx, RmlUi, miniaudio, or ImGui.

## GameHost lifecycle ordering

Loaded-game lifecycle replacement is synchronous, generation-scoped, and idempotent.
The authoritative ordering is:

1. **New game or project reload:** fully resolve, validate, construct, start, optionally stop, and
   prepare candidate host resources without mutating the current game. Runtime-package candidates
   use an isolated project asset context during decode, Lua certification, asset-backed startup
   invocation, initial publication, and host preparation. `GameHost` supplies that same read-only
   candidate asset context to preparation hooks, including Layout dependency validation, rather than
   allowing them to consult the live project's assets. The live `project` namespace and its source
   generation are not changed on any precommit failure. After preparation succeeds, atomically swap
   the candidate project mounts into the live `AssetManager`, then
   detach current RuntimeUI and system-Layout bindings, detach the old presentation port, detach
   host-owned project resources, terminate old presentation work with `ProjectReload`, activate the
   candidate presentation state, install the candidate, commit its host resources, and attach its
   RuntimeUI/system-Layout bindings. Only after the complete candidate is attached do session and
   backend generations advance and the old `RunningGame` is destroyed. Any failure before that
   point preserves the previous game and generations; an attach failure restores its resources and
   bindings before returning failure.
2. **Start and stop:** the first accepted Start moves a stopped game to `Running`; the first accepted
   Stop clears deferred host inputs, cancels runtime transient work through the runtime transaction,
   and moves the game to `Stopped`. Start while already running and Stop while already stopped are
   successful no-ops. Frame advancement occurs only while the loaded game is `Running`.
3. **Reset and save load:** Reset and Load remain one runtime dispatch transaction. A successful
   Reset or Load invalidates the old runtime capability generation inside `RuntimeSession`, clears
   deferred host inputs, advances GameHost session and backend generations, and rebinds generation-
   scoped RuntimeUI and shell handlers before later input is admitted. Save does not replace a
   generation. Failed Reset or Load leaves the current generations unchanged.
4. **Host suspend and resume:** only actual platform lifecycle edges (window minimization or app
   backgrounding) suspend the host; ordinary keyboard/pointer focus loss does not. Only the first
   suspend edge freezes host/runtime advancement and only the first matching restore/foreground edge
   re-enables it; repeated notifications are no-ops. Deferred backend facts remain queued until a
   resumed running frame can dispatch them.
5. **Backend reset:** the first begin-reset edge advances the backend generation, discards queued
   facts from the replaced backend, terminates active presentation operations, and blocks runtime
   dispatch and project replacement. Finish-reset reconciles the current publication into the new
   backend generation and flushes resulting facts. It remains active after a failed reconciliation
   so the caller can retry; repeated begin or successful finish calls are no-ops.
6. **Engine shutdown:** stop the Engine loop and devtools first, then advance GameHost session and
   backend generations, detach RuntimeUI/system-Layout bindings, terminate presentation work,
   destroy the `RunningGame` so runtime capabilities are invalidated, and clear loaded-game state.
   Engine then detaches RuntimeUI realization, resets world/UI/clock state, and shuts down audio,
   scripts, renderer, and platform in dependency order. Native teardown may synchronously complete
   the final executor drain. Web teardown never spins or sleeps the browser owner thread: it begins
   cancellation, services one shutdown step, and reschedules deferred cleanup through the browser
   event loop until worker joins and owner completions are complete. Repeated shutdown is a no-op.

Every deferred runtime completion carries both the GameHost session generation and backend
generation. A late completion from either a replaced game/runtime generation or a reset backend is
discarded with a typed diagnostic. Direct requests captured by old RuntimeUI bindings fail against
their captured session generation. Runtime capability generations continue to fail closed in
`RuntimeSession` and `ScriptRuntime` after Reset, Load, project replacement, or shutdown.

## Dependency constraints

The internal contracts reuse existing backend-neutral domain/runtime/presentation values and current
typed material, audio, and display-profile values needed by preview tooling. They do not include
SDL, bgfx, RmlUi, miniaudio, ImGui, Lua/sol2, JSON, or editor transport types. Concrete owners remain
responsible for translating backend failures into `core::Diagnostics` before crossing these seams.

## Current integration

`GameHost`, `LayoutRealizer`, the decomposed RuntimeUI owners, `HostInputRouter`, and `PreviewHost`
implement these contracts. The contracts remain private and do not create a second application-facing
host API beside `Engine`.
