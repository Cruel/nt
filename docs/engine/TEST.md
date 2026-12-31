# Test

A Test record is a repeatable list of typed player inputs with expected results. It runs headlessly
against the same compiled Project and Runtime Session as Play. Tests are never compiled into the game.

## Files

- `editor/src/shared/project-schema/authoring-tests.ts`: schema, defaults, input and expectation types
- `editor/src/shared/project-schema/test-source-intent.ts`: which parts YAML must state explicitly
- `tools/project_authoring/test_semantics.cpp`: validation
- `tools/editor_tool/native_cli_test_catalog.cpp`: converts Tests to playback input and picks a runner
- `engine/include/noveltea/core/editor_playback_expectations.hpp`: evaluates expectations
- `tools/editor_tool/tooling_native.cpp`, `tools/editor_tool/tooling_engine_worker.cpp`: run Tests
  without and with RuntimeUI
- `editor/src/renderer/editors/tests/`: Test and suite editors
- `editor/src/renderer/project/test-operations.ts`: edit operations
- `editor/src/renderer/project/native-test-readiness.ts`: whether a Test can run, and why not
- `editor/src/renderer/workbench/TestPlaybackPanel.tsx`: report panel

To add an input, follow [Add a runtime input](../runtime/OVERVIEW.md#add-a-runtime-input). To add an
expectation, change the schema, `test-source-intent.ts`, `test_semantics.cpp`, the test catalog, the
protocol in `engine/src/core/editor_runtime_protocol.cpp`, the evaluator above and the editor.

## Data

A Test has `displayName`, ordered `steps`, `finalExpectations` and editor-only `preview` state. The
runtime never reads `preview`.

Each step has a stable ID, a label, `enabled`, one `input`, a payload for each input type and an ordered
`expectations` list. Only the payload named by `input` is used, so changing the type keeps the others.
Disabled steps are kept but do not run.

- Subjects are Characters, exact Interactable Instances and owner-qualified Features. Never use an
  Interactable Definition ID.
- YAML uses bare IDs for Character, Verb and Interactable Instance references. The normalized record
  uses `$ref` objects. Composition references in `expectInputs` keep their wrapper.
- Tests have no Lua assertions, setup scripts or expression language.

## Inputs

| Authoring input           | Native input         | Active fields                                    |
| ------------------------- | -------------------- | ------------------------------------------------ |
| `tick`                    | `advance-time`       | `tick.deltaSeconds` lowered to microseconds      |
| `continue`                | `continue`           | none                                             |
| `fast-forward`            | `fast-forward`       | none                                             |
| `dialogue-choice`         | `dialogue-choice`    | exact `dialogueChoice.edgeId`                    |
| `line-interrupt`          | same                 | `lineInterrupt`: interruptId, optional typed payload |
| `statement-navigation`    | same                 | `statementNavigation.direction`: `previous` or `next` |
| `scene-choice`            | `scene-choice`       | exact `sceneChoice.optionId`                     |
| `navigate`                | `navigate`           | exact `navigate.exitId`                          |
| `select-subjects`         | `select-subjects`    | `selectSubjects.subjects`                        |
| `primary-activate`        | `primary-activate`   | `subjectAction.subject`                          |
| `open-verb-menu`          | `open-verb-menu`     | `subjectAction.subject`                          |
| `clear-subject-selection` | `clear-selection`    | none                                             |
| `run-interaction`         | `invoke-interaction` | `runInteraction.verb`, `runInteraction.bindings` |
| `save`                    | `save`               | `saveSlot.slotId`                                |
| `load`                    | `load`               | `saveSlot.slotId`                                |
| `rollback` / `rollforward` | same                 | optional matching payload: `steps`, `clamp`     |
| `quick-save` / `quick-load` | same                 | none; reserved quicksave slot                    |
| `set-profile-state`        | same                 | optional `setProfileState`: unlocks, properties, seen |
| `set-voice-locale`         | same                 | `setVoiceLocale.locale` (string or null)          |
| `set-text-locale`          | same                 | `setTextLocale.locale` (supported locale)          |
| `stage-activity-outcome`  | same                 | `stageActivityOutcome`: outcome, optional payload, expected inputs |
| `ui-click`                | `ui-click`           | `uiClick.selector` and one document address      |

Choices use exact Edge or Option IDs, never list positions. Navigation uses an Exit ID, never a
direction. Save slots are `autosave` or `slot-N`, where N is 0 or more.

`ui-click` finds a visible element by selector and sends real pointer input through its Layout. Name the
document with exactly one of `documentId` or `mountInstanceId`. Prefer element IDs or test attributes.
There are no coordinate clicks.

Player-loop inputs and expectations (rollback, quick save, profile, voice locale) need the runner
without RuntimeUI. Do not mix them with `ui-click` or `ui-element` in one Test.

`stage-activity-outcome` supplies the result of a [Stage Activity](SCENE.md#stage-activity). The
Controller's Lua does not run in headless Tests.

Both Test runners use prepared video timing and the current text locale's markers. Each mounted Stage
visual and each movie has its own playhead. Stage and movie playback Events and Lua controls use those
playheads, including playback waits, callbacks and saved transport state. Use `tick` to pass game time.
To check the order of a marker and completion, tick to the marker, assert the intermediate state, then
tick through the end of the clip. The automatic zero-time settle after each input leaves playheads in
place.

Test timing uses the authored clock deltas. Other finite presentation effects, such as transitions,
still settle immediately. Run a player to check decoded frames, subtitles, compositing, audio
synchronization and mixing, or player controls such as click-to-skip.

### Headless player-loop tests

Every execution owns an isolated in-memory player profile, settings and save slots.
Leading profile and voice-locale steps run before game startup; subsequent ones run
at the current semantic boundary. Profile seeds are additive for unlocks and seen
content, and replace only the named property values. All operands must validate
against the compiled Project before any part of a seed is committed.

Rollback and rollforward default to one step and strict bounds (`clamp: false`).
With `clamp: true`, unavailable history is a successful no-op with `stepsApplied: 0`.
The actual applied depth is reported for both operations. Project rollback policy
always takes precedence; ordinary tests do not capture a rollback ring unless a
rollback/rollforward operation or availability assertion requires one. Quicksave
uses the retained checkpoint independently of rollback policy; loading an empty
quicksave slot fails without replacing the running session. Voice locale null
follows the text locale; a non-null locale must be declared by the Project.

## Expectations

Expectations observe public runtime state after the step settles. They may follow any enabled step;
`finalExpectations` run at the end.

- State: `property`, `current-room`, `location`, `quantity`, `trait`, `entity-state`, `active-flow`,
  `layout`
- Output: `ui-element`, `event`, `diagnostic`
- Pointer: `spatial-clickable`
- Player loop: the four types below
- Audio: `expect-audio-filter`, `expect-desired-audio`

Operators are equality, presence and, where the target allows it, numeric comparison. `ui-element`
names its document like `ui-click` and separates an absent element from a hidden one.

The four player-loop expectations use the equality operator (`eq`):

| Type | Authored payload |
| --- | --- |
| `expect-profile-unlocked` | `profileUnlocked: { id, unlocked }` (unlocked defaults to true) |
| `expect-profile-property` | `profileProperty: { id, value }` |
| `expect-seen` | `seenContent: { target, seen }` (seen defaults to true) |
| `expect-rollback-available` | `rollbackAvailable: { canRollback, canRollforward, rollbackDepth?, rollforwardDepth? }` |

A seen target is `{ kind, recordId, itemId }` for `dialogue-line`, `dialogue-choice` and `scene-text`,
and `{ kind: scene-choice, recordId, stepId, optionId }` for Scene choices. All four kinds may use
`seenKey` in place of the item IDs.

### Semantic audio expectations

Use `operator: eq` with `expect-audio-filter` and its `audioFilter` payload, or
`expect-desired-audio` and its `desiredAudio` payload. For example:

```yaml
- id: music-filter
  type: expect-audio-filter
  operator: eq
  audioFilter:
    target: { kind: bus, purpose: music }
    filterKind: low-pass
    absent: false
    cutoffHz: 500
    order: 2
    wet: 1
    declaringOwner: { kind: session }
- id: radio-loop
  type: expect-desired-audio
  operator: eq
  desiredAudio:
    instanceOwner: { kind: named-room, room: lounge }
    instanceId: radio
    absent: false
    asset: radio-audio
    purpose: ambience
    loopRange: { startMs: 125, endMs: 1500 }
```

An instance filter target uses `{ kind: instance, instanceOwner, instanceId }`.
Owner selectors are `{ kind: session }`, `{ kind: current-room }`,
`{ kind: named-room, room: ID }`, `{ kind: scene, scene: ID }`, and
`{ kind: dialogue, dialogue: ID }`. A desired audio expectation may omit
`instanceOwner` only for the session-owned `background-music` instance.
Bus targets exclude `ui-sound`. Filter kinds are `high-pass`, `low-pass`, and
`reverb`; `any` is permitted only with `absent: true`. Absence excludes
parameter and other presence-only assertions. Reverb presence compares
`roomSize`, `damping`, `wet`, and `width`; pass filters compare
`cutoffHz`, `order`, and `wet`. The optional declaring owner observes the
effective winner rather than a shadowed declaration.

Desired loops compare logical asset and purpose (`music` or `ambience`).
The optional loop range is `full` or a millisecond interval; it observes the
explicit cue override, otherwise the active locale's resolved physical asset
loop declaration, otherwise full looping. Use a `set-text-locale` step with
`setTextLocale: { locale: ID }` to change the active supported locale in a
headless Test. These expectations do not decode audio or know a file's real duration.

### Spatial clickability

Headless Tests can verify whether a semantic target admits a pointer in the
settled, controller-neutral Stage stack at the Project reference resolution.
Use an explicit expectation after any step or in `finalExpectations`:

```yaml
- id: exit-clickable
  type: spatial-clickable
  operator: present
  spatialClickable:
    targetKind: exit
    roomId: hall
    targetId: door
    allowInconclusive: false
```

The target kinds are `interactable` (exact Instance ID), `room-feature` (Room ID
and Feature ID), and `exit` (Room ID and Exit ID). For semantic
`primary-activate` and `open-verb-menu` steps, set the step-level
`verifyClickable: true` to evaluate the subject immediately before dispatch.
`noveltea test run [<test-id>] --verify-spatial` applies that check to every
such step without editing the Test records.

The report carries a three-state spatial result: `verified` includes a
reference-pixel witness through the shared Stage-stack picker;
`proven-unreachable` means neutral geometry has been excluded or exhaustively
covered; `inconclusive` means available evidence does not prove either result.
Candidate exhaustion is never proof of occlusion. Controller-owned geometry,
undecoded masks, and unsupported geometric coverage proofs may be inconclusive.
Material-bearing or masked target witnesses may be provisional. The pre-action
check fails without dispatch on proven unreachability, but warns and proceeds on
inconclusive evidence. An explicit expectation fails on inconclusive evidence
unless `allowInconclusive: true` is supplied. These warnings belong only to Test
playback reports and the Test CLI, never Project validation. Use rendered
acceptance for live Controller behavior and pixel-exact raster coverage.

## Playback

After each enabled input, playback advances by zero time so that ready work finishes before the
expectations and the next input. Use `tick` only when game time must pass.

The runner is `runtime`, or `runtime-ui` when an enabled step or expectation needs a document. Both use
the same inputs, expectations and report. A failed expectation fails the report and keeps its own ID and
message.

A suite reports each Test as `passed`, `failed`, `blocked` or `error`. `blocked` means the Test itself is
invalid; other Tests still run. If the Project cannot be compiled, the suite stops. Saved Projects use
the shared cache; unsaved edits are compiled for that run only and never written to it. See
[Preview and Test Playback](../editor/preview/PREVIEW_AND_TEST_PLAYBACK.md) for the editor side.

Before a run, the editor asks whether the Test is runnable. If not, it shows the reason in the Test
Playback panel and never claims that the Test ran.

## Validation

Tests need at least one step, unique step IDs, non-negative tick times and valid references. An
interaction must bind every Verb slot exactly once. Empty labels and stale `preview` selections are
warnings. Disabled steps skip checks of their input. The `test.replaceData` command checks shape only;
native validation does the rest.

## Verification

- `pnpm -C editor exec vp test run src/renderer/test/authoring-tests.test.ts`; also
  `test-operations.test.ts`, `test-suite-editor.test.tsx` and `test-playback-panel.test.tsx` there
- CTest `native_authoring_tests`: validation; `native_cli_test_catalog_certification`: conversion;
  `native_cli_player_loop`: player-loop inputs
- `noveltea_tooling_tests`: expectations and runners
