# Spatial Phase 2 certification (#687)

**Status: accepted — 2026-12-06.** All required Phase 2 certification gates
passed. Native and fixture evidence is from `0facd771e5a93387cb4cbd4769261f2b2454d983`;
Web, editor and final performance-stage evidence is from
`37ce913732321f4a6d6da3085143462ea5359cfd`, with the original qualified native
binaries retained and hash-verified. See the final qualification record below.
This ledger does not supersede the Phase 1 certification.

## Initial authored fixture and evidence — 2026-12-06

Source checkout before fixture changes:
`fb380efc857ba28d6acf39f4136c52369bbb71f6`.
The following pre-existing binaries were used for preliminary execution, not
established as builds of that source revision:

| Binary | SHA-256 |
|---|---|
| `build/cli/linux/noveltea` | `5544c4b328100385f9f0dc7fb7b6f014753827ffd82902dd2f243fb8e5aa19a6` |
| `build/linux-debug/apps/player/noveltea-player` | `d59d2b0ce600ee2618208afb1c2e1610750ff08cdd49c73507fa77643c7c575f` |

Fixture C is an ordinary authored Project at
`tests/projects/spatial-reference-c`. It combines a World3D backdrop and
Canvas2D Stage with two mounts of one typed Composition, distinct input
overrides, shared nested sequence/parallel/stagger Motion Track, animated
material parameter and opacity, and an authored Scene using a Scene-only
image and standalone Motion Track. The Composition declares a typed signal;
declaration alone is not evidence of delivery or Scene wait behavior.

The existing fixture harness now supports `--fixture c-base`,
`--fixture c-scene-override`, `--fixture c` (both initial C variants),
and `--fixture all` (A/B/C). The existing `both` selector remains A/B
for compatibility. Build/cache directories are excluded from fixture copies.

```sh
build/cli/linux/noveltea --no-daemon --project tests/projects/spatial-reference-c fmt --check
build/cli/linux/noveltea --no-daemon --project tests/projects/spatial-reference-c validate
python3 scripts/spatial-reference-fixtures.py package --fixture c \
  --cli build/cli/linux/noveltea --output build/reports/spatial-687-initial
python3 scripts/spatial-reference-fixtures.py readback --fixture c \
  --output build/reports/spatial-687-initial
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --fixture c-base \
  --player build/linux-debug/apps/player/noveltea-player --output build/reports/spatial-687-initial
python3 scripts/spatial-reference-fixtures.py verify --fixture c-base \
  --output build/reports/spatial-687-initial
```

Format and validation passed (the empty Room description warning is
non-fatal). Both packages passed archive readback, including required feature,
Save Contract, Stage mount, resource, Composition input and Scene operand
checks.

| Package | SHA-256 |
|---|---|
| C-base | `3eec47ec9d21cb8019bf26437036a49d5e8e3c207e8b851b3102671c728641ee` |
| C-scene-override | `5a47f09409a0b16c2ffeb3002a3ef1cdc4c4cce71406a8c94e6ef708239a06a8` |

C-base captured at 1280×720, frame 120. Every pixel in each inclusive 5×5
rectangle passed the per-channel RGB tolerance of ±12:

| Witness | Center (x,y) | Expected RGB | Result |
|---|---|---|---|
| Left green, animated material | (390,120) | (11,191,32) | Pass |
| Right resource/tint override, half-rate motion | (800,120) | (143,96,103) | Pass |
| Left initial position vacated | (160,120) | (32,36,44) | Pass |
| Right initial position vacated | (693,120) | (32,36,44) | Pass |
| World backdrop | (640,480) | (224,32,32) | Pass |

Artifacts: `build/reports/spatial-687-initial/c-base/`. As a control,
B-staged also passed all five existing pixel witnesses using the same
binaries (`build/reports/spatial-687-b-control/b-staged/`).

### Resolved cold-start failure (initial reproduction)

C-scene-override package readback passed, but initial actual player startup failed:

```text
presentation.world_texture_lease_missing stage/sprite/11/0
Mandatory world texture is not resident: project:/assets/images/red.png
NOVELTEA_PLAYER_STARTUP_FAILED ... reason=engine-initialize
```

The failure reproduced using a current-source Debug player built in
`build/issue-694-linux` before the fix. The original capture path was
subsequently reused during the successful retry.

## Cold operation resource admission and live witnesses

Implementation revision `55beaa232` binds the mandatory asset gate before
the production snapshot backend. Initial-operation realization is deferred
until the candidate transaction contains both exact revisions' resource
closure, including predecessor-only attachments. Duplicate texture requests
retain the union of their alpha-coverage requirements. The target retains
the single admission boundary; no separate predecessor lease publication
occurs. Source-only leases included in this cold candidate can remain pinned
until the next publication.

The existing `build/issue-694-linux` Debug directory configured without
the stale shared-vcpkg error. The rebuilt player SHA-256 was
`3b2d743bda0e2c0a4199bcecbae8296dd0b4403323581ba1e2fcf45511f4b8f0`.
Both C variants were exported again using the pre-existing CLI identified
above; both package digests were unchanged. At
`build/reports/spatial-687-cold-final/`, the actual player captured both
variants. C-base passed all five prior witnesses. C-scene-override passed
every pixel in all four 5×5 rectangles (±12 per channel):

| Witness | Center (x,y) | Expected RGB | Result |
|---|---|---|---|
| Scene-only blue, committed position | (390,360) | (11,27,224) | Pass |
| Left pre-cue position vacated | (390,120) | (32,36,44) | Pass |
| Right unaffected by Scene override | (800,120) | (143,96,103) | Pass |
| World backdrop | (640,480) | (224,32,32) | Pass |

The focused host regression verifies deferred predecessor realization and
recovery after startup-operation rejection. The asset regression verifies
both predecessor-only and target-only texture leases before admission and
their removal on transaction rollback. Full Debug host tests passed
169 cases / 3,336 assertions under Xvfb; asset tests passed 240 cases /
6,787 assertions. The pinned clang-format check passed all 805 files.
The first displayless host test invocation failed because SDL X11 had no
display; the full Xvfb retry passed. Save/Load restoration of the actual
Fixture C variant is still outstanding.

## Bounded animated Canvas workload

Implementation revision `c86657e2170577aa361bdb15ddd0681b05b1008c`
adds the `c-motion-perf` derived authored Project: one Canvas2D Stage,
64 sprite children, a single additive 1,630 ms ping-pong Motion Track,
10 ms stagger step and two markers. Package readback verifies all 64
targets, ordering, track binding, duration, blend, loop and markers.
The live capture in `build/reports/spatial-687-stagger/` passed all 64
cell coverage checks and four additional 5×5 interior/vacated checks:
(106,40) and (1152,623), white (240,240,240); (26,40) and (1179,623),
backdrop (32,36,44). This checks early and late stagger targets, not
just the presence of sprites.

```sh
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --workload motion --require-clean \
  --revision c86657e2170577aa361bdb15ddd0681b05b1008c \
  --cli build/cli/linux/noveltea \
  --benchmark build/issue-694-linux/apps/benchmark/noveltea-benchmark-app \
  --output build/reports/spatial-687-motion-benchmark
```

Both profiles completed three independent 300-frame trials, with no
concurrent build/test jobs. Debug GNU 12.2.0, OpenGL 4.3 / Xvfb,
1280×720, fixed step, VSync off, no GPU driver version reported.
The benchmark reports the above exact clean revision and fingerprint
`88ae2c7b61e0ff1050a7545ea35ba03168810ca64f42cc65a07d790ff8023bad`.
The package SHA-256 is
`40658d8a365c25dc0ee7392022216af38f0332d2e5b12c7d324c237137ebb7c7`.
The pre-existing CLI was built at `20120bb10e7b33aa223c4fc4796696974b8e9ce1`;
repeat package export with the final exact-revision CLI before final
certification.

| Profile | Median trial p50 (ms) | Median trial p95 (ms) |
|---|---:|---:|
| Clean | 19.31 | 20.99 |
| Diagnostic | 19.22 | 20.51 |

Each of the 900 diagnostic frames reported four spatial passes, one
color allocation, zero depth allocations, 63 merged quads and zero
unchanged structure rebuilds. Unchanged batch rebuilds advanced from
5 to 304 in each trial, expected for a continuously animated workload.
This is not the zero-feature static/active #653 parity comparison.

### Build qualification blocker

Regenerating the existing Linux Debug build failed due to a changed shared
vcpkg fingerprint. Fresh configuration in `build/issue-687-linux` with
`VCPKG_ROOT=/home/dev/dev/vcpkg` reached a new shared bgfx dependency build,
which was stopped before completion; the host had approximately 29 GiB free
on a 97%-used filesystem. Existing build directories were not removed.
The reusable `issue-694-linux` directory subsequently built the Debug
player, host/asset test binaries and benchmark. No complete exact-revision
Debug/Release/Web qualification is claimed.

## Expanded live and static reference evidence — 2026-12-06

The clean source revision `2a3c8900e9f5710a3935220f51b3b02dad7aeda6`
includes the authored motion, signal, clock and reactive witnesses and the
focused GPU scrub test. Production CLI SHA-256:
`002e42519411995f38aeefcc77f8e3bc9e427138c1bd3e3d167d00499c7b8676`.
Debug player SHA-256:
`5b18cb1f1ba48ef2adc2ff24b7c3e07d45f1121c873853d26ee63b74f78764cb`.
All 28 A/B/C variants packaged, passed archive readback, ran through the
real Debug player, and passed the verifier (139 reported pixel checks).
Artifacts: `build/reports/spatial-687-all-2a3c`; logs:
`/tmp/nt687-{package-all,readback-all,capture-all,verify-all,scrub-exact}.log`.
The CLI dynamic dependency list contains only the Linux loader, libc,
libm, libgcc_s and libstdc++; no player/renderer shared libraries.

### Additional pixel witnesses

Every center in the following tables denotes the inclusive 5×5 rectangle
`[x-2,x+2] × [y-2,y+2]`, with per-channel tolerance ±12. Coordinates
are pixels of the 1280×720 capture. Color aliases are white (240,240,240),
red (224,32,32), green (32,224,32), blue (32,32,224), and clear (32,36,44).

| Variant | Frame | Center(s) and expected RGB |
|---|---:|---|
| C-scene-restore | 120 | (240,360) (29,32,169); (733,120) (151,86,90); (390,360) clear; (640,480) red |
| C-additive-move | 20 | (225,160) white; (200,320) red; (225,480) green |
| C-additive-move | 60 | (278,160) white; (290,320) red; (369,480) green |
| C-additive-move | 120 | (201,160) white; (400,320) red; (401,480) green |
| C-skip (commit) | 80 | (255,160) white; (400,320) red; (455,480) green |
| C-skip-transient | 80 | (255,160) white; (200,320) red; (255,480) green |
| C-reactive | 120 | (445,120) (11,191,32); (390,120) clear |
| C-reactive-click, C-reactive-neutral, C-signals-left | 120 | (640,300) green |
| C-signals-right | 120 | (640,300) blue |
| C-signals, C-signals-skip | 120 | (390,360) (11,191,32); (390,120) clear; (800,120) (143,96,103); (640,480) red |
| C-signals-restore | 150 | (390,360) (16,193,32); (390,120) clear; (800,120) (147,93,101); (640,480) red |
| C-clocks | 29 | (262,120) red; (262,260) red; (200,400) green; (200,540) green |
| C-clocks | 89 | (262,120) red; (396,260) red; (200,400) green; (277,540) green |
| C-clocks | 91 | (267,120) red; (400,260) red; (210,400) green; (277,540) green |
| C-clocks | 120 | (331,120) red; (464,260) red; (269,400) green; (279,540) green |

The motion witnesses additionally check contiguous 40-pixel-wide sprites
and actual combined-minus-finite displacement equal to the independent
ambient displacement within one pixel, at every captured time. Clocks
check frozen gameplay positions, advancing unscaled positions, and bounded
resume deltas. Scene restore checks an explicit successful load, the V1
save envelope and matching `sc2:` package contract, and exactly the seven
canonical Stage Node fields with the Scene owner, foreground slot, left
address, blue resource input and committed [0,360,0] transform.

Signal routing checks both mounted instances, Scene-wait precedence over
Exploration, and no progression from ambient looping markers. The manual
save at frame 35 retains the pre-operation `click-left` wait and has no
Stage Node mutation; the deferred autosave settles at `click-right` with
the committed transform. Skip crosses both finite markers; restoring the
retained checkpoint at frame 50 and executing again crosses the two waits
once each. This is a checkpoint re-execution witness, not a claim that
the generic runtime recording controls implement semantic replay. A live
replacement-cancellation witness and reactive rollback/replay are still
required.

### Focused GPU scrub

`tests/host/fixture_c_scrub_tests.cpp` loads the CLI-compiled Project and
uses the actual FocusedPreviewPresenter GPU path. The exact-revision run
passed 1,037 assertions. At 1250, 250, 750, 250 ms respectively:

| Tile | Center x (y=120) | Expected RGB |
|---|---|---|
| Left | 310, 190, 250, 190 | (22,181,34), (32,143,37), (28,163,35), (32,143,37) |
| Right | 768, 708, 738, 708 | (151,90,96), (143,81,85), (151,86,90), (143,81,85) |

The backdrop at (640,480) is red for every capture. Both 250 ms readbacks
are byte-identical. All four readbacks also equal those from an otherwise
identical driver-free control despite the non-neutral pointer, and no
preview events or reactive-visual-only markers are produced.

### Build and policy evidence

- Electron check passed; Vitest: 338 files passed, 15 skipped;
  2,686 tests passed, 223 skipped (`/tmp/nt687-editor-test.log`).
- C++ dependency, module-boundary and schema-version checks (including
  checker self-tests) passed; pinned clang-format 18.1.8 passed 806 files
  (`/tmp/nt687-policy.log`).
- Linux Release player built successfully (`/tmp/nt687-release.log`),
  SHA-256 `4094ffd3736454440f70caf61110a73490355313f870d7de413c8f50915293d3`.
  Cache records `NOVELTEA_ENABLE_EDITOR_VIEWPORT:BOOL=OFF`; independent
  demangled symbol scans found neither viewport-edit overlay symbols nor
  Debug fixture action/position/pointer driver symbols. The native devtools
  off symbol check passed. This is the player build, not a claim of a full
  Release test matrix.
- Full Linux Debug build initially exposed an unqualified `ImageVisual`
  in the Room viewport test. Its namespace correction is being qualified
  separately. Some native builds overlapped before the local build policy
  was consulted; no performance parity measurements were taken during
  those builds.

## Completed remaining targeted witnesses

The expanded Debug player includes a certification-only capture/replay
action: arm capture, retain the actual accepted Input Region signal (including
resolved payload), restore the checkpoint, then rebind only the exact Room,
slot and Composition address to the new visit/occurrence. The ordinary runtime
validates and routes the semantic input. No pixel coordinates, elapsed motion
phase, driver velocity or finite-operation marker IDs are replayed. This is
not a new public Rollback UI or general recording subsystem. The generic
recording controls are not used as a substitute for semantic replay.

Targeted runs used the CLI from the preceding exact-revision run and the
rebuilt Debug player SHA-256
`f09e9dde8f0a3939dda38e70ff4dd84e14bc8aa4c53e0dfff7a6c599cae3422b`.
Final clean-revision rebuild and rerun remain required.

| Variant | Frame | Center(s) and expected RGB (5×5, ±12) |
|---|---:|---|
| C-additive-rollback | 62 | (203,160) white; (200,320) red; (203,480) green |
| C-additive-rollback | 120 | (280,160) white; (297,320) red; (377,480) green |
| C-reactive-replay | 109 | (445,120) (14,194,32); (160,120) clear |
| C-reactive-replay | 127 | (160,120) (32,132,38); (445,120) clear |
| C-reactive-replay | 149 | (160,120) (31,150,37); (445,120) clear |
| C-reactive-replay | 160 | (640,300) green |
| C-signals-replacement | 120 | (390,480) (11,191,32); (390,120) clear; (390,360) clear; (800,120) (143,96,103); (640,480) red |

All 18 additional pixel checks passed. In C-additive-rollback, the live
mid-operation load reconstructs the pre-operation delay, resets the ambient
epoch, and resumes the same combined/finite/ambient displacement relationship.
C-reactive-replay saves while the driver is active (the save contains no
Stage Node mutations), routes an actual neutral-coordinate click with
displaced pixels, restores the saved Room, checks the reset visual pose, moves
the pointer to the opposite side, and dispatches the recorded signal without
a second click. The same destination is reached. C-signals-restore now
uses that recorded semantic signal after restoring the retained checkpoint;
both finite marker waits advance again exactly once and the final right
click reaches the hold step. C-signals-replacement launches a distinct
replacement endpoint after the first marker. The old endpoint is vacated and
the second-marker wait remains blocked even after the original marker time
and replacement completion. The existing backend test
`Finite Composition marker delivery retains exact instance payload and consumes once`
also passes all 77 assertions, including explicit replacement lifecycle and
duplicate-consumption checks.

Artifacts: `build/reports/spatial-687-replay`,
`build/reports/spatial-687-replacement-final` and the refreshed
`c-signals-restore` capture in `build/reports/spatial-687-all-2a3c`.
The native Room semantic-selection test passed 31 assertions after the
namespace fix; the complete targeted `[viewport-edit]` group passed 38
cases / 54,432 assertions. The previous full CTest run was stopped during
the long native CLI cases and is not a full-suite pass.

## Mandatory regression and six-axis witness matrix

| Regression from #677 | Owning witnesses to rerun |
|---|---|
| Pure motion/easing and arbitrary scrub | `tests/core/motion_track_tests.cpp`; `tests/host/fixture_c_scrub_tests.cpp`; Electron motion-pose |
| Additive finite precedence and legacy oscillation | C-additive-move/rollback; `tests/render/motion_track_realization_tests.cpp` (additive and Character idle cases) |
| Causal marker order, replacement, checkpoint and replay | C-signals, C-signals-skip, C-signals-restore, C-signals-replacement; `tests/runtime/composition_runtime_tests.cpp`; finite marker backend cases |
| Disposable driver reset, neutral input and clocks | C-reactive/neutral/click/replay, C-clocks, GPU scrub; `tests/core/reactive_driver_tests.cpp` |
| Scene resource closure and failure atomicity | C-scene-override/restore; `tests/core/spatial_stage_tests.cpp` Scene-only roots; failed-candidate stage-motion backend test; native CLI contract |
| Composition inputs, sibling isolation and routing | C-base, C-signals-left/right and Scene waits; spatial and Composition runtime tests; native editor contract/roundtrip tests |
| Canonical V1/sc2 | C-scene-restore, C-signals retained/deferred files; V1 seven-key spatial test; compiled-project wire/golden tests |
| Revised Room native cutover | Native viewport tests; Room editor and Stage viewport Vitest; Room-only native/WASM witness; removed-module and protocol scans; packaged Electron |
| Release exclusion | Release CMake cache and two independent demangled symbol scans, including new Debug replay methods |
| Reference, performance and unchanged Feature Lab | A/B/C live, FocusedPreviewPresenter GPU scrub, cold production CLI and authored flow/UI suite, matched #653 timing/counters, independent quad batching and 64-node stagger |

| Invariance axis | Fixture C witness |
|---|---|
| Save/Load | C-scene-restore, C-signals, C-reactive-replay |
| Rollback (checkpoint reconstruction) | C-additive-rollback, C-signals-restore, C-reactive-replay |
| Scrub | FocusedPreviewPresenter GPU random access and driver-free control |
| Skip | C-skip, C-skip-transient, C-signals-skip |
| Replay (resolved semantic input or fresh finite crossing from checkpoint) | C-signals-restore, C-reactive-replay |
| Pause | C-clocks |

## Qualification procedure (retained for reproduction)

Run the long-running final matrix on the original matched Linux host, from
a clean committed checkout. The script uses the existing build directories
by default, keeps builds sequential, logs each gate, and never modifies
tracked sources, changes ADR status or closes an issue:

```sh
cd ~/dev/nt
export VCPKG_ROOT="$HOME/dev/vcpkg"
export CMAKE_BUILD_PARALLEL_LEVEL="${CMAKE_BUILD_PARALLEL_LEVEL:-8}"
bash scripts/certify-spatial-phase2.sh
```

Alternatively run the same stages in order:

```sh
bash scripts/certify-spatial-phase2.sh native
bash scripts/certify-spatial-phase2.sh fixtures
bash scripts/certify-spatial-phase2.sh web
bash scripts/certify-spatial-phase2.sh editor
bash scripts/certify-spatial-phase2.sh performance
```

Use `NOVELTEA_PHASE2_DEBUG_BUILD`, `NOVELTEA_PHASE2_RELEASE_BUILD` and
`NOVELTEA_PHASE2_REPORT` to override the paths; the default Debug directory
is `build/issue-694-linux` because the standard directory previously had
a stale shared-vcpkg fingerprint. The default report root is
`build/reports/spatial-phase2-<full SHA>`. Resume individual failed stages
against the same report root; move an existing fixture/performance output
directory aside before rerunning its stage. Do not run the performance stage
alongside any other build or test. The performance checker uses the median
of the three individual trial p50/p95 statistics, requires 300 raw samples
per trial, enforces the documented baseline thresholds and counter gates,
and writes `performance/phase2-gates.json`. Historical report inputs were
used to verify the checker itself; they do not certify the current revision.

Normally all five `.passed` stamps must match the same clean revision.
For the Web sandbox-only stack fix, the completed native and fixture stages
at `0facd771e5a93387cb4cbd4769261f2b2454d983` can be reused without
relabelling their stamps or rebuilding their binaries. The Web sandbox had
Emscripten's default 64 KiB stack and did not honor the configured Debug
stack-overflow check, unlike the player and editor preview. The gallery
passed but the compiled world page consistently crashed with SIGSEGV.
Matching the player/preview's 128 KiB stack and stack check resolved the
crash; the existing world readback returned `(32,64,96,255)` and the
separate Fixture B Web player package smoke passed. No threshold changed.
To resume after this exact Web-only change, use:

```sh
export NOVELTEA_PHASE2_WEB_FIX_BASE_REPORT="$PWD/build/reports/spatial-phase2-0facd771e5a93387cb4cbd4769261f2b2454d983"
bash scripts/certify-spatial-phase2.sh web
bash scripts/certify-spatial-phase2.sh editor
bash scripts/certify-spatial-phase2.sh performance
```

The runner rejects unrelated source changes, checks the exact sandbox
link-option delta, verifies both prior stamps and native binary hashes,
and records the prerequisite report and revision in the new report.
Performance continues to measure the original qualified native build, not
a falsely relabelled build. The remaining stages must produce their own
successful evidence; this is not a waiver of any gate.

Inspect the
CTest skips (the required cold CLI acceptance is also invoked directly),
native-artifact-enabled Vitest results, Room cutover and packaged smoke logs,
and the matched-host performance metadata. Only after every required gate
passes, append the final exact SHA and evidence to this ledger, mark ADR 0005
accepted, update the Phase 2 roadmap status, and close #687 (and evaluate
parent #677). Comprehensive legacy Room parity remains deferred under the
2026-12-06 scope amendment; it is not a final gate.

## Final qualification — 2026-12-06

The maintainer ran the remaining stages on dev-lawdeep. Reviewed reports:

- `build/reports/spatial-phase2-0facd771e5a93387cb4cbd4769261f2b2454d983/`:
  native and fixtures, both stamped with their original revision.
- `build/reports/spatial-phase2-37ce913732321f4a6d6da3085143462ea5359cfd/`:
  Web, editor and performance, all three stamped with the Web-fix revision.
  `native-fixture-provenance.txt` and `web-only-source-delta.patch` preserve
  the cross-revision prerequisite identity. The intervening source change
  is limited to the Web sandbox stack options, runner and this ledger.

The original native binary SHA-256 checks passed again during review:

| Binary | SHA-256 |
|---|---|
| Headless CLI | `a189d801b9c67ded8207497abaa8ac429768f8f10313938a05f6e49a70b076c5` |
| Debug player | `f09e9dde8f0a3939dda38e70ff4dd84e14bc8aa4c53e0dfff7a6c599cae3422b` |
| Release player | `4094ffd3736454440f70caf61110a73490355313f870d7de413c8f50915293d3` |

| Required gate | Final result / evidence |
|---|---|
| Native regression and optimized certification | 1,677 + 16 CTests passed, zero failed; incremental validation, dependency mutation (756 assertions), shader and portable validation caches, CLI command certification, cold Feature Lab 43/43, Linux Debug/Release builds and policy/format checks passed. `debug-ctest.log`, separate certification logs, `policies.log` and `release-build.log`. |
| Permanent A/B/C fixtures and six-axis witness matrix | 31 ordinary variants plus B-motion and C-motion-perf (33 packages); 157 passing pixel-region entries in `fixture-verify.log`; separate B-motion and 64-cell checks passed. C-base static GPU scrub passed 1,038 assertions, including repeated identical readbacks. `fixture-{format,validation,package,readback,capture,verify,scrub}.log`, `b-motion-*.log`, `c-motion-perf-*.log`. |
| Release/CLI closure | Headless dynamic-link closure, viewport OFF cache, independent viewport and Debug-driver symbol scans, release devtools exclusion passed. |
| Web | Debug build and policy, gallery and compiled world readback `(32,64,96,255)`, actual Fixture B package startup and optimized editor preview build passed. |
| Electron | Check tasks succeeded (cached by the task runner); Vitest 344 files passed, 2,875 tests passed, 18 skipped; real Room viewport, optimized Stage transform delta, Stage and Composition Motion Track pixel scrubs, packaged application and smoke passed. Shared Material and Shader preview suites passed; retired Room modules/protocol scan passed. |
| Matched-host performance | All three workloads completed three 300-frame trials per profile; all timing/counter gates and both independent quad batching tests passed. `performance/phase2-gates.json`, six raw reports, `quad-batching.log`. |

The 18 editor skips are conditional platform-template, candidate CLI opt-in,
graph benchmark, recovery-project, encoder/FFmpeg and media/thumbnail stress
or qualification cases, not required Phase 2 spatial witnesses. The runner
did not set the distinct `NOVELTEA_CLI` opt-in for one candidate-revalidation
case; actual native CLI, authoring reconciliation, package candidate repair
and offline recovery passed at their separate seams. No skipped test is
counted as a pass. The original Room parity deferral remains in force.

### Final matched-host comparison

Native benchmark build identity is the original `0facd771e` revision (not
relabelled as the Web fix). Debug GNU 12.2.0, Linux X11/Xvfb, OpenGL 4.3,
zero PCI IDs and null driver field; AMD Ryzen 7 5700G, 16 logical CPUs.
Mesa DRI/GLX `22.3.6-1+deb12u2` and Xvfb `2:21.1.7-3+deb12u12` match the
recorded baseline host. `glxinfo` was unavailable for this run; no new
independent GLX driver string is claimed. The benchmark's own metadata and
host package versions match the baseline; this is not hardware GPU evidence.

| Clean workload | Baseline p50 / p95 (ms) | Final p50 / p95 (ms) | Allowed p50 / p95 (ms) |
|---|---:|---:|---:|
| Static | 59.14 / 92.25 | 56.18 / 88.84 | 62.097 / 101.475 |
| Active | 59.03 / 92.25 | 56.35 / 89.14 | 61.9815 / 101.475 |
| 64-node motion | n/a | 19.49 / 20.84 | record enabled-feature cost |

All diagnostic workloads used four spatial passes, one color allocation
and zero depth allocations. Static unchanged structure/batch rebuilds were
zero; the motion workload had zero unchanged structure rebuilds and at
least 63 merged quads. Independent quad batching passed both tests.
`phase2-gates.json` reports `passed: true` and an empty failure list.

The ten regression outcomes and six axes mapped above are qualified at
their named seams. ADR 0005 is accepted and Phase 2 is complete on
`refactor/spatial-presentation`; no merge into `master` is implied. The
separate #689 measurement-attribution follow-up is not a failed performance
gate. Feature Lab is already covered, unchanged, and passed cold 43/43.
