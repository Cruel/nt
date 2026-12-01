# Spatial presentation 2D baseline (#653)

The original presentation runtime was measured at
`c1c7a9667812106ca9ae496bea812ad50d6c01b7` before changing renderer behavior.
Keep this result distinct from the diagnostic-instrumentation revision.

## Reproduction

From the repository root on Linux, using the same driver and build configuration:

```sh
cmake --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON
cmake --build --preset linux-debug --target noveltea-benchmark-app
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --packages-from build/reports/spatial-653-pre-refactor \
  --output build/reports/spatial-662-candidate
```

For initial package generation, omit `--packages-from`. Preserve the two packages
and reports at `build/reports/spatial-653-pre-refactor/`. The script copies the
Feature Lab project, adds an entrypoint scene staging the dialogue presentation
room, and holds a single line of dialogue. The active variant adds a ten-minute
camera shake cue with a fixed 12 Hz frequency. The original packages' SHA-256:

* Static: `0967608062251991b6efbab2995fba9829ae9f6aa4b3128c8ebef302c062262f`.
* Active: `de4d94e877b9fdf436ca19b814304945af2ccea974deed48621c06d4a93ba714`.

Both workloads use 1280 × 720 framebuffer and world raster, 1920 × 1080
reference resolution, VSync off, fixed 1/60-second gameplay and presentation
step, four preparation frames, zero additional warmup frames, 300 measured
frames per trial, three independent repeats, clean and diagnostic profiles,
and raw frame samples. The report manifest records the build, graphics
metadata and package hashes; no timing samples are discarded.

## Original measurements

Debug, GNU 12.2.0, Linux, OpenGL 4.3, SDL X11 under Xvfb. bgfx reports zero
PCI vendor/device IDs and a null GPU driver version. Do not treat these
measurements as a hardware-GPU performance certification.
An independent GLX context probe during the subsequent RenderHost completion work
on the same Xvfb host reported Mesa/X.org, llvmpipe (LLVM 15.0.6, 256 bits),
OpenGL 4.5 compatibility profile, Mesa 22.3.6. The installed Mesa DRI and GLX
packages were `22.3.6-1+deb12u2`; Xvfb was `2:21.1.7-3+deb12u12`.
This identifies the later host environment, not a driver string captured in the
original bgfx reports; the original driver field remains null.
All twelve trials completed.

| Workload | Profile | Trial p50 frame wall time (ms) | Trial p95 (ms) |
| --- | --- | --- | --- |
| Static | Clean | 59.01 / 59.14 / 59.15 | 91.62 / 92.25 / 92.52 |
| Active | Clean | 58.86 / 59.04 / 59.03 | 92.25 / 93.18 / 91.78 |
| Static | Diagnostic | 59.87 / 58.86 / 61.00 | 92.89 / 93.32 / 113.54 |
| Active | Diagnostic | 59.30 / 59.13 / 59.75 | 91.98 / 92.85 / 93.07 |

bgfx diagnostic observations report 127 draw calls and four resident framebuffers
for each sample of both workloads. The original build does not expose reliable
view counts or explicit allocation/rebuild counters.

The instrumented original-runtime reports are in
`build/reports/spatial-653-instrumented/`, with the same package hashes.
The build records the original base revision with a dirty source fingerprint
`609053d3c8b8e7edbcfbd12933ecb139cc267b1dfde3dbc98a2f75514aa14830`
because the observational patch had not yet been committed.
All twelve instrumented trials completed.

| Counter | Static (all three trials) | Active (all three trials) |
| --- | --- | --- |
| Spatial views per frame | 14 | 14 |
| Color targets allocated | 1 | 1 |
| Depth targets allocated | 0 | 0 |
| Merged quads per frame | 0 | 0 |
| Same-revision structure rebuilds | 0 | 0 |
| Retained-revision batch rebuilds, first to last sample | 4 to 303 | 7 to 605 |

The Feature Lab fixture does not exercise a nonzero quad merge count. Use the
existing native-2D geometry benchmark to certify merging independently:

```sh
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure \
  -R noveltea_benchmark_native_quad_batching
```

## Counter contract and comparison

The instrumented original runtime provides spatial renderer counters in the
diagnostic profile, separate from bgfx's asynchronous statistics:

* `spatial_passes`: number of distinct spatial views touched/submitted this
  frame (including empty views, excluding the separate UI/text/media subsystems).
* `spatial_merged_quads`: quads saved from individual submissions by
  consecutive compatible default-shader runs, per frame.
* `spatial_color_allocations` and `spatial_depth_allocations`: cumulative
  successful spatial render-target allocations since renderer initialization.
  The pre-refactor renderer creates only color targets; UI MSAA and backbuffer
  attachments are outside this counter.
* `unchanged_structure_rebuilds`: cumulative successful reconciliation of
  an already retained snapshot revision.
* `unchanged_batch_rebuilds`: cumulative batch rebuilds on retained revisions
  during clock realization. This measures work, including motion evaluation,
  not whether that work was avoidable.

For #662 compare like-for-like package hashes, driver, build type and settings.
Require zero added depth attachments, no increase in steady-state spatial
pass or color-allocation counts, no loss of compatible quad merges, and no
unchanged static structure/batch rebuilds once realized. Any change in workload
semantics, UI or target allocation scope must be reported, not silently
accepted as an improvement. Compare the median of three trial p50 and p95
clean frame-wall times separately; provisional maximum regressions are 5%
and 10%, respectively, on a matched host. Repeat unstable runs and obtain
a real hardware baseline before treating these as hardware timing gates.
