# Material Preview Renderer

This covers the live Material previews in the Material editor, the Materials library, Material selectors and
shader source tabs. They give quick feedback with sample content. Use a full engine preview when game state,
real layout, text shaping or the postprocess chain matters.

The Material editor uses the [focused engine preview](FOCUSED_PREVIEWS.md) for `engine-3d`,
`simulation`, `particle-process`, and `particle-draw`. Engine3D uses a lit cube or plane. Simulation
uses a Canvas Stage with one Simulation Surface and a native field display. Particle roles use a
Canvas Stage pairing the authored Material with its standard companion preset (`particle-draw-standard`
or `particle-process-standard`) and expose live transport, `Raw State 0..2`, `Velocity / Age`,
`Emit Burst`, `Inject Impulse`, and resource telemetry. The Material library shows a static badge for
Simulation and Particle Materials with no background ping-pong loops. The CLI uses the same native
preparation for all four roles.

## Layers

| Scope | Class | Owns |
| --- | --- | --- |
| Project | `MaterialPreviewProjectResources` | Resolved Materials, compiled shaders and decoded images. No WebGL. |
| Workbench group | `MaterialPreviewGroupRenderer` | The group's surfaces, fixtures, backgrounds and pointer input |
| Workbench group | `AuthoringWebGlGroupRenderer` | GPU work; see [Authoring WebGL renderer](AUTHORING_WEBGL_RENDERER.md) |
| Surface | `MaterialPreview` | One canvas, its size, visibility and pointer state |

Project resources are built once for each state of the Project and shared by every group. Custom shaders are
compiled for `essl-300` only. A change to the Project's meaning starts a new build; a change to editor
metadata must not. Nothing derived is written back to the Project.

A surface never creates a WebGL context. The group registers all its surfaces as one piece of scene work,
draws each one, and copies the result to that surface's canvas.

Small previews stop when scrolled out of view, and all previews stop when their editor is hidden.

## Sample content

The Material's `preview.geometry` and `preview.background` choose the fixture. Presets set defaults, and
normal inheritance applies.

- **ActiveText:** a row of sample distance-field glyphs that reveal in turn, with the real text inputs and
  compiled effect but no shaping or dialogue state.
- **RmlUi decorator:** a rounded rectangle with the generated `rmlui-decorator` inputs, without a document.
- **Hotspot:** a sprite with this surface's hover and press state.
- **Transition:** two plain colors, with progress moving back and forth.
- **Postprocess:** a plain quad, not the finished game picture.
- **2D world:** the fixture image is bound as `engine.draw_texture`, as in the game. Do not invent an
  authored texture or blend override for it.

Author textures upload their stored bytes with the slot's color space, and the shader gets
`engine.premultiplied_textures`, exactly as in the game.

Add a role's fixture in `material-preview-renderer.ts`. Do not move game state into this renderer to make a
thumbnail more realistic.

## Shader source tabs

A shader source tab shows chosen Materials beside the code.

- The editor finds the Materials that use the file directly or through `#include`. Opening the file from a
  Material selects that Material. Opening it any other way selects one only if exactly one is affected.
- Compiling is for preview only and waits for a short pause in typing. All unsaved shader files are sent as
  overlays. `native-shader-compiler-service.ts` applies them to a temporary copy of the shader folder, so
  unsaved includes count too.
- Overlay paths must stay inside the Project's `shaders/` folder. `editor-ipc-trust-boundary.ts` enforces
  this.
- After a failed compile the preview keeps the last good program, is marked stale and shows the errors.
  Invalid shader text can still be saved.

Code: `editor/src/renderer/shaders/` and `editor/src/renderer/editors/source/SourceFileEditor.tsx`.

## Material selector

`MaterialSelector` replaces a plain list of names. Editors use it through `MaterialApplicationEditor` and
`MaterialApplicationSpecializationEditor`.

- The caller gives the required role and, if needed, an extra compatibility check. Incompatible Materials
  can be shown with a reason but never selected.
- The caller can pass the values and textures already set at this use. Each is applied to a candidate only
  when a setting of the same name and compatible type exists. Renderer-owned textures are never replaced.
  Values that do not apply still count in the total shown.
- Only choosing a candidate changes the Project. Hovering and preview switches do not.

## Failures

The group's WebGL state is shown as `material-preview.webgl2-unavailable` or `material-preview.context-lost`.
A failure in one surface is `material-preview.render-failed`. None of them starts an engine preview.

## Tests

In `editor/src/renderer/test/`: `material-preview-renderer.test.ts` (binding, fixtures, recovery),
`shader-source-preview.test.ts` (source tabs), `shader-material-preview-pooling.test.tsx` (one shared
renderer) and `material-selector.test.tsx`.
