# World3D Lighting, Engine3D Material Contract, and Per-Stage Shadow Passes

Status: accepted (2026-12-14; specification: `Cruel/nt#795`; integration: #805; follows ADRs `0003`, `0004`, and `0013`). See the [certification ledger](../architecture/certifications/lighting-materials-certification.md) for passed gates, maintainer dispositions, CI qualification and the native compiler cutover follow-up #817.

## Decision

Introduce `3D World` Stage illumination, a first-class `ShaderRole::Engine3D` Material contract
(covering unlit pass-through, bounded glTF metallic-roughness PBR, stylized cel/toon with Fresnel
rim, and custom project shaders), and opt-in per-Stage 2D shadow maps on top of `RenderHost`,
`material-contract-registry.json`, and the Prepared Model pipeline—while preserving `#653` 2D baseline
and unlit parity, `MODULE_BOUNDARY_POLICY.md`, `SCHEMA_VERSION_POLICY.md`, and six-axis runtime
invariance:

1. **Stage-Scoped `3D World` `Light` Attachments, Math Invariants & Zero-Light Determinism:**
   - Add a `Light` attachment on `Stage Node` (`3D World` Stages and Compositions only; max 1 `Light`
     per node, coexisting with `Mesh`, `Model`, `Visual`, `InputRegion`, `DropSurface`, and
     `StageController`). World position and `-Z` forward direction derive solely from the owning
     node's evaluated world `Transform` (no second pose store).
   - Support four light kinds:
     - `hemisphere`: `skyColor`, optional `groundColor` (defaulting to `skyColor`), `intensity`
       (`>= 0`), blended against world `+Y` via `0.5 * N.y + 0.5`.
     - `directional`: `color`, `intensity` (`>= 0`), optional `castShadows` (default `false`), plus
       explicit orthographic shadow frustum parameters (`shadowExtent`, `shadowNear`, `shadowFar`,
       `shadowResolution`, `shadowBias`, `shadowNormalBias`) spanning `[shadowNear, shadowFar]`
       forward from the light node along `-Z`. `shadowExtent` is the half-width and half-height
       of the node-oriented box (total width and height `2 * shadowExtent`). Node roll rotates
       the box; node scale does not resize it.
     - `point`: `color`, `intensity` (`>= 0`), positive finite `range` in meters using the glTF
       `KHR_lights_punctual` windowed inverse-square attenuation
       `max(min(1 - (d / range)^4, 1), 0)^2 / max(d^2, 1e-4)`, reaching exact zero at `range`.
     - `spot`: `color`, `intensity` (`>= 0`), `range`, `innerConeAngleDeg` and `outerConeAngleDeg`
       (`0 <= inner <= outer < 90`, requiring `outerConeAngleDeg > 0` and `range > shadowNear` when
       `castShadows` is enabled), using the `KHR_lights_punctual` smooth cosine cone falloff, plus
       optional `castShadows`, `shadowNear`, `shadowResolution`, `shadowBias`, and
       `shadowNormalBias`.
   - Lighting is strictly Stage-scoped (lights in Stage A never illuminate stacked Stage B). Active
     `hemisphere` lights sum linearly on the CPU into one effective linear-RGB sky/ground fill pair.
     Active direct lights (`directional`, `point`, `spot`) are capped at **8** per `3D World` Stage
     in a single forward pass; active shadow-casting lights are capped at **1 `directional` + 2
     `spot`** (max 3 total). Overflow ranks deterministically by `(castShadows desc, directional
     first, authored tree order)`—never camera distance—demoting excess shadow casters to
     non-shadowing direct lights before enforcing the 8-direct-light cap and emitting a deduplicated
     diagnostic rather than failing the frame.
   - Unlit surfaces (`engine-3d-unlit`, `Visual` billboards, `Text` attachments, `LayoutSurface`s)
     ignore scene lights and bypass tone mapping for exact pass-through parity. Lit surfaces in a
     `3D World` Stage with zero active lights receive zero direct or ambient irradiance
     (emissive-only); new `3D World` Stage creation templates and `noveltea stage import-gltf`
     (across `top-level`, `whole-scene`, and `selected` modes) seed an opt-out default `hemisphere`
     + `directional` light pair.
   - Authoritative sparse desired `Light` overrides persist as an optional `stageNodes[].light`
     entry in Save File Format V1 (leaving `SavedStageDesiredState` strictly transform-only). Both
     C++ and TypeScript `sc2:` Save Contract projections omit default `toneMapping`, `castShadows`,
     `receiveShadows`, and empty `materialOverrides` so light-free and 2D projects retain
     bit-identical `sc2:` hashes. Lights integrate with `Room Resolution` (`Stage` / `Room` `resolve`
     hooks), Scene cues, Lua commands, pure seekable `Motion Track` light channels, `Composition
     Contract` bindings, and `Stage Controller` disposable `node:set_light` and durable
     `commit_light` batches (with post-blend domain clamping).

2. **Unified `ShaderRole::Engine3D` Contract, Bounded glTF PBR, Stylized Toon & Unified Overrides:**
   - Add `ShaderRole::Engine3D` to `engine/material-contracts/material-contract-registry.json` (7
     roles / 23 presets) with three built-in presets—`engine-3d-unlit`, `engine-3d-pbr`, and
     `engine-3d-toon` (stepped diffuse bands, shadow tint, optional specular highlight, and Fresnel
     rim; no optional ramp texture)—plus custom `.sc` shader overrides compiled across `glsl-330`
     (Linux/Windows), `essl-300` (Web/Android), and `metal` (macOS/future iOS). Extend the shader
     compiler reflection rules to support stage-scoped/fragment `Engine3D` renderer uniforms,
     bounded renderer uniform arrays, and an explicit `0..14` sampler-stage ceiling.
   - Standardize the 5-attribute `Engine3D` vertex ABI across both `Model` and every `3D World`
     primitive `Mesh` (`Box`/`Plane` upgraded with outward face normals and tangents; omitted-material
     `Mesh`es route through built-in `engine-3d-unlit` so shadow casting and rendering share one
     vertex layout). Reject `Mesh.transparent` when `mesh.materialApplication` is authored.
   - Expand the single-current-version Prepared Model format atomically under
     `SCHEMA_VERSION_POLICY.md` (retaining version `1` in `contracts.tsv`): add `tangent (vec4)` to
     `PreparedModelVertex`, preserve authored `NORMAL` and `TANGENT`, generate deterministic flat
     normals (via seam-aware corner splitting within the 65,536-vertex primitive cap) and
     deterministic orthonormal tangents with degenerate-UV fallback on the host, and preserve
     `unlit` (`KHR_materials_unlit`), `baseColor`, `metallicRoughness`, `normal`, `occlusion`,
     `emissive`, and `KHR_materials_emissive_strength` on `TEXCOORD_0`.
   - Evaluate lighting in linear RGB (converting authored sRGB light/emissive colors to linear) and
     apply Stage-level `toneMapping: aces | reinhard | none` (Narkowicz ACES default on `3D World`
     Stages, rejected on `2D Canvas`) on lit surfaces prior to display sRGB encoding and
     premultiplied-alpha output (`OPAQUE`/`MASK` force `alpha = 1.0`). Transform normals by
     `sign(det(M3)) * cofactor(M3)` so mirrored negative-scale transforms preserve outward lighting
     alongside flipped culling.
   - Keep `Engine3D` shaders uniform across `glsl-330`, `essl-300`, and `metal`: evaluate world
     positions, light vectors, shadow depth comparisons, and PBR specular math in `highp` float,
     clamp effective GGX roughness to `>= 0.045`, keep all sampler stages inside `0..14`, and avoid
     dynamic sampler array indexing. Provide an internal world-vertex helper (`noveltea_3d_world_vertex`)
     without prematurely locking future skeletal/morph ABIs.
   - Declare inheritable `alphaMode` (`opaque | mask | blend`, `alphaCutoff`) and `doubleSided` as
     `Engine3D`-only Material fields. Unify `Model Binding`'s `texture` kind into a **`material`**
     binding kind and unify per-slot `Model` overrides onto `MaterialApplication` (with optional
     `material` for texture-only overrides and sparse `alphaMode`/`doubleSided` inheritance from the
     glTF slot). Keep `Material Parameter` animation on `Mesh` (`mesh.materialApplication`) and
     single-material `Stage Node`s rather than adding multi-slot `Model` parameter animation.

3. **Bounded Per-Stage 2D Shadow Maps, Fixed View Reallocation & Native Editor/CLI Authority:**
   - Support opt-in 2D shadow maps for up to **1 `directional`** + **2 `spot`** lights (max 3 per
     `3D World` Stage; zero targets or passes allocated when unused; no cascades or point cubemaps).
   - Decouple `RenderSurfacePool::capacity` (`32`) from `layout_surface_producer_capacity` (`24`) so
     `RenderSurfacePool` gains shadow-surface headroom without expanding layout-surface view
     allocations. Reallocate 16 views from `native_video_view_capacity` (`232 -> 216`) into a
     dedicated 1-view-per-shadow-map pre-Stage view block inside the fixed 1,024-view bgfx schedule,
     declaring active shadow passes through `RenderHost`'s acyclic pass DAG ahead of all Stage
     producers and rendering each `3D World` Stage's shadow maps **once per Stage** shared across
     all `Camera` outputs of that Stage.
   - Extend `RenderSurfaceResource` to own depth-only surfaces cleanly and gate shadow draw
     submission on CPU candidate admission succeeding so failed candidates never clobber retained
     shadow maps. Allocate readable depth surfaces via a cross-backend format probe
     (`D32F`, `D24`, `D24S8`, `D16`, checking framebuffer + 2D sampling caps and `maxTextureSize`,
     enforcing a minimum perspective `shadowNear` safeguard if `D16` is selected), adapt light-space
     projection and NDC-to-UV/depth mapping for `homogeneousDepth` and `originBottomLeft`, and
     sample three distinct fixed-stage shadow slots (`s_shadowMap0..2`) with point/clamp filtering,
     1×1 dummy textures on unused slots, and a fixed 1-texel `highp` 3×3 PCF kernel.
   - Add `castShadows` and `receiveShadows` on `Mesh` and `Model` attachments. Shadow passes execute
     engine-owned built-in `OPAQUE` and `MASK` depth programs (keeping custom `Engine3D` Materials
     to one compiled program per target variant and diagnosing custom vertex-stage casters at
     `FeatureContractGraph` validation and preview admission). Reuse `spatial-3d` and `model-3d`
     under `compiledFeatures` (zero new third-party runtime dependencies).
   - Keep Editor visualization strictly native under ADR `0004`: compile Edit-only light markers and
     wireframes into `ViewportEditOverlay` behind `NOVELTEA_ENABLE_EDITOR_VIEWPORT`, construct the
     synthetic `Engine3D` Material preview Stage (`cube | plane` over existing `Box`/`Plane`
     primitives) inside `native_focused_preview_preparation` for both `MaterialEditor` (routing
     `Engine3D` Materials natively while retaining existing 2D previews) and CLI
     `noveltea render material <id>`.

## Considered Options

- **Stylized Lambert/Toon only (skipping glTF metallic-roughness PBR):** Rejected because standard
  `.glb` props author metallic-roughness and normal maps; supporting bounded direct-lit glTF PBR
  alongside a built-in Cel/Toon preset covers both faithful imports and stylized VN look-dev on one
  shared light/shadow contract.
- **Stage-level ambient property instead of `hemisphere` `Light` attachments:** Rejected because
  `hemisphere` node attachments let `Motion Track`s, `Composition`s, and `Room Resolution` hooks
  animate ambient sky/ground fills uniformly while CPU summation eliminates precedence ambiguity.
- **Fragment-shader `dFdx`/`dFdy` cotangent frames instead of host-prepared `Tangent (vec4)`:**
  Rejected because derivative tangents vary across WebGL 2 / GLES 3.0 drivers, ignore authored glTF
  `TANGENT` attributes, and complicate future skeletal skinning of tangent frames.
- **Per-drawable AABB light culling, transient `ctx:spawn_light`, multi-slot `Model` parameter
  animation, `shadowSoftness`, `engine-3d-toon` ramp texture, and procedural `sphere` preview:**
  Rejected to avoid unnecessary shader-compiler complexity, transient shadow-preemption hazards,
  3×3 dot-grid shadow artifacts, extra sampler stages, and redundant procedural mesh pipelines in
  diorama-scale VN Stages.
- **Hardware comparison samplers (`SAMPLER2DSHADOW`) vs. point-sampled `SAMPLER2D` + manual `highp`
  3×3 PCF:** Chose point-sampled `SAMPLER2D` + fixed 1-texel `highp` 3×3 PCF because NovelTea's
  shader reflection handles `SAMPLER2D` uniformly, linear-filtered depth textures are incomplete
  under WebGL 2 / GLES 3.0, and manual PCF guarantees consistent behavior across OpenGL 3.3,
  WebGL 2, GLES 3.0, and Metal without driver-specific comparison differences.
- **Auto-fitted camera-frustum directional shadows or dual-compiled custom shadow shaders:**
  Rejected because camera-fitted orthographic boxes shimmer across pans/animations and
  dual-compiling custom `Engine3D` shaders doubles `shaderc` compile and package cost.
- **Adding a new `lighting-3d` `compiledFeatures` flag:** Rejected because lighting adds no external
  runtime libraries and stays isolated inside `spatial-3d` / `3D World`.

## Consequences

- `PreparedModelVertex`, `PreparedModelMaterial`, and `ModelBinding` undergo a single atomic
  cutover under `docs/architecture/SCHEMA_VERSION_POLICY.md` (retaining version `1` in
  `contracts.tsv`, coordinated after Model Foundation `#786`).
- `material-contract-registry.json` expands to 7 roles and 23 presets (`engine-3d` plus its three
  presets), regenerated across C++ and TypeScript projections and compiled across `glsl-330`,
  `essl-300`, and `metal`.
- `bgfx_renderer_internal.hpp` reallocates 16 views from `native_video_view_capacity` (`232 -> 216`)
  into the pre-Stage shadow pass block and decouples `RenderSurfacePool::capacity` (`32`) from
  `layout_surface_producer_capacity` (`24`).
- Existing 2D-only and unlit 3D fixtures retain exact visual, `sc2:` Save Contract, and `#653`
  performance parity with zero shadow surfaces allocated when shadows are unused.
- The subsequent Animated Models spec can layer skinning and morph target deformation onto the
  unified 5-attribute vertex contract without redesigning lighting, materials, or shadows.
