# Model Foundation V2 certification (#786)

**Status: accepted by maintainer (2026-12-13; #786 / #777).** The Model
Foundation implementation and dedicated local certification gates are complete.
The maintainer authorized specification closure and ADR 0013 acceptance without
waiting for a passing CI revision. This is an explicit acceptance disposition,
not a claim that the entire V2 matrix passed at one revision. The exact local
results, historical development evidence, and unconfirmed CI-owned checks are
recorded below. V3 release qualification is unchanged.

## Candidate evidence

Development checkpoint: base revision `95ca78ad14694daa7b1f2fe744bd39b9635a4bfb`,
isolated worktree, with working changes to the fixture, test harness and Material
authoring graph metadata. The native CLI was freshly built with Node 24.18.0,
`linux-authoring-release`, `NOVELTEA_ENABLE_MODEL_3D=ON`,
`NOVELTEA_ENABLE_OZZ_ANIMATION=OFF`, and ccache. Its SHA-256 was
`9d4ae848fb6fb6647997e169c81edf031415d72b2d43d25084001b078d58b1a2`.
This is development evidence, not the clean matched candidate needed for V2.

Second development checkpoint: `d2e2915c85f2ee4a38ac7e6be624224f22a88282`
with working fixture/test changes, the same isolated worktree and authoring-release
cache reconfigured for `NOVELTEA_ENABLE_OZZ_ANIMATION=ON`. The CLI SHA-256 was
`7dd5ed59b08c333458bcaaf419d9881a25ea64f7154105b1bd4b909fe7f35069`;
the native engine worker SHA-256 was
`a21354dc45b30bac581691cea00070f0dbb0830c18484105c08769d03de4f815`.
The focused preparation/admission helper SHA-256 was
`4c6209ac6ecde118d380171d26ac7db829fbebaa2a17c1481a30320c71ec57c0`.
These are development artifact identities, not clean final-candidate provenance.

Third development checkpoint: `a5ed369a83d03a6af75e50272dfb3e961bf6d64b`
with working Debug-observer/driver changes. Fresh `web-editor-preview`
(Emscripten, optimized, `NOVELTEA_ENABLE_MODEL_3D=ON`,
`NOVELTEA_ENABLE_OZZ_ANIMATION=ON`) built in the same isolated worktree.
The WASM SHA-256 was
`931e9f3223726bbfcb52f7f15be8ce95af9bf2a539415d4dea44fbeb94ea42e2`.
The native CLI and preparation helper were reused from the second checkpoint.
The full artifact/fixture digests, renderer identities and individual
subregion results are retained in
`build/reports/issue-786/web-ozz-static/report.json`. Its `dirty` is true;
this successful development parity run must be repeated on the clean final
candidate. The reachable imported-Stage package, built from the revised
five-color fixture, is
`build/reports/issue-786/import-runtime-package/fixture.ntpkg` (SHA-256
`a24812bb1716ce4af49425b18039f58b6ddaf89d01d2552bf539554e3791214c`).

Fourth development checkpoint: pre-rebase revision `4a57e87b0` (observer built
with the working changes subsequently committed at that revision). Linux Debug
player, Model and Ozz enabled, SHA-256
`9570ac93a3d673727e5e4c5bf0011fba821e0e85453ed9606a3887cb784ff831`.
The regenerated package SHA-256 is
`e95e92cbf2150aeee076cb1d7c9080505884bffd46b569f8dd31d15b84ee98e4`.
`build/reports/issue-786/live-ready-package.log` records passing native
binding, scrub, Stage-import and five package-admission probes. The actual
player driver passed all 19 recorded witnesses, with the incremental JSON
report and per-schedule observations in
`build/reports/issue-786/live-player-4/report.json`. This includes all six
axes at 500 and 1200 ms, static resource sharing/picking, imported Stage
draw counts, and spawn-budget rejection. The independent 30/60 Hz semantic
batch replay matches gameplay and ambient pose, Camera, Stage and hit geometry.
The disposable visual override moves the Door without moving its authoritative
hit region and is absent after Load; the durable override survives Load.
The four admitted transient occurrences and geometry/buffer leases remain
unchanged across a fifth spawn rejected with `spatial.node_limit` (confirmed
in the observer diagnostics). Removed unrelated Room-description reveals so
the required checkpoints are admissible at the target phases; Controller
event schedules account for presentation admission and the single mandatory
publication tick before comparing logical phases, without relaxing tolerances.
The permanent native CLI witness now also invokes this driver when configured
for Linux Debug with player, Model, Ozz and package compiler identity enabled.
This run predates the rebase onto `e7b1af3e9`; it is development evidence, not
qualification of the new lighting-integrated revision.

| Gate | Development result |
| --- | --- |
| Static material witness | Native 1280×720 French-locale software OpenGL (Mesa llvmpipe) versus actual Electron WebGL2 (SwiftShader) readback passed: all eight named regions and both auxiliary subtree regions met the semantic checks; 100% matching pixels in all 13 subregions. Maximum channel error 1/255 (blend interleave); all others 0/255. Fresh Ozz-enabled Web build resolved earlier stale-binary schema rejection. Mounted resource sharing and picking still require the Debug player witness. |
| Articulated rigid | Native validation plus unique-index reorder, swapped duplicate ordinal rejection, and unchanged binding-key rename/reparent repair passed. Ozz-enabled native static scrub passed at 0, 500, 1200 and 2000 ms and a repeated 500 ms sample, with independent projected centroid, extent and area checks for disjoint Door translation/rotation, bound Marker Motion Track, Lever override and ambient Dial loop. Authored Controller and tracked region present. Comparison against live-ref and other live runtime axes remains outstanding. |
| Stage import | Native dry-run/commit equality, A+B/C/D and descendant-only ownership, camera conversion and warnings, rejection of split clip and overwrite passed. Independent five-color readbacks at 0, 500, 1200 and 2000 ms verified expected projected centroids/extents/areas for A, B, C, D and Child without double-applied translation. The imported Stage is now reachable in the retained package. Exact mounted draw counts and resource identity await the Debug player run. |
| Negative diagnostics | Native truncated glTF, unsupported skin/morph/Draco/lines, valid 513-node scene budget rejection, sheared-ancestor promotion rejection, ambient tracked-ancestry and excluded clip rejection passed. The actual exported Prepared Model rejects a truncated artifact and outer-framed corrupt Ozz clip. Actual package bootstrap with either required Model feature removed rejects at `/package/required_features`. Spawn/lease preservation and actual feature-disabled player binaries still require integrated checks. |
| Authoring/schema | Native validation, record/manifest schema checks, authoring graph metadata check (9995 fields), Python oracle unit tests (3), JavaScript syntax check and editor typecheck passed. |
| Animated package and feature closure | Ozz-off export correctly rejected with `model.evaluator_unavailable`. Ozz-on export passed with explicit acknowledgement of expected development localization fallback warnings. Five actual packages (animated, static-only, static root of animated Asset, primitive-only, Canvas-only) passed their expected Model feature closure and player bootstrap verification. 2D/primitive-only packages contain no Prepared Model geometry. Mounted player and actual disabled-binary checks remain open. |
| Full Editor check/test | Full `pnpm -C editor run check` passed after reconciling #607 control coverage and Material formatting (`bc60e4cf9`; 88 modules, 1765 callbacks). Full test run: 2820 passed, 287 skipped, five timed out and one unhandled error. All five affected files passed on a two-worker retry (94 tests). A complete uncontended suite pass is still required. |
| Feature Lab | Actual `test run --verify-spatial`, pinned FFmpeg 9.0.1: 41 passed, one failed, two errors. `verbs-and-offers-flow`, `verbs-and-offers-builder-ui` and `verbs-and-offers-rebind-ui` reproduce the unreachable-target failures with the older Ozz-disabled CLI as well. This is not a passing regression run. |
| Disabled runtime template | Actual older Model-enabled/Ozz-disabled player rejected the animated reference package before boot with exit 2 and `/package/required_features` naming `model-3d-ozz`. Player SHA-256 `0c6d8080f749715dbd6b2f70163f5ffd1e0a2809da6997c76be4c16d7f2ebb4c`; see `actual-ozz-off-template/report.json`. This is exploratory, not matched-candidate evidence. |
| Native dependency policy | The direct Linux Debug dependency compiler-policy script passed for 370 first-party, 416 dependency and 240 fetched RmlUi C++ compile commands (Model and Ozz enabled, `-g1`). Full `cxx-policy` remains required. |

The native readback report produced by
`tests/native_cli/model_reference_wasm.py --native-only` records the exact
fixture file hashes, CLI hash, source revision, renderer and region results.
Its `scope` is `native-only`, `nativeSemanticPassed` is true, and `passed`
remains false: it cannot be used as a native/Web parity report.

The second checkpoint retained five packages in
`build/reports/issue-786/package-admission/`, alongside `package-admission.log`.
Their SHA-256 identities are:

| Package | SHA-256 |
| --- | --- |
| Animated | `5ab6477654545e8a1cbd770bd2590ae27cc7e5ef2529b931a3809b194a706f71` |
| Static only | `ea4fd7d2d8ac8b8a9d9999c8fb8224f1ded566a7b8e561001cf5a3242ad1565d` |
| Static root of animated source | `1d8f96c3cec6d375347c6e8ff3bb6fce06c36c571b07f3d0eeaa1e5c4c84f399` |
| Primitive only | `80c578742db050e81a4147c1ea36c41ebfe844f7be89a7546d577bc50ef70a18` |
| Canvas only | `ea0449bf699202e892607b14c76c4268498ad891bc447a9de5f30bb69a7e48a2` |

The static-scrub/closure rerun log is `final-scrub-closure.log`. Targeted pinned
clang-format, Python compilation, generator byte check and all three pixel
oracle unit tests also passed.

## Integrated candidate checkpoint — 2026-12-13

Native implementation revision `a918efff050d2576e7b369cf54234371f4bb0cd5`
includes the #803 bounds-check fix. The subsequent schema-reference performance
fix at `6c7e3184d5197ca122a41341ed09177a77115f11` changes only Editor reference
projection/caching; it does not change the native package, renderer or fixture.
Both revisions are integrated into local `master`. The clean certification
worktree remains at `6c7e3184d` for the remaining matched builds and measurements.

| Gate | Integrated result |
| --- | --- |
| Native Model Reference | PASS: Ozz-enabled authoring-release CLI and preparation helper; binding repair/reorder, rigid static scrub, Stage import, malformed and unsupported assets, five package feature combinations, and bootstrap/corrupt Prepared Model rejection. `integrated-native-1.log`. |
| Native static materials | PASS for native semantic checks only: 100% in all eight named and both auxiliary regions (13 subregions); native pixels identical to the earlier development Web comparison. `integrated-static-native/report.json` is explicitly `scope: native-only`, not a new Web parity pass. |
| Feature Lab regression | PASS: 44/44 ordinary tests, zero failures/errors/blocked. Pinned FFmpeg. `feature-lab-integrated-regression.json`. The optional `--verify-spatial` sweep's three pre-existing verbs-and-offers failures also reproduce with Ozz disabled and remain recorded separately. |
| Feature Lab applicability | The dedicated permanent Model Reference Project provides the Model-specific authored runtime witnesses, including synthetic GLB fixtures and negative import cases. This certification ticket introduces no additional gameplay feature requiring a duplicate Lab example; ordinary Lab regression passes. |
| Editor static checks | PASS: full check, lint, typecheck, authoring graph metadata (10,064 fields), schema inventory (60 roots, 3,880 nodes, 46 operations) and schema policy. `schema-cache-editor-check.log`. |
| Editor test suite | NOT a clean suite pass: 2,830 passed, 287 skipped, one failed across 368 files. Schema-reference regression passed after removing redundant projection work (9/9 focused tests). The new sole failure in candidate revalidation expected two validation calls but received three; isolated retry passed all five runnable tests, one skipped. `integrated-editor-test-cached.log`, `schema-reference-cached-retest.log`, `candidate-revalidation-retry.log`. No timeout or assertion was weakened. |
| Native source policy | PASS: source runtime policy following bounds checks, JSON/module boundaries, pinned formatting (904 files), schema policy and Linux Debug dependency compile-flag audit (380 first-party, 476 dependency, 240 RmlUi commands). Full final native build/CTest remains outstanding. |
| Oracle and benchmark preparation | PASS: generated fixture byte check, three pixel oracle unit tests and 13 baseline preparation tests. These do not establish matched performance. |
| Android | Prior integrated Android arm64 Debug admission on `dev-nt` passed both Ozz configurations, packaged runtime-only linkage and policy; Ozz-default Android build passed. See first-link admission record. |

Native authoring-release CLI SHA-256:
`9800a0dc62d0caf45de57b4762dd6b01c2c9d95b8f02bdfe7d83f981dec484b9`.
Preparation helper SHA-256:
`244edec4d14c8b22c80510fd45d78ff8353f00dd727d3cf2af081484b35df1b7`.
Fresh Linux Debug player linked at the clean candidate, SHA-256
`980e3b64ee8a7cff399dbc0bc2bc7e840c525824710693c477e6ceb71834453e`;
its live witness run is not yet complete. Native static pixel SHA-256:
`bec5393afcb4a8f924a62ef5aec6c119bf874e55b057027e80c8c5b32226caf5`.

The regenerated packages in `build/reports/issue-786/integrated-native-1/`:

| Package | SHA-256 |
| --- | --- |
| Animated (byte-identical to the passing fourth development checkpoint) | `e95e92cbf2150aeee076cb1d7c9080505884bffd46b569f8dd31d15b84ee98e4` |
| Static only | `db277aaacfb821052bafcda48905a8d3f0e0baf13b7ab2ca185483c69b692623` |
| Static root of animated source | `4149a4395b8908f335a4f76a3036b65db7db6feba4807092acdc9ce76a04de79` |
| Primitive only | `3f51f743dc0f8e0ba9bd6c9b6fe0051bca65d78f3bd73c3b96b670306315923e` |
| Canvas only | `6eb60033f44b30ee85cc8e18395d70756dc4aefeb8c49ee0143f9757a336e447` |

## Local verification handoff

At maintainer direction, local verification is limited to the basic C++ policy
checks and repository formatters; the remaining lengthy tests are to be handled
in CI. The complete Linux Debug `cxx-policy` target passed (including compiler
and public-header probes, runtime policy, dependency flags, JSON/module
boundaries and schema policy) at `6c7e3184d`. The repository-pinned C/C++
formatter processed 904 files and the Editor formatter processed 1,384 files
without changes. `git diff --check` passed. The Debug player, CLI and preparation
helper also completed their builds. The extended local certification sequence
was stopped at the live-player witness. Do not interpret the CI handoff as
passing evidence for unexecuted gates or acceptance of ADR 0013.

## Targeted local parity checkpoint — 2026-12-13

At maintainer direction, the general regression suites remain CI-owned;
run only the outstanding local cross-target, disabled-template and matched
performance witnesses. The clean, previously integrated 3DA revision
`6c7e3184d5197ca122a41341ed09177a77115f11` is retained in its isolated
certification worktree rather than mixing later 3DB/3DC implementations into
this measurement. This evidence does not claim that later master revisions
have been pixel-certified.

The Ozz-enabled Editor Web preview was rebuilt successfully. The actual
native and independent Electron WebGL2/WASM readback comparator passed at
1280 × 720, locale `fr`, time 0: all eight named and two auxiliary regions
(13 subregions) had 100% matching pixels within tolerance, with worst-case
channel error 1/255 (limit 3/255, minimum fraction 99.5%). Native software
OpenGL used Mesa llvmpipe 22.3.6, LLVM 15.0.6; Electron 43.1.1 / Chromium
150.0.7871.114 used the requested SwiftShader WebGL2 backend. The complete
report, PNG and raw Web pixels are retained in
`build/reports/issue-786/local-final-web-parity/`.

| Artifact | SHA-256 |
| --- | --- |
| Native pixel bytes | `bec5393afcb4a8f924a62ef5aec6c119bf874e55b057027e80c8c5b32226caf5` |
| Web pixel bytes | `9595b9e232e20764744d1110f72bea2ffc452147e5d6ca151d55567f0ea5767f` |
| Web WASM | `78751eaed01a36be9b0a17bd9ff13481623d0db585948aec91074aece43ce45c` |
| Web JS | `2ecd957b124df58fa784ed7368c753f81ee385ed21706d866cfe8f311adaec2e` |

The authoring CLI and preparation helper hashes match the integrated
checkpoint above. The pinned #653 historical fixture's current-schema
conversion, static/active package export and motion package admission all
passed in `local-final-2d-preparation/`. The subsequent matched timing
comparison also passed (see below).

Both actual disabled Linux Debug player variants now pass their package
rejection witnesses. A stale shared vcpkg fingerprint correctly prevented
reconfiguration of the old Debug build, so a fresh binary directory was
used. The Model-disabled build initially failed under `-Werror` because the
Model pointer in Stage preparation was unused in that compile-time branch.
The one-line correction (`34b97e26a`, integrated as `4f7cc2892`) is confined
to the Model-disabled branch; enabled runtime behavior is unchanged. Both
variants reject their actual packages before boot, with exit code 2 and
an explicit `/package/required_features` diagnostic. Warnings-as-errors
remain enabled.

| Actual player configuration | Package | Result | Player SHA-256 |
| --- | --- | --- | --- |
| Model ON, Ozz OFF | Animated | PASS: missing `model-3d-ozz` | `ff37f584e997aa38df61c20f740677d53fbf597f69e290f0a1332a671f8828e1` |
| Model OFF, Ozz OFF | Static only | PASS: missing `model-3d` | `340708f4c5b0b7d2c26ae5dfcc1599e6d6749d7bfc1d96a69940a9d038ee8309` |

The Model-disabled player also boots and renders the Canvas-only and
primitive-3D packages successfully (five actual runtime frames each with
retained screenshots, exit 0), without Model feature requirements. Reports
are in `local-final-model-off-admit-canvas-only/` and
`local-final-model-off-admit-primitive-only/`.

The actual package hashes match the integrated checkpoint. Reports are in
`local-final-ozz-off-template/` and `local-final-model-off-template/`, with
build logs and configuration snapshots under `build/reports/issue-786/`.
The clean benchmark candidate is now `34b97e26a`, which differs from
`6c7e3184d` only in the compile-disabled branch above.

### Matched #653 2D performance gate — PASS

The clean candidate `34b97e26a4543afac27ea93d9bfd5ea7f7a0eed0` was
measured against historical revision
`c1c7a9667812106ca9ae496bea812ad50d6c01b7` on the same host (`cluster0`),
using GNU 12.2.0 Debug, devtools OFF, Model/Ozz ON, render counters enabled,
1280 × 720, fixed-step clock, no vsync, 300 frames and three repeats.
The unchanged comparator admitted all provenance, configuration and package
identities. The benchmark executable SHA-256 is
`eef37bef87536b6cc89d0f2f949dc65b48634a477bab055d605eb085ca76278c`.

The initial run failed static timing under concurrent compilation (p50
114.14 ms, p95 162.41 ms); active timing and all diagnostic counters passed.
Retain the original failed report and host observations in
`local-final-2d-baseline/` and `local-final-2d-host.log`. Only the failed
static clean timing profile was repeated, using the exact same executable,
package, configuration and original thresholds. The previously launched CLI
build process tree was temporarily suspended and resumed after measurement;
no unrelated build was interrupted. CPU idle was 87–96% immediately before
measurement and median 69% during the software-rendered benchmark. The
controlled report retains the three fresh static trials and the original
passing active, motion and diagnostic reports; it is not a wholly new run
of every profile.

| Timing metric | Historical (ms) | Candidate (ms) | Limit (ms) |
| --- | ---: | ---: | ---: |
| Static p50 | 59.01 | 55.41 | 61.96 |
| Static p95 | 93.05 | 90.19 | 102.36 |
| Active p50 | 59.50 | 55.48 | 62.48 |
| Active p95 | 94.05 | 89.71 | 103.45 |

Every workload retained zero depth allocations, at most one color
allocation and four spatial passes. Static unchanged structure/batch
rebuilds were zero; the motion fixture retained at least 63 merged quads.
The original comparator returned `passed: true` and `failures: []`.
The final evidence, raw samples, manifest, controlled host measurements
and rerun command are in `local-final-2d-static-controlled/` under
`build/reports/issue-786/`. Final `room-stage-gates.json` SHA-256:
`b3e4b2568e7034d6d19f8debde673ba2081d0b1867fec1917e80adb74bb5607f`.
No runtime performance code or acceptance threshold was changed.

## Final acceptance disposition — 2026-12-13

The maintainer accepted the 3DA specification and closed #786/#777 on the
recorded local evidence, with general CI confirmation excluded from closure.
No passing CI run or revision is asserted. The permanent fixture and tests
remain in the repository; the acceptance thresholds and test requirements
are not relaxed. In particular, development evidence is not relabeled as a
clean integrated rerun.

| Gate | Closure disposition |
| --- | --- |
| Permanent Model Reference fixture | Implemented; native structural, binding, scrub, import, package and negative witnesses pass at the integrated checkpoint. All 19 actual-player witnesses passed at the earlier development checkpoint. Integrated live-player rerun remains CI-owned. |
| Native/Web readback | PASS at `6c7e3184d`: all eight named and two auxiliary regions (13 subregions), 100% matching, max channel error 1/255. |
| Disabled player capabilities | PASS: actual Ozz-disabled and Model-disabled binaries reject unsupported packages before boot; actual Model-disabled Canvas and primitive-3D runtime admission passes. |
| Matched #653 performance | PASS at `34b97e26a` after controlled static timing rerun; all counters and thresholds pass. |
| Dependency admission and Android | Existing first-link admission and recorded Android Debug builds, size and runtime-only linkage evidence retained; complete integrated cross-target requalification is not asserted. |
| Feature Lab | PASS: ordinary regression 44/44 at the integrated checkpoint; applicability recorded. Optional spatial sweep failures retained separately. |
| Full CI-owned regression matrix | Not attested at closure. Local policy, formatting and Editor static checks passed; no complete clean Editor test suite or final native CTest pass is claimed. |
| ADR and roadmap | ADR 0013 accepted; 3DA accepted by maintainer with CI confirmation excluded from closure. |

The following is the retained CI verification handoff, not a list of remaining
implementation tasks for the closed specification. Any subsequent CI failure
should be handled on its merits under the ordinary regression workflow.

- Native/Editor WebGL2 readback parity passed at the clean integrated 3DA
  candidate `6c7e3184d`; see the targeted local checkpoint above.
  The native geometry/sampler identity and behind-Model hit witnesses remain
  subject to the full native CI certification.
- Repeat the passing Debug-only actual player observer/driver for live-ref,
  save-load, static-scrub oracle comparison, 30/60 Hz cadence, pause-clock,
  durable/disposable Controller samples and bounded spawn at 500/1200 ms.
  The driver now includes rollback, semantic-skip and recorded semantic
  replay schedules, and compares retained native scrub pixels against live
  projected draw matrices. Rollback traverses ordinary history seeded by a
  real Save/Load checkpoint at the requested phase, rather than introducing
  a synthetic arbitrary-tick history capture. All 19 witnesses passed before
  rebase; rerun against the clean integrated Debug player.
  Keep authoritative Stage transform and Camera equal across all legs.
- Recheck the passing mounted Stage import draw/lease and spawn-budget
  negative-diagnostics runtime witnesses on the integrated candidate.
- Recheck #778 cgltf host-only and #780 optional Ozz admission and mounted/packaged
  integration, exact configuration and link/binary closure. Both actual
  disabled-template rejection checks now pass (targeted checkpoint above).
  Development package/bootstrap mixed-source, Canvas and primitive-3D
  closure also pass; prior first-link evidence is not yet requalified.
- Run full native CTest, editor check/test, web-debug and cxx-policy, and
  repository schema/module/CLI link-closure gates. Android Debug Gradle/native
  builds passed with Ozz both enabled and disabled at the integrated revision
  `e22e0a6ac3f2b5143b42e6c510c6c9b6c4a27b1b` on `dev-nt`. The Android
  compiler-policy audit and runtime-only link closure also passed. The packaged
  native library grew by 171,504 bytes. See the [first-link admission record](../../archive/reports/CXX_RUNTIME_DEPENDENCY_EVIDENCE.md#ozz-first-link-admission-780)
  for configurations, measurements and APK identities. Physical-device playback
  was not tested.
- The matched #653 performance gate passed; see the controlled timing evidence
  above. No additional local performance measurement remains for this 3DA
  candidate.
- The ordinary Feature Lab regression and applicability review passed at the
  integrated checkpoint. Preserve the optional spatial sweep findings separately;
  do not claim that the sweep passed. The failed verbs-and-offers checks are
  retained in `feature-lab-test-pinned.json` and `feature-lab-ozz-off-*.json`.
- The ledger publishes the exact available candidate revisions, hashes,
  configurations and results above. The maintainer authorized ADR 0013 and
  roadmap acceptance without recording a passing CI revision.

## V3 deferrals

Broad physical Desktop/Web/Android GPU driver matrices (including physical
Android GPU pixel parity), multi-device soak and release package distribution
verification remain V3 release qualification. The V2 checks above are not
deferred to V3.
