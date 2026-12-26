# Visual Compositing and Grid Deformation

[Specification #905](https://github.com/Cruel/nt/issues/905) covers implementation issues #906–#923.
[V2 qualification](https://github.com/Cruel/nt/issues/924#issuecomment-8089071179) remains incomplete.
The acceptance gates below apply to #905. Later renderer work raised the shared admission limits.

Design record for [Spec 1 of the presentation roadmap](PRESENTATION_ROADMAP.md#1-visual-compositing--grid-deformation). See [ADR 0023](../../adr/0023-stage-node-compositing-and-grid-deformation.md) for rationale, the [rendering overview](../OVERVIEW.md) and [renderer reference](../RENDERER.md) for current implementation details, and [`tests/projects/compositing-deformation-reference/README.md`](../../../tests/projects/compositing-deformation-reference/README.md) for the permanent reference Project. The independent viewport drag-handle follow-up remains tracked in [#925](https://github.com/Cruel/nt/issues/925).

## Authoring boundaries

Register optional singleton Compositing and Deformation attachments through the [Stage Node registry](../../../engine/contracts/stage-node-attachments.json). The generated eligibility rules govern native and TypeScript validation and the Inspector. Keep explicit Canvas `flatten`, shared `gridMesh` geometry and existing transform opacity independent. A node with both a Visual and flatten applies its grid and effects to the group result. Use a child for independent inner effects.

| Target | Compositing | Grid Deformation |
|---|---|---|
| Canvas Visual | Direct | Yes |
| Flattened Canvas subtree | Completed group, including Stage Text | Yes |
| Canvas container without flatten | Child clipping only | No |
| World Visual or billboard | Direct, preserving World Visual Material restrictions | No |
| Transparent World Mesh | Direct | Plane only |
| Opaque or alpha-tested World Mesh | Existing depth and coverage policy | Plane only |
| Model, LayoutSurface, runtime UI | Outside scope | No |

Future Particle Emitters reuse the Compositing attachment. Keep 3D subtree isolation deferred.

## Compositing

For SDR outputs, composite both Canvas and World in the existing display-referred target space. HDR Canvas outputs run the same order in linear light, as [Linear HDR](#linear-hdr) describes. Apply grading after shading and any existing display encoding, then blur, mask, opacity and blending in that same domain. Keep intermediate color surfaces premultiplied RGBA8. Do not add a decode/encode round trip or move World tone mapping. Linear data sampling for masks and weights is independent of this color policy. As and Ad denote source and destination alpha. Use these one-draw factors.

| Mode | RGB source / destination factors | Alpha source / destination factors |
|---|---|---|
| Normal (default) | ONE / INV_SRC_ALPHA | ONE / INV_SRC_ALPHA |
| Add | ONE / ONE | ONE / ONE, saturating |
| Screen | ONE / INV_SRC_COLOR | ONE / INV_SRC_ALPHA |
| Multiply | DST_COLOR / INV_SRC_ALPHA | ZERO / ONE |

Multiply preserves destination coverage, including empty pixels in a transparent group. Never copy the backdrop for it. Blend state participates in batching. Preserve role-owned premultiplied output, replacement passes and World transparent sorting.

- Apply a node-local rectangular child clip during subtree rendering. Intersect ancestor clips. Use scissor for axis-aligned results and require explicit isolation for transformed clips that cannot be reproduced directly. Exclude the owning drawable from its own child clip. Evaluate the complete ancestor chain, including Cameras. Require isolation up front if admitted motion can rotate or shear a clip out of axis alignment. Reject an incompatible later write atomically and retain the previous valid presentation. Never silently widen the clip to its bounding box or allocate a surprise pass.
- Process shaded artwork or an isolated group in order, applying Color Matrix, Gaussian blur, Visual Mask, output opacity and Blend Mode. Apply each contribution once. Ancestor clips still constrain the output. Group effects require explicit flattening. Direct masks and color grading need no extra Render Surface.
- Apply the 4×5 Color Matrix to straight RGBA. Return transparent black for source alpha at or below 0.000001. Otherwise divide RGB by alpha, transform, clamp each straight component to [0, 1], then premultiply. Each stored RGB channel must lie between zero and the resulting alpha. Expose brightness, contrast, saturation, hue, tint and matrix editing. Bake adjustments into one canonical matrix so Inspector, export and runtime agree.
- One Visual Mask accepts a linear Image Asset or live Stage Output surface. Select R/G/B/A (default A) in artwork-local UV or node-local space with offset, scale and rotation. Artwork UVs follow deformation. Read the stored channel directly from a live Render Surface. Its RGB is premultiplied, so half-transparent white contributes 0.5 through the red channel. Do not unpremultiply for mask sampling. **Outside the transformed mask rectangle assign raw sample 0, then invert if requested, then evaluate coverage.** An inverted offset mask can cut a hole while keeping its surroundings visible. This rule precedes sampler addressing.
- Continuous mode uses the resulting value x directly. Threshold mode uses `step(t,x)` for zero feather or `smoothstep(t-f/2,t+f/2,x)` for positive feather. Defaults are continuous, inversion off, t = 0.5, f = 0. Multiply premultiplied RGB and alpha together. Keep Video Alpha Masks and Input Region sampling independent.
- Blur uses a separable Gaussian with radius 0–64 logical pixels. Filter premultiplied RGBA, expand working bounds by the footprint, sample transparent beyond isolated content and allow half/quarter resolution. Static zero costs nothing extra. For animated blur reserve the maximum admitted demand before publication and bypass filter work at zero.
- Use a truncated Gaussian with sigma equal to one third of the radius and normalized symmetric weights. Choose full, half or quarter resolution for projected radii up to 8, up to 16 or above 16 raster pixels respectively. Preserve the logical footprint at every scale. For dynamic writers reserve the worst simultaneous demand over the reachable range, including resolution changes. Use the entire 0–64 range when a tighter bound cannot be proved.

### Linear HDR

An output with `colorPipeline: hdr` keeps the order, views and reservations above, with these differences.

- Decode display color to linear light once. Recover straight RGB first for a premultiplied SDR source. Never decode an isolated group, which already holds linear light. Masks, weights and video alpha stay numeric.
- The Color Matrix works on straight linear RGBA. It floors RGB at zero, keeps values above one and clamps alpha.
- Add sums RGB with source-over alpha. Screen and Multiply clamp straight source RGB to [0, 1] before premultiplication. No mode clamps the destination.
- Group surfaces, scratch and blur intermediates are RGBA16F at 8 B/px, twice the SDR cost for the same views.

## Textures and shaders

Extend [Material contracts](../../../engine/contracts/materials.json) with per-slot linear/sRGB, straight/premultiplied interpretation and sampling policy. Preserve existing role-specific inputs, including Engine3D color semantics and premultiplied surface sources. Ordinary non-Model slots retain linear sampling by default. Masks and weights are linear. No new data classification or import conversion. Distinguish GPU realizations only for differences in physical data or creation flags such as color decoding, mip chain and upload format. Alpha interpretation and per-draw settings alone share identical uploads. Preserve required CPU coverage.

- Engine3D retains stages 0–4 for base/PBR, 5–10 for MToon or compatible custom slots, 12–14 for shadows. Reserve 11 for `s_visualMask`. Stage 15 declares exactly one of `s_deformWeights` and `s_skinMatrices` when needed, selected by mutually exclusive programs. Engine2D uses 14 and 15 for mask and weights respectively. Validate collisions across reflection, contracts, preview and runtime. Update affected custom assignments atomically.
- Reserve both Engine2D slots together in #910, leaving stage 15 inactive until #915. Dispatch renderer-owned samplers by semantic. Only actual shadow samplers may enter the stage 12–14 lookup. Check the highest stage used by each program against device limits. Stage 15 requires at least 16 samplers even without shadows. Reject unsupported vertex texture use before submission. Never let an identity skinning fallback overwrite deformation weights.
- Deformation requires the engine vertex path. Permit compatible custom fragment programs with that path. Reject direct automatic Visual Mask or Color Matrix on a custom fragment program, including a custom flatten fragment at the processing boundary. Engine-controlled group effects can process custom-shaded children. Compatible fixed-function blending remains available.
- Cover camera, depth and MToon outline variants within the portable sampler ceiling. Ordinary draws pay no deformation fetches.

## Geometry and animation

Require an explicit grid for Deformation. Allow independent subdivision with 1–255 cells per axis, subject to the vertex limit below. Keep density stable through camera motion. Use normalized artwork UVs independent of cropping and atlas placement. Displace in local logical units on Canvas and local metres on World planes before node transforms and billboarding.

A flattened group using Deformation or a local-space Visual Mask requires explicit group-local bounds with positive width and height. Derive composite geometry and normalized artwork UVs from that stable rectangle. Camera motion, surface allocation size and clipped submission bounds must leave this mapping unchanged. The Inspector can initialize the rectangle once from the current subtree extent. Require finite edges within ±1,048,576 logical units to retain subpixel precision. Check transformed bounds and padding for finite, representable results before raster conversion. Intersect with the target before allocation.

Use 16-bit indices for every grid. Require (columns + 1) × (rows + 1) ≤ 65,535 in all producers and consumers, with 1–255 cells per axis. The largest square is 254 × 254. A 255 × 254 rectangle fits. A 255 × 255 grid reaches index 65,535, reserved for primitive restart on WebGL2. Reject it explicitly. Use transient geometry with checked vertex and index byte demand. Keep one shared node-level `gridMesh` field with registry-driven eligibility for a Canvas Visual, Canvas flatten result or World plane. No per-drawable duplicate fields, 32-bit fallback or partitioner.

One stateless behavior operates at a time. Sway, Bend, Wave and Displacement Map can displace a World plane out of its local XY plane. Each may read one packed linear RGBA weight texture at explicit vertex LOD 0 with linear filtering and clamp by default. Optional influence defaults to full strength. No modifier stack, weight painting or dedicated skeletal 2D runtime. Use linearly filterable, non-sRGB RGBA8 for weight and displacement data. For numerical tangent reconstruction sample one grid step along each local UV axis, using the actual interval and one-sided differences at borders. Clamp data sampling to the texture edge.

| Kind | Inputs and interpretation |
|---|---|
| Sway | Direction, amplitude, frequency, phase, anchor, tilt |
| Bend | Axis, pivot, angle, falloff |
| Wave | Direction, amplitude, wavelength, speed, phase |
| Expand | Pivot, axis scale, strength |
| Weighted Transform | Up to four independent planar slots on both spaces, with XY pivot, translation, scale and Z rotation. RGBA weights blend offsets from rest, retaining residual rest weight below one and normalizing above one. |
| Displacement Map | Signed RGB displacement using 2 × sample − 1, channel mapping, amplitude and UV transform, optional alpha influence in the same texture |
| Interactive Ripple | One analytic disturbance with center, radius, amplitude, wavelength and phase. Parameter or pointer center. Stateful propagation belongs to Spec 3. |

Compute conservative bounds from parameter and weight ranges including pivot, scale, rotation and phase extrema. Expand Canvas submission, group capture, World culling and caster bounds before rejecting geometry. No mandatory padding. Reconstruct lit tangent frames using analytic derivatives or bounded neighboring evaluations, preserving handedness with an undeformed fallback for degeneracy. Share displaced positions across camera, outline and eligible opaque/alpha-tested shadow passes. Blended geometry never casts.

Gameplay Input Regions and visual-alpha picking use authoritative undeformed geometry and original coverage. Pointer ripples use inverse Canvas projection or World ray intersection with the undeformed plane. Resolve one local pointer coordinate per occurrence through the topmost eligible input-admitting viewport. Reuse that sample across every camera, live monitor, shadow and outline pass. Display-only outputs never acquire pointer authority. Use a neutral sample outside the drawable, without a pointer or on static scrub absent an explicit preview pointer. Never generate gameplay signals from visual changes. Apply existing viewport admission, blocking UI and capture rules. An admitted viewport miss does not fall through to a lower camera. Use the undeformed drawable intersection without a new GPU depth or visual occlusion query.

## State and controls

- #915 establishes one typed parameter descriptor contract before #917–#919 branch off. Address a field by attachment, behavior where applicable, optional influence slot and parameter. Declare type, units, valid domain and supported writers once. Native and TypeScript validation and Inspector choices share that authority. Each behavior registers its descriptors when introduced. #920 consumes the contract for persistent and seekable controls, and #921 completes disposable controls and parity. No parallel property lists.

- This spec owns typed numeric Motion Track targets, compatible Reactive Drivers and local Composition input bindings for deformation scalars, vectors and weighted slots, mask threshold, feather and transform, and blur radius. Defer matrix coefficient animation. Blend mode, behavior kind, grid size, shader configuration and mask source identity are structural. Spec 4 owns coordinated input animation and the unified binding UI.
- Support typed Scene sets/tweens, persistent Lua desired patches, disposable Stage Controller writes and explicit permitted commits. Respect Composition privacy, owner scope, finite operation terminal state and [motion](../../adr/0005-declarative-motion-and-composition-contracts.md) and [controller](../../adr/0010-stage-controllers-and-activities.md) precedence.
- Sample once per occurrence across passes. Use gameplay time by default or explicit unscaled time. Passive Save preserves live phase. Load, Rollback and remount reset disposable elapsed time. Semantic Skip settles finite work and clears disposable offsets. Evaluate analytic motion at scrub time. An explicit tracked phase can carry meaningful pose intent.
- Preserve bit-identical `sc2:` hashes for unaffected Projects. Omit absent and semantically default Compositing and Deformation fields from the [native Save Contract projection](../../../tools/project_authoring/native_compiled_project_save_contract.cpp) and enforce identical results through the [TypeScript wire and native compiler tests](../../../editor/src/renderer/test/compiled-project-wire.test.ts). Cover omitted, explicit default and meaningful nondefault declarations. Keep saved desired overrides sparse and independent of the compiled hash. Preserve meaningful explicit values, including zero overriding a nonzero base.
- Follow the Light precedent with optional sparse `compositing` and `deformation` members on the existing Save File V1 `stageNodes` row alongside `light`. Keep required fields unchanged. Omit absent overrides and reject empty patches, unknown fields, ineligible targets and invalid values. Update encoding, strict decoding and restore validation atomically.

## Live Stage Outputs and capacity

A Visual or Mesh may display a named Stage Output, including UV reflection. The producer owns fixed dimensions or viewport-relative scale (default 1). Multiple consumers share one completed image. No automatic reflection camera or input forwarding. The displaying node may own an ordinary Input Region. Fixed dimensions are positive integers. For relative output use a finite scale in (0, 2], round each scaled dimension up, and recompute on resize. Bound each resolved axis by 8,192 and the device texture limit, and each output by 16,777,216 pixels. Reject excess before allocation using checked arithmetic.

Omitted mount selects the current occurrence. An explicit mount identifies a sibling Stage Mount Slot in the owning context, resolved before continuous Stage normalization. Keep Composition internals private. Apply per-output subtree exclusions to rendering and dependency discovery only. Reject duplicate or missing producers, feedback and indirect cycles after exclusions. Validate the expanded graph before publication.

During a Room transition, resolve outgoing and incoming sibling references against their respective mount snapshots, even for a shared continuous Stage. Retain the outgoing graph until its endpoint retires. A live failure can reuse a completed image only for the same producer occurrence, camera continuity, dependency context and extent. Invalidate reuse across a remount, source replacement, camera cut or resize. Reject the new publication if no compatible result exists. Never expose unmasked content or stale imagery from another context.

- Use logical top-left UVs for every surface consumer, including live masks, group composites and filter passes. Apply the existing RenderHost surface orientation mapping exactly once, separately from authored reflection. Pass top-left raster scissors to bgfx without another manual backend flip. Verify with asymmetric cropped content.
- Admit at most four nested Canvas flatten levels, four simultaneously blurred groups per output and two extra intermediates per blur. Respect **all** shared budgets, including 32 pooled surface leases, 24 Stage geometry producers and 48 Stage producer views. Account for retained revisions, scratch promotion, nested groups, live outputs, both transition endpoints, other pool users, independent shadow/Layout reservations, device view limits, memory and transient geometry.
- Keep producer identity and scratch slot separate from first view ID. Retained immutable preflight samples use the existing sentinel before the first Stage view and consume no new producer interval. Two freshly rendered endpoints each with four blurred groups and one camera use 36 views with fused resampling. Two extra views per blur would require 52 and must fail admission. Check other budgets independently.
- Budget the incremental live camera feed and effect working set at 256 MiB across simultaneous outputs and transition endpoints, subject to lower device limits. Count distinct physical color, depth, multisample, scratch, intermediate and retained allocations once, including peak overlap during replacement. Keep existing asset and idle-pool budgets separate. Reject excessive demand before publication and report the limiting resource.
- Schedule variable-length ordered intervals. Ordinary producers need render and promotion views. A blurred producer needs render, horizontal, vertical and promotion views when resampling is fused. Charge every separate downsample or upsample view as well. Check the final view ID. Keep one producer per surface, distinct filter targets and transactionally promoted complete images. Reject over-budget candidates with actionable diagnostics. On live failure retain only a compatible complete sample.
- Standalone Stage or Composition editing without the required sibling context shows a nonblocking diagnostic and placeholder. Suppress a missing masked result with an editor overlay. Offer explicit Preview in Room context for known uses. Full Room validation, runtime admission and reachable export configurations reject missing producers.

## Editor and verification

Ship Inspector controls and a native, selection-scoped inspection menu for final output, solo RGBA, mask and weight overlays, unclipped and bypass views, neutral/displaced grids, conservative bounds, surface preview and costs. Keep diagnostics editor-local. **[Independent follow-up #925](https://github.com/Cruel/nt/issues/925)** — interactive viewport drag handles for mask transforms, pivots, ripple centers, directions, amplitudes and weighted slots with undoable edits.

Keep [Feature Lab](../../../tests/projects/feature-lab/) as the regression baseline. Create a separate permanent Project at `tests/projects/compositing-deformation-reference/` following the [Lighting Reference](../../../tests/projects/lighting-reference/README.md) precedent. Its three witnesses are an illustrated face and hair rig with four weighted slots and scrub, a composited window environment with nested groups, masks, artistic blends, animated blur and live monitor, and lit World fabric and foliage with corrected normals, moving shadows, transparent variants and edge culling.

V1 covers focused contract, math, lifecycle and failure invariants per slice. The final V2 owner certifies the three witnesses, native and WebGL2/WASM readbacks, six-axis live behavior, sampler and surface budgets, direct 2D parity, Feature Lab regression, public contract parity and Agent Kit drift. Exercise maximum-grid corner coverage and limit rejection, stable group UVs during camera motion, inverted offset masks, premultiplied live mask channels, shared pointer deformation across cameras, custom-shaded children, missing mounts, indirect cycles, admission exhaustion and exact unchanged Save Contract goldens. Spec 4 retains the separate integrated diorama.

Use #911 and #916 for focused compositing and shader checkpoints. #923 supplies content independently of #922. #924 owns their joint inspection checks and compares the [matched-host 2D baseline](../../build/SPATIAL_QUALIFICATION.md) and [Lighting Reference](../../../tests/projects/lighting-reference/README.md) parity criteria.

Use ≥99.5% matching pixels per fixed region within 3/255 per channel alongside independent semantic checks. Retain provisional median trial p50 and p95 regression limits of 5% and 10% on matched hosts. Keep software and hardware evidence separate. Post the V2 results on [#924](https://github.com/Cruel/nt/issues/924).
