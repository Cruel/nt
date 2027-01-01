# Feature Lab

Feature Lab is NovelTea's canonical in-tree authored acceptance and working-reference Project. It is intentionally an ordinary segmented NovelTea Project: engine/editor features used here must work through the same authoring, validation, compilation, runtime, and Test paths available to user projects.

The Project root is `tests/projects/feature-lab/`; this README lives beside `project.yaml`. Its authoritative catalog is the registered JSON `data` Asset `feature-lab-catalog`, backed by `assets/data/feature-lab.json`. The persistent Game HUD Layout reads that exact Asset at runtime; do not introduce a second Lua or generated catalog.

All tracked structured Project owners are canonical sparse YAML: `project.yaml`, `editor.yaml`, `traits.yaml`, `records/<family>/<id>.yaml`, `records/layouts/<id>/layout.yaml`, and `i18n/*.yaml` (including locale and asset translation chunks). Layout companion Lua/RML/RCSS and other raw source assets are unchanged. JSON under `assets/data/` is game data, not a Project authoring owner. Source-format certification should use the CLI and authored Tests, not regenerate JSON records.

## Comprehensive baseline

The [baseline certification](../../../docs/archive/reports/FEATURE_LAB_BASELINE.md) records
non-Map composition verification and acceptance limits. The one-time population plan is retired.
The catalog owns checks plus explicit `automationOnly` and `deferredCoverage` families, each with
stable identity, title and reason. Deferred Maps are neither covered nor automation-only and do not
block non-Map certification; reopening Map Lab work requires explicit owner approval. Ordinary
Room navigation remains in scope. Do not maintain a parallel coverage ledger.

Generate the accounting view from the catalog and all authored Test records:

```sh
node tools/feature-lab/report.mjs --output build/reports/feature-lab-accounting.json
```

The JSON view includes qualified check IDs, statuses/reasons, expected scope, automation links,
Asset Requirements, Test step counts and unlinked Tests, and separate exclusions/deferrals. Links
are not execution results or proof of every manual step; unlinked Tests and checks without automation
are permitted. `ready` means the workflow exists, not that perceptual acceptance has occurred.

### Expressive Avatars and Lip-Sync

The station has two Rooms because their targets differ. `lab-expressive-avatars` uses Dialogue Stage Slots,
which `speaker-expression` cues can reach. `lab-expressive-gaze` uses Stage cast anchors, which gaze commands
and the Stage Controller's `node:trigger_blink()` can reach.

- `speech/expressive-voice-en.json` and `-fr.json` hold hand-corrected Viseme Tracks. Between the two English
  phrases, `aa` and `PP` are both at full weight, so any gap between the lips is a fault.
- `expressive-voice-fr` is a slowed copy of the English recording, not French speech. It gives French a
  recording of its own, so French text with an English Voice shows which recording the mouth follows.
- The authored Tests check choices, locales, Expression selection, accepted gaze commands and blink requests.
  Test runners play no audio and run no Stage Controllers, so check mouths, eyes and blinks in the player.

## Web publication

### Practical model assets

Before opening, validating or testing a fresh source checkout, populate the
gitignored third-party assets:

```sh
python3 scripts/fetch-test-models.py --feature-lab
```

Run from the NovelTea repository root. The command reuses #827's SHA-256-pinned
user-wide cache and copies verified originals into `assets/models/`. Use
`--offline` when the cache is already populated. Existing modified copies are
rejected rather than overwritten. CI restores the same corpus from its model
cache; publication also hydrates the disposable Project copy directly.

The Animated GLB Models, VRM Humanoid Models and Hybrid 3D Conversation stations
reuse Fox, Constraint Twist Sample, Seed-san and Idle Talking Loop. The Expressive Avatars
and Lip-Sync station adds Pink Claw-Clip Girl, a CC0 avatar with 115 face morph targets. Each registered
Model Asset has a distribution-notice attachment under `support/licenses/`.
The original third-party asset licenses remain applicable regardless of any
license for NovelTea or the Lab's own authored content. The original Cesium Man
remains a certification input only until a debranded public derivative is reviewed.
The License screen is accessible through the title and the Lab's pause menu.

The downloadable `.ntproject` includes original assets and notice attachments;
players receive prepared model resources and the exact notices in their runtime
package. Downloaded Projects require no separate asset fetch or source repository
access. The expanded Lab intentionally requires `model-3d`, `model-3d-ozz`,
`model-3d-vrm`, and `spatial-3d`; its Save Contract differs from the historical
model-free #827 witness. The pinned 2D performance fixture remains independent.

Feature Lab is one example in the [unified publication pipeline](../../../docs/build/DEVELOPMENT_EXAMPLES.md), regardless of scenario/check count. Its ordinary `web-threaded` profile preserves all authored locales at development localization quality; platform export uses the existing reference button image as the application icon. Project export/import/validate is required before publication, just like the external examples. This adds no engine-only behavior or separate development/release mode. Public Play and Project actions are available; private source provenance stays in the qualification artifact rather than becoming a Source link.

## Android phone or emulator

From the repository root, build, export, install, and launch Feature Lab with:

```sh
./scripts/run-android.sh --project tests/projects/feature-lab/project.yaml
```

Before building, the script uses the only online ADB target, asks which to use when there are
multiple, or asks permission to launch an emulator when none are connected. Network ADB is supported.
Pass `--device SERIAL` to bypass selection. It detects the target ABI and selects
`android-arm64-debug` for arm64 phones (including Pixel 6a) or `android-emulator-debug` for x86_64
emulators. Both debug APK profiles preserve all authored locales at development localization quality.
It uses the same platform-export pipeline as other Projects; Android SDK/emulator setup is documented in
[Build and Verification](../../../docs/build/BUILD_AND_VERIFY.md).

In an Android devtools build, place two fingers together within 200 ms and hold still. Release after
one second to toggle ImGui; hold for three seconds to reset its positioning and show it. Lift both
fingers before repeating. Check opening/closing while the debugger covers the game, resetting while
hidden, and canceling by dragging or releasing early. Gesture input after the second finger must not
activate game controls; the first press can still reach gameplay before that second finger arrives.
See [Developer Debugging](../../../docs/runtime/DEVELOPER_DEBUGGING.md) for the full host shortcut rules.

## Catalog contract

The project-specific validator is `tools/feature-lab/validate.mjs`. It checks stable IDs and references, `ready` / `provisional` / `blocked` statuses, valid UTC calendar timestamps, automation targets, Asset Requirement realizations, and derived scenario metadata. Reference collections must be arrays, including when empty. The catalog inherits Project Workspace Format; it has no independent `schemaVersion`, and the replaced versioned shape is rejected. Automation references resolve actual authored Test identities/kinds or stable IDs declared in the manifest's `visualCheckpoints` registry. Launch Rooms and Asset realizations resolve record identities; requirement kinds and Project-file source existence are checked. Synthetic/curated describes acceptance intent, not a ban on documented cross-use of reference art. Blocked/provisional scenarios and checks require an explicit `statusReason`.

`created` is immutable after an entry is introduced. Update `modified` only when the scenario/check's meaningful behavior or acceptance content changes. Pass `--previous <previous-catalog.json>` to validate immutable creation, monotonic modification and unchanged-content timestamp preservation. JSON object key order does not change content; authored array order does.

Categories, scenarios, and checks use their JSON array order as authoring order. The HUD search includes scenario identity/title/description and child-check identity/title/description/action/expected text. A child-check hit keeps its parent scenario visible. The rolling `Last 24 Hours` view uses the runtime wall clock; `New` is based on `created`, `Updated` on `modified` only when the entry is no longer new, and a scenario's effective modification time is the maximum of its own and its checks' `modified` values.

Asset Requirements describe acceptance intent separately from concrete Asset records. A requirement declares whether its source may be `synthetic` or should be `curated`; each realization points at a current Asset and marks it `placeholder` or `reference`. Placeholder/synthetic assets are acceptable unless a check specifically requires perceptual reference quality.

## Launch and verification

Opening or closing the HUD's Feature Lab panel does not reset gameplay. The catalog presents full-width category headings with each category's scenarios in its own two-column grid; an odd final scenario leaves the second column empty rather than allowing the next category to fill it. Each entire scenario entry is the launch control. Launching one calls `Game.restart(...)` with Feature Lab startup context so it begins from fresh project defaults. The bootstrap module consumes the resolved launch target from that context and routes the fresh session. The persistent `Feature Lab` HUD control reopens the catalog during normal gameplay, while the adjacent `Restart` control restarts the current scenario (or the home session when no scenario is active). In-scenario guidance is rendered as numbered, prominent action steps. Checks may provide a short `guideSubtext` only when a secondary cue materially helps the manual check; the full `expected` text remains acceptance metadata rather than being dumped into the HUD.

The Rooms & Interactions pilot demonstrates authored Room conditions, a Room Feature, an Interactable, a Verb/Interaction state mutation, rejected and successful navigation, a non-Cut Fade transition, destination lifecycle behavior, and typed semantic expectations. The reusable bedroom background provides a real door landmark and wall area; a separate transparent button sprite is placed over the wall switch and uses its own visual-alpha Interactable hotspot, so clicking and highlighting belong to the visible button itself. In the workshop, click the bedroom door while it is locked, click the red wall button itself, then click the bedroom door again. The locked door remains a normal Room exit hotspot, so the first click reaches authored navigation rejection and the second succeeds after the button Interaction unlocks it. The HUD displays rejection, button, and arrival notifications. The UI Test dirties the gate before catalog reopening, proves reopening retains the mutation and re-entry resets it, then switches to the stress warning and back to prove cross-station defaults and Flow retirement; the world-pointer sequence is exercised manually while the semantic Test covers the same rejection, mutation, and navigation behavior without surrogate HUD controls.

That same pilot is the manual debugger acceptance surface for pointer/Hotspot diagnosis. In a
devtools build, hover the wall button or bedroom door and use the shared Trace plus current Devtools
Snapshot to determine whether the event stopped at reference projection, RmlUi consumption, host
gameplay admission, world hit testing, or Hotspot hover/highlight state. The RmlUi Debugger is useful
for the element/style side of that evidence; it is not a separate routing log. See
`docs/runtime/DEVELOPER_DEBUGGING.md` for the exact evidence sequence and build capability matrix.

The Feature Lab media are reusable reference assets rather than scenario-specific generated placeholders: a WebP bedroom background, transparent WebP button, matched normal/smile Character sprites, MP3 notification SFX, and a spoken MP3 voice line. The Fade remains a manual perceptual check. The registered `music-loop` Asset (`assets/audio/music_loop.mp3`) is now used by Sound Desk and presentation owner checks, not either pilot. Its 3.318-second loop seam awaits listening acceptance; related audio checks are explicitly provisional, not certified by metadata.

The World Composition station also demonstrates the first raster Animation tracer: two small guide portraits share `guide-expression-loop` but use gameplay and unscaled presentation clocks. Toggle composition while they animate, pause/resume to distinguish clocks, and leave/re-enter to reconstruct playback. The Room's focused preview stages the same Animation frame Assets through production resource publication. See the catalog's `raster-animation` check and `docs/engine/ANIMATION.md`; finite motion controls remain later work. The Hotspots & Cursors station's contextual Inventory also exposes owner-scoped motion policy controls for the left alpha board: once at 2×, a half-rate unscaled marker-bounded loop from `loop-in` (750 ms) to `loop-out` (2250 ms), and clearing back to the authored default. The catalog's `desired-motion` procedure includes re-entry and save/load reconstruction; these remain manual acceptance checks. The Hotspots & Cursors station's left board alternates
`ui-pattern` and `pilot-button-sprite` through `alpha-occupancy-loop`: its `animated-alpha-sample`
manual check contrasts current-frame alpha picking with the static gate button and analytic custom
right board, including fixed placement across differing source dimensions.

World Composition also includes the `opaque-video-animation` check: `opaque-color-loop` selects
500–2500 ms of the original synthetic `assets/video/opaque-colors.mp4`. Its 96×64 source contains
one second each of red, green, and blue plus a 440 Hz AAC tone. The tone must generate a preparation
warning, never Animation audio. The always-present gameplay panel and conditional unscaled panel
expose pause, appearance/retirement, reconstruction, range, and focused-preview behavior. Automated
native sampling tests cover hidden-time catch-up and decode failure; the catalog's visual procedure
still requires manual acceptance. The source can be regenerated with FFmpeg lavfi `color` inputs
(red/lime/blue, 96×64, 30 fps, one second each), a three-input video concat, and a three-second `sine`
input encoded as MPEG-4/AAC; update its Asset byte-size/hash if regenerated.

The `video-theatre` station places one Video Asset twice in a Room, without an Animation. The right screen
adds a trim, half speed and a circular mask. Its Scene controls both from Events and Lua, plays the movie
with its own sound or a separate dub, and overlaps two movies. The English movie is four seconds
(red, green, blue, yellow; 440 Hz) and the French one six (cyan, magenta, orange, purple; 660 Hz), so a
wrong locale is obvious. `video-theatre-flow` and `video-theatre-french-flow` cover completion, the dub,
saves and locale. `video-theatre-controls-flow` checks the trimmed Stage marker before completion and
saves and reloads two overlapping movies with independent playheads. Use a player for the picture,
sound, subtitles and Space-to-skip behavior.

The `spatial-listening` station provides an accessible working example of Stage-local spatial audio
across World 3D and Canvas 2D Stages. Its courtyard (`spatial-listening-world`) demonstrates a moving
fountain with distance rolloff and silence cutoff, a spinning directional radio cone, randomized
interval drips with pitch jitter, a triggered bell one-shot, a toggleable emitter crossing the
listener, and a speaking 3D Character (`lab-seed-host`) comparing `pan` versus `spatial` Voice
bindings while speech behavior stays intact. Comparison Stages demonstrate an explicit
`audioListener`, a silent Render Surface feed-only Stage, a two-viewport Stage without voice
doubling, Canvas 1.0×/1.8× zoom and near/far parallax pan, shared session-owned continuous playback
across Dissolve and Fade (`spatial-listening-alcove`), and a direct Stage video television
(`spatial-tv`) comparing silent, ordinary stereo, Canvas pan, World distance/direction with a
moving listener, a second viewport without doubling, and a paired visual+audible timing cue for
loop and save/restore checks without any separately started soundtrack. Original synthetic media can
be regenerated with `python3 tools/feature-lab/generate-spatial-audio-media.py`. `spatial-listening-flow`
covers navigation, controls, television comparisons, save/load, reset, repeat visits and cleanup;
sample-level acoustic assertions remain in device-free PCM tests and subjective stereo listening
checks belong to V2.

The World & Interaction expansion adds two focused stations. `room-lifecycle` exercises source/Exit/target rejection, ordered lifecycle program/Script Hook phases, entry context, child Dialogue flow, and authored transition behavior; `room-lifecycle-flow` and `room-lifecycle-child-flow` are its semantic witnesses. `world-composition` exercises background fit cycling, presentation-space bounds/views, multiple occurrences of one gameplay identity, fallback/explicit placements, a placement-attached Layout, conditional composition, cross-plane order, and authored plus runtime Environment lifetime; `world-composition-flow` verifies the authoritative state changes. The existing `rooms-interactions` station also distinguishes guard-vetoed navigation from directed Room Change. Inventory behaviors that still lack a normal authored invocation path are kept explicitly `blocked` rather than narrowed: `no-room-boundary`, full transition-precedence selection including an explicit request, occurrence Location plus independent visibility/eligibility mutation, dynamic/no-presentation placement precedence, and named camera-view/Focus selection.

The Dialogue & Presentation pilot uses an ordinary Room lifecycle to start a real Dialogue with staged Character presentation, a normal-to-smile expression change, timed flash and notification-sound cues, spoken voice playback, a real runtime Dialogue choice, and a choice effect that mutates authoritative global state. Its semantic Test covers opening/continuation/branch state, while its UI Test advances semantically to the behavior under test and then clicks the real RmlUi choice. The pilot intentionally does not add another GPU/readback fixture: existing focused runtime UI/rendering readback coverage already protects composition mechanics, while these pilot checks exercise the authored-project presentation path manually without adding a redundant GPU golden. Real reference media improve manual perceptual verification but do not by themselves justify another composition-mechanics fixture.

The People & Conversation expansion adds three stations around that pilot. `conversation-paths` exercises conditional/show-once transcript history, disabled versus hidden choices, speaker resolution, Stage Slot mutation, cue skip/barrier semantics, child Scene calls, completion destinations, nested effects, and text-log policy; its semantic and UI Tests cover the stateful and real-choice paths. `character-studio` uses one shared Character in independent Dialogue occurrences to demonstrate Profile/Pose/Expression/Appearance composition, automatic blink/speaking animation, mapped Gesture behavior, shared semantic identity, and reconstructible idle clocks; `character-studio-flow` protects the shared Property/Location contract. The initial stage/standing body now selects `guide-expression-loop` while the badge remains a static Visual, demonstrating generic raster content alongside Character choreography; the `character-visual-layers` catalog check also calls for Character focused-preview inspection. `active-text` is the manual/reference station for nested styles, real and synthetic font faces, cluster-safe paging/reveal, effects, wrapped object spans, explicit diff emphasis, and mixed-script shaping/fallback. Its DejaVu Sans and IPA Gothic files are registered Project font Assets with their licenses beside them. The catalog keeps `media-slot-content` blocked because the runtime publishes the authored state but the built-in Dialogue UI does not yet provide a normal image/Character-snapshot Media Slot realizer.

The Objects & State expansion adds `inventory-workbench`, `properties-and-traits`, and `runtime-workshop`. The Inventory Workbench keeps exact Interactable identities visible while exercising direct and nested inventories, independent enabled/visible state, stack creation/split/merge/transfer, aggregate selection, atomic rejection, and owner-qualified Feature state. Properties & Traits covers typed and schema-less Properties, exact owner locality, Instance/Definition/Archetype/Trait fallback precedence, live Trait capabilities, and recursive Conditions. Runtime Workshop exercises Archetype materialization, compiled/effective creation and provenance, structural configuration replacement/clear, live Exit retargeting, and non-cascading destruction. Their semantic witnesses are `inventory-workbench-flow`, `properties-and-traits-flow`, and `runtime-workshop-flow`. `inventory-presentation` remains explicitly blocked for the mutually exclusive Project-default-versus-built-in-fallback Layout branch; `containment-context` records that expected cyclic-containment rejection is emitted as a runtime error and therefore cannot be a passing authored Test; `trait-capabilities` records the current runtime-added Trait selector/Condition authority gaps; and `owner-local-values` records the runtime's current inability to represent one Property ID as both Global and identity-local while its supported Room/Character/Interactable/Feature owner matrix still runs semantically. Interactable hotspot-mode comparison is intentionally shared with the later `hotspots-and-cursors/alpha-versus-custom` station, and #252's Map projection/navigation work remains owner-deferred.

The Commands & Discovery expansion adds `verbs-and-offers` and `interaction-rules`. Verbs & Offers contrasts unique Primary activation with the real built-in Verb Menu, exercises explicit and rule-derived Offer specificity/ranking/suppression, separates discovery from command authority, and drives the named-slot Command Builder with world and Inventory subjects. The `verbs-and-offers-*-ui` tests isolate Primary, explicit/ambiguous Verb Menu, builder submit, and Rebind/Cancel paths in fresh UI runtimes; `verbs-and-offers-flow` covers the semantic Offer and named-binding contracts. Interaction Rules exercises live selector families, containment-tier Guard fallthrough, the full unhandled fallback chain, immediate atomicity, and observable command boundaries. `interaction-rules-flow` covers the green semantic resolver paths. Same-tier priority and equal-winner ambiguity are intentionally shared with the focused native Interaction resolver tests in `tests/script/typed_interaction_execution_tests.cpp`, keeping the canonical Lab free of deliberately ambiguous authoring diagnostics. Rejected immediate mutation and post-observable-boundary failure remain manual station controls because authored Test playback treats their real runtime error diagnostics as failures instead of suppressing them as expected errors.

The Stories & Scripting expansion adds `scene-director`, `background-stories`, and `script-and-data`. Scene Director exercises inherited/staged/blank presentation contexts, Scene-native Text/Choice, typed nested calls and Outcomes, two Dialogue Handoff/ResumeDialogue cycles, waits and Layout signals, gameplay-effect and structural transactions, directed Room change, navigation, and terminal variants; `scene-director-flow` protects the green semantic path. Background Stories runs detached Scene clocks under flow, active-Room, and runtime-session owners; `background-stories-flow` proves concurrent progress and owner cleanup, while the deliberate fault branch stays manual because a real runtime diagnostic correctly fails authored Test playback. Script & Data uses ordinary Bootstrap/Script Module ownership, On Game Ready reconstruction, direct/catchall Hook Registry selection, synchronous predicate/text Lua, an explicitly yielding audio effect, a declared structured JSON Data Asset, local/UTC wall-clock calls, deterministic saved random state, and typed restart startup context. `script-and-data-flow` now exercises save/load directly and verifies that the next random draw repeats after restoration. Qualified-prefix hook competition and fixed-clock calendar assertions remain intentionally shared with focused native tests where the canonical authored Project cannot express the same deterministic target/clock seam.

### Layouts & Interfaces

`layout-counter` mounts four typed documents under Visit, named Room, session and Flow ownership,
plus a hosted fragment. Shared RML/template/RCSS, dedicated and external event Lua, registered
font/image/Data dependencies, shaped nullable state, explicit commits/clears, hide/reopen/replacement,
and a typed signal receiver are working authoring examples. `layout-counter-flow` protects owner
cleanup and projection; `layout-counter-ui` realizes the resources through real catalog controls.
Counter sources use absolute logical URLs for script/template links and rooted encoded image URLs,
so their Asset-backed document location does not accidentally prefix those resources. RmlUi font
families use the registered Asset ID (`dejavusans`), not the font's display name.

The layout-counter station also exercises a Session-owned Stage overlay. Its gameplay module
mounts a computed Stage ID declared in `additionalDependencies`; the overlay is independent of
the Room's Stage stack and is removed by a Scene `unmount-stage` step.

`menus-and-input` uses Project HUD/pause replacements alongside built-in title/settings/log/modal
roles. Its policy probe overlaps a world button while keeping blank probe space RmlUi-click-through;
Normal/BlockGameplay/Modal/None therefore distinguish DOM consumption from host gameplay admission.
Controls compose explicit/Layout/shell pause, focus/edit/scroll and inherit/ignore UI/text scaling.
`menus-and-input-ui` protects catalog/board realization, **not shell interactions**: the current
headless UI runner deliberately does not implement shell commands. Shell checks remain playable
manual workflows supplemented by native system-role/action-gateway/stack tests.

`hotspots-and-cursors` uses one synthetic alpha grid for alpha versus analytic regions, inert and
conditioned overlap, shared Features, ordinary Exit routing and a real custom Highlight Material.
Its explicitly selected contextual Inventory Layout anchors measured dimensions against captured
Trigger Context and parents child Layouts/Inventory independently of source lifetime. A separate
Scene panel demonstrates the no-Trigger fallback; arbitrary Scene SetLayout does not opt into
activation geometry. Two small synthetic cursor resources demonstrate
RCSS/Lua/native fitting, marked source hotspots and ordered Mount cursor lifetime. Their original-art
provenance and dimensions are documented in `assets/images/UI_SAMPLES.md`.
`hotspots-and-cursors-ui` realizes the board and pointer-less popup and clicks both source-removal
controls, asserting their authoritative Locations. Semantic Primary setup is not a pointer-picking
witness. Picking, hover/press appearance and native alignment retain complementary player/native
verification.

Native sandbox smoke rendered all three stations and exercised Slot commit/rejection through host
pointer input. A fresh player recheck through the real catalog accepted the custom board's transparent
center and opened contextual Inventory with captured pointer geometry. Removing that source and
rereading preserved the snapshot; a contextual child inherited it, and parent dismissal removed both
panels. No runtime warnings/errors occurred in these corrected paths. The prior
`host.input.hotspot_target_rejected` and `radio-operator` prediction diagnostics did not recur. This
focused check is not certification of every badge/priority/Exit or platform-cursor permutation; those
remain the catalog's manual/native workflows. The Project HUD hides its story-text panel in the two
board-only stations so it does not cover their world controls; instructions remain in the
catalog/boards.

Catalog category shortcuts bring later categories into the viewport without making Tests click
clipped entries. Their stable selectors are `runtime_game #feature-lab-category-<category-id>` and
`#feature-lab-category-all`; scenario selectors retain `#feature-lab-launch-<scenario-id>`.
`runtime_game #lab-shell-pause` opens the real shell, and the Project pause replacement owns
`runtime_pause_menu #lab-pause-{resume,settings,log,save,load,title}`. Other authored controls have stable RML IDs in their sources. Authored UI Tests address a uniquely
realized custom Mount with `uiClick.mountInstanceId` plus that stable selector; generated realization
document counters are internal and must not be frozen into Test data. Stateful multi-scope checks use
real panel controls and native Slot/contract/reconstruction tests rather than Lab-only flags or
private transport. ActiveText/Inventory behavior is shared with existing stations;
localization/display/save workflows are documented below. Maps remain explicitly owner-deferred.

### Sound & Presentation

`materials-engine2d` preserves the original draw-texture, Definition/Instance specialization and
cross-family ordering witnesses. A small upper sampling row compares clamp-nearest, repeat-linear
and repeat-inherit with one shared pattern and one author-sampler replacement. Continue the Scene
for sparse Material inheritance, runtime selection/parameter precedence, dormant values,
Property/time/size bindings and light/dark premultiplied edges. Application overrides still outrank
Material defaults; the extra Prop pair deliberately has no application deltas for the base/child
comparison. Shader source and ordinary authoring records, not private renderer hooks, own these
examples.

`presentation-effects` compares Scene, visit and session lifetimes (background, actors, Prop,
Environment and loops), then runs Dialogue shake/punch over an authored zoomed Stage, independent
finite replacement, one-world-target Cut/Fade/Dissolve, nested paginated ActiveText Materials,
clipped RmlUi decorators, and world/full-game postprocess replacement/stack/clear. A noncommuting
tint/inversion pair makes same-scope order changes visible. Flash is shared
with the existing Dialogue pilot. `presentation-effects-flow` protects public desired-state queries
across Return and Room leave. A native sandbox entry smoke exercises the initial realization, not
all later pixel contracts.

`parameter-tween` now has an authored end-to-end witness in `materials-engine2d`: the Scene creates
a preset `postprocess-tint` occurrence, tweens `u_tint`, replaces the same finite operation, and the
UI Test uses semantic `fast-forward` to exercise the skippable path. Test preparation compiles shader
sources before Scene validation, canonical color values lower to the compiled object form, and the
native shader-material decoder accepts the canonical RGBA tuple representation. The same Test path
also admits preset-only `system:/` shader binaries without treating them as project package entries.
The decorator therefore uses the ordinary preset-only `rmlui-decorator` Material with no project-owned
shader-source workaround.

`sound-desk` layers desired loops, replaces Music by gain, clears exact instance/Purpose, overlaps
and stops transient one-shots, awaits audio completion, mixes spoken Voice, compares explicit and
actor/Anchor pan, and demonstrates pause/skip/owner policy. Project Voice ducking is enabled at 0.5
for Music/Ambience. Music/Voice/Ambience exercise streaming (including looping); SFX/UI Sound exercise buffered
one-shot playback. Asset reuse does not change the Purpose-selected preparation path. No new media or codec-permutation assets are needed.
The 3.318-second Music clip remains provisional pending human seam audition; no headless result
claims audible quality, backend completion, decoder position, stereo pan or orphan-sound proof.
`mix-and-duck` retains a second explicit gap: Project mix/mute settings exist, but current shell and
normal Lua expose no interactive master/Purpose controls. Voice duck/release is playable; instance
gain is not a substitute for that missing authoring surface. Desired reconstruction after
save/load remains a manual listening workflow; `sound-desk-flow` protects exact logical replacement
and clearing, including the scoped instance low-pass filter's application and removal and desired
loop identities, not decoder resumption. Phase 5B's PCM, rollback, speech and pause-clock
certification is tracked separately in the V2 integration ledger.

The three new `*-ui` Tests click real catalog category/launch controls and reopen the catalog without
changing the current Room. Their catalog links are **launch witnesses**, not automated visual/audio
acceptance. Use a shader-compiled stereo player for the catalog's later pixel/listening checks.
The category menu is separate from the numbered scenario guide: catalog launches hide the former
and display the latter. Direct Room entry does not supply Feature Lab scenario startup context.

`camera-choreography` directs one continuous courtroom Stage (`camera-choreography-court`) from a Scene,
a Dialogue, Lua and two Rooms. Its menu covers:

- **Three Cameras:** a cut, a blend, and a blend that interrupts another one from the picture on screen.
- **Moving rig:** a blend to `dolly/dolly-camera`, whose parent runs an ambient track.
- **Monitor feed:** a Camera Selection on the `courtroom-feed` surface. The main picture stays, and the
  radio follows only the main picture because the Stage names no `audioListener`.
- **Testimony:** `camera-testimony` changes the shot and aims with `lookAt` and an offset in the middle of a
  Line, then moves and zooms with one cue. Objection and the end of the testimony hand off to the Scene,
  which shows the judge until the Dialogue resumes with its own shot.
- **Ambient motion:** the left lamp eases under an additive track. The right lamp eases under a replace
  track, which covers the saved position again until the Scene disables the entry. That step uses Lua,
  because validation warns about such a Scene step with `motion.ease_returns_to_ambient`.
- **Evidence:** an eight-second blend that nothing awaits, so the evidence box can be clicked while it moves.
- **Kept shots:** `active-room` and `continuous` Camera Selections, taken to `camera-choreography-gallery`.
  That Room mounts the Stage with `camera: inherit`, and its `resolve` hook moves the parent of the wide
  Camera, which must keep its place in the world.

The child Scene `camera-lab-readout` stores the committed state in `camera-lab-*` variables and counts its
readings, so a Test can tell a reading after Load or Rollback from a restored variable. Six semantic Tests
and `camera-choreography-ui` cover the station. They read committed state and run the cues of a Line only
when it is left. Blend pictures, mid-Line timing, clicks during a blend and sound need the checks by hand.

`world-exploration` walks one continuous World Stage through three Rooms around a courtyard. It covers:

- **Movement:** `world-explorer` sweeps the player through linked containment. Entering a Room trigger commits
  the position and then takes the Exit, so the Stage and its session HUD carry over.
- **Door:** the panel is solid and a separate trigger senses the player. Both read `exploration-door-open`, and
  only `world-door` changes the panel. `door` comes before `player` in the Stage on purpose: a Controller's update
  sees only the Collider changes of Controllers before it.
- **Looking:** mouse look, release and resume, a minimap, floating prompts, and a center pick while locked.
- **Evidence:** the `world-evidence-inspection` Activity is inset, with drag and HUD buttons. The exploration HUD
  stays visible but inert.
- **Checkpoints:** `exploration-*` Properties hold the last Room crossing, lantern rest or inspection. A load
  returns there, not to the last step.

`canvas-exploration` does the same on a Canvas Stage with polygon floors, a mirrored half and token triggers
that are rebuilt from the saved tokens.

The semantic Tests reach the same results through Exits, Features and Interactions, because authored Tests do not
run Controller Lua. Walking, picking, dragging and cursor lock need the checks by hand.

### Language, Display & Persistence

`localized-story` compares named Messages, managed Lua plural/select/tr calls, live `nt-tr`
arguments, an opaque Message-valued Global Property, Scene text/choice and Text Log. French is
sparse; Canadian French inherits its text but explicitly uses the source image. Japanese/Arabic
samples use the existing DejaVu/IPA stack. The magenta/teal PNG is original synthetic comparison art,
not a curated reference. AI-authored translations remain `needs-review`; no full Lab translation or
linguistic certification is claimed. French also reverses the shared Deliver template's placeholder
order without changing binding order, and overrides the reserved Language system Message.

`display-and-accessibility` reuses the inherit/ignore Layouts rather than implementing another scale
policy. Change independent UI/text settings through real Pause → Settings; resize the actual player
for fitting/native text raster checks and use the shared Rooms & Interactions pointer subjects.
Disabled scaling, WorldOverlay variants and immutable capped/native Project comparisons stay native
or temporary-Project tests. UI launch automation is not a shell-setting or HiDPI witness.

`save-and-resume-flow` dirties and restores real Properties, quantity and Location, proves the next
Scene mutation runs once, restores a partially elapsed timer, and loads a deferred autosave captured
at the next eligible boundary. `save-and-resume-ui` commits an exact recursive session Slot, saves,
dirties and loads it, restarts from defaults while retaining saved slots, and verifies a cleared Slot
also persists. Uncommitted default Slots are not stored: the fresh/cleared proof commits once and
expects count 1, rather than pretending an absent Slot is a persisted default tree.

These regressions exposed and fixed three boundaries: headless playback must apply host-owned load
candidates using a fresh Project VM; UI publications must retain actual startup context; and successful
Slot commit/clear must invalidate the retained checkpoint structurally. The runners register declared
detached catalog paths in their metadata-only package admission, but do not implement shell locale
switching. Use the real player for locale-independent saves, settings across restart, slot confirmation,
thumbnail pixels and desired audio/actor/Material reconstruction. The catalog explicitly shares those
flows with the existing stations/native tests rather than treating their smoke Tests as save proofs.
Localized audio remains blocked pending a second intelligible reference realization and listening
acceptance; the catalog records that procurement follow-up.

### Edge Cases, Host Behavior & Stress

`runtime-diagnostics` starts at a safe warning/Choice, never at a fault. Select one negative per
fresh session and use the persistent Restart control to recover. Pure-context mutation and invalid
yield run in immediate Room guards/hooks; the pre-commit fault uses a `before-enter` Script Hook
because pre-commit Gameplay Command programs do not admit `run-lua`. The post-commit fault uses an
ordinary after-enter command; the later Scene fault follows a separately committed Event and an
input boundary. The direct Handoff control replaces the Scene with a Dialogue, intentionally leaving
no Scene caller. Console attribution and current runtime/debugger state are evidence, not a Lab pass
flag. `runtime-diagnostics-handoff-ui` is a green warning-only witness: it asserts the warning and
ordinary completion; native/CLI regressions additionally check handled input and exactly two Text Log
lines. Expected error branches must fail authored playback; do not add expectations that pretend to
suppress them. Stale identity and ordinary successful rejection paths share existing station/native
coverage. Debug instrumentation is opt-in too; `Debug.error` does not throw. Pointer Trace/Snapshot
inspection stays at the Rooms & Interactions workshop. No debug-overlay role is mounted.

`host-behavior` is a launch brief and catalog of actual-host procedures, deliberately sharing real
landmarks, controls, saves, cursors and audio from existing stations. Export the same Project to the
named host. Browser storage requires a stable namespace and successful persistence completion;
private/quota failures are not durable saves. Cursorless touch and unavailable fullscreen modes are
not failures. Cold title/Start, retained Web canvas/input, suspension and browser persistence cannot
be certified by the headless UI launch witness. Forced platform/backend rejection and damaged
Project/parser/compiler fixtures remain isolated automated negatives, never playable broken content.

`stress-content` has its own final category and explicit warning/Choice. No workload executes on
home or station launch. Each workload is bounded synthetic content:

- `stress-text`: 96 logged Dialogue lines; the first is 16 explicitly paged mixed-script samples.
  The registered DejaVu/IPA faces are reused; no new font or linguistic-quality claim.
- `stress-subjects`: a generated 16×8 analytic Room Feature grid and 128 runtime-created
  non-stackable Inventory Instances. The grid lies to the right of the guide; the HUD's ordinary
  story panel is hidden in this station so it cannot obscure picking. Each cell's Interaction
  reports its exact `cell-NNN` identity and opens real Inventory. Restart restores the warning
  Choice and clears generated Instances; selecting the workload again reproduces the authored grid.
- `stress-owners`: 32 Flow-owned 60-second detached waits, eight Scene-owned layered Layouts and
  eight Scene-owned finite SFX one-shots. Continue promptly to cancel the Scene owner or Restart.
  `stress-owners-ui` protects warning-before-work and mounted Layout retirement, **not** backend
  sound, all detached-operation races or perceptual acceptance.
- `stress-images`: three original 2048×2048 RGBA grids, 16 MiB decoded each before mips, about
  76 KiB compressed each. Regenerate with `python3 tools/feature-lab/generate-stress-images.py`.
  These synthetic originals require no third-party license. Export a copy with a disclosed
  [Asset Memory Policy](../../../docs/assets/ASSET_MEMORY_PROFILES.md): Warm CPU/GPU below one
  image, adequate temporary decode admission, and recorded target/total ceilings/device. Demand
  may exceed ceilings while pinned; no FPS, forced miss or rejection is promised. Actual player
  loading/profiler evidence remains manual.
- Extreme viewport/scale mounts the existing inherit/ignore samples. Use actual Settings and
  narrow/large/HiDPI output, then restore client preferences; gameplay Restart does not clear them.

The three `*-ui` launch witnesses keep the warning/brief and catalog reopening diagnostic-clean.
No headless result is host, pixel, shaping or listening certification; actual-host/perceptual
acceptance remains the catalog's manual workflow for #259. Maps remain owner-deferred.

### Interaction coverage policy

Canonical Lab configurations remain validation/diagnostic clean. Supported specificity, Guard
fallthrough, and fallback belong in green authored Tests; deliberately disjoint, statically
unreachable/dominated, or unconditional equal-tier/equal-priority configurations belong in focused
validation/native negative tests. Runtime-dependent ambiguity is not necessarily statically provable,
but error-emitting cases still need a negative executable seam: authored Test diagnostic expectations
do not convert runtime errors into success. Manual controls above remain manual for precisely that
limitation, not as a substitute for available authoritative automation.

The specificity sequence runs the ordinary Quick action between Probe activations, establishing a
distinct authoritative result before each check instead of inheriting a prior successful Probe value.
The equal-specificity rank check expects no Primary execution; `verbs-and-offers-rank-ui` additionally
proves that the lower-ranked non-primary Offer opens a real menu whose Probe action executes. Each
menu UI witness uses a fresh runtime, as do the other isolated interaction UI paths.

Interaction UI Tests use the built-in semantic Verb/slot selectors documented in
`editor/agent-kit/technical/LAYOUTS.md`; no menu position is contractual. Direct `run-interaction`
success proves complete-command behavior, not Offer discovery. Public semantics live in
`site/src/content/docs/docs/dev/guides/interactions.mdx` (and `editor/agent-kit/guides/interactions.md`), not this inventory.

Useful checks from the repository root:

```sh
node tools/feature-lab/validate.mjs --project tests/projects/feature-lab
pnpm -C editor noveltea -- --project ../tests/projects/feature-lab validate
pnpm -C editor project:compile -- --project tests/projects/feature-lab --output /tmp/feature-lab-compiled.json --json
build/cli/linux/noveltea --project tests/projects/feature-lab test run
build/cli/linux/noveltea --project tests/projects/feature-lab test run rooms-interactions-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run room-lifecycle-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run world-composition-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run rooms-interactions-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run dialogue-presentation-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run dialogue-presentation-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run conversation-paths-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run conversation-paths-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run character-studio-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run active-text-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run inventory-workbench-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run properties-and-traits-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run runtime-workshop-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run scene-director-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run background-stories-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run script-and-data-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run layout-counter-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run layout-counter-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run menus-and-input-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run hotspots-and-cursors-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run sound-desk-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run spatial-listening-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run presentation-effects-flow
build/cli/linux/noveltea --project tests/projects/feature-lab test run materials-engine2d-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run presentation-effects-ui
build/cli/linux/noveltea --project tests/projects/feature-lab test run sound-desk-ui
```

The bare `test run` command is the normal automation/acceptance entry point. It executes the complete
lowered authored suite through the shared native suite runner and returns nonzero when any executed
Test is `failed` or `error`; `blocked` Tests remain visible but do not by themselves fail the suite.
With `--json`, use `native.report.counts` and the ordered `native.report.entries` statuses as the
aggregate contract. Individual `test run <id>` commands remain useful for diagnosis and retain the
complete playback report for that Test.

Earlier full-suite runs encountered a native UI-worker SIGSEGV and a stalled invocation, including
on unchanged-baseline Project source. During #256 verification the worker instability recurred:
`verbs-and-offers-rank-ui` aborted once and later crashed alongside `verbs-and-offers-ambiguity-ui`.
No authored expectation failed in those runs; the workers failed to return a response. A targeted
rank recheck, an isolated unchanged-baseline 29-Test suite, and the final expanded 34-Test suite
passed. A later retained `verbs-and-offers-rank-ui` SIGSEGV was reproduced directly from its request
and localized to RmlUi data-event execution: selector playback submitted host actions inline, allowing
Layout reconciliation to remove the executing event controller. Playback now captures actions until
event/capability dispatch returns, matching SDL input ordering; a focused native lifetime regression
protects that boundary. A separate cold-daemon full-suite failure was not a native crash: LLDB
confirmed normal worker exit (status 0), but the complete report exceeded the former 1 MiB daemon
frame limit and its completion was lost. The transport now admits 16 MiB frames and converts
oversized completions into explicit caller failures instead of unexpected-worker-exit diagnostics.
These fixes diagnose the reproduced inner SIGSEGV and outer completion loss, not every historical
abort or stall. Continue retaining evidence for any recurrence rather than inferring a universal
worker-stability guarantee from green reruns. The native runner bounds each worker to
120 seconds and retains its request/response evidence directory plus `runner.log` when no valid
response is produced; use that path rather than weakening authored expectations. The separately
reported editor decoder recovery failure is now protected by passing invalid-string preservation and
missing/non-string rejection tests.

Standalone release certification copies this Project to an isolated temporary workspace, runs the
bare suite from a cold cache, verifies the aggregate result, then runs a targeted Test from the shared
cache. Manual Feature Lab inspection remains complementary for visual/audio quality; it is not needed
to infer whether the authored automation suite passed.

The same release certification also uses this Project as the resident-authoring performance reference.
After resident admission it changes one existing Room record seven times and validates after each edit;
the final scheduler architecture must stay at or below 75 ms median and 100 ms p95 on the documented
development benchmark path. The gate also verifies useful-work counters so the timing cannot hide a
whole-Project semantic rebuild. Larger scaling coverage is generated from a temporary synthetic Project
rather than adding benchmark-only gameplay content to Feature Lab.
