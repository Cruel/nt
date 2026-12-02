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

| Gate | Status |
| --- | --- |
| Authoring/CLI (including `native_runtime_physical`, full dependency mutation and inherited narrative tests) | Both prior failures resolved; public contract and all five narrative suites passed. Historical 83 passes and conditional warm-cache skip are not new full-partition results. |
| Full editor check and tests | Passed: 332 files, 2,587 tests; 12 files and 208 tests skipped (conditional native/qualification fixtures). |
| Pinned static/active 2D, all twelve trials and independent batching | Passed on clean `e6f2190ad`; see results below. |
| Fixture A/B, all thirteen package/readback/capture variants | Passed: 13 readbacks, 71 pixel assertions, three cursor assertions and three dynamic command schedules. |
| Unchanged Feature Lab, runtime/tooling and native viewport | Cold Feature Lab 43/43 and six targeted native regressions passed. Prior 1,148-case runtime/tooling partition is historical evidence, not a fresh full run. |
| Linux/Web builds and package smoke, policies, headless CLI closure and release viewport exclusion | Production CLI relocation, Linux Debug player/benchmark/harness, Linux C++/module policy, formatting and headless closure passed. Final affected Web/release builds, package smoke and release viewport exclusion still pending. |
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

### Clean candidate verification — 2026-12-02

The tested commit is `e6f2190ad0a831916659fa84dbdc4696d90eeb82`, whose only
changes from `de34af70f` are certification code and documents. The clean
production CLI and Linux Debug benchmark/player were rebuilt; the benchmark
reports independently identify this revision, source fingerprint
`96d87b5df75c71c0cd09738a9482999f3390e3da5fbb5d13a5ee65a6d3a74b7e`,
and `tracked_source_dirty: false`. Logs are under
`build/reports/spatial-664/`.

* `spatial-reference-fixtures.py package/readback/capture/verify`, using the
  freshly built CLI and Debug player under Xvfb: all thirteen variants and
  77 total checks passed; packages and captures are under
  `build/reports/spatial-664-fixtures/`.
* `xvfb-run -a python3 scripts/spatial-2d-baseline.py --cli build/cli/linux/noveltea
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app
  --revision e6f2190ad --output build/reports/spatial-664-pinned`:
  all 12 trials, 300 measured frames per trial. Linux Debug GNU 12.2.0,
  Xvfb, OpenGL 4.3, 1280x720, fixed-step, same software-rendered host and
  pinned source fixture as the original baseline. Reported driver field is
  null; no hardware-GPU certification is claimed.

| Workload | Profile | Trial p50 frame wall time (ms) | Trial p95 (ms) |
| --- | --- | --- | --- |
| Static | Clean | 58.30 / 58.62 / 58.81 | 92.69 / 92.52 / 91.95 |
| Active | Clean | 59.23 / 58.98 / 59.06 | 93.93 / 93.06 / 92.15 |
| Static | Diagnostic | 58.40 / 58.50 / 58.60 | 91.80 / 91.50 / 91.45 |
| Active | Diagnostic | 58.92 / 58.51 / 58.59 | 92.22 / 92.41 / 92.50 |

The clean static median changed from 59.14/92.25 to 58.62/92.52 ms
(p50/p95); active from 59.03/92.25 to 59.06/93.06 ms. Both meet the
original +5%/+10% limits. Each of the 1,800 diagnostic samples had 116 draw
calls, four spatial passes, one color allocation, zero depth allocations,
zero merged quads and zero unchanged structure/batch rebuilds. Both separate
native quad-batching tests passed (`batching.log`).

The relocated CLI public contract and `narrative`, `narrative_metrics`,
`narrative_routes`, `narrative_coverage`, and `narrative_git` Python suites
passed against the optimized production executable. The direct contract
invocation initially omitted `NOVELTEA_TEST_COMPILER_IDENTITY`, entering
the unbound-compiler test branch; it passed when supplied the real built
identity `1.0.0:git:e6f2190ad0a831916659fa84dbdc4696d90eeb82` as CTest
would. No production narrative changes were needed. The full unreduced
`dependency_mutation_certification.py` run against that CLI passed 795
assertions with zero failures, including Room sizes 2, 101, 501 and the
Feature Lab source mutation fixture (142.13 s). Logs: `optimized-*.log`
and `dependency-mutation.log`.

The requested `pnpm -C editor run check && pnpm -C editor run test` passed
under pinned Node 24.18.0 without concurrent workloads. Check reported zero
warnings/errors for lint, verified 8,326 authoring metadata fields and reused
the valid typecheck cache. Test reported 332/344 files and 2,587/2,795 tests
passed, 12 files / 208 tests skipped, no failures (98.49 s). Native parity,
Save/recovery and IPC suites require explicit addon or certify executable
environment variables; the thumbnail stress and transparent-video suites
are opt-in. These skips are not newly certified passes. Logs:
`editor-check.log`, `editor-full-test.log`.

The cold relocated Feature Lab gate passed all 43 unchanged authored Tests,
all Test entrypoint forms, independent cold ZIP readback, profile overrides,
warm physical drift and prepared-media repair, and incumbent ZIP/output
preservation. It used the exact production CLI identity, bundled FFmpeg
9.0.1 and rebuilt Debug player (`feature-lab-cold.log`). The isolated
targeted native CTest rerun passed 6/6: authoring Stage viewport edits,
missed foreground output selection, inherited/canceled/superseded moves,
late Canvas publication failure, exact committed pixels on binding failure,
and painter order/clip/quad merging (`affected-regressions.log`). The
production rendering source is unchanged from the #663-certified revision.
The Linux `cxx-policy` target passed module/include boundaries, JSON
ownership, schema policy, compiler flags/link inputs and exception/RTTI
checks (`linux-cxx-policy.log`).

The separate `native_cli_runtime_cache` test remains conditional on a
supplied producer-identity-matched cache fixture; do not count the cold gate
as a pass of that separate test. No final full native partition rerun or
manual sign-off is claimed. The older Linux Release/Web Debug/Web preview
build and package evidence remains in the #662 document with its original
revision; the final affected platform gates and release symbol exclusion
require completion before closure.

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
