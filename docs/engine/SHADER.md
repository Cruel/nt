# Shader Source and Material Programs

## Purpose

NovelTea does not expose Shader as an authored Project record. Materials are the semantic rendering resources; shaders are source files and derived runtime programs.

Read this page when writing shader source or changing the contract between shaders and the renderer. [Material](MATERIAL.md) covers the authored record, inheritance and overrides. [Materials and shaders](../rendering/MATERIALS_AND_SHADERS.md) is the area guide.

## Contract registry

`engine/contracts/materials.json` is the canonical registry of roles and presets. For each role it defines the reserved attributes, varyings, uniforms and samplers, the standard semantics, and the pipeline state. For each preset it defines the engine shader stages, capabilities, default parameters and preview fixture. `scripts/contracts/generate-materials.mjs` writes the checked-in TypeScript and C++ projections, and CI runs it with `--check`. Native builds use the C++ projection and do not need Node.

Each preset has a stable `noveltea.material-preset:<preset>:1` identity and a derived `sha256:` fingerprint. The fingerprint changes when the resolved shader interface changes. Compile requests carry both, so a program compiled against a different contract is never reused.

When a Material uses custom shader source, its stages name source paths directly. Project files live beneath `shaders/`; engine stages use `engine:/...`. Reuse happens through source files and `#include`, not through shared Shader IDs. There is no `/shaders` collection and no Shader `$ref`.

## Alpha output contract

Color Material roles require fragment shader output in **premultiplied RGBA** form. For a straight-alpha color `(r, g, b, a)`, the value written to `gl_FragColor` must be `(r*a, g*a, b*a, a)`. The role contract owns the pipeline state: ordinary composited roles use premultiplied-alpha blending, while postprocess and transition use replacement blending but still require premultiplied output.

Project shaders should include the engine helper and use it at the point where a straight-alpha result becomes fragment output:

```glsl
#include "bgfx_shader.sh"
#include "noveltea_shader.sc"

void main()
{
    vec4 color = /* straight RGBA computation */;
    gl_FragColor = noveltea_premultiply_alpha(color);
}
```

`noveltea_premultiply_alpha(vec4 straight_rgba)` is supplied from the engine shader include root and is available to Project custom shaders through normal source compilation, including the standalone CLI/export toolchain. The helper is intentionally explicit rather than automatically rewriting shader output, because not every input is straight alpha. In particular, `engine.postprocess_source` is already premultiplied; postprocess shaders should transform that premultiplied value without applying the helper again unless they first reconstruct a new straight-alpha color. Likewise, any value already documented as premultiplied must not be premultiplied a second time.

When authoring custom shaders, perform color/effect math in the representation appropriate to the inputs, then ensure the final output satisfies the role's premultiplied contract. Using the helper for straight-alpha final colors is the preferred authoring pattern and avoids dark/bright edge artifacts caused by feeding straight RGB into premultiplied blending.

## Simulation data output

The `simulation` role writes raw numeric state to `gl_FragData[0]` through `gl_FragData[3]`.
Each attachment stores four floating-point channels. Negative values and values above one are
valid, and the fourth channel is available for state. A simulation pass uses linear floating-point
targets with replacement writes and bypasses premultiplication, sRGB conversion, and tone mapping.
The `shaderOutput` field is unavailable for this role. Material assignments require matching roles.

The renderer supplies `s_prevState0` through `s_prevState3` at stages 0 through 3. Each samples
its matching previous-state attachment with point filtering and clamp addressing. Author textures
use stages 4 through 14. Stage 15 is reserved for [curves and gradients](#curve-and-gradient-parameters). The simulation vertex interface uses
`a_position`, `a_texcoord0`, `v_texcoord0`, and `u_modelViewProj`.

| Renderer-owned fragment uniform | Value |
| --- | --- |
| `vec4 u_simDeltaTime` | Fixed substep duration in seconds in `.x`. |
| `vec4 u_simResolution` | Width, height, inverse width, and inverse height. |
| `vec4 u_simParams` | Simulation time in seconds, step index, numeric seed, and a reserved fourth channel. |
| `vec4 u_impulsePos[8]` | Local UV in `.xy`, radius relative to the shorter field edge in `.z`, and signed strength in `.w`. |
| `vec4 u_impulseDir[8]` | Direction in `.xyz` and flags in `.w`. |
| `vec4 u_impulseCount` | Number of live impulses in `.x`, from 0 to 8. |

A custom fragment under `shaders/` can use any subset of these inputs. Author uniforms use a
single physical `vec4` each, including parameters exposed as logical floats or vectors. The
compiler certifies the interface for GLSL 330, ESSL 300, and Metal.

- `simulation-shallow-water` stores height, previous height, and the two height gradients in
  attachment 0. The gradients come from the neighbouring texels, so they lag the height by one step.
  Wave speed is in texels per second and damping is per second. The optional
  linear `s_boundaryMask` uses red as water openness, with white for open water and black for
  reflective shorelines. Intermediate values damp the boundary. Rain rate controls the
  per-texel rate of small drops. One seed gives the same drops on every device.
  A field with a `linear` reader is stored as half floats, which devices round differently. Slow sums
  such as the water level can then drift apart slightly between devices.
- `simulation-trail-fade` advects and decays attachment 0, using a velocity in texels per
  second and a diffusion radius in texels. It interpolates previous-state taps in the shader
  and adds impulses to the red channel.

## Particle state and drawing

A particle pool is a square of texels, one per particle, stepped by a `particle-process` Material and
drawn by a `particle-draw` Material. Both read the same three `vec4` values per particle. Always go
through `NtParticle` from `engine:/nt_particle_state.sh`, which the two headers below include:

| Stored vector | `NtParticle` fields |
| --- | --- |
| `state0` | `position` (xyz) and `age` in seconds |
| `state1` | `velocity` (xyz) and `lifetime` in seconds |
| `state2` | `rotation` in radians, `scale`, `seed` in `[0, 1)`, and `custom` for the author |

A particle is dead when `lifetime <= 0` or `age >= lifetime` (`nt_particle_alive`).
`nt_particle_random(particle, channel)` returns the same value for one particle and channel in every
step and in the draw shader. `index` is the pool slot and is never stored.

Half-float pools store age in ticks, because adding a small time step to seconds would stall. Shaders
never see this: the headers convert at every load and store, and fields always hold seconds. Never
read `s_particleState*` directly. The store helpers also round position and velocity to the nearest
half, because hardware truncation would stall slow particles. Always write state through them.

In half floats, lifetimes up to 16 seconds stay within 10% plus one step for `fixedFps` 15 to 60. A
particle moves only when its displacement per step exceeds half the spacing between half floats at its
coordinate, for example 0.25 units at 512 to 1024. Prefer local space so coordinates stay small.

### particle-process

This role writes raw state with replacement writes, like `simulation`, to exactly `gl_FragData[0]`
through `gl_FragData[2]`. `shaderOutput` is unavailable. A custom fragment defines two hooks and
writes the result:

```glsl
$input v_texcoord0

#include "bgfx_shader.sh"
#include "nt_particle_process.sh"

NtParticle nt_particle_spawn(NtParticle particle)
{
    particle.position = nt_emitter_point(vec3(nt_particle_random(particle, 0.0) * 100.0, 0.0, 0.0));
    particle.lifetime = 2.0;
    return particle;
}

NtParticle nt_particle_step(NtParticle particle, float dt)
{
    particle.velocity += vec3(0.0, 90.0, 0.0) * dt + nt_particle_impulse(particle.position);
    particle.position += particle.velocity * dt;
    return particle;
}

void main()
{
    NtParticle particle = nt_particle_process(v_texcoord0);
    gl_FragData[0] = nt_particle_state0(particle);
    gl_FragData[1] = nt_particle_state1(particle);
    gl_FragData[2] = nt_particle_state2(particle);
}
```

`nt_particle_process` runs the spawn hook for slots in the spawn window. For other live particles it
advances `age`, then runs the step hook if the particle is still alive. Set `lifetime` to 0 to drop one.

After preprocessing, the compiler rejects `dFdx`, `dFdy`, `fwidth`, `gl_FragCoord` and `discard`, so the
hooks can later run in a compute shader. For the same reason, sample textures at an explicit level, with
`texture2DLod` or `nt_particle_mask(sampler, uv, outside)`.

| Renderer-owned input | Value |
| --- | --- |
| `s_particleState0` to `s_particleState2` | Previous state, stages 0 to 2, point and clamp. |
| `u_simDeltaTime`, `u_simResolution` | As for [`simulation`](#simulation-data-output). |
| `vec4 u_simParams` | Time in seconds, step index, seed, and seconds per stored age unit. |
| `vec4 u_spawnWindow` | First slot, spawn count, capacity, and the random salt of this step. The window wraps at the capacity. |
| `mat4 u_emitterTransform` | Emitter space to simulation space. Identity for local-space emitters. |
| `vec4 u_impulsePos[8]` | Center in simulation space, and radius. |
| `vec4 u_impulseDir[8]` | Direction and signed strength. A zero direction pushes away from the center. |
| `vec4 u_impulseCount` | Number of live impulses in `.x`. |

Author textures use stages 3 through 14. `engine.local_pointer` and `engine.local_pointer_state` are
available as parameter bindings.

`particle-process-standard` covers common effects through parameters. Its less obvious rules:

- **Mask emission** (shape 5) spawns where red in `s_emissionMask` (stage 3) exceeds the threshold,
  within `u_emissionSize`. It makes 16 random attempts at level 0. If none succeeds, the slot stays dead.
- **Collision** reads `s_collisionMask` (stage 4) over `u_collisionRect`, given as origin and size in
  simulation space. As in `s_boundaryMask`, white is open and black is solid. Bounce or kill applies in XY.
- A negative size flips either mask along that axis.
- `u_gravity` acts in simulation space. `u_acceleration` turns with the emitter.
- Default speeds and scales suit 2D Canvas units. Lower them for 3D World.

### particle-draw

This role draws one quad per pool slot, blends premultiplied color and supports
[`shaderOutput`](#dual-mode-sdr-and-linear-hdr-scene-fragments). The renderer supplies a static quad pool
with one attribute, `vec3 a_position`: the corner in `[-0.5, 0.5]`, then the slot index.
`nt_particle_draw.sh` provides `nt_particle_fetch`, `nt_particle_corner` (billboard, velocity-aligned or
fixed quads), `nt_particle_clip_position` and `nt_particle_flipbook` for vertex shaders, and
`nt_particle_output` for fragments, which applies the Visual Mask and the output pipeline.

| Varying | Value |
| --- | --- |
| `vec4 v_color0` | Straight-alpha linear tint after the life curves. |
| `vec4 v_texcoord0` | Flipbook UV in `.xy` and quad UV in `.zw`. |
| `vec4 v_particle` | Normalized age, age in seconds, seed, and `custom`. |
| `vec3 v_worldPos` | World position. |

| Renderer-owned input | Value |
| --- | --- |
| `s_particleState0` to `s_particleState2` | Current state for the vertex shader, stages 1 to 3, point and clamp. |
| `s_visualMask`, `vec4 u_visualMask[5]` | Visual Mask, stage 14. `u_visualMask[4].w` is one minus the draw opacity. |
| `vec4 u_particleParams` | Pool width, height, capacity, and seconds per stored age unit. |
| `mat4 u_emitterTransform` | Simulation space to world space. Identity for world-space emitters. |
| `vec4 u_particleView[3]` | Camera right, camera up, and the viewer: a position with w 1, or a direction with w 0. The w of camera up is negative in 2D Canvas, where local y points down. |
| `vec4 u_outputPipeline` | The SDR or linear HDR selector. |

`u_modelViewProj` starts from world space in this role. The sprite `s_texColor` (stage 0) belongs to the
author and is sRGB, so sampling returns linear light. Without a texture it is white. Other author textures
use stages 4 through 13.

`particle-draw-standard` plays a sprite sheet once over the particle's life, or at `u_flipbookFps` when set,
and adds `custom` to the frame number. `u_softness` fades the quad into a round spot. Set it to 0 to show a
sprite's corners. `u_emission` multiplies color in linear HDR output only.

## Dual-mode SDR and linear HDR scene fragments

Custom `engine-2d`, `engine-3d` and `particle-draw` fragment shaders default to SDR-only (`shaderOutput: sdr`).
A custom scene Material can opt into both SDR and linear HDR Stage Outputs with an inherited
`shaderOutput: sdr-and-linear-hdr` while keeping one compiled program per Material per target
variant. Replacing a fragment recertifies the new source against the effective `shaderOutput`.
The `shaderOutput` field is available only to scene roles.

The renderer supplies `uniform vec4 u_outputPipeline;` to the fragment stages of these roles:

- `u_outputPipeline.x` is `0.0` for SDR output and `1.0` for linear HDR output.
- `u_outputPipeline.y` is `1.0` when `s_texColor` already holds linear light, as it does for a
  flattened group of an HDR output, and `0.0` when it holds display color. It is only set in HDR.
- `u_outputPipeline.z` is `1.0` when the draw's Blend Mode needs source RGB within `[0, 1]` before
  premultiplication: Screen and Multiply in HDR.
- `u_outputPipeline.w` is reserved at `0.0`.
- `u_outputPipeline` is renderer-owned, excluded from editable parameters and orphan diagnostics,
  and rejects authored or runtime overrides.

For `shaderOutput: sdr-and-linear-hdr`, the shader compiler certifies **each compiled fragment
variant independently** (before merging reflection across stages or variants) and requires a live,
non-array fragment `vec4 u_outputPipeline`. Missing, optimized-out, vertex-stage, array, or
wrongly typed declarations fail certification and identify the affected target variant.
The compiler checks the active declaration after preprocessing because binary reflection reports
one element for both a single vector and an array of length one.

`noveltea_shader.sc` provides shared transfer, alpha, and output helpers:

- `noveltea_srgb_to_linear(vec3 srgb)` and `noveltea_linear_to_srgb(vec3 linear_rgb)`
- `noveltea_output_is_linear_hdr(vec4 output_pipeline)`
- `noveltea_draw_texture_to_linear(vec3 straight_rgb, vec4 output_pipeline)`, which decodes
  `s_texColor` for HDR only when it holds display color
- `noveltea_limit_blend_source(vec4 premultiplied, vec4 output_pipeline)`, which the two output
  helpers below already apply
- `noveltea_output_from_linear(vec4 straight_linear_rgba, vec4 output_pipeline)`
- `noveltea_output_from_srgb(vec4 straight_srgb_rgba, vec4 output_pipeline)`

Certification checks only the shader interface (declaration, reflection and role contract).
The shader author remains responsible for correct color-space conversions, blending
assumptions, and linear-light arithmetic in both SDR and linear HDR modes.

Custom `engine-2d` fragments continue to have sampler stages 1–12 available (stage 12
only while the Material declares no [curve or gradient](#curve-and-gradient-parameters)), while stage 0 (`s_texColor`) and stages 13–15 (`s_videoAlpha`, `s_visualMask`, `s_deformWeights`)
remain renderer-owned.

## Curve and gradient parameters

When a Material declares a [`curve` or `gradient` parameter](MATERIAL.md#curves-and-gradients), its
custom program gets one extra sampler, `s_paramLut`, and two helpers from `noveltea_shader.sc`:

```glsl
uniform vec4 u_falloff;
uniform vec4 u_ramp;

float strength = noveltea_sample_curve(u_falloff, t);
vec4 color = noveltea_sample_gradient(u_ramp, t);
```

- Declare each parameter as an ordinary `vec4`. The renderer packs `(strip row, minimum, maximum, active)`
  into it. Never read those channels directly.
- `t` is clamped to 0 to 1. `noveltea_sample_gradient` returns straight-alpha **linear-light** RGBA.
  Pass it to `noveltea_output_from_linear`, or convert it with `noveltea_linear_to_srgb` for display
  output.
- The helpers do not exist in programs whose Material declares neither type. Both standard particle
  presets declare some, so Materials based on them always have the helpers.

All curves and gradients of a Material share one 128-texel-wide strip with one row each. The strip is
`RGBA16F`, or `RGBA8` where the GPU cannot filter the float format. Each role fixes its stage as
`parameterLutStage` in the registry:

| Role | Stage |
| --- | --- |
| `engine-3d` | 10 |
| `simulation`, `particle-process`, `particle-draw` | 15 |
| All others | 12 |

An author sampler may use that stage while the Material declares no curve or gradient. Using both is a
compile error that names the sampler and the stage. Never declare `s_paramLut` yourself.

## Interface ownership

The shader compiler's reflected interface is the structural source of truth for custom-source programs. Reflection reports uniforms and sampled images from compiled stage output, including normalized sampler stage/register metadata. Runtime shader metadata is generated from that reflected interface rather than from an authored Shader declaration.

Every Material source program is certified against the canonical preset contract identity and fingerprint. A custom vertex root must declare exactly the renderer-owned attribute inputs required by its role and must output the role's base varyings. A custom fragment root must consume the effective varying interface. A Material `shader.varying` file is an extension to the preset's base varying definition, not a replacement; extension names and semantics may not collide with renderer-owned attributes, varyings, uniforms, or samplers.

Reserved samplers retain their contract-assigned stages and preset capability state (`required`, `optional`, or `disabled`). Reflected sampler arrays and author samplers occupying renderer-reserved stages are rejected. Renderer/predefined uniforms keep their engine-owned physical types. Ordinary author Material parameters use the portable physical `vec4` ABI; author matrices and uniform arrays are rejected.

Material parameter metadata supplies the logical type layered over that physical `vec4`: `float`, `vec2`, `vec3`, `vec4`, `color`, `int`, `bool`, `curve`, or `gradient`. Logical type and renderer binding become stable once introduced in a Material inheritance chain and cannot be reinterpreted by descendants. Unbound parameters with no authored value receive deterministic zero defaults (`0`, `false`, zero vectors, or transparent black). Integer values are limited to the exact portable float range `[-16777216, 16777216]`. Standard semantic bindings are accepted only when the selected role exposes the semantic and its logical type matches.

If an authored Material parameter or texture key no longer exists in reflection, NovelTea preserves it as orphaned configuration and emits a diagnostic. It is not deleted automatically. Physical ABI mismatches are diagnosed rather than coerced.

Built-in and custom programs are certified by the same checks.

Custom `engine-2d` fragment shaders must contain exactly one `void main()`, counting copies in comments and `#if` branches, and not made by a macro. They must not mention `s_videoAlpha`, and must leave sampler stages 13–15 free. Those belong to the renderer: 13 for video alpha, 14 for the Visual Mask (`s_visualMask`) and 15 for deformation weights (`s_deformWeights`, read by the vertex stage). The compiler rewrites `main()` to apply the renderer's video alpha mask, and otherwise reports "no safe, unique main() to wrap".

## Source compilation

Shaders are compiled only by host tooling. Players load compiled binaries and never compile source.

Compilation takes a `noveltea.shader-source-programs` request, handled by `ShaderCompilerService` in `tools/editor_tool/shader_compiler.cpp`. The native Project session builds the request from the resolved Material and the registry (`tools/project_authoring/material_semantics.cpp`). Unsaved shader text is an overlay on the session, never part of the Material record. Reflection comes from compiler output, not from reading the source text, and diagnostics keep the physical `sourcePath`.

The variants are `glsl-330` (desktop OpenGL), `essl-300` (WebGL 2 and OpenGL ES 3) and `metal`. The running renderer or the export target selects the variant. A Material never does.

Each requested program identifies vertex source, fragment source, varying definition, the stable interface-contract identity, and its derived interface fingerprint. Source inputs may mix project files and engine-provided stages. Project includes are contained to approved project shader roots; engine includes resolve through explicit embedded engine/bgfx roots. Relative escapes are rejected.

The standalone native tooling embeds the NovelTea engine shader source bundle required to resolve `engine:/...` stages. A source checkout is therefore not required merely to compile a Material program.

Compiler output includes the target variant, derived runtime path/hash/size, dependency fingerprint information, reflected inputs (including sampler register/stage and register count), and browser payload where applicable. Compiled outputs and compiler fingerprints are derived build/runtime artifacts only; they are never written into canonical Material records.

Program identity derives from source inputs, dependencies, interface contract and fingerprint, compiler identity, and target variant. Before outputs are published, their recorded dependency revisions are compared with the current source, so stale results are rejected.

## Runtime metadata

The runtime reads a derived `noveltea.shader-materials` document, packaged as `shader-materials.json`. It is not an authoring schema. `native_runtime_material_metadata()` in `tools/project_authoring/native_runtime_materials.cpp` writes it for Play and packages. `buildShaderMaterialProject()` in `editor/src/shared/project-schema/shader-material-project.ts` does the same job for the editor's WebGL Material previews.

- A preset Material points at shipped programs under `system:/shaders/bgfx/<variant>/`. `cmake/NovelTeaShaderManifest.cmake` lists those programs.
- A Material with custom source points at compiled Project programs.
- Inheritance is already resolved. The document holds final values, textures, role and shader interface, and no base links.

Package loading decodes the document strictly. It fails if any Material cannot resolve a program for every variant the package declares.

## Author texture alpha

Author textures reach the shader exactly as stored. To support images that are already premultiplied,
declare a `vec4` uniform, bind its parameter to `engine.premultiplied_textures`, and convert each color
texel with the slot's sampler stage:

```glsl
SAMPLER2D(s_detail, 4);
uniform vec4 u_premultiplied;

vec4 detail = noveltea_straight_texel(texture2D(s_detail, v_texcoord0), u_premultiplied, 4.0);
```

The result is straight RGBA whichever `alphaInterpretation` the Material sets. Do not convert numeric
channels. `engine-3d`, `simulation` and `particle-process` do not offer this input.

## Material roles and standard bindings

The roles are `engine-2d`, `active-text`, `rmlui-decorator`, `postprocess`, `hotspot-overlay`, `transition`, `engine-3d`, `simulation`, `particle-process` and `particle-draw`. A Material's role comes from its root preset and cannot be edited.

Standard engine bindings remain typed runtime-owned inputs. Examples include time, paint dimensions, raster/UI scale values, viewport dimensions, pointer state, and role-specific hotspot/RmlUi inputs. A reflected input can be author-settable or engine-bound, but not both.

Postprocess scope is occurrence state rather than Material state: each Postprocess Effect selects the closed `world` or `full-game-viewport` scope independently. The postprocess role owns `s_texColor` at stage 0 as `engine.postprocess_source`, and the renderer supplies the current premultiplied composition surface with the contract's fixed clamp/linear sampling and replacement pipeline state. Hotspot samplers are described in [Material](MATERIAL.md#material-presets).

An `rmlui-decorator` Material is used from RCSS as `shader(<material-id>)`. The value is a Material ID, never shader source, and has no parameter syntax. The renderer owns `u_projection`, `u_transform`, `u_translate` and `s_texColor` at stage 0, sampled clamp/linear. `rmlui.media_query_resolution` is available only to this role. The shader draws one decorator: it cannot change layers, clipping, transforms, passes or framebuffers.

The `transition` role uses the same replacement pipeline state and premultiplied output. Its renderer supplies two completed composition surfaces through `s_source` (stage 0) and `s_target` (stage 1), both clamp/linear. These slots cannot have authored texture sources. `u_progress` is a renderer-bound logical float in `[0, 1]` carried in the `x` component of the physical `vec4`; time and resolution use the role's standard semantics. Custom textures use stages 2 and above. The `transition-rule-mask` preset requires an author-provided `s_rule` at stage 2; the other built-in presets are `transition-dissolve`, `transition-wipe`, and `transition-iris`. Select `material` as the Room navigation policy kind and reference the authored Transition Material to activate this composition. Its author-owned texture dependencies are included in mandatory readiness and packaging.

## Engine3D

The `engine-3d` role provides `engine-3d-unlit`, `engine-3d-pbr`, `engine-3d-toon`, and
`engine-3d-mtoon` (VRM 1.0 MToon).
Only this role accepts inherited `alphaMode` (opaque, mask, or blend), `alphaCutoff` (default 0.5),
and `doubleSided` (default false). Opaque and mask write depth and force alpha to one;
blend uses premultiplied blending without depth writes, except for MToon's explicit
transparent-with-Z-write mode. Mirrored world transforms reverse culling.

The seven vertex attributes are position, normal, tangent with handedness, UV, color,
`a_indices` (four normalized unsigned-byte joint indices, decoded with `floor(a_indices * 255.0 + 0.5)`), and `a_weight` (four float weights).
The normalized vertex binding preserves the `vec4` input contract on WebGL2; the shared skin helper decodes the bytes before atlas lookup.
Rigid geometry supplies indices zero and weights (1, 0, 0, 0).
Custom vertex sources can include `world/noveltea_3d_lighting.sc` and call
`noveltea_3d_world_vertex(a_position, a_normal, a_tangent, a_indices, a_weight)` to obtain
the deformed local position (use `localPosition` with `u_modelViewProj`), world position,
normal and tangent. Sparse morphs modify the input stream before skinning.
Mirrored bone transforms that must remain front-visible require `doubleSided: true`.
The renderer owns the world and normal matrices in the vertex stage, and UV, alpha, light,
camera and shadow uniforms in the fragment stage. `u_alphaParams.xy` packs alpha mode
(opaque 0, mask 1, blend 2) and cutoff. The fragment helper applies the cutoff and
premultiplies the final display RGB. The camera uniform's fourth component selects
ACES (0), Reinhard (1), or no tone mapping (2). Unlit bypasses tone mapping.

Direct light arrays have eight entries. Position/type packs directional 0, point 1, spot 2;
direction/range packs the light's forward direction and range; color/intensity is linear RGB
and scalar intensity; spot/shadow packs inner and outer cone cosines and the shadow index
(-1 for none). Hemisphere sky and ground alpha components hold direct-light and shadow counts.
Shadow matrices map world positions into normalized texture coordinates; the shadow parameters
pack bias, normal bias, inverse resolution and active mask. Three separate point/clamp shadow
samplers at stages 12–14 avoid dynamic sampler indexing. Texture stages 0–4 are the fixed
base-color, metallic-roughness, normal, occlusion and emissive slots; custom samplers use 5–10
except for the MToon preset's shade, shading-shift, matcap, rim, outline-width and UV-mask
samplers at 5–10. Stage 11 is the renderer-owned Visual Mask, `s_visualMask`. The Material contract registry defines their authoritative names and semantics.
Stage 15 is renderer-owned for vertex data: the `s_skinMatrices` RGBA32F point/clamp atlas, or the
`s_deformWeights` RGBA8 linear/clamp influence of a deformed plane. No program declares both.
`u_skinParams.xyz` specifies the texel-centered palette row, inverse atlas width (1/768),
and whether skinning is active. This reservation is independent of 2D video alpha.
The registry certifies which reserved uniforms and samplers are optional or disabled for each preset.
The renderer must supply linear color samples and a neutral normal texture for absent normal maps.

MToon uses the same world-lighting and deformation helpers. Its opt-in inverted hull samples
outline width at vertex LOD 0, transforms the deformed normal into world space and flips the
surface culling mode. The vertex and fragment stages share the slot UV transform and disposable
Stage elapsed time. No outline pass is submitted for an absent/disabled outline mode or zero width.
A Material with a custom vertex source casts no shadow, and the renderer logs a warning.
When a derived MToon Material replaces its surface shader, the native compiler retains the
preset's bindings for the built-in outline pass even if the custom surface does not reflect them.

## ActiveText

ActiveText has no direct shader-pair authoring path. Shader behavior is selected only through an `active-text` Material, including the built-in/default text Material. The role owns the renderer-provided `s_textAtlas` sampler at stage 0, and direct `[shader ...]` rich-text markup is rejected rather than compiled or rewritten into derived runtime programs.

The text-specific varying definition is `engine:/text.varying.def.sc`. Vertex attributes are
`a_position` (vec3), `a_texcoord0` (atlas UV), `a_color0` (straight fill color and opacity),
`a_texcoord1` (cluster index, normalized cluster index, line index, reveal progress), and
`a_texcoord2` (glyph-local UV, baseline Y, SDF range). A zero SDF range indicates grayscale coverage.
Sample the R8 atlas's red channel, not alpha. Include `active_text_style.sc` for the shared
coverage and style implementation; its renderer-owned uniforms are `u_textStyleOutline`,
`u_textStyleShadow`, `u_textStyleGlow`, and `u_textStyleParams`. The latter packs outline
size, glow radius, glow intensity, and shadow-pass selector (zero for fill, one plus softness for
shadow). Shadows translate geometry without changing atlas UVs. Output remains premultiplied.

The registry also provides `typewriter-fade`, `fade-across`, `wave`, `shake`, `tremble`,
`nod`, `pop`, `glow-pulse`, `glitch`, and `dissolve` presets. ActiveText supplies
occurrence-local presentation time to their time semantic.

## Assets and source files

Shader source is not an Asset kind. `.sc`, `.glsl`, `.vert`, `.frag`, `.vs`, `.fs`, and varying/include files are source files under the shader source root rather than semantic Asset records.

Lua follows the same source-code boundary: Lua source is not a script Asset. Script Modules reference Lua files under the Project's `scripts/` folder, and canonically owned Layout Lua lives in its workspace source file. Asset records remain for imported/runtime content such as images, fonts, audio, video, text/data resources, and binary resources.

## Export and packages

Project validation compiles and certifies Material programs and compares reflection with the Material's authored values. Play certifies the active variant; export certifies every requested variant, and fails if a required one cannot be built. By default packages contain compiled programs and no Project shader source. The developer option `--include-shader-sources` keeps the source files. Packages never contain a shader compiler.

## Portability

- Write bgfx shaderc source, not raw GLSL, MSL or HLSL.
- Avoid target-specific preprocessor branches unless every exported variant is checked.
- Avoid dynamic sampler indexing and platform-specific precision assumptions.

## Read more

- [Material](MATERIAL.md): authored records, inheritance, overrides, applications
- [Materials and shaders](../rendering/MATERIALS_AND_SHADERS.md): main files and common changes
- [Renderer](../rendering/RENDERER.md): the code that binds and draws
- [Export and packaging](../editor/export/EXPORT_AND_PACKAGING.md)
