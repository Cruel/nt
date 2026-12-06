# Spatial Phase 2 certification (#687)

**Status: incomplete; not accepted.** This ledger records preliminary evidence
and outstanding gates. It does not supersede the Phase 1 certification or
change the ADR/roadmap acceptance state.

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

## Outstanding acceptance gates

- Complete the live finite-operation replacement cancellation, additive
  rollback, and reactive Save/Load, rollback and semantic replay witnesses.
- Complete the full Linux Debug/Release and Web Debug/package smoke
  qualification, including unchanged Feature Lab cold CLI and authored
  flow/UI tests and packaged Electron smoke.
- Match the #653 timing/counter baseline and repeat the 64-node workload
  with an exact-revision compiler and no concurrent builds/tests.
- Rerun the revised native Room cutover certification under #684.
  Deferred comprehensive legacy Room parity is not reintroduced as a gate.
- Record the final evidence and acceptance decision before closing Phase 2.
