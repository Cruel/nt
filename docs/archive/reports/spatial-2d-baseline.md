# Spatial presentation 2D baseline (#653)

The original presentation runtime was measured at
`c1c7a9667812106ca9ae496bea812ad50d6c01b7` before changing renderer behavior.
Keep this result distinct from the diagnostic-instrumentation revision.

## Reproduction

Build or install a CLI distribution and benchmark app from each measured revision. The CLI
distribution needs its pinned FFmpeg bundle (see [Private media-preparation tooling](../../editor/MEDIA_TOOLS.md)).
From the repository root on Linux, using the same driver and build configuration in both worktrees:

```sh
pnpm -C editor run noveltea:build
cmake --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON
cmake --build --preset linux-debug --target noveltea-benchmark-app
```

Run the current copy of the script once per revision, using the CLI and benchmark from that same
revision. The example names the candidate binaries. Use the baseline worktree paths and
`--revision c1c7a9667812106ca9ae496bea812ad50d6c01b7` for a fresh baseline run.

```sh
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --cli build/cli/linux/noveltea \
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --revision HEAD \
  --output build/reports/spatial-662-candidate
```

The script extracts the same tracked Feature Lab tree from
`c1c7a9667812106ca9ae496bea812ad50d6c01b7` (tree `1e711f70b141b366e5eee9907d249c366d02d8b9`),
adds an entrypoint scene staging the dialogue presentation Room, and holds a single line.
The active variant adds a ten-minute camera shake cue at 12 Hz. It compiles both source fixtures
with the supplied CLI and records each new package hash and the CLI's SHA-256 in the run manifest.
The current decoder requires the current `sc2:` Save Contract, so the original `sc1:` packages
are archival evidence. For an admission smoke use `--frames 3 --repeats 1`.
Use the default frames and repeat count for performance comparisons.

The original packages' SHA-256:

* Static: `0967608062251991b6efbab2995fba9829ae9f6aa4b3128c8ebef302c062262f`.
* Active: `de4d94e877b9fdf436ca19b814304945af2ccea974deed48621c06d4a93ba714`.

Both workloads use 1280 × 720 framebuffer and world raster, 1920 × 1080
reference resolution, VSync off, fixed 1/60-second gameplay and presentation
step, four preparation frames, zero additional warmup frames, 300 measured
frames per trial, three independent repeats, clean and diagnostic profiles,
and raw frame samples. The report manifest records the build, graphics
metadata and package hashes; no timing samples are discarded.

## Phase 3 candidate preparation

For candidate revisions after the typography/BBCode cutover, the script
applies the exact reviewed #720–722 file blobs to the archived Feature Lab
copy before creating the benchmark entrypoints. It checks every input blob
before writing, records each before/after SHA-256, and leaves the measured
Room, plain dialogue and camera cue unchanged. The original historical
revision is not converted. Intermediate cutover revisions are rejected.
The production CLI remains current-schema-only.

Use `--workload phase3 --require-clean --check-phase3-gates` for the
pinned static/active counters plus the authored dense text fixture.
The gate requires four spatial passes, no depth allocations or unchanged
rebuilds, and a median trial p95 text frame time of at most 16.67 ms.
See the [Phase 3 ledger](spatial-phase3-certification.md) for qualification
status. The historical Phase 2 gate and evidence are unchanged.

## Room–Stage candidate preparation (#736)

For descendants of the atomic Room/Hotspot cutover
`06bdc3eb2f76bdf946318af1e1e27000ee8d2324`, the script additionally applies
the exact 63 changed Feature Lab file blobs from that cutover to the pinned
archive. All preimages must match before any file is written. Together with
the typography preparation, this produces 68 modified and eight added files;
the manifest records each preimage and result hash. The historical revision
and its toolchain are not modified. The benchmark-specific entrypoint, held
dialogue and shake cue are generated identically for both legs.

For a fresh matched comparison, run the historical leg with the default
baseline workload and `--require-clean`, then run the current candidate with
`--workload all --require-clean --matched-baseline <historical-report-directory>`.
The latter includes the 64-quad merge witness and writes
`room-stage-gates.json` with separate package hashes, median timing limits,
and counter results. Host, workload and graphics metadata must match;
historical instrumented counter limits are used because the original
historical executable lacks reliable spatial allocation counters.

The conversion and comparator are tested by
`python3 scripts/test-spatial-2d-baseline.py`.
Passing those tests establishes preparation and gate logic, not performance parity.
See [Room–Stage certification](room-stage-certification.md) for the status
of the matched-host runs.

## Canonical YAML candidate preparation

For candidates at or after the canonical YAML cutover (#788–#790), the
same pinned archive and generated benchmark entrypoints are retained.
`editor/scripts/prepare-spatial-baseline-yaml.mjs` converts only legacy
single-target reference and TextContent wrappers identified by the strict
source schema (including the historical plain Room-description default).
It verifies the replacement target, text round-trip and exact reversal
of every converted file's parsed value before writing. The manifest
records the adapter SHA-256, original and converted source SHA-256 values,
and affected source pointers separately for static and active workloads.
Unconverted historical revisions are unchanged; intermediate schema
cutover revisions are rejected. No current Feature Lab record or asset
is substituted, and the matched timing/counter comparator is unchanged.
Run the preparation tests with the Editor schema dependencies installed
to exercise the adapter as well as the historical archive and comparator.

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

For #662 compare the pinned source tree and the static/active fixture definitions, driver,
build type and settings. Preserve the separate package digests for each compiler revision.
Require zero added depth attachments, no increase in steady-state spatial
pass or color-allocation counts, no loss of compatible quad merges, and no
unchanged static structure/batch rebuilds once realized. Any change in workload
semantics, UI or target allocation scope must be reported, not silently
accepted as an improvement. Compare the median of three trial p50 and p95
clean frame-wall times separately; provisional maximum regressions are 5%
and 10%, respectively, on a matched host. Repeat unstable runs and obtain
a real hardware baseline before treating these as hardware timing gates.

## #663 focused direct Canvas check

Linux Debug/Xvfb, using the identical already-exported static and active packages from
`build/reports/spatial-662-candidate-final/`. The unbound development CLI cannot export a
Runtime Package; reuse the pinned packages for this runtime-only comparison. Reports are in
`build/reports/spatial-663-runtime/`, 30 frames and one trial per clean/diagnostic profile.
All four trials completed. Compare like-for-like first 30 samples of the earlier report, not
its full 300-frame median (the startup sample distribution is different): static clean
median 92.83 -> 92.96 ms, active clean 92.60 -> 93.00 ms. Diagnostic median CPU submission
0.882 -> 0.894 ms (static), 0.882 -> 0.885 ms (active). Each diagnostic frame retained 116 draw
calls, four spatial passes, one color allocation, zero depth allocations, zero merged quads
for this fixture, and zero unchanged structure/batch rebuilds. This is a focused smoke and
counter comparison, not full timing certification. The GPU Canvas regression independently
witnesses compatible merges and zero extra direct targets, with 190 assertions including
repeated candidate rejection, real shared-arena exhaustion, failed second-batch Material,
texture pin counts, picking, committed readback and subsequent successful recovery.
