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

## Outstanding acceptance gates

- Complete C-additive-move, C-skip, C-signals, C-reactive and C-clocks,
  including authored marker/signal delivery and reactive input witnesses.
- Verify C-scene-override Save/Load and the canonical Save Contract round trip.
- Real FocusedPreviewPresenter random-access pixel captures at
  1250 → 250 → 750 → 250 ms, with repeated-time equality and no
  reactive/signal side effects.
- Execute the Save/Load, Rollback, Scrub, Skip, Replay and Pause matrix,
  including finite-operation barriers, signal/cancellation precedence and
  reactive picking.
- Run exact-revision Linux Debug/Release and Web Debug/package smoke,
  editor tests and packaged UI smoke, policy/format gates and Release
  editor-symbol/cache exclusion checks.
- Re-run the unchanged Feature Lab and all A/B witnesses. No Feature Lab
  source changes were made by this initial fixture implementation.
- Match the #653 timing/counter baseline; repeat the 64-node workload
  with the exact-revision compiler as part of final certification.
- Complete the revised native Room cutover certification under #684.
  Deferred comprehensive legacy Room parity is not reintroduced as a gate.
- Record the final evidence and acceptance decision before closing Phase 2.
