# Character Component

## Contract

A `CharacterDefinition` is immutable runtime content describing authored identity, dialogue presentation, Presentation Profiles, profile-specific Poses, semantic Expressions, optional Appearances, profile-local animation clips, semantic Gestures, reconstructible idle/automatic-animation definitions, default visual selections, owner-local Inventory declarations, and an initial world declaration. The declaration is `Unplaced` or a validated `RoomLocation { RoomId }`, plus enabled and visible defaults. It never contains current on-screen state, presentation placement, renderer resources, or backend animation phase.

Character is a Property-bearing definition kind and may declare an ordered set of owner-local typed Properties directly on the Character authoring record. Those Properties belong to the exact Character identity, carry their own type/nullability/enum contract plus concrete authored Value, and do not require a project-wide identity Property declaration. The same Property key may therefore use an unrelated schema on another Character. Characters may also attach compatible Traits; Trait-backed schema comes directly from the self-contained Trait Property contract and compiles as an exact-owner Character Property declaration. Poses, expressions, dialogue style, and other structural fields never merge through Traits. Editor categories and tags are unrelated to Trait attachment.

A declared Character authoring record may attach one same-kind Archetype. Archetype chains contribute immutable Character configuration, Trait attachments, and Property assignments, while `initialWorldState` remains local to the declared Character and is never inherited. The editor resolves effective configuration for editing and preview, and the compiler flattens it into the single `CharacterDefinition`; no Archetype identity or mutable state reaches runtime.

## Identity and references

`CharacterId`, Presentation Profile IDs, profile-local Pose and animation-clip IDs, layer IDs, Expression IDs, Appearance IDs, Gesture/cue/event IDs, and idle IDs are stable lowercase kebab-case IDs. Character references are typed by their field. Scene actor cues address scene-local `ActorSlotId` values; each slot references one `CharacterId`, allowing the same semantic Character to have multiple simultaneous visual occurrences with independent Profile/Pose/Expression/Appearance/placement state. Stage cast entries and scoped presentation actors likewise have occurrence identity separate from semantic Character identity. Dialogue speaker fields reference `CharacterId` directly and do not duplicate gameplay state.

## Authoring, compiled, and state disposition

- **Authoring:** a collection-specific Character record with label/notes as editor metadata, explicit runtime-visible identity/dialogue fields, one or more Presentation Profiles, profile layer declarations, profile-local Poses and animation clips, semantic Expressions, optional Appearances, semantic Gestures and restricted cue events, idle/automatic-animation definitions, Trait attachments, and ordered owner-local typed Properties with concrete Values.
- **Compiled:** `CharacterDefinition`, retained Trait attachments, owner-local Inventory declarations, validated Profile/Pose/layer/Expression/Appearance/animation/Gesture/idle/resource and initial Room references, authored Property assignments, and exact-owner Property declarations keyed by Character identity plus Property ID.
- **Mutable:** each desired actor occurrence stores its stable presentation key, semantic Character ID, selected Profile, Pose, Expression, optional Appearance and idle ID, logical placement, visibility, completed-presentation state, and whether that occurrence is currently speaking. Character property overrides remain semantic gameplay state in `SessionState` by `(PropertyOwnerRef, PropertyId)` and are not copied per visual occurrence. Animation frame/loop phase and an in-flight Gesture are not durable Character state.
- **Tooling only:** preview Profile/Pose/Expression/Appearance selection, preview background, graph/selection state, categories, tags, colors, and sort keys.

## Runtime rules

Actor cues change desired actor-occurrence state; they do not mutate `CharacterDefinition` or Character gameplay state. An omitted Profile, Pose, Expression, or Appearance selection preserves the current compatible desired value for an existing occurrence; changing Profile falls back to that Profile's default Pose when no Pose is supplied. An explicit Appearance action may clear Appearance. New occurrences start from Character defaults.

Each occurrence has one selected Expression and an intensity, `weight`, in `[0, 1]` that defaults to `1`. It is accepted beside the Expression selection in Dialogue `speaker-expression` cues, Stage Slot initial states and `stage` mutations, Dialogue Character Media, Scene Actor cues including transition-group children, and the `weight` option of Lua `noveltea.presentation.set_actor`. Full intensity is omitted from YAML, compiled programs and saves.

- Selecting an Expression without `weight` resets the intensity to `1`, even when the Expression ID is unchanged.
- Omitting both keeps both. `weight` alone changes the intensity of the current Expression.
- Replacing the Character starts from its default Expression at full intensity. `speakerSync` and off-screen speakers behave as they do without a weight.

Beneath the selected Expression lies the Character's default Expression, and beneath the default Expression lies the Pose. Intensity blends from that underlying presentation to the selected one, so `0` shows only what lies beneath. An Expression with no contribution to the active Profile still falls back to the default Expression at full strength.

- **Layered-2D** overrides are discrete. They apply at `0.5` or above, and the underlying overrides apply below it.
- **Model** morphs, VRM expression weights and the facial clip blend continuously. A VRM `isBinary` expression still switches at `0.5`, after VRM override attenuation. The Expression layer holds one clip, so a selected clip replaces the default Expression's clip at any intensity above `0`. Changing only the intensity keeps the clip's phase.
- **Material Applications** on a Model interpolate float, vector and color literals that both sides supply for the same Material. Material identity, textures and every other parameter switch at `0.5`.

Direct Model playback `set-expression` weights are independent and are never scaled by this intensity.

Each layered-2D Presentation Profile declares an ordered list of named layers and an optional semantic role for each layer. A Pose supplies the Profile's base composition for those layers: Visual/Material, transform, anchor, scale, and visibility. An Expression supplies sparse per-Profile layer overrides. If the selected Expression has no override set for the active Profile, resolution deliberately falls back to the Character's default Expression for that Profile. Appearance is an independent optional axis whose sparse per-Profile layer overrides are applied after Expression overrides; omitted layer fields leave the previously resolved layer field unchanged. The renderer consumes the resulting ordered layer vector directly, so trivial one-layer and arbitrary multi-layer Profiles use the same path. Material occurrence addressing uses stable layer IDs rather than hard-coded pose/expression sublayers.

Presentation projection resolves the selected Profile/Pose/Expression/Appearance composition and selected idle definition into the immutable runtime snapshot. The world backend realizes `bob`, `sway`, and `pulse` loops against the selected gameplay or unscaled-presentation clock. Save state stores only admitted logical desired state: Profile, Pose, Expression, optional Appearance, optional idle, logical placement, visibility, and occurrence identity/ownership. Layer resources are reconstructed from immutable Character content after load. Loop epoch, phase, resolved renderer resources, transitions, and tween internals are excluded, so a fresh backend restarts reconstructible loops at phase zero.

### Visual layers

Pose layers and sparse Expression, Appearance, and CharacterAnimationClip overrides select a nullable
canonical `visual`: an Image Asset or an Animation reference with optional named motion selection.
Omitting a sparse override inherits the underlying Visual; explicit null clears it. Replaced `sprite`
fields are rejected. Animation uses its logical canvas for placement, regardless of frame dimensions.
The editor's Visual selector offers images, Animation defaults, and named motions.

Underlying animated layers loop on the gameplay clock with independent backend-local epochs keyed by
actor occurrence and stable layer ID. Unrelated publications and focused prepared-publication swaps
retain compatible phase; replacement/reset/load starts fresh. Profile/Pose/Expression/Appearance remain
the semantic selectors: no durable generic Character motion/phase is added.

CharacterAnimationClip remains finite multi-layer choreography. A frame that explicitly selects a
Visual samples that content from frame-local choreography time; a frame that omits Visual selection
keeps the independently advancing underlying layer. Automatic blink/speaking and coordinator-owned
Gestures retain their existing timing, cues, completion, and checkpoint contracts. Mandatory readiness
includes all selected layer frames and clip overrides before publication.

### Animation clips and automatic behavior

Animation clips are Profile-local, named finite frame sequences. A frame has a positive duration and sparse layer overrides for Visual, Material, offset, scale, anchor, and visibility. A clip may affect one layer or several layers; it does not introduce an animation graph, state machine, skeletal rig, or renderer-owned semantic state. Any layer/field omitted by a frame continues to use the underlying resolved Pose/Expression/Appearance composition.

Profiles may configure automatic `blink` and `speaking` behavior. Each names an animation clip and a semantic layer role. Blink declares the interval before the finite blink clip is replayed. Speaking selects the loop from the speaker-attributed disposable Speech Signal: `auto` (eligible Voice first, otherwise live text), `voice`, or `text`. The explicit `always` mode retains semantic `actor.speaking` behavior. Speaking takes precedence over blink; switching tracks does not change Character or Stage occurrence identity. Signal-driven speaking holds its phase during gameplay pause, including clips authored on an unscaled clock. Reset/load/reconstruction clears disposable speech state, and static focused rendering samples no live speech. See [ADR 0012](../adr/0012-audio-dsp-looping-and-speech-reactivity.md) for source precedence and reset policy.

The backend-neutral automatic-motion foundation in `character_automatic_motion.hpp` provides
occurrence-local fixed-interval and random-range blink schedules, deterministic double blinks,
manual blink triggers (resetting the waiting timer cleanly and treating an active blink as a
no-op), blink morph composition, and speech-driven morph envelopes and clip gating. The evaluator owns
only disposable state and shares the speech envelope implementation with reactive drivers. The
caller supplies the occurrence seed, clock delta, and reset signal; no gameplay RNG or
saved state is consumed. Layered 2D Canvas Character sprites sample this schedule after picking,
with a shared deterministic seed for the layers of each actor occurrence. The schedule continues
under the higher-priority speaking clip; restore and static focused rendering clear the blink
sample without remounting the occurrence. Model Characters use the same schedule after picking.
Stage Controller node handles expose disposable `node:trigger_blink()`, accepting either a lowered
Character root Stage Node or its unique cast-anchor Stage Node across both `layered-2d` and
`model-3d` Characters (in Ambient Controllers and modal Stage Activities) without mutating
`SessionState`, Save, or Replay.

The layered Profile's sparse `kind` defaults to `layered-2d`. Its blink contract defaults to
`mode: interval` (a positive `intervalMs`); `random-range` instead requires `minIntervalMs` and
`maxIntervalMs` in the inclusive range 100–60000, with an optional `doubleBlinkChance` in [0, 1].
Explicit default discriminants and zero double-blink chance do not alter the save contract.

### Model Profiles

The Character authoring and compiled contracts admit a strict `model-3d` Profile alternative.
It selects a Model Asset, optionally a scene and roots, local alignment transform, named
node-subtree layer masks, shadow flags, and unified per-slot Material Applications.
Poses select Model clips, loop policy, rate, sparse node transforms, morph weights and fades.
Expressions and Appearances contribute their Profile-specific morphs and Material Applications;
Expressions may also select a facial clip and layer mask, while Appearances may override node
visibility. Gestures select Model clips with optional masks and fade durations. Existing idle
definitions retain their Stage-node motion and may additionally map to Model clips per Profile.
Model automatic blink and speaking each select morph weights, a Model clip, or the opt-in
VRM preset (`vrm: true`). VRM blink uses `blink` or both `blinkLeft` and `blinkRight`;
speaking drives `aa` directly from Speech Signal intensity whenever no Viseme Track plays. Model `speaking` also accepts
optional explicit 15-viseme rig bindings (`visemes`, keyed by the canonical 15 visemes with
`morphWeights` and/or `expressionWeights` recipes—usable alongside another target or standalone
for non-VRM `.glb` rigs without requiring `model-3d-vrm`), optional `loudnessEmphasis` (finite
`[0, 1]`, default `0.35`, `0` disables), and optional `visemeSmoothMs` (integer `[0, 500]`;
omitted uses the default asymmetric `15 ms`/`30 ms` smoothing and explicit `0` disables smoothing
and is preserved in sparse YAML and `sc2:`). `model-3d` Profiles also accept editable
`mouthMorphs` (omitted uses automatic detection; explicit `[]` disables automatic seeding) and
`autoMouthMask` (default `true`, opt-out for bespoke rigs). Model inspection and the Character
Editor auto-detect standard VRChat (`vrc.v_*`), Oculus (`viseme_*`), and ARKit mouth blendshape
recipes, and auto-seed `mouthMorphs` from bound visemes, VRM five-vowel expression binds, and
VRoid/ARKit mouth naming hints (`Fcl_MTH_*`, `mouth*`, `jaw*`, excluding blink hints). The runtime
detects the same names, so these fields only need values where detection is wrong.
[Speech on Model Characters](#speech-on-model-characters) describes playback.
Model `blink` also accepts opt-in
`blinkOnGazeShift` (default `false`), `gazeShiftThresholdDeg` (default `20`), and
`gazeShiftCooldownMs` (default `400`), comparing head-rest-space angular delta against the last
settled or blinked authoritative gaze direction (including `eyeOffsetDeg`), with cooldown on the
Stage gameplay clock and reset on Load, Rollback, Semantic Skip, and static scrub. The Character
Editor also provides quick-fill blink cadence presets (`natural`, `alert`, `nervous`) that
populate standard `random-range` timing fields without adding runtime schema variants.
Character Expressions can specify `expressionWeights` using admitted VRM expression names and
weights in `[0, 1]`, optional sparse `blinkPolicy` (`inherit` default, `block`, or
`allow`), and optional sparse `mouthPolicy` (`override` default or `blend`; Character Expressions
never accept `block` or `lock` so speech cannot be frozen). `block` suppresses both automatic and triggered blinks even when the underlying VRM
expression sets `overrideBlink: none`; `allow` permits blinks even when the VRM expression sets
`overrideBlink: block`; `inherit` preserves VRM `overrideBlink` semantics. Default `inherit` and
`override` are omitted in sparse YAML and Save Contract hashes. The Character Editor surfaces a
non-blocking warning when a single custom Expression sums conflicting presets past `1.0` or drives
a shared morph target past `1.0`.
Named layer masks on VRM Models also accept canonical humanoid bone names. Pose, Idle,
Expression and Gesture clip selections can pair `clip` with a Model Asset `clipAsset` reference
to a compatible VRMA library. External library identity is retained independently of the clip
name, and the selected Character playback and eligible Gesture libraries are resident before
the occurrence is published.

Profiles may configure `gaze`, `ik` (at most four chains), `springWind` (a finite
world-space three-vector), and optional `expressionSmoothing` (default critically-damped
`smooth-damp` at `120 ms`, `0` = instant, or opt-in `spring` mode with bounded `stiffness` in
`[1, 2000]` and `dampingRatio` in `[0.1, 2.0]`). On `model-3d` Expression overrides, `fadeMs` is
genuinely optional and preserved in sparse YAML and `sc2:` Save Contract projections: omitting
`fadeMs` inherits `Profile.expressionSmoothing`, explicit `fadeMs: 0` cuts instantaneously
(overriding Profile smoothing), and explicit positive `fadeMs` runs a Twink-eased timed fade.
Expression transitions follow exact precedence: per-cue `fadeInMs`/`fadeOutMs`/`easing` >
explicit `Expression.fadeMs` > `Profile.expressionSmoothing` > instant (`0`). Morphs, VRM
expression weights, and compatible numeric material parameter overrides smooth together while
facial clips remain on Model clip layer fades, and VRM `isBinary` (`>= 0.5`) evaluates after
smoothing. Gaze intents accept optional sparse `headWeight` (default `1.0`),
`neckWeight` (default `0.35`), and `chestWeight` (default `0.35`) in `[0, 1]` plus additive
`eyeOffsetDeg` (`{ yaw, pitch }` in `[-60, 60]` degrees, applied inside `vrm::evaluate_look_at()`
before asymmetric VRM `RangeMap` limits; when `target: none` supplies `eyeOffsetDeg`, it composes
additively over active VRMA `lookAt` or neutral). Default values are omitted in sparse YAML and
`sc2:` Save Contract projections. VRM rigs accept canonical limb names; a non-VRM Model can instead
declare `gazeBinding` (`head`, optional `neck` and `chest`) and explicit `start`, `mid`, `end`
IK node selectors. All bindings must resolve to writable nodes in the selected Model subtree.
Scene, Dialogue and Lua Model gaze/IK commands can address a unique Stage cast anchor. The
durable key is the generated Character occurrence, not the anchor or Character definition:
only its authoritative gaze/IK intents are saved; raw Model playback commands remain disallowed.
Clearing an intent returns to the authored Profile default. Pose/Idle clocks and automatic
blink/speech, smoothing, crossfades and spring simulation remain disposable.

The Character workbench uses native Model inspection to admit renderable assets and
animation-only clip libraries to their respective pickers. Gaze and IK are edited as
drafts and applied through authoring history; Stage Node target addresses use slash-
separated node paths with colon-separated Composition instance boundaries. The
native compiler remains authoritative for retargeting and occurrence binding validity.

The compiled validator checks selectors against the prepared Model catalog, and Model Profiles
require a World3D Stage. The feature graph includes their Model and Material dependencies, and every
Visual, Material, texture and Gesture audio that a layered-2D Profile can select.
Stage cast and direct desired actor lowering resolve the selected Model Profile into a
single Model-bearing occurrence with the Profile's local alignment, shadow flags and composed
slot applications. The semantic compositor reserves clip layers 1–4 for Pose, Idle, Expression
and Gesture, interleaving the sparse static Pose, Expression and Appearance overrides before
Motion Tracks. Pose, Idle and Expression playback uses occurrence-local clocks reconstructed from
semantic selections rather than saved Model clip phases. Non-persisted clip ancestry cannot
drive joint-tracked gameplay regions. Model Gestures use a finite layer 4 sample and share the
layered Character cue-crossing path. Static Expression morphs, VRM expression weights, and
compatible numeric material overrides smooth via strictly disposable Twink primitives
(`SmoothDamp`, `EasingPreset`, or opt-in `Spring`) against the prior displayed Expression or the
underlying Pose/Idle channels (untouched on passive Save; settled with zero residual velocity on
Load, Rollback, Semantic Skip, and static scrub); procedural World idle motion uses local space.
Model blink and speech use the shared occurrence-local
evaluators after picking; their sparse TRS and morph writes are visual-only, after Motion Tracks,
in the order Expression, speech, blink, except that a speaking clip keeps the channels it writes. Morphs that any of them adds to end inside `[0, 1]`. An
explicit `set_morph_weight` from a Stage Controller replaces the result.

### Speech on Model Characters

`step_character_mouth` in `character_automatic_motion.hpp` owns the mouth of one occurrence, and
`character_viseme_rig.hpp` decides which morphs or VRM expressions show each viseme.
[ADR 0029](../adr/0029-stylized-viseme-lip-sync-mouth-arbitration-and-expressive-avatar-control.md)
has the reasons.

- **Voice:** the latest started eligible Voice of the speaker. Its Viseme Track is sampled at the
  recording position whatever the text locale is. While that position is unknown, or without a track,
  the RMS of that same Voice drives the fallback. A Dialogue Stage Slot without `speakerSync` stays
  silent.
- **Sync modes:** `auto` and `voice` can play a track. `text` and `always` never do.
- **Rig:** each viseme uses the first of the Profile's `visemes`, a detected VRChat, Oculus or ARKit
  shape, and a fixed mix of the five VRM vowels. The first two also work without VRM. A Profile with
  only `visemes` plays `aa` as its fallback.
- **Open shapes:** all visemes except `sil` and `PP` share a total of `1`. They are smoothed, then
  scaled by loudness around a neutral RMS of `0.125`.
- **`PP`:** closes the mouth after smoothing and loudness, so a full `PP` leaves no opening.
- **Expressions:** under `mouthPolicy: override` the Expression's mouth yields to the larger of
  `speakingPresence` (35 ms rise, 150 ms fall) and `PP`. Under `blend` it yields to `PP` only. Channels
  in `mouthMorphs` yield as a whole; every other channel yields through the Model's `mouth_mask`, which
  keeps the eyes. A Character ignores VRM `overrideMouth`; a plain `Model` follows it.
- **Lifecycle:** gameplay pause holds the mouth, even under an `unscaled` Voice. A stopped or finished
  Voice releases it smoothly. Load, Rollback, Semantic Skip and unmount return it to neutral at once.

For isolated static rendering, `noveltea render character <id> --output character.png`
accepts `--profile`, `--pose`, `--expression`, `--appearance`, and `--time-ms`.
Omitted selections use the Character/Profile defaults; the command projects a private
single-actor cast and frames its prepared Model without changing any authored records.
Speech and blink are neutral during static sampling. Standalone `render model` with an
explicit `--time-ms` samples the first admitted clip in the selected scene (or rest if
there are no clips); without that flag it renders rest. `render stage` samples its
authored playback choices.
The three render subjects accept `--gaze-target none|camera|world:x,y,z|node:path|anchor:id`
and `--vrma asset-id[:clip-name]`. A Stage with more than one Model or Model Character occurrence
requires `--target-node path`. Direct node paths use `/`; Composition instance paths use `::`
between instance and local node paths. Overrides affect only the chosen private occurrence.

### Gestures and synchronized cues

A Gesture is a Character-level semantic action with one optional mapping per Presentation Profile. Each mapping selects one Profile-local animation clip, so `desk-slam`, `point`, or similar actions keep one stable semantic Gesture ID even when different Profiles need different sprites or layer compositions. Starting a Gesture creates a typed finite `CharacterGestureOperation` targeted at one stable actor occurrence and bound to exact presentation revisions. During the operation the clip temporarily overrides admitted layers; completion returns immediately to the underlying desired Pose/Expression/Appearance without writing those semantic selections.

Gesture cues are deliberately restricted. A cue may be a typed presentation event or a semantic sound-effect request; it cannot execute Lua, mutate Properties, select dialogue branches, or otherwise call gameplay from the renderer. Cue IDs are tracked per finite Gesture operation and fire only when their authored timestamp is crossed. Cancellation, skipping, target replacement, or backend reconstruction discards un-crossed cues rather than replaying them. Audio cues are routed through the ordinary typed audio operation path as disposable sound effects owned by the initiating runtime scope. The Gesture timestamp synchronizes their onset, not their completion: they do not create a synchronized causal audio barrier. Presentation cues leave the backend as typed presentation facts for higher-level presentation integration.

Dialogue integration should therefore address semantic intent, not frames: Dialogue selects the speaking occurrence and/or requests a Gesture through the Character/Profile resolver. It never chooses a raw renderer frame or installs a callback in the world renderer.

## Implementation

```text
editor/src/shared/project-schema/authoring-characters.ts
editor/src/shared/project-schema/character-project.ts
editor/src/renderer/editors/characters/CharacterEditor.tsx
editor/src/renderer/project/character-operations.ts
editor/src/renderer/commands/builtin-commands.ts
tools/project_authoring/character_archetype_semantics.cpp
tools/project_authoring/native_authoring_shared.cpp
```

`character_archetype_semantics.cpp` checks Profile, Pose, layer, Expression and Gesture rules,
references to other records, and Archetype inheritance. It reports invalid working records without
saving them. `character-project.ts` builds focused preview data.

The authoring record keeps immutable Character identity, dialogue presentation, Presentation
Profiles, ordered layer declarations, profile-local Poses, semantic Expressions, optional Appearances,
idle definitions, defaults, owner-local Inventories, and the initial Room/Unplaced world Location. Preview selection belongs to editor tab state, not authored runtime content.
`CompiledProject` provides the immutable `CharacterDefinition`; `SessionState` owns persistent
`CharacterWorldState` plus desired Scene actors. Stage cast occurrences supply visual placement separately
from world Location, while Scene actor slots remain presentation-only. Scene execution produces the
typed Scene view.

### Presentation data

Character records live in `records/characters/<id>.yaml`. `characterDataSchema` in
`authoring-characters.ts` defines `record.data`. Its presentation parts are `displayName`, `dialogue`
styling, `defaults`, `profiles` (`layered-2d` or `model-3d`), `expressions`, `appearances`, `gestures`
and `idles`.

A Profile owns its ordered layer vocabulary, Poses, animation clips, and automatic blink/speaking
configuration. Each Pose has one composition record per layer. Expressions and Appearances contain sparse Profile-specific layer overrides. Expression
overrides are applied to the Pose base, then Appearance overrides are applied. Layer order comes from
the selected Pose/Profile composition and is preserved through preview, compiled content, runtime
projection, prefetch, transitions, and rendering.

`defaultCharacterData()` creates a trivial `stage` Profile with one semantic `body` layer, one
`default` Pose, no animation clips/automatic behaviors, one `neutral` Expression, no Appearance,
Gesture, or idle. This makes the simplest sprite
Character use exactly the same model as a multi-layer Character. A Character written by hand must still name
`defaults.profileId` and `defaults.expressionId`; validation does not fill in `stage` and `neutral`.

### Validation and editor behavior

Validation checks:

- schema shape and Trait attachment/property compatibility;
- at least one Presentation Profile, at least one Pose per Profile, and at least one Expression;
- unique Profile, Profile-layer, profile-local Pose, Expression, Appearance, and idle IDs;
- unique animation-clip, Gesture, Gesture-profile mapping, and cue IDs;
- complete Pose layer coverage of the owning Profile with no duplicate or unknown layer IDs;
- valid default Profile, default Pose per Profile, default Expression, and optional Appearance/idle selections;
- valid Expression and Appearance Profile/layer override references;
- valid sparse animation-frame layer/resource overrides and automatic behavior clip/semantic-role references;
- valid Gesture Profile/clip mappings, cue timestamps, and audio cue asset types;
- valid Visual/Animation/motion and Material references, including Image Asset suitability;
- whether the selected preview composition resolves useful visible layers.

The Character editor exposes dialogue display styling, default and preview selectors, Profile and
layer management, profile-local Poses and animation clips, automatic blink/speaking behavior,
Expression overrides, Appearance overrides, Gesture mappings/cues, idle-loop lists, Visual/Material
references, idle kind/amplitude/period/clock, per-layer transform data, preview
background, and validation diagnostics. Destructive edits repair affected defaults and strip stale
Profile/layer overrides rather than leaving dangling presentation references.

Edits use `character.replaceData`, which checks the shape of a complete replacement value before
patching `/characters/{characterId}/data`. Native validation checks its meaning. Creation, rename, duplicate, delete, and metadata operations preserve
typed references, undo/redo, and validation before publication. Trait attachments are ordinary typed
record data validated through the shared Trait/Property contract.

### Preview, export and runtime

`buildCharacterPreviewDocumentData()` emits the current `noveltea.character-preview` document with the
selected Profile/Pose/Expression/Appearance, Profile animation/automatic configuration, Gestures, and
its ordered resolved layer array, dialogue style, preview settings, and diagnostics. Its revision
includes every referenced Pose/Expression/Appearance/animation/Gesture-cue asset hash/path and
Material value plus referenced Animation content and frame Asset revisions so dependency changes invalidate preview output. Focused Room
preview transports the same resolved layered composition.

Characters are emitted in the compiled definition table and decoded into the native immutable model.
A Stage `cast` entry selects a Character, a Stage Node, optional Profile/Pose/Expression/Appearance/idle
overrides, a condition and visibility. Scene actor cues support the same visual
axes. Stage cast, Scene, persistent Character, and scoped actor occurrences all resolve through the same
typed actor target while retaining independent stable presentation identity and sharing the semantic
Character's gameplay state.

A layered-2D cast member stands with its feet at the anchor Node's transform origin and keeps its
artwork size. The anchor's `bounds` do not move or scale it, so give the anchor a
`transform.position`. An anchor with only `bounds` puts a Canvas Character at the Stage's top left,
usually out of view.

Conditional Stage cast appearances are independent of the Character's tracked Location. Moving a
Character to another Room or to Unplaced does not remove an otherwise admitted cast appearance;
the declaration's condition and visibility and the Character's enabled/visible state govern it.

## Non-goals

Live2D is not supported.
