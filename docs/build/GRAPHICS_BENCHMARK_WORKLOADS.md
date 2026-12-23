# Benchmark workloads

What each `--scenario` of the [benchmark](GRAPHICS_BENCHMARK.md) measures, its options, and which comparisons
are fair. Limits are enforced in `apps/benchmark/benchmark_options.cpp`. Reports record every option.

**Quick Suite** runs six with fixed settings: `raw-bgfx-empty`, `raw-bgfx-geometry`,
`standalone-rmlui-simple`, `engine-empty`, `integrated-rmlui-controlled` and `integrated-rmlui-production`.

## Raw bgfx

Draws with bgfx alone, without the engine or RmlUi.

| Scenario | Work | Options |
| --- | --- | --- |
| `raw-bgfx-empty` | One empty frame, without even a clear | – |
| `raw-bgfx-clear` | Clear only | – |
| `raw-bgfx-single-quad` | One quad with a 1×1 texture | – |
| `raw-bgfx-geometry` | Colored rectangles in one draw | `--rect-count`, `--rect-scale` |
| `raw-bgfx-textured` | One textured quad | `--texture-size`, `--coverage` |
| `raw-bgfx-offscreen` | The same quad through a render target | `--texture-size`, `--coverage` |
| `raw-bgfx-draw-calls` | Many draws of the same area, so pixels are drawn repeatedly | `--draw-calls`, `--quad-count` and the two above |
| `raw-bgfx-composition` | A scene drawn directly, or through targets with 1 to 4 passes | `--composition-path`, `--composite-passes`, `--target-scale`, `--msaa-samples`, `--no-transparent-overlay` |

- `--coverage` is a length. Half the length covers a quarter of the pixels.
- In `raw-bgfx-composition`, compare `direct` with `offscreen` only at full scale and without MSAA. The report
  says so in `semantically_equivalent_to_direct`.
- bgfx cannot confirm the MSAA level, so the report has the requested one and a null effective one. Target
  memory is an estimate.

## RmlUi

Each pair draws the same document with RmlUi alone (`standalone-`) and through the engine (`integrated-`).

| Scenario | Work | Options |
| --- | --- | --- |
| `standalone-rmlui-simple` | Three rectangles and a line of text | – |
| `integrated-rmlui-controlled`, `integrated-rmlui-production` | The same through the engine. `controlled` turns off raster snapping and asks for direct drawing. `production` uses the engine's normal settings | – |
| `standalone-rmlui-scaling`, `integrated-rmlui-scaling` | Many elements, text lines and contexts | `--ui-preset`, `--ui-elements`, `--ui-text-lines`, `--ui-dynamic-lines`, `--ui-visible-contexts`, `--ui-empty-contexts`, `--ui-hidden-contexts`, `--ui-text-mode`, `--ui-redraw` |
| `standalone-rmlui-effects`, `integrated-rmlui-effects` | Clipping, transforms, gradients, filters, masks and nested layers | `--ui-clipping`, `--ui-transforms`, `--ui-gradients`, `--ui-filters`, `--ui-masks`, `--ui-nested-layers` |

- Presets are `balanced`, `elements-heavy`, `text-heavy`, `contexts-heavy` and `dirty-static`. Other `--ui-`
  options override parts of the preset, in any order.
- `--ui-redraw dirty-only` skips layout work, not drawing. The whole frame is still drawn.
- Effect counts share a budget that keeps the renderer within its views. A combination over it is rejected,
  and an effect that never reaches the renderer fails the trial.
- The integrated workloads need a 16:9 window. They also include the engine's composition, so the difference
  from standalone is not only RmlUi. `controlled` still draws offscreen, because RmlUi uses 2× MSAA.

## Engine

Runs the real engine, one `Engine::tick()` per frame, with a new engine for every trial.

| Scenario | Work |
| --- | --- |
| `engine-empty` | Engine services and frame, without a Project or title screen |
| `engine-compiled-empty` | A small compiled Project in one empty Room |
| `engine-compiled-menu` | The same Project with the title menu open |
| `engine-feature-lab` | A real Feature Lab package, given with `--feature-lab-package` |

- `--clock-policy fixed-step` advances the game by 1/60 second each tick, for repeatable updates. It works
  only with the three Project workloads. Real frame times still vary.
- `engine-empty` minus `raw-bgfx-empty` hints at the engine's cost per frame, but the two draw different
  things. Compare `cpu_operation_ms`, not frame rates.
- For Feature Lab, export the package first, and keep that file with the results:

```sh
build/cli/linux/noveltea --project tests/projects/feature-lab package export \
  --output build/feature-lab.ntpkg --include-unused-assets --allow-localization-warnings
./scripts/run-benchmark.sh --scenario engine-feature-lab \
  --feature-lab-package build/feature-lab.ntpkg --frames 300
```

On Android the file must already be in the app's storage, and on Web in the virtual file system.

## Native 2D renderer

Uses the engine's `Renderer`, fonts and shaders, without the engine tick or RmlUi.

| Scenario | Work | Options |
| --- | --- | --- |
| `native-2d-geometry` | A grid of quads | `--native-quads`, `--native-texture-size` (0 means plain color) |
| `native-2d-text-static` | Text shaped once and drawn every frame | `--native-glyphs` |
| `native-2d-text-dynamic` | Text shaped again every frame | `--native-glyphs` |
| `native-shader-material` | The same grid with a Material shader | As for geometry |
| `native-postprocess` | The grid with full-screen effect passes | `--composition-path`, `--composite-passes`, `--shader-tint`, `--shader-scope` |

- `native-postprocess` needs `direct` with 0 passes, or `offscreen` with 1 to 4. It always uses the full
  target size. Change `--width` and `--height` instead of using `--target-scale`.
- A tint below 1 changes the picture. Compare speeds with the neutral tint, 1.

## Video

| Scenario | Work |
| --- | --- |
| `video-decode` | Decodes VP9 frames on the CPU, without graphics. Not on Web |
| `video-upload` | Decodes, uploads and converts frames, without drawing them |
| `video-present` | Also draws the video in a world |

- `video-decode` leaves out keyframes and decoder setup. Its result is work units per second, not FPS.
- The graphics workloads show the video at its own speed, so many frames only reuse the last picture.
- Do not subtract one workload from another to get the time of a step, because the steps overlap.
- The test video is tiny, so many devices decode it on the CPU. The report names the decoder. Web cannot say
  whether decoding used hardware.

## CPU and assets

| Scenario | Work in one unit | `--cpu-work-units` |
| --- | --- | --- |
| `cpu-lua` | 64 additions through `ScriptRuntime` | 1 to 4096 |
| `cpu-runtime-session` | One 16,667 µs time step in `RuntimeSession` | 1 to 4096 |
| `cpu-flow-prediction` | One `FlowPredictor` run on a small compiled Project | 1 to 4096 |
| `asset-source-read` | Reads a Feature Lab PNG, without decoding it | 1 to 64 |
| `asset-project-prepare` | Reads and decodes compiled Project JSON | 1 to 64 |
| `asset-texture-realize` | Loads PNG textures up to the GPU. Needs graphics | 1 to 64 |

- Here a "frame" is a batch of units. The report gives batches per second and no FPS. Do not compare these
  numbers with graphics workloads.
- `--asset-cache cold` clears only NovelTea's asset memory. The operating system, browser and GPU driver may
  still have the data.
- They do not support fixed step, capacity search or graphics options.

<!-- not-in-repo: build/ -->
