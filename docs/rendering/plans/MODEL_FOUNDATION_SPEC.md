# Model Foundation Specification

**Status:** Implemented and accepted by maintainer (2026-12-13; `Cruel/nt#777`, tickets `#778`–`#786`). Dedicated local certification gates passed; closure does not attest a passing CI revision. See the [certification ledger](../../architecture/certifications/model-foundation-certification.md) for exact evidence and remaining CI-owned verification.
**Roadmap track:** Parallel 3D & Rich-Media Track — first delivery boundary (`3DA` in [SPATIAL_PRESENTATION_ROADMAP.md](../../archive/plans/SPATIAL_PRESENTATION_ROADMAP.md#spec-3da--model-foundation)).
**Related rationale & research:** [ADR 0013](../../adr/0013-prepared-models-and-animation-evaluators.md) · [MODEL_FORMAT_RESEARCH.md](MODEL_FORMAT_RESEARCH.md).

> **Naming rule:** Roadmap spec identifiers (such as `3DA`–`3DD`) are planning labels only and must never appear in engine symbols, schemas, `compiledFeatures`, CLI flags, tests, or reference fixtures. Use **glTF scene** consistently to distinguish source glTF scenes from NovelTea's narrative `Scene`.

---

## 1. Scope & Goals

Deliver NovelTea's foundational 3D model pipeline cleanly through `RenderHost`, `AssetManager`, `FeatureContractGraph`, `compiledFeatures`, `MandatoryAssetGate`, and `AssetLease<T>` — with zero bloat or regressions for 2D-only or primitive-3D projects.

### In Scope

1. **Typed `Model Asset` (`kind: model`)** backed by glTF 2.0 (`.glb` preferred, `.gltf` with bounded local dependencies), stable `Model Binding`s (nodes, clips, and material texture slots), and optional `image` Asset texture-slot bindings for localization and sharing.
2. **Host-side preparation & private single-current-version Prepared Model format** using `cgltf` (admitted host-only in `#778`) and Ozz offline tools (`#780`) strictly on the native host; Editor WASM and all players consume validated Prepared Model artifacts without shipping `cgltf` or offline converters.
3. **Separate `Model` attachment on `Stage Node`** (mutually exclusive with other primary drawable attachments, compatible with `Input Region`, `Drop Surface`, and `Stage Controller`) supporting glTF scene selection, validated non-overlapping subtree `roots` selection, explicit transform ownership (`rootTransformMode`), durable `excludedClips`, per-occurrence `textureOverrides`, local `Model Node` transform overrides, and shared GPU geometry/resources across occurrences.
4. **Rigid model-local animation** evaluated by an optional, modular animation backend with **Ozz Animation** as the sole initial evaluator (admitted under [CXX_RUNTIME_DEPENDENCY_POLICY.md](../../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md) in `#780` prior to first production linkage), supporting concurrent disjoint-channel clips, deterministic seeking, `Motion Track` targeting, `Stage Controller` interaction (including bounded `ctx:spawn_model`), Save File V1 persistence, Rollback, Replay, and Semantic Skip.
5. **Explicit gameplay picking via `Input Region`s** that may follow an animated `Model Node` on the same `Model Occurrence` using its **authoritative reconstructible pose**, plus editor-only mesh/node raycasting in `ViewportEditOverlay`.
6. **One-time glTF-to-Stage import** through CLI and Editor (`Top-level objects` default, `Whole scene`, `Selected objects`) generating ordinary editable `3D World` Stage records.
7. **Native CLI & Editor workflows** for model inspection, validation, focused rendering, binding repair, Stage/Composition placement, gizmos, local node articulation, clip audition, and deterministic timeline scrubbing.
8. **Feature gating** (`model-3d` and `model-3d-ozz`) and a dedicated permanent certification fixture (`tests/projects/model-reference`).

### Explicitly Out of Scope (Deferred)

- Lighting, shadows, PBR metallic-roughness/normal/emissive shading, stylized cel/rim shaders, and per-occurrence full shader/material overrides (subsequent lighting & materials spec).
- Skeletal skinning, morph targets, weighted clip blending, crossfades, animation layers, and `CharacterPresentationProfile` 3D realization (subsequent animated models spec).
- VRM humanoid mappings, MToon, spring bones, IK, and VRMA retargeting (subsequent humanoid spec).
- Spine2D and Live2D character presentation backends (separate optional Feature Modules; this spec only keeps playback timing/lifecycle decoupled from model-specific pose representation).
- Per-image compression settings (`lossless` vs. compressed), `noveltea texturec` preview caching, and direct compressed KTX/DDS upload in `bgfx_typed_asset_loader` (dedicated shared Texture Compression spec; this spec establishes the separated texture-dependency seam and metadata).
- Animated glTF camera motion lowering during glTF-to-Stage import (cameras with animated ancestors import at rest pose with an explicit warning diagnostic or are skipped).
- Localized physical realizations of `model` Assets themselves (model textures localize through ordinary `image` Assets instead).
- General `Stage Node` parenting to `Model Node`s, in-editor geometry/hierarchy/keyframe editing, and automatic re-sync of previously imported editable Stages on source re-export.
- Implicit gameplay picking, gameplay occlusion, or collision from imported model geometry.

---

## 2. Domain Model & Authoring Contracts

Canonical cross-cutting vocabulary (`Model Asset`, `Model Occurrence`, `Model Node`, `Model Clip`, `Model Binding`) lives in [CONTEXT.md](../../../CONTEXT.md).

### 2.1 `Model Asset` (`kind: model`), Multi-Scene Admission & `Model Binding` Identity

- Extends [ASSET.md](../../engine/ASSET.md) `kind` with `model` stored under `assets/models/` for `.glb` and `.gltf` sources.
- **Admitted source file set:**
  - `.glb`: must be self-contained (reject external buffer/image URIs inside `.glb` so single-file `.glb` assets remain strictly self-contained).
  - `.gltf`: bounded project-relative local `.bin` and image files preserved under a consistent directory topology (e.g., `assets/models/<assetId>/`); reject remote URIs, missing files, path traversal, and out-of-project files, rolling back atomically on any dependency failure. Every consumed `.gltf` dependency contributes to the source revision fingerprint for cache invalidation.
  - External source working files (e.g., `.blend`, generator scripts) use existing first-class Asset Attachments.
- **Multi-scene admission:** Parsing, host preparation, and native inspection MUST accept valid multi-scene glTF/GLB assets even when glTF's optional default `scene` index is omitted. Reject only **zero-scene** assets (or invalid scene indices) during host preparation. Resolve or diagnose missing/ambiguous glTF scene selection at **placement** (`#779`), **focused model rendering** (`#779`), or **glTF-to-Stage import** (`#783`).
- **Non-localized Model Assets:** `model` Assets do not participate in Asset-level physical locale variants. Textures used by models localize through ordinary `image` Asset `$ref` bindings (Section 2.2).
- **Authored `Model Binding` identity & re-export rules:**
  - Each binding declares a unique authored public key (`bindingKey`) mapped to an explicit source selector:
    - **Model Nodes:** glTF scene selector + name path (`[parentName..., nodeName]`, with explicit sibling occurrence index only when same-parent siblings share a name).
    - **Model Clips:** glTF clip name (with explicit occurrence index only when duplicate clip names exist).
    - **Material Texture Slots:** glTF material name (with explicit occurrence index if unnamed/duplicated, diagnosed).
  - **Resolution precedence:** Resolve authored `bindingKey` first; if no binding matches, resolve an unambiguous direct source name within the active glTF scene. Never silently retarget when a selector matches zero or multiple targets.
  - **Automatic survival vs. pinned revision for duplicate/ordinal selectors:**
    - *Unique selectors* (unique scene-qualified node name path, unique clip name, or unique material name) survive glTF array index reordering and unrelated sibling additions automatically.
    - *Ordinal-dependent selectors* (any binding using an occurrence index to disambiguate duplicate names, such as two clips both named `Open` or two same-parent sibling nodes both named `Door`) MUST pin the inspected `sourceRevision` (content hash) on the binding. Whenever the source `.glb`/`.gltf` changes (`sourceRevision` differs), every ordinal-dependent binding immediately surfaces a **stale / needs-review diagnostic** and fails validation until the author re-confirms or remaps it (updating the pinned revision) — preventing silent retargeting when two same-named clips swap order on re-export.
    - *Explicit repair:* Renaming, reparenting, or introducing duplicate names on a bound target fails cleanly with a stale/ambiguous binding diagnostic. Repairing the selector on the `Model Asset` keeps the public `bindingKey` unchanged, preserving all Stage/Composition/`Motion Track`/`Input Region`/Lua references to `bindingKey`.

### 2.2 Unified Texture Contract, Sampler Precedence & Cache Keys

- **Image precedence:** For each material base-color texture slot on a rendered `Model Occurrence`:
  1. Stage `Model` attachment `textureOverrides[slot]` (resolved through active locale via `CompiledProject::resolve_asset()`)
  2. `Model Asset` slot `image` Asset `$ref` binding (locale-resolved)
  3. Embedded/source glTF texture
- **Effective sampler & color-space precedence (reconciled with [ASSET.md:373](../../engine/ASSET.md#runtime-status)):**
  - **Address mode (wrap U / wrap V):** always comes from the **glTF material texture slot** (`Repeat`, `ClampToEdge`, `MirroredRepeat`).
  - **Filtering & mip intent:** when the slot resolves to an ordinary **`image` Asset** (`Model Asset` slot binding or `textureOverrides`), the winning **`image` Asset's `sampling`** governs min/mag filtering and mip generation (`linear` → linear filter + full RGBA8 mip chain; `nearest` → nearest filter + base level only, matching existing `ASSET.md` rules). When the slot uses an **embedded/unlinked glTF source texture**, the **glTF sampler's filter and mip mode** govern filtering and mip generation.
  - **Color space (`srgb` vs. `linear`):** always comes from the **material slot's semantic usage** (`srgb` for `baseColorTexture` in Model Foundation; reserved `linear` for future normal/data maps).
- **Embedded vs. linked textures & extraction transaction:**
  - Embedded `.glb` images stay embedded by default on import; external `.gltf` images register or reuse ordinary `image` Assets atomically (rolling back on dependency failure).
  - Any slot on a `Model Asset` can bind an existing `image` Asset `$ref` or run explicit **Extract to Image Asset** (`noveltea asset import --extract-textures` on initial import, or the Inspector/CLI extraction command on an already-imported `.glb`, explicitly bypassing existing asset-import duplicate-reuse short-circuits). In the Editor, creating the new `image` Asset record, writing its binary bytes, and updating the `Model Asset` slot binding execute inside one atomic `CommandBus` Undo/Redo transaction.
  - Reverse usage, delete/rename safety, localization, and mandatory residency derive directly from `$ref` links without duplicate back-link metadata on `image` Assets.
- **`AssetCacheKey`:** Extend `TextureAssetRequest` and `make_texture_cache_key` to encode `(path, wrapU, wrapV, filter/mipMode, colorSpace)` so a single localized `image` Asset bound to two slots with different wrap or color-space modes never collides while reusing the existing `TextureAsset` loader.

### 2.3 `Model` Attachment on `Stage Node`

- **Cardinality & exclusivity:** A `Stage Node` in a `3D World` Stage or Composition carries **at most one `Model` attachment**, mutually exclusive with other primary drawable attachments (`Mesh`, `Sprite`, `Text`, `LayoutSurface`), while staying compatible with `Input Region`, `Drop Surface`, and `Stage Controller`.
- **Attachment fields:**
  - `asset`: required `$ref` to a `kind: model` Asset.
  - `scene`: optional unique glTF scene name (defaults automatically when the asset has a declared default glTF scene or sole glTF scene). An unnamed or ambiguous scene can be selected explicitly with `sceneOrdinal: {index, sourceRevision}` instead; the pinned revision must be reviewed after any source change. The two selectors are mutually exclusive.
  - `roots`: optional non-empty list of non-overlapping `Model Node` bindings/names selecting one subtree or a coupled root-set within the chosen glTF scene (omitted = whole glTF scene; reject overlapping ancestor/descendant selections).
  - `rootTransformMode`:
    - `model-owned` (default): selected root local transforms stay inside the model evaluator, so animated root clips or sheared root matrices evaluate identically in their original frame without transform doubling.
    - `stage-owned`: valid **only** for a single static decomposable promoted root `R` whose rest TRS was lifted to the owning `Stage Node` (stripping `R`'s own rest transform to identity inside the occurrence so translation is applied once). Rejected fail-closed if `R` has a sheared/non-decomposable rest matrix or if any non-excluded clip targets `R` itself (descendant-only clips below `R` remain valid). When `stage-owned` is active, `R`'s own model-local TRS is locked and cannot be targeted by clips, `nodeOverrides`, `Motion Track`s, or `Stage Controller` `Model Node` writes (fail-closed diagnostic; animate/override the `Stage Node` instead).
  - `excludedClips`: optional list of `Model Clip` bindings/names durably excluded from this occurrence (persisted when a user accepts omitting a split clip in `Selected objects` import). Enforced uniformly across declarative initial `clips`, Scene/Dialogue/Lua clip commands, `Stage Controller` disposable clips, and Editor clip audition (fail-closed diagnostic on attempts to play an excluded clip on that occurrence).
  - `textureOverrides`: optional sparse map of `slot -> image Asset $ref` overriding base-color texture per occurrence.
  - `nodeOverrides`: optional sparse map of `Model Node` binding/name → local TRS transform override (replace default, optional additive delta; rejected fail-closed on `stage-owned` root nodes and sheared/non-decomposable 4×4 rest-matrix nodes).
  - `clips`: optional declarative list of initial `Model Clip` playback entries (`clip`, `loopMode: once | loop | ping-pong`, `rate`, `paused`, `clock: gameplay | ambient`).

---

## 3. glTF 2.0 Supported Subset, Host Preparation, Budgets & Wire Cutover

### 3.1 Host-Only Preparation, Explicit Budgets & Single-Current-Version Prepared Model

- **Host-only parsing & conversion:** Native host tools own `cgltf` parsing (admitted host-only in `#778` under `CXX_RUNTIME_DEPENDENCY_POLICY.md`), bounded `.gltf` dependency resolution, geometry/accessor normalization, per-node local AABB precomputation, clip/camera metadata extraction, and Ozz offline animation conversion (`#780`). Neither `cgltf` nor Ozz offline conversion libraries ship in Editor WASM or players.
- **Justified Prepared Model contract:** Private, single-current-version Prepared Model artifact (inventoried in `cmake/schema_version_policy/contracts.tsv`, analogous to the Prepared Media Manifest).
- **Reusable host metadata output (`#778`):** Emits structured glTF scenes, hierarchy, bindings, clip durations/sparse channel masks/root coupling, glTF camera definitions, materials/texture slots, dependencies, and diagnostics so `#783` and `#784` consume them directly without waiting for `#780` runtime playback.
- **Explicit resource budgets (enforced fail-closed; rejected candidates always preserve prior committed samples and leases):**
  - *Host preparation (`#778`):* max source payload `64 MiB` (`.glb` or `.gltf` + local buffers), max `65,536` vertices per primitive, max `262,144` total vertices and `786,432` total indices per Model Asset, max `512` glTF scenes per Model Asset (also enforced in Prepared Model and Controller spawn catalogs), max `512` Model Nodes per glTF scene and `1,024` per Model Asset (the Ozz skeleton capacity; asset-global indices are not scene-local counts), max hierarchy depth `64`, max `128` clips per Model Asset, max `16,384` keyframes per clip channel, max `64` distinct material texture slots per Model Asset.
  - *Runtime residency (`#779`):* inherits `AssetManager` platform memory budgets (`source`, `prepared_cpu`, `gpu`), charging exact prepared geometry/clip CPU bytes and GPU vertex/index/texture bytes.
  - *Stage Controller `ctx:spawn_model` (`#782`):* inherits Phase 4's `maxTransientNodes` (default `512`, aggregate cap `2048`), charging `max(1, active_included_model_nodes)` per spawned Model Occurrence against `maxTransientNodes` and the aggregate cap, plus a per-controller cap of `64` live spawned Model Occurrences; over-cap spawns fail atomically returning `nil, err` with zero mutation to committed frames or leases.
  - *Editor raycast (`#785`):* per-node local AABB broad-phase culling before triangle intersection, capped at `262,144` tested triangles per pick query (degrading cleanly to AABB hit with diagnostic if an aggregate scene exceeds the triangle cap).
- **Strict structural validation:** Runtime Prepared Model decoding validates magic, version, section bounds, counts, index ranges, finite floats, and full inner Ozz skeleton/animation header, version, joint/track/key counts, alignment, and exact byte consumption before any unchecked allocation or Ozz archive read.
- **End-to-end wire, staging & packaging cutover (`#779` & `#780`):**
  - `#779` owns the first complete static cutover across C++ and TypeScript schemas, compiled-project wire, focused preview staging (`native_focused_preview_preparation.cpp`), Play server staging, package export / `running_game_loader.cpp` inventory (identical prepared logical resource paths across all three), player template descriptors (`PackageNovelTeaWebPlayerTemplate.cmake` + native/Android), and `player_bootstrap.cpp` capability claims — proved by an Editor WASM staging witness and a static **export-and-boot** witness booting strictly from packaged artifacts.
  - `#780` puts `model-3d-ozz` evaluator requirements in validated compiled-project wire metadata so export and startup fail closed *before* opening prepared bytes, keeping project requirements distinct from each shipped player build's compiled capabilities.

### 3.2 Supported Feature Matrix & Diagnostics

| Category | Accepted / Normalized on Host | Diagnosed Fallback | Rejected with Explicit Diagnostic |
|---|---|---|---|
| **Containers** | Self-contained `.glb`; `.gltf` with bounded project-relative `.bin`/image files | — | External URIs inside `.glb`; remote URIs, path traversal, truncated/malformed/over-budget payloads |
| **glTF Scenes** | Single-scene and multi-scene assets (with or without default glTF scene) | — | Zero glTF scenes; invalid scene indices; missing/ambiguous scene at placement/render/import |
| **Primitives** | `TRIANGLES`; host-normalized `TRIANGLE_STRIP` and `TRIANGLE_FAN`; indexed & non-indexed; host-expanded sparse accessors | — | `POINTS`, `LINES`, `LINE_LOOP`, `LINE_STRIP`; `KHR_draco_mesh_compression`; `EXT_meshopt_compression` |
| **Vertex attributes** | `POSITION`, `NORMAL` (preserved for future lighting), `TEXCOORD_0`, `COLOR_0` (RGB/RGBA) | `TANGENT` / extra UV sets ignored with diagnostic when unused | `JOINTS_0`, `WEIGHTS_0`, morph targets (`primitives[].targets`) |
| **Materials** | `pbrMetallicRoughness.baseColorFactor`, `baseColorTexture` (`KHR_texture_transform`), `KHR_materials_unlit`, `alphaMode` (`OPAQUE`, `MASK` + `alphaCutoff`, `BLEND`), `doubleSided`, sampler wrap/filter | Non-unlit PBR factors/textures (`metallicRoughness`, `normal`, `occlusion`, `emissive`) diagnosed as unlit fallback | Unsupported required material extensions |
| **Hierarchy** | Acyclic node tree (`<= 512` nodes per scene, `<= 1024` per asset, depth `<= 64`); TRS and exact local 4×4 matrices | — | Cycles, non-finite/degenerate transforms, exceeding node/depth budgets |
| **Animation** | Rigid node `translation`, `rotation`, `scale` (`STEP`, `LINEAR`, `CUBICSPLINE`) converted on host with sparse channel masks & segment fidelity bounds | — | Skins, `weights` (morph) channels, invalid targets, TRS channels targeting sheared/non-decomposable nodes or `stage-owned` roots |
| **Extensions** | `KHR_materials_unlit`, `KHR_texture_transform` | Ignored optional `extensionsUsed` diagnosed if relevant | Any unsupported extension listed in `extensionsRequired` |

---

## 4. Pose Composition, Animation, Tracked Picking & Controller Contracts

### 4.1 Modular Animation Architecture, First-Link Ozz Admission & Fidelity Criteria

Follow [ADR 0013](../../adr/0013-prepared-models-and-animation-evaluators.md):

- **First-link Ozz admission in `#780`:** Before linking `ozz_animation` / `ozz_base` into any production target, `#780` completes the full [CXX_RUNTIME_DEPENDENCY_POLICY.md](../../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md) gate: pinned version `0.17.0` + SHA-256, NovelTea CMake 3.24-compatible target compiling the 25 pinned runtime sources directly (not invoking upstream's CMake 3.30 root), transitive C++ object list, `-fno-exceptions -fno-rtti` flags + `cxx-policy`, Linux/Web/Android builds, binary-size delta, and failure-path tests proving recovery on truncated artifacts and **outer-valid / internally-corrupt** Ozz payloads.
- **Dense segment-sampling fidelity verification:** Host conversion adaptively subdivides/resamples and verifies **every source clip segment** densely (all keyframe timestamps `t_k`, `t_k ± 1e-4 s` around every `STEP` boundary, analytic `CUBICSPLINE` extrema plus 16 uniform interior samples per segment, and 16 uniform interior samples per `LINEAR` quaternion segment) against reference glTF interpolation, requiring:
  - `STEP`: discontinuity transition within `<= 1e-4 s`, pre/post values within `<= 1e-4`.
  - `CUBICSPLINE` & `LINEAR`: `<= 1e-3 m` translation, `<= 0.1 deg` rotation angle, `<= 1e-3` scale across every sampled point on every segment (failing preparation with an explicit diagnostic if a curve cannot satisfy the bound).
- **Sparse channel masks & concurrent disjoint-channel arbitration:**
  - Host preparation stores each clip's exact sparse written channel mask `(ModelNode, Translation | Rotation | Scale)` so Ozz's rest-pose fill never overwrites channels driven by concurrent clips or overrides.
  - Multiple clips may run concurrently when written channel masks are disjoint; explicit replacement overlapping multiple writers is atomic all-or-nothing; ambiguous non-replacing overlap fails with a diagnostic.
  - Finished/skipped `once` clips hold terminal pose and channel ownership until replaced or stopped; `pause` freezes time while retaining ownership; `seek` clamps/wraps deterministically by `loopMode`; `stop` releases ownership immediately.
  - Reject TRS writes targeting sheared/non-decomposable 4×4 rest-matrix nodes or `stage-owned` root nodes; enforce `excludedClips` across all playback entrypoints.

### 4.2 Per-Channel Pose Composition & Authoritative Tracked-Region Picking Rule

Each decomposable, non-locked `Model Node` channel `(T, R, S)` evaluates in strict deterministic order:

1. Imported glTF rest pose (identity for a static `stage-owned` promoted root)
2. Active durable `Model Clip` sampled value (masked channels only)
3. Authored / Desired `Model Node` override (replace default; optional additive delta)
4. `Motion Track` samples targeting that `Model Node` (replace, then additive)
5. `Stage Controller` disposable clip & local override layer (visual/disposable only on authored nodes; never mutates durable clip entries or steals durable channel ownership)
6. Model-local hierarchy parent matrix composition (`parent * local`)
7. Owning `Stage Node` evaluated world matrix

`Reactive Driver`s on the owning `Stage Node` remain strictly post-picking visual-only realization.

- **Single authoritative picking rule (honoring [SPATIAL_STAGE_CONTRACTS.md:625](../../architecture/SPATIAL_STAGE_CONTRACTS.md#reactive-drivers)):**
  - Model pose, dynamic world AABB, and matching `Input Region` hit samples publish atomically with the **same admitted Stage revision**.
  - On **authored Stage Nodes**, an explicit gameplay `Input Region` referencing a `Model Node` ALWAYS evaluates its hit volume against the **authoritative reconstructible pose (layers 1–4)** — strictly excluding disposable `Stage Controller` overrides/clips (layer 5) and post-picking `Reactive Driver`s! Therefore, disposable controller changes can never cause a hit to succeed before saving and miss after Save/Load or Rollback.
  - When a `Stage Controller` needs to move an authored tracked `Model Node` for gameplay across Save/Rollback, it issues a standard Phase 4 **batched durable command** (`ControllerCommandBatch`) mutating durable clip playback or desired `Model Node` overrides (which persists in Save File V1 and reconstructs identically).
  - On **transient** `ctx:spawn_model` nodes (which are disposable and never serialized into Save File V1) or inside modal `Stage Activity` scopes (which carry Phase 4's explicit `SceneActivityPreEntryPosition` checkpoint barrier), controller-owned transient poses drive their transient Input Regions within the activity/mount lifetime.
  - `ambient`-clock clips are disallowed/diagnosed on any `Model Node` (or ancestor) tracked by an authoritative gameplay `Input Region`.
  - Semantic Replay replays resolved gameplay targets independently of frame cadence.

### 4.3 Persistence, Save Contract (`sc2:`) & `Stage Controller` Query/Write Semantics

- **Save File V1 & Save Contract (`sc2:`):** Persist authoritative active clip entries (`StageNodeKey`, clip key, `clock`, canonical elapsed time, `rate`, `loopMode`, `paused`, writer order) and desired `Model Node` overrides in Save File V1. Fold structural model binding, rest hierarchy, and clip fingerprints into `compiled_project_save_contract` when models are present; omit for model-free projects so unchanged `sc2:` hashes stay bit-identical across C++ and TypeScript.
- **Exact `StageControllerContext` intra-frame query/write mechanics (`#782`, mirroring `bind_stage_controller.cpp:1690` & `:2028`):**
  - Disposable `Model Node` local AND world transform queries evaluate against `m_base_samples` merged with the controller's callback-local `m_writes` (just like `StageControllerContext::transform()`), so a controller immediately sees its own callback-local disposable writes within the same tick.
  - Cross-controller visibility follows `StageControllerHost` merge order: Controller A's writes are not visible to Controller B until Controller A's tick finishes and merges into frame controller samples.
  - Durable model-node/clip commit commands append to `ControllerCommandBatch` (mirroring `StageControllerContext::commit_transform()`), committing atomically after the tick into authoritative Desired Presentation State (and failing closed in preview / read-only Activity mode).
  - `ctx:spawn_model({ asset = "<modelId>", scene = ..., roots = ..., textureOverrides = { ... } })` extends `source_analysis.cpp`'s closed literal scanner (`"models"` family + literal `textureOverrides` into `"images"` + `import(...)` helper closures), explicit controller `models` dependencies, and scoped per-controller allowlists.
  - Controller spawning also accepts `sceneOrdinal = {index = ..., sourceRevision = ...}` instead of `scene`. The compiled spawn catalog carries the inspected source revision; stale pins reject before candidate publication. Subtree selection filters the full-scene resolved Model Node keys without reinterpreting ambiguous or shadowed names.

---

## 5. Rendering, World Output, Bounds & Picking

- **Single World output & transparent interleaving:** Submit `OPAQUE` and `MASK` (`alphaCutoff`) model primitives before `BLEND` primitives; interleave `BLEND` model primitives with existing transparent `World3D` draws in ONE camera-wide far-to-near sort with deterministic ties, explicit alpha convention, and mirrored winding handling (`det(world) < 0`).
- **Gameplay occluder isolation:** Exclude imported `Model` geometry and bounds from gameplay picking, collision, and `opaque_depth()` World occlusion queries (`spatial_region_coverage.cpp:842`).
- **Editor-only viewport picking (`#785`):** Bounded prepared mesh/node raycasting strictly inside `ViewportEditOverlay` (Edit mode only), respecting `doubleSided` backface culling and AABB broad-phase + `262,144` triangle cap, preserving Stage candidate/committed input sample ownership, and keeping nested `Composition` Model Node drill-down **read-only**.

---

## 6. glTF-to-Stage Import (One-Time Authoring Operation)

Graphics-free native import via CLI (`#783`) and Editor (`#784`) consuming `#778`'s reusable host metadata:

- **`Top-level objects` (default) promotion rule:**
  - Promote a root `R` as `roots: [R]`, `rootTransformMode: stage-owned` (lifting rest TRS onto the `Stage Node` once) **only when all three hold**: (a) `R` is independent (not coupled by a clip to another root), (b) **no** non-excluded clip targets `R` itself (descendant-only clips remain allowed), and (c) `R`'s rest matrix is cleanly decomposable to TRS.
  - Promote an **independent animated root** (single-root clip on `A`) or a **static sheared-matrix root** as its own `Stage Node` at the static parent frame (identity for scene roots) with `roots: [A]`, `rootTransformMode: model-owned`.
  - Group **coupled animated roots** (`A+B` driven by one clip while `C` is independent) into one `Stage Node` with `roots: [A, B]`, `rootTransformMode: model-owned`, while promoting `C` independently according to the rule above, drawing every root exactly once.
- **`Whole scene`:** Single `Stage Node` (`rootTransformMode: model-owned`) plus optional camera extraction.
- **`Selected objects` & nested selection:**
  - Reject overlapping ancestor/descendant selections.
  - For a nested selected node `N` with omitted ancestors, compose the exact omitted-ancestor rest matrix `M_anc`: reject if `M_anc` is sheared/non-decomposable; treat any clip targeting an omitted ancestor as a split/broken clip (reject unless user explicitly omits it via `excludedClips`). For decomposable un-animated `M_anc`: lift `M_anc * rest(N)` onto the `Stage Node` (`stage-owned`) if `N` is static & decomposable; lift only `M_anc` onto the `Stage Node` (`model-owned`) if `N` is animated or sheared.
  - Persist accepted split-clip omissions via `excludedClips` (enforced uniformly across initial playback, scripts, controllers, and Editor audition; surfaced as an explicit omit-or-cancel choice in `#784`).
- **Camera lowering:** Infinite perspective `zfar` → `1000.0 m` with warning; orthographic half-height `ymag` → full `Orthographic3D::vertical_size = 2.0f * ymag` with aspect diagnostics; wire first/selected Camera to primary Stage viewport output (or generate framing `Perspective3D` Camera fitting scene AABB if none exist); animated camera ancestors emit an explicit warning and import at rest pose as a still Camera (or skip when rejected).

The host planner is `tools/project_authoring/model_stage_import.hpp`. The native
`gltf-stage-import` Project command accepts an existing Model Asset ID, a new
Stage ID, mode, optional scene name, source node/clip indices and camera
selection. Dry runs return the proposed sparse Stage and Model Binding list
without writes; committing ordinal selections requires the inspected Model
`sourceRevision`. The CLI exposes this as `noveltea stage import-gltf` (see
[CLI](../../editor/CLI.md)). New bindings and the new Stage are published in
one native YAML transaction. Existing Stage IDs are never overwritten.
If individually decomposable ancestor and selected-root transforms compose
to a sheared matrix, the importer retains the selected root model-owned so
the two exact factors remain representable instead of losing shear.

---

## 7. Feature Gating & `model-3d-ozz` Reachability

| Feature Flag (`compiledFeatures`) | Implies | Reachability Rule | Build Option |
|---|---|---|---|
| `spatial-3d` *(existing)* | — | Any reachable `3D World` Stage or primitive 3D mesh | Existing 3D build support |
| `model-3d` | `spatial-3d` | Any reachable `Model` attachment or `ctx:spawn_model` / controller `models` dependency | `NOVELTEA_ENABLE_MODEL_3D` |
| `model-3d-ozz` | `model-3d` | **Asset-wide Prepared Model closure:** any reachable `Model Asset` whose Prepared Model contains >= 1 Ozz clip | `NOVELTEA_ENABLE_OZZ_ANIMATION` |

---

## 8. V2 Certification Gate (`#786`) & Executable Ticket Handoff

### Executable V2 Fixture Contract (`tests/projects/model-reference`)

- **Named witness families:** `static-multimaterial`, `articulated-rigid`, `stage-import`, and `negative-diagnostics`.
- **Readback comparator (`1280x720` Linux native vs. Editor WebGL2/WASM):** Verifies named witness regions (`opaque-albedo`, `mask-cutout`, `blend-interleave`, `double-sided-back`, `mirrored-neg-scale`, `vertex-color`, `uv-transform`, `texture-override-locale`) with per-channel tolerance `<= 3/255` and `>= 99.5%` matching pixels per region.
- **Six-axis case IDs (`articulated-rigid` vs. `live-ref` at `t = 500 ms` and `t = 1200 ms`, holding owning Stage Node authoritative transform and Camera projection/view equal):**
  - `axis-save-load` (pose + hit, including durable controller command vs. disposable controller override proving authoritative hit invariance before and after Save/Load)
  - `axis-rollback` (pose + hit)
  - `axis-static-scrub` (pose)
  - `axis-semantic-skip` (terminal pose + hit)
  - `axis-replay-cadence` (30 Hz vs. 60 Hz semantic dispatch + live hit comparison)
  - `axis-pause-clock` (`gameplay` frozen vs. `ambient` advancing during pause)
- **Matched `#653` 2D baseline gate ([spatial-2d-baseline.md:80](../../architecture/certifications/spatial-2d-baseline.md#L80)):** Run historical leg (`python3 scripts/spatial-2d-baseline.py --require-clean`) and candidate (`python3 scripts/spatial-2d-baseline.py --workload all --require-clean --matched-baseline <historical-report-dir>`), verifying `room-stage-gates.json` passes all matched `#653` timing (`+5%` p50, `+10%` p95) and counter gates.
- **Platform scopes:** Linux native + Editor WebGL2/WASM readback parity, Android debug Gradle/native build (physical Android GPU pixel parity deferred to V3), `feature-lab` applicability & regression pass, full Editor `pnpm -C editor run check && pnpm -C editor run test`, policy/CLI link-closure gates, certification ledger, and ADR `0013` promotion to `accepted`.

### Committed Ticket Execution Handoff Map

*(All CTest invocations require `--no-tests=error`; new Model Catch2 tests use stable tags `[model]`, `[model-ozz]`, `[model-motion]`, `[model-controller]`, `[model-render]`, and existing `[viewport-edit]`.)*

| Ticket | Native Blockers | Primary Owning Subsystems & Boundaries | Focused V1 Verification Commands / Suites |
| --- | --- | --- | --- |
| `#778` | None | `cmake/` (`cgltf` host-only + `contracts.tsv`), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md`, `tools/project_authoring/` (Asset schema, host prep, source-revision hashing), `tools/editor_tool/` (`noveltea asset import` / inspect), `engine/include/noveltea/core/` & `engine/src/core/` (Prepared Model strict loader) | Build `noveltea`, `noveltea_content_tests`, `noveltea_domain_tests`; run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R "^native_authoring_project_validation$"` and `-R "^native_focused_preview_preparation$"`; run `./build/linux-debug/tests/noveltea_content_tests "[model]"` and `./build/linux-debug/tests/noveltea_domain_tests "[model]"`; `pnpm -C editor run typecheck`; `format-check`; `web-debug` + `cxx-policy` |
| `#779` | `#778` | `engine/include/noveltea/core/spatial_stage.hpp`, `feature_contract_graph.hpp`, `engine/include/noveltea/assets/asset_cache_keys.hpp`, `engine/src/render/bgfx/` (World Model realizer + `bgfx_typed_asset_loader`), `engine/src/core/spatial_region_coverage.cpp` (occluder exclusion), `engine/src/boundary/running_game_loader.cpp`, `engine/src/core/player_bootstrap.cpp`, `tools/project_authoring/native_focused_preview_preparation.cpp`, `cmake/PackageNovelTeaWebPlayerTemplate.cmake`, `editor/src/shared/` | Build `noveltea_presentation_tests`, `noveltea_asset_tests`, `noveltea_render_backend_tests`, `noveltea`; run `./build/linux-debug/tests/noveltea_presentation_tests "[model]"`, `./build/linux-debug/tests/noveltea_asset_tests "[model]"`, `./build/linux-debug/tests/noveltea_render_backend_tests "[model-render]"`; run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R "^native_compiled_project_parity$"` and `-R "^native_runtime_artifact_parity$"`; static export-and-boot + Editor WASM staging witness; `pnpm -C editor run typecheck`; `format-check`; `web-debug` + `cxx-policy` |
| `#780` | `#779` | `cmake/` (CMake 3.24-compatible `ozz_animation`/`ozz_base` target + `NOVELTEA_ENABLE_OZZ_ANIMATION`), `docs/architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md` (full Ozz admission), `tools/project_authoring/` (Ozz offline conversion + Save Contract `sc2:`), `engine/src/core/` (evaluator boundary, Ozz adapter, Save File V1 codec), `engine/src/runtime/` & `engine/src/script/` (Scene/Dialogue/Lua clip commands) | Build Linux (`NOVELTEA_ENABLE_OZZ_ANIMATION=ON` and `OFF`), `web-debug` + `cxx-policy`, and Android `./gradlew :app:assembleDebug` (record binary-size delta); run `./build/linux-debug/tests/noveltea_presentation_tests "[model-ozz]"`, `./build/linux-debug/tests/noveltea_runtime_tests "[model-ozz]"`, `./build/linux-debug/tests/noveltea_script_lua_tests "[model-ozz]"`; run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R "^native_compiled_project_parity$"`; `pnpm -C editor run typecheck`; `format-check` |
| `#781` | `#780` | `engine/src/core/motion_track.cpp`, `engine/src/core/spatial_stage.cpp` (pose composition layers 1–4 + dynamic AABBs), `engine/src/core/spatial_region_coverage.cpp` (authoritative tracked `Input Region` + `ambient`-clock rejection), `engine/src/runtime/` (Save/Rollback/Skip/Replay hit parity) | Build `noveltea_presentation_tests` and `noveltea_runtime_tests`; run `./build/linux-debug/tests/noveltea_presentation_tests "[model-motion]"` and `./build/linux-debug/tests/noveltea_runtime_tests "[model-motion]"`; `format-check`; `web-debug` + `cxx-policy` |
| `#782` | `#780`, `#781` | `tools/project_authoring/source_analysis.cpp` (`ctx:spawn_model` scanner + `models` family), `tools/project_authoring/native_compiled_project.cpp`, `engine/src/core/feature_contract_graph.cpp`, `engine/src/host/stage_controller_host.cpp`, `engine/src/script/lua/bind_stage_controller.cpp` (callback-local `m_writes` queries, durable batch commits, disposable overrides/clips, bounded `ctx:spawn_model`) | Build `noveltea_host_tests`, `noveltea_script_lua_tests`, `noveltea_presentation_tests`; run `./build/linux-debug/tests/noveltea_host_tests "[model-controller]"` and `./build/linux-debug/tests/noveltea_script_lua_tests "[model-controller]"`; run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R "^native_cli_stage_controller$"`; `format-check`; `web-debug` + `cxx-policy` |
| `#783` | `#779` | `tools/project_authoring/` & `tools/editor_tool/` (native one-time glTF-to-Stage import CLI & host service consuming `#778` metadata, `roots`/`stage-owned`/`model-owned` rules, `2 * ymag` ortho, `1000.0 m` `zfar`, `excludedClips`) | Build `noveltea` and tooling/CLI test targets; run `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error -R "^native_cli_stage_preparation$"` plus new `native_cli_gltf_stage_import` CTest (covering `A+B/C`, independent animated root, descendant-only clip on `stage-owned` root, sheared root, nested excluded ancestor, `excludedClips`, `2 * ymag`, `1000.0 m` `zfar`, still-camera diagnostic, `noveltea validate` and `render`); `format-check` |
| `#784` | `#779`, `#783` | `editor/src/` (Model Asset Inspector, WebGL2 preview, `CommandBus` binding authoring/repair + pinned-revision ordinal review, atomic Extract-to-Image-Asset transaction, texture-slot `$ref` binding, glTF-to-Stage import modal with omit-or-cancel clip prompt) | `pnpm -C editor run typecheck`; focused `pnpm -C editor run test` suites for Model Asset Inspector, binding repair, atomic extraction Undo/Redo, and glTF-to-Stage import modal; focused Electron WebGL2 preview staging check |
| `#785` | `#781`, `#782`, `#784` | `apps/editor_preview/viewport_edit_overlay.{hpp,cpp}` & `viewport_edit_bridge.cpp` (bounded backface-aware mesh/node raycasting, read-only nested Composition drill-down), `editor/src/` (Stage/Composition Model controls, `textureOverrides`, gizmo articulation, clip audition, `Motion Track` Model Node lanes & scrub, `Input Region` binding, Scene/Dialogue clip actions) | Build `noveltea_presentation_tests` (with `NOVELTEA_ENABLE_EDITOR_VIEWPORT=ON`); run `./build/linux-debug/tests/noveltea_presentation_tests "[viewport-edit]"`; `format-check`; `web-debug` + `cxx-policy`; `pnpm -C editor run typecheck`; focused `pnpm -C editor run test` suites + Electron preview smoke |
| `#786` | `#778`–`#785` | `tests/projects/model-reference/`, `tests/native_cli/`, `docs/architecture/certifications/`, `docs/adr/0013-prepared-models-and-animation-evaluators.md`, `docs/archive/plans/SPATIAL_PRESENTATION_ROADMAP.md` | Full V2 matrix: `ctest --test-dir build/linux-debug --output-on-failure --no-tests=error`, `model-reference` Linux native + Editor WebGL2/WASM readback comparator, `web-debug` + `cxx-policy`, Android `./gradlew :app:assembleDebug`, matched `scripts/spatial-2d-baseline.py` (`--workload all --require-clean --matched-baseline`), `feature-lab` regression, `pnpm -C editor run check && pnpm -C editor run test`, policy & CLI link-closure gates |
