# Model Foundation V2 certification (#786)

**Status: incomplete — not a certification pass.** The four-witness fixture is
under construction. Do not promote ADR 0013 or close #777/#786 on this evidence.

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

| Gate | Development result |
| --- | --- |
| Static material witness | Native 1280×720 French-locale software OpenGL (Mesa llvmpipe) readback: all eight named regions and both auxiliary subtree regions met the semantic checks, 100% in all 13 subregions. Focused native transport preparation passed. Exploratory Web run with the older local Web build rejected the newer `activeNodeCount` field; fresh matching Web build required. No parity result. |
| Articulated rigid | Native validation plus unique-index reorder, swapped duplicate ordinal rejection, and unchanged binding-key rename/reparent repair passed. Ozz-enabled native static scrub passed at 0, 500, 1200 and 2000 ms and a repeated 500 ms sample, with independent projected centroid, extent and area checks for disjoint Door translation/rotation, bound Marker Motion Track, Lever override and ambient Dial loop. Authored Controller and tracked region present. Comparison against live-ref and other live runtime axes remains outstanding. |
| Stage import | Native dry-run/commit equality, A+B/C/D and descendant-only ownership, camera conversion and warnings, rejection of split clip and overwrite passed. Animated drawing and zero double-applied translation still require a runtime witness. |
| Negative diagnostics | Native truncated glTF, unsupported skin/morph/Draco/lines, valid 513-node scene budget rejection, ambient tracked-ancestry and excluded clip rejection passed. The actual exported Prepared Model rejects a truncated artifact and outer-framed corrupt Ozz clip. Actual package bootstrap with either required Model feature removed rejects at `/package/required_features`. Spawn/lease preservation, actual feature-disabled player binaries and remaining promotion cases still require integrated checks. |
| Authoring/schema | Native validation, record/manifest schema checks, authoring graph metadata check (9995 fields), Python oracle unit tests (3), JavaScript syntax check and editor typecheck passed. |
| Animated package and feature closure | Ozz-off export correctly rejected with `model.evaluator_unavailable`. Ozz-on export passed with explicit acknowledgement of expected development localization fallback warnings. Five actual packages (animated, static-only, static root of animated Asset, primitive-only, Canvas-only) passed their expected Model feature closure and player bootstrap verification. 2D/primitive-only packages contain no Prepared Model geometry. Mounted player and actual disabled-binary checks remain open. |
| Full Editor check/test | `pnpm -C editor run check` failed on pre-existing #607 JSX control-coverage drift in Model Asset, Model Playback, Scene/Dialogue, Stage and Motion Track editors. Full test suite not run. |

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

- Execute the Linux native and independent Editor WebGL2/WASM comparator with
  all eight regions at <=3/255 per channel and >=99.5% matching pixels.
  Prove shared geometry and sampler identity as well as behind-Model hit
  behavior, not just matching visible color.
- Implement the live-ref / save-load / rollback / static-scrub / semantic-skip /
  replay-cadence / pause-clock articulated comparisons at 500 and 1200 ms,
  with equal authoritative Stage transform and Camera. Prove durable commit
  and disposable pose isolation, bounded spawn atomicity and tracked hit geometry.
- Complete the remaining Stage import and negative-diagnostics runtime witnesses.
- Recheck #778 cgltf host-only and #780 optional Ozz admission and mounted/packaged
  integration, exact configuration, actual disabled templates and link/binary
  closure. Development package/bootstrap mixed-source, Canvas and primitive-3D
  closure now pass; prior first-link evidence is not yet requalified.
- Run full native CTest, editor check/test, web-debug and cxx-policy, Android
  debug Gradle/native build and repository schema/module/CLI link-closure gates.
- Run the historical #653 clean baseline and clean matched candidate as defined
  in [spatial-2d-baseline.md](spatial-2d-baseline.md), retaining
  `room-stage-gates.json` and requiring p50 <=+5%, p95 <=+10% and zero counter
  regressions.
- Feature Lab: this checkpoint adds certification-only automation, not runtime
  behavior, so no new Feature Lab example is required for these changes. The
  Model Foundation specification-wide applicability review and Feature Lab
  regression remain open; Model Reference is not a substitute.
- Publish exact clean candidate revisions, hashes, build configurations and
  results before accepting ADR 0013 or marking the roadmap certified.

## V3 deferrals

Broad physical Desktop/Web/Android GPU driver matrices (including physical
Android GPU pixel parity), multi-device soak and release package distribution
verification remain V3 release qualification. The V2 checks above are not
deferred to V3.
