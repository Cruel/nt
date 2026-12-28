# Material Entity

## Purpose

Materials are NovelTea's only authored rendering records. A Material holds rendering values, inheritance, texture assignments, optional shader-stage overrides and preview settings. Shader programs are derived from built-in Material Presets and source files; there is no authored Shader record.

Read this page when changing the authored record, inheritance, overrides or the editor. [Shader](SHADER.md) covers shader source and the renderer contract. [Materials and shaders](../rendering/MATERIALS_AND_SHADERS.md) is the area guide.

## Authoring Data Model

Materials are stored under `/materials/{materialId}`. The canonical shape is `materialDataSchema` in `editor/src/shared/project-schema/authoring-materials.ts`:

- `base`: one built-in preset or one other Material
- `shader`: optional `vertex`, `fragment` and `varying` sources, at least one if present
- `shaderOutput`: optional `sdr` or `sdr-and-linear-hdr`, scene roles (`engine-2d`, `engine-3d`, `particle-draw`) only; custom scene fragments default to `sdr`
- `alphaMode`, `alphaCutoff`, `doubleSided`: `engine-3d` only
- `parameters`, `textures`: sparse overrides keyed by name
- `preview`: geometry and background for the editor

A shader source is `{ kind: 'project', path: 'shaders/...' }` or `{ kind: 'engine', path: 'engine:/...' }`. Project files live beneath `shaders/`; `engine:/` is read-only. A Material never stores compiled paths, compiler fingerprints or Shader IDs. There is no blend field: blending belongs to the role.

## Material Presets

Built-in Material Presets are stable engine contracts, defined in `engine/contracts/materials.json`. Every Material resolves to exactly one of them. They cover 2D drawing, ActiveText and its effects, RmlUi decorators, postprocess, hotspot overlays, Room transitions, and unlit, PBR, toon and MToon 3D shading.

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
- default engine vertex and fragment shaders;
- varying/interface definition;
- engine-owned versus author-settable parameter/sampler metadata;
- default pipeline behavior;
- preview harness metadata.

Role is therefore derived from the terminal preset and is not an independently editable Material field. A preset-backed Material requires no project shader source files.

Hotspot overlay presets use the same strict contract machinery as the other Material roles. The `hotspot-overlay-alpha` preset requires the renderer-owned `s_hotspotImage` sampler at stage 0 and disables `s_hotspotMask`; `hotspot-overlay-custom` requires both `s_hotspotImage` at stage 0 and the renderer-owned `s_hotspotMask` at stage 1. The image sampler is fixed to clamp addressing while inheriting the source image's nearest/linear filtering, and the mask is fixed to clamp-nearest. Neither renderer-owned source may be assigned by Material authoring. Hotspot state such as bounds, hover/press state, and image/mask dimensions remains available through standard semantic bindings, but custom hotspot shaders need not declare those optional inputs. Both presets use premultiplied-alpha output and blending.

## Inheritance and Overrides

Material inheritance is single-parent. A Material's immediate base may be a preset or another Material, but every valid chain must terminate at a built-in preset. Cycles and missing bases are errors.

Inheritance uses sparse overrides. Parameter and texture slots are keyed by stable semantic names rather than array position. Shader-stage and preview overrides are likewise sparse. Pipeline blend/output-alpha policy belongs to the canonical role contract; scene roles (`engine-2d` and `engine-3d`) inherit sparse `shaderOutput` (`sdr` or `sdr-and-linear-hdr`, defaulting to `sdr` for custom fragments and recertifying any replaced fragment), and Engine3D additionally supports sparse `alphaMode`, `alphaCutoff`, and `doubleSided` overrides. Effective resolution records provenance so the editor can distinguish preset, inherited Material, and current-Material values. Resetting an override reveals the inherited value again. Postprocess scope is not Material state; each Postprocess Effect occurrence owns its `world` or `full-game-viewport` scope independently.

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

For custom shader inputs, `type` is the logical authoring/runtime type layered over NovelTea's portable physical `vec4` shader ABI. Supported logical types are `float`, `vec2`, `vec3`, `vec4`, `color`, `int`, `bool`, `curve`, and `gradient`. Once a logical type or renderer binding has been introduced by a preset/base Material, descendants may override the value or editor metadata but may not reinterpret that inherited type/binding. Unbound inputs without an authored value receive deterministic zero/false defaults; `int` values are restricted to `[-16777216, 16777216]` so they remain exact through the physical float representation.

### Curves and gradients

A `curve` or `gradient` parameter holds its stops inline, as the whole value:

```yaml
parameters:
  u_falloff:
    type: curve
    value:
      - { t: 0, value: 0, mode: smooth }
      - { t: 1, value: 2.5, mode: linear }
  u_ramp:
    type: gradient
    value:
      - { t: 0, rgba: [1, 0.2, 0, 1] }
      - { t: 1, rgba: [0, 0, 0.4, 0] }
```

- A value has 1 to 16 stops. `t` is from 0 to 1 and never decreases. Two stops at the same `t` make a hard step.
- `mode` (`linear` or `smooth`) shapes the segment from that stop to the next. Curve values may be negative or above 1.
- `rgba` is straight-alpha sRGB from 0 to 1. Colors blend in linear light, and alpha blends linearly.
- Without a value, a curve rises from 0 to 1 and a gradient runs from black to white.
- An override replaces all stops.

Only authored data can set them: a Material, a Material Application or a Text Style. Lua, Scene parameter changes, motion tracks, Properties and rich-text markup cannot, and they accept no renderer binding.

A custom shader must have the parameter declared in its Material before it can sample it. See [Curve and gradient parameters](SHADER.md#curve-and-gradient-parameters). `engine-3d-mtoon` rejects both types because it uses all 16 sampler stages.

### Texture overrides

Texture overrides separate source ownership from sampling policy. Author-owned slots may contain a `source`, `address` (`clamp` or `repeat`), `filter` (`nearest` or `linear` after runtime lowering), binding metadata, and editor metadata. Renderer-owned slots never accept an authored source, but may store sparse `address`/`filter` policy when their role contract explicitly permits it. A missing `source` therefore means either that the current Material inherits an author-owned source or that the source is renderer-owned; an empty URI is not a valid way to clear a texture. `engine.draw_texture` additionally permits `filter: "inherit"`, which preserves the draw image's nearest/linear sampling while applying the Material's address mode.

### Color space and alpha interpretation

An author-owned slot also says how to read the image's stored bytes. Both fields are sparse and inherit
like `address` and `filter`:

- `colorSpace`: `linear` (default) returns the stored numbers, which is right for masks, weights and
  packed channels. `srgb` decodes RGB to linear light when sampling. Alpha is never decoded.
- `alphaInterpretation`: `straight` (default) or `premultiplied`. It only describes the image: the upload
  keeps the stored bytes, and the shader receives the setting through `engine.premultiplied_textures`.
  See [Shader](SHADER.md#author-texture-alpha). A `premultiplied` slot with no parameter bound to that input
  gets a warning.

The registry's `colorSpacePolicy` and `alphaPolicy` limit built-in slots. Engine3D color slots are always
sRGB and its data slots always linear, and the transition rule image is linear. Engine3D has no input that
reports alpha, so its slots only accept `straight`. The renderer interprets its own textures, so
renderer-owned slots reject both fields.

A per-use texture override replaces only the image. The slot keeps its color space, alpha interpretation
and address mode. Color space affects sampling only: Canvas and World output stay display-encoded.

Slots share one GPU upload when path, color space and mip chain match. `linear` filtering has a mip chain
and `nearest` does not. Address mode and alpha interpretation never create another upload.

## Shader Interface and Reflection

For custom-source Materials, shader compiler reflection is the structural source of truth for uniforms and sampled images. Material authoring data stores logical types, values, bindings, editor metadata, inheritance, and preview configuration; it does not redundantly declare the physical GPU interface.

The native compiler certifies each source program against the terminal preset's canonical contract identity/fingerprint. Renderer-owned attributes/varyings/uniforms/samplers retain their reserved names, physical types, and sampler stages. A Material varying source extends the preset's base varying definition and may not redefine renderer-owned names or semantics. Ordinary author uniforms must reflect as scalar physical `vec4` slots; author matrices and uniform arrays are rejected, while engine-owned matrix uniforms remain legal.

Preset metadata and role-standard semantics decorate compatible reflected inputs. Engine-bound reflected inputs and role-reserved renderer uniforms (such as `u_outputPipeline` on `engine-2d` and `engine-3d`) remain runtime-owned, are excluded from editable parameters and orphan diagnostics, and reject authored or runtime overrides. Reflected author-settable inputs and effective `shaderOutput` capability are published into the compiled Material interface and runtime shader metadata used by reachable-use validation, admission, Scene/Lua/save-state checks, and binding.

If authored parameter or texture configuration no longer exists in the reflected interface, NovelTea retains that configuration and reports it as orphaned. It is not destructively removed during shader edits.

## Material Applications

Presentation hosts specialize a Material through the shared `MaterialApplication` authoring contract. A Material Application stores one Material selection plus sparse named parameter sources and sparse author-owned texture sources. It never copies inherited Material defaults: resetting an occurrence override deletes only that sparse delta and reveals the Material value below it.

Layouts, Scenes, Characters, Stage meshes and sprites, Input Region highlights and Interactables all use this contract. Interactables have an extra layer: a Definition owns the application, and each Instance stores only an optional Material replacement and sparse overrides. An Instance entry wins over the matching Definition entry; an absent entry falls through to the Definition and then to the Material. Clearing an entry never rewrites a lower layer.

A parameter override is a literal, a binding to a compatible Property, or a standard facet: `occurrence-time`, `paint-width`, `paint-height`, `viewport-width`, `viewport-height` or `camera-zoom`. Facets are scalar floats. The runtime resolves the value for each occurrence and passes only that value to the renderer.

`engine/src/presentation/runtime_presentation.cpp` combines authored overrides with runtime state. For an Interactable, the Material selection is, highest first:

1. Instance runtime selection
2. Instance authored override
3. Definition runtime selection
4. Definition authored Material

Each parameter of an Interactable's selected Material is, highest first:

1. Instance runtime value
2. Instance authored override
3. Definition runtime value
4. Definition authored override
5. Material-wide runtime value
6. The Material's own value or its preset default

A runtime layer holds a value or a binding. Runtime parameters are keyed by scope, Material and name, so they stay dormant while another Material is selected and return with it. Clearing a layer reveals the next one and never changes compiled data. Renderer-owned inputs are rejected at every layer. Selections and parameters are saved in checkpoints.

Other hosts have no runtime selection and no Definition layer. Their parameters use the occurrence's runtime value, then its authored override, then the Material-wide runtime value, then the Material. Scenes can set or tween the occurrence value, and Lua sets any runtime layer with `noveltea.presentation.set_material_parameter`. Input Region highlights use authored overrides only. Stage Output passes have no occurrence value.

Texture specialization is permitted only for author-owned sampled images. Renderer-owned inputs such as Engine2D `s_texColor` remain contract supplied and cannot be replaced by a Material Application. Application texture Assets participate in dependency collection/prefetch and are supplied to the renderer as occurrence texture overrides for compatible author-owned sampler names.

Named application entries are non-destructive across Material changes at both Definition and Instance layers. If the newly selected effective Material does not expose a compatible authorable parameter or texture slot, the saved entry remains dormant rather than being deleted; selecting a compatible Material again can reactivate it. Instance Material selection is independent from its sparse named deltas, so Reset-to-inherited does not destroy Material-keyed experimentation. Runtime application considers only entries compatible with the selected Material's certified interface.

## Shader Compilation and Derived Identity

See [Source compilation](SHADER.md#source-compilation) and [Runtime metadata](SHADER.md#runtime-metadata). Derived shader outputs are never written into Material records and never make a Project dirty.

## ActiveText Materials

ActiveText uses only the `active-text` Material role. Rich text selects one with `[fx=material-id parameter=value]`, and the Material ID is required; direct `[shader ...]` authoring is invalid and is not lowered into runtime shader-program metadata. Every attribute after the ID names an ordinary authorable uniform on the effective certified ActiveText Material interface. Values are parsed by logical type (`float`, `vec2`, `vec3`, `vec4`, `color`, `int`, or `bool`) and normalized into typed occurrence overrides before rendering. Unknown parameters, duplicate attributes, malformed values, renderer/semantic-owned inputs, sampler names, and wrong-role Materials are hard errors.

Nested `[fx=...]` spans completely replace the outer Material occurrence rather than merging with it: the nested span starts from its own explicit Material ID and its own inline override set. Canonicalized override sets are part of ActiveText batch identity, so semantically identical values coalesce while differing values split. The typed override state is stored in the semantic rich-text representation and therefore survives pagination, re-realization, preview, codec round-trips, checkpoint/save/restore paths that persist semantic text, and resumed rendering. Every shipped localization catalog entry is validated through the same Material-aware resolver during package assembly.

The role reserves `s_textAtlas` at sampler stage 0 for the renderer-owned `engine.glyph_atlas` input. The built-in/default text Material and explicit ActiveText Materials both use this same contract, binder, certification metadata, and premultiplied-alpha pipeline state. The Material binder accepts occurrence uniform overrides independently of quad geometry, allowing ActiveText to use the same ordinary-uniform precedence seam as other Material hosts.

The text ABI also reserves `u_textStyleOutline`, `u_textStyleShadow`, `u_textStyleGlow`, and `u_textStyleParams` plus per-glyph attributes for cluster order, reveal, line, local UV, baseline, and distance range. Custom Materials use the shared text style shader helpers to honor the renderer's fill and shadow passes. The built-in effect presets are `typewriter-fade`, `fade-across`, `wave`, `shake`, `tremble`, `nod`, `pop`, `glow-pulse`, `glitch`, and `dissolve`; their time input is occurrence-local gameplay time.

## Texture Sources

Author-settable texture slots may use:

```ts
{ $ref: { collection: 'assets', id: 'image-asset' } }
{ alias: 'ui.panel' }
{ uri: 'project:/textures/panel.png' }
```

Use an Asset reference. Aliases resolve only in editor previews: Play and packages write `alias:...` unresolved, which the runtime does not accept as a texture path. Asset references participate in Project reference validation. Engine-bound sampler slots cannot be overridden by Material authoring.

In physical YAML, the first normalized operand above is simply `image-asset`;
the alias and URI objects retain their explicit discriminators.

For the `engine-2d` role, `s_texColor` is the renderer-owned `engine.draw_texture` input at stage 0. A Material does not author a texture source for that sampler: each draw binds the current sprite/draw texture, or a neutral opaque-white texture when the draw has no visual texture. The Material may independently specialize address as `clamp` or `repeat` and filter as `inherit`, `nearest`, or `linear`; `inherit` uses the current draw image's nearest/linear policy without changing the Material-selected address mode. There is no `$draw.texture` alias or source-string fallback in the canonical contract. The same contract-owned fixture behavior and sampling policy are used by Material preview, so preview data does not synthesize an authored `s_texColor` source. Engine2D output is premultiplied RGBA and uses the role's premultiplied-alpha pipeline state. Custom fragment shaders that finish with a straight-alpha RGBA value should include `noveltea_shader.sc` and write `noveltea_premultiply_alpha(color)`; see `SHADER.md` for the output contract and the important exception for already-premultiplied inputs such as postprocess source textures.

For the `postprocess` role, `s_texColor` is the renderer-owned `engine.postprocess_source` input at sampler stage 0. It is always bound from the current composition surface with clamp/linear sampling and cannot be assigned an authored texture source. Postprocess output is premultiplied RGBA and uses the role contract's replacement/no-blend pipeline state. A saved Postprocess Effect selects either `world` or `full-game-viewport` scope.

A Canvas or World Stage Output may declare up to four `postprocess` Material Applications in the Outputs Inspector or in its Stage record. Passes consume the preceding premultiplied SDR image in list order. The viewport or named Render Surface publishes its complete result only after all passes bind. A Material may appear more than once, each time with independent sparse parameter and author-owned image overrides. Reset an override to use the Material's inherited value. These passes belong to the Stage definition and add no saved effect instances.

Each parameter of a pass is a literal, a Property binding or a standard facet:

- A Property binding reads a Global Property from the published snapshot. A Stage is reusable and has no Property owner, so Room, Character and Interactable Properties are rejected. Floats accept number and integer Properties, ints accept integer, bools accept boolean. A null value reveals the next layer.
- The pass override wins, then the Material-wide runtime value, then the Material or preset default. A Material-wide tween animates only the passes that inherit the parameter. Tracks, controllers, drivers and Composition inputs cannot address a pass.
- `paint-width` and `paint-height` are the logical output frame. `viewport-width` and `viewport-height` are the pixels of its target. `camera-zoom` is the zoom of the Camera that produces the output, and is 1 for a World Camera unless a Stage Controller sets a zoom. Global Postprocess Effects keep their own facet values.
- `occurrence-time` counts seconds since the Stage was mounted. A pass may set `clock` to `gameplay` (the default, not stored) or `unscaled`, which keeps running while the game is paused. A Material-wide facet binding uses its own clock.

Recomposition, a hidden viewport and passive Save keep the phase. Load, Rollback, Semantic Skip and a remount start it again, and no phase is saved. Each side of a transition has its own phase. Focused scrubbing and `noveltea render stage` measure from zero, so time equals `sampleTimeMs / 1000` on the first seek too. Previews without a running game show the authored default of a Global Property.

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

Readers reject every other shape, including Shader records and shader-source Assets.

## Editor Behavior

The collective **Materials** Project destination is a searchable visual library. Material cards use the lightweight live preview renderer and open the selected Material in its own focused workbench tab; creation reuses the typed New Entity flow. Live cards are controlled by the persisted editor-wide **Live previews** preference, which defaults enabled and is not Project authoring data.

The focused Material editor edits effective values with sparse overrides and explicit provenance. Base selection includes built-in presets plus only cycle-safe Material parents. Effective parameters and textures show whether their value comes from the terminal preset, a base Material, or the current Material. Editing an inherited value creates a local sparse override; Reset deletes that local override and reveals the inherited value again. Changing the base contract retains authored named parameter/texture values and editor metadata, so incompatible entries remain diagnosable orphaned configuration rather than being deleted. Orphaned entries expose both cleanup and explicit rebind actions.

Role is read-only and comes from the terminal preset. Reflected shader inputs drive the focused parameter/texture controls for custom Materials; preset metadata and authored editor metadata decorate those inputs with labels, ranges, and control intent. The focused editor has a distinct **Renderer Inputs** section for reserved attributes, backend/predefined uniforms, and renderer-owned samplers. These entries show their physical type, semantic, and sampler stage as read-only contract data; only sampler `address`/`filter` controls explicitly allowed by the role contract are editable. Renderer-owned sampler sources remain runtime supplied.

The reusable Material Application editor uses that same certified reflected interface. It combines Material selection with per-occurrence Override/Reset controls, shows whether a value is inherited from the Material or explicitly specialized by the host, exposes compatible Property/standard-facet sources, and keeps incompatible saved entries visible as dormant configuration. Material-selector candidate previews receive the complete previewable application context: literal values, resolvable Property values, dynamic standard facets, and author-owned texture overrides. Candidate compatibility counts include saved parameter and texture deltas, so an unresolved or incompatible entry is reported as unapplied rather than silently disappearing from the preview accounting.

Preset-backed Materials expose their effective `engine:/` shader implementation without creating Project files. Built-in source opens in a read-only source tab that is deliberately outside the Files tree. **Customize Shader** copies only the selected effective stage/interface source into `shaders/materials/<material-id>/` and switches that Material stage to the new Project source in the same workspace transaction. The transaction is bound to the exact effective source identity shown by the editor, so an unsaved preset/base edit cannot cause the saved baseline's older preset source to be copied accidentally. The renderer reconciles the committed shader-path change into both its saved baseline and working document without discarding unrelated dirty Material edits. Once detached, the copied file is ordinary Project-owned source and is not rewritten by engine preset changes.

Project-backed shader rows open normal source tabs and seed the originating Material as that tab's first preview context. A shader source tab owns a local, serializable set of zero or more Material previews, distinguishes direct entrypoint users from Materials affected transitively through includes, and continuously reports the total affected Material count independently of the attached set. Direct Files/quick-open navigation auto-seeds only when exactly one Material is affected; explicit duplicate source tabs keep independent preview sets. Source moves/deletes continue to use the usage-aware Files transaction boundary.

Shader source preview compilation consumes the current dirty shader-buffer overlay, including dirty included files, without requiring a save. It compiles only browser variants for programs required by the attached preview set. Failed recompiles keep the last successful browser program visibly stale while reporting current diagnostics; shader source saving itself does not require a successful preview compile.

Material authoring previews use the lightweight workbench-group renderer described in [Material preview renderer](../editor/preview/MATERIAL_PREVIEW_RENDERER.md), not a dedicated engine-preview iframe. Project-scoped CPU resources resolve effective Material data, reflected interfaces, browser shader payloads, and decoded image textures once per Project generation; each workbench group owns one shared WebGL2 renderer/context for all of its visible Material preview surfaces.

The focused Engine3D Material workbench instead uses the native Material swatch
with a cube/plane selector. The selected shape is saved as `preview.geometry`. The pipeline
controls set and reset the sparse `alphaMode`, `alphaCutoff` and `doubleSided` fields.

Transition previews supply distinct renderer-owned source and target colors and animate the
standard transition progress semantic, while leaving author-owned mask textures editable.

Custom-source Material previews compile the `essl-300` browser shader variant as derived state. Preview geometry/background metadata selects the lightweight harness, while context-heavy roles use documented representative fixtures and full-engine previews remain authoritative for runtime composition.

Shader compiler diagnostics attempt to navigate to the affected Material/source context. Physical Project shader source remains a normal Files resource; built-in preset source is inspectable but never appears as a Project Files node.

## Runtime and Package Behavior

Runtime preparation resolves Materials, compiles the custom programs for each requested variant and publishes the reflected interfaces into the compiled Project. A preset Material uses shipped programs and compiles nothing. [Shader](SHADER.md#export-and-packages) describes what a package contains.

A Material that cannot be bound is always reported. A Stage frame with one is rejected, and the previous frame stays. Direct draws fall back instead: a missing author texture becomes a checkerboard, ActiveText uses the built-in text Material, and a failed global Postprocess Effect pass becomes a plain copy.

## Commands

`material.replaceData` is the editor's full-data mutation. Generic record commands handle labels, tags, duplication and deletion. A Material used as a base counts as a usage, so deleting it cannot silently change its descendants.

## Read more

- [Materials and shaders](../rendering/MATERIALS_AND_SHADERS.md): main files and common changes
- [Shader](SHADER.md): shader source, renderer contract, compilation
- [Asset](ASSET.md): images used as textures
- [Material preview renderer](../editor/preview/MATERIAL_PREVIEW_RENDERER.md)
