# Post-Phase-1 bgfx module cleanup (#665)

The candidate was developed directly on `refactor/spatial-presentation` from
Phase 1 acceptance ledger commit `abeaf009f00b261cfb329cbfaac6a49c70bb9201`,
which records accepted implementation revision `4d2d4596fdcdd91fb9ba10404c8197052825a0bd`.
The [rendering overview](../../rendering/OVERVIEW.md#spatial-presentation-foundation)
describes the private module ownership. No production library, view range,
surface pool, schema, protocol, or authoring feature was added. The three
stateful owners are created once with the Renderer, not per frame. The
indexed mesh implementation is stateless and uses the existing shared arena.

## Linux verification

Logs are under `build/reports/spatial-665/`. The build and tests use the
existing Linux Debug configuration on Xvfb/OpenGL software rendering.

```sh
cmake --build --preset linux-debug --target format-check
cmake --build --preset linux-debug
export NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg"
for suite in presentation render_backend host ui_backend; do
  xvfb-run -a build/linux-debug/tests/noveltea_${suite}_tests
done
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure \
  -R 'noveltea_benchmark_native_quad_batching|native_authoring_stage_viewport_edit|noveltea_sandbox_'
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure -L presentation
ldd build/linux-debug/tools/editor_tool/native-cli/noveltea
```

Formatting passed for 777 files and the complete Linux Debug build passed
(206 incremental steps). The four affected Catch2 executables passed:

| Suite | Cases | Assertions |
| --- | ---: | ---: |
| Presentation | 152 | 3,519 |
| Render backend | 108 | 2,360 |
| Host | 165 | 3,184 |
| UI backend | 99 | 2,320 |

The six targeted CTests and twelve presentation readback CTests passed. The
rebuilt headless CLI links only the standard C/C++ system runtime libraries.
The renderer test suite includes the existing direct Canvas failure, Stage
flatten and World/LayoutSurface, lease and transition regressions; no
test was rewritten to accommodate the extraction.

## Reference fixtures

For this renderer-only comparison, copy only each `fixture.ntpkg` and
`player.json` from the thirteen accepted `spatial-664-fixtures` variant
directories into `build/reports/spatial-665/fixtures`. Reusing the exact
certified package bytes isolates the player from compiler/export variation.
No previous pixel or input results are reused. Run:

```sh
python3 scripts/spatial-reference-fixtures.py readback \
  --output build/reports/spatial-665/fixtures
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture \
  --output build/reports/spatial-665/fixtures \
  --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify \
  --output build/reports/spatial-665/fixtures
```

All thirteen archive readbacks, thirteen fresh player captures and all 77
pixel/input verification checks passed (71 pixel regions, three cursor
assertions and three dynamic transform schedules). The original Feature Lab
authoring/export certification remains separate: this extraction changes
neither its authored data nor the headless compiler.

## Module and platform policy

```sh
cmake --build --preset linux-debug --target cxx-policy
cmake --build --preset web-debug
cmake --build --preset web-debug --target cxx-policy
```

Linux and Web `cxx-policy` passed, including the six-library module boundary
checks and public header probes. The complete Web Debug player and sandbox
build passed. The pre-existing Emscripten pthread/memory-growth and SDL3
experimental-port warnings were emitted; no build error occurred.

## Pinned 2D parity

Reuse the exact #664 packages in `build/reports/spatial-664-pinned` to
isolate the runtime-only change. The benchmark executable is the freshly
rebuilt Linux Debug candidate. The JSON reports record candidate build identity
and `parity/input-sha256.txt` records the executable and package hashes.
Run the four combinations serially without other builds or test workloads:

```sh
export NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg"
for workload in static active; do
  for profile in clean diagnostic; do
    xvfb-run -a build/linux-debug/apps/benchmark/noveltea-benchmark-app \
      --scenario engine-feature-lab \
      --feature-lab-package "$PWD/build/reports/spatial-664-pinned/$workload.ntpkg" \
      --width 1280 --height 720 --clock-policy fixed-step --warmup-seconds 0 \
      --frames 300 --repeats 3 --raw-samples --profile "$profile" \
      --output "$PWD/build/reports/spatial-665/parity/$workload-$profile.json"
  done
done
```

All twelve trials completed without concurrent builds or tests. The reports
identify Debug GNU 12.2.0, Linux/X11 OpenGL 4.3, 1280×720, and the dirty
implementation candidate based on `abeaf009f00b261cfb329cbfaac6a49c70bb9201`,
with source fingerprint
`fc80fae63155fc8223f822fea2d3009a395080806e03fc37b2bafd5bfa54bca3`.
The source changes tested here are the implementation in the accompanying
commit; subsequent edits were documentation only. Median of three trial
p50/p95 frame-wall timings (ms):

| Workload/profile | #664 p50 / p95 | #665 p50 / p95 |
| --- | ---: | ---: |
| Static clean | 58.62 / 92.52 | 58.53 / 91.57 |
| Static diagnostic | 58.50 / 91.50 | 58.69 / 91.89 |
| Active clean | 59.06 / 93.06 | 58.67 / 92.18 |
| Active diagnostic | 58.59 / 92.41 | 58.99 / 92.67 |

Both clean workloads satisfy the original pinned #653 baseline limits
(+5% p50, +10% p95) and the same limits relative to #664. All 1,800
diagnostic samples match #664: 116 draw calls, four spatial passes, one
color allocation, zero depth allocations, zero merged quads and zero
unchanged structure/batch rebuilds. Independent batching tests passed.
No hardware-GPU performance claim is made.

## Review and scope

The implementation was reviewed directly without subagents against the
acceptance criteria and repository standards. The facade retains the shared
presentation and shader inputs; the extracted owners never receive an
unrestricted Renderer or Engine context. The existing conservative Stage
transient admission estimate remains in the Stage executor; the indexed
mesh module supplies the larger-stride capacity check. View mapping is owned
by world composition, and the geometry module preserves the existing
distinction between explicit Stage clips and inherited UI scissors.
Existing regression and fixture suites serve as the behavior witnesses.

The ticket-specific Linux/Web build, policy, visual and timing gates passed.
The complete unrelated authoring/CLI and editor test suites were not rerun,
nor was Android built. This is a backend-only extraction, not a new Phase 1
certification or a hardware/platform qualification beyond the stated gates.
