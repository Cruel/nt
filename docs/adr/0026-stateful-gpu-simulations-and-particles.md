# Stateful GPU simulations, particles and 1D parameter LUTs

Status: accepted design for [Stateful GPU Runtime](../rendering/plans/PRESENTATION_ROADMAP.md#3-stateful-gpu-runtime-field-simulations-particles-curves--tactile-impulses) ([#1004](https://github.com/Cruel/nt/issues/1004), certified on #1018).

Two-dimensional field simulations (`Simulation Surface`) and GPU particle pools
(`Particle Emitter`) share the same persistent MRT float pipeline in
`RenderHost`, backed by raw numeric data Material roles (`simulation` and
`particle-process`) and a dedicated `particle-draw` rendering role. Separating
stateful data roles from color roles lets shaders write signed, unbounded float
values across up to four MRT attachments (`gl_FragData[0..3]`, matching the
WebGL 2 / GLES 3.0 `MAX_DRAW_BUFFERS` floor) with replacement writes and
`POINT | CLAMP` state reads instead of bending the premultiplied-RGBA color
contract in [SHADER.md](../engine/SHADER.md).

## Dedicated persistent pool, view-budget admission and frame atomicity

`FrameSurfaceProducers` enforces one producer per public `RenderSurface` slot
per frame, and the 32 public slots and 96 Stage producer views are already sized
for dual HDR transitions and blurred groups. Sharing those slots or views with
multi-substep ping-pong simulations (`A → B → A → B`) would starve Stage camera
feeds and shadow maps, while raising `BGFX_CONFIG_MAX_VIEWS` above 1,024 would
expand bgfx's per-frame view tables across every project.

Instead, `RenderHost` owns a dedicated 16-slot persistent MRT pool (charged
against the existing 768 MiB `EffectWorkingSet`) and reclaims 64 views from
`native_video_view_capacity` (`168 → 104`) into a pre-Stage Simulation view
band within the existing 1,024-view ledger. Candidate admission validates the
aggregate worst-case substep budget ($\sum \text{maxSubsteps} \le 64$ across
all active non-frozen occurrences; frozen outgoing transition occurrences cost 0
views and continuous mounts count once) and fails atomically on overflow rather
than silently dropping substeps. Up to `240` deterministic `prewarmSteps` run
in topological order on mount, restore, static `sampleTimeMs` scrub and
headless `noveltea render` in bounded simulation-only chunks (`<= 64` views per
silent `bgfx::frame()`), avoiding any single-frame view bottleneck on
multi-emitter Stages.

Preserving [complete-sample frame atomicity](../rendering/RENDERER.md#drawing-a-frame)
requires that a mid-frame failure never corrupt or advance the texture backing
`complete_sample`. Ordinary double buffering (`A → B → A`) overwrites the last
published buffer on substep 2, and a single shared scratch buffer cannot hold
every occurrence's final output simultaneously until frame commit. Therefore
each active persistent slot retains a distinct unpublished final buffer
alongside its untouched published read buffer while multi-substep intermediates
ping-pong through shared transient MRT scratch storage reusable between
occurrences (with published, unpublished and transient scratch storage all
charged against the 768 MiB working set). Published buffers swap to their
unpublished final buffers only after the entire frame's simulation and Stage
passes succeed. Candidate admission likewise allocates separate candidate slots
(counted during overlap) so failed candidates leave live published buffers
untouched.

## Float capability tiering, linear filtering and half-float precision

Internal simulation and particle state buffers prefer `RGBA32F` MRT attachments
with `POINT | CLAMP` reads, falling back automatically to `RGBA16F` when only
half-float color attachments are supported. Because `bgfx::isTextureValid` does
not establish hardware linear filterability on float textures, `RenderHost`
separates renderability from linear filterability: internal state reads always
use `POINT | CLAMP`; `s_paramLut` always uses `RGBA16F` (core linearly
filterable on WebGL 2, GLES 3.0, OpenGL 3.3 and Metal) with normalized `RGBA8`
fallback; and any `Simulation Surface` bound by a consumer requesting
`filter: linear` conservatively selects `RGBA16F` unless an explicit backend
capability signal or verified sampling probe establishes `RGBA32F` linear
filtering (falling back to `POINT` with one deduplicated warning only if
`RGBA16F` linear filtering is itself unavailable).

On drivers exposing neither float nor half-float framebuffer rendering, the
runtime skips simulation/emitter stepping, emits one deduplicated warning,
binds a 1×1 zero texture to `Simulation Surface` consumers and draws zero
particles. We deliberately omit bit-packed `RGBA8` preset paths, authored
fallback texture fields and CPU particle-shader mirrors so custom and built-in
shaders keep one portable GPU contract.

Because naive binary16 age accumulation stalls at 16 s at 144 Hz, exceeds 10%
drift at 52 Hz / 16 s and stalls small per-step displacements at large
coordinates, the `RGBA16F` fallback tier carries an explicit supported
precision envelope (`fixedFps` in `[15, 60]` Hz, particle `lifetime <= 16 s`
with `<= 10%` cumulative lifetime error beyond one tick of quantization via a
precision-safe accumulation strategy across every integer frequency in
`[15, 60]` Hz, and `localSpace: true` with per-substep displacement exceeding
`0.5 × ULP(|coord|)`), verified directly by forced-`RGBA16F` tests.

## Compute-ready particle bus and dedicated `particle-draw` role

`Particle Emitter` standardizes a 16-byte-aligned 3-`vec4` (`state0..2`) bus:
`(pos.xyz, age_sec)`, `(vel.xyz, lifetime_sec)`, and
`(rotation_rad, scale, seed_or_color_t, custom_or_frame)`. Custom
`particle-process` shaders implement `nt_particle_spawn` and `nt_particle_step`
via `engine:/nt_particle_process.sh`, and `shader_compiler` statically rejects
fragment-only intrinsics (`dFdx`, `dFdy`, `fwidth`, `gl_FragCoord`, `discard`)
so the same author hooks can later target a localized WebGPU compute backend
without shader rewrites.

Particle rendering uses a dedicated `particle-draw` role (`shaderOutput: sdr |
sdr-and-linear-hdr`) instead of overloading `engine-2d` or `engine-3d`. Both
existing scene roles already occupy high sampler stages (video alpha, Visual
Mask, deformation weights, shadow maps and skinning) and carry vertex/main
rewriting rules tailored to sprites and models; a dedicated role avoids sampler
collisions and isolates quad-pool `texture2DLod` fetching cleanly.

## Conditional `s_paramLut` strip texture inside 16 sampler stages

Inline `Curve` and `Gradient` Material parameters bake into one renderer-owned
`128 × N` 2D LUT strip texture (`s_paramLut`, `RGBA16F` with normalized `RGBA8`
fallback, `CLAMP | LINEAR`) per occurrence, while each parameter keeps a single
physical `vec4` uniform packing `(rowV, minVal, maxVal, active)`. This avoids
author uniform arrays and spends only one sampler stage regardless of how many
curves or gradients a Material declares.

To preserve existing custom shader contracts (where `engine-2d` permits author
stage 12 and `engine-3d` permits author stage 10), `s_paramLut` is reserved
**conditionally only when a Material declares at least one `Curve` or `Gradient`
parameter**, diagnosing any collision with an author sampler on that stage at
compile time. Because `engine-3d-mtoon` already uses all 16 stages (`0..15`)
guaranteed by WebGL 2 / GLES 3.0, `s_paramLut` is explicitly disabled on
`engine-3d-mtoon`.

## Occurrence isolation, disposable state and native previews

`Simulation Surface` outputs are addressed by explicit local node path or
declarative `CompositionContract.surfaces` export name, ensuring multiple
mounted Composition instances run isolated simulations with validated acyclic
chaining (each consumer reading the producer's final settled tick state).
Simulation buffers, particle pools, local pointer uniforms (derived from
existing bounded geometry or explicit `interactionBounds`), bounded
`Spatial Impulse` queues (retained across zero-substep accumulator frames,
dropped on explicit pause or `timeScale = 0`) and `ReactiveSpring` velocity
kicks are strictly `Disposable`: passive Save leaves live state untouched
(following [ADR 0017](0017-humanoid-characters-vrm-vrma-mtoon.md)), while Load,
Rollback, Semantic Skip and remount reset buffers cleanly from durable
declarations, `StageParameterState` (`rateScale`, `speedScale`, `timeScale`)
and sparse optional `particleEmitting` state on `stageNodes`. Outgoing Room
transitions retain frozen last-stepped textures until transition end. Stateful
Material and Stage previews run exclusively through native
`FocusedPreviewPresenter` (and `noveltea render material --prewarm`) rather
than duplicating a second WebGL 2 simulation runtime in TypeScript, preserving
[ADR 0004](0004-native-editor-viewport-authority.md).
