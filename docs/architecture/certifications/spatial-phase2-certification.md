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

### Blocking cold-start failure

C-scene-override package readback passed, but actual player startup failed.
See `build/reports/spatial-687-initial/c-scene-override/player-stderr.log`:

```text
presentation.world_texture_lease_missing stage/sprite/11/0
Mandatory world texture is not resident: project:/assets/images/red.png
NOVELTEA_PLAYER_STARTUP_FAILED ... reason=engine-initialize
```

No pixel evidence exists for this variant. Its four authored-pose pixel
expectations in the harness are provisional until a successful capture
verifies them. Source inspection suggests the initial presentation predecessor
may be realized by the snapshot backend before mandatory resource admission.
The precise cause and any fix must be verified with current-source binaries,
including preservation of atomic publication and failure rollback. Do not
work around this by removing the Scene cue or weakening the lease gate.

### Build qualification blocker

Regenerating the existing Linux Debug build failed due to a changed shared
vcpkg fingerprint. Fresh configuration in `build/issue-687-linux` with
`VCPKG_ROOT=/home/dev/dev/vcpkg` reached a new shared bgfx dependency build,
which was stopped before completion; the host had approximately 29 GiB free
on a 97%-used filesystem. Existing build directories were not removed.
No exact-revision Debug/Release/Web qualification is claimed.

## Outstanding acceptance gates

- Complete C-additive-move, C-skip, C-signals, C-reactive and C-clocks,
  including authored marker/signal delivery and reactive input witnesses.
- Verify C-scene-override pixels after resolving the startup failure.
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
- Match the #653 timing/counter baseline and certify the 64-node
  animated Canvas2D stagger/marker workload.
- Complete the revised native Room cutover certification under #684.
  Deferred comprehensive legacy Room parity is not reintroduced as a gate.
- Record the final evidence and acceptance decision before closing Phase 2.
