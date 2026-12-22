# Rendering Documentation Overview

Hotspot projection, overlay ordering, highlight material binding, and mask sampling are specified in
`docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md`.

## Purpose

Use this entrypoint before changing bgfx renderer behavior, text shaping/layout/rasterization, shader/material runtime policy, ActiveText rendering, RmlUi renderer integration, render perf diagnostics, or platform rendering behavior.

## Current Documents

- `docs/rendering/RENDERING_STACK.md` describes runtime rendering layers, engine 2D rendering, shader/material policy, runtime UI usage, and verification.
- `docs/rendering/ANIMATION_AND_TWEENING.md` defines the backend-local tween boundary, Twink
  integration, clock ownership, lifecycle restrictions, and intended presentation/UI consumers.
- `docs/rendering/PRESENTATION_STATE_AND_TRANSITION_SPEC.md` defines the normative backend-neutral
  desired-presentation, scoped ownership, immutable snapshot, Room/Scene transition, finite-operation,
  Layout, audio-intent, checkpoint, and reconstruction contracts implemented by the current
  presentation/runtime stack.
- `docs/rendering/REFERENCE_RESOLUTION_AND_PRESENTATION_SPEC.md` defines the normative project
  reference frame, host and fitted-viewport domains, world/UI raster policies, RmlUi layout and media
  environments, input projection, raster snapping, transition/postprocess composition, preview
  sizing, and fitted-viewport capture contracts.
- Checkpoint integration binds metadata and optional PNG thumbnails to the exact retained
  save and displayed presentation revision. Runtime publications and preview/editor protocol output
  expose readiness, replay distance, reconstructible activity, retained metadata, and thumbnail state
  without permitting a safety override.
- `docs/rendering/TEXT_IMPLEMENTATION.md` describes the current text pipeline, dependencies, atlas strategy, font styling, and deferred work.
- `docs/rendering/plans/PRESENTATION_ROADMAP.md` tracks the active follow-on presentation, visual effects, stateful GPU simulation/particle, positional audio, and parameter coordination specs plus the unscheduled backlog.
- `docs/rendering/plans/SHADER_MATERIAL_PLAN.md` describes shader/material schema, runtime architecture, editor/import compilation, package/export integration, and current implementation status.
- `docs/rendering/plans/ACTIVE_TEXT_FONT_RESOLVER_IMPLEMENTATION_PLAN.md` describes font-family resolution and styled-span shaping work.
- `docs/rendering/plans/TEXT_FONT_STYLE_PLAN.md` describes text font style and synthetic styling direction.
- `docs/ui/RMLUI_RUNTIME_UI.md` and `docs/ui/RMLUI_CUSTOM_COMPONENTS.md` cover runtime UI behavior layered on rendering.

## Code Areas

- Backend-neutral presentation projection and operation coordination live under
  `engine/src/presentation/` in `noveltea_presentation`.
- bgfx renderer code and shader loading live under `engine/src/render/bgfx/` in `noveltea_engine`;
  backend-neutral shader/material contracts and content codecs remain in their classified modules.
- Text shaping/layout/rasterization code lives under `engine/src/text/` in `noveltea_engine`.
- RmlUi renderer integration lives under `engine/src/ui/rmlui/` in `noveltea_engine`.
- Shader/material authoring and editor compilation also touches `editor/src/shared/`, editor services, and shader/material editors.

Production world draws, material/shader programs, package-backed material textures, mounted-Layout
fonts, and ActiveText font sources are residency-managed resources. World and Layout publication retain
their mandatory leases, the bgfx material binder borrows only resident lease handles and owns no
duplicate raw texture cache, and ActiveText owns an asynchronous startup font request/lease. Missing
mandatory leases are diagnostics and publication failures rather than synchronous loading fallbacks.
Direct renderer font loading in the sandbox demonstration harness is a tooling-only backend exercise,
not an `AssetManager` production path.

## Spatial presentation foundation

The bgfx `RenderHost` owns device initialization, reset, frame submission and shutdown,
screenshot requests, capture targets and asynchronous readback, material resource lifetime,
and a bounded registry of render surfaces. `Renderer` remains the stable engine-facing
facade; the private bgfx modules own the following distinct responsibilities:

- `GeometrySubmission` owns built-in geometry programs and quad submission, including
  ordered merging, grid subdivision, Material binding through the existing binder, and
  direct Canvas admission, immutable replay packets and reservation renewal. It receives
  explicit views and clips rather than deciding the world composition schedule.
- `bgfx_world_mesh` owns the indexed World vertex/index format and mesh submission;
  it submits through the existing `RenderPassContext` and shares the transient arena.
- `StageSurfaceExecutor` owns Stage and LayoutSurface producer transactions, queued
  generation leases, conservative transient-capacity admission, scratch promotion and
  retained complete samples. It delegates geometry submission without owning another pool.
- `WorldComposition` owns ordinary World, transition and postprocess surface generations,
  fixed view routing, raster placement, composition and postprocess clocks. It requests
  targets and binds declared passes through `RenderHost` and delegates draw geometry.

These are private implementation seams in `noveltea_engine`, not additional production
libraries or authoring/runtime contracts. The facade retains device lifecycle coordination,
presentation metrics, scissor state and shader inputs shared with text. No module interprets
Room or Scene semantics or owns a second publication authority.
`RenderSurface` is a generation-checked lease. The [shared pool](../../engine/src/render/bgfx/render_surface_pool.hpp)
holds 32 leases. The [Stage producer schedule](../../engine/src/render/bgfx/bgfx_renderer_internal.hpp)
separately reserves 48 views for up to 24 geometry producers, with a scratch and a promotion
view per producer. Promotion copies a complete result into the published target. Shadow and
LayoutSurface views have separate reservations. Check both lease availability and view capacity.
Persistent targets are reused at unchanged extents; release invalidates the lease and
destroys its backing resources. Targets use RGBA8 with clamp sampling; Canvas surfaces
are color-only, while World3D producers can explicitly request a color/depth surface with
a supported depth attachment owned by the same lease. Compositing preserves the existing
premultiplied-alpha convention. `RenderHost::surface_uv` maps logical top-left UVs to
the device's render-target origin, including cropped rectangles, without altering alpha.
`RenderPassContext::set_camera` adapts canonical 3D clip depth to the device convention.

`RenderPassContext` binds a declared surface lease to its producer's view interval, submits
indexed static or transient geometry, and resolves named material surface samplers. The
current fixed view schedule declares one logical producer per sampled surface each frame;
the producer's final view must precede the sampling view. Invalid, recycled, undeclared,
feedback, and out-of-order samples produce diagnostics. Multi-pass postprocess chains
declare their dependency graph atomically and allocate distinct intermediate surfaces for
each producer rather than rewriting one surface within a frame. The planner validates
acyclic dependencies before accepting the declarations. The legacy UI adapter still receives
the host-resolved framebuffer at its existing integration boundary.
Canvas flatten producers submit into scratch targets and promote only after all critical draws
succeed. A failed sampler, Material, or geometry submission rejects candidate admission; a failed
live update retains the last complete surface sample rather than publishing partial pixels.
Static retained world batches skip clock-only rebuilding; resource invalidation and semantic
changes still reconcile normally. Clock-sensitive animation, media and material commands retain
the existing realization path.

Model deformation is prepared before World passes: RenderHost pools joint-matrix atlas textures
across frames and dirty-checked dynamic vertex buffers for nonzero sparse morph weights.
Morph buffers are isolated by Stage revision and immutable geometry identity, with the source
lease retained only for the buffer's bounded idle lifetime so recycled GPU handles cannot
alias an earlier asset generation.
Camera and shadow commands consume the same prepared deformation; rigid draws retain immutable
vertex buffers. Deformation admission errors retain the preceding complete surface sample.

World camera passes default to single sampling. For native player runs set the environment
variable `NOVELTEA_WORLD_MSAA_SAMPLES` to `2` or `4` before launch to request MSAA on
temporary World color and depth attachments. Other values and unavailable attachments
fall back to single sampling. The backend can limit the sample count. MSAA increases
attachment storage and resolve bandwidth. Retained outputs, Canvas, shadow maps and
editor classification masks stay single-sampled. This launch option is independent of
RmlUi and is not stored in the Project.

VRM MToon reuses this preparation for its surface and optional inverted hull, without a
second skin or morph stream. The material binder resolves the shared slot color/UV
expression sample, and StageSurfaceExecutor sorts World draws into opaque, masked,
transparent-with-Z-write, and ordinary transparent tiers. MToon queue offsets precede
the distance tie-break within each transparent tier. The hull is submitted only by the
camera pass, with reversed culling including mirrored transforms, never by shadow producers.
World-space outlines fade smoothly from full opacity at one raster pixel to zero at
0.2 pixels to suppress intermittent dark specks. Screen-space widths remain authored.
Opaque and masked hulls blend after the solid surfaces so partial opacity reveals the
geometry behind them. Transparent hulls retain their material ordering.
UV animation elapsed time is a disposable retained World/Stage sample, reset on static
scrub and restore, not a saved gameplay clock.

Edit-mode Model picking borrows the committed World draw's joint-envelope bounds,
skin palette and sparse morph sample. The editor overlay rejects broad-phase misses
before generating any CPU positions; it also checks the shared 262,144-triangle
query budget before deformation. Admitted positions are morphed then skinned and
cached by occurrence and primitive, immutable Prepared Model identity and exact
deformation sample (including palette and morph weights). The cache is bounded
and discarded when the edit overlay is cleared. The renderer's effective material
sidedness controls triangle culling. Neither this cache nor its raycaster belongs
to gameplay Input Region evaluation or release-player linkage.

The pinned pre-refactor performance workload and comparison contract are documented in
`docs/architecture/certifications/spatial-2d-baseline.md`.

### Stage realization ownership

`StagePresentationBackend` is the sole candidate coordinator, admission and publication
authority, revision owner and committed input sample selector. The private engine-layer
`stage_realizers.hpp` seams operate on candidate-owned output or occurrence resources:

- Canvas (`stage_canvas_realizer.cpp`) prepares flattened groups and camera target leases,
  owns hierarchical painter ordering and composition, updates group clocks and builds
  output batches from shared Sprite samples.
- World (`stage_world_realizer.cpp`) lowers projected primitive/billboard attachments into
  resource requests, prepares color/depth camera passes and builds indexed mesh commands.
- Sprite (`stage_sprite_realizer.cpp`) prepares occurrence/attachment resources, dormant
  epochs, raster/video playback, finite motion and track samples, and shared Material
  uniform binding. Its tick-local `SpriteClockSample` deduplicates shared decoders across
  retained revisions; output construction borrows those resources rather than owning a
  second stream. Fixed and disposable preview sampling use the existing candidate leases.
- LayoutSurface (`stage_layout_surface_realizer.cpp`) prepares one color producer and
  optional panel Material producer per occurrence, and binds their leases into World mesh
  commands using the same Sprite Material uniform binder.

The existing `RealizedStageFrame` owns these resources and passes; the realizers cannot
commit a frame or retain a revision. They receive only the data and services relevant to
their work, never an Engine/Renderer or mutable publication context. A new World attachment
can add its request and command realization beside World, reuse the Sprite and LayoutSurface
seams when applicable, and contribute candidate-owned passes through the existing RenderHost
contract. It need not alter Canvas painter ordering, revision retention or input admission.
Backend-neutral evaluation and the Feature Contract dependency graph remain separate and
authoritative. No new production library or render pass is implied by these seams.

The static Model pose seam in `prepared_model.hpp` consumes a validated Prepared Model,
resolved subtree indices and local matrices. Immutable mesh bounds are computed once and
shared; occurrence evaluation transforms the eight corners of those bounds, derives winding
parity from the composed transform, and excludes the promoted root's rest transform when
Stage-owned. Prepared Models retain authored signed TRS axes for channel composition
rather than inferring them from the matrix. The authoring compiler resolves the
`model` attachment against pinned physical
preparation and emits numeric scene/root indices, validated sparse local overrides, excluded clip
indices and the effective linked Image Asset per material slot. The compiled Feature Contract
requires both `model-3d` and `spatial-3d` for Model attachments. The World realizer expands each
selected node into immutable primitive draws. Candidate-local primitive bounds, shared across
occurrences of the same mesh, provide independent camera sort centers. Blended primitives
share the stable far-to-near order of other transparent World draws. The unlit shader
combines sRGB base-color textures, UV transforms, linear factors and vertex colors, then
writes display-encoded premultiplied RGBA. Opaque and surviving masked fragments write
depth. Mirrored transforms reverse single-sided winding. Neither Model geometry nor its
bounds participate in gameplay occlusion. Animated channel composition is tracked by #780.

The headless VRM algorithms in `noveltea/vrm/` belong to `noveltea_domain` (#819),
consuming the immutable Prepared Model directly. Retargeting accepts sparse absolute local
animation channels and outputs sparse target channels; normalized rest-world orientations
remove artist-local axes, and hips displacement is scaled in model space. Expression evaluation
returns final slot weights, summed morph contributions and weighted references to prepared
material/texture binds (the Prepared Model must outlive those references). Material application
uses deltas from the immutable base material, not repeated interpolation from the previous frame.
Look-at accepts the model-space head matrix and separately composed head rotation to avoid
extracting orientation from nonuniform-scale shear.

Constraint and spring evaluation use dense local TRS in asset-node order. Constraints reject
cyclic dependencies before writing, and visual re-evaluation uses a pre-constraint pose and
the changed-node dependency closure. Spring state is disposable per occurrence; the caller
supplies the evaluated upstream pose, world transform, presentation delta and wind. The solver
interpolates input transforms at 120 Hz, caps a frame at 50 ms/six ticks, retains its state at
zero delta, and resets on model changes or teleports over 2 m. Scalar collision radii use the
largest world basis scale; offsets and bone segments use the full transform. Explicit resets
seed both retained tails from the current upstream pose. Stage/Character integration (#823/#824)
owns clock selection and invoking resets for lifecycle discontinuities; passive Save never
resets spring state. Full integrated/rendered certification belongs to #827.

Prepared spring joints and their descendants are excluded from gameplay Model-node
tracking. Native compilation records these exclusions in the playback catalog, and World
evaluation checks them against the prepared Model. Animation-only prepared assets finalize
without creating GPU geometry buffers.

External VRMA playback uses the same sparse clip layers as embedded Model playback.
Compiled catalogs resolve bone channels in the target rig's node space and retain
expression and look-at channel identities. The Stage candidate pins the admitted
animation libraries and verifies their resolved catalogs before composing the pose.
Expression and look-at clip samples follow the layer weights and disposable fades;
node subtree masks filter only skeletal channels, not the non-node VRMA channels.

The World Stage evaluator snapshots logical Stage Node and Anchor transforms before
visiting individual Model occurrences. Model evaluation then resolves IK and gaze
against that immutable target snapshot, using the narrow Model IK evaluator seam
for limb and head-chain corrections. VRM look-at runs before node constraints.
The authoritative pose feeds tracked Input Regions; visual-only source overrides
re-evaluate affected constraints from the upstream pose, not from an already
weighted correction. Intermediate IK corrections update joint matrices without
rebuilding geometry bounds at each solver step.

Spring simulation is disposable per realized Model occurrence. Candidate admission
copies retained state, samples each occurrence once across outputs, and publishes
the correction and tail state only after successful evaluation. The nearest
owning Stage Controller supplies the clock domain (Gameplay by default); the
simulation uses world-scaled transforms, and springs are applied after visual
constraints. Passive checkpoint saves leave tails untouched. Restore, accepted
skip, static scrub, remount, and teleport reset to the evaluated upstream pose.
The retained rotation sample is read-only during ordinary output resampling.

## Agent Rules

Keep backend-neutral text/layout/state separate from bgfx submission and platform windowing details.

When changing shaders/materials, update both rendering docs and engine component docs for `SHADER` / `MATERIAL` when authoring data changes.

When changing RmlUi renderer behavior, update rendering docs and `docs/ui/OVERVIEW.md` or the relevant RmlUi doc.
