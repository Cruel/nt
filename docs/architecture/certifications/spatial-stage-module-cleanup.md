# Post-Phase-1 Stage realization cleanup (#666)

The implementation was developed on `refactor/spatial-presentation` from
`bd6e30bce3507ffabd1e2dbba098cca80fee78b9` (the accepted #665 cleanup).
See [Stage realization ownership](../../rendering/OVERVIEW.md#stage-realization-ownership)
for the private module boundaries and extension path. There is no new production
library, authored feature, protocol, schema, evaluator or publication authority.
The central backend still owns the candidate, committed and retained frames.
The shared Sprite realizer prepares resources by occurrence/attachment key,
and its tick-local sampler shares the decoder observation across retained
revisions. The Canvas and World paths borrow the existing Sprite resources;
the LayoutSurface Material producer uses the shared Sprite uniform binder
with its existing gameplay clock and panel-local geometry.

## Linux verification

Logs are under `build/reports/spatial-666/`. The existing Linux Debug preset
and Xvfb/OpenGL configuration are used.

```sh
cmake --build --preset linux-debug --target format-check
cmake --build --preset linux-debug
export NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg"
for suite in presentation render_backend host ui_backend; do
  xvfb-run -a build/linux-debug/tests/noveltea_${suite}_tests
done
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure \
  -R 'native_authoring_stage_viewport_edit|native_authoring_text_stage_matrix|native_authoring_cli_text_stage|noveltea_benchmark_native_quad_batching|noveltea_sandbox_'
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure -L presentation
cmake --build --preset linux-debug --target cxx-policy
ldd build/linux-debug/tools/editor_tool/native-cli/noveltea
```

Formatting passed for 782 files and the complete Linux Debug build passed
(79 incremental steps). The affected Catch2 suites passed without rewriting
existing regression expectations:

| Suite | Cases | Assertions |
| --- | ---: | ---: |
| Presentation | 152 | 3,519 |
| Render backend | 108 | 2,360 |
| Host | 165 | 3,184 |
| UI backend | 99 | 2,320 |

All nine targeted CTests and twelve presentation readback CTests passed.
Linux `cxx-policy` passed, including module boundaries, JSON ownership,
versioned contracts and C++ dependency flags. CLI link closure contains
only the standard system C/C++ runtime libraries. A broader 1,679-case CTest
run was interrupted after the first twelve authoring tests passed to
prioritize the ticket-specific gates; it is not a full-suite pass.

## Reference fixtures

Copy only `fixture.ntpkg` and `player.json` from each of the thirteen accepted
`build/reports/spatial-664-fixtures` variants into the corresponding directory
under `build/reports/spatial-666/fixtures`. This preserves the certified package
bytes and isolates runtime changes from compiler/export differences. No previous
pixel or input results are reused.

```sh
python3 scripts/spatial-reference-fixtures.py readback \
  --output build/reports/spatial-666/fixtures
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture \
  --output build/reports/spatial-666/fixtures \
  --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify \
  --output build/reports/spatial-666/fixtures
```

All thirteen archive readbacks, thirteen fresh player captures and all 77
pixel/input checks passed (71 pixel regions, three cursor assertions and three
dynamic transform schedules).

## Web and module policy

```sh
cmake --build --preset web-debug
cmake --build --preset web-debug --target cxx-policy
```

The Web Debug player and sandbox built successfully, and Web `cxx-policy`
passed, including public header probes and module dependencies. The existing
Emscripten pthread/memory-growth and experimental SDL3 port warnings remain.

## Pinned 2D parity

Use the exact #664 packages and the rebuilt Linux Debug benchmark. Run all
four combinations serially without concurrent builds or test workloads:

```sh
export NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg"
for workload in static active; do
  for profile in clean diagnostic; do
    xvfb-run -a build/linux-debug/apps/benchmark/noveltea-benchmark-app \
      --scenario engine-feature-lab \
      --feature-lab-package "$PWD/build/reports/spatial-664-pinned/$workload.ntpkg" \
      --width 1280 --height 720 --clock-policy fixed-step --warmup-seconds 0 \
      --frames 300 --repeats 3 --raw-samples --profile "$profile" \
      --output "$PWD/build/reports/spatial-666/parity/$workload-$profile.json"
  done
done
```

All twelve trials completed. The Debug GNU 12.2.0 candidate reports Linux/X11
OpenGL 4.3, 1280×720, base revision `bd6e30bce3507ffabd1e2dbba098cca80fee78b9`
with dirty source fingerprint
`3d1e1a8e56f2ffba885deb5fd21a65d8a3cb283ba7814808a2d6cad4639300b6`.
The tested source is the implementation in the accompanying commit;
subsequent edits were documentation only. Input hashes are recorded in
`parity/input-sha256.txt`. Median of three trial p50/p95 frame-wall times (ms):

| Workload/profile | #664 | #665 | #666 |
| --- | ---: | ---: | ---: |
| Static clean | 58.62 / 92.52 | 58.53 / 91.57 | 58.63 / 92.49 |
| Static diagnostic | 58.50 / 91.50 | 58.69 / 91.89 | 58.87 / 92.53 |
| Active clean | 59.06 / 93.06 | 58.67 / 92.18 | 58.95 / 93.04 |
| Active diagnostic | 58.59 / 92.41 | 58.99 / 92.67 | 58.94 / 92.39 |

Both clean workloads satisfy the original pinned #653 limits (+5% p50,
+10% p95) and those same limits relative to #664 and #665. All 1,800 diagnostic
samples match the pinned counters: 116 draw calls, four spatial passes, one
color allocation, zero depth allocations, zero merged quads and zero
unchanged structure/batch rebuilds. The separate native batching tests passed.
No hardware-GPU performance claim is made.

## Review and scope

The standards and specification reviews were performed directly, without
subagents. The extraction retains frame ownership and the order of resource
preparation, admission, rejection and publication; it does not introduce a
second mutable frame context. Existing multi-camera Sprite/alpha,
LayoutSurface/Material, flatten, World mesh and billboard, transition,
rejection and preview witnesses are reused at their existing interfaces.
The internal helpers borrow narrow frame subsets and resource services.
Optional host extractions and Phase 2 evaluator/transition decomposition
remain deferred as documented in the roadmap. This is a runtime-only
cleanup, not a new authoring or hardware/platform qualification.
