# Material Entity

## Purpose

Materials are NovelTea's sole semantic rendering records. A Material describes authored rendering values, inheritance, texture assignments, optional project-owned shader-stage overrides, and preview metadata. Shader programs themselves are derived from built-in Material Presets plus source files; there is no authored Shader-record collection.

## Current Status

Materials are a typed authoring collection under `/materials/{materialId}`. Every Material resolves through exactly one built-in Material Preset, either directly or through a single chain of base Materials. Presets are engine-provided contracts rather than Project records.

The runtime continues to use internal shader/program metadata under `noveltea.shader-materials`. Those shader objects and compiled binaries are derived build/runtime artifacts and are not canonical authoring state.

Runtime Material Parameters support typed mutation and query without mutating compiled Material definitions. Interactable applications can layer runtime state at Material-wide, Interactable Definition, or concrete Interactable occurrence scope; direct values and Property or standard engine-facet bindings use the same specificity model. Interactable Definitions and concrete Instances also support independent runtime Material-selection overrides. Existing presentation occurrences continue to support their occurrence-local runtime parameter state, including Scene assignment/tweening and Lua presentation APIs.

## Authoring Data Model

The canonical Material shape is:

```ts
interface MaterialData {
  kind: 'material';
  base:
    | { kind: 'preset'; preset: MaterialPresetId }
    | { kind: 'material'; material: { $ref: { collection: 'materials'; id: string } } };
  displayName?: string;
  shader?: {
    vertex?: MaterialShaderSource;
    fragment?: MaterialShaderSource;
    varying?: MaterialShaderSource;
  };
  blend?: 'premultiplied-alpha';
  alphaMode?: 'opaque' | 'mask' | 'blend'; // Engine3D only
  alphaCutoff?: number; // Engine3D only, [0, 1]
  doubleSided?: boolean; // Engine3D only
  parameters: Record<string, MaterialParameterOverride>;
  textures: Record<string, MaterialTextureOverride>;
  preview?: {
    geometry?: 'quad' | 'rounded-rect' | 'sprite' | 'glyphs' | 'cube' | 'plane';
    background?: 'transparent' | 'checker' | 'dark' | 'light';
  };
}
```

Shader sources are source identities, not Asset or Shader references:

```ts
type MaterialShaderSource =
  | { kind: 'project'; path: 'shaders/...' }
  | { kind: 'engine'; path: 'engine:/...' };
```

Project shader files live beneath `shaders/`. Engine shader sources and varying definitions use the explicit read-only `engine:/` namespace. Canonical Material data never stores compiled binary paths, compiler fingerprints, or authored Shader IDs.

## Material Presets

The parallel native Project authoring certification (#489) validates Material source
metadata against the generated Zod contract and resolves single-parent inheritance
using the same checked-in engine Material-contract registry as the TypeScript and
shader tooling. It preserves sparse source YAML while checking missing/cyclic bases,
inherited parameter types/bindings, renderer-owned sampler policies, and referenced
texture Assets. Source-file checks verify canonical contained Project shader paths;
they do not treat source files as authored Shader records.

The native Project session exposes a revision-checked, unsaved `shaders/*.sc` overlay
for certification. The shader compiler remains the existing native
`compile-shaders` tool: the session publishes a canonical
`noveltea.shader-source-programs` request with the generated contract fingerprint
and consumes the compiler's real diagnostics/reflected inputs. The compiler's
physical source path is retained in diagnostic provenance; late results are rejected
and shader text edits invalidate earlier compiler results. The overlay is not a
second YAML Save path; physical shader-source persistence and production routing
remain with the existing editor source-file service until final migration cutover.

Built-in Material Presets are stable engine contracts. Current preset IDs include `engine-2d`, `active-text`, `rmlui-decorator`, `postprocess-tint`, `hotspot-overlay-alpha`, and `hotspot-overlay-custom`.

The `engine-3d-mtoon` preset is also available to ordinary World Meshes and Model slot
Material applications. Imported VRM MToon slots automatically use its built-in shading
unless the slot selects another Material. Author parameters and defaults are defined by
the generated Material contract registry; in particular `u_mtoonPipeline` packs
transparent-with-Z-write, render queue offset, outline mode (0 none, 1 world, 2 screen),
and outline width. These controls are evaluated from the effective occurrence parameter
sample, not persisted as new Material fields. Reachable MToon Materials require the
`model-3d-vrm` compiled feature.

The Material workbench exposes the four packed pipeline components as named controls.
Changing transparent-with-Z-write also adjusts an incompatible queue offset to zero
in the same authoring command, preserving the native signed offset range.

A preset defines:

- rendering role;
- default engine vertex/fragment implementation;
- varying/interface definition;
- engine-owned versus author-settable parameter/sampler metadata;
- default pipeline behavior;
- preview harness metadata.

Role is therefore derived from the terminal preset and is not an independently editable Material field. A preset-backed Material requires no project shader source files.

Hotspot overlay presets use the same strict contract machinery as the other Material roles. The `hotspot-overlay-alpha` preset requires the renderer-owned `s_hotspotImage` sampler at stage 0 and disables `s_hotspotMask`; `hotspot-overlay-custom` requires both `s_hotspotImage` at stage 0 and the renderer-owned `s_hotspotMask` at stage 1. The image sampler is fixed to clamp addressing while inheriting the source image's nearest/linear filtering, and the mask is fixed to clamp-nearest. Neither renderer-owned source may be assigned by Material authoring. Hotspot state such as bounds, hover/press state, and image/mask dimensions remains available through standard semantic bindings, but custom hotspot shaders need not declare those optional inputs. Both presets use premultiplied-alpha output and blending.

## Inheritance and Overrides

Material inheritance is single-parent. A Material's immediate base may be a preset or another Material, but every valid chain must terminate at a built-in preset. Cycles and missing bases are errors.

Inheritance uses sparse overrides. Parameter and texture slots are keyed by stable semantic names rather than array position. Shader-stage and preview overrides are likewise sparse. Pipeline blend/output-alpha policy belongs to the canonical role contract; Engine3D additionally supports sparse `alphaMode`, `alphaCutoff`, and `doubleSided` overrides. Effective resolution records provenance so the editor can distinguish preset, inherited Material, and current-Material values. Resetting an override reveals the inherited value again. Postprocess scope is not Material state; each Postprocess Effect occurrence owns its `world` or `full-game-viewport` scope independently.

A representative parameter override is:

```ts
parameters: {
  u_tint: {
    type: 'color',
    value: [1, 0.5, 0.5, 1],
    editor: { label: 'Tint' }
  }
}
```

For custom shader inputs, `type` is the logical authoring/runtime type layered over NovelTea's portable physical `vec4` shader ABI. Supported logical types are `float`, `vec2`, `vec3`, `vec4`, `color`, `int`, and `bool`. Once a logical type or renderer binding has been introduced by a preset/base Material, descendants may override the value or editor metadata but may not reinterpret that inherited type/binding. Unbound inputs without an authored value receive deterministic zero/false defaults; `int` values are restricted to `[-16777216, 16777216]` so they remain exact through the physical float representation.

Texture overrides separate source ownership from sampling policy. Author-owned slots may contain a `source`, `address` (`clamp` or `repeat`), `filter` (`nearest` or `linear` after runtime lowering), binding metadata, and editor metadata. Renderer-owned slots never accept an authored source, but may store sparse `address`/`filter` policy when their role contract explicitly permits it. A missing `source` therefore means either that the current Material inherits an author-owned source or that the source is renderer-owned; an empty URI is not a valid way to clear a texture. `engine.draw_texture` additionally permits `filter: "inherit"`, which preserves the draw image's nearest/linear sampling while applying the Material's address mode.

## Shader Interface and Reflection

For custom-source Materials, shader compiler reflection is the structural source of truth for uniforms and sampled images. Material authoring data stores logical types, values, bindings, editor metadata, inheritance, and preview configuration; it does not redundantly declare the physical GPU interface.

The native compiler certifies each source program against the terminal preset's canonical contract identity/fingerprint. Renderer-owned attributes/varyings/uniforms/samplers retain their reserved names, physical types, and sampler stages. A Material varying source extends the preset's base varying definition and may not redefine renderer-owned names or semantics. Ordinary author uniforms must reflect as scalar physical `vec4` slots; author matrices and uniform arrays are rejected, while engine-owned matrix uniforms remain legal.

Preset metadata and role-standard semantics decorate compatible reflected inputs. Engine-bound reflected inputs remain runtime-owned and are not author-settable occurrence parameters. Reflected author-settable inputs are published into the compiled Material interface used by Scene/Lua/save-state validation.

If authored parameter or texture configuration no longer exists in the reflected interface, NovelTea retains that configuration and reports it as orphaned. It is not destructively removed during shader edits.

## Material Applications

Presentation hosts specialize a Material through the shared `MaterialApplication` authoring contract. A Material Application stores one Material selection plus sparse named parameter sources and sparse author-owned texture sources. It never copies inherited Material defaults: resetting an occurrence override deletes only that sparse delta and reveals the Material value below it.

Interactable Definitions and concrete Interactable Instances are complete Engine2D hosts for this contract. A Definition owns the inherited application. Each Instance stores only a specialization delta: an optional Material-selection replacement plus sparse named parameter and author-owned texture overrides. Instance entries win over matching Definition entries; absent entries fall through unchanged to the Definition and then to Material/preset defaults. Clearing an Instance entry therefore reveals the Definition value without rewriting either lower layer. Ordinary parameter overrides may be typed literals, bindings to compatible Interactable Properties, or supported standard facets such as occurrence time and paint/viewport dimensions. Standard facets are scalar float sources. The compiled/runtime presentation path resolves the effective parameter independently for each concrete Interactable occurrence and passes only that coherent value through the ordinary occurrence-uniform binder.

Runtime state adds two independent sparse layers over that authored application: Material selection and Material Parameters. Effective Interactable Material selection precedence is concrete Instance runtime selection, authored Instance Material override, Interactable Definition runtime selection, then the authored/effective Definition selection. Clearing a runtime selection removes only that desired-state record and immediately exposes the next lower selection; it never rewrites compiled Definition or Instance data.

For the selected Interactable Material, effective parameter precedence is: concrete occurrence runtime state, authored Instance specialization, Interactable Definition runtime state, authored Definition specialization, Material-wide runtime state, then the authored Material/preset/default value. Runtime parameter records remain keyed by scope, Material identity, and parameter name even while another Material is selected. Switching Materials therefore makes incompatible parameter values or bindings dormant rather than deleting them, and switching back reactivates the stored state. A runtime parameter layer may hold either a direct typed value or a binding. Clearing one layer deletes only that state and immediately reveals the next applicable layer. Renderer-owned inputs are excluded at every runtime scope by the same certified Material-interface validation used by authored applications. Material-wide and Definition runtime state is projected to concrete occurrence overrides before rendering, so the renderer receives at most one effective override for a given Interactable parameter. Selection and parameter desired-state records participate in the normal checkpoint/save/restore path.

Texture specialization is permitted only for author-owned sampled images. Renderer-owned inputs such as Engine2D `s_texColor` remain contract supplied and cannot be replaced by a Material Application. Application texture Assets participate in dependency collection/prefetch and are supplied to the renderer as occurrence texture overrides for compatible author-owned sampler names.

Named application entries are non-destructive across Material changes at both Definition and Instance layers. If the newly selected effective Material does not expose a compatible authorable parameter or texture slot, the saved entry remains dormant rather than being deleted; selecting a compatible Material again can reactivate it. Instance Material selection is independent from its sparse named deltas, so Reset-to-inherited does not destroy Material-keyed experimentation. Runtime application considers only entries compatible with the selected Material's certified interface.

## Shader Compilation and Derived Identity

`buildShaderMaterialProject()` produces two derived contracts:

- `noveltea.shader-source-programs`: source-program compilation requests keyed by deterministic internal program identity;
- `noveltea.shader-materials`: runtime shader/material metadata using compiled program outputs.

Program identity derives from effective source inputs, interface/preset contract, target variant, compiler identity, and transitive source content. Compile outputs include exact dependency revisions. Runtime artifact preparation revalidates project shader dependency hashes before publishing binaries, so outputs compiled from a stale physical source generation are rejected.

Derived shader outputs never write into Material records and do not dirty canonical Project data.

## ActiveText Materials

ActiveText uses only the `active-text` Material role. Rich-text `[mat ...]` requires an explicit `id`; direct `[shader ...]` authoring is invalid and is not lowered into runtime shader-program metadata. Every other `[mat]` attribute names an ordinary authorable uniform on the effective certified ActiveText Material interface. Values are parsed by logical type (`float`, `vec2`, `vec3`, `vec4`, `color`, `int`, or `bool`) and normalized into typed occurrence overrides before rendering. Unknown parameters, duplicate attributes, malformed values, renderer/semantic-owned inputs, sampler names, and wrong-role Materials are hard errors.

Nested `[mat]` spans completely replace the outer Material occurrence rather than merging with it: the nested span starts from its own explicit Material ID and its own inline override set. Canonicalized override sets are part of ActiveText batch identity, so semantically identical values coalesce while differing values split. The typed override state is stored in the semantic rich-text representation and therefore survives pagination, re-realization, preview, codec round-trips, checkpoint/save/restore paths that persist semantic text, and resumed rendering. Every shipped localization catalog entry is validated through the same Material-aware resolver during package assembly.

The role reserves `s_textAtlas` at sampler stage 0 for the renderer-owned `engine.glyph_atlas` input. The built-in/default text Material and explicit ActiveText Materials both use this same contract, binder, certification metadata, and premultiplied-alpha pipeline state. The Material binder accepts occurrence uniform overrides independently of quad geometry, allowing ActiveText to use the same ordinary-uniform precedence seam as other Material hosts.

The text ABI also reserves `u_textStyleOutline`, `u_textStyleShadow`, `u_textStyleGlow`, and `u_textStyleParams` plus per-glyph attributes for cluster order, reveal, line, local UV, baseline, and distance range. Custom Materials use the shared text style shader helpers to honor the renderer's fill and shadow passes. The built-in effect presets are `typewriter-fade`, `fade-across`, `wave`, `shake`, `tremble`, `nod`, `pop`, `glow-pulse`, `glitch`, and `dissolve`; their time input is occurrence-local gameplay time.

The `noveltea.shader-source-programs` compiler envelope remains an internal compilation seam for custom-source Materials. It is not an ActiveText authoring escape hatch.

## Texture Sources

Author-settable texture slots may use:

```ts
{ $ref: { collection: 'assets', id: 'image-asset' } }
{ alias: 'ui.panel' }
{ uri: 'project:/textures/panel.png' }
```

Asset references participate in Project reference validation. Engine-bound sampler slots cannot be overridden by Material authoring.

In physical YAML, the first normalized operand above is simply `image-asset`;
the alias and URI objects retain their explicit discriminators.

For the `engine-2d` role, `s_texColor` is the renderer-owned `engine.draw_texture` input at stage 0. A Material does not author a texture source for that sampler: each draw binds the current sprite/draw texture, or a neutral opaque-white texture when the draw has no visual texture. The Material may independently specialize address as `clamp` or `repeat` and filter as `inherit`, `nearest`, or `linear`; `inherit` uses the current draw image's nearest/linear policy without changing the Material-selected address mode. There is no `$draw.texture` alias or source-string fallback in the canonical contract. The same contract-owned fixture behavior and sampling policy are used by Material preview, so preview data does not synthesize an authored `s_texColor` source. Engine2D output is premultiplied RGBA and uses the role's premultiplied-alpha pipeline state. Custom fragment shaders that finish with a straight-alpha RGBA value should include `noveltea_shader.sc` and write `noveltea_premultiply_alpha(color)`; see `SHADER.md` for the output contract and the important exception for already-premultiplied inputs such as postprocess source textures.

For the `postprocess` role, `s_texColor` is the renderer-owned `engine.postprocess_source` input at sampler stage 0. It is always bound from the current composition surface with clamp/linear sampling and cannot be assigned an authored texture source. Postprocess output is premultiplied RGBA and uses the role contract's replacement/no-blend pipeline state. Scope remains on the Postprocess Effect occurrence, allowing the same Material to be reused at either `world` or `full-game-viewport` scope.

## Validation

Material validation and resolution cover:

- canonical Material schema;
- known preset IDs;
- valid single-parent Material inheritance and preset termination;
- inheritance cycles/missing bases;
- safe contained project shader paths and explicit engine shader identities;
- preset/engine binding ownership;
- parameter value compatibility;
- texture Asset existence/type compatibility;
- orphaned configuration diagnostics;
- reflected custom shader interface compatibility during build/export.

Old `shader` references, independently editable role fields, `baseMaterialId`, positional uniform/texture arrays, Shader records, and script/shader-source Assets are not compatibility shapes and are rejected by canonical readers.

## Editor Behavior

The collective **Materials** Project destination is a searchable visual library. Material cards use the lightweight live preview renderer and open the selected Material in its own focused workbench tab; creation reuses the typed New Entity flow. Live cards are controlled by the persisted editor-wide **Live previews** preference, which defaults enabled and is not Project authoring data.

The focused Material editor edits effective values with sparse overrides and explicit provenance. Base selection includes built-in presets plus only cycle-safe Material parents. Effective parameters and textures show whether their value comes from the terminal preset, a base Material, or the current Material. Editing an inherited value creates a local sparse override; Reset deletes that local override and reveals the inherited value again. Changing the base contract retains authored named parameter/texture values and editor metadata, so incompatible entries remain diagnosable orphaned configuration rather than being deleted. Orphaned entries expose both cleanup and explicit rebind actions.

Role is read-only and comes from the terminal preset. Reflected shader inputs drive the focused parameter/texture controls for custom Materials; preset metadata and authored editor metadata decorate those inputs with labels, ranges, and control intent. The focused editor has a distinct **Renderer Inputs** section for reserved attributes, backend/predefined uniforms, and renderer-owned samplers. These entries show their physical type, semantic, and sampler stage as read-only contract data; only sampler `address`/`filter` controls explicitly allowed by the role contract are editable. Renderer-owned sampler sources remain runtime supplied.

The reusable Material Application editor uses that same certified reflected interface. It combines Material selection with per-occurrence Override/Reset controls, shows whether a value is inherited from the Material or explicitly specialized by the host, exposes compatible Property/standard-facet sources, and keeps incompatible saved entries visible as dormant configuration. Material-selector candidate previews receive the complete previewable application context: literal values, resolvable Property values, dynamic standard facets, and author-owned texture overrides. Candidate compatibility counts include saved parameter and texture deltas, so an unresolved or incompatible entry is reported as unapplied rather than silently disappearing from the preview accounting.

Preset-backed Materials expose their effective `engine:/` shader implementation without creating Project files. Built-in source opens in a read-only source tab that is deliberately outside the Files tree. **Customize Shader** copies only the selected effective stage/interface source into `shaders/materials/<material-id>/` and switches that Material stage to the new Project source in the same workspace transaction. The transaction is bound to the exact effective source identity shown by the editor, so an unsaved preset/base edit cannot cause the saved baseline's older preset source to be copied accidentally. The renderer reconciles the committed shader-path change into both its saved baseline and working document without discarding unrelated dirty Material edits. Once detached, the copied file is ordinary Project-owned source and is not rewritten by engine preset changes.

Project-backed shader rows open normal source tabs and seed the originating Material as that tab's first preview context. A shader source tab owns a local, serializable set of zero or more Material previews, distinguishes direct entrypoint users from Materials affected transitively through includes, and continuously reports the total affected Material count independently of the attached set. Direct Files/quick-open navigation auto-seeds only when exactly one Material is affected; explicit duplicate source tabs keep independent preview sets. Source moves/deletes continue to use the usage-aware Files transaction boundary.

Shader source preview compilation consumes the current dirty shader-buffer overlay, including dirty included files, without requiring a save. It compiles only browser variants for programs required by the attached preview set. Failed recompiles keep the last successful browser program visibly stale while reporting current diagnostics; shader source saving itself does not require a successful preview compile.

Material authoring previews use the lightweight workbench-group renderer described in `docs/editor/preview/MATERIAL_PREVIEW_RENDERER.md`, not a dedicated engine-preview iframe. Project-scoped CPU resources resolve effective Material data, reflected interfaces, browser shader payloads, and decoded image textures once per Project generation; each workbench group owns one shared WebGL2 renderer/context for all of its visible Material preview surfaces.

The focused Engine3D Material workbench instead uses the native Material swatch
with a local cube/plane selector. Its pipeline controls author and reset sparse
fields through the Material save unit; changing the swatch shape does not
modify the authored Material.

Transition previews supply distinct renderer-owned source and target colors and animate the
standard transition progress semantic, while leaving author-owned mask textures editable.

Custom-source Material previews compile the `essl-300` browser shader variant as derived state. Preview geometry/background metadata selects the lightweight harness, while context-heavy roles use documented representative fixtures and full-engine previews remain authoritative for runtime composition. Unsaved shader-buffer overlay compilation and source-tab comparison sets are owned by the subsequent shader-source-preview ticket rather than the focused Material editor.

Shader compiler diagnostics attempt to navigate to the affected Material/source context. Physical Project shader source remains a normal Files resource; built-in preset source is inspectable but never appears as a Project Files node.

## Runtime and Package Behavior

Runtime artifact preparation:

- resolves effective Materials;
- compiles required custom source programs for requested target variants;
- validates compiler dependency revisions against current project bytes;
- publishes reflected Material interfaces into the compiled gameplay artifact;
- emits derived `noveltea.shader-materials` runtime metadata;
- stages required compiled binaries;
- normally strips project shader source;
- includes referenced shader entrypoints and transitive project shader dependencies when the developer `--include-shader-sources`/non-stripping option is selected.

Preset-backed Materials use trusted system shader binaries and do not require project shader source files.

## Commands

`material.replaceData` is the canonical full-data mutation used by the current editor. Generic record operations continue to handle record label/tags/color and deletion/duplication where applicable. Material base relationships participate in usage/dependency analysis so deletion of a referenced base cannot silently change descendants.

## Implementation Files

Primary editor/shared files:

```text
editor/src/shared/project-schema/authoring-material-presets.ts
editor/src/shared/project-schema/authoring-materials.ts
editor/src/shared/project-schema/shader-material-project.ts
tools/project_authoring/native_runtime_artifact.cpp
editor/src/renderer/editors/materials/MaterialEditor.tsx
editor/src/renderer/shaders/shader-compile-store.ts
```

Primary native files:

```text
engine/include/noveltea/render/material.hpp
engine/include/noveltea/render/shader.hpp
engine/include/noveltea/render/shader_manifest.hpp
engine/src/render/material.cpp
engine/src/render/material_codec.cpp
engine/src/render/shader_manifest.cpp
engine/src/render/bgfx/
tools/editor_tool/shader_compiler.cpp
```

Related current documentation:

```text
docs/engine/SHADER.md
docs/engine/ASSET.md
docs/engine/SCRIPT_MODULE.md
docs/editor/export/EXPORT_AND_PACKAGING.md
```

`docs/rendering/plans/SHADER_MATERIAL_PLAN.md` is historical planning context where it conflicts with this current component contract.
