# Skinned & Morphed 3D Models, Layered Animation Blending, and 3D Character Realization

Status: accepted (2026-12-14; specification: `Cruel/nt#806`; follows ADRs `0003`, `0004`, `0010`, `0012`, `0013`, and `0015`).

Certification: [Animated Models V2 ledger](../architecture/certifications/animated-models-certification.md)
(`#815`). Dedicated witnesses and matched 2D performance passed; Android is
waived and the pre-existing compiler-parity discrepancy remains tracked by #817.
This decision does not certify the physical-device V3 release matrix.

## Decision

Extend NovelTea's Prepared Model pipeline, `ShaderRole::Engine3D` vertex deformation and
shadow-caster seam, Ozz animation evaluator, and `Character Presentation Profile` architecture to
support glTF 2.0 skeletal skinning, morph targets, ordered layered animation blending with
`Disposable` crossfades, shared `nodeVisibility` overrides, unified `blink.mode` across 2D and 3D
Characters, and `model-3d` Character realization wired to the unified `Speech Signal`—uniformly
across Linux (`glsl-330`), Windows (`glsl-330`), macOS (`metal`), WebGL 2 (`essl-300`), Android
GLES 3.0 (`essl-300`), and future iOS (`metal`) without adding third-party runtime dependencies or
regressing 2D/unlit performance or unchanged `sc2:` Save Contract hashes:

1. **Cross-Platform GPU Skinning (`RGBA32F` Vertex Texture) + Pooled Dirty-Checked Sparse CPU Morphing:**
   - Expand `Engine3D`'s unified vertex layout atomically (sequenced after `#800`/`#801`) to 7
     attributes: `{ a_position(f3), a_normal(f3), a_tangent(f4), a_texcoord0(f2), a_color0(f4),
     a_indices(u8x4, normalized = true), a_weight(f4) }`. The shared skin helper decodes indices by multiplying by 255 and rounding, preserving floating-point shader inputs on WebGL2. Total attribute count is 7 (within
     WebGL 2 / GLES 3.0's 16-attribute guarantee). Unskinned `Model`s and primitive `Mesh`es supply
     default indices `{0, 0, 0, 0}` and weights `{1, 0, 0, 0}` targeting identity joint slot `0`, so
     built-in and custom `Engine3D` Materials require zero additional skinned shader variants.
   - **Skinning (GPU, up to 256 joints/skin, 64 skins/asset, 4 influences/vertex):** Host
     preparation validates and normalizes `JOINTS_0` + `WEIGHTS_0` (failing closed on secondary
     `JOINTS_1`/`WEIGHTS_1` weights `> 1e-4`, or pruning `<= 1e-4` tail weights with a diagnostic
     and renormalizing). At runtime, evaluated 3×4 joint matrices (`jointWorld * inverseBindMatrix`
     in model-root space) pack into a renderer-owned pooled per-frame `RGBA32F` vertex texture
     (`s_skinMatrices`, width `768` texels = 256 joints × 3 `vec4` texels per joint; scanline `y = 0`
     reserved as global identity; 1 scanline per unique active `(revision, occurrence, skin)` up to
     `min(256, caps->limits.maxTextureSize)` scanlines, ring-pooled across frames in flight and
     uploaded once pre-pass ahead of shadow and multi-camera passes). Register `a_indices`/`a_weight`,
     `s_skinMatrices` on `Engine3D` sampler stage `15` (free alongside ADR `0015`'s `0..14` stage
     layout, with `POINT` + `CLAMP` flags), and `u_skinParams` (`vec4(skinScanlineV, invWidth,
     hasSkin, 0.0)` where `skinScanlineV = (scanline + 0.5) / atlasHeight` for exact texel-center
     `POINT` sampling) in `material-contract-registry.json`, sampled with `highp`
     `texture2DLod(..., 0.0)` across `glsl-330`, `essl-300`, and `metal`. Require
     `BGFX_CAPS_VERTEX_TEXTURE` + `RGBA32F` vertex-texture capability and fail closed on capability
     or scanline-capacity exhaustion (preserving prior committed pixels and leases; no speculative
     CPU-skinning runtime fallback).
   - **Normal/tangent skinning & shadow parity:** Inside `noveltea_3d_world_vertex`, blend the 4
     weighted 3×4 joint matrices into `M_skin`, transform `a_position` by `M_skin`, transform
     `a_normal` by `sign(det(M_skin_3x3)) * cofactor(M_skin_3x3)` (matching ADR `0015`'s mirrored
     normal sign convention), guard singular/zero-scale bones (`dot(v, v) > 1e-12`) before
     normalization against `NaN`, transform `a_tangent.xyz` by `M_skin`'s upper 3×3, and
     re-orthogonalize against the skinned normal while preserving `a_tangent.w` handedness (noting
     that mirrored bone scale flips triangle winding and expects `doubleSided: true` where visible
     from the front). Invoke the same skinning helper inside `#801`'s built-in `OPAQUE` and `MASK`
     shadow-caster vertex programs so deformed meshes cast shadows through the same vertex math.
   - **Morph targets (Pooled Sparse CPU, morph-then-skin `skin(base + sum(w_i * delta_i))`):**
     Host preparation admits up to **64 morph targets per mesh** with optional `POSITION`, `NORMAL`,
     and `TANGENT` sparse deltas (`vertexIndex`, `deltaPos`, optional `deltaNormal`, optional
     `deltaTangent`, skipping deltas `<= 1e-6`; capped at `1,048,576` sparse delta entries per
     `Model Asset`). Runtime keeps one unified 7-attribute stream: when an occurrence's effective
     morph weights remain `0`, it binds the shared immutable static vertex buffer with zero dynamic
     buffer allocation (exposed via an observable renderer counter
     `dynamic_morph_vertex_buffer_allocations`). When morph weights become non-zero and change
     (dirty-checked), runtime accumulates active sparse deltas on CPU, re-orthonormalizes modified
     normals/tangents with `dot > 1e-12` guards, and uploads into a stable occurrence/primitive pooled
     `DynamicVertexBuffer` (distinct concurrent samples across `Transition Material` dual revisions,
     with immutable geometry identity and brief idle
     hysteresis so blinking/speech pauses do not thrash GPU buffer handles) consumed identically by
     main and shadow passes via `ModelDrawBuffers`.

2. **Per-Channel C++ Layered Blending Over Sparse Ozz Sampling, Native 1D Morph Tracks & `Disposable` Crossfades:**
   - **Keep Ozz sampling sparse and blend per channel in `noveltea_domain`:** Because
     `ozz::animation::BlendingJob::Layer::joint_weights` masks whole joints (`T+R+S` together)
     rather than sparse `(ModelNode, T | R | S)` channels and `model_ozz_evaluator` lives in
     `noveltea_model_ozz`/`noveltea_engine` outside `noveltea_domain`, retain
     `ozz::animation::SamplingJob` → sparse `ModelClipPose` in `model_ozz_evaluator` and perform
     deterministic 8-layer (`0..7`) per-`(ModelNode, T | R | S)` and per-morph-target blending
     (linear translation/scale/morph, shortest-arc quaternion SLERP, rest-relative additive deltas)
     in C++ inside `noveltea_domain`.
   - **Bounded layer concurrency & mid-crossfade semantics:** Reserve layer `0` (and legacy
     unlayered `play()`) for `#777`'s disjoint-channel concurrency (instant `replace`, or timed
     `fadeMs` per displaced writer), and restrict layers `1..7` to at most **1 active clip + 1
     `Disposable` outgoing crossfade clip** per layer. Each layer declares `mode: override |
     additive`, `weight` (`[0, 1]`), and optional node-subtree `mask`. An `override` layer modifies
     only the channels written by its active clip(s) (preserving sparse channel masks across
     layers). Replacing a clip on a layer accepts `fadeMs` (`[0, 10000]`, default `0`, linear
     `clamp(elapsed / fadeMs, 0, 1)`); interrupting an in-flight crossfade snapshots the
     instantaneous blended pose as the new `Disposable` outgoing source and crossfades to the new
     clip over the new `fadeMs` without unbounded clip stacks.
   - **Exact native sparse 1D scalar morph tracks:** Encode glTF clip `weights` channels inside
     `PreparedModel` (format version `1`, atomic cutover in `#809`) as host-validated sparse 1D
     scalar keyframe tracks keyed by node and target (`STEP`, `LINEAR`, `CUBICSPLINE`) evaluated natively in
     `noveltea_domain` with exact interpolation (exact `STEP` discontinuities and zero resampling
     error). Morph-only clips do not require `model-3d-ozz` (only clips containing Ozz TRS payloads
     derive `model-3d-ozz`; static and morph-only animated models require `model-3d`).
   - **Multi-mesh `morph` `Model Binding`s & shared `nodeVisibility`:** Add a `morph` `Model Binding`
     kind extracting names from `mesh.extras.targetNames` that fans out across all qualifying
     mesh-bearing nodes in the selected glTF scene/roots (so split head/eyelash/mouth meshes sharing
     `blink` or `aa` drive in lockstep), with `(mesh/node, ordinal)` pinned-`sourceRevision`
     selectors for unnamed or duplicate targets. Mesh-pinned bindings fan out to selected instances;
     node-pinned bindings address one node. Shared geometry never aliases independent node weights.
     `Motion Track`, `Composition Contract`
     (`model.morphWeight.<morphKey>`), Scene/Dialogue cues, and `Stage Controller` APIs all address
     logical string `morph` binding keys. Add shared sparse `nodeVisibility` overrides (hiding
     meshes on a `Model Node` and its subtree while preserving skeletal joint transform evaluation
     so hidden control/proxy nodes never break child or skin matrices).
   - **Pose composition stages & Save File Format V1:** Distinguish **animation layers (`0..7`)**
     from **pose composition stages** on raw `Model` occurrences:
     - *Stage 1:* glTF rest TRS & default morph weights.
     - *Stage 2:* Active durable `Model Clip` TRS & morph channels (layers `0..7` + `Disposable`
       crossfade blend).
     - *Stage 3:* Authored / desired `Model Node` TRS overrides, `morphWeights`, and `nodeVisibility`
       overrides.
     - *Stage 4:* Seekable `Motion Track` TRS & morph channels (`replace`, then `additive`).
     - *Stage 5 (Visual-only `Disposable` Model layer):* `Stage Controller` disposable Model
       overrides (`morphWeights`, `nodeVisibility`, transient `Model Node` overrides), Character
       automatic `blink`/`speaking` (morphs or clips), and post-picking `Reactive Driver`s.
     General morph weights clamp to finite `[-4.0, 4.0]`; automatic `blink`/`speaking` outputs clamp
     to `[0, 1]`. Persist durable layer state, active clips, `morphWeights`, and `nodeVisibility` in
     Save File Format V1 (`SavedModelPlayback`), keeping in-flight `fadeMs` crossfades strictly
     `Disposable` and omitting default/empty fields from `sc2:` Save Contract projections so
     model-free and rigid-only projects keep bit-identical `sc2:` hashes.

3. **Per-Target Joint-Envelope Dynamic Bounds, Authoritative Picking & Memoized Edit Raycasting:**
   - Explicit gameplay `Input Region`s tracking a joint (`InputRegion.model_node`, evaluated in
     `spatial_stage.cpp` / `stage_presentation.cpp`) use **authoritative pose composition stages
     1–4**—excluding `Disposable` crossfades, disposable Model overrides from `Stage Controller`s,
     and post-picking `Reactive Driver`s (while preserving ADR `0010` Stage-Node `Stage Controller`
     picking on Stage Nodes themselves). Imported skinned/morphed geometry remains excluded from
     implicit gameplay picking and `opaque_depth()` occlusion.
   - Host preparation precomputes for every influencing joint a **rest local AABB** in joint-local
     space plus compact **per-`(joint, morphTarget)` delta AABB envelopes**. Runtime computes
     dynamic world bounds in $O(\text{joints} + \text{activeMorphTargets})$ by expanding each joint
     AABB only for active non-zero morph weights and transforming by its evaluated skinning matrix
     (avoiding both 4× worst-case static bloat and per-frame CPU vertex skinning).
   - Edit-mode `ViewportEditOverlay` raycasting (compiled behind `NOVELTEA_ENABLE_EDITOR_VIEWPORT`,
     reading `PreparedModel` without linking `noveltea_engine` to preserve `noveltea_presentation_tests`
     linkage) broad-phases against the dynamic joint-envelope world AABB and **memoizes** Edit-only
     CPU-deformed `vec3` positions keyed by `(occurrenceId, poseRevision, morphWeightsHash,
     modelAssetRevision)` under the `262,144`-triangle cap so 60 Hz Editor WASM pointer hover does
     not re-skin every frame.

4. **Polymorphic `Character Presentation Profile` (`layered-2d` | `model-3d`), Shared `blink.mode` & `Speech Signal` Wiring:**
   - Extend `Character Presentation Profile` with `kind: layered-2d | model-3d` (omitted `kind`
     defaults to `layered-2d` in canonical sparse YAML and `sc2:` projections). Branch
     `RoomStageProjection` explicitly on Profile `kind`: `model-3d` lowers onto a single
     `Model`-bearing `Stage Node` in `World3D` **without** the 2D `scale.y *= -1` flip, failing
     closed on `2D Canvas` mounts, and registers its `Model Asset` and slot overrides in
     `FeatureContractGraph`.
   - Reuse `#795`/`#800`'s unified `MaterialApplication` slot overrides across `model-3d` Profile
     headers, Expressions, and Appearances (no parallel `materialOverrides` + `textureOverrides`
     split). Unify `Character.idles` with per-Profile overrides (matching `Expression`/`Appearance`/
     `Gesture` `profiles[]`).
   - **Deterministic `model-3d` Character layer slots, semantic stack & `CHARACTER.md` save parity:**
     - Reserve fixed semantic animation layers **`1..4`** on `model-3d` Character occurrences (each
       holding at most 1 active clip + 1 `Disposable` outgoing crossfade clip, avoiding layer `0`'s
       legacy disjoint-channel path): layer `1` = `Pose` clip, layer `2` = `Idle` clip, layer `3` =
       `Expression` facial clip, layer `4` = `Gesture` clip (`CharacterGestureOperation`).
     - Evaluate `model-3d` Character semantic axes as one ordered stack across Stages 2–3 ahead of
       Stage 4 (`Motion Track`) so static Pose/Expression/Appearance maps never overwrite higher
       clips:
       1. glTF rest TRS & default morph weights.
       2. `Pose` (layer `1` clip, then `Pose.nodeOverrides` TRS and `Pose.morphWeights`).
       3. `Idle` (layer `2` clip TRS & morphs).
       4. `Expression` (static `Expression.morphWeights`, then layer `3` `Expression.clip` — on
          shared morph targets `Expression.clip` overrides static `Expression.morphWeights`;
          `Expression.fadeMs` linearly interpolates `Expression.morphWeights` from the prior
          settled Expression weights and linearly crossfades `Expression.clip` as `Disposable`
          state, including fading an outgoing clip into the lower semantic sample when the new
          Expression has no clip). Pose clip removal likewise honors the incoming Pose fade.
       5. `Appearance` (`Appearance.morphWeights`, `Appearance.nodeVisibility`, and unified
          `MaterialApplication` overrides).
       6. `Gesture` (layer `4` finite clip TRS & morphs, overriding Pose/Idle/Expression/Appearance
          on written channels until completion or `Semantic Skip`).
       7. Stage 4 (`Motion Track` TRS & morphs) → Stage 5 (`Disposable` post-picking `Stage
          Controller` disposable Model overrides, `blink`, and `speaking`).
     - Honor `docs/engine/CHARACTER.md` persistence rules: save only semantic `Character` selections
       (`profile`, `pose`, `expression`, `appearance`, `idle`) in `SavedActorState`, keeping
       Character Pose/Idle loop phase and in-flight Gestures out of `SavedModelPlayback` (restarting
       loops at phase `0` on Load/`Rollback`) and forbidding `InputRegion.model_node` on
       non-persisted Character loop ancestry (`ModelPlaybackCatalog::blocked_tracking_nodes`).
   - **Shared `blink.mode` across `layered-2d` and `model-3d` (strictly `Disposable`):**
     - Add discriminated `mode: interval | random-range` (omitted `mode` defaults to `interval` in
       canonical sparse YAML and is stripped from `sc2:` so existing 2D projects keep bit-identical
       hashes) to **both** `layered-2d` (`clipId`, `role`) and `model-3d` (`closeMs` default `70`,
       `holdMs` default `50`, `openMs` default `90`, `morphWeights` or finite `clip`).
     - `mode: interval` uses fixed `intervalMs`; `mode: random-range` uses `minIntervalMs`,
       `maxIntervalMs`, and optional `doubleBlinkChance` (`[0, 1]`, default `0`) driven by a
       strictly `Disposable` occurrence-local PRNG isolated from gameplay RNG, evaluated in a
       dedicated Character-presentation domain module shared by 2D and 3D realizers. On Load/
       Restore, `Rollback`, static scrub, and focused render (never on Save alone), the blink
       timer/output resets to `0` and the occurrence-local PRNG re-initializes deterministically.
   - **Unified `Speech Signal` `speaking` & Stage-5 clip gating on `model-3d` (strictly `Disposable`, ADR `0012`):**
     - Consume `SpeechSignalFrame` (`syncMode: auto | voice | text | always`, `voiceThreshold`
       default `0.04`) honoring all ADR `0012` Voice RMS vs. ActiveText precedence, `[pause]`,
       `[pause lock]`, punctuation, `[wait]`, completion, EOF, individual Voice pause, gameplay
       pause, and hard-reset rules.
     - Extract and reuse `SpeechReactive`'s exponential `attackMs`/`releaseMs`/`gain` smoothing
       helper (placed in a Character-presentation module rather than Stage-Node `ReactiveDriver`) to
       drive either weighted mouth `morphWeights` (`amplitude`, mapping `active_text_speech_activity()`
       directly when unvoiced) OR a looping mouth `Model Clip`.
     - When `blink` or `speaking` targets a `Model Clip`, it evaluates in **Stage 5 (post-picking
       `Disposable`)** overriding only the clip's written sparse TRS and morph channels (`blink`
       clip first, then `speaking` clip taking precedence). `speaking` clips gate on
       `step_speech_speaking()`, advance on `clock.gameplay_time` (freezing during gameplay pause),
       stop immediately on `[pause]`/`[pause lock]`/punctuation/`[wait]`/completion or Voice EOF/
       hard reset, and stay inactive during static scrub and focused render.
   - **Unified focused preview & CLI:** Realize Model morph/layer audition and `model-3d` Character
     preview via declarative `previewInputs` on `TypedEditorStagePreviewDocument`, extend existing
     `noveltea asset inspect` (preserving graphics-free CLI link closure), add `noveltea render
     character` with `--time-ms`, and reuse `model-3d` / `model-3d-ozz` under `compiledFeatures`.

## Considered Options

- **Ozz `BlendingJob` directly for sparse `(ModelNode, T | R | S)` layers:** Rejected because
  `BlendingJob::Layer::joint_weights` masks whole joints (`T+R+S` together), causing an `override`
  layer writing only `Head.Rotation` to clobber `Head.Translation` with rest pose, and because
  `model_ozz_evaluator` sits outside `noveltea_domain`. Sampling sparse `ModelClipPose` via Ozz
  `SamplingJob` and blending per channel in C++ is exact and preserves module boundaries.
- **Uniform-array GPU bone palettes (`uniform vec4 u_bones[N]`):** Rejected because WebGL 2 / GLES
  3.0 guarantees only 256 vertex uniform `vec4`s (~64–80 3×4 bones), rejecting standard 70–150+
  joint humanoid rigs. A stage-15 `RGBA32F` `POINT`/`CLAMP` vertex texture supports 256 joints/skin
  uniformly within core WebGL 2 / GLES 3.0 / Metal guarantees.
- **Full CPU skinning + CPU morphing or 2-stream vertex split:** Rejected because per-frame CPU
  skinning adds high single-threaded WASM/mobile overhead, and a 2-stream vertex split adds
  premature vertex-binding complexity when pooled per-Stage-revision `DynamicVertexBuffer`s with
  idle hysteresis keep a single 7-attribute ABI and avoid handle churn.
- **Full GPU morph targets (vertex delta textures or 4–8 active attribute slots):** Rejected because
  capping active targets breaks simultaneous expressions + blink + mouth shapes + outfit blendshapes
  and adds cross-backend delta-indirection complexity.
- **Inline `speaking.mode: cycle` mouth-preset sequencer & `model-3d`-only `blink.mode`:** Rejected
  in favor of unifying `blink.mode` (`interval | random-range`) across both `layered-2d` and
  `model-3d` and keeping `speaking` on one extracted `SpeechReactive` envelope (`morphWeights`) OR
  looping mouth `Model Clip`, eliminating both 2D/3D asymmetry and a redundant keyframe sequencer.
- **Separate `materialOverrides` + `textureOverrides` on `model-3d` Profiles:** Rejected in favor of
  reusing ADR `0015`'s unified `MaterialApplication` slot overrides across Model attachments and
  `model-3d` Characters.
- **Ozz `FloatTrack` (`raw_track`/`track_builder`) for morph curves or persisting `fadeMs` ramps in
  Save File Format V1:** Rejected because native sparse 1D scalar tracks preserve exact `STEP`
  switches with zero resampling error, and `Disposable` crossfade ramps match ADR `0012` audio
  filter ramps across Save/Load, `Rollback`, `Semantic Skip`, and static scrubbing.
- **Separate `model-3d-deform` `compiledFeatures` flag or auto-framed 3D portrait adapter on
  `2D Canvas`:** Rejected because skinning/morphs add zero new runtime dependencies, and authors
  needing 2D portraits pair a `layered-2d` Profile or an explicit `3D World` Camera → `Render Surface`.

## Consequences

- `PreparedModel` (format version `1`), `ModelBinding`, `SavedModelPlayback`, `CharacterPresentationProfile`,
  and `editor-runtime-protocol` undergo atomic single-current-version updates under
  `docs/architecture/SCHEMA_VERSION_POLICY.md`, sequenced after `#785`, `#800`, `#801`, and
  `#804` (`#807` Wave 1 unblocked; `#808` and `#809` sequenced after `#800`; `#811` after `#801`;
  `#813` after `#785` and `#812`; `#814` after `#804`).
- `noveltea_3d_world_vertex` and `#801`'s built-in shadow-caster vertex programs gain unified
  256-joint GPU skinning (`s_skinMatrices` on stage `15` + `u_skinParams`) with `sign(det) * cofactor`
  normal skinning and zero extra compiled `Engine3D` shader variants.
- Model-free, 2D-only, and rigid-only projects retain bit-identical `sc2:` Save Contract hashes,
  zero dynamic morph buffer allocations (verified via `dynamic_morph_vertex_buffer_allocations`),
  and matched `#653` 2D baseline parity.
- Subsequent VRM 1.0 humanoid work inherits 256-joint skins, 64-target morphs, multi-mesh `morph`
  bindings, 8-layer per-channel blending, and `model-3d` `Character Presentation Profile`s on one
  shared glTF pipeline.
