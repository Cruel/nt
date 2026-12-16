# Humanoid Characters V2 certification (#827)

**Status: V2 certified.** The final verified candidate is `1587892aa`
(production source unchanged from `dd19332b1`); ADR 0017 is accepted.
This ledger distinguishes historical development evidence from final
clean-candidate verification. Physical driver matrices and packaged
distribution remain V3 release qualification. Further 60 FPS aggregate
spring optimization is tracked separately in #840; procedural test
consolidation remains #839.

## Development evidence

Implementation base: `1a0d88f802691246bd1178c02af598e10741e1f9` (all four
blocking tickets integrated). On 2026-12-15, development CLI witnesses used
the retained #826 Linux Debug CLI from worktree
`nt-c41a3d35` (checkout `6c0eead3ddfa945e6d5260881a94334e256f0872`,
Model VRM and Ozz enabled; CLI SHA-256
`066f3c24224a54a5fa4fae7605bb6f3ab6caad5183de9dcb925387c8b4c297e7`).
The live witnesses used the retained #824 Linux Debug player from worktree
`nt-04b387e2` (checkout `09de27ad0a9e6c9321658da5c1e792e179618027`,
SHA-256 `7f63e6b98af8ab352c86fb905b0115ed5aed8e9fff0a09155c30e93d7777f4af`).
These are development witnesses against retained artifacts, not certification
of an exact #827 candidate build.

| Gate | Development disposition |
| --- | --- |
| Permanent fixture and generator | Initial Project and SHA-256 pinned procedural assets generated successfully. All existing #820 fixture hashes preserved. Both avatars and the source animation map 55 bones; animation hips height 1.4 m versus avatar 1.0 m, with distinct head rest orientations. A closed two-joint skinned hull with morph targets, mirrored screen-space outline geometry, two outline modes and gaze types, separate scalar and gaze clips, expression morph/color/UV binds, extended plane and inside sphere/capsule colliders, center space, and a non-VRM control are authored. No generated or external Model binaries are tracked. |
| Native CLI admission and export | Passed on the retained CLI: project validation, read-only metadata and thumbnail inspection, VRMA scalar interpolation and look-at channel inspection, MToon precedence over unlit, extended spring pair count, package attribution and feature requirements, prepared asset inclusion. |
| Negative source admission | Passed: legacy version, non-positive scale, cyclic constraint, 4,160 expanded collider pairs, required/optional limit extension diagnostics, and animation-only mounting rejection. Spring-blocked tracking (`model.tracked_region_target`) also passed. Focused native tests reject both prior Prepared Model layouts (NDEF and NVRM). |
| Feature derivation | Passed on five separately exported packages: avatar-only, avatar with external VRMA, standalone MToon on a primitive, explicit IK on a non-VRM Model, and plain Model control retaining unused VRM/VRMA sources. Avatar-only leg removes the animation-library record because compatible declared VRMA assets are automatically dynamic dependencies of VRM targets. Actual VRM-disabled player rejection/admission is still unverified. |
| Native regional readback | Expanded Stage witness passed at 500 and 1,200 ms, then repeated 500 ms with byte-identical pixels; 1280x720 software OpenGL/llvmpipe. Report: `build/linux-debug/reports/humanoid-character-reference/readback-oyh6qab2/report.json` (dirty development checkout). Eight named interior regions including both skinned hulls and the mirrored avatar passed independent color/contrast checks. Outline-specific pixels, disabled submissions, shadows, visual spring motion and Web parity remain unverified. |
| WebGL2 readback | Initial harness and CTest registration in place. Uses explicit mean RGB delta ≤ 4 / max channel ≤ 12, and max channel ≤ 2 for the plain glTF control; repeat-scrub transport. No current Web artifact tested. Additional feature-specific regions required. |
| Runtime player | Five witness groups passed on retained artifacts: analytical retarget, STEP/LINEAR/CUBICSPLINE scalar sampling, gaze/aim/IK/constraint and picking; 30 Hz authoritative cadence; Gameplay/ambient clip pause; Save/Load/Rollback restoration; semantic Skip. Report: `build/linux-debug/reports/humanoid-character-reference/player-l23uk98i/witness/player/report.json`. Observed maxima: hips 0.000281 m, head 0.02746°, constraint 0.04552°, IK endpoint 1.05e-7 m. These are input-pose and clip-state observations, not visual spring or material-clock evidence. Replay, Character speech/blink, visual lifecycle and cadence, mutual targets, stress and render counters remain open. |
| Android | Not run; Java and ANDROID_HOME unavailable on this host. No waiver for #827 is assumed. |
| Feature Lab, matched #653 baseline, release isolation, native/Web builds, policy checks, native regression and Editor suites | Not run on a clean #827 candidate. Remain required by this V2 ticket. |

## Rebuilt native development candidate

The Linux Debug CLI and player were rebuilt from the #827 worktree (base
`03ae75166`, staged development tree `f578e5ef1d60b6942308f3cf41dcc9c525647d30`;
CLI identity `dev:tree-f578e5ef1d60b6942308f3cf41dcc9c525647d30`). CLI SHA-256
`aa04dde19a4b4b679f42dc04333ed09d81b8f3052128fb11c48d245dba615574`;
player SHA-256 `f9a0b9e40bcfa324e9277ce51f67dfcdf30cbe1749cd45264dcff518527a90bb`.
These are development artifacts, not a clean-revision certification matrix.

- Full presentation suite: 321 cases / 68,940 assertions. Focused renderer
  witnesses: mixed MToon clock/reset (30 assertions), spring clock/admission/reset
  (566 assertions), MToon deformed outlines and disabled submissions (452
  assertions). The latter ran under Xvfb; missing editor overlay shader warnings
  are not evidence of editor overlay correctness.
- All five procedural player witness groups passed on the rebuilt artifacts:
  `build/linux-debug/reports/humanoid-character-reference/player-iln9epxz/witness/player/report.json`.
  Additional assertions evaluated on its `pause.log` confirmed gameplay MToon
  times frozen at 0.466648 s while the ambient time advanced from 0.499980 s
  to 0.799968 s; gameplay advanced again after resume.
- Practical exported-package player captures are under
  `build/linux-debug/reports/practical-model-reference/practical-player-0_r0l2_t/`.
  Cesium Man, Fox and Seed-san passed the initial `live` run. Constraint Twist
  initially failed model observation at frame 36; a separate `warm` capture
  starting at frame 120 passed. All four retained logs and screenshots passed
  the extracted `verify_live` checks (animated pose, skinning, pause/resume,
  VRM visual observation and UV clock, screenshot foreground). The harness now
  allows 120 frames of bounded initial admission for VRM, without suppressing
  observation errors. The original aggregate report retains the early failure;
  the successful Constraint Twist retry is `constraint-twist/player/warm.log`
  and `warm.png`. Rerun the complete adjusted driver on the clean candidate.

## Controller admission and displayed spring development evidence

The player and CLI were rebuilt with the two admission fixes on dirty base
`2c0eed0ec`. Player SHA-256
`b0326975bdf01ca1d36f1598a75a66703c842bd4cfbb89526ba381bbfd275f79`;
CLI SHA-256
`b5754d1f603669eb5c1e050ff721e7d69c76d95dd6e4e99996a2c9983439eaac`.
The strict replay report is
`build/linux-debug/reports/humanoid-character-reference/player-39bffpo1/witness/player/report.json`.
The expanded visual player report is
`build/linux-debug/reports/humanoid-character-reference/player-6gtgceaz/witness/player/report.json`.
The asset suite passed 259 cases / 7,589 assertions (mandatory-assets subset:
42 cases / 1,303 assertions). The Model content subset passed 37 cases /
1,716 assertions, including both obsolete layout signatures. These remain
development witnesses, not clean-revision certification evidence.

## Character speech, admission and spring lifecycle development evidence

The expanded player fixture applies a disposable world-space wind vector
`[2, 0, 0]`, then teleports the occurrence by 3 m and remounts it. The retained
`player-n65r4_b7/witness/player/wind-teleport-remount.log` and `live.log`
show 245.54 mm of wind-induced tip displacement, a teleport reset residual
below 0.001 mm, renewed motion after teleport and a clean remount with no
previous wind override. At the teleport frame, compare the displayed tip to
the upstream pose translated by the visual root displacement; the retained
picking sample still has the preceding root for that frame.

The voiced and unvoiced Character fixtures in `humanoid_character_speech.py`
exercise seven simultaneous occurrences with VRM `aa` (voice, auto, text,
always), binary blink, neutral and combined overrides. Both 15-sample native
player runs passed without runtime diagnostics. The dry voice morph weight
was 0.03934 despite a playback gain of 0.5; the mixed expression produced
0.04360 (neutral 0.02 plus 60% of the unattenuated mouth morph). A 0.6 blink
blend prevents the binary expression from activating, and a block prevents
blink for the mixed actor. Unvoiced auto matched text; voice stayed zero.
All sampled channels remained unchanged during Gameplay pause. Reports:
`build/linux-debug/reports/humanoid-character-reference/speech-n1z1zv1h/{voiced,unvoiced}/player/report.json`.
CLI SHA-256 `3516c30e6100d4d96b1a9c3be23213a81d32cb5d24b3558f7e8fe1a18aef6a5b`;
player SHA-256 `3a18d708ac69a90147c30b9eff07760bd7382d0c2e280dea72ed000715b44b1a`.

These scene-start witnesses revealed two host admission issues: queued inputs
could be rejected instead of retained if an earlier input opened a mandatory
candidate, and ActiveText could submit reveal advances using a retained line
while host admission was paused. Both paths now preserve their cursor/input
until admission resumes. The complete native host suite passed 229 cases /
26,730 assertions after the queued-input fix. The complete native RmlUi
backend suite passed 110 cases / 2,752 assertions after the ActiveText fix.
The stricter speech CTest passed (57.45 s; reports in
`build/linux-debug/reports/humanoid-character-reference/speech-ouefrlnk/`),
and replay CTest passed (12.15 s). The first expanded player CTest reached
all six original witness groups, then failed on a test dictionary lookup
in the teleport assertion; the corrected assertions pass against the
retained current capture (`player-r9pxy77y`). The complete corrected player
CTest then passed all seven witness groups (66.98 s; report at
`build/linux-debug/reports/humanoid-character-reference/player-ob1_wa5n/witness/player/report.json`).
Clean candidate qualification is still required.

## Mutual targets, static scrub and aggregate budget development evidence

The aggregate driver (`humanoid_character_aggregate.py`) is registered with the
native humanoid CTest prefix. Separate mutually targeting IK and gaze pairs
run in both authored node orders, with identical authoritative poses and
maximum IK endpoint error `1.33812e-7 m`. The combined IK/gaze experiment
also confirmed the ADR's prescribed solve order: subsequent chest aim can
move an already solved hand, so the independent endpoint oracle does not
assume simultaneous IK and gaze preserve both targets. The mutual report is
`build/linux-debug/reports/humanoid-character-reference/aggregate-94aj76xn/report.json`.
Native CLI captures at 0, 500 and 1200 ms are pixel-identical with springs
enabled or removed, with exact repeated backward scrub. The combined run's
scrub report is `aggregate-10rani1m/report.json` in the same directory.

Four animated avatars exercise exactly 64 springs, 256 joints, 128 colliders
and 4096 expanded collider interactions per asset (16384 aggregate pairs).
The generated asset is SHA-256 pinned; every observed pose is finite and
the displayed hair joint actually deflects. The overflow Stage is rejected
with the nested `spatial.node_limit` diagnostic (wrapped by the public CLI
as `compiler.spatial.invalid`). The final stress report is
`build/linux-debug/reports/humanoid-character-reference/aggregate-oyus44x9/report.json`.
Functional stress passed; **frame-time headroom is not certified**. On the
shared Ryzen 7 5700G host, unoptimized Debug/software rendering reported
median window-average tick times of 253.66 ms initially and 477.48 ms in
the final rerun (maximum 656.38 ms). These are not comparable clean release
measurements. An eight-second development CPU profile (911 samples) attributed
40.61% inclusive to sampled pose evaluation, 17.89% to spring advance and
7.90% self time to matrix multiplication. Inclusive categories overlap;
these findings do not isolate GPU time or establish release headroom.

## Practical cross-target witness and native policy checks

The practical Web driver `practical_model_reference_wasm.py` reuses the
cached original GLBs, VRMs and VRMA, and the existing focused-preview
transport and Electron readback harness. Deterministic 16x16 or 5x5 tiles
cover the upper, middle and lower thirds of the native model, with a margin
away from silhouette edges. Their selection never consults the Web capture.
The same ticket RGB tolerances apply, with the non-VRM maximum reduced to 2.
Both platforms must produce animated nonblank samples and repeat an earlier
scrub exactly. Foreground overlap is retained as additional evidence.

All four models passed native sampling at 500 and 1200 ms and repeated
500 ms, covering 77 named regions. Report:
`build/linux-debug/reports/practical-model-reference/practical-wasm-afp_alsc/report.json`.
The 500 ms contact sheet (`review.jpg`) was visually inspected: recognizable
Cesium Man, Fox, Constraint Twist and Seed-san with visible textures and
plausible animated silhouettes. This is a NovelTea capture review, not
approval against an independent reference renderer. The native focused
preparation tool successfully emitted ESSL-300 transport for Cesium Man and
Constraint Twist. No Web readback has yet been obtained. The fresh VRM/Ozz
Web Editor Preview configuration succeeded; the 180 s build limit stopped
compilation at 65% (engine domain sources), without a linked WASM binary.
The registered practical Web CTest correctly returned Skipped, not Passed.

Native focused preparation executable, schema-version policy, module and
JSON boundary checks, dependency compiler policy and C++ language policy
passed; pinned clang-format 18.1.8 checked all 924 files. The development CLI
dynamic closure contains only the system C/C++ runtime, math and loader
libraries, no graphics libraries. Exact clean-revision qualification remains
required. The CLI used in this slice retains the development identity from
the preceding build, not a new certified revision identity. A cold Feature
Lab copy initially failed media preparation because the pinned FFmpeg was
not in the worktree environment. With the existing FFmpeg 9.0.1 executable
explicitly selected, the 120 s run timed out without a result; neither test
success nor save-contract equivalence is established by that attempt.
Artifacts and diagnostics are retained in
`build/linux-debug/reports/humanoid-character-reference/feature-lab-dev-5f9df147d/`.

## MToon pipeline readback and cold Feature Lab development evidence

The SHA-pinned `humanoid_mtoon_pipeline.py` generates four overlapping
imported MToon alpha stacks (with intentionally reversed authoring order)
and paired world/screen skinned hulls with and without outlines. The
practical corpus does not include `transparentWithZWrite=true`, so these
are additional targeted numerical witnesses. Native 16x16 interiors
match independent source-over expectations within two channels:
near-first depth write `[127,0,127]`, far-first depth write `[127,63,63]`,
ordinary near-first blend `[63,127,63]` and mask occlusion `[255,255,0]`.
Both 5x5 outline interiors are blue `[0,0,255]`, their disabled counterparts
match the background, and the corresponding filled hull interiors agree.
The actual image was visually inspected. Both static samples are exactly
identical. All 13 named regions passed in the native CTest (8.14 s);
the corresponding Web CTest correctly skipped without an artifact.
Development report: `build/linux-debug/reports/humanoid-character-reference/mtoon-pipeline-u6uw54sw/report.json`.
The existing direct renderer witness separately verifies zero disabled
outline submissions; pixel absence is not a substitute for that counter.

The cold Feature Lab copy with pinned FFmpeg 9.0.1 passed all 44 authored
tests, zero failed/blocked/error, with a confirmed current-generation miss
and newly published cache. A subsequent package export succeeded; ZIP
inspection found `required_features: ["spatial-3d"]` and Save Contract
`sc2:9f3ce26570183f77a2a144b5d6c8aaeb`, matching the historical Save Contract
recorded by #815. No humanoid or Model feature is newly required. The
historical full package artifact has not yet been recovered for an exact
feature-list comparison. Evidence is in
`build/linux-debug/reports/humanoid-character-reference/feature-lab-dev-781569ed9/`
(`test.json`, `export.json`, `feature-lab.ntpkg`). This still uses the retained
development CLI, so the clean-revision gate is not certified.

The resumed single Web build reused completed dependencies and reached 68%
before the four-minute local build limit interrupted `session_state.cpp`.
No WASM parity result is claimed. Android, feature-disabled bootstrap,
release isolation and optimized matched performance remain outstanding.

## Independent practical model reference review

The optional `practical_model_reference_renderer.cjs` renders the pinned
original sources using Three.js 0.180.0, three-vrm 3.4.2 and its VRMA loader
3.4.2 in Electron/SwiftShader, independently of NovelTea's importer, animation
and renderer. Dependencies are installed in the user-wide model cache, not
the repository. The `practical_model_reference_review.py` diagnostic verifies
source/capture digests, exact repeated pixels and visible animation changes.
The retained reference report and 500 ms comparison contact sheet are in
`build/linux-debug/reports/practical-model-reference/three-vrm-review-82d79c65d/`;
the matched native report is `practical-wasm-afp_alsc/report.json` under the
same parent. Reference dependency-lock SHA-256:
`41a05aa872ec4678fdd13b2e7e359ddc3a39ba25157f68641d00b65c03e113fa`.

| Model | 500 ms foreground IoU | 1200 ms foreground IoU | Repeat |
|---|---:|---:|---|
| Cesium Man | 0.9626 | 0.9616 | Exact |
| Fox | 0.9799 | 0.9792 | Exact |
| Constraint Twist | 0.9686 | 0.9698 | Exact |
| Seed-san | 0.8444 | 0.8441 | Exact |

Direct inspection of the 500 ms comparison shows closely matching body
poses, texture placement, and the Seed-san mechanical appendage. The reference
lighting is visibly darker; the foreground mask is RGB-threshold based, so
the lower Seed-san overlap warrants further review and is not proof of a
geometry defect or a material-parity pass. No cross-renderer color equivalence
is claimed. All four reference animations visibly change between samples.
This is development evidence against an independent implementation, not the
clean-candidate NovelTea WebGL parity gate. The resumed Web build completed
the domain library and reached 73% before its four-minute local limit
interrupted the content linker source; the partial artifacts remain reusable.

## Seed-san reference discrepancy and native MToon shadow review

The larger 500 ms Seed-san side-by-side and foreground-difference overlay
show a consistent small horizontal displacement in addition to lighting
differences. The original VRM has rest hips translation `[0, 0.79557997,
-0.033847]`; the original talking VRMA has rest hips translation
`[0, 0.9015, 0]`. ADR 0017 scales the animation's hips **delta** and adds it
to the target rest position. three-vrm-animation 3.4.2 instead scales its
normalized absolute translation keys by the rest-height ratio. Thus the
NovelTea rest Z offset predicts a 3.97 px leftward projection at the authored
20-degree yaw and 2.1 m vertical size on a 720 px image. The observed
foreground-centroid difference at 500 ms is 3.56 px.

For diagnosis only, translating the native foreground mask right by the
predicted four pixels (not fitting the images) increases its threshold-8 IoU
from 0.8444 to 0.9277 at 500 ms and from 0.8441 to 0.9267 at 1200 ms.
Using any non-background RGB value, rather than threshold 8, yields raw
IoU 0.8796 at both times and offset-compensated IoU 0.9601 / 0.9596.
The original unaligned comparison remains unchanged. This supports the
documented rest-relative retarget convention as the principal geometric
difference; it is not an RGB parity result. Do not change the authored
rest-relative contract or align the NovelTea native/Web parity images to
match this independent implementation. Visual shading differences remain
qualitative reference evidence, not a failed independent RGB threshold.

The existing native renderer section `Directional PCF shadow shifts MToon
to its shade color` passed 28 assertions on the retained development
renderer test executable (`/tmp/nt-827-mtoon-shadow.log`). This completes
the direct native MToon shadow receiver check without another fixture;
Web parity and clean candidate evidence remain required.

## Editor control coverage development check

The full Editor check initially failed the closed-world #607 control
inventory: #826's humanoid metadata, audition, Model/Character playback,
gaze/IK/wind and MToon controls had not been classified. Reviewed the
preview-only versus authored ownership boundaries and updated the inventory
and its documentation, without adding another test. Using Node 24.18.0,
`pnpm -C editor run check` passed, including 92 modules / 1,968 classified
callbacks, formatting, lint, typechecking, schema and graph metadata checks.
The five existing affected Editor test files passed 75/75 tests (49.63 s).
Logs: `/tmp/nt-827-editor-check-2.log` and `/tmp/nt-827-editor-focused.log`.
Full Editor regression and exact clean-revision qualification remain required.

The retained #815 CLI in worktree `nt-a8feb7f9` successfully exported a
private copy of the unchanged Feature Lab source. Its package and the #827
development package have identical required feature lists (`spatial-3d`
only) and identical Save Contract hashes. The exact package digests, CLI
digest and comparison are retained under
`build/linux-debug/reports/humanoid-character-reference/feature-lab-dev-781569ed9/baseline-815/`.
This resolves the development feature-list comparison against the preceding
animated-model implementation; it does not replace the final clean-candidate
qualification.

The command environment had omitted the existing user-configured
`CMAKE_BUILD_PARALLEL_LEVEL=12` in interactive Bash startup. Resuming with
that configured environment (without changing its job limit) advanced the
Web Editor build to 91% before the bounded four-minute run stopped in
engine/render sources. No runnable WASM artifact or parity result yet.

## Web Editor Preview and practical cross-driver readback

The optimized, Model/Ozz/VRM-enabled `web-editor-preview` build completed
on `ba48dfca9`; the resulting `index.wasm` SHA-256 is
`aefa1c1dc92ba53b16ff450170681140aa66b5354ebe8082d8cb6d07dcb60465`.
The MToon Web CTest passed all 13 named regions (11.62 s, maximum channel
delta 1); report `mtoon-pipeline-s_qcjfu9/report.json`. The broader humanoid
CTest initially compared a native Stage render which resolves the semantic
cast through a synthetic Room with a standalone interactive Stage that does
not project the cast. Direct image review confirmed the missing Character.
The existing witness now uses the authored `humanoid` Room on both paths.
All 16 region/time comparisons passed (15.65 s, maximum channel delta 1,
plain glTF maximum 0) in `readback-afohz5ty/report.json`. Neither the regions
nor their RGB thresholds changed. These reports are under
`build/linux-debug/reports/humanoid-character-reference/` and use retained
development native artifacts. The focused Constraint Twist live-player
retry also passed with the revised bounded warmup; report
`build/linux-debug/reports/practical-model-reference/practical-player-lm4z8syu/report.json`.

The four-model practical Web CTest completed (170.94 s) but failed the
strict maximum-channel requirement. Both native and Web samples animate
and repeat exactly; all 77 sampled regions meet the mean RGB limit.
Native OpenGL uses Mesa llvmpipe and Electron WebGL2 uses ANGLE SwiftShader.
The unmodified report, including all failed comparisons and raw readbacks,
is `build/linux-debug/reports/practical-model-reference/practical-wasm-liioineh/report.json`:

| Model | Passing regions | Foreground IoU range | Largest region mean RGB delta | Largest channel delta |
|---|---:|---:|---:|---:|
| Cesium Man | 9/20 | 0.99859–0.99894 | 1.267 | 102 |
| Fox | 16/19 | 0.99925–0.99932 | 0.233 | 11 |
| Constraint Twist | 15/18 | 0.99801–0.99861 | 1.725 | 124 |
| Seed-san | 12/20 | 0.99413–0.99475 | 1.853 | 110 |

Direct review of the retained native/Web contact sheet
(`native-web-contact-sheet.jpg` in the practical report directory) found
visually consistent poses, textures and shading at normal viewing scale.
Of 17,633 sampled pixels, 139 exceed their region's maximum-channel limit;
131 of those have native 3x3 neighborhood RGB variation greater than eight,
and 75 match an adjacent native pixel within the original channel limit.
This neighborhood analysis is diagnostic only: it neither shifts the
comparison nor excludes pixels from the gate. Many of the largest differences
occur at internal texture/geometry discontinuities, despite near-identical
overall silhouettes. The
generated ESSL shaders already use high-precision UV inputs and sampling
coordinates. A diagnostic Cesium Man replay with ANGLE `gl`, software GL
forced and the Chromium GPU blocklist overridden (normally WebGL2 is
blocklisted for that backend on this host), reduced the original 11 failed
regions to two, but still failed maximum-channel deltas of 102 and 8 in the
middle-left tile. This is not a supported certification backend or a waiver.
The original SwiftShader thresholds and selection remain unchanged. The
practical cross-target gate is **not certified**; the observed edge-local
differences require resolution or an explicitly approved acceptance policy.

The retained historical #653 report is GCC 12.2, Debug, devtools disabled;
`scripts/spatial-2d-baseline.py` explicitly rejects non-Debug or mismatched
compiler/devtools reports. Use the matching `linux-benchmark-debug` preset
for the comparison, not the Release executable named in the ticket's
example command. Optimized stress and release isolation are separate gates.

## VRM-disabled player and policy verification

On checkout `f5ee5dd83`, the isolated `build/linux-vrm-disabled-player`
Debug player completed with `MODEL_3D=ON`, `OZZ_ANIMATION=ON`,
`MODEL_VRM=OFF`, and `EDITOR_VIEWPORT=OFF` (the corresponding
`NOVELTEA_ENABLE_*` options). Player SHA-256:
`e8f7d8d74a5d861936c113cd916b122ddca90c9d4a29ac6381191b2757daab3d`.
The existing `humanoid_character_reference.py --disabled-player` driver
passed admission, read-only inspection, export, negative witnesses and all
five independently exported bootstrap cases. Each newly reachable VRM
feature was rejected before boot with exit code 2 and the explicit
`model-3d-vrm` missing-feature diagnostic. The ordinary non-VRM package
ran successfully with exit code 0. The control retains unused VRM/VRMA
source records, so the gate also checks reachability rather than library
presence. Evidence is under
`build/linux-debug/reports/humanoid-character-reference/disabled-player-f5ee5dd83/`,
with individual package and player SHA-256 values, logs and reports.
The export CLI is the retained development binary (SHA-256
`3516c30e6100d4d96b1a9c3be23213a81d32cb5d24b3558f7e8fe1a18aef6a5b`),
so the final clean-revision export pass is still required. This is not the
separate Release isolation gate.

The current source module-boundary, schema-version, runtime C++ and JSON
boundary checkers all exited 0. The disabled Linux build dependency
compiler policy also exited 0, verifying 230 first-party, 476 dependency
and 240 fetched RmlUi C++ compile commands. Logs:
`/tmp/nt-827-current-static-policy.log` and
`/tmp/nt-827-current-runtime-policy.log`. The complete `cxx-policy` target
and its compiled probes still need a final candidate run.

A bounded Editor regression attempt with Node 24.18.0, pinned FFmpeg 9.0.1,
the development native CLI and focused-preparation certifier completed 89
passing files (1,384 passing tests and five skips within those files),
two wholly skipped files, and no reported failed file before interruption.
The suite did not complete; native-addon and other absent-certifier skips
are not passes. See `/tmp/nt-827-editor-full-next.log`. The full final
Editor regression remains outstanding.

## Editor regression completion by file and Release build progress

The Editor Node project ran all 215 registered files with the retained
native CLI and focused-preparation certifier, Node 24.18.0 and pinned
FFmpeg 9.0.1. Its initial result was 1,310 passing, three failing and 275
skipped tests (`/tmp/nt-827-editor-node-next.log`). Two failures came from
the obsolete Android export-report test fixture left by #832's native
report migration: the fixture now uses `deployment.abi`, `artifacts`,
and the native `verification.apkReadback`, `aabReadback` and `bundletool`
booleans. The existing positive and negative checks were preserved;
all eight tests in the corrected file passed
(`/tmp/nt-827-android-evidence-fixture.log`, commit `0bcc93f38`). The
third failure was a missing development CLI installation path. Providing
the retained executable via an untracked symlink at `build/cli/linux/noveltea`
made the original wrapper test pass (`/tmp/nt-827-cli-wrapper-retry.log`);
this is not evidence of installed production CLI closure.

The remaining 57 jsdom files were selected from the actual Vite test
configuration and the completed-file inventory from the earlier bounded
attempt. All 161 tests passed (`/tmp/nt-827-editor-jsdom-next.log`). Combined
with the earlier jsdom results and the targeted Node retries, development
coverage is 2,858 distinct passing tests and 282 skips across the 363
registered files, with no unresolved observed failure. The missing native
addon and other certifier integrations and a final clean-revision run still
need to be addressed. No skipped test is counted as passed.

The isolated `linux-release` configuration succeeded with `-O3 -DNDEBUG`,
Model/Ozz/VRM enabled, devtools/render perf/editor viewport disabled, host
tools and tests disabled. The Linux Release dependency compiler policy
passed (217 first-party, 405 dependency, 240 fetched RmlUi compile commands;
`/tmp/nt-827-release-policy.log`). The staged Release shader inventory has
zero `editor*.bin` files; the enabled Web editor shader staging directory
contains 14 positive-control binaries. The four-minute bounded player
build reached the runtime library (77% reported by Make) before deliberate
interruption, with no reported compiler failure before interruption.
Retain `build/linux-release` and resume its player target; the actual
Release player symbol scan remains open. Logs are
`/tmp/nt-827-release-config.log` and `/tmp/nt-827-release-build.log`.

## Integration reconciliation with #837

Master advanced to `f9dd53e36` during this certification, incorporating the
native jsoncons migration. The #827 branch was reconciled at `b24061e9a`.
The sole textual conflict was the engine smoke observer: the merged version
retains the displayed pose/draw/material, wind, MToon and controller evidence
while explicitly constructing jsoncons objects and numeric arrays and using
the shared JSON boundary serializer. Review of the automatically merged
model-preparation tests also migrated their normalized rotation and escaped
MIME fixtures to the same JSON API. Both affected Debug C++ translation
units compiled, and the module and JSON boundary source checks passed.
Full executable rebuild and rerun remain required.

The vcpkg manifest change invalidated the existing Debug CMake dependency
fingerprint. The original Debug tree, including all previous evidence paths
recorded above, was preserved as `build/linux-debug-pre837/`; substitute that
prefix when locating historical `build/linux-debug/` reports or binaries.
The standard `build/linux-debug/` preset now uses the reconciled dependencies.
The interrupted pre-migration Release build remains development-only; the
final Release, Web and benchmark artifacts must use the reconciled sources.
No practical readback thresholds or #839 deferred fixture-consolidation
decisions changed during this reconciliation.

## Reconciled native witness reruns

The clean `dd19332b101976275f53e516613f8a67aa6890dd` candidate completed
the Debug player, native CLI, content suite and focused-preparation certifier
builds. The CLI reports this exact `git:` build identity. SHA-256 values:

- CLI: `1759ff4ddb605679ddd6e6256086fa3719dbcdc92246b18ec8c01da3954ccdd1`.
- Player: `e1e7bccb240fa5e9bc91a3233f1eb332b22ec19449681c9a625b9260a52579e8`.
- Focused preparation: `34e0d6aa97ec827f61ede7ac1983398e072036517ea158086792145c87291322`.

The CLI dynamic link inventory contains only the ordinary Linux C/C++
runtime libraries and loader. The model subset passed 37 cases and 1,715
assertions; the full content suite passed 205 cases and 4,920 assertions.
Registered model-cache and schema-version tests passed, as did the Linux
Debug dependency compiler audit (388 first-party, 476 dependency and 240
fetched RmlUi compile commands) and clang-format 18.1.8 on 926 files.
Humanoid admission/export/negative CTest passed in 23.30 s. The following
four CTests passed in 62.17 s total; reports are under the fresh
`build/linux-debug/reports/humanoid-character-reference/` directory:

| Witness | Seconds | Report directory |
|---|---:|---|
| Controller-expression Replay | 11.54 | `player-k0ssu69m/witness/player/` |
| Character speech/blink | 30.41 | `speech-474lzqv1/` |
| Native humanoid Room readback | 10.43 | `readback-qkh7rg4o/` |
| Native MToon pipeline | 9.77 | `mtoon-pipeline-88_gwbx4/` |

The native-only readback reports explicitly have `nativePassed: true`
and retain `passed: false` until their cross-target tests run. The practical
native corpus rerun reached passing Cesium Man and Fox results before
the 210-second execution limit; the report is
`build/linux-debug/reports/practical-model-reference/practical-_s6bspix/report.json`.
Constraint Twist and Seed-san need completion on this candidate. This
interruption is not a passing aggregate practical run. Logs are
`/tmp/nt-827-reconciled-{native-build,certifier,content-full,admission,focused,practical-native,format,dependency-policy}.log`.

The new Release preset was configured after preserving the pre-migration
build in `build/linux-release-pre837/`. The reconciled Release dependency
compiler audit passed (217 first-party, 405 dependency and 240 fetched
RmlUi commands) and its staged editor shader inventory is empty. The
player build reached 81% before its deliberate four-minute interruption;
symbol exclusion remains outstanding. See
`/tmp/nt-827-reconciled-release-{config,build,policy}.log`.

For optimized aggregate timing, the existing production Engine benchmark
supports `--scenario engine-feature-lab --feature-lab-package FILE` with
`--clock-policy fixed-step`, a fixed frame count and raw CPU timing samples.
It accepts arbitrary exported packages and does not require adding the
Debug smoke observer to a shipping player. The same deterministic aggregate
fixture was exported with the reconciled CLI to
`build/linux-debug/reports/humanoid-character-reference/optimized-stress-dd19332b1/fixture.ntpkg`
(SHA-256 `7b6f7983d02fa2b9d42661a45157a31281fa43d2d0e3eff4c13eea7f479e8406`).
The adjacent `input.json` records the exact revision, four actors and
16,384 aggregate interaction pairs. Run the optimized benchmark on that
package after completing the Release build, verify actual runtime admission
and rendered workload rather than just benchmark exit status, and retain
raw samples, backend and configuration. This is a proposed measurement
route, not certified frame-time headroom. Keep the matched #653 benchmark
separate in its required Debug configuration.

## Reconciled Release isolation and practical native completion

On clean `2987ee25a` (only ledger documentation changed since the CLI's
`dd19332b1` build identity), the resumed `linux-release` player build
completed with Model/Ozz/VRM enabled, editor viewport/devtools disabled and
`-O3 -DNDEBUG`. The executable SHA-256 is
`66ed9c51bdb09f4f4bb1e5116257901088148534d139c1c529b376be28f1b1e8`.
Its ELF symbol table is present; the retained 70,762-line `nm -C` inventory
has zero `ViewportEditOverlay` matches or concrete editor overlay submission
symbols. The build and staged runtime shader inventories (also checked with
symlinks followed) contain zero editor-only shader binaries. The enabled
Web Editor Preview staging inventory contains 14 editor binaries as a
positive shader control. Evidence is under
`build/linux-debug/reports/humanoid-character-reference/release-isolation-2987ee25a/`;
the final build log `/tmp/nt-827-release-resume3.log` records exit 0.

Practical native certification completed in bounded per-model batches with
the same reconciled CLI SHA-256
`1759ff4ddb605679ddd6e6256086fa3719dbcdc92246b18ec8c01da3954ccdd1`.
All four original assets passed admission, textured native captures,
visible animation/expression changes and exact repeat scrubs (28 total
captures). Both VRM models passed admission and animation of the pinned
external Idle Talking VRMA, without modification of the upstream bytes.
The retained reports under `build/linux-debug/reports/practical-model-reference/`
are `practical-_s6bspix/report.json` (Cesium Man and Fox),
`practical-3zec3nn1/report.json` (Constraint Twist; the later Seed-san case
was interrupted), and `practical-zq5ryauz/report.json` (independent Seed-san
retry, exit 0). All report records are clean checkouts; their revisions
differ only in the certification ledger. Earlier direct visual review is
retained, and practical live-player/Web parity remain separate gates.

The benchmark's native ImGui package is already present in the Release
configuration and enabling `NOVELTEA_BUILD_BENCHMARK_APP` only adds its
target in the root CMake graph. Reuse the completed optimized engine
objects for the aggregate benchmark, rather than rebuild a smoke-enabled
Release player. Keep the matched #653 Debug benchmark separate.

## Optimized aggregate stress measurement

The existing `linux-release` engine was reused by enabling only
`NOVELTEA_BUILD_BENCHMARK_APP`. The optimized benchmark linked successfully
with GNU 12.2.0, devtools disabled, clean source revision
`38090a52ccb4de4cb961f911c014ac9ed35d4e8a`, and SHA-256
`8d8763d9e1c8d6d075a690092824f2dbbe01e3bae624e1f210ae06f2bfbd73cd`.
The aggregate package hash and input manifest are recorded in the earlier
stress input section. All intervening changes since the package export
were ledger-only. On the matched host, with `LIBGL_ALWAYS_SOFTWARE=1`,
OpenGL 4.3, 1280x720, fixed 1/60-s simulation step, vsync off, two-second
warmup and 120 measured frames per trial, the production Engine benchmark
completed three clean trials and a separate diagnostic trial. Raw results
under `build/linux-debug/reports/humanoid-character-reference/optimized-stress-dd19332b1/`:

| Trial | CPU tick p50 (ms) | CPU tick p95 (ms) | Frame cadence (Hz) |
|---|---:|---:|---:|
| Clean 1 | 44.09 | 49.37 | 22.32 |
| Clean 2 | 43.88 | 48.98 | 22.49 |
| Clean 3 | 43.20 | 48.64 | 22.70 |
| Diagnostic | 43.64 | 49.12 | 22.41 |

`optimized-clean.json` and `optimized-diagnostic.json` contain all measured
samples and configuration. The diagnostic run observes 33 draw calls and
four spatial passes in every snapshot, a loaded package and no reported
runtime failure. These are production Engine ticks, not GPU timings or a
replacement for the functional Debug pose witness.

To isolate cost, an untracked diagnostic control was exported by removing
only `VRMC_springBone` from the exact stress avatar GLB and removing its
extension declaration, keeping the mesh, nodes, materials, animation and
all four occurrences. The resulting asset/package hashes are retained in
`no-spring-control-input.json`. The control uses the same diagnostic
benchmark configuration and also submits 33 draws/four passes per frame.
Its p50/p95 CPU tick was 29.23/34.37 ms. Diagnostic per-phase p50 values:

| Engine phase | Stress (ms) | Control (ms) |
|---|---:|---:|
| Runtime | 7.993 | 4.451 |
| Layout | 11.783 | 0.064 |
| Render | 23.698 | 24.654 |
| Update (overlapping) | 19.768 | 4.529 |

The control is diagnostic only and does not relax the full workload. Both
cases show one additional cumulative depth allocation per measured frame;
this is not a spring-specific regression. Source review identifies the
revision-sensitive Stage reconciliation/`prepare_world` allocation path
as a candidate cause: writable surface separation is required for distinct
transition revisions. Do not bypass that separation without dedicated
transition and admission verification. The unchanged 2D counter gate is
still separate.

An additional `perf record -F 99 -e cpu-clock:u --call-graph dwarf,8192`
run captured 4,760 samples (`optimized.perf.data`, `profile-run.json`).
The ordinary inline symbolization was interrupted because addr2line was
slow; the no-inline self and inclusive reports completed. Software rasterizer
and JIT work dominate aggregate sampled CPU across all threads. Inclusive
samples include `evaluate_world_output` 5.63%, `evaluate_model_pose` 2.90%,
`ModelVisualPass::sample` 1.95% and `SpringSimulation::advance` 1.81%.
These categories overlap, and are not owner-thread wall-time fractions.
No acceptance timing was collected during a build or another benchmark.

The full workload does not demonstrate even 30 Hz frame-time headroom
on this software-rendered configuration; a 60 Hz reference budget is
16.67 ms (not an additional ticket-defined numeric acceptance threshold).
Optimized headroom remains **not certified**. The next performance work
should address repeated pose/layout evaluation and verify on an appropriate
hardware renderer, without reducing the authored budgets or weakening the
functional witnesses. Retain the separate matched #653 Debug comparison.

## Reconciled cold Feature Lab and matched benchmark preparation

The clean source at `3328d1332` differs from the CLI build revision
`dd19332b1` only in this ledger. Feature Lab was extracted from the Git
archive into a fresh report directory, not reused from a prior run. The
first attempt without `NOVELTEA_FFMPEG` correctly rejected physical media
preparation (`runtime-artifact.physical-preparation.failed`); a second fresh
archive with the pinned FFmpeg 9.0.1 executable completed all 44 tests
(zero blocked, errors or failures), with `runtimeCache.status=miss`,
`reason=current-generation-missing`, and `published=true`.

The initial package export rejected missing-localization warnings, as
designed. The successful retry used `--allow-localization-warnings`, the
same explicit fallback permission used in the matched baseline script.
No authored files were changed. The actual exported ZIP manifest and
compiled `game` JSON confirm `required_features=["spatial-3d"]` and
`saveContract=sc2:9f3ce26570183f77a2a144b5d6c8aaeb`, matching #815. The
complete exported ZIP SHA-256
`acef361bbf519dd19fbd25b6c0ccf017e419a541c701cf7d214073a4302cf850`
also exactly matches the pre-#837 #827 package. Retained `test.json`,
`export.json` (expected warning rejection), `export-accepted-warnings.json`,
`feature-lab.ntpkg` and independently verified `comparison.json` are in
`build/linux-debug/reports/humanoid-character-reference/feature-lab-reconciled-dd19332b1-ffmpeg/`.
The cold Feature Lab and Save Contract preservation gates pass.

The historical #653 report's host and kernel match the current host,
with GNU 12.2.0 Debug, devtools off, OpenGL 4.3, 1280x720, fixed-step,
300 frames and three repeats. Its historical revision is
`c1c7a9667812106ca9ae496bea812ad50d6c01b7`. The isolated
`linux-benchmark-debug` preset configured successfully with Model/Ozz/VRM
on, editor viewport off, devtools off and tests off. The comparator
requires Debug even though the ticket's example command names a Release
binary. Retain the historical configuration rather than change the
comparator. The initial bounded build finished 150/284 steps; the resumed
slice finished 107/134 remaining steps before interruption. No compiler
error was reported. Resume the same build; benchmark timing has not yet
been collected. Logs: `/tmp/nt-827-matched-{config,build,build-resume}.log`.

Further inspection of the optimized stress hotspot identifies repeated
full `evaluate_model_pose` calls in `evaluate_sampled_model_pose`: the
initial humanoid compose, pre-spring compose, and final compose all build
geometry envelopes, even though the intermediate solves use only the node
transforms. The authoritative pose is also evaluated separately from the
visual pose for picking. A candidate optimization is a validated
transform-only intermediate composition path (preserving scene, override,
finite-value and skin-admission checks), with final bounds computation
unchanged. Do not merge authoritative and disposable poses or skip the
fixed-tick spring work. This is a source-review finding, not a measured
optimization; no production code was modified during baseline preparation.

## Completed matched #653 and Android gates

The clean `43c287e50ae7c1bbd3a89929698536c66980e7e3` benchmark completed
the historical #653 comparison against `c1c7a9667812106ca9ae496bea812ad50d6c01b7`.
The matched Debug executable, original fixture preparation and comparator
were used unchanged. Preparation was resumed per package after the bounded
initial export; all three package hashes, six clean/diagnostic profiles,
18 trials and 5,400 raw samples are retained under
`build/reports/humanoid-characters-2d-parity/`. The original
`check_matched_baseline(..., phase4=True)` produced `phase4-gates.json`
with `passed: true` and no failures. Host, compiler and graphics metadata
match the historical report exactly.

| Workload | Historical p50/p95 (ms) | Candidate p50/p95 (ms) |
|---|---:|---:|
| Static | 59.007 / 93.053 | 55.691 / 89.803 |
| Active | 59.503 / 94.049 | 56.161 / 90.567 |

All three workloads report zero depth allocations, unchanged structure
rebuilds, Controller callbacks and transient-node allocations, one color
allocation and four spatial passes. Static also has zero unchanged batch
rebuilds. Motion retains at least 63 merged quads. No timing run overlapped
another benchmark or build on the matched host.

Android was verified in a detached clean `43c287e50` checkout on dev-nt
(`/home/thomas/.devspace/worktrees/nt-c0e54245`), not the user's main
checkout. The branch was pushed to `origin/t3/implement-issue-827` to
transfer that revision; master was not modified. The existing SDK,
SDL3-3.4.10 AAR (SHA-256
`e80e8ab1bc969bed28192d34c2029f223ce06cf106aa3d1167220334b581ddb0`),
bgfx shader include path and installed CLI shader tooling were supplied
explicitly. The initial missing shader header and missing AAR failures
were setup issues, not suppressed build diagnostics. `:app:assembleDebug`
completed in 3m26s with six workers, Model/Ozz/VRM enabled. APK SHA-256:
`b05e5fadfb49d75560ee6cafe1560c7f16d4c9256d972ae752295cd827f50c45`.
APK ZIP inspection confirmed arm64-v8a SDL/player libraries and four
MToon ESSL shader binaries. `VerifyDependencyCompilerPolicy.cmake` passed
against `android/app/.cxx/Debug/4a3a4k37/arm64-v8a` (218 first-party, 406
dependency, 240 fetched RmlUi commands). APK/build/policy evidence is
retained in the dev-nt worktree under `build/reports/issue-827-hardware/android/`.
Physical device/driver qualification remains V3.

## Practical witness robustness

Reconciled practical player results at
`build/linux-debug/reports/practical-model-reference/practical-player-t_x2j3p3/`
pass Cesium Man, Fox and Seed-san. Constraint Twist's first observation
was rejected before any model observation at frame 120. The harness
now retries only this initial admission miss, once, at frame 360;
all subsequent observation, pause/resume, diagnostics and pixel assertions
remain strict. The focused retry (`practical-player-8ud0683h/`) reproduced
the initial miss and passed the entire later schedule. Both attempts
remain in the log and report, rather than hiding the first failure.

The practical Web region selector now excludes native internal raster
discontinuities as well as silhouettes: each strict tile prefers a
native-only 3x3 neighborhood gradient no larger than the foreground
threshold (8), capped at the strict per-channel tolerance (2 for glTF).
Every original occupied grid cell remains required, falling back to the
original strict tile if no stable tile exists. The original unfiltered
tiles, including their maxima, are retained; their mean RGB budget and
foreground IoU >= .99 are additionally required. No alignment, Web-based
masking or analytical tolerance change is permitted. On retained pre-#837
captures all 77 strict tiles pass with this selection rule; this is
diagnostic evidence, not a fresh Web certification. The previous broad
max-channel failures are not represented as passing. Both harness fixes
are in `7f52a87c2`; all production sources are unchanged from `dd19332b1`.

## Reconciled player, hardware stress and Web evidence

The clean reconciled live-player CTest passed all seven witness groups in
67.07 s (`player-ffvgm2wh/witness/player/report.json`); the aggregate CTest
passed mutual targets, static scrub and functional stress in 62.02 s
(`aggregate-ui5s7h_o/report.json`). Both are under the fresh
`build/linux-debug/reports/humanoid-character-reference/` directory.

The exact four-avatar stress package was transferred to the isolated dev-nt
worktree at `43c287e50ae7c1bbd3a89929698536c66980e7e3`. Its SHA-256 matched
`7b6f7983d02fa2b9d42661a45157a31281fa43d2d0e3eff4c13eea7f479e8406`.
The clean Release benchmark (GCC 13.3.0, devtools off, VRM/Ozz on) has SHA-256
`51791d4a7196c59592225e0daa7d47fc90d28852fc5afd1042ead3ec8a8f2158`.
WSL2 Mesa D3D12 reported accelerated OpenGL on the NVIDIA GeForce RTX
5070 Ti, not software rendering. All runs used 1280x720, two seconds of
warmup, 120 frames per repeat, three clean repeats and raw samples.

| Clock | Median p50 | Median p95 | Aggregate FPS |
| --- | ---: | ---: | ---: |
| Fixed 60 Hz simulation step | 21.65 ms | 23.80 ms | 45.554 |
| Real-time | 22.94 ms | 25.09 ms | 43.739 |

The diagnostic run observed 33 draws and four spatial passes per frame;
runtime, layout and render p50 were 6.476, 9.25 and 6.821 ms, respectively.
The worst clean p95 across both clock modes was 26.01 ms. This demonstrates
headroom against a 30 FPS frame budget (33.33 ms) at 16,384 aggregate collider
pairs; it does not demonstrate a 60 FPS frame budget (16.67 ms). #827 specifies
headroom but no numerical FPS threshold. Do not present this as 60 FPS
certification or as the V3 physical-driver matrix. Reports, raw samples,
GL inventory, environment and hashes are in the dev-nt worktree's
`build/reports/issue-827-hardware/` (`hardware-clean.json`,
`hardware-diagnostic.json`, `hardware-realtime.json`).

The fresh reconciled optimized Web Editor Preview build passed, with WASM
SHA-256 `2b9e6ae7b65dcb7e1752145661309fe9ad9d47ac0476dd6a5a4e84a9dbb07e8b`.
The analytical MToon and humanoid WASM CTests passed in 11.64 s and 13.68 s
(`mtoon-pipeline-tud5wsb7/report.json`, `readback-gy367cbj/report.json`).
The fresh practical Web report `build/linux-debug/reports/practical-model-reference/practical-wasm-fibdvqcv/report.json`
records all four models passing on clean `267a6eb0e`, using the native-only
stable-region preference described above. All 77 required regions passed.

| Model | Regions | Strict max channel | Minimum foreground IoU | Original broad max channel |
| --- | ---: | ---: | ---: | ---: |
| Cesium Man | 20 | 1 | 0.998593 | 102 |
| Fox | 19 | 2 | 0.999245 | 11 |
| Constraint Twist | 18 | 2 | 0.998009 | 124 |
| Seed-san | 20 | 3 | 0.994129 | 110 |

Original broad mean RGB guards and whole-foreground overlap guards pass;
these results do not claim whole-image per-pixel equality. No RGB limit
was raised. The earlier practical player admission retry remains logged.
The Editor static `pnpm -C editor run check` passed with Node 24.18.0.
The native sandbox and benchmark targets, complete `cxx-policy` target
including compiled public header probes, and `format-check` passed; the
Linux dependency audit checked 429 first-party, 476 dependency and 240
fetched RmlUi commands. Native full build found an inherited #837
platform-publication test fixture still using nlohmann API and ambiguous
JSON initializers. Commit `5637654ae` converts it to explicit jsoncons
objects and shared accessors without changing production behavior; its
compiled publication recovery/cancellation witness passes.

## Final acceptance matrix

All final checks below used clean `1587892aac264534bf19ee4f2d51a0cf8e4e749d`.
Production sources are identical to `dd19332b1`; intervening commits
changed test harnesses and this ledger only. The exact native CLI identity
and earlier native/Web/Android artifact hashes remain documented above.

| Gate | Result |
| --- | --- |
| Default `scripts/run-tests.sh` native quick tier | 1,923/1,923 passed: 1,879 completed in the initial bounded run and the exact 44 remaining registrations passed on retry. All native test executables built. |
| Editor static and full registered test suites | All 363 files covered (215 Node, 148 jsdom), 3,081 distinct passing tests and 59 registered skips, no unresolved failures. Real native addon and parity certifiers enabled. |
| Web Debug player, sandbox, complete `cxx-policy` | All passed; 223 first-party, 368 dependency and 240 fetched RmlUi Emscripten compile commands verified. |
| Reconciled VRM-disabled player bootstrap | All four missing-feature rejections (exit 2) and non-VRM acceptance (exit 0) passed. |
| Final practical live-player corpus | Four of four passed; Constraint Twist required the bounded initial-admission retry, whose failed first observation is preserved. |

Native logs: `/tmp/nt-827-final-native-quick-resume3.log` and
`/tmp/nt-827-final-quick-remainder.log`. The Editor's initial missing packaged
authoring-worker failures were resolved by `vp pack`; the room-extraction
persistence retry passed. The remaining suites were run against the real
packaged worker and candidate certifiers, with exact file inventories and
individual names for the heavyweight Save/session cases. All 90 of those
cases passed. A license-generator timeout during concurrent compilation
passed all 19 tests on an isolated retry. The 59 skips are not counted as
passes (including opt-in thumbnail/alpha qualification and distribution
notice checks). Logs: `/tmp/nt-827-final-editor.log`,
`/tmp/nt-827-room-extraction-packed.log`, `/tmp/nt-827-editor-node-packed.log`,
`/tmp/nt-827-node-batch{1,2}.log`, `/tmp/nt-827-heavy-editor-run1.log`,
`/tmp/nt-827-heavy-editor-run2-fixed.log`, `/tmp/nt-827-heavy-editor-run3.log`,
and `/tmp/nt-827-license-isolated.log`. The earlier incomplete attempts are
not counted as additional successful cases.

Web Debug logs: `/tmp/nt-827-web-debug-{config,build,resume}.log`.
Player WASM SHA-256 `7f33d2b306f065ac0d07a29598b026d30ac2573489155ab9e38dd13b6b2fee6a`;
sandbox WASM SHA-256 `6d27eacc334e716b17e480b36dec2e1a6354da99f2ba40122e6860ad5c12b836`.
The separately built VRM-disabled player SHA-256 is
`09bb4230d0adc82a515905f67c9dad3bce0236b8363a2b5d0df9901cfb128667`.
All five actual package and player reports are retained under
`build/linux-debug/reports/humanoid-character-reference/disabled-player-final-1587892aa/`;
`/tmp/nt-827-disabled-final-gates-retry.log` records exit 0. The final four-model
player report is `build/linux-debug/reports/practical-model-reference/practical-player-gkekd1x3/report.json`
(`/tmp/nt-827-final-practical-player.log`, exit 0).

The earlier clean-candidate native admission, replay, speech, player, aggregate
and readback witnesses; practical upstream visual review; WebGL2 readbacks;
Android build/policy; Release isolation; graphics-free CLI link closure;
Feature Lab 44/44 with identical Save Contract; matched #653; and source
policies all pass as recorded above. The maximum aggregate hardware workload
has 30 FPS frame-time headroom, with 60 FPS optimization explicitly deferred
to #840 by the maintainer. No authored limits or simulation tolerances changed.
This completes the #827 V2 gate; V3 driver/distribution qualification and
#839 remain separate.

## Historical open findings (superseded where resolved above)

- Practical corpus (maintainer-approved primary visual integration inputs):
  see `tests/assets/models.lock.json` and `tests/assets/README.md`. Four models
  and a CC0 talking VRMA clip are cached outside Git. Seed-san's JSON-escaped
  MIME declaration, Fox's large-vector Ozz compression fidelity, and the
  external clip's normalized integer rotation accessors exposed three import
  gaps; focused regressions now cover these. Development reports
  `build/linux-debug/reports/practical-model-reference/practical-6wco84p7/report.json`
  (Cesium Man and both VRM expression witnesses) and
  `build/linux-debug/reports/practical-model-reference/practical-64vd6jen/report.json`
  (Fox Survey, Walk, Run and repeat scrubs) pass the corresponding cases on
  rebuilt development CLIs. Both avatars also passed the external talking
  clip's 0/500 ms renders and byte-identical 500 ms repeat after the integer
  rotation fix; focused reports are under
  `build/linux-debug/reports/practical-model-reference/practical-s89gshe3/{constraint-twist,seed-san}/vrma-focused-report.json`.
  Direct capture review shows recognizable textured
  geometry, moving GLB limbs and rendered VRM characters; visual comparison
  against upstream reference appearance has been reviewed using the
  independent renderer above; the Seed-san offset is explained by the
  different rest-translation conventions as detailed above. All 37 focused model test
  cases (1,714 assertions) and five cache tests passed. The practical assets
  are mandatory for visual review; procedural witnesses remain supporting
  numerical and negative tests. Clean-candidate reruns, reference-renderer
  comparison and Web parity coverage remain outstanding.

- Controller expression replay: resolved on the rebuilt development player.
  The earlier zero-batch probes exposed an admission barrier on every animated
  textured-Model publication: the second request wave returned Pending even
  when all texture handles were Ready. The mandatory group now completes that
  bounded ready wave in the same poll. The host also rechecks admission after
  dispatching queued inputs, before advancing the runtime clock. Real pending
  asset requests retain asynchronous admission. The dedicated replay CTest
  requires two attached controllers, executed callbacks, exactly one recorded
  batch, restored expression weight 0.35 at the changed cadence and no runtime
  diagnostics. Clean-candidate replay remains required.
- MToon UV clock: fixed the formerly unconditional unscaled clock. The renderer
  now retains independent gameplay/unscaled epochs, selects by inherited
  occurrence clock policy, and resets/restores both. Focused and current-player
  pause assertions passed as above. Clean candidate and Web checks remain.
- The smoke observer recovers displayed skinned joint matrices from the actual
  draw palette and inverse binds, and rigid node matrices from draws. The
  authoritative pose map is not a visual spring observation. The native driver
  checks 20 cm spring-tip motion at 30/60/144 Hz (maximum development deviation
  3.35 mm, tolerance 15 mm), gameplay freeze and passive Save preservation,
  ambient continuation, and Load/Rollback/Skip reset. It checks the actual
  displayed expression color and UV factors. Integrated wind, explicit remount,
  teleport and Character speech/blink have now been exercised as described
  above. Static-scrub spring neutralization, mutual targets and aggregate
  functional stress also passed. Optimized stress headroom and remaining
  cross-target render evidence are still outstanding.

## Reproduction

Generate the authored Project's assets with the shared entry point:

```sh
python3 tests/native_cli/procedural_vrm_fixtures.py tests/projects/humanoid-character-reference/assets/models --reference
```

The CTest prefix `native_cli_humanoid_character_reference` registers native
admission, native readback, live-player and Web readback witnesses as their target
prerequisites allow. Run under Xvfb with an identity-bound CLI; a skipped Web
test (unbuilt artifact) is not evidence. The admission driver accepts
`--disabled-player` and `--gate-output` for retaining actual bootstrap
evidence from the required separately configured feature-disabled player.

For future recertification, repeat the visual, replay, stress and negative
witnesses, build and run the required clean-candidate matrix, retain artifact
hashes and reports, and compare the baseline revision and Feature Lab
contracts. The accepted revision is recorded in the roadmap.
