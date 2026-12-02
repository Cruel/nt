# Phase 1 final certification (#664)

## Candidate and disposition

The initial final-candidate runtime revision is
`de34af70f2f8c73d27eb749fe5e83cb35e60061b` on
`refactor/spatial-presentation`, including the three #663 fixes and the
inherited master narrative CLI changes. #663 is closed. The branch must not
be merged into master as part of this certification.

The original #662 results remain historical evidence, as documented in
[reference fixtures](spatial-reference-fixtures.md) and the
[pinned 2D baseline](spatial-2d-baseline.md). The #663 closure reports 304
committed-image regression assertions, 108 renderer cases / 2,360 assertions,
video replay checks and policy/formatting passes at its integration revision.
These are not a fresh full #664 run. The #662 authoring partition ultimately
reported 83/86 passes, one conditional cache skip and two failures, not nine
pending results. The final candidate requires reruns of both failed cases
and all affected gates, including inherited narrative CLI tests.

## Reproduction and automated gate ledger

Use the pinned toolchain and follow [build and verification](../../build/BUILD_AND_VERIFY.md).
Run builds sequentially and do not overlap the editor suite or timing
trials with builds or other qualification workloads. Record exact source
revision, exit codes, artifact identity and output locations for each run.
Do not reuse an old distribution to certify a newly built player.

| Gate | Status at start of #664 |
| --- | --- |
| Authoring/CLI (including `native_runtime_physical`, full dependency mutation and inherited narrative tests) | `native_runtime_physical` passed 1/1 in 41.13 s after fixture correction; full dependency mutation and inherited narrative tests pending |
| Full editor check and tests | Pending final-candidate verification |
| Pinned static/active 2D, all twelve trials and independent batching | Pending final-candidate verification; #663 focused smoke is not full timing certification |
| Fixture A/B, all thirteen package/readback/capture variants | Pending final-candidate verification |
| Unchanged Feature Lab, runtime/tooling and native viewport | Pending affected-gate verification |
| Linux/Web builds and package smoke, policies, headless CLI closure and release viewport exclusion | Native production CLI relocation smoke, Linux Debug player/benchmark/harness targets, formatting and headless dynamic link closure passed; other gates pending |
| Android | No SDK configured or installed at standard host paths; excluded, not a pass |
| Manual editor/player acceptance | Outstanding; no manual pass claimed |

The general native partition can be selected by name to avoid unstable
CTest numbering after rebases:

```sh
xvfb-run -a ctest --test-dir build/linux-debug --output-on-failure \
  -R '^(native_(authoring|cli|runtime|compiled)_|noveltea_schema_version_policy$)'
pnpm -C editor run check && pnpm -C editor run test
```

The exhaustive dependency-mutation matrix is intended to run against an
optimized CLI; if its Debug CTest times out, execute the same full matrix
with the freshly built production CLI and record the result and elapsed time,
not a reduced fixture set or an inflated pass count. Record any remaining
skip explicitly. Preserve the original timing requirements in the pinned
baseline document.

### Initial #664 execution

On the original Linux host, the production CLI build at `de34af70f` completed
231 incremental steps under Node 24.18.0, including its relocated execution,
FFmpeg 9.0.1 check and validation smoke. `ldd` reports only the C/C++ system
runtime dependencies, with no renderer, SDL, RmlUi or Node dependency. The
Debug player, benchmark and certification harness rebuilt and the pinned
format check passed for 769 C/C++ files. The Debug cache is keyed by PATH:
the first attempt with the pinned Node prepended to PATH failed the shared
vcpkg fingerprint guard. Reusing the original configured PATH restored the
existing shared package without deleting the build directory or bypassing
the guard. Logs: `build/reports/spatial-664/{cli-build,debug-build,debug-build-retry}.log`.

The physical runtime fixture was corrected to obtain new source revisions
from the native authoring authority (XXH3-128), retaining SHA-256 for the
separate package/media integrity contract. It also supplies a valid-format
but incorrect revision for its stale-source assertion. The corrected test
passed in isolation: `ctest --test-dir build/linux-debug --output-on-failure
-R '^native_runtime_physical$'` with `NOVELTEA_FFMPEG` pointing to the newly
built CLI's pinned FFmpeg. See `build/reports/spatial-664/runtime-physical.log`.
This was a certification-harness-only fix; no production source revision
reader was changed.

## Manual acceptance (user or authorized tester)

Use the freshly certified CLI, Linux Debug player and real Electron editor on
the candidate revision. Run the reference-fixture script's `package` phase
in a new output directory, then start the player normally (without smoke
flags). For example, after the build prerequisites are satisfied:

```sh
python3 scripts/spatial-reference-fixtures.py package \
  --output build/reports/spatial-664-manual \
  --cli build/cli/linux/noveltea
build/linux-debug/apps/player/noveltea-player \
  --player-config build/reports/spatial-664-manual/a/player.json
build/linux-debug/apps/player/noveltea-player \
  --player-config build/reports/spatial-664-manual/b/player.json
```

Close each player before starting the next. The `a-pan` and `b-staged`
directories contain the alternate entrypoints. The scripted `a-dolly`,
`b-cross` and `b-cross-staged` dynamic witnesses require the separate Debug
smoke schedules; ordinary launch does not inject them.

- [ ] A: blue far and red near layers, two green Composition instances,
  flattened/tinted grid and inset. Click the first instance; verify the
  alternate panned/zoomed Room and different near/far displacement.
- [ ] B: red box, blue plane, front green billboard, rear billboard occluded
  by the box, white foreground Canvas marker, tinted angled monitor.
  Hover and click the monitor: tint changes, native cursor disappears;
  leave: authored leave color and native cursor return. Click the visible
  billboard and verify the Screen UI marker; the occluded billboard must
  not activate. Use a fresh player session for the negative case. Check
  `b-staged` for the same geometry with staged dialogue visible.

For the editor, use disposable Project copies (not the tracked fixture
trees), e.g. `build/reports/spatial-664-manual/a/source` and `b/source` above.
Launch `scripts/run-editor.sh` from the repository root with the pinned
toolchain configured. Open the copied Projects via the normal editor UI.

- [ ] In B, open Stage `foreground` (`Foreground`), select the direct `marker`
  node in the viewport, switch to Edit and use G/R/T to Move/Rotate/Scale.
  Confirm live native sampling and Inspector readouts, one Command History
  entry per released gesture, and Save/reopen persistence of authored local
  transforms. Focus the viewport and check Ctrl+Z, Ctrl+Shift+Z and Ctrl+Y.
- [ ] Start a new drag and press Escape; repeat with focus loss and by
  remounting/switching the preview. No history entry or persisted transform
  change. Start another drag with an earlier committed command in history,
  then press Ctrl+Z: speculative state cancels before prior history is undone.
- [ ] Start a drag and externally change the copied Stage YAML to a different
  valid transform before release. Once the external revision is admitted,
  releasing must not overwrite it or create history for the stale drag.
- [ ] Middle-drag pans and wheel zooms the Canvas view; Reset view restores
  the authored camera without history. In B `world` (`World`), select a
  direct mesh node, exercise Move/Rotate/Scale on local axes, right-drag orbit,
  Shift+right-drag look and WASD/QE fly; Reset view restores the authored
  camera. Navigation alone must not modify source or history.
- [ ] In A `layered` (`Layered Canvas`), select descendants such as `near` or
  the nested `tile-left` child; inspect them without allowing a Stage-local
  write. Select the directly authored `layers` mount separately.
- [ ] Multi-output selection: on a disposable copy of B `foreground`, add a
  second camera and full viewport output after the existing ones:

  ```yaml
  # append to data.nodes
  - id: camera-offset
    transform: {position: [-600, 0, 0]}
    camera: {projection: canvas-2d, referenceSize: [1920, 1080]}
  # append to data.outputs
  - camera: {compositionInstances: [], terminal: [camera-offset]}
    target: {kind: viewport, admitsInput: false}
  ```

  Check selection at both visible copies of the marker, including through
  the later full output's miss at the original marker, and in the
  non-input-admitting output. The C++ viewport regression separately tests
  exact overlap priority, offscreen producer exclusion and cross-Stage hits.
- [ ] Switch Stage to interactive Preview and launch Play; focused Edit-only
  shortcuts must no longer invoke CommandBus or mutate history. Return to
  Edit and confirm they resume working. Open a legacy Room in a disposable
  Feature Lab copy; verify existing Room Edit placement, selection and
  preview acknowledgments continue working without new spatial tools.

Record tester, date, exact revision and pass/fail details (including any
failed step) in #664 or this document. Automated readback, native transaction
and Electron integration tests cannot substitute for this manual gate.

Only after all required gates pass: accept ADRs 0003 and 0004, update the
roadmap, publish and verify the integration branch, close #661, #664 and
#652 with evidence, and leave #665–#666 as the required cleanup before new
Phase 2 or 3D implementation.
