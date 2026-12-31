# Spatial qualification: 2D performance and reference fixtures

Three procedures for changes to Stages, cameras, transitions or the renderer. Both are V2 checks, not part of
ordinary tickets:

- **2D performance gate:** an ordinary 2D game must not become slower or use more GPU targets.
- **High-morph avatar gate:** one speaking VRM avatar must fit in a frame without allocating per frame.
- **Reference fixtures:** small Projects played in the real player, with their pixels checked.

For a single change, start with the readback tests in [Renderer](../rendering/RENDERER.md).

## 2D performance gate

`scripts/spatial-2d-baseline.py` compares a candidate with revision
`c1c7a9667812106ca9ae496bea812ad50d6c01b7`, from before the spatial renderer. It takes Feature Lab from that
revision, converts it to the current format, exports it, and runs it in `noveltea-benchmark-app`.

| `--workload` | Contents |
| --- | --- |
| `baseline` | `static`: one held Dialogue line. `active`: the same with a ten-minute camera shake |
| `motion` | 64 moving quads that must still be merged into one draw |
| `all` | `baseline` and `motion` |
| `text` | The dense text screen of Reference D |
| `phase3` | `baseline` and `text` |

Each run is 1280×720 with VSync off, a fixed 1/60 second step, 300 measured frames and 3 repeats, once clean
and once with diagnostics.

### Run it

Do this in a worktree of each revision, with Debug builds and the same compiler, driver and host. The CLI needs
its [pinned FFmpeg](../editor/MEDIA_TOOLS.md).

```sh
pnpm -C editor run noveltea:build
cmake --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON
cmake --build --preset linux-debug --target noveltea-benchmark-app
```

Then run the **current** copy of the script for both, one after the other, with nothing else running:

```sh
# Historical revision, with the binaries built from it
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --cli <baseline-worktree>/build/cli/linux/noveltea \
  --benchmark <baseline-worktree>/build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --revision c1c7a9667812106ca9ae496bea812ad50d6c01b7 --require-clean \
  --output build/reports/spatial-2d-historical

# Candidate
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --cli build/cli/linux/noveltea \
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --workload all --require-clean --check-phase4-gates \
  --matched-baseline build/reports/spatial-2d-historical \
  --output build/reports/spatial-2d-candidate
```

The output folder must not exist yet. For a quick check that the packages still load, use
`--frames 3 --repeats 1` without the gate options.

### What must pass

| Gate | Requires |
| --- | --- |
| `--matched-baseline` | Median p50 at most 5% and p95 at most 10% above the historical run. At most 14 spatial passes and one color target. No depth targets, and no unchanged rebuilds in `static`. `motion` still merges its quads |
| `--check-phase4-gates`, with the above | Also at most 4 spatial passes, no unchanged rebuilds in `static` or `active`, no Stage Controller work, and no morph buffers |
| `--workload phase3 --check-phase3-gates` | Exactly 4 passes, no depth targets, no unchanged rebuilds, and a text p95 of at most 16.67 ms |
| `--workload all --check-phase2-gates` | Compares with times recorded on one old host. Use only on that setup (Debug, GNU 12.2.0, X11 software OpenGL) |

- Every gate needs the default frames and repeats and `--require-clean`.
- Compare the median of the three trials. Do not pool their frames.
- Never compare times from different hosts. The script rejects a different host, workload or graphics setup.
- Xvfb uses software rendering, so a pass there says nothing about a real GPU.
- Report a change in the workload, UI or target allocation. Do not count it as an improvement.

### Counters

The diagnostic run records these separately from bgfx's own statistics.

| Counter | Meaning |
| --- | --- |
| `spatial_passes` | Spatial views used in the frame, without UI, text and media |
| `spatial_merged_quads` | Draw calls saved in the frame by merging quads |
| `spatial_color_allocations`, `spatial_depth_allocations` | Spatial render targets created since the renderer started |
| `dynamic_morph_allocations` | Vertex buffers created for morphed Models since the renderer started |
| `unchanged_structure_rebuilds` | Times an unchanged snapshot was applied again, in total |
| `unchanged_batch_rebuilds` | Batch rebuilds of an unchanged snapshot, in total. Motion causes these too |

Stage Controller counters are totals since the engine started. They count attempted callbacks and nodes that were
admitted, and never reset when a Controller or session is replaced. A missing counter fails the gate.

Feature Lab merges no quads. The `motion` workload and the `noveltea_benchmark_native_quad_batching_*` CTests
cover merging.

### Keep the workload fixed

The script pins the Feature Lab revision and every conversion step by hash and records them in
`manifest.json`. When a Project format change stops the old Feature Lab from compiling, add a conversion step
to the script. Do not replace it with the current Feature Lab, because then the two runs differ. Afterwards
run `python3 scripts/test-spatial-2d-baseline.py`. It tests the conversion and the gates, not performance.
Without the editor's Node packages it skips the YAML conversion tests.

## High-morph avatar gate

`scripts/expressive-avatar-benchmark.py` measures one VRM avatar with more than 64 morphs, from a copy of Feature
Lab. It needs the Feature Lab models and the packaged CLI, which has the pinned FFmpeg.

```sh
cmake --preset linux-benchmark-release
cmake --build --preset linux-benchmark-release --target noveltea-benchmark-app
xvfb-run -a python3 scripts/expressive-avatar-benchmark.py --require-clean \
  --cli build/cli/linux/noveltea \
  --benchmark build/linux-benchmark-release/apps/benchmark/noveltea-benchmark-app \
  --output build/reports/expressive-avatar
```

| Workload | Contents |
| --- | --- |
| `speaking` | A voiced line with a Viseme Track, a whole-face Expression, blinks, gaze shifts, an idle clip and spring bones |
| `settled` | The same avatar at rest |

It passes when neither workload creates a morph buffer while measuring, and `speaking` keeps `cpu_operation_ms`
p95 at or below 16.67 ms. That number is processor time, but software rendering inflates it, so record which GPU
was used. `--feature-lab-audio` turns on the audio device in the benchmark app; without it no Voice plays and the
mouth stays still.

## Reference fixtures

`scripts/spatial-reference-fixtures.py` works on copies of `tests/projects/spatial-reference-a` to `-f` and
never changes the originals.

| Project | Shows | `--fixture` |
| --- | --- | --- |
| A | Canvas layers, nested Compositions, flattened groups, cameras | `both` (A and B) |
| B | 3D boxes with billboards, a Canvas in front and an angled Layout, plus pointer events | `both` |
| C | Motion: overrides, additive tracks, skip, signals and Reactive Drives | `c` |
| D | Stage Text, portraits and textures | `typography` |
| E | Room Stages: shared scenery, navigation, picking, Drop, transitions and rollback | `room-stage` |
| F | Stage Controllers and Activities | `phase4` |

`--fixture all` means A, B and C only. A single variant name such as `b-click` also works. The variants are
the `*_VARIANTS` lists in the script. Reference G, the Dialogue and voice game, has its own CTests, named
`native_cli_spatial_reference_g*`.

HDR color, bloom and Stage Output postprocessing have their own Project,
`tests/projects/hdr-postprocess-reference`, and their own script,
`tests/native_cli/spatial_hdr_postprocess_reference.py`, with a `_wasm` companion for WebGL2. The Project's README has the commands, the expected
picture of each Room and the steps to play it by hand.

Simulation Surfaces, Particle Emitters, curve parameters and Spatial Impulses do the same in
`tests/projects/gpu-simulation-reference` and `tests/native_cli/spatial_gpu_simulation_reference.py`, also
with a `_wasm` companion.

`tests/projects/illustrated-alley-reference` combines these systems in a rainy alley and a tea room with weather
presets and spatial audio. `tests/native_cli/illustrated_alley_reference.py` runs as the CTest
`illustrated_alley_reference_native`. Its `_player` companion plays Save, Load, Rollback and Skip during weather
changes in a Debug player and reads the inputs from the save files. `_wasm` compares the pictures with WebGL2 and
checks dry areas, culling and independent mounts in both. `_audio` captures what the native and the Web player send to
the speakers in clear weather, in a storm, inside the tea room and back outside.

Build the CLI from a clean checkout so that it has an exact build identity, and build a **Debug** player,
because only Debug builds contain the input driver. Then:

```sh
out=build/reports/spatial-reference
python3 scripts/spatial-reference-fixtures.py package  --fixture both --output "$out" --cli build/cli/linux/noveltea
python3 scripts/spatial-reference-fixtures.py readback --fixture both --output "$out"
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --fixture both --output "$out" \
  --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify   --fixture both --output "$out"
```

1. `package` exports each variant.
2. `readback` checks the files and hashes inside the package.
3. `capture` runs the player at a fixed 1/60 second step, sends input through the normal route, and saves a
   1280×720 picture.
4. `verify` compares small regions of the picture with expected colors, and checks the pointer where needed.

A fifth phase, `scrub`, needs `--fixture c-base --scrub-runner <noveltea_fixture_c_scrub_tests>`. It checks
that seeking through motion gives the same result as playing it.

To add a case, add a variant and its expected regions to the script, and write the content in the matching
Project. Keep the existing tolerances. `scripts/certify-spatial-phase2.sh` runs the A to C fixtures and the
performance gate together with the native, Web and editor suites. It needs a clean checkout, and all five stages
must pass on the same revision. Run the performance stage with nothing else running.

## Manual viewport check

Automated input does not show how the viewport feels. After changing viewport input, handles or picking, try this
in the editor on a real display, and under WSLg if you can. Use copies of References A and B. The expected
behavior is in [Stage viewport](../editor/preview/STAGE_VIEWPORT.md).

1. **Canvas** (B, `foreground`): select `marker`, then move, rotate, resize and shift its pivot. Each release makes
   one Undo step, and a saved change survives reopening.
2. **World** (B, `world`): do the same with `box` on local and world axes. Put it behind `plane`: hidden edges
   turn dashed and dim.
3. **Cancel:** press Escape, or leave the window, during a drag. Nothing changes and no Undo step appears. Undo
   during a drag cancels the drag first.
4. **Outside edit:** change the Stage's YAML during a drag. The release must not overwrite it.
5. **Camera:** pan, zoom, orbit, fly and reset. The Project and Undo history stay unchanged.
6. **Nested nodes** (A, `layered`): `near` and `tile-left` can be inspected but not moved. The `layers` node can.
7. **Several outputs:** add a second camera and output to a copy of `foreground`. `marker` can be selected in both.
8. **Preview and Play:** handles disappear, the authored camera returns, and editing shortcuts do nothing.
9. **Settings → Viewport**, with no Project open: change sizes and tolerance. Hover, clicking and the shown hit
   regions agree.

Report the revision, system and display scale, and every step that was not tried.

<!-- not-in-repo: build/ -->
