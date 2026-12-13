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

| Gate | Development result |
| --- | --- |
| Static material witness | Native 1280×720 French-locale software OpenGL (Mesa llvmpipe) readback: all eight named regions and both auxiliary subtree regions met the semantic checks, 100% in all 13 subregions. Web comparison not run. |
| Articulated rigid | Native validation plus unique-index reorder, swapped duplicate ordinal rejection, and unchanged binding-key rename/reparent repair passed. Authored clips, overrides, Motion Track, Controller and tracked region present. Six-axis live runtime comparisons not yet implemented. |
| Stage import | Native dry-run/commit equality, A+B/C/D and descendant-only ownership, camera conversion and warnings, rejection of split clip and overwrite passed. Animated drawing and zero double-applied translation still require a runtime witness. |
| Negative diagnostics | Native truncated glTF, unsupported skin/morph/Draco/lines, ambient tracked-ancestry and excluded clip rejection passed. Prepared Model/Ozz corruption, valid over-budget and spawn/lease preservation, feature-disabled template and remaining promotion cases still require integrated checks. |
| Authoring/schema | Native validation, record/manifest schema checks, authoring graph metadata check (9995 fields), Python oracle unit tests (3), JavaScript syntax check and editor typecheck passed. |
| Animated package | Attempted; rejected with `model.evaluator_unavailable` because the authoring-release build has Ozz disabled. Repeat with the feature enabled. |
| Full Editor check/test | `pnpm -C editor run check` failed on pre-existing #607 JSX control-coverage drift in Model Asset, Model Playback, Scene/Dialogue, Stage and Motion Track editors. Full test suite not run. |

The native readback report produced by
`tests/native_cli/model_reference_wasm.py --native-only` records the exact
fixture file hashes, CLI hash, source revision, renderer and region results.
Its `scope` is `native-only`, `nativeSemanticPassed` is true, and `passed`
remains false: it cannot be used as a native/Web parity report.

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
  integration, exact configuration, mixed-source closure, disabled templates,
  2D and primitive-3D absence of both Model feature requirements and link/binary
  closure. Prior first-link evidence is not yet requalified.
- Run full native CTest, editor check/test, web-debug and cxx-policy, Android
  debug Gradle/native build and repository schema/module/CLI link-closure gates.
- Run the historical #653 clean baseline and clean matched candidate as defined
  in [spatial-2d-baseline.md](spatial-2d-baseline.md), retaining
  `room-stage-gates.json` and requiring p50 <=+5%, p95 <=+10% and zero counter
  regressions.
- Feature Lab: explicit applicability is pending audit; the dedicated Model
  Reference Project is not a substitute for the Feature Lab regression.
- Publish exact clean candidate revisions, hashes, build configurations and
  results before accepting ADR 0013 or marking the roadmap certified.

## V3 deferrals

Broad physical Desktop/Web/Android GPU driver matrices (including physical
Android GPU pixel parity), multi-device soak and release package distribution
verification remain V3 release qualification. The V2 checks above are not
deferred to V3.
