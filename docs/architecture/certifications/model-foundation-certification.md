# Model Foundation V2 certification (#786)

**Status: incomplete — not a certification pass.** The permanent four-witness
fixture and development runtime witnesses pass. The clean integrated candidate
and remaining V2 gates are outstanding. Do not promote ADR 0013 or close
#777/#786 on this evidence.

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

## Remaining V2 acceptance

- Repeat the passing Linux native and independent Editor WebGL2/WASM comparator
  on the clean final candidate with all eight regions at <=3/255 per channel
  and >=99.5% matching pixels.
  Recheck the development-proven shared geometry and sampler identity and
  behind-Model hit behavior, not just matching visible color.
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
  integration, exact configuration, actual disabled templates and link/binary
  closure. Development package/bootstrap mixed-source, Canvas and primitive-3D
  closure now pass; prior first-link evidence is not yet requalified.
- Run full native CTest, editor check/test, web-debug and cxx-policy, and
  repository schema/module/CLI link-closure gates. Android Debug Gradle/native
  builds passed with Ozz both enabled and disabled at the integrated revision
  `e22e0a6ac3f2b5143b42e6c510c6c9b6c4a27b1b` on `dev-nt`. The Android
  compiler-policy audit and runtime-only link closure also passed. The packaged
  native library grew by 171,504 bytes. See the [first-link admission record](../CXX_RUNTIME_DEPENDENCY_POLICY.md#ozz-first-link-admission-780)
  for configurations, measurements and APK identities. Physical-device playback
  was not tested.
- Reuse the exact historical #653 same-host report at
  `build/reports/spatial-phase5a/w5-historical-matched` (revision
  `c1c7a9667812106ca9ae496bea812ad50d6c01b7`, 300 frames, three repeats)
  if the comparator admits its configuration, and run the clean matched candidate as defined
  in [spatial-2d-baseline.md](spatial-2d-baseline.md), retaining
  `room-stage-gates.json` and requiring p50 <=+5%, p95 <=+10% and zero counter
  regressions.
- Feature Lab: this checkpoint adds certification-only automation, not runtime
  behavior, so no new Feature Lab example is required for these changes. The
  Model Foundation specification-wide applicability review and Feature Lab
  regression remain open; Model Reference is not a substitute. The failed
  verbs-and-offers checks are retained in `feature-lab-test-pinned.json` and
  `feature-lab-ozz-off-*.json` under `build/reports/issue-786/`.
- Publish exact clean candidate revisions, hashes, build configurations and
  results before accepting ADR 0013 or marking the roadmap certified.

## V3 deferrals

Broad physical Desktop/Web/Android GPU driver matrices (including physical
Android GPU pixel parity), multi-device soak and release package distribution
verification remain V3 release qualification. The V2 checks above are not
deferred to V3.
