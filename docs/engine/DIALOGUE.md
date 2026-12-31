# Dialogue Component

## Contract

Dialogue is a specialized conversation graph. A `DialogueDefinition` owns immutable settings and a
`DialogueProgram`; a Dialogue frame owns the mutable cursor. Dialogue is not flattened into Scene
text steps and does not use a universal entity program.

Dialogue is an immutable conversation definition, not a stateful Property or Trait owner. Mutable cursor, history, show-once, and choice state belong to each Dialogue frame/invocation in the Runtime Session.

Dialogue also owns its conversation-local presentation vocabulary. Stable Stage Slots represent
Character presentation occurrences and stable Media Slots represent Layout-positioned narrow media
channels. Their retained values belong to the Dialogue invocation, not to semantic Character state,
Scene state, renderer state, or the Dialogue definition itself.

Optional typed Story `narrativeRefs` may be placed on a Dialogue record,
its stable-ID blocks, segments or edges; they survive authoring operations but
are not part of the runtime conversation graph. See [Project narrative traceability](PROJECT.md#optional-narrative-traceability-529).

## Authoring structure

The authoritative Dialogue authoring boundary lives in
`editor/src/shared/project-schema/authoring-dialogues.ts`.

- Sequence blocks contain ordered `line`, `run-lua`, `call-scene`, `handoff`, `clear-window`,
  `return-from-interrupt` or `comment` segments and at most one Next edge.
- Choice blocks contain one or more ordered Choice edges and no transcript segments.
- Redirect blocks contain exactly one target block ID and own no edges.
- Comment blocks are editor-only and cannot be entry blocks or flow targets.
- Stage Slots have a stable ID, label, speaker-synchronization policy, and optional initial Character
  presentation state.
- Media Slots have a stable ID, label, initial visibility, and optional initial content. Content is
  deliberately limited to an image Asset or a Character presentation snapshot; the Dialogue Layout
  decides physical placement and chrome.

Every block, segment, edge, condition, effect, text value, settings object, and completion target is a
strict schema. A variant stores only fields valid for that variant. Graph coordinates and preview state
are editor state and are rejected here.

Stable Dialogue, block, segment, and edge IDs support references, diagnostics, history, and resume.
Segment IDs are unique throughout their Dialogue rather than only within one Sequence block.

## Lines, choices, and policy

A Line contains typed text, an optional Character speaker override, ordered typed inline cues, an
optional typed Condition, an ordered shared Gameplay Command effect program, show-once policy,
logging policy, an
autosave-safe-point flag, `blockRollback`, and seen-text tracking (`seenTracking`, `seenKey`; see
[Player profiles](../runtime/PLAYER_PROFILES.md)). Speaker resolution is line override, then Sequence-block default, then
Dialogue default. Cue IDs and semantic ordering are stable within the Dialogue.

Every cue has a `position: { start, end?, order }`. `start` and the exclusive `end` are zero-based
displayed-grapheme boundaries of the Line:

- ActiveText tags count nothing. `[say]` counts the contents it displays.
- Combining sequences and emoji count one each, in logical order for bidirectional text. An icon
  counts one.
- A Message argument counts one, so a position can sit before or after its value but never inside.
  Runtime expands that unit to the realized value's length. A selected plural or select pattern is
  as long as its shortest variant.
- Lua text has no length before it runs, so it accepts only `start: 0` without `end`.

Only `speaker-expression` and `voice` cues accept `end`, which makes the Expression temporary or
gives the recording a span. `end` must be greater than `start`. Validation rejects two cues with the
same `start` and `order`, positions past the end of the Line, overlapping Voice spans, and overlapping
Expression spans in one Line. Positions are shared by formatting, bidirectional layout and page
breaks: a multi-page Line keeps one continuous count.

An Expression without `end` changes the durable Expression. An Expression with `end` shows only while the
reveal is inside `[start, end)` and never changes the durable one. While a Voice with speech timing plays over
that text, its [playhead](../runtime/AUDIO_PLAYBACK.md#reveal-and-expressions-from-the-playhead) decides instead:

- It covers every visible `speakerSync` Stage Slot whose Character is the Line's speaker. Other slots and
  Media Slots ignore it.
- When it ends, the slot shows its latest durable Expression, including one a point cue set during the
  span. When the next span starts where it ends, that span takes over without showing the durable one.
- Which span is active is derived from the reveal position (`active_expression_span` in
  `engine/src/core/dialogue_cues.cpp`). It is never saved, so Load, Rollback and a text-only scrub need no
  extra state, and leaving the Line removes it.
- `fadeInMs`, `fadeOutMs` (0 to 10000, default 0) and one `easing` (`linear`, `ease-in`, `ease-out`,
  `ease-in-out`; default `linear`) time its two boundaries. They replace the Expression's own `fadeMs`
  there, so an omitted fade is an immediate cut. A cue without `end` cannot have them.
- A boundary eases from whatever is displayed. Between two spans, the starting one's `fadeInMs` applies.
  Models ease morphs, VRM expressions and the facial clip; their Material overrides change at once. Layered
  art keeps the outgoing layer until the eased fade is halfway.
- Easing belongs to the renderer. A passive Save does not disturb it, and Semantic Skip settles it.

Localized Message realizations give every source Cue ID exactly one position of their own in the
translated text. A cue keeps its form: a span stays a span and a point stays a point. Point cues and
Voice spans keep source order; Expression spans can move freely, because languages order phrases
differently. Translations that break these rules stay editable but cannot be Reviewed.

Physical Dialogue YAML stores a structured `cues:` sequence. A cue position defaults to
`{ start: 0, order: 0 }`; default members can be omitted independently. Block, Stage Slot and
Media Slot labels default to their stable IDs. The Dialogue-level presentation defaults are
`adv` and `replace`; omitted Block and Line presentation overrides continue to inherit.

The cue array holds only semantic Dialogue cues: speaker Expression changes, Stage mutations, Media
mutations, Character Gestures, Voice, Sound Effects, Audio Filters, Model playback (`model-playback`),
[Stage direction](#stage-direction-cues) (`set-stage-camera`, `set-stage-transform`, `set-camera-lens`),
and modest Camera emphasis (`shake`, `punch`, and `flash`). Voice and Sound Effect cues carry semantic
audio policy rather than mixer-channel state; Gesture and Camera cues carry explicit wait/skippable
policy.

Text presentation is ordinary ActiveText markup inside the Line text. Cues never appear in the prose:
there is no cue tag in ActiveText, Dialogue YAML or localized Messages. Validation rejects malformed ActiveText
in an inline Line, which includes unknown tags. The editor keeps placements in
structured Start, End and Order fields, and moves them with the text they mark when the prose changes.

An `audio-filter` semantic cue has the same action, target, filter kind, parameters and fade
as the [Scene Audio Filter Event](SCENE.md#audio-filter), but no declaring-owner selector.
It is owned by the active Dialogue invocation and is applied at its authored reveal position
before any later semantic cue. Removing or ending the Dialogue exposes the next active owner's
filter (or dry audio). Filter changes never wait for ramp completion; their publication must
be admitted before reveal can cross subsequent cues. Skip applies the desired state without
an authored fade. The editor's structured Audio Filter controls and semantic markup share
the same cue record.

Stage mutations address one Stage Slot and use `update`, `show`, `hide`, or `clear`. `update` is
sparse: omitted Character/Profile/Pose/Expression/Appearance/position/offset/scale fields preserve
the current slot value. Expression `weight` follows the [Expression intensity rules](CHARACTER.md#runtime-rules). Supplying a new Character resets Character-specific axes to that Character's
validated defaults while preserving occurrence placement/visibility unless those fields are also
changed. A Profile change falls back to that Profile's default Pose unless the same mutation supplies
a Pose. Media mutations use the same four actions; `update` may replace content while omitted content
preserves the current value.

Speaker Expression synchronization applies only to populated Stage Slots with `speakerSync` enabled
whose Character matches the resolved speaker. An off-screen speaker is valid: Dialogue text may name a
speaker even when no Stage Slot currently contains that Character. Stage occurrence speaking state is
derived from the resolved line speaker and `speakerSync`; configured Character speaking animation then
uses the ordinary Character presentation machinery from [Character](CHARACTER.md).

Voice is always a causal Dialogue-associated one-shot. Voice cues inherit the resolved line
speaker (including a block's default speaker). Set `speechSync: false` on a bark or grunt to
exclude it from Voice-based speaking and speech-reactive presentation; the cue's playback and
completion policy are unchanged. Voice cues accept an optional nonnegative
integer `startMs` initial playback offset; Sound Effect cues do not accept that field.
A Voice cue's `revealSync` decides how its Line uses [speech timing](ASSET.md#speech-timing). With `policy: auto`,
the default, current timing is used when it exists. `off` never uses it. `required` makes missing or stale timing
a validation error, for each language that has text and a recording in that language. `languagePairs` adds pairs
that differ, such as `{voiceLocale: en, textLocale: fr}`; no other combination is required. Playback never waits
for timing or stops because of it. A `[wait]`, `[pause lock]` or `[page]` inside timed text gives a warning, because
the recording plays on; use one recording for each part.
A Voice cue's `duck` flag (default true) decides whether it triggers the Project's voice ducking.
The Voice cue inspector exposes the start offset as an undoable Playback start field.
Sound Effect cues choose causal or disposable
one-shot behavior explicitly; awaited, synchronized, and play-on-skip Sound Effects must be causal.
Both use the shared Audio Purpose/Pause Policy/gain/pan/skip contracts. Their semantic Owner is the
exact Dialogue Flow invocation, so transient playback cannot outlive the conversation that emitted
it. `camera` cues expose only short shake/punch/flash emphasis. Camera changes that last use the
Stage direction cues below.

### Stage direction cues

`set-stage-camera`, `set-stage-transform` and `set-camera-lens` act on a mounted Stage at a point in the
text. The `stage` cue is a different thing: it changes the Characters in the Dialogue's own Stage Slots.

```yaml
cues:
  - id: closer
    kind: set-stage-camera
    position: { start: 12 }
    owner: invocation
    target: { slotId: world }
    selectionOwner: invocation
    camera: { compositionInstances: [], terminal: [rig, close] }
    durationMs: 600
```

Fields, targets, timing, takeover and saving are those of the Scene steps:
[moving a Node](SCENE.md#moving-a-stage-node), [setting a lens](SCENE.md#setting-a-camera-lens) and
[selecting a Camera](SCENE.md#selecting-a-camera). The differences are:

- **Position:** `position` takes `start` and `order` only. An `end` is refused, because the change stays after
  the text has passed.
- **Mount owner:** `invocation` finds the mount of the nearest calling Scene, then of the Room, since a
  Dialogue mounts no Stage itself.
- **Selection owner:** with `selectionOwner: invocation`, the Camera choice belongs to this Dialogue. It ends
  with the Dialogue. Transforms and lenses belong to the mount and stay.
- **Awaiting:** `await: true` holds the later cues of the Line, not the Line's own input. Without it the text
  goes on while the change runs.
- **Leaving the Line** by Line Interrupt or Statement Navigation settles a skippable awaited change at its
  end value. A required one refuses the input until it finishes. Cues not reached yet do not run, and a
  change that nothing awaits runs on.
- **Skipping** crosses the remaining cues in order. Skippable changes apply at once; a required awaited one
  still holds the skip.
- **Handoff:** a suspended Dialogue's Camera choices are suspended with it, return when it resumes and are
  dropped if it is discarded.

Text source is Inline, Localized key, or Lua string; markup is Plain or ActiveText. A Lua string is a synchronous Lua chunk that must return a string, so it may use locals and control flow before its final `return`.
Show-once state is keyed by Dialogue ID plus Segment ID.

A Choice edge contains typed label text, an optional Condition, an ordered shared Gameplay Command
effect program, logging policy, an
autosave-safe-point flag, and one target block ID. `showDisabledChoices` controls whether a false
choice is hidden or displayed disabled. Disabled choices are never selectable.

`logMode` is `everything`, `nothing`, `only-choices` or `only-lines`. A line or choice `logged` flag may
suppress that item, but it cannot force logging when the global mode excludes its category.

RunLua segments are explicit yield-capable instructions with an optional Condition. Comment segments
and Comment blocks are tooling-only and are removed by compilation.

## Line Interrupts

A Dialogue can declare `interrupts`: named responses that the player may trigger while a Line waits,
such as pressing a witness or presenting evidence. Each declaration has a stable ID, optional UI
metadata (`label`, image Asset `icon`, and `hideFromBuiltIn`), typed `payload` fields, its `sources`
and ordered `routes`.

- **Payload** fields are `boolean`, `integer`, `number`, `string` or `interactable-instance`. Every
  field is required. Only a `layout-signal` source can supply a payload, and its Signal fields must
  match by name, be required and be non-nullable. The other sources are `input-action`, which names a
  Project Input Action, and `dialogue-control`.
- **Routes** have an optional Condition, a Gameplay Command `effects` program, a `dismissSource` flag
  (default false), and a target. The target is a `block`, or a `handoff` with a `resumeBlockId` and an
  optional scalar payload. `resumeBlockId` is where the Dialogue continues when the Scene resumes it.
  Route IDs are unique within the Dialogue.
- **Scopes.** A Sequence or Line can list `interrupts` entries that add more specific routes or set
  `disabled`. Routes are tried from Line to Sequence to Dialogue, and the first match wins. A disabled
  scope hides its own and all broader routes.
- **Live input routing.** `input-action` sources trigger from keyboard or gamepad bindings in `VN`
  mode when unpaused and foreground Dialogue owns input. `dialogue-control` triggers through the
  engine-defined `ui_dialogue_interrupt` callback on the `noveltea` model (keeping the `dialogue`
  System Layout contract empty). `layout-signal` sources match exact `(layout, signalId)` pairs from
  live coexisting Gameplay or Inventory Mounts without broadcasting by signal name; on an accepted
  route with `dismissSource: true`, only that exact originating Mount occurrence is dismissed
  (including wrong-evidence fallback routes). Rejected, stale, disabled, or unmatched inputs leave
  the Mount open and the Line untouched. Shell menus, Pause, Hide UI, modal Activities, and child
  Scene foreground ownership block underlying signals and interrupt actions.
- **Built-in controls and data model.** `RuntimeUI` publishes `gameplay.dialogue.interrupts`
  (ID, localized label, optional icon URL, availability, effective binding hint, payload requirement,
  and `hidden_from_built_in`) plus `can_previous` / `can_next` for Statement Navigation. The built-in
  Dialogue Layout renders touch-accessible buttons for visible payload-free interrupts and Statement
  Navigation while keeping hidden controls active for shortcuts and external signals.

Inside a route, Conditions, commands and the Handoff payload can read a field with
`{ kind: interrupt-payload, fieldId }`. The operand is valid wherever a command or Condition accepts an
exact Interactable, and as the `value` of `set-global-property` and `set-property`. The
`interrupt-payload-comparison` Condition compares a field with a scalar or with
`{ interactable: <reference> }`. The operand is an error outside a route. Values survive commands that
suspend, and are discarded when routing finishes.

A route with `canReturn: true` pushes an **Interrupt Continuation**, the position of the interrupted
Line. A `return-from-interrupt` segment pops the innermost one. `position: current-line` evaluates the
interrupted Line again, and `next-line` resumes after it. Both start a fresh visit, skip Lines that are
no longer eligible, and complete the Sequence normally when none remains. One Dialogue invocation holds
at most eight continuations, including across a Handoff; a route that would exceed this is rejected
before it consumes the Line. A return with no continuation faults the Dialogue. Validation reports a
return that no route can reach with a continuation.

Next and Choice edges and Redirect blocks accept `interruptContinuations`: `preserve` (default),
`discard-current` or `discard-all`. The choice applies with the transfer, after Choice effects commit.

## Statement Navigation and manual advance

`statementNavigation` on a Sequence lets the player move to the previous or next eligible Line. Such a
Sequence may contain only Lines and comments. `wrap` (default false) joins its ends. Navigation checks
Conditions and `showOnce` again for each Line, so a `showOnce` Line is a warning here. Continue ignores
wrapping and follows the ordinary Next edge.

`manualAdvance` on a Dialogue, overridable per Sequence, stops Auto and Skip on each Line. The player
can still reveal the rest of the text and then continue.

## Graph validation

Authoring validation enforces the block-specific graph contract before compilation:

- Sequence blocks may own at most one Next edge and no Choice edges.
- Choice blocks require at least one Choice edge and may own no Next edge.
- Redirect and Comment blocks may own no edges.
- Runtime edges and redirects may not target Comment blocks.
- Missing blocks, duplicate stable IDs, invalid typed references, and type-incompatible variable
  effects are errors.
- Redirect-only cycles are errors because they cannot present content or suspend.
- Non-Comment blocks unreachable from the entry block are warnings.

## Calls and completion

Dialogue completion uses the shared closed FlowTarget variant: Scene, Dialogue, Room, Return, or End.
Scene `call-dialogue` pushes a Dialogue frame and resumes the caller after Return. A direct Dialogue
entrypoint may not complete with Return because it has no caller.

A Sequence may also contain `call-scene` and `handoff` segments. `call-scene` pushes a child Scene and
records the exact Dialogue invocation as its caller. The child binds Scene inputs with the same typed
rules as a Scene call. Its UI policy is explicit: `conceal` exposes only the child Scene while it runs;
`preserve` keeps the exact caller Dialogue view available alongside the child Scene. Returning from
the child resumes the exact saved Dialogue cursor.

`handoff` is cooperative control transfer rather than a named branch. When the active Dialogue has a
direct awaiting Scene caller, Handoff advances the Dialogue cursor exactly once, records the
engine-owned Dialogue frame identity plus an optional scalar payload, and reactivates that Scene at
its already-authored next sequential Event. A later Scene `resume-dialogue` Event swaps control back to
that exact suspended Dialogue invocation; the same Dialogue/Scene pair may repeat this cycle. Authors
never create routing names or invocation IDs for this mechanism. If no direct awaiting Scene exists,
the runtime emits a warning diagnostic, leaves the Dialogue active at its advanced cursor, and
continues normally.

The handoff relation and optional payload are checkpoint data. Restore remaps the saved frame identity
to fresh runtime frame IDs and rejects stale or incoherent relations. If the awaiting Scene terminates,
returns, or tail-replaces instead of resuming the Dialogue, the suspended Dialogue is discarded with
that handled path so it cannot become unreachable live Flow state.

A successful Handoff is also an eligible semantic checkpoint boundary. The Dialogue cursor advances
once before control is transferred, the exact Dialogue and awaiting Scene identities remain linked in
engine-owned Execution Provenance, and deferred autosave is requested only after that relationship is
committed. Cancellation/discard records the Dialogue invocation as cancelled rather than synthesizing
a successful Dialogue or Scene Outcome.

Autosave after a line or choice occurs after its effects complete and only at the resulting
compiler-marked safe point.

## Editor boundary

Dialogue edits publish through `dialogue.replaceData`, which checks the shape of a complete payload
before replacing `/dialogues/{id}/data`. Native validation checks graph rules and references.

The Dialogue editor supports:

- creation, selection, type replacement, deletion, and safe stable-ID rename for blocks;
- dense Sequence transcript editing and safe segment-ID and cue-ID rename, which also updates
  [speech timing](ASSET.md#speech-timing) and translated cue positions;
- the shared speech waveform editor (`editor/src/renderer/components/speech-waveform/`) mounts
  beneath voiced Lines in the Dialogue Editor and inside the Audio Asset Editor, edits the single
  shared `speech:<audio-asset-id>` Save unit with zoom/pan/selection/audition/snapping/locked
  markers/canonical JSON import-export/stale-track repair, keeps Expression spans synchronized with
  the text lane, and samples reveal and the selected Expression at any time (`ordinary`, `instant`,
  `click-ahead`) without dispatching gameplay or audio cues. The sample is shown in the waveform
  editor as text and an Expression ID; it does not drive a rendered preview. Text, span and
  fingerprints come from the host (`speechText`), so a track is current exactly when validation says so;
- child Scene target/input/UI-policy editing and Handoff payload/condition editing;
- ordered Choice edge creation, editing, reordering, deletion, and safe edge-ID rename;
- typed text-source, Character, Condition, shared Gameplay Command, show-once, logging, autosave, and completion fields;
- Stage Slot and Media Slot creation/removal/configuration, initial retained state, speaker sync, and
  line-level sparse semantic cues;
- a text-first cue view (`editor/src/renderer/components/cue-text/`): the prose without tags, colored
  highlights for spans, an icon per cue and stacked rows where cues overlap. A new cue lands at the caret, and a
  selection makes a new Expression or Voice a span. Boundaries move by dragging or with the arrow keys, and each
  move is one Undo step. Editing the text moves positions with their words; a cue whose words are gone gets a
  diagnostic with a repair action;
- an Inspector per cue with numeric positions, same-position order, Expression fades, Gesture
  targeting/wait/skip policy, Voice/SFX Asset and audio policy, and Camera emphasis parameters. Stage
  direction cues use the Scene Editor's controls, with the mounts of every Scene to choose from;
- Dialogue-level `manualAdvance` and `interrupts` declarations (labels, icons, hidden-from-built-in,
  typed payloads, sources, and ordered routes), Sequence/Line route overrides and disablement,
  Statement Navigation with wrapping, `return-from-interrupt` segments, and `interruptContinuations`
  on Next edges, Choice edges, and Redirect blocks;
- derived preview and diagnostics;
- atomic creation paths that never publish an invalid intermediate Choice block.

Graph positions, viewport, selected block/segment, collapsed blocks, preview background, and condition
display are stored in `noveltea.editor.tab-state.dialogue`, not in Dialogue content. The preview
adapter emits the current `noveltea.dialogue-preview` document from Dialogue data plus those editor-owned options.

## Typed runtime execution

The typed execution kernel is the sole Dialogue executor on the `CompiledProject` path. It
executes Sequence, Choice, and Redirect blocks; Line, RunLua, CallScene, and Handoff segments; Next and Choice edges;
conditions, text sources, ordered shared Gameplay Command effects, disabled-choice policy,
history/show-once, logging, safe
points, redirects, nested Return, and completion targets through `FlowExecutor` and `SessionState`.
Dialogue effect programs use the same command definitions and immediate-transaction semantics as
Interactions. Observable/yielding commands inside nested `If/Else` store the exact nested command
cursor in the Dialogue frame so resume and checkpoint restore continue after the boundary rather than
re-running prior mutations. Program-local command results are cleared when that line/choice effect
program ends.

Each Dialogue frame initializes every Stage/Media Slot from the immutable definition, including a
direct Dialogue entrypoint with no Scene caller. Semantic line cues are compiled in position/order
sequence and crossed in that deterministic cross-type order as ActiveText reveal reaches each
locale-resolved Cue position. RuntimeUI reports a normalized overall reveal fraction through one typed
runtime input carrying the exact Dialogue frame, segment, and whether the advance is a skip. Runtime
maps each pending semantic Cue through the active Message realization instead of persisting a
locale-specific position. The runtime cursor advances a Cue before issuing its external
one-shot/finite operation, so replayed progress, locale replacement, completion, cancellation, and
checkpoint reconstruction cannot execute the same Cue twice. If a locale change moves a pending Cue
behind the preserved normalized reveal fraction, it becomes due immediately and is crossed exactly
once under the new realization.

Stage/Media mutations and speaker Expression changes commit through `FlowExecutor`. Gesture cues use
the semantic Character Gesture presentation operation from [Character](CHARACTER.md); Voice/SFX use typed Audio
operations; Camera cues use the finite camera operation vocabulary; Stage direction cues run the same
command path as the Scene steps. Awaited cue work uses a distinct
completion handle while the line's Input blocker remains authoritative. Completion resumes crossing
toward the stored reveal target. Cancellation leaves the already-crossed cue consumed and later
reveal progress continues after it rather than replaying it.

Fast-forward traverses the remaining cue stream before completing the line. Stateful semantic cues
still commit once. Unreached disposable one-shots and normal stop/suppress Voice/SFX are suppressed,
skippable Gesture/Camera emphasis is settled by omission, and non-skippable/explicit play-on-skip
work remains subject to its declared causal/wait policy. This prevents skip from burst-playing a line
of effects while preserving explicit barriers.

`DialogueView` publishes the retained Stage/Media Slot state. Stage Slots are additionally projected
as ordinary Character presentation actors using the same Profile/Pose/Expression/Appearance,
automatic speaking/blink, layered composition, and renderer paths. Their occurrence identity remains
Dialogue-local and does not mutate semantic Character state. Media Slot placement is not projected as
world geometry; the runtime RmlUi model publishes the slot data to the Dialogue Layout as
`gameplay.dialogue.stage_slots` and `gameplay.dialogue.media_slots`.

An accepted Line Interrupt or Statement Navigation leaves the Line without completing it, even when its
text is fully revealed. State from crossed cues, the visit and the Text Log entry stay. Uncrossed cues,
Line effects, the completion autosave and seen credit are dropped, and the Line's Voice stops. A live
source must name the exact Line visit through `DialogueLineOccurrence`; Tests and Playback omit it to
address the current Line. stale, malformed, disabled or unmatched input is Unhandled and changes nothing; it is never queued.
Synchronized Voice can be interrupted (stopping Line Voice), and skippable awaited presentation work
settles on acceptance. Input is Unhandled while pending operation publication/admission, filter
resume, non-Voice audio waits, or non-skippable awaited presentation work is active.

Rollback returns to the entry of a Line visit. If a causal operation blocks the checkpoint at entry, the
visit gets no Rollback entry; a later state with crossed cues or revealed text never replaces it.
Accepted interrupts and navigation clear Rollforward. Save V1 stores the continuations, and the payload
and route of an interrupt whose effects are still running, and revalidates them against the Dialogue.

Dialogue choices continue to use the specialized Dialogue choice contract and the existing Dialogue
Layout path (`gameplay.dialogue.choices`). They do not route through the Scene Choice System Layout role.

Dialogue presentation uses the Dialogue System Layout role. A Dialogue may reference its own
`layout`, which takes precedence over the Project's role override and the built-in layout.
`presentationMode` defaults to `adv`, and `windowPolicy` defaults to `replace`. Both inherit
through Dialogue, Block and Line; `meta` is shallow-merged in that order. The optional Project
`dialogueLineMetaShape` validates the merged object. `append` retains entries for cumulative
layouts, and the built-in `nvl` mode displays those entries. `clearWindow` on a Line or a
`clear-window` segment clears the retained window without clearing Text Log. Dialogue-level
`includeChoicesInWindow` defaults to false; `maxWindowEntries` defaults to 100 (range 1–100000). The Dialogue editor exposes the Layout override, window fields, choice
inclusion and entry limit at Dialogue scope, and inherited presentation mode, window policy
and JSON object metadata in the Block and Line inspectors. Native validation checks the
merged metadata against the Project State Shape.

Retained entries belong to the Dialogue frame. The Save V1 frame stores its window and next
sequence; a replaced line used for a crossfade is transient. Localized entries store their
captured message occurrence and arguments and are realized in the active locale without invoking
Lua again. Other text, including evaluated Lua strings, remains frozen. A preserving child Scene
can display the retained window but owns its own Continue and ActiveText input.

The mutable cursor retains stable block, segment, edge, effect, next-cue, and reveal-progress
positions across input and Lua suspension. Save data stores only this logical cue cursor; audio
decoder position, Gesture/Camera tween phase, ActiveText renderer progress, and backend handles are
never serialized. Save validation rejects a cursor that claims to have crossed a cue beyond the
revealed frontier or leaves an earlier cue uncrossed behind it. Checkpoint barriers prevent awaited
external cue work from being captured mid-operation. Advancement is validated and atomic: a failed
effect, invalid target, stale blocker, or disabled choice does not consume the active position.
Current line and choice presentation are published as a typed `DialogueView`; line/choice history and
typed text-log entries have one session-owned source of truth.

## Implementation files

```text
editor/src/shared/project-schema/authoring-flow.ts
editor/src/shared/project-schema/authoring-dialogues.ts
editor/src/shared/project-schema/authoring-dialogue-interrupts.ts
editor/src/shared/project-schema/displayed-text.ts
editor/src/shared/project-schema/dialogue-project.ts
editor/src/renderer/project/dialogue-operations.ts
editor/src/renderer/editors/dialogues/DialogueEditor.tsx
editor/src/renderer/editors/dialogues/DialogueInterruptsEditor.tsx
editor/src/renderer/editors/dialogues/DialogueGraph.tsx
tools/project_authoring/dialogue_scene_semantics.cpp
tools/project_authoring/native_authoring_dialogue_interaction.cpp
engine/src/core/compiled_project_codec/dialogue_decoder.cpp
engine/include/noveltea/core/compiled_project.hpp
engine/include/noveltea/core/displayed_text.hpp
engine/src/core/displayed_text.cpp
engine/include/noveltea/core/dialogue_interrupts.hpp
engine/src/core/dialogue_interrupts.cpp
engine/include/noveltea/core/feature_state.hpp
engine/include/noveltea/core/feature_view.hpp
engine/include/noveltea/core/flow.hpp
engine/include/noveltea/core/flow_executor.hpp
engine/include/noveltea/core/save_state.hpp
engine/src/runtime/flow_executor_dialogue.cpp
engine/src/runtime/runtime_executor_dialogue.cpp
engine/src/runtime/runtime_session.cpp
engine/src/presentation/runtime_presentation.cpp
engine/src/runtime_presentation_bridge.cpp
engine/src/runtime_audio_adapter.cpp
engine/src/ui/rmlui/active_text_presenter.cpp
engine/src/ui/rmlui/runtime_ui_data_model.cpp
engine/src/core/save_state_codec/flow_codec.cpp
engine/src/core/save_state_codec/validation.cpp
editor/src/renderer/test/authoring-dialogues.test.ts
editor/src/renderer/test/dialogue-operations.test.ts
editor/src/renderer/test/dialogue-editor.test.tsx
tests/script/typed_dialogue_execution_tests.cpp
tests/script/typed_runtime_session_dialogue_interrupt_tests.cpp
tests/core/displayed_text_tests.cpp
tests/core/save_state_tests.cpp
```

## Authoring, compiled, and state disposition

- **Authoring:** collection-specific graph record with strict blocks/segments/edges, Stage/Media Slot declarations, positioned typed Line cues, entry block, settings, and completion target. ActiveText markup stays in the Line text; cues stay in the structured array.
- **Compiled:** linked immutable `DialogueDefinition`/`DialogueProgram` with Stage/Media Slot defaults, ordered semantic Line cues including Voice/SFX/Gesture/Camera policy, ActiveText-only runtime text, redirects, ordered choices, and safe points.
- **Mutable:** Dialogue frame cursor including semantic `nextCue` plus normalized `revealProgress`, retained Stage/Media Slot values, show-once/history/visit state, and waits in `SessionState`; the Dialogue definition itself has no Property/Trait state. Stage/Media Slot state and the locale-neutral cue cursor/progress are serialized with the Dialogue frame and semantically revalidated against immutable Character/Asset/Slot/cue content during save decode/restore. Locale-specific Cue positions and external cue realization state are never saved.
- **Tooling only:** graph coordinates, viewport, selection, collapsed state, preview settings,
  Comment blocks/segments, categories, tags, colors, and sort keys.
