# Phase 1 final certification (#664)

## Candidate and disposition

**Accepted (2026-12-02, US Central):** the maintainer authorized Phase 1
closure on `refactor/spatial-presentation` at implementation revision
`4d2d4596fdcdd91fb9ba10404c8197052825a0bd`, with #669 treated as a separate
performance optimization rather than a Phase 1 blocker. See the closing
evidence below; earlier test results retain their original revision identities.

The initial final-candidate runtime revision is
`de34af70f2f8c73d27eb749fe5e83cb35e60061b` on
`refactor/spatial-presentation`, including the three #663 fixes and the
inherited master narrative CLI changes. #663 is closed. The branch must not
be merged into master as part of this certification.

The original #662 results remain historical evidence, as documented in
[reference fixtures](../../build/SPATIAL_QUALIFICATION.md#reference-fixtures) and the
[pinned 2D baseline](../../build/SPATIAL_QUALIFICATION.md). The #663 closure reports 304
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
| Authoring/CLI (including `native_runtime_physical`, full dependency mutation and inherited narrative tests) | Both prior failures resolved; public contract and all five narrative suites passed; freshly rebuilt host authoring partition 51/51. Historical 83 general CTest passes and conditional warm-cache skip are not new full-partition results. |
| Full editor check and tests | Passed: final native-enabled run 342 files, 2,788 tests, zero failures; two files/seven tests conditionally skipped. |
| Pinned static/active 2D, all twelve trials and independent batching | Passed on clean `e6f2190ad`; see results below. |
| Fixture A/B, all thirteen package/readback/capture variants | Passed: 13 readbacks, 71 pixel assertions, three cursor assertions and three dynamic command schedules. |
| Unchanged Feature Lab, runtime/tooling and native viewport | Cold Feature Lab 43/43 and six targeted native regressions passed. Prior 1,148-case runtime/tooling partition is historical evidence, not a fresh full run. |
| Linux/Web builds and package smoke, policies, headless CLI closure and release viewport exclusion | Passed: production CLI relocation, Linux Debug and Release, Web Debug player and sandbox, Web editor preview, Linux/Web policies, Web Fixture B package/structural smoke, real packaged Electron smoke and release viewport exclusion. |
| Android | No SDK configured or installed at standard host paths; excluded, not a pass |
| Manual editor/player acceptance | Maintainer accepted closure after iterative physical editor testing; see closing disposition below. Unreported individual manual steps are not recorded as passes. |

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
as a pass of that separate test. No new full runtime/tooling partition rerun
or manual sign-off is claimed. The older #662 results are recorded with
their original revision; the affected platform gates were rerun below.

### Final platform and native editor verification — 2026-12-02

At `f31cfe7eeeb5c9ceede3f82384676db2a72f0cc4` (documentation-only
descendant of `e6f2190ad`), rebuilt the native authoring host with pinned Node
24.18.0 (`node editor/scripts/build-native-authoring-addon.mjs`); all 61
incremental steps succeeded. `ctest --test-dir build/native-authoring-host
--output-on-failure -j 2` passed 51/51 (95.72 s). Rebuilt Linux Release
`noveltea-player`, Web Debug `noveltea-player`/`noveltea-sandbox` and
Web editor preview `noveltea-editor-preview`. Web `cxx-policy`,
`public-header-probes` and `module-dependency-inventory` passed.
Linux Release `NOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF`, linked `nm -C` inspection
found no `ViewportEditOverlay`, viewport-edit exports or Debug Stage position
driver; `check-native-devtools-symbols.sh ... off` also passed.
See `addon-final.log`, `host-ctest-final.log`, `linux-release-final.log`,
`release-symbols-final.log`, `web-debug-final.log`, `web-preview-final.log`
and `web-sandbox-final.log` in the report directory.

The native-artifact-enabled full editor run (real addon, native CLI and
schema/YAML/Room Map/Room session certify executables) exposed a stale
SHA-256 assertion in `native-room-session-parity.test.ts`: 2,786 passes,
one failure, eight conditional skips. The fix `92cb0a39a766c95e3a8a3413f9cae4e1020bd418`
uses the native exact source revision of the actual before/after byte strings,
asserts the current XXH3-128 format and verifies that the revision changed.
It adds a test-only `--source-revision` mode to the Room session certify
executable. No production source revision reader, renderer, schema or editor
behavior changes. The corrected nine-case differential passed, and host
source-hash/Room-session CTests passed 2/2. The real CLI candidate revalidation
suite passed 6/6 with `NOVELTEA_CLI` configured. Linux formatting (769 files),
C++/module policy and `pnpm -C editor run check` passed again after the fix.
Logs: `editor-native-enabled.log`, `room-session-rebuild.log`,
`room-session-retest.log`, `host-room-retest.log`,
`candidate-revalidation-final.log`, `policy-after-test-fix.log`,
`editor-check-final.log`.

The Web Fixture B package smoke passed using the rebuilt Web Debug player
and the exact 9,793-byte fixture package from the earlier clean candidate
run. The structural Web smoke initially found the sandbox was not built;
after building the existing target it passed its rendering, custom cursor
and compiled world readback checks. The live Electron/WASM focused Stage
test (`build/viewport-live-cert.cjs`) passed actual pointer move/release
and Escape cancellation using the rebuilt editor preview. These automated
tests are not a manual editor acceptance witness. Logs:
`web-fixture-b-final.log`, `web-structural-final.log`, `live-viewport-final.log`.

At `92cb0a39a`, refreshed the pinned production CLI identity and built the
actual unpacked Linux x64 Electron distribution (`pnpm -C editor run package`,
using `NOVELTEA_CLI_PATH` and `NOVELTEA_AUTHORING_NODE_ADDON` for the fresh
artifacts). Package closure, relocation and fuse checks passed; the subsequent
`pnpm -C editor run package:smoke` passed all reported checks, including
preview protocol, CLI, media tools, native candidate repair and offline
recovery. Logs: `cli-package-92cb.log`, `editor-package-final.log`,
`editor-package-smoke-final.log`. Package pointer:
`editor/out/electron-builder/latest-package.json`.

The source changes after `e6f2190ad` are exclusively certification tests and
documentation. The twelve pinned timing trials and thirteen real-player
fixture variants therefore retain their recorded `e6f2190ad` identity; do
not relabel them as tests of a later binary. The later platform binaries and
Electron package have the separate identities above.

The final complete editor suite at `92cb0a39a` (after correcting the Room
session test, also enabling `NOVELTEA_CLI`) passed 342/344 files and
2,788/2,795 tests, zero failures, seven conditional skips, in 157.32 s
without concurrent builds (`editor-native-final.log`). The seven skips
are the three platform-specific Windows/macOS template/runner cases,
the optional copied user recovery checkpoint (not supplied), thumbnail
stress, high-resolution alpha stress and transparent-video qualification
(opt-in, not Phase 1 acceptance requirements). The actual native Save,
recovery, worker, Room/schema/YAML differential, IPC and candidate tests
are no longer skipped. The separate producer-matched warm cache fixture
and Android SDK exclusions recorded above still apply. All required
automated Phase 1 gates are satisfied with these explicit exclusions and
the historical unaffected evidence; manual user/authorized tester
acceptance is the outstanding closure gate. ADRs remain proposed and
#661, #664 and #652 remain open until that acceptance is recorded.

## Closing evidence — 2026-12-02

After the earlier automated certification, `d8a97fa03` completed basic Stage
and Composition record/node authoring and native checkpoint owner handling;
`4d2d4596f` stabilized physical Stage gestures and the publication handoff.
The latter includes document-level pointer input (without explicit pointer
grabs in Electron), first-press selection and dragging, retained workspace
camera views, bounded pending-gesture handoff, stable structural action
availability, and stale/rejected configuration and release handling.

### Affected verification

On the WSLg development host, the final implementation tree subsequently
committed as `4d2d4596fdcdd91fb9ba10404c8197052825a0bd` passed:

- `pnpm -C editor run check`, `pnpm -C editor run build`, and
  `pnpm -C editor run test`: 341 files / 2,737 tests passed, no failures,
  6 files / 84 tests skipped; 38 real native Save/recovery tests passed.
  The native addon and CLI were supplied. The four native differential
  suites (schema, YAML, Room Map and Room session; 76 cases) were skipped
  because their certify executables were not supplied, as were the optional
  thumbnail and transparent-video suites and other conditional cases.
  Their earlier qualified results above remain historical, not fresh passes.
- `cmake --build build/linux-authoring-release --target noveltea_engine`
  and the pinned C++ formatter on changed files passed. The editor WASM
  build from the viewport fixes and final production Electron renderer
  were exercised together. No new full standalone native host suite,
  player fixture/pinned 2D trial, release-symbol inspection, or packaged
  distribution qualification is claimed at this later revision.
- Real Electron/WASM automated input on WSLg confirmed the plane moves
  during the first gesture; with an injected 700 ms Edit reconfiguration
  delay and a second gesture started 500 ms after release, both transform
  commands completed in order (local X 0.656627 then 0.328313). The structural
  button observer reported no disabled-state transition during these commits.
  This is a simulated-input witness, not a human mouse test or proof of
  zero publication latency.

Local verification logs: `/tmp/nt-review-final-check.log`,
`/tmp/nt-review-final-build.log`, `/tmp/nt-review-final-tests.log`,
`/tmp/nt-review-native-engine.log`; the live smoke log is
`editor.log` in the disposable directory identified by
`/tmp/nt-review-live-scratch`. These are host-local artifacts, not tracked files.

### Maintainer acceptance and remaining limitation

The maintainer tested the actual Electron application via X11/WSLg on
2026-12-02, confirmed that physical dragging works following the input
correction, and subsequently confirmed that another drag can start
immediately. Earlier feedback confirmed position/zoom continuity after
the camera fixes and working viewport controls. The remaining reported
symptom was an approximately 400 ms visual pause during the next gesture
while native acknowledgment and semantic graph/preview publication finish.
The measured end-to-end release-to-ready range was 335–387 ms. #669 tracks
this shared authoring optimization (incremental publication and graph,
nonblocking speculative interaction) without relaxing native authority,
revision checks, Undo/Redo or durable recovery.

The maintainer explicitly classified #669 as optimization, asked whether
#664 was otherwise complete, and authorized the coordinated Phase 1
closure after the above remaining limitation was identified. This is
recorded as **maintainer acceptance of the Phase 1 implementation and
closure**, not as a claim that every manual checklist item below was
independently reported as passed. Individual unreported manual steps and
platform exclusions remain visible. Previous automated gate identities
and conditional exclusions are retained. The closure decision does not
certify zero acknowledgment latency or waive #669's future performance
qualification.

ADRs 0003/0004 are accepted; #661, #664 and #652 are closed together on the
long-lived integration branch. #665–#666 remain the required cleanup
before Phase 2 or new 3D attachment realization. #669 remains open; address
it before substantial Phase 2 authoring work. No merge to master.

## Manual reproduction checklist (retained for future regression testing)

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

On the certification host, the already-built fixture packages and unpacked
Electron editor can instead be launched directly without rebuilding. Open
the disposable Projects under `build/reports/spatial-664-fixtures/a/source`
and `build/reports/spatial-664-fixtures/b/source` (copy again before making
external YAML changes if preserving the archived evidence):

```sh
cd ~/dev/nt
"$(jq -r .executable editor/out/electron-builder/latest-package.json)"
# In separate terminals, close each player before launching the next:
build/linux-debug/apps/player/noveltea-player \
  --player-config build/reports/spatial-664-fixtures/a/player.json
build/linux-debug/apps/player/noveltea-player \
  --player-config build/reports/spatial-664-fixtures/b/player.json
```

Use the normal title-screen Start action in the player. The checklist below remains the reproducible manual test plan. The closing
disposition above records the maintainer's actual acceptance; unchecked
items have no individually recorded manual result. Automated smoke is not
a substitute for a manual pass.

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

For subsequent regression runs, record tester, date, exact revision and
pass/fail details (including failed steps) separately from automated
readback, native transaction and Electron integration evidence. The Phase 1
closure decision and its limitations are recorded above.
