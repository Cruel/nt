# Graphics and CPU benchmark

`noveltea-benchmark-app` times fixed workloads on Linux, Web and Android: plain bgfx, RmlUi, the native 2D
renderer, the whole engine, and CPU work such as Lua and asset loading. This page covers running it, reading
the results and adding a workload. The workloads and their options are in
[benchmark workloads](GRAPHICS_BENCHMARK_WORKLOADS.md).

Other performance tools: the [2D performance gate](SPATIAL_QUALIFICATION.md#2d-performance-gate) decides
whether ordinary 2D games became slower, and the [CLI benchmark](CLI_BENCHMARK.md) times `validate`. A small
JSON and Lua program, `tools/benchmark`, is built with `-DNOVELTEA_BUILD_BENCHMARKS=ON` and used only by
`scripts/release_benchmark.py`, which also records file sizes.

## Run it

```sh
./scripts/run-benchmark.sh                       # build Release and open the dashboard
./scripts/run-benchmark.sh --scenario native-2d-geometry --native-quads 256 --frames 300 --repeats 3
./scripts/run-benchmark.sh --no-build --quick-suite --smoke
./scripts/run-benchmark-web.sh --no-build --scenario raw-bgfx-geometry --frames 300
./scripts/run-benchmark-android.sh -- --scenario raw-bgfx-geometry --smoke --no-ui
./scripts/run-benchmark-android.sh --no-build --pull   # copy reports from the device
```

The scripts build the optimized `*-benchmark-release` build of the platform. `--debug` builds Debug, which is
only for checking correctness.

| Option | Meaning | Default |
| --- | --- | --- |
| `--scenario ID` | Workload. `--quick-suite` runs six standard ones in order | `raw-bgfx-empty` |
| `--seconds N` or `--frames N` | Measure for a time or a number of frames (at most 300,000) | 10 seconds |
| `--warmup-seconds N` | Time before measuring | 3 |
| `--repeats N` | Independent trials, 1 to 20 | 1 |
| `--profile clean` or `diagnostic` | See [Clean and Diagnostic](#clean-and-diagnostic) | `clean` |
| `--width`, `--height`, `--native-resolution`, `--vsync` | Window size and VSync | 1280×720, off |
| `--raw-samples` | Also store every frame time | off |
| `--smoke` | 30 frames without warmup, for checking that it works | – |
| `--config FILE` | All settings from one JSON file. Do not mix with other options except `--output` | – |
| `--ui`, `--no-ui` | Open the dashboard, or not. Any run option implies `--no-ui` | – |

`--help` lists every option. Unknown or conflicting options are rejected, never corrected. Example files are
`apps/benchmark/*.json`.

Results are local and ignored by Git: `build/<preset>/benchmarks/` on Linux, a download on Web, and private
app storage on Android, which `--pull` copies. Post numbers that matter on the issue.

### The dashboard

It has tabs for choosing a workload, settings, results and comparing two reports, and it can save up to 32
settings. It is closed completely before a measurement and opened again afterwards, so ImGui is never
measured. The results show the settings of the finished run, not the ones being edited.

### Platform notes

- **WSL2 with NVIDIA:** set `GALLIUM_DRIVER=d3d12`, `MESA_D3D12_DEFAULT_ADAPTER_NAME=NVIDIA`, and put
  `/usr/lib/wsl/lib` in `LD_LIBRARY_PATH`. Check with `glxinfo -B` that the renderer is accelerated.
- **Web:** needs the Emscripten SDK and a browser with WebGL2. Options become URL parameters, so never put
  secrets in a configuration. The browser sets the pace, one frame per animation callback, so its frame rate
  is not the GPU's limit. CPU workloads leave the waiting out of their times.
- **Android:** the app is `org.noveltea.benchmark`, from `android/benchmark`. It is separate from the player.
  Wake and unlock the device first. It always uses the full screen.
- **Interruptions:** hiding the tab, leaving the app, losing the WebGL context or resizing discards the trial.
  It starts again with a new warmup, up to three times, and the report counts the retries. On Linux, losing
  focus or resizing the window fails the trial.

## Read the results

### Clean and Diagnostic

**Clean** measures with as little overhead as possible. Use only Clean runs for comparisons. **Diagnostic**
also records where the time goes, which adds overhead. Use it to explain a Clean result.

| Value | What it is | What it is not |
| --- | --- | --- |
| `frame_wall_ms` | Time from the end of one frame to the end of the next | A frame rate confirmed on screen |
| `cpu_operation_ms` | CPU time of the frame, including waiting in `bgfx::frame()` | GPU time |
| `frame_loop_cadence_hz` | Completed frames per second. Null for CPU work, which reports batches or work units per second | Displayed FPS |
| `diagnostic.gpu_execution_ms` | GPU time of frames that could be matched. Null on many backends and in every engine workload | – |
| `diagnostic.engine_*_ms` | Parts of the engine tick, for engine workloads | Parts that add up. They overlap |
| `diagnostic.rmlui_update_ms`, `rmlui_render_ms` | RmlUi update, including layout, and render submission | GPU time |
| `diagnostic.draw_calls`, `resource_*`, `bgfx_wait_*` | bgfx statistics of some earlier frame | Values for the same frame as the sample |

- `null` means that the value is not available. It never means zero.
- Percentiles over several trials use all their frames. For differences **between** trials, read
  `scenarios[].repeated`.
- Preparation, warmup, cleanup and writing the report are never in the measured time.
- A failed or incomplete trial keeps its reason but does not count in the statistics.
- The report includes the commit, whether tracked files had changes, and a hash of them, all from when the
  program was **built**.

### Compare two versions

1. Use the same device, resolution, VSync, options and Release build for both, and keep the machine idle.
2. Run each with `--profile clean --repeats 3` or more, and keep both reports. If the comparison needs a new
   benchmark option, commit the option first and measure the old version with it: reports with different
   settings do not match, and reports without the option are rejected.
3. Open both in the Results tab. It shows the differences in mean, p50, p95 and p99, and warns when the
   conditions differ or the results vary too much.
4. Use a Diagnostic run of both to find the cause.

To compare two **settings** in one run, use A/B/A. It alternates them, so slow drift shows up:

```sh
./scripts/run-benchmark.sh --no-build --config apps/benchmark/stage2-aba-geometry.json
./scripts/run-benchmark.sh --no-build --config a.json --alternate-config b.json
```

Both configurations need the same scenario and run settings. Only workload options may differ. `--repeats`
counts A, B, A cycles. Read `scenarios[].alternating`. The ordinary aggregate mixes A and B, so never use it
here.

The warnings (more than 15% variation between trials, more than 10% drift in A) mean that the conditions are
doubtful. They are not pass limits, and the benchmark never decides whether something is fast enough.

### Find a limit

Capacity search raises one setting until a target is missed, then narrows it down:

```sh
./scripts/run-benchmark.sh --no-build --scenario raw-bgfx-draw-calls \
  --capacity-dimension geometry --capacity-target cpu-ms --capacity-threshold 16.67 \
  --frames 120 --repeats 2
```

- The dimension is `geometry`, `ui` or `pixels`, and the target `cpu-ms`, `gpu-ms` or `presented-fps`. Only
  the raw bgfx and RmlUi scaling workloads support it.
- Times are p95 of the worst trial. `gpu-ms` needs Diagnostic and a backend with GPU times, and is otherwise
  `inconclusive`.
- `bounded-maximum` means that the largest allowed setting passed. It is not the hardware's limit.
- `--capacity-mode offscreen` counts several drawings per frame. Do not compare it with the normal mode.

### Save a picture

**Save inspection PNG** in the dashboard (F9), or `--inspection-smoke`, draws the workload once outside any
measurement and saves it in `screenshots/` with its settings inside the file. Use it to check that two
workloads really draw the same thing. CPU, asset, empty, video and Project workloads have no picture.

## Common changes

### Add an option to a workload

The files are in `apps/benchmark/` unless a path is given.

1. Add the field and its limits in `benchmark_options.hpp` and `.cpp`. Reset it in
   `reference_scenario_options()`, so that switching workloads and Quick Suite ignore it.
2. Write and read it in `benchmark_report.cpp`. The configuration must match exactly, so update every
   `apps/benchmark/*.json` that uses it.
3. Add the control to `benchmark_dashboard.cpp`, and the URL parameter to `scripts/run-benchmark-web.sh` and
   `web/benchmark_shell.html`.
4. Extend the options and report tests, and describe the option in
   [benchmark workloads](GRAPHICS_BENCHMARK_WORKLOADS.md).

### Add a workload

1. Implement `Scenario` from `benchmark_runner.hpp` in the matching `*_workloads.cpp`. Load and compile
   everything before `readiness()` returns Ready, and free everything in `cleanup()`.
2. Accept its name in `benchmark_options.cpp`, and create it in `main.cpp` and `benchmark_web_app.inl`.
3. Record what it drew and which path it used in `benchmark_report.cpp`.
4. Add it to the dashboard list, `apps/benchmark/CMakeLists.txt` (sources and a smoke CTest) and
   [benchmark workloads](GRAPHICS_BENCHMARK_WORKLOADS.md).
5. Leave Quick Suite alone, so that old and new results stay comparable.

## Rules

- Nothing optional runs while measuring: no ImGui, picture readback, logging, JSON or memory growth.
- Never turn a missing value into a guess, and never call CPU waiting GPU time.
- Fail when the requested work cannot run. Do not measure something smaller or a replacement.
- Raw bgfx and standalone RmlUi workloads must not start the engine. Engine workloads must use the real one,
  without shortcuts.
- Every trial prepares and frees its own resources. Only one of the dashboard and the workload may own the
  window and bgfx at a time. Release video frames and asset leases before bgfx shuts down.
- Test results from Xvfb, software rendering, emulators or Debug prove correctness, not speed.
- Do not add speed limits to CTest or CI.
- There is one format for configurations, reports and saved settings. Old files are rejected.
- The Android library must be compiled with `NOVELTEA_PLATFORM_ANDROID`, like the engine. Without it the
  `Renderer` layout differs, and it crashes.

## Testing

```sh
cmake --preset linux-benchmark-debug
cmake --build --preset linux-benchmark-debug
xvfb-run -a ctest --test-dir build/linux-benchmark-debug -R '^noveltea_benchmark_' --output-on-failure
```

These CTests exist only when `NOVELTEA_BUILD_BENCHMARK_APP` is on, and **no CI job runs them**, so run them
for every change here. For the Web:

```sh
./scripts/run-benchmark-web.sh --no-browser      # builds, then serves; stop it with Ctrl-C
NOVELTEA_BENCHMARK_BROWSER=Chromium node scripts/benchmark-web-smoke.mjs build/web-benchmark-release/apps/benchmark
```

- `benchmark-native-web-smoke.mjs`, `benchmark-asset-web-smoke.mjs`, `benchmark-video-web-smoke.mjs` and
  `benchmark-inspection-web-smoke.mjs` cover the other workloads. All but the last run nightly in
  [Extended Qualification](EXTENDED_QUALIFICATION.md), in Chromium and Firefox.
- Firefox without a GPU needs `NOVELTEA_BENCHMARK_FIREFOX_HEADFUL=1` under `xvfb-run`.
- Script tests: `node --test scripts/run-benchmark-android.test.mjs scripts/run-benchmark-web.test.mjs`.
- To check a report from any platform:
  `node scripts/benchmark-stage1-validate.mjs --config FILE --report FILE --platform Linux|Android|Emscripten`.

<!-- not-in-repo: build/ -->
