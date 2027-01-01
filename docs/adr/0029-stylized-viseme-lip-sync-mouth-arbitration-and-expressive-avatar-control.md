# Stylized Viseme Lip-Sync, Mouth Arbitration, and Expressive Avatar Control

Status: proposed. Implemented in #1065 to #1074. Acceptance waits on the two open performance
gates in #1075: matched 2D frame time and high-morph frame time on a hardware GPU. This records
the design for stylized 3D/VRM speech lip-sync, categorical mouth-channel arbitration,
morph-target headroom, Twink-backed facial smoothing, and gaze/blink ergonomics, building on [ADR
0017](0017-humanoid-characters-vrm-vrma-mtoon.md) and [ADR
0028](0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md).

Real VRoid and VRM 1.0 avatars frequently ship with more than 64 blendshapes per mesh, require
stylized viseme articulation across multiple languages without shipping ML runtimes to players,
and often bake eyes and mouth into a single whole-face expression morph (such as `Fcl_ALL_Joy` or
`face_happy`) that collides with speech or over-drives shared targets past `1.0` when composed
naively.

## Morph-target headroom and host-prepared per-vertex mouth masks

- **Bounded per-mesh and per-model budgets:** Raise `model_limits::morph_targets` from `64` to
  `256` **per mesh** and `model_limits::sparse_morph_deltas` from `1,048,576` to `4,194,304`
  **per model**. Keep `PreparedModel` sparse and CPU-blended with zero shader-variant overhead,
  skipping morph scratch work when `mesh.morph_targets.empty()` so models without morphs incur zero
  additional memory or per-frame cost.
- **Host-prepared per-vertex `mouth_mask` & morph-cache separation:** Because real VRM avatars
  commonly pack upper-face and mouth deltas into one target, host preparation
  (`tools/project_authoring/model_preparation.cpp`) derives an optional sparse per-vertex
  `mouth_mask` (`uint8_t`, 1 byte/vertex on morphed primitives only; zero bytes on unmorphed
  primitives) from the union of vertices displaced by the model's VRM vowel, mouth, jaw, and
  viseme morphs—explicitly excluding or downweighting strongly blink-influenced vertices before
  applying 1-ring mesh feathering so shared eye-adjacent vertices (observed on real VRM exports)
  are never contaminated. Bump `PreparedModel`'s internal binary layout discriminator
  (`NVR2 → NVR3`) atomically while keeping compatibility version `1` under
  `SCHEMA_VERSION_POLICY.md`. During CPU morph blending, separate masked Expression morph
  contributions from unmasked Speech/Blink contributions so Expression deltas attenuate by
  `1 - mouthOverride * (mouth_mask[v] / 255)` while Speech/Blink apply unattenuated, and include
  the active mask attenuation factor and split weights in `RenderHost`'s morph buffer cache key so
  cached dynamic vertex buffers never go stale. Upper-face eyes and brows stay at 100% even on
  whole-face morphs while unattenuated joint-envelope bounds remain conservatively valid.
  Character Profiles can still supply explicit `mouthMorphs` overrides or disable auto-masking on
  bespoke rigs.

## Canonical 15-viseme Speech Layer inside the shared Speech Sidecar

Extend [ADR 0028](0028-voice-playback-prepared-speech-tracks-and-dialogue-reveal-authority.md)'s
recording-owned Speech Sidecar (`speech/<physical-audio-asset-id>.json` and prepared binary
`assets/.prepared-audio/<physical-audio-asset-id>/speech.ntsp`) with one optional, recording-scoped
**Viseme Track** section using the canonical 15-viseme vocabulary (`sil`, `PP`, `FF`, `TH`, `DD`,
`kk`, `CH`, `SS`, `nn`, `RR`, `aa`, `E`, `ih`, `oh`, `ou`) on the shared absolute integer-millisecond
recording timeline.

- **Recording-scoped validity & sidecar preservation:** A Viseme Track validates strictly against
  the concrete recording's source content fingerprint and duration, never against Dialogue prose or
  text locale. Generating, editing, or importing a Viseme Track preserves all existing
  `revealTimingTracks` entries in the same sidecar (including independently stale ones). Stale
  authored Viseme Tracks stay editable for repair and are omitted from `.ntsp` with diagnostics;
  malformed JSON or `.ntsp` fails closed.
- **Exact sparse track format and bounds:** Source JSON stores monotonic integer `timeMs`, float
  weights in `[0, 1]`, and optional `locked` flags (bounded to at most `32,768` keyframes per track
  and `15` channels per keyframe). `.ntsp` stores monotonic `uint32` timestamps and sparse
  `(uint8 visemeId, uint8 weight)` pairs using nearest rounding (`round(w * 255)`), validated
  fail-closed for ordering, duplicate timestamps, enum bounds (`0..14`), offsets/lengths, and
  recording duration. Absent channels evaluate to `0`; adjacent keyframes interpolate linearly
  across the union of their active visemes; identical consecutive keyframes form holds; timestamps
  before the first keyframe or after the last evaluate to `0` (`sil`).
- **Swappable ML-free host generator seam:** Keep players 100% ML-free. Ship a narrow host-only
  `PCM → VisemeTrack` interface backed by a deterministic zero-AI C++ MFCC/acoustic default
  (silence gating, sibilance detection, plosive onset dips, vowel formant/MFCC classification,
  hysteresis pruning, and locked-keyframe preservation on partial regeneration), alongside manual
  waveform keyframe editing, live Character audition in the Audio Asset Editor (reusing the shared
  waveform component and `FocusedPreviewPresenter` without overhauling the Dialogue Editor UI), and
  canonical graphics-free CLI import/export/generate/validate.

## Voice selection, occurrence lifecycle, and four-tier projection

- **Eligible Voice selection & per-occurrence RMS:** Any active, non-stopping, unpaused
  `AudioPurpose::Voice` with `speechSync: true` attributed to `CharacterId` qualifies—covering
  Dialogue Voice Cues, Scene Audio Cues, and Lua `noveltea.audio.play` (`purpose = "voice"`,
  `speaker`). `speechSync: false` barks are excluded. When multiple eligible Voices play
  simultaneously for the same speaker, selection follows **actual playback-start ordering**
  (a monotonic `start_sequence` assigned in `RuntimeAudioAdapter` when playback actually begins
  and preserved across seeks and `textLocale` replacements, rather than `AudioOperationId` which
  is allocated before synchronized Dialogue Voice queueing). Dialogue Stage Slots honor
  `speakerSync`; multiple Scene/Room occurrences of the same `CharacterId` share the selected
  occurrence. `VoicePlayheadSample` exposes per-occurrence `rms` directly so `loudnessEmphasis`
  never bleeds across simultaneous recordings.
- **Sync modes & lifecycle (reconciled with ADR 0028):**
  - `auto`: eligible unpaused Voice (Viseme Track → else per-occurrence RMS) → else `textActivity`.
  - `voice`: eligible unpaused Voice only (`0` when absent).
  - `text`: ignores Voice/Viseme Tracks (`textActivity` only).
  - `always`: legacy line-long `actor.speaking`.
  - Temporary playhead timestamp unavailability (for example during a pending seek or missing
    backend position) keeps the occurrence eligible with its `start_sequence` and falls back
    cleanly to that exact occurrence's per-occurrence `rms` without switching to another Voice or
    dropping to text; backward seeks sample the new timestamp directly; `textLocale` recording
    swaps re-resolve `.ntsp`; interruption or EOF ends track sampling and lets `speakingPresence`
    release smoothly; gameplay pause freezes Character mouth animation even when a Voice uses
    `pausePolicy: unscaled` (matching `CHARACTER.md`).
  - **Load, Rollback, Semantic Skip, and unmount** do not restore audio decoder timestamps (per
    ADR 0028); they reset live mouth animation and `speakingPresence` immediately to neutral (`0`).
    Only explicit **deterministic scrub / Audio Asset audition** (opt-in audition mode on
    `FocusedPreviewPresenter`, keeping ordinary static previews neutral) samples a Viseme Track
    directly at `sampleTimeMs` using a deterministic RMS factor.
- **Four-tier rig projection & per-viseme fallback:** Project sampled 15-viseme weights in
  `CharacterModelSpeaking` through four automatic tiers (also supporting non-VRM `.glb` Characters
  using raw viseme morphs when `NOVELTEA_ENABLE_MODEL_VRM=OFF`):
  1. Explicit per-Profile 15-viseme map (raw morphs, custom VRM expressions, or weighted recipes).
  2. Auto-detected standard VRChat/Oculus 15-viseme or ARKit mouth blendshape recipes.
  3. Automatic VRM 1.0 five-vowel fallback—also applied **per unmapped viseme** on partially mapped
     rigs—using a fixed deterministic table (`aa→aa:1`, `E→ee:1`, `ih→ih:1`, `oh→oh:1`, `ou→ou:1`,
     `PP→closure(0)`, `FF→ih:0.25,ou:0.15`, `TH→ih:0.30,aa:0.15`, `DD→ih:0.30,aa:0.20`,
     `kk→aa:0.25,ih:0.20`, `CH→ou:0.35,ih:0.25`, `SS→ih:0.40,ee:0.20`, `nn→ih:0.25,aa:0.15`,
     `RR→ou:0.35,ih:0.15`, `sil→0`).
  4. Existing RMS / text-activity fallback when no Viseme Track is present or during unvoiced text.

## Categorical mouth composition, forced `PP` closure, and `[0, 1]` VRM clamping

The 15-viseme Speech Layer is categorically distinct from Character Expressions and never allows a
Character Expression to lock or freeze speech:

- **Open-viseme normalization & post-smoothing `PP` closure:** Clamp each sampled viseme to
  `[0, 1]`. If the sum of active *open* visemes (all channels except `sil` and `PP`) exceeds `1.0`,
  normalize them proportionally so simultaneous open shapes never double-open the jaw. Pass live
  open visemes through an asymmetric Twink `SmoothDamp` (**`15 ms` fast attack/closing**, **`30 ms`
  release**, `0` = raw) and apply optional clamped per-occurrence RMS loudness emphasis
  (`loudnessEmphasis`, default `0.35`, `0` disables) strictly to open visemes. Then enforce the
  sampled forced-closure constraint `closure = clamp(PP, 0, 1)` **after** smoothing and loudness
  modulation—multiplying every open viseme (and Expression mouth deltas under `mouthPolicy: blend`)
  by `(1 - closure)` and driving any bound `PP` lip-press target by `closure`—so a full `PP`
  produces exact zero residual opening regardless of filter history.
- **`speakingPresence` & Character Expression `mouthPolicy`:** Drive `speakingPresence` with an
  asymmetric Twink `SmoothDamp` (**`35 ms` onset** on non-`sil` speech, **`150 ms` release
  hangover** on `sil`/silence) so resting Expression mouths return smoothly between phrases.
  Character Expression model overrides support `mouthPolicy: override` (default — smoothly attenuates
  Expression mouth vertices/morphs by `max(speakingPresence, closure)` regardless of raw VRM
  `overrideMouth: block`, so forced `PP` closure overrides even an incomplete `35 ms` onset
  envelope on `sil → PP → aa`) and `mouthPolicy: blend` (retains subtle Expression mouth deltas
  underneath visemes while still multiplying them by `(1 - closure)` on `PP` closures). Raw
  non-Character `Model` occurrences retain strict VRM 1.0 `overrideMouth` semantics per ADR 0017.
- **Stage 5 composition order, `[0, 1]` VRM clamping & `blinkPolicy`:** Compose Stage 5 visual
  morphs in deterministic order: (1) Character Expression morphs attenuated by `mouthOverride` /
  `mouth_mask`, (2) Speech Mouth Layer visemes, (3) automatic blink, (4) clamp accumulated VRM
  expression, viseme, and blink channels to `[0.0, 1.0]` (retaining `[-4.0, 4.0]` only for explicit
  non-VRM raw morph channels), and (5) explicit `Stage Controller` `set_morph_weight` overrides on
  top. Add optional `blinkPolicy` (`inherit` | `block` | `allow`) on Character Expressions and
  non-blocking over-drive warnings in the Character Editor.

## Disposable Twink smoothing, gaze weights, eye offsets, and blink triggers

- **Twink smoothing & precedence:** Replace linear expression fades in `stage_world_realizer.cpp`
  and hand-rolled `-expm1` gaze/IK damping in `stage_presentation.cpp` with strictly `Disposable`
  `twink::SmoothDamp` and `twink::EasingPreset`, plus opt-in `spring` mode on `model-3d` Profile
  `expressionSmoothing` (default critically-damped `120 ms`). Lock exact precedence:
  `per-cue fadeInMs/fadeOutMs/easing` > explicit `Expression.fadeMs` > `Profile.expressionSmoothing`
  > instant (`0`). Preserve the distinction between omitted `fadeMs` (inherit Profile smoothing)
  and explicit `fadeMs: 0` (instant cut overriding Profile smoothing) in sparse YAML serialization
  instead of stripping `fadeMs: 0` as a default. Smooth morphs, VRM expression weights, and
  compatible material overrides together (facial clips remain on Model clip layer fades), evaluate
  `isBinary` (`>= 0.5`) **after** smoothing, and apply the incoming Expression's
  `mouthPolicy`/`blinkPolicy` cleanly during transitions. Damp quaternion gaze/IK rotations via
  hemisphere-aligned 4D `twink::SmoothDamp` with renormalization for guaranteed shortest-path
  continuity across 180° flips. Passive Save leaves live velocity untouched; Load, Rollback,
  Semantic Skip, and static scrub settle with zero residual velocity.
- **Customizable gaze weights & eye-only offsets:** Expose optional sparse `headWeight` (`1.0`),
  `neckWeight` (`0.35`), `chestWeight` (`0.35`), and additive `eyeOffsetDeg` (`{ yaw, pitch }`
  clamped to `[-60, 60]` before VRM `RangeMap` limits) on `ModelGazeIntent`, Profile gaze defaults,
  and `Stage Controller` `set-gaze`, keeping `sc2:` bit-identical when omitted. When `target: none`
  carries `eyeOffsetDeg`, apply it additively over active VRMA `lookAt` if present (or neutral if
  absent).
- **Frame-rate-independent `blinkOnGazeShift` & `node:trigger_blink()`:** Add opt-in
  `blinkOnGazeShift` (`false` default, `gazeShiftThresholdDeg` default `20°`, `gazeShiftCooldownMs`
  default `400 ms`) measuring angular delta in head-rest space between the last settled/blinked
  authoritative direction and the current desired direction (including `eyeOffsetDeg` shifts), with
  cooldown on the Stage clock domain and reset on Load/Rollback/Skip/scrub. Ship `natural`, `alert`,
  and `nervous` blink cadence presets as Editor quick-fills into standard `random-range` timing.
  Expose strictly `Disposable` `node:trigger_blink()` on `Stage Controller` accepting either a
  lowered Character root node or its unique cast-anchor Stage Node across both `layered-2d` and
  `model-3d` (routing to the shared `CharacterBlinkSchedule`; clean no-op if already blinking;
  typed error/false if no blink is configured; honors `blinkPolicy`/`overrideBlink`; resets wait
  timer). General `desired_mounts` `Stage.cast` lowering for modal `Stage Activity` Stages stays
  outside this ADR.

These choices preserve six-axis invariance, module boundaries, `-fno-exceptions -fno-rtti`,
`model-3d-vrm` reachable-feature gating, and zero overhead on ordinary 2D Projects.
