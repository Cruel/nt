# Renderer

How an accepted snapshot becomes pixels: the modules, the order of a frame, surfaces and views, and the
rules for failure. For coordinates, raster sizes, scaling and capture, see
[Reference resolution](REFERENCE_RESOLUTION_AND_PRESENTATION_SPEC.md).

## Modules

`Renderer` (`engine/include/noveltea/renderer.hpp`) is the only renderer type the engine uses. Behind it,
in `engine/src/render/bgfx/`:

| Owner | File | Job |
| --- | --- | --- |
| `Renderer` | `bgfx_renderer.cpp`, `bgfx_renderer_submission.cpp` | facade, shared state |
| `RenderHost` | `render_host.cpp`, `render_surface_pool.hpp`, `simulation_surface_pool.cpp` | device, reset, frame submit, surface leases, simulation state, capture, joint and morph buffers |
| `GeometrySubmission` | `bgfx_geometry_submission.cpp` | quads, clipping, Canvas admission and replay |
| `StageSurfaceExecutor` | `bgfx_stage_surface_executor.cpp`, `bgfx_stage_simulation.cpp` | simulation admission and stepping, and surfaces drawn before the screen: World cameras, flattened groups, shadows, Layout panels |
| `WorldComposition` | `bgfx_world_composition.cpp` | world raster, transitions, postprocess |
| World mesh | `bgfx_world_mesh.cpp` | indexed World geometry |
| Material binder | `bgfx_material_binder.cpp` | uniforms and samplers for every Material role |
| Loading | `bgfx_typed_asset_loader.cpp`, `bgfx_shader_loader.cpp` | textures, masks, model buffers, programs |
| Video | `native_video_texture.cpp`, `web_video_texture.cpp` | decoded frames to textures |

Rules:

- These are private parts of `noveltea_engine`. An extracted module gets the exact services it needs,
  never a full `Renderer` or `Engine`.
- No module reads Room, Scene or session state, or publishes a frame.
- Shipped code loads compiled shaders. It never compiles source.
- Production draws borrow leased assets. A missing required asset is an error, not a reason to load
  it during the frame.

## Stage realization

`StagePresentationBackend` (`engine/src/stage_presentation.cpp`) turns Stage snapshots into drawable
frames. It alone accepts, publishes and retires them, and chooses the sample used for input. Helpers in
`engine/src/stage_realizers.hpp` build parts of a candidate frame:

- **Canvas** (`stage_canvas_realizer.cpp`): painter order, flattened groups, output batches
- **World** (`stage_world_realizer.cpp`): meshes, models, lights, shadows, camera passes
- **Sprite** (`stage_sprite_realizer.cpp`): images, animation, video, Material binding; shared by the
  other three
- **Layout surface** (`stage_layout_surface_realizer.cpp`): a panel's image and its Material

A helper may not commit a frame, keep a revision, or receive the `Engine` or `Renderer`. Retained frames
own their asset leases, so a transition can still draw its old side.

`StageTransitionBackend` (`engine/src/stage_transition.cpp`) samples running operations over retained
frames. `engine/src/stage_input.cpp` turns pointer input into Stage hits.

## Accepting a snapshot

`RuntimePresentationBridge` calls the backend bound in `engine/src/engine.cpp`
(`bind_snapshot_backend`). Everything that can fail happens before the commit:

1. Build a candidate Stage frame and list its surfaces.
2. Check producer, view and effect memory capacity with `validate_stage_surface_passes()`.
3. Prepare hidden Layout documents, panel images and the operation's start and end frames.
4. Reserve Canvas geometry with `admit_direct_canvas()` and capture a replay.
5. Draw the surfaces into scratch targets.
6. Commit asset leases, then publish the Stage, Layouts and input together.

If a step fails, the candidate is dropped and the old frame, documents, leases and pointer capture stay.
Resizing (`resize_stage_presentation()`) and focused previews (`admit_focused_stage()`) follow the same
pattern. An identical snapshot and viewport does no resource work.

## Drawing a frame

`Engine::render()`:

1. Sample transitions, Reactive Drivers and automatic animation.
2. Prepare World surfaces, shadows and panels. Shadows and panels come before the cameras that use
   them.
3. Draw the world at world raster size, then scale it into the game viewport.
4. Draw `WorldOverlay` Layouts, then world postprocess.
5. Draw `GameUi`, ActiveText, menus and modals at native size, then full-viewport postprocess.
6. Draw debug UI over the whole host surface.

During a whole-world transition, each side gets its own scene with its own overlays before they are
blended. Fades need only one scene; camera transitions need none.

If a live sample fails, the last complete image and its matching input sample are used again. Never show
part of a surface. Each frame keeps its last complete draw plan in `RealizedStageFrame::complete_sample`,
because a Canvas also moves the feeds, masks and groups it samples. `restore_complete_stage_sample()`
(`engine/src/host/stage_draw_plan.hpp`) draws that plan again. A remount, Camera change, new dependency
context or resize publishes a new frame with new surfaces, so an older image can never stand in for it.
Without a complete sample the frame is rejected.

### World order

Opaque, masked, transparent with depth write, then other transparent. Transparent draws sort far to
near; MToon queue offsets are applied before distance. Outlines are drawn only by the camera pass, never
into shadows. Models, meshes and panels share this order.

### Canvas batching

Up to 2,048 neighbouring quads merge into one draw when they use the default shader and the same
texture, sampler, clip, view and Blend Mode. Materials and alpha masks end a run. Never reorder quads to
merge more.

### Blend Modes

`stage_blend_state()` (`bgfx_material_binder.cpp`) turns a
[Blend Mode](../architecture/SPATIAL_STAGE_CONTRACTS.md#compositing) into blend factors for both spaces.
Each mode is one draw and never reads or copies the backdrop, so Stage shaders must output premultiplied
color. World draws that do not blend ignore it. An MToon outline uses the mode of its Mesh; highlights
always use `normal`.

### Group frames, clips and grading

- `resolve_canvas_frames()` (`canvas_frames.cpp`) gives each flattened group its frame. With
  `flattenBounds`, a group's pass viewport is that rectangle and its composite is a full 0–1 UV quad at
  the projected corners.
- `QuadCommand::clip` is in the batch's logical coordinates. `QuadClipMap` turns it into top-left raster
  pixels, rounded to the nearest edge. bgfx scissors are top-left on every backend: do not flip again.
- Canvas grading uses separate programs (`graded_quad`, `graded_world_mesh`), so ordinary draws pay
  nothing. Engine3D fragments grade in their shared output through `u_colorGrade`.
- Engine-controlled quad effects use `s_emissionMask` at 12, video alpha at 13, Visual Mask at 14
  and deformation weights at 15. Emission alone selects the graded program. This includes World
  Visuals and surface-backed Meshes. Custom Engine2D fragments keep sampler 12.
- Primitive Meshes without a Material or surface use the artwork branch of `engine_3d_unlit`.
  Bind the numeric Emission Mask or neutral white at 4 on every draw. The Material branch keeps
  its own sRGB emissive texture. Quad and primitive artwork add Compositing light to graded
  straight linear RGB before premultiplication.
- A Visual Mask on Canvas uses `masked_quad`, which also grades. Unlit World draws use
  `masked_world_mesh`. Engine3D fragments test `u_visualMask` first, so unmasked draws never fetch.
- `pack_visual_mask()` maps the UVs the vertices carry, after surface orientation, to mask UVs. Local
  World masks use the position instead, except on a deformed plane, where the mask moves with the artwork.
- A live mask names its surface in `VisualMaskDraw::surface`. `resolve_visual_mask()` swaps in the texture and
  applies `RenderHost::surface_uv()` once, so authored rows stay top-left on every backend. The surface
  counts as an input of the draw for ordering.
- A color matrix or mask on a program with a custom fragment fails with
  `stage.color_matrix_custom_fragment` or `stage.visual_mask_custom_fragment` before anything is drawn.
  A mask without a resident image fails with `stage.visual_mask_missing`. Emission reports
  `stage.emission_material` for incompatible Materials and `stage.emission_mask_missing` for
  missing mask textures.

### Blur

`compose_canvas_groups()` turns a blurred group into one producer with a `StageSurfaceEffect`, and
`filter_stage_surface()` (`bgfx_stage_surface_executor.cpp`) runs it with `stage_blur`.

- Views: scratch render, horizontal, vertical, promotion. Resampling is part of the horizontal step. A
  group with a Material, color matrix or emission adds one full-size view before the filter, so that it is shaded
  once and sharp.
- Two intermediates per blur. The shading and vertical steps share the first; no step samples its own
  target, and the public image changes only at promotion.
- The projected radius in raster pixels picks the resolution: full through 8, half through 16, quarter
  beyond. Content is drawn at no more than one texel per raster pixel, with a clear margin around the
  footprint. A group with its own Material first fills its whole scratch, so the Material sees 0–1 UVs.
- `stage_blur_demand()` (`stage_blur.hpp`) gives the views, leases and bytes for a radius range. The
  smallest reachable radius sets the intermediate size. Use `unbounded_stage_blur` when no tighter range
  is proven. Groups in a bounded frame always reserve full size, because a pose or camera can shrink
  their projected radius.
- `Group::blur_range` is what stays reserved and `blur_radius` is the current sample. A zero sample skips
  the filter work and keeps the reservation. `stage_blur_writers()` names the groups that something
  may blur while the revision is shown; they reserve `unbounded_stage_blur`. A blur motion on a group
  without that reservation fails at its start (`stage.motion_blur_unreserved`).

### Deformation

- The displacement travels in `QuadCommand::deformation` as fractions of the drawn quad. The quad's
  corners stay undeformed, so transitions and group frames may move them afterwards.
- `deformed_program()` pairs the fragment already chosen, built-in or custom, with `vs_deformed_quad` or
  `vs_weighted_quad`. Undeformed draws keep their programs and never fetch weights.
- Weights are the vertex sampler `s_deformWeights` at stage 15: linear, clamped, mip 0. They need 16
  samplers and vertex texture access (`supports_deformation_weights()`).
- `reject_deformation()` runs before anything is drawn. Codes: `stage.deformation_custom_vertex`,
  `stage.deformation_grid_missing`, `stage.deformation_weights_missing` and
  `stage.deformation_weights_unsupported`.
- World Visuals and planes carry the same data in `WorldMeshCommand::deformation`.
  `pack_world_deformation()` turns it into local metres. The camera, MToon outline, shadow and editor selection passes all bind it through
  `deformed_*` vertex programs, which share `noveltea_displacement()` with Canvas. World programs
  always sample the influence, so an unweighted draw binds white.
- Engine3D stage 15 holds `s_skinMatrices` or `s_deformWeights`, never both. A deformed draw must not
  call `bind_model_skin()`, or the identity matrices would replace its weights.
- Lit planes rebuild their normal and tangent from the neighboring grid points, one-sided at the borders,
  and fall back to the flat frame where the surface folds to nothing.
- `reject_world_draw()` is the World version of the check. It also refuses a program that declares more
  samplers than the device has (`stage.world_sampler_limit`), with or without shadows.
- A weighted transform packs its slots into the same `u_deform` array, and `u_deform[1].w` selects it.
  It stays in the plane, so the normal is kept and only the tangent frame follows.
- Bend, wave and displacement map travel as a `CurveSample` in the same array, with `u_deform[1].w` from
  2 to 4. `sample_deformation()` turns directions, tilt and channel choice into plain displacement axes,
  so the shader does not know them. Their z is in local metres and Canvas drops it. Expand is a weighted
  transform with one slot, so it also keeps the plane's normal.
- A displacement map reads `s_deformWeights` once, at its own UV, for both movement and alpha.
- `reach` bounds every phase and influence. A bend's reach is the chord of its whole angle at the
  farthest corner, so it holds for every falloff.
- Mirrored slots turn over the winding of only a part of a plane, which face culling cannot follow.
  `mirrored_plane_front()` decides once per camera or light which side shows, and those draws disable
  culling. `u_alphaParams.w` of ±2 tells the lighting the same answer.
- World planes are not frustum-culled, so displacement needs no extra bounds.
  `canonical_interactable_visible()` is a gameplay rule and uses the flat shape.
- `RealizedStageFrame` keeps one clock start per Stage occurrence, so every output samples one time.
  `output_clocks` does the same per mount for output passes, and `sample_output_postprocess()` evaluates
  their facets each frame. `reset_output_clocks()` runs on session replacement and Semantic Skip.
- A focused preview prepares its Stage before its environment commits.
  `Renderer::bind_candidate_presentation()` sizes that Stage's surfaces from the coming environment, so a
  first sample matches later ones.

## Surfaces and views

- A `RenderSurface` is a lease with a generation number. The pool holds 32. A released surface cannot be
  used by accident, because its generation no longer matches.
- Surfaces are RGBA8 with premultiplied alpha (4 B/px); HDR scratch and private intermediates use
  linear RGBA16F (8 B/px, single-sampled). World cameras add depth; ordinary Canvas HDR outputs
  allocate no depth buffer.
- Canvas outputs with `colorPipeline: hdr` draw into private single-sample linear RGBA16F scratch
  using per-draw `u_outputPipeline`, decode straight sRGB once, then resolve with `hdr_resolve`
  (Stage curve + sRGB encode + transparent premultiplied resolve) into the public premultiplied
  RGBA8 surface. SDR Canvas outputs stay on the existing path with no float targets or extra passes.
- A flattened group of an HDR output sets `StageSurfaceEffect::keep_linear`. Its scratch, blur
  intermediates and own surface are RGBA16F, and its promotion is a plain copy, so its parent reads
  linear light and only the output resolves. `allocate_stage_group_surface()` falls back to RGBA8,
  and the lease's `format` decides whether that group can be linear. `u_outputPipeline` tells a
  shader when its source is already linear and when Screen or Multiply needs source RGB clamped.
- World outputs with `colorPipeline: hdr` use the same executor with a depth buffer. PBR and toon
  draws leave tone mapping and sRGB encoding to the resolve, so lighting and Engine3D emission above
  white blend in linear light and the Stage curve runs once. Depth testing and transparent sorting are
  unchanged. The mode is set per draw, so an SDR sibling output shares the same Material program.
  HDR scratch stays single-sampled when World MSAA is on; the SDR fallback keeps MSAA.
- Unlit World draws decode in the fragment for an HDR output. World Visuals, primitive Meshes without a
  Material and live surfaces hold display-referred sRGB; imported Models and Engine3D Materials sample
  textures that the hardware already decoded. A surface recovers straight RGB, bounded to 1, before it
  decodes. Color Matrix, tint and blending then work in linear light, and Visual Masks always read the
  stored channels. `Engine3DMaterialInputs::blend_mode` and `set_output_pipeline()` pass the Blend Mode
  only for a draw that blends, so Screen and Multiply bound their source and opaque draws keep values
  above one.
- Both Canvas and World bind highlights as HotspotOverlay draws. Presets use their `_linear`
  fragments in HDR. Authored hotspot fragments retain their display-color contract.
- HDR grading and emission use high precision. The renderer limits premultiplied light to 65504
  per channel at half-float storage boundaries. It also bounds samples before processing a group,
  extracting bloom or resolving the scene because additive blending can exceed that limit.
- MToon fill, matcap, rim, emission and outline color follow the same rule. The primary and hull draws
  of one Material take the pipeline of the output they are drawn for. Vertex programs do not read it,
  so skinned, morphed and deformed silhouettes match in camera, depth and shadow passes of both
  pipelines. Overlapping blended tiers mix differently from SDR, because HDR blends in linear light.
- `bloom` adds seven views between the HDR scene and its resolve: a fused extraction and reduction,
  three reductions, and three upsamples that add into the next larger level. The four RGBA16F levels
  start at half size, round up and occupy private intermediates 2–5; 0–1 stay with the SDR chain.
  `fs_bloom_extract.sc` applies the knee to each texel before filtering, so it filters by hand and
  must not use a linear sampler. Each reduction is capped at a quarter of the largest half float, so
  the additive levels cannot overflow. `bloom_resolve` replaces `hdr_resolve`: the brightest halo
  channel becomes the coverage of empty pixels. An output without bloom, or one that fell back to
  SDR, reserves none of this. `StageSurfaceEffect::inspection` publishes the extraction, the
  halo or the HDR intensity instead of the picture, for local inspection only.
- `Renderer::draw_stage_output_inspection()` serves the editor's
  [output inspection](../editor/preview/STAGE_VIEWPORT.md#output-inspection). It runs after the public
  graph, draws one output's pass again into a private image and reuses that frame's shadow maps. Camera
  feeds and Visual Masks have already sampled the public images. When it fails, only the inspection is
  lost. `stage_output_cost()` reports views and bytes from the allocations that admission charges.
- `RenderHost::probe_hdr_capability()` checks native RGBA16F 2D sampling, framebuffer support,
  texture validity with linear clamp flags and attachment/size limits without requiring MRT,
  indexed blending, float32 blending or HDR MSAA. Unsupported devices fall back to SDR with a
  deduplicated `stage.hdr_fallback` warning and visible requested/effective diagnostics, while still
  rejecting incompatible reachable custom fragments (`stage.hdr_incompatible_material`).
  The renderer loads the required resolve and bloom programs on first use. Missing programs fail
  admission. SDR fallback skips bloom and the extra resolve view before a chain, so a single pass
  needs only one private RGBA8 intermediate.
- A surface must be produced in an earlier view than the one that samples it. Feedback, undeclared and
  out-of-order reads are errors. Stage Output postprocess chains reserve one view per pass and
  alternate between up to two private RGBA8 targets before the single output promotion. Empty chains
  preserve the ordinary Canvas and World paths. A failed pass leaves the published output and its
  matching input sample available under Stage continuity.
- Stage producers draw to scratch, optionally through up to six on-demand private intermediates keyed
  by format, extent, depth and sample count, then copy the finished image to the public surface.
- Reuse targets only when format, extent, depth and sample count match, without mid-frame aliasing.
- A Stage [camera feed](../architecture/SPATIAL_STAGE_CONTRACTS.md#camera-feeds) counts toward the effect
  memory limit below. `allocate_stage_output_surface()` checks the bytes before it allocates, including
  the image being replaced.

bgfx views are fixed ranges, declared in `bgfx_renderer_internal.hpp`:

| Views | Use |
| --- | --- |
| 0–103 | native video conversion (104) |
| 104–167 | simulation substeps (64) |
| 168–183 | shadows (16) |
| 184–663 | Layout panels (24, with 20 views each) |
| 664–759 | Stage producers (up to 24, sharing 96 views) |
| 760 and up | world, transitions, UI planes, postprocess, debug |

`StageProducerLedger` (`stage_producer_schedule.hpp`) reserves the Stage range for planning, preflight
and drawing alike:

- An ordinary producer takes two views: scratch, then promotion. A filtered one sets
  `StageSurfacePass::effect` and adds one view for every filter, downsample or upsample step.
- A fully processed output takes 14 views: scene, four reductions, three upsamples, resolve, four chain
  passes and promotion. A blurred group takes four, or five with a Material, Color Matrix or emission.
  Two endpoints with a full World, a full Canvas and four shaded groups each take exactly 96.
- The whole graph is reserved before anything is published. Asking for a surface again in the same frame
  reuses its interval. The scratch slot belongs to the producer and is not derived from its views.
- `validate_stage_surface_passes()` charges every pass, including both transition endpoints. Preflight
  declares images that are already complete at view 663, at no cost.
- `EffectWorkingSet` limits surfaces with an `effect`, plus Layout panels (color, scratch and optional
  Material target and scratch), to 768 MiB, or to the GPU memory the driver reports when that is
  lower (Vulkan, Direct3D 12 and NVIDIA Direct3D 11; OpenGL and Metal report none), using checked
  arithmetic to count RGBA8 (4 B/px), RGBA16F (8 B/px), depth separately, MSAA and resolve storage,
  intermediates, simultaneous endpoints and revisions that are still leased. Ordinary surfaces,
  assets and idle targets are not counted. Rejections report demand, limit and contributors.
  Layout panels reserve from the 24-slot panel band across overlapping frames and reject candidates
  over budget or beyond `maxTextureSize` / 8,192 per axis / 16,777,216 pixels before allocation.
- Each limit has its own error: `stage.surface_pass_capacity` (producers),
  `stage.surface_view_capacity`, `stage.surface_view_unavailable` (device),
  `stage.effect_memory_capacity`, `stage.scratch_capacity`, `stage.transient_capacity` and
  `render_surface.pool_exhausted`.

### Persistent simulation state

`RenderHost` owns a second pool for stateful GPU passes
([ADR 0026](../adr/0026-stateful-gpu-simulations-and-particles.md)): `SimulationSurfacePool` has 16 slots
of one to four float attachments and never uses the 32 public surfaces. `noveltea/render/simulation_surface.hpp`
has the types and `Renderer` the entry points. A Project without simulations allocates none of this.

- **Admission.** `admit_simulations()` takes the complete next active set and returns leases. New slots are
  allocated beside every slot that is still leased, so a refusal changes nothing. The sum of
  `max_substeps` over the set must fit in 64 views (`stage.simulation_view_capacity`); a continuing
  occurrence counts once. `activate_simulations()` then freezes every slot outside the set: a frozen slot
  keeps its image, costs no views and cannot be stepped.
- **Memory.** Each slot holds published and unpublished buffers. Slots, candidates in overlap and shared
  scratch are all charged to `EffectWorkingSet`.
- **Stepping.** `step_simulations()` reserves the whole batch in the Simulation band. Intermediate substeps
  alternate between two scratch sets shared by occurrences of the same extent, format and attachment count.
  The last substep writes the unpublished buffer. The binder supplies uniforms, textures and the program;
  the renderer supplies the target, geometry and unblended writes.
- **Publication.** `end_frame()` swaps every stepped slot, or none. It commits only when a live Stage draw
  completed and nothing failed. A failed substep, failed or retained Stage draw, or
  `discard_simulation_frame()` discards the frame, and `simulation_texture()` returns the published image
  again at once, so a replayed `complete_sample` sees its original state. Call `discard_simulation_frame()`
  when a frame replays a complete sample without a failed draw. The callback passed to
  `step_simulations()` receives the same decision exactly once: advance clocks, input queues and spawn
  cursors there, not when stepping.
- **Prewarm.** `prewarm_simulations()` runs up to 240 steps per occurrence between frames, in chunks of at
  most 64 views. Each chunk is a `bgfx::frame()` that flushes without presenting. It refuses to run between
  `begin_frame()` and `end_frame()`, because the flush would submit a partial frame.
- **Unwritten state** reads as a 1×1 zero texture, so state shaders must use normalized coordinates.

Storage is chosen per slot by `select_simulation_storage()`, which keeps rendering and filtering support
separate:

| Consumer | Order of preference |
| --- | --- |
| point | RGBA32F, RGBA16F |
| `filter: linear` | filterable RGBA32F, filterable RGBA16F, then the point order with one warning |

bgfx cannot report whether a float format can be filtered, and `isTextureValid()` does not imply it. The
renderer therefore treats RGBA16F as filterable and RGBA32F as not. State reads always use point sampling
with clamping. A device that cannot render to either format, or lacks the attachments, allocates and steps nothing, warns once
and gives consumers the zero texture. `set_simulation_capability_for_test()` forces any tier.

#### Particle pools

A Particle Emitter uses a simulation slot with three attachments. Its extent is the smallest
near-square that holds `maxParticles`. Emitters therefore share the 16 slots and 64 step views with
Simulation Surfaces.

- `SimulationStepProgramRequest::Particles` carries the spawn window, capacity, emitter transform and age
  unit. `particle_age_unit()` is `1 / fixedFps` for RGBA16F and 1 for RGBA32F, which keeps age exact in half
  floats. Shader headers convert both to seconds.
- All emitters share one static quad buffer that grows to the largest capacity. A draw submits six indices
  per slot, and the vertex shader collapses dead slots.
- State textures are resolved when the draw is bound, so it shows the steps of the current frame. An
  emitter without a pool keeps its draw command, submits nothing and succeeds.

A new pass needs both a free surface and a view range. The build must allow 1,024 views; startup checks
this. Each RmlUi plane needs one unbroken range.

## Materials

Every Material role outputs premultiplied RGBA. The renderer owns the reserved samplers and the pipeline
state of each role; both come from `engine/contracts/materials.json`. The binder sets every sampler on
every draw, so a texture from an earlier draw cannot leak in. See [Shader](../engine/SHADER.md) and
[Material](../engine/MATERIAL.md).

## Model deformation

`RenderHost` prepares joint matrices and morphs once, before the World passes, and cameras and shadows
share them. A morph buffer belongs to one occurrence, Node and geometry, and is reused when the Stage
revision changes. Never overwrite a buffer that was already used in the same frame, because the other end of
a transition or another camera may still draw from it. Rigid models keep fixed buffers. The rest is in [Models](MODELS.md).

## UI and text

- RmlUi draws through the separate `rmlui-bgfx` package. Fix general renderer problems in that
  repository; only the adapter, `engine/src/ui/rmlui/rmlui_bgfx_noveltea_adapter.cpp`, belongs here.
- RmlUi draws over the world without clearing it (`preserve_backbuffer`).
- `--rmlui-snap`, or `?rmluiSnap=` on Web, sets pixel snapping to `none`, `geometry`, `text` or `all`
  for comparison. The default is `all`.
- `StageImageElement` shows a completed Stage output inside RmlUi, with its own crop, flips and fit. It
  has no RML tag yet, so only engine code can create one. `BgfxRenderInterface::issue_stage_image()`
  returns a token for one context and one leased RGBA8 output, and the element compiles it through
  the private shader name `kStageImageShader`. RCSS `shader()` cannot reach that name. Each display is
  one draw in the UI's own pass, so clipping, stencil, transforms, layers and order work as for any
  other element. `RenderHost::sampler_texture()` resolves the lease when the draw is submitted. A
  missing, stale or unproduced image draws nothing and does not fail the UI frame.
- ActiveText is drawn by the engine after the UI. RmlUi only supplies its box. See
  [Text](TEXT_IMPLEMENTATION.md).

## Quality options

Set the environment variable `NOVELTEA_WORLD_MSAA_SAMPLES` to `2` or `4` for multisampled World cameras
in native players. Other or unsupported values use one sample. It does not affect Canvas, shadows or
RmlUi, and is not saved in a project.

Images use linear filtering with mipmaps, or nearest for pixel art. Scaling the finished world is always
linear.

## Checking a change

Run `noveltea_render_backend_tests` first. For pixels, run the matching CTest:

- `noveltea_world_presentation_readback_verify`
- `noveltea_world_transition_readback_verify`
- `noveltea_postprocess_scope_readback_verify`
- `noveltea_texture_sampling_readback_verify`
- `noveltea_presentation_readback_verify` (viewport fitting)

`noveltea_stage_image_witness` checks Stage images inside RmlUi, and its `_reference` variant repeats
that on the other rmlui-bgfx render path. `node scripts/web-smoke.mjs --stage-image-only` runs the same
checks in a browser against a `web-debug` build.

Each readback test checks an image made by the test of the same name ending in `_capture`, so select both. To look at a change, use
`noveltea render stage <id> --output stage.png` ([CLI](../editor/CLI.md)) or the sandbox with
`--demo all`. For performance, see the
[2D performance gate](../build/SPATIAL_QUALIFICATION.md).
