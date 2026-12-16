# Runtime State and Playback

## Runtime Composition

`runtime::RunningGame` owns one validated `LoadedCompiledPackage` and constructs one
`runtime::RuntimeSession`. The session references immutable `CompiledProject` definitions and owns
the mutable execution composition: `SessionState`, the `RuntimeWorld` Gameplay Instance boundary,
feature state/views, `FlowExecutor`, script gateway, playback state, and pending typed operations.
`RuntimeWorld` is stored with the session-owned runtime executor and borrows both `CompiledProject`
and `SessionState`; it does not copy definitions or create a second mutable state authority. Runtime
consumers obtain immutable Room, Character, and Interactable configuration only through
`RuntimeWorld::resolved_configuration(...)`, and gameplay-instance Property reads use `RuntimeWorld::resolve_property(...)` so Trait-backed Property resolution remains behind one world/property-resolution seam.

Gameplay mode is represented by typed Room, Flow, or Ended state. Presentation loading/error UI is
not persisted gameplay mode.

## State

`SessionState` stores typed variable values, typed property overrides, room visits, interactable
locations, Character world state, history, inventory selection, deterministic random state,
session-only gameplay pause, and authoritative desired-presentation records. Production runtime
lookup and mutation of declared Rooms, Characters, and Interactables crosses `RuntimeWorld`; the
underlying values remain owned by `SessionState` and the definitions remain owned by immutable
`CompiledProject`. Desired presentation uses one closed owner vocabulary:
live Scene invocation, current Room visit, named Room, runtime session, or shell. Actor, background
override, presentation-only prop, environment/loop, and mounted-Layout records carry stable typed
identities. Presentation plane does not imply authority; gameplay and shell records remain independent.
Identity-scoped Property reads resolve through the target runtime override, the target's more-specific authored value/default, any compatible attached Trait Default, and finally a typed missing result. Trait Property schema is owned by the Trait contract itself and is projected to the exact runtime owner where needed; there is no project-wide identity Property registry. Global Properties resolve their runtime override before their required authored default. Incompatible Trait schemas, conflicting Trait Defaults, and unsatisfied no-Default Trait Properties are rejected before runtime publication.

There is no JSON property bag, fake player object, legacy parent lookup, or mutable
`ProjectDocument`.

Feature-specific state publishes `TypedRuntimeUIViewState` for Room, Scene, Dialogue, Interaction,
Inventory, TextLog, and authored Map projections. The UI receives value views and stable IDs; it
cannot mutate gameplay state except through runtime inputs. Map open/focus/pan/zoom/mode are not
session state: each `<nt-map-view>` occurrence owns those values locally and may persist them only by
explicitly committing an authored Layout State Slot.

Scene-owned desired records are removed with their exact invocation frame. Current-Room records are
removed only after a successful Room departure, while named-Room records remain stored and become
inactive outside their Room. Room overlays are not a separate runtime lifecycle: authored overlays
lower to ordinary Room-owned mounted-Layout records. Reserved Layout slots remain deterministic
authoring/runtime shorthand for stable mount keys.

The view keeps authored `gameplay_paused` separate from `effective_gameplay_pause`. The latter is a
typed, non-persistent derivation of the authoritative explicit session value, visible mounted Layout
`PauseWhileVisible` requests, platform suspension, and engine/runtime suspension. The engine supplies
that same derived fact to both the gameplay clock and typed runtime input admission. Lua pause/resume
reads and mutates only the explicit session value; removing any one derived source cannot clear
another source.

## Inputs and Outputs

`RuntimeSession::dispatch(RuntimeInputMessage)` is the single input seam. The closed variant
covers lifecycle/time, continue/choice/navigation/interaction, debug mutations, typed save/load,
playback controls, and acknowledgement/cancellation of typed presentation/audio operations.

The settled `RuntimeDispatchResult` contains a disposition, at most one coherent
`RuntimePublication`, ordered `RuntimeEvent` values, diagnostics, and a closed budget outcome.
Dispatch failure is based on error or fatal severity, not the presence of any diagnostic. Warnings
remain observable without changing a handled input into failure. In particular, a direct Dialogue
Handoff without an awaiting Scene warns, advances once, and continues normally.
The budget outcome distinguishes normal completion, deterministic instruction-budget yield, rejected
self-generating command cycles, and Flow execution faults. The publication carries the gameplay UI
view, desired presentation snapshot, and idempotent observations in one settled envelope revision.
The presentation snapshot also carries its own strong target revision, which increments only when the
complete effective logical target changes; UI-only, observation-only, and backend-progress changes do
not advance it.
Presentation/audio operations are submitted synchronously through `PresentationRuntimePort` before
checkpoint settlement rather than emitted for UI discovery. Notifications, save outcomes, and
one-time observations are ordered events. Runtime-owned navigation, Flow, Interactable, and autosave
work stays inside the session-owned deferred command queue and never receives an external request
identity. Desired-presentation upsert/remove and reserved-Layout set/clear commands use that same
queue. Gameplay command capabilities reject shell-owned desired records. Payloads are typed C++
values, not generic JSON.

External editor/Web boundaries decode or encode named protocol DTOs around these variants. They do
not become runtime state.

Physical host input and gameplay commands emitted by Layout Lua are admitted through the mounted
Layout input-policy evaluation before gameplay handling. RuntimeUI routes host events through typed
lifecycle contexts from the top visible plane downward. A consumed event or `Modal` context stops
lower presentation delivery. `BlockGameplay` still permits lower presentation contexts to handle an
otherwise unconsumed event, but the mounted-policy result prevents subsequent gameplay fallthrough.
`Normal` permits gameplay only when eligible UI does not consume the event. System lifecycle,
save/load, and operation acknowledgements retain separate trusted typed paths.

## Flow and Waiting

`FlowExecutor` and specialized Room/Scene/Dialogue/Interaction handlers execute compiled programs.
Flow frames, continuations, blockers, and correlation handles use strong IDs. Input, duration,
presentation, audio, child-flow, and script waits are explicit. Presentation and audio completion
must acknowledge the exact owner/blocker handle before the wait is consumed.

Room execution mode and current-Room identity are intentionally distinct during navigation. The
Room-transition frame remains Flow-owned until its presentation wait and after-leave/after-enter
effects finish, so gameplay commands stay blocked. The authoritative Room visit changes at the
commit boundary, however, and publications expose that committed Room immediately as the persistent
base Room context. A nested Scene, Dialogue, or Interaction started by an after-enter effect may be
published beside that Room context; it does not delay or replace current-Room identity. Room
description continuation remains suppressed while the transition lifecycle is still Flow-owned.
Navigation rejection finalizes the failed pre-commit attempt before its declarative rejection program
runs: the authoritative Room visit is still the source, the transition is marked rejected rather than
half-committed, and Flow-capable rejection commands may suspend or call child Scene/Dialogue work.
The saved Flow cursor records that finalized rejection stage plus command position/result bindings so
restore resumes the rejection program instead of re-evaluating the failed guard.

## Saves

Slot Load and structured candidate restoration share the
`RuntimeSession::restore_candidate` hydration path. The public graphics-free
`RuntimeSession::restore_structured` entrypoint accepts a native `SaveState`, so
callers do not need to create a temporary save slot or decode a serialized
checkpoint to restore one. Both entrypoints restore through `FlowExecutor` and
run On Game Ready with the supplied candidate Project Lua VM. The caller owns
that fresh VM and candidate presentation ports until admission; profile context
is supplied independently of the saved gameplay state. Encoded bytes are
retained for the existing disk-save baseline, not written during hydration.

`SaveState` is a typed native snapshot. Its codec is an explicit serialization boundary and
validates Project identity plus the compiler-produced Save Contract, strong IDs, runtime values,
flow state, blockers, feature state, and safe-point rules. Normal load is strict and atomic: a missing
or mismatched Save Contract, stale declaration/reference, invalid value/type, or invalid Flow position
rejects the save without migration, repair, or partial restoration. The saved Project version remains
metadata and need not equal the currently loaded Project version when identity and Save Contract match.

Save File V1 persists the deterministic random-generator position, shared gameplay-instance allocator,
exact live Interactable Instance state including quantity and Location, and authoritative desired
presentation. It also persists validated engine-owned Layout State Slots. Ended Interactable identities
and authoritative references to them are invalid. Layout Slot values are recursive Persistable Value trees validated against the
compiled Layout State Shape; arbitrary Lua VM state, RmlUi DOM/focus state, metatables, and backend
objects are never encoded. It stores logical identities and owner-remap data rather than effective
snapshot caches, backend handles, or operation progress. Visit, Room, Flow, and Session Slot owners
remap with the same semantic lifetime rules as their runtime owners. Scene owners remap through
snapshot-local Flow-frame IDs; current-Room owners bind to the restored visit; named-Room and session
owners restore semantically; shell records are intentionally excluded. Exact authored Room-overlay defaults rebuild from compiled
definitions, while runtime mutations persist. Actor records retain only their selected idle ID.
Runtime-selected environment records retain owner/instance/stop key, typed resource and geometry
parameters, plane/order, clock, scroll rate, opacity, and visibility. Immutable Room environment
defaults rebuild from `RoomDefinition` and are intentionally omitted from save bytes. Active text and
active choice are retained. Map component focus/open/pan/zoom/mode and arbitrary RmlUi DOM state are
not retained; only an explicitly committed validated Layout State Slot can carry authored Map-view
state across save/restore. Runtime-selected desired Music and Ambience records retain
stable instance/owner identity, Asset, volume, semantic fade policy, optional replacement key, and
required `loopRange` in Save File V1 (`null` inherits the resolved physical Asset, `"full"` overrides
to full-file looping, or `{ startMs, endMs }` specifies explicit millisecond markers).
The initial-only `startMs` playback hint and live playback cursor are excluded from Save File V1;
unknown `startMs` fields in desired-audio save records are rejected.
Transient voice, sound-effect, and non-looping playback operations are not state and are omitted.
Runtime Session-owned gameplay cursor intent, Mount-owned Layout Lua cursor intent, and native cursor
realization are likewise transient host presentation state and are omitted; restored gameplay derives
cursor presentation again from live Layout behavior and any gameplay Lua requests made after restore.
Semantic gameplay pause is deliberately excluded: a successful restore resumes the saved
gameplay mode rather than inheriting a pre-load pause flag.

Environment, idle, and audio loop phase, decoder/sample position, backend epochs and handles,
material/GPU resources, effective snapshots, and finite-operation progress are never encoded. Restore
validates every saved owner, Layout State Shape/value, and resource before publishing a fresh
`SessionState`; invalid records fail atomically. Stateful Layout realization is then staged hidden,
input-disabled, non-pausing, and non-dismissible while reconstructed Slot values and resolved bindings
are already available to synchronous Layout Lua. The authored policy is admitted only after that local
reconstruction succeeds. Room resolution and presentation projection then rebuild the effective
target, and fresh world/audio backends start reconstructible loops at phase zero without fabricating a
completed operation or replaying an acknowledged one-shot.

`TypedSaveSlotStore` persists encoded save bytes without owning a JSON DOM. The memory
implementation supports preview/tests; the filesystem implementation supports players and keeps
slots below its configured root.

The runtime checkpoint service also owns a separate in-memory rollback timeline.
It retains structured `SaveState` snapshots, not encoded save strings or thumbnails.
A cursor partitions the retained entries into backward and forward history; selecting
a target clamps the requested distance to the available depth. Candidate hydration
forks the timeline without changing the source session, so rejection cannot consume
history. Admitting a new branch drops the forward entries. The timeline uses an
entry-count limit and a combined accounted-byte limit, with oldest-first eviction.
Accounting walks structured snapshot allocations, including vector and string
capacity, map nodes, nested values and the entry's ownership overhead. It
conservatively charges inline string capacity and estimated allocator/node
overhead rather than measuring whole-process heap residency. Capture shares
the ordinary retained save projection when both are promoted together.
It skips an individually oversized entry and reports a warning. On departure
the former current checkpoint counts against `maxSteps` even if the next
checkpoint cannot be retained.

Rollback capture reuses checkpoint readiness and admits settled dialogue/scene
text and choice waits, Room Exploration idle, and Scene Activity pre-entry; repeated
transactions at the same wait do not add entries. The ordinary retained save
baseline still has its independent time-refresh policy. A rollback candidate at
Activity pre-entry stays there until an explicit Continue, unlike an ordinary
disk Load, which retains its existing automatic entry behavior.

Project `settings.rollback` optionally configures history. Defaults are
`enabled: true`, `maxSteps: 100`, `memoryBudgetBytes: 33554432`, and
`allowAcrossChoices: true`, `allowAcrossRoomTransitions: true`,
`allowAcrossStageActivities: true`. The positive limits are capped at 1,000
entries and 256 MiB. Missing fields inherit defaults, including in existing
compiled Projects. A disallowed crossing clears earlier entries; disabling
rollback does not disable the reserved Quicksave slot. Gameplay Lua can also
request a barrier with `noveltea.rollback.block()`.

Authors can also set `blockRollback: true` on a Dialogue Line or a runtime
Scene step. When the Line is presented or the Scene step executes, earlier
history is cleared; the next settled checkpoint becomes the new earliest
rollback target. A conditionally skipped step or a skipped show-once Line
does not execute its barrier. Omission and `false` have identical behavior.

Text Log rows have monotonic, session-local occurrence IDs, preserved in
structured timeline snapshots and never reused after divergence. Disk Load
creates a new timeline and reassigns IDs to its loaded log. A row is jumpable
only when its exact interactive line checkpoint remains behind the live
cursor; immediate text, notifications and rows without a retained visit do
not alias unrelated checkpoints. The runtime UI exposes rollback/rollforward
availability and exact visit jumps. The host combines adjacent queued
rollback/rollforward requests, including direction changes, by clamping each
move against the logical timeline before a single candidate Hydration.
An unchanged final cursor requires no Hydration. The predecessor session and
Project Lua VM remain available until candidate presentation and UI admission
complete, including deferred mandatory asset preparation; rejected candidates
restore the predecessor without changing its history or session generation.

The reserved quicksave slot (`TypedSaveSlotId::quicksave()`, `quicksave.ntsav`)
is distinct from autosave and every numbered manual slot. Typed save/load inputs
can target it directly. Like manual saves, quicksave writes the latest retained
checkpoint immediately; it does not request deferred autosave capture. The
shell load menu exposes it separately, while the numbered save menu remains
manual-only.

`RuntimeSession` owns the runtime checkpoint service and one private, non-reentrant outer
dispatch transaction. Nested Flow, Lua, and deferred-command work appends to that transaction rather
than recursively dispatching. After commands and synchronous presentation/audio acceptance settle,
the service receives typed queue, Flow, Lua, presentation-barrier, and mutation facts. It continuously
publishes deterministic readiness and replaces one immutable retained candidate only at an eligible
semantic boundary. Structural changes capture checkpoint state immediately; time-only changes coalesce
on one second of deterministic elapsed runtime input, while unchanged idle transactions do not
re-encode. Ordinary advancement of a Model clip or Model motion phase is a time-only
change; commands that alter playback intent remain structural. Ambient clip advancement while
gameplay is paused contributes to checkpoint cadence without advancing gameplay play time.
A manual save is retained by default: it immediately writes the latest already-promoted
checkpoint and never forces capture of the current live state. An autosave is deferred by default: it
waits for the first newly promoted eligible checkpoint after the request and pins that exact revision
for retry if the slot write fails. Successful Layout State Slot commits and clears are structural checkpoint mutations; a subsequent
retained save includes the committed tree or its removal, rather than waiting for unrelated gameplay
or elapsed time to invalidate the candidate. Retained checkpoint publication does not request a visual thumbnail.
A thumbnail capture is queued only after a manual save, autosave, or other typed save-slot write
actually persists that checkpoint, and the asynchronous result updates only slots still bound to the
same checkpoint revision whose current save bytes, metadata, and thumbnail still match the captured
checkpoint. Slot contents are authoritative: deletion and direct replacement through the store need
no notification to the checkpoint service. Attachment checks existence and reads current contents
before writing, so it neither recreates deleted slots nor overwrites changed contents. Store access
and attachment are serialized by the runtime owner; this is not a cross-process compare-and-swap
contract. Completed or invalidated slot bindings are removed immediately, including on partial
failure. A retry rechecks remaining slots without replaying completed writes; retained checkpoint
thumbnail state and the pending capture commit only after all remaining writes succeed. Save formats
are unchanged.

The presentation coordinator publishes exact causal status before backend work. Awaited finite
presentation/audio, voice and gameplay SFX until semantic termination, ActiveText reveal/fade, and any
opaque Lua suspension block checkpoint replacement. Those barriers do not invalidate the latest
retained checkpoint, so a manual save can still persist it while new promotion is ineligible.
Reconstructible desired actor idles, environment loops, Layouts, validated Layout State Slots, and
desired audio remain checkpoint-safe; backend transition progress, tween progress, audio voices,
decoder positions, arbitrary Lua tables, and RmlUi state are never runtime checkpoint facts.

Detached Scene execution is part of `SessionState`, not a RuntimeSession side channel. A detached
branch may therefore participate in a checkpoint when its Flow stack is reconstructible: input and
duration waits are saved as logical blockers, while causal presentation/audio blockers, execution in
progress, faulted branches, and opaque script suspension reject candidate projection. Save/restore
uses one frame-identity mapping across foreground and detached stacks so handoffs, Flow-owned
presentation, Layout State ownership, and detached Flow ownership remain exact after fresh runtime
IDs are allocated. Active-Room-owned detached branches additionally retain the Room entry sequence
that bounds their lifetime.

The same checkpoint carries engine-generated Execution Provenance for active and historical Flow
invocations. Provenance stores causal parent/root/source relationships, the relationship kind, and
lifecycle state while referring to active saved Flow frames only where one still exists. Restore
recreates historical identities as fresh runtime IDs and reconnects the graph without rerunning
completed Events, Dialogue cues, lifecycle hooks, or detached work. Authored and compiled Project
documents contain no provenance fields.

Save/load requests travel through `SaveRuntimeInput` and `LoadRuntimeInput`. Unsupported or unsafe
save points return typed outcomes/diagnostics. `SaveDocument` and controller checkpoint JSON no
longer exist.

Localized causal presentation state is checkpointed by semantic Message occurrence rather than by
runtime locale. Active Scene/Dialogue text, open Scene/Dialogue choices, and runtime Text Log entries
retain the compact Message identity plus the argument values captured for that occurrence. The save
wire canonicalizes their redundant rendered text against the package's stable runtime source/default
catalog, never stores the player's active locale, and restore re-realizes those occurrences in the
current runtime locale before restored execution and `On Game Ready` proceed. Locale changes similarly
re-realize open choices and localized Text Log entries in place without re-running causal Lua. If the
locale publication fails, the previous PresentedText, active choice, Text Log, script locale, and cue
reconciliation state are restored together.

System save/load menus consume the published `CheckpointRuntimeObservation` and query
`TypedSaveSlotStore` for slot contents, then dispatch the same typed runtime inputs. Menu navigation,
confirmation state, and the mounted shell stack remain shell-owned ephemeral state and are cleared by
reset/load/project reload. Runtime user settings are passed as the typed `RuntimeUserSettings` value
and are not stored in gameplay checkpoints. Their separate strict Runtime User Settings Format V1
persistence document requires independent UI and text scales, `volumes` (master, music, ambience,
voice, sfx in [0, 1]), `textRevealSpeed` (0.25–4 multiplier or `"instant"`),
`autoAdvanceDelayMs` (0–10000 ms), `autoWaitForVoice`, `skipUnseen`, `skipAfterChoices`,
`touchGesturesEnabled`, `textLocale`, nullable `voiceLocale`, and `inputBindings`.
The retired scale-only document is invalid even with schema version 1. The input map contains only
overrides; a missing action or missing/null device inherits its Project or engine default. An empty
device array explicitly unbinds it, and a nonempty device array contains at most two distinct
device-appropriate Stage Controller key names (desktop also admits `wheel_up` and `wheel_down`).
An action whose two devices inherit is omitted from canonical output; a retained action writes
both device fields. Reconciliation discards overrides for action IDs no longer admitted and leaves
newly declared IDs inheriting defaults. Loading clamps scales against the accessibility policy on
the validated loaded compiled project, while disabled settings resolve to `1.0`. Accessibility
reconfiguration preserves the other user preferences.

The domain Input Action catalog defines engine defaults and overlapping VN, Shell, Controller and
modal input contexts. A rebind replaces one action's device overrides atomically and removes only
the assigned tokens from other actions in overlapping contexts, including inherited defaults.
Nonconflicting tokens and other device slots remain intact. Resetting an action inherits its
defaults and applies the same displacement rule; reset-all clears the override map. Controller
actions can share tokens with VN-only actions. Cancel, Pause Menu and UI Confirm must retain a
keyboard key and a gamepad button; conflicts that would empty either device are rejected without
changing settings. Wheel bindings are unavailable to essential actions, held Skip, and custom
Controller actions; F10 is reserved for Devtools and cannot be persisted as an override.
Project admission synchronizes the settings text locale with the negotiated startup locale
and drops an explicit Voice locale no longer present in the package. A rejected Project
replacement restores the previous settings together with the previous running game.
Packaged players open the active Player Profile's separate `settings.json` through the strict
text codec. Fresh or recovered profiles use the Project's default text locale; a valid stored
Supported text locale is restored before candidate startup and catalog/font admission unless
the host supplied an explicit locale. Obsolete, malformed, or unreadable settings are backed up,
diagnosed, and reset to defaults. Failed backups leave the original file untouched; subsequent
explicit settings saves may replace it. The live repository receives the admitted Input
Action catalog to reconcile stored overrides on load and copy. Retired IDs are discarded;
an otherwise well-formed binding graph that violates the current conflict or essential-action
policy is diagnosed and restored to defaults on load without losing other player preferences.
Explicit saves and copies reject unsafe binding graphs. SettingsMenu captures up to two keyboard
or wheel tokens and two gamepad tokens per action, with per-slot clearing, per-action reset and
reset-all. A captured event cannot also trigger Shell navigation.

At the compiled-project lookup boundary, an explicitly authored localized Source realization is
distinct from an absent realization. The purpose-aware audio lookup consults the voice locale
first for Voice cues only; an explicit Source or localized variant ends that lookup, while an
absent realization falls through to the text locale and finally the base Asset. Non-Voice audio
uses the ordinary text-locale lookup.

The optional `audioLocales` array in authored `i18n/project.yaml` declares voice-only
locale IDs (for example, `audioLocales: [ja]`). Each is distinct from text locales and
must be backed by at least one Audio Asset variant in `i18n/assets/<locale>.yaml`.
Voice-only locales cannot own image/video realizations or text catalogs. Runtime export
retains declared voice-only locales that have packaged variants in addition to its selected
text locales. Missing audio realizations remain absent rather than being synthesized as
explicit Source realizations, so the Voice fallback order is preserved in the package.

Runtime playback resolves transient operations, desired audio, and Controller SFX with an
explicit Audio Purpose; the mandatory readiness gate and structured Flow prefetch resolve the
same physical Asset before generating their typed request/cache keys. A live voice-locale change
rebuilds the dependency index and speculative plan at a settled publication boundary. It does not
replace active tracks, discard the current mandatory leases, or invoke text/font realization.
Player bus gains are applied separately from Project mix and the transient Music/Ambience
ducking envelope.
The five player volume preferences control six AudioSystem buses: UiSound has a dedicated
backend group but uses the same player volume preference as SoundEffect.
Typed Shell preference commands change one validated preference at a
time, persist it through the active profile repository, and republish the resulting settings
value. Failed saves reject the command without applying new bus gains or playback preferences;
Voice locale preparation is restored if saving fails. Text locale changes persist after semantic
and resource admission and before post-commit Cue/media realization.

## Playback and Debugging

Authoring tests compile with the project and lower to the named editor playback protocol. Playback
drives the same `RuntimeSession` input seam used by interactive preview. Reports encode the final
`RuntimePublication` with its gameplay UI view, presentation revision/summary, and published
observations alongside ordered events and diagnostics. Interactive preview retains that same coherent
publication directly; it does not read state back through RuntimeUI or recompute checkpoint facts.

Supported commands include lifecycle/time, continue, stable dialogue/scene choices, room exits,
interactable selection, typed interaction invocation, declared debug state changes, and authored UI
selector clicks. A Test containing a selector click uses the RuntimeUI playback runner: it realizes the
same compiled presentation through RmlUi, resolves a visible enabled target, verifies the target by
normal hit testing, and dispatches pointer move/down/up input through the RuntimeUI Layout-event seam.
Both headless runners fulfill load replacement through `RunningGame` candidate preparation/commit,
with a fresh bootstrapped Project VM; accepting the `LoadRuntimeInput` request alone is not restoration.
The UI runner preserves startup context in every publication so a later authored restart still routes
the current scenario. It prepares the frontend Lua VM with the Project localization catalog and active
runtime locale, as well as the compiled Layout sources. A successful `noveltea.notify` from a gameplay
Layout callback is observable through the same notification event expectations as Scene Lua; authors
do not need a separate Scene action to expose that notification. `localized-story-ui` in Feature Lab
checks both notification paths after real count changes. The UI runner reports uncaught RmlUi Lua
callback errors as `tooling.ui_test_rmlui_error` diagnostics with the error/traceback, including errors
raised after a committed mutation. Such errors fail playback without requiring an expectation;
`handled` still describes pointer dispatch, not Lua callback success. Selector-driven steps may be mixed with ordinary semantic RuntimeSession inputs, and both runners use
the same typed semantic expectations and playback-report format. Stable authored element IDs or
explicit test-oriented attributes are the selector contract; coordinate clicks are reserved for cases
where geometry itself is under test. Index-only ambiguous targets, arbitrary playback Lua, and old
assertion forms remain invalid rather than taking a compatibility path.

`FastForwardInput` is also a semantic Runtime Session input. It advances Scene/Dialogue semantic work
in order, crosses cues once, suppresses skipped disposable one-shots, and settles authored skippable
waits. It returns unhandled at genuine player/control barriers rather than fabricating a choice,
navigation decision, operation completion, or script result. Interactive preview first snaps any
already-active skippable finite presentation through the coordinator and feeds the resulting exact
completion input back through RuntimeSession, then continues with `FastForwardInput`; recorder and
headless tests therefore remain on the same semantic input/publication seam.

Recorder begin/end/clear/undo/replay are typed session inputs. Replayed steps therefore exercise the
same runtime state machine as live actions.

Native controller recording additionally exposes the accepted `RecordedControllerBatch` stream at
`RuntimeSession::recorded_controller_batches()`. Pending and rejected controller batches do not
appear in the stream. Native drivers retain the stream across a fresh session reset, enter Replay,
and submit the indexed batch inputs at the corresponding semantic boundaries. Presentation frame
callbacks cannot resubmit ambient writes while Replay is active. The native stream has not yet
been added to the saved authoring test format or editor recorder export; those tools cannot
currently capture and replay these transactions automatically.

## Presentation Boundary

`RuntimeUI` consumes typed publications/events and emits typed inputs through a host-provided
callback. Engine host orchestration owns session dispatch, desired-presentation reconciliation,
backend flushing, and later completion-input queuing. RuntimeUI stores no runtime-session pointer,
presentation-operation handler, or completion queue. Layout, transition, tween, audio, ActiveText,
and direct-render code remain presentation backends only. They cannot inspect compiled gameplay JSON
or own Flow/session/save state.

Authored Room Environment [Animation Visuals](../engine/ANIMATION.md) project semantic resource and
motion selection into the same immutable presentation snapshot. Their mandatory closure includes
all selected sprite frames. Sampling/phase remains backend-local on existing presentation clocks;
compatible republishes retain phase and reset/load reconstructs from semantic start/initial marker.
Owner-scoped Interactable desired-motion records save only target, motion, and reconstructible policy;
Character semantic state remains unchanged. See [Animation](../engine/ANIMATION.md). No Animation
frame cursor or epoch is added to SessionState, SaveState, or snapshot output.

Finite named-motion playback is also transient presentation realization. Play-motion binds exact
source/target revisions but does not mutate the underlying desired motion; transition-motion requires
the durable target to have been committed into the target revision before it can start. The
coordinator owns replacement, skip/cancel, barriers, and acknowledgement, while mandatory resource
preparation gates operation delivery. Save/load therefore reconstructs only the committed desired
motion/policy and never replays a completed or in-flight temporary motion.

Typed audio operations are consumed by `RuntimeAudioAdapter`. It resolves only compiled audio Asset
IDs and realizes semantic Purpose, Owner, Pause Policy, gain, stereo pan, causality, and skip policy
through `AudioSystem`. Project mix/mute settings and individual instance gains are independent of
Voice ducking. The Music and Ambience buses apply a smoothed multiplier after DSP, before player bus
and master gain. The Project's `voiceDucking` policy supports `attackMs` (default 80, range 0–5000),
`releaseMs` (350, 0–10000), and `holdMs` (100, 0–5000). Qualifying unpaused Voice playback drives
the shared gate; overlapping Voices do not restart the attack. A Scene or Dialogue Voice cue may
set `duck: false`, as may the options passed to Lua `audio.play` or `audio.play_and_wait`.
The last qualifying Voice leaving holds the current gain, then releases it. The envelope uses
rendered audio time, not gameplay time; zero attack/release still de-click over 5 ms.
Load, Reset, and Rollback admission keep predecessor audio live and stage candidate tracks paused, with a distinct
playback generation even when semantic audio operation IDs repeat. The shared bus envelope is reset
only after successful session publication; rejecting the candidate retires only its staged tracks
and restores predecessor presentation operation registrations and causal completion targets without
replaying live audio.
Effective gameplay pause pauses gameplay/owner-policy voices without
advancing them, while unscaled UI Sound continues. Ending a semantic Owner cancels its transient
audio and removes its desired realization without transferring ownership. Backend failures return
through the runtime diagnostic seam, and awaited operations produce exact completion inputs. Neither
`SessionState` nor Lua owns audio backend handles.

`RuntimeAudioAdapter` starts audio only from mandatory published `AssetLease<AudioAsset>` values.
`AudioSystem` retains each lease for the voice or track lifetime and exposes no public raw-clip,
path-based, or alias-based prepared playback overload. A missing desired-audio lease blocks/fails the
coherent publication instead of synchronously loading the source. Editor preview remains isolated from
runtime track identity and uses asynchronous Demand requests before handing leases to `AudioSystem`.
Music and Ambience desired instances reconstruct from their declared beginning/loop entry after load;
save state retains semantic configuration rather than decoder position, sample cursor, or fade phase.

For looped playback, miniaudio realizes the resolved physical Asset markers (or cue override)
as half-open PCM frame bounds. The custom continuous source reads immutable decoded PCM or
a fixed twelve-page streaming cache (768,000 bytes of PCM per streaming voice, the existing
two-second 48 kHz stereo PCM allowance). The owner services four pages per update and pins
the loop head in addition to the playback window. Decoder opens, seeks, resampler warmup and
page filling never run in the mixer callback. An admitted range-only change retains the old
playback window while its replacement window is primed; the callback swaps bounds at a read
boundary only after the replacement window is resident. The same logical track is not restarted.
Initial offsets are forwarded only when a new voice is realized. Locale replacements instead
project the prior normalized cursor onto the newly resolved physical duration, wrapping to
its loop start if the projected cursor would exceed its new loop end.

The miniaudio backend has fixed high-pass, low-pass and reverb stages on Music, Ambience,
Voice and SoundEffect buses. Looping voices can lazily acquire the same chain before their bus;
the bus filter output applies the user volume before reaching the master output. UiSound bypasses
gameplay filters. Filter commands are handed off from the owner thread to the audio callback
without allocating or waiting in that callback. The backend supports ramp, snap and reconstruct
updates; reconstruction clears filter histories.

Desired audio filter declarations are keyed by declaring presentation owner, qualified target, and
filter kind. A target is either a gameplay bus or a desired instance identified by its own owner
and instance ID. The effective declaration is selected among active owners in Dialogue, Scene,
CurrentRoom, NamedRoom, Session order (innermost foreground frame within a kind). An absent
instance retains its declarations without realizing DSP. Ending an owner removes its declarations;
ending an instance alone does not. Save File V1 requires `presentation.desiredAudioFilters`, even
when empty, and persists owner, target, filter kind and canonical parameters, not DSP state or
fade progress. Loading remaps both owner identities and reconstructs the effective filters.

Ordinary zero-duration changes retain the internal anti-click crossfade. Semantic Skip instead
carries snap intent with the candidate presentation publication: existing ramps and newly admitted
filter changes reach their target immediately without resetting filter histories. A rejected
candidate does not mutate the published DSP state. The VN playback controller uses semantic
Skip inputs rather than ordinary Continue when Skip is admitted.

Semantic Replay records the acceptance receipts of Disposable seek requests and the typed
causal audio terminal boundaries. The in-process replay driver supplies the recorded receipts
when replaying in a new session and submits the recorded audio boundaries in order. Each
boundary identifies its causal operation by acceptance ordinal and semantic signature (action,
Purpose, Asset, Owner kind and authored identity, and completion kind). Runtime binds it to the
current session's operation and exact waiter; old backend handles and physical cursors never
enter the recording. Replay does not issue physical seeks again. Live audio terminal facts
remain held until the recorded boundary settles the causal barrier, so a naturally finishing
voice cannot resume a replay invocation early. Recorded cancellation cancels rather than resumes
the invocation. The recording is separate from Save File V1 and Rollback state.

For deterministic audio tests, the cooperative device-free backend can pump a bounded number of
resource-manager jobs and render interleaved stereo floating-point PCM at 48 kHz. Paused reads
produce silence without advancing playback. This seam exercises the same backend graph as device
playback and requires neither an audio device nor wall-clock sleeps.

Runtime locale changes deliberately exclude already-playing streaming audio from the atomic
commit-critical Asset set. After the catalog/font/visible-presentation locale commit succeeds,
`RuntimePresentationBridge` advances one locale-transition generation and asks `RuntimeAudioAdapter`
to reconcile the physical realization of every active semantic audio Asset. A track whose resolved
physical path is unchanged is left alone. An accepted playback operation that is still preparing its
old-locale Asset is rebound to the target-locale request before delivery, preserving whether delivery
has already been observed. A localized track whose path changes is immediately muted and paused, then
its target physical Asset is requested as nonblocking Demand work. When that request becomes ready in
the still-current generation, the adapter replaces the physical voice on the same track while retaining
the existing `AudioOperationId`, coordinator lifecycle, and exact completion waiter; no Dialogue Cue,
Scene event, Lua call, or gameplay effect is re-issued. A newer locale commit cancels the older
generation so a stale ready request cannot publish over the newer language.

If the audio backend can report a normalized playback cursor, replacement starts at the equivalent
normalized position. Backends that cannot report/seek normalized progress restart only the new
physical realization from its beginning; semantic operation identity and completion ownership do not
restart. Explicit stop, owner cancellation, fast-forward, reset, and checkpoint replacement cancel
pending locale-media work with the same operation lifecycle they already own. Runtime video playback
is not yet an admitted presentation backend; when it is added, its localized physical replacement
must use this same bridge-owned locale-transition generation rather than joining the atomic locale
commit gate or introducing a second semantic playback system.

## Presentation coordination

Live presentation and audio outputs are accepted by the engine-owned `RuntimePresentationBridge`
and `core::PresentationCoordinator` before backend delivery. The coordinator owns total operation
ordering, lifecycle, and presentation checkpoint barriers. `RuntimeSession` retains operation
ID allocation and exact Flow/script completion validation, and consumes the coordinator's immutable
status only when the outer dispatch transaction settles. Reset and load terminate old operations
without synthesizing successful completion, then reconcile a fresh projected snapshot.

Finite operations carry their exact predecessor snapshot across the runtime-to-host boundary. A
running candidate retains that predecessor through ownership replacement and realizes it when the
snapshot backend is bound, before publishing the target revision. Predecessor realization is a
fallible candidate-commit gate: failure while priming the already-bound backend or while binding a
new backend fails the load and restores the previous game/resources rather than activating a target
whose source revision was never realized.

New-game, reset, and load replacement are host-owned candidate transactions. Each candidate owns a
fresh Project `ScriptRuntime`/Lua VM and a complete candidate `RuntimeSession`; the frontend/RmlUi Lua
state is separate and remains stable across gameplay-session replacement. Bootstrap and Hook Registry
freeze finish before candidate session construction. New-game and reset candidates then run On Game
Ready and synchronously start/settle the typed entrypoint before they are eligible to replace live
state. A title-screen load may stop that already-settled candidate after validation, so a later shell
Start changes lifecycle admission only; it does not execute authored startup a second time.

Save restoration decodes and validates against the immutable compiled Project, reconstructs a fresh
executor/session, runs On Game Ready against the restored authoritative state, and projects one
coherent initial publication without dispatching Start. It therefore does not rerun the entrypoint,
Room lifecycle, crossed cues, or completed Flow instructions. Failed reset/load construction keeps the
previous session, Project VM, publication, and host generations untouched. On successful replacement,
the old session is destroyed before its old Project VM, invalidating its capability generation and
cancelling any retained script invocation authority. Backend `Running` acknowledgements update
lifecycle state only; they never synthesize completion or cancellation input. Only terminal
Completed/Failed facts resume or cancel the owning Flow operation.

The engine settles terminal presentation inputs immediately after advancing and flushing the
presentation backends in the same frame. This publishes post-transition Room, ActiveText, and
debugger state without depending on a later animation or pointer-driven frame. Presentation work
created by that settlement remains staged until the following frame, so it cannot consume backend
time retroactively in the frame that completed its predecessor.

RmlUi is a snapshot backend. Gameplay mounted-Layout desired records, including authored Room overlays
lowered to Room-owned mounts, reconcile into ephemeral instances from compiled document/fragment
resources. The snapshot carries each mount's stable key, owner, full mounted policy, plane/order, and
composition group. The backend applies that policy directly; the old slot/overlay snapshot shape and
target-derived policy reconstruction are removed.
