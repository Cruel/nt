# Shader Source and Material Programs

## Purpose

NovelTea does not expose Shader as an authored Project record. Materials are the semantic rendering resources; shaders are source files and derived runtime programs.

Built-in Material Presets provide the default rendering contract for ordinary Materials. A preset defines the Material role, engine shader stages, interface/binding metadata, default render state, and preview harness. Presets are engine-owned stable contracts and are not Project records.

The canonical engine-owned registry is `engine/material-contracts/material-contract-registry.json`. It defines seven roles and twenty-three preset contracts, including reserved renderer interface slots, standard-semantic availability, sampler stages and policies, pipeline state, deterministic preview fixtures, and the inputs used to derive each contract fingerprint. `scripts/generate-material-contract-registry.mjs` deterministically produces checked-in TypeScript and C++ projections; normal native builds consume the C++ projection directly and do not require Node. CI runs the generator in drift-check mode.

Each preset keeps its stable `noveltea.material-preset:<preset>:1` identity and also has a derived `sha256:` contract fingerprint. The identity names the V1 contract while the fingerprint changes when its canonical resolved ABI inputs change. Source-program compilation carries both values so cache/program identity cannot silently reuse a program compiled against a different resolved contract.

The #333 Material-contract cutover is complete. Generated TypeScript and C++ projections consume the same canonical registry shape directly; no compatibility projection of retired authoring fields is retained.

When a Material uses custom shader source, its stages reference normalized source paths directly. Project-owned shader files live beneath `shaders/`; engine-owned stages use `engine:/...` identities. Reuse happens through source files and `#include`, not through shared authored Shader IDs.

## Canonical authoring model

There is no `/shaders` collection and no Shader `$ref` in canonical authoring data.

A Material has exactly one immediate base:

```ts
{ kind: 'preset', preset: 'engine-2d' }
```

or:

```ts
{ kind: 'material', material: { $ref: { collection: 'materials', id: 'base-material' } } }
```

Material inheritance is single-parent and must terminate at a built-in preset. Cycles and missing bases are invalid. Parameters, textures, preview metadata, and shader-stage overrides are sparse overrides. Pipeline blend/output-alpha policy comes only from the selected role contract. Resolution preserves provenance so the editor can distinguish preset values, inherited Material values, and local overrides.

A Material may override shader stages with project or engine source paths:

```ts
shader: {
  vertex?: { kind: 'project' | 'engine'; path: string };
  fragment?: { kind: 'project' | 'engine'; path: string };
  varying?: { kind: 'project' | 'engine'; path: string };
}
```

Project shader paths are contained project-relative files beneath `shaders/`. Engine paths use the explicit `engine:/` namespace. Preset-backed Materials require no project shader source.

## Alpha output contract

All current Material roles require fragment shader output in **premultiplied RGBA** form. For a straight-alpha color `(r, g, b, a)`, the value written to `gl_FragColor` must be `(r*a, g*a, b*a, a)`. The role contract owns the pipeline state: ordinary composited roles use premultiplied-alpha blending, while postprocess uses replacement blending but still requires premultiplied output.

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

## Interface ownership

The shader compiler's reflected interface is the structural source of truth for custom-source programs. Reflection reports uniforms and sampled images from compiled stage output, including normalized sampler stage/register metadata. Runtime shader metadata is generated from that reflected interface rather than from an authored Shader declaration.

Every Material source program is certified against the canonical preset contract identity and fingerprint. A custom vertex root must declare exactly the renderer-owned attribute inputs required by its role and must output the role's base varyings. A custom fragment root must consume the effective varying interface. A Material `shader.varying` file is an extension to the preset's base varying definition, not a replacement; extension names and semantics may not collide with renderer-owned attributes, varyings, uniforms, or samplers.

Reserved samplers retain their contract-assigned stages and preset capability state (`required`, `optional`, or `disabled`). Reflected sampler arrays and author samplers occupying renderer-reserved stages are rejected. Renderer/predefined uniforms keep their engine-owned physical types. Ordinary author Material parameters use the portable physical `vec4` ABI; author matrices and uniform arrays are rejected.

Material parameter metadata supplies the logical type layered over that physical `vec4`: `float`, `vec2`, `vec3`, `vec4`, `color`, `int`, or `bool`. Logical type and renderer binding become stable once introduced in a Material inheritance chain and cannot be reinterpreted by descendants. Unbound parameters with no authored value receive deterministic zero defaults (`0`, `false`, zero vectors, or transparent black). Integer values are limited to the exact portable float range `[-16777216, 16777216]`. Standard semantic bindings are accepted only when the selected role exposes the semantic and its logical type matches.

If an authored Material parameter or texture key no longer exists in reflection, NovelTea preserves it as orphaned configuration and emits a diagnostic. It is not deleted automatically. Physical ABI mismatches are diagnosed rather than coerced.

Built-in preset programs and custom programs use the same contract-certification machinery at validation/runtime compilation boundaries. This keeps ordinary engine rendering stable while ensuring both shipped and project shader structure cannot drift from the canonical contract.

## Source compilation

Editor/native shader compilation consumes the canonical source-program request:

The native Project authoring certification path introduced by #489 produces that
same request from effective Material inheritance and the generated engine registry,
then accepts compiler results only for its current working revision. Shader text
overlays remain external to the Material record. Compiler diagnostics retain
physical `sourcePath`, and reflected sampler/uniform ABI checks run on compiler
output rather than guessing shader reflection from GLSL text. No runtime renderer
or ShaderCompilerService implementation was changed by that certification slice.

```text
noveltea.shader-source-programs
```

Each requested program identifies vertex source, fragment source, varying definition, the stable interface-contract identity, and its derived interface fingerprint. Source inputs may mix project files and engine-provided stages. Project includes are contained to approved project shader roots; engine includes resolve through explicit embedded engine/bgfx roots. Relative escapes are rejected.

The standalone native tooling embeds the NovelTea engine shader source bundle required to resolve `engine:/...` stages. A source checkout is therefore not required merely to compile a Material program.

Compiler output includes the target variant, derived runtime path/hash/size, dependency fingerprint information, reflected inputs (including sampler register/stage and register count), and browser payload where applicable. Compiled outputs and compiler fingerprints are derived build/runtime artifacts only; they are never written into canonical Material records.

Program/cache identity is derived from effective source inputs, dependencies, interface contract and fingerprint, compiler identity, and target variant. Authored Shader IDs do not participate in runtime identity or deduplication.

## Runtime metadata

The runtime continues to use internal shader/program structures and the `noveltea.shader-materials` metadata document. That document is a derived runtime representation, not an authoring schema.

`buildShaderMaterialProject()` resolves effective Materials and emits:

- shipped system-program metadata for ordinary preset-backed Materials;
- custom derived programs for source-overridden Materials;
- reflected uniforms/samplers for compiled custom programs;
- Material values, author-owned textures, role, and contract-derived pipeline behavior;
- diagnostics for unresolved inheritance, invalid bindings, unsupported reflection, and orphaned configuration.

At certification boundaries the builder can additionally request the built-in preset source programs, allowing shipped presets to pass through the same native contract verifier without forcing ordinary editor previews to recompile system shaders. Preset programs otherwise resolve to shipped system shader binaries. Custom source programs must have the required compiled target variants before runtime package export succeeds.

## Material roles and standard bindings

Current Material contracts include ordinary 2D rendering, ActiveText, RmlUi decoration, postprocess rendering, hotspot overlays, and the Transition Material shader ABI. A Material's role comes from its root preset; it is not an independently editable enum.

Standard engine bindings remain typed runtime-owned inputs. Examples include time, paint dimensions, raster/UI scale values, viewport dimensions, pointer state, and role-specific hotspot/RmlUi inputs. A reflected input can be author-settable or engine-bound, but not both.

Postprocess scope is occurrence state rather than Material state: each Postprocess Effect selects the closed `world` or `full-game-viewport` scope independently. The postprocess role owns `s_texColor` at stage 0 as `engine.postprocess_source`, and the renderer supplies the current premultiplied composition surface with the contract's fixed clamp/linear sampling and replacement pipeline state. Hotspot and RmlUi presets retain their role-specific sampler/uniform ownership rules.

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
base-color, metallic-roughness, normal, occlusion and emissive slots; custom samplers use 5–11
except for the MToon preset's shade, shading-shift, matcap, rim, outline-width and UV-mask
samplers at 5–10. The Material contract registry defines their authoritative names and semantics.
Stage 15 is renderer-owned for the vertex-stage `s_skinMatrices` RGBA32F point/clamp atlas.
`u_skinParams.xyz` specifies the texel-centered palette row, inverse atlas width (1/768),
and whether skinning is active. This reservation is independent of 2D video alpha.
The registry certifies which reserved uniforms and samplers are optional or disabled for each preset.
The renderer must supply linear color samples and a neutral normal texture for absent normal maps.

MToon uses the same world-lighting and deformation helpers. Its opt-in inverted hull samples
outline width at vertex LOD 0, transforms the deformed normal into world space and flips the
surface culling mode. The vertex and fragment stages share the slot UV transform and disposable
Stage elapsed time. No outline pass is submitted for an absent/disabled outline mode or zero width.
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

The source-program compiler seam remains available internally for custom-source Materials; it no longer creates a parallel ActiveText runtime program identity.

## Editor behavior

The semantic Project tree contains Materials, not Shaders. Material editing exposes the effective preset/base chain, sparse parameter and texture overrides, shader source overrides, and provenance. Shader compilation diagnostics refer to source paths and derived programs.

Physical shader-source navigation and richer source-tab workflows belong to the Files/source-editor portion of the Material redesign. Built-in preset source is engine-owned/read-only; project-customized shader files are Project-owned source.

There is no Shader entity wizard, Shader detail editor registration, Shader delete/rename command, or command that applies compiled outputs back into authoring data.

## Assets and source files

Shader source is not an Asset kind. `.sc`, `.glsl`, `.vert`, `.frag`, `.vs`, `.fs`, and varying/include files are source files under the shader source root rather than semantic Asset records.

Lua follows the same source-code boundary: Lua source is not a script Asset. Script Modules reference `scripts/*.lua` project files, and canonically owned Layout Lua lives in its workspace source file. Asset records remain for imported/runtime content such as images, fonts, audio, video, text/data resources, and binary resources.

## Export/package behavior

Ordinary Project validation compiles/certifies Material programs and reconciles canonical reflection with logical Material metadata. Play certifies the active profile's shader variants, while runtime/platform export certifies every requested target variant. The contract fingerprint participates in program/cache identity, so a contract change invalidates stale certification. Runtime artifact preparation validates reflection/interface ownership and publishes the derived shader/material document plus binary paths. Runtime package export may strip project shader source while retaining the compiled outputs required by the package.

`--include-shader-sources` is a developer export override that preserves project shader source files; it does not reintroduce shader-source Assets or authored Shader records.

## Compatibility policy

The cutover is canonical and atomic:

- authored Shader collections are obsolete and rejected;
- `script` and `shader-source` Asset kinds are obsolete and rejected;
- native shader compilation accepts the source-program compile envelope, not the old authored-Shader compile envelope;
- compiled outputs/fingerprints are derived state;
- no authoring alias, migration reader, or fallback Shader record path is retained.

Internal runtime shader/program types may continue to use shader-oriented terminology because they model renderer implementation details rather than authored Project identity.

## Primary implementation files

```text
engine/material-contracts/material-contract-registry.json
scripts/generate-material-contract-registry.mjs
engine/include/noveltea/render/material_contract.hpp
engine/src/render/material_contract_registry.generated.hpp
editor/src/shared/project-schema/material-contract-registry.generated.ts
editor/src/shared/project-schema/authoring-material-presets.ts
editor/src/shared/project-schema/authoring-materials.ts
editor/src/shared/project-schema/authoring-shaders.ts
editor/src/shared/project-schema/shader-material-project.ts
editor/src/shared/shader-compile-contract.ts
tools/project_authoring/native_runtime_artifact.cpp
tools/project_authoring/native_runtime_physical.cpp
tools/editor_tool/shader_compiler.cpp
tools/editor_tool/tooling_native.cpp
engine/src/render/material_codec.cpp
engine/src/render/bgfx/bgfx_shader_loader.cpp
engine/src/render/bgfx/bgfx_shader_program_cache.cpp
engine/shaders/bgfx/
```

`authoring-shaders.ts` now contains shared shader vocabulary/value/binding types used by Materials and runtime lowering; it is not a Shader-record schema.

## Related documentation

```text
docs/engine/ASSET.md
docs/engine/SCRIPT_MODULE.md
docs/rendering/plans/SHADER_MATERIAL_PLAN.md
docs/rendering/RENDERING_STACK.md
docs/editor/export/EXPORT_AND_PACKAGING.md
```
