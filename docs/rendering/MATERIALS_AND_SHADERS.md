# Materials and Shaders

## Owns / does not own

Owns the Material contract between authors and the renderer: presets, inheritance, parameters, textures,
shader source, compilation and binding.

Folder: `engine/shaders/`. The code is spread over `engine/contracts/materials.json`,
`tools/project_authoring/`, `tools/editor_tool/` and `engine/src/render/`.

Does not own:

- **Passes, surfaces and draw order:** [renderer](RENDERER.md).
- **Stages and Room transitions that use Materials:** [rendering](OVERVIEW.md).
- **Fonts, glyphs and ActiveText playback:** [text](TEXT_IMPLEMENTATION.md).
- **Layouts and RCSS:** [runtime UI](../ui/OVERVIEW.md).
- **Loading and memory:** [assets](../assets/OVERVIEW.md).
- **Material preview windows:** [preview renderer](../editor/preview/MATERIAL_PREVIEW_RENDERER.md).

## How it works

A **Material** is an authored record. A **Material Preset** is an engine contract that every Material
ends at. The preset gives it a **role**, such as `engine-2d` or `transition`, which decides the shader
inputs the renderer owns and how output is blended.

1. The author picks a preset or another Material as base, and overrides parameters, textures or shader
   stages.
2. The native Project session resolves inheritance and checks the result against the registry.
3. For custom source, `ShaderCompilerService` compiles each variant, reflects its inputs and checks them
   against the role (and certifies each fragment variant independently for `u_outputPipeline` when
   `shaderOutput` is `sdr-and-linear-hdr`). Preset Materials use programs shipped with the engine.
4. Play and export write `shader-materials.json`, starting in `native_runtime_material_metadata()`. It
   holds final values and program paths, without inheritance.
5. The package loader checks that every Material has a program for every packaged variant.
6. `runtime_presentation.cpp` chooses each occurrence's Material and parameter values.
7. `BgfxMaterialBinder` binds the program, uniforms and textures for each draw.

[Curve and gradient parameters](../engine/MATERIAL.md#curves-and-gradients) travel as stops through all
of these steps. The binder bakes them into one `s_paramLut` strip per distinct set of values, and
equal sets share a texture. The registry's `parameterLutStage` and `parameterLut` are left out of the
contract fingerprints, because Materials without such parameters compile exactly as before.

The editor's Material previews use a separate WebGL path, built from the same registry in TypeScript.

## Main files

Contract and source:

- `engine/contracts/materials.json`: roles and presets
- `scripts/contracts/generate-materials.mjs`: writes the C++ and TypeScript copies
- `engine/shaders/bgfx/`: engine shaders and shared includes
- `engine/shaders/bgfx/nt_particle_*.sh`: particle state, process and draw headers for authors
- `cmake/NovelTeaShaderManifest.cmake`: programs shipped with the engine

Authoring and compilation:

- `editor/src/shared/project-schema/authoring-materials.ts`: record schema and TypeScript resolution
- `editor/src/shared/project-schema/authoring-material-applications.ts`: per-use overrides
- `tools/project_authoring/material_semantics.cpp`: native resolution and validation
- `tools/project_authoring/native_runtime_materials.cpp`: runtime document
- `tools/editor_tool/shader_compiler.cpp`: compilation, includes, reflection, contract checks
- `editor/src/renderer/editors/materials/MaterialEditor.tsx`: editor

Runtime, in `engine/src/`:

- `render/material.cpp`, `render/material_codec.cpp`: definitions and strict decoding
- `render/shader_manifest.cpp`: which program a Material uses
- `render/bgfx/bgfx_material_binder.cpp`: binding for every role
- `render/material_parameter_value.cpp`: values, and baking curves and gradients
- `render/bgfx/material_parameter_lut_cache.cpp`: shared strip textures
- `render/bgfx/bgfx_shader_loader.cpp`: active variant and loading
- `ui/rmlui/rmlui_bgfx_noveltea_adapter.cpp`: Materials in RCSS

## Common changes

### Change how a built-in preset looks

Edit its fragment or vertex source in `engine/shaders/bgfx/`. `materials.json` names the files. If the
default values or inputs change, edit the registry too and regenerate.

### Add a preset

1. Add it to `materials.json`, and to `expectedPresetIds` in `generate-materials.mjs`. Run the generator
   and keep its output.
2. Add its shaders, and its program to `NovelTeaShaderManifest.cmake` under the same `programName`. If it
   declares a curve or gradient, define `NOVELTEA_PARAM_LUT_STAGE` in `CompileNovelTeaShaders.cmake`.
3. Extend `material-contract-registry.test.ts` (`editor/src/renderer/test/`) and
   `shader_compiler_tests.cpp`.

### Add a value the renderer supplies to shaders

1. Add the semantic to the roles that offer it in `materials.json`, and regenerate.
2. Add it to `ShaderInputSemantic` in `engine/include/noveltea/render/shader.hpp`, to both conversions
   (`material.cpp`, `material_codec.cpp`), and to `authoring-shaders.ts` beside the record schema.
3. Add it to `ShaderStandardInputs` in `shader.hpp`, and return it in `bgfx_material_binder.cpp`. Set
   frame-wide values in `Engine::render()`, and per-draw values in `bgfx_geometry_submission.cpp`, for
   example in `submit_transition_quad()`.
4. Supply it in `editor/src/renderer/material-preview/material-preview-renderer.ts`.

### Add a Material field

Follow [the record route](../engine/RECORD_CHANGE_ROUTE.md#add-a-field). Also resolve the field in
`material_semantics.cpp`, write it in `native_runtime_materials.cpp`, and decode it in
`material_codec.cpp`. The preview path needs it in `shader-material-project.ts`.

### Let another record use Materials

1. Add `materialApplicationSchema` to its schema, and lower it in
   `tools/project_authoring/native_authoring_shared.cpp`.
2. Apply its values in `engine/src/presentation/runtime_presentation.cpp`.
3. Reuse `MaterialApplicationEditor.tsx` (`editor/src/renderer/components/materials/`), and include its textures in prefetch
   (`engine/src/assets/structured_prefetch.cpp`).

### Change which override wins

Edit `runtime_presentation.cpp`, and keep the [documented order](../engine/MATERIAL.md#material-applications)
current.

## Rules

- Players never compile shaders, and packages never contain a compiler.
- Draw only through bgfx. Never call a graphics API directly.
- The renderer or export target chooses the shader variant, never a Material.
- Shaders are source files under `shaders/`, never a Project record or an Asset kind.
- Color roles output premultiplied RGBA. The `simulation` and `particle-process` roles write [raw floating-point state](../engine/SHADER.md#simulation-data-output) with replacement writes and point/clamp previous-state sampling.
- Particles are three `vec4` values, read only through [`NtParticle`](../engine/SHADER.md#particle-state-and-drawing). Age and lifetime are seconds there, whatever the pool stores.
- `particle-process` code must stay valid in a compute shader. The compiler rejects derivatives, `gl_FragCoord` and `discard` after preprocessing.
- Curves and gradients change only through authored data. Baking for the preview
  (`editor/src/shared/material-parameter-lut.ts`) must match `bake_material_lut`.
- Upload author textures as stored. Only what changes the texture itself may split an upload.
- Authors never set renderer-owned inputs. Take their names and stages from the registry.
- Compiler reflection decides which inputs exist. Never parse shader text for them.
- Compiled paths and fingerprints are derived. Never store them in a Material.
- Keep overrides that no longer match an input, and warn about them.
- Never hide a failed Material. Report its ID, role and variant.
- A decorator Material cannot change RmlUi layers, clipping, transforms or passes.
- Keep NovelTea types out of the separate `rmlui-bgfx` project.

## Testing

See [Build and Verify](../build/BUILD_AND_VERIFY.md).

- `node scripts/contracts/generate-materials.mjs --check`: generated files
- `noveltea_content_tests` (`tests/render/`): decoding, programs, packages, compiler contract checks
- `noveltea_render_backend_tests` (`tests/render/material_binder_tests.cpp`): binding
- `noveltea_presentation_tests`: override order
- `native_authoring_material`, `native_cli_shader_integrity`, `native_cli_shader_validation_cache`:
  native authoring
- Editor tests named `material-*` and `shader-*` in `editor/src/renderer/test/`

## Read more

- [Material](../engine/MATERIAL.md): inheritance, overrides, precedence, sampling, editor behavior
- [Shader](../engine/SHADER.md): writing shaders, reserved inputs, 3D and text inputs, compilation
- [Renderer](RENDERER.md): where bound Materials are drawn
- [Exporting packages](../editor/export/EXPORT_AND_PACKAGING.md)
