# Characters, Dialogues, Scenes, Profiles, Rollback, and VN Loop

Read this guide for persistent story identities, conversation/orchestration structure, retained
Dialogue Windows, Player Profiles, Rollback, VN playback controls, and Input Actions. Exact record
shapes live in [`../reference/records/characters.md`](../reference/records/characters.md),
[`../reference/records/dialogues.md`](../reference/records/dialogues.md),
[`../reference/records/scenes.md`](../reference/records/scenes.md), and
[`../reference/project.md`](../reference/project.md). See also
[`../examples/custom-dialogue-layout.md`](../examples/custom-dialogue-layout.md).

## Characters

- A **Character** is a persistent semantic identity. Showing a Character in a Stage cast, Scene
  actor slot, or Dialogue Stage Slot never creates a new Character or changes world `Location`.
- Presentation Profiles are polymorphic: `kind: layered-2d` (default when omitted) or
  `kind: model-3d` (valid only on `world-3d` Stage mounts; fails closed on `canvas-2d`).
- On `model-3d` Profiles, semantic animation layers are fixed: layer `1` = `Pose`, `2` = `Idle`,
  `3` = `Expression`, `4` = `Gesture` (all ahead of `Motion Track` and Stage-5 disposable
  blink/speaking). Saves store semantic selections (`profile`, `pose`, `expression`, `appearance`,
  `idle`), not Pose/Idle loop phase or in-flight Gestures.
- Both `layered-2d` and `model-3d` share `blink.mode` (`interval` or `random-range`, strictly
  `Disposable`) and `Speech Signal` automatic speaking (`syncMode: auto | voice | text | always`;
  see [`audio-and-video.md`](audio-and-video.md)).

## Dialogues and retained Dialogue Windows

- A **Dialogue** is a stable-ID conversation graph (`Sequence`, `Choice`, `Redirect`, `Comment`
  blocks) with conversation-local Stage/Media Slots and structured `cues:` entries.
- `Dialogue` can call child Scenes with cooperative handoff (`conceal` hides the Dialogue Layout
  and suppresses Dialogue Continue; `preserve` keeps it visible while the child Scene owns
  Continue).
- **Layout role precedence:** per-Dialogue `layout` override → `SystemLayoutRole::Dialogue`
  (`dialogue` role in [`../system-layouts/manifest.json`](../system-layouts/manifest.json),
  supporting ADV, NVL, and compact VN controls). `game-hud` does **not** host Dialogue ActiveText
  while a Dialogue line is active.
- **Dialogue Window retention** (engine-owned, persisted in Save File Format V1):
  - `presentationMode` (open string, default `"adv"`, commonly `"adv"` or `"nvl"`), `windowPolicy`
    (`replace` default or `append`), and shallow-merged static `meta` inherit `Dialogue → Block → Line`.
  - `includeChoicesInWindow` (default `false`), `maxWindowEntries` (default `100`), and per-line
    `clearWindow` (clears before append without erasing `TextLog`).
  - Projected through `gameplay.dialogue.presentation_mode`, `gameplay.dialogue.window_entries[]`
    (with sanitized non-kinetic `body_rml` for prior entries, `is_current`, `age`, live `seen`, and
    `meta`), and transient `gameplay.dialogue.previous_line`. Keep `<nt-active-text>` strictly on the
    single current revealing entry.
  - Localized `CapturedMessageOccurrence` entries re-realize on locale switch; `LuaTextExpression`
    entries remain frozen as resolved on arrival.

## Scenes and detached lifetimes

- A **Scene** is an ordered story/presentation program. Its Stage policy can inherit current
  presentation, visually stage a Room (presentation only—never sets Current Room or enables Room
  interactions), or start blank. Authoritative Stage mutation steps include `set-stage-light`,
  `set-stage-parameters` (typed Compositing and Deformation number, vector and color patches), `set-stage-audio-playing`,
  `set-stage-audio-loop-range`, `trigger-stage-audio`, `set-composition-inputs`,
  `stage-playback`, `video-playback`, and `wait` (`waitKind: playback`). `set-particle-emitting` is saved.
  `trigger-particle-burst` and `inject-stage-impulse` are momentary, and Semantic Skip drops them.
  `curve` and `gradient` Material parameters cannot change during a Scene.
- `set-composition-inputs` is instant by default. Set `durationMs` to ease `number`, `vec2`, `vec3` and `color`
  inputs from the displayed value, with optional `easing`, `clock` (`gameplay` or `unscaled`), `skippable` and
  `await`. Other inputs in the step switch at the start. The final values are saved at once. `clear` and `resetAll`
  ease back to the value underneath. A later change takes over only the inputs it names. Do not ease an input that an
  ambient replace track covers, because the picture returns to the track.
- Lua does the same with `noveltea.stages.set_inputs(stage, node, inputs, options)`, or with `set_inputs_and_wait` in a
  script that may yield. In a `resolve` hook, `draft:set_inputs(node, inputs)` chooses an unsaved starting state.
  See [`../examples/composition-inputs.md`](../examples/composition-inputs.md).
- A mount on a Stage can read an input from a Variable: `inputs: {rain: {kind: property, property: rain-level}}`.
  It follows every change at once. Scenes and Lua override it, and clearing the override returns to it.
- An `audio-cue`, and a Dialogue `voice` or `sound-effect` cue, can take a position from `spatialBinding`. See
  [`audio-and-video.md`](audio-and-video.md).
- `call-interaction` binds exact live subject identities (Interactable **Instances**, never
  Definitions).
- Detached Scenes declare explicit lifetime ownership: `flow` (ends with initiating Flow),
  `active-room` (requires Current Room; ends when leaving it), or `runtime-session` (survives Flow
  and Room changes until the session ends; checkpointed with ownership intact).

## Player Profiles, Unlocks, and seen tracking

- Per-profile storage isolates `settings.json`, `profile.json`, and `saves/` under
  `profiles/<profileId>/`. Default profile creation is transparent when no switcher UI is built.
- `PlayerProfileState` holds the monotonic **seen-content ledger**, monotonic Project-declared
  **Unlocks**, and non-rewinding **Profile Properties**—strictly outside `SessionState` and saves.
- Seen credit is earned only when completing/advancing past a line's **final page** (or selecting a
  choice), keyed `<recordKind>:<recordId>:<seenKey>` (`seenTracking: never` > explicit `seenKey` >
  stable authored ID).
- Profile mutations buffer per transaction and flush durably **only after** candidate publication
  succeeds. Pure script contexts and `StageControllerActivity` remain read-only.
- For Lua APIs (`noveltea.profile.*`, `Game.shell.*_profile`), see
  [`../reference/lua-api.md`](../reference/lua-api.md); for RmlUi bindings, see
  [`../reference/rmlui-data-model.md`](../reference/rmlui-data-model.md).

## Rollback, Rollforward, and VN playback loop

- **Rollback** is an in-memory ring buffer of Save File Format V1 snapshots captured strictly at
  player-facing wait boundaries plus `SceneActivityPreEntryPosition` before a modal Stage Activity
  (never on time-only ticks or inside a `CausalBarrier`). Bounded by `rollback.maxSteps` (default
  `100`) and memory budget (default `32 MiB`); cleared on Load/Quick Load.
- Controlled by Project `rollback` settings (`enabled`, `maxSteps`, `allowAcrossChoices`,
  `allowAcrossRoomTransitions`, `allowAcrossStageActivities`), `blockRollback`, and
  `noveltea.rollback.block()`. Rewinding past a completed Activity lands at
  `SceneActivityPreEntryPosition` awaiting continuation; rewinding into an active Activity is
  forbidden.
- **VN loop:**
  - **Quicksave / Quickload** use the dedicated `Quicksave` slot kind and work even when
    `rollback.enabled` is `false`.
  - **Hide UI** is pure presentation state; any tap/click/key/Back restores UI and consumes input.
  - **Auto-Advance** waits until the later of text reveal completion and active `Voice` completion
    (when `autoWaitForVoice` is `true`), plus `autoAdvanceDelayMs`.
  - **Skip** (Hold or Toggle) obeys `skipUnseen`, stops at Choices (`skipAfterChoices` resumes only
    after manual choice selection), Room Exploration, and modal Stage Activities, and always honors
    `[pause lock]` on unseen lines.
  - **`voiceLocale`** resolves `AudioPurpose::Voice` through `voiceLocale → textLocale → source`
    independently of text/fonts. Switching `voiceLocale` affects subsequent cues without restarting
    the current line.

## Input Actions and arbitration order

Host input arbitration order:
`Devtools (F10 / Android 2-finger hold) → Hide UI unhide → Shell → Modal Stage Activity → Scrolling RmlUi → VN Input Actions & Dialogue/Scene Touch Gestures → Stage Controller / Exploration`.

- Built-in VN/Shell actions and optional Project custom actions share one override-only
  `inputBindings` map per Player Profile (keyboard, gamepad, plus mouse wheel for Rollback/Rollforward).
- Dialogue/Scene touch gestures (`touchGesturesEnabled`): tap = continue/unhide, swipe left/right =
  rollback/rollforward, swipe down = text log, swipe up = hide UI (preserving Android 2-finger
  DevTools hold).
