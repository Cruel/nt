# Animated Models V2 certification (#815)

**Status: implementation accepted for integration (2026-12-14).** ADR 0016
is accepted. The dedicated V2 witnesses, matched baseline and the platform
feature gates passed on the clean implementation revision recorded below.
Android is waived by the maintainer; the remaining pre-existing compiler
parity discrepancy is tracked in #817. Whole-suite qualification on the integration
revision remains with CI. This is not a claim of an entirely green native
CTest matrix or V3 release qualification.

Development base: `b325956dcfc5c688ca169bcf1160433f8f464fb7`.
The Linux Debug native CLI, engine worker and focused preparation helper were
built in the isolated checkout with `NOVELTEA_ENABLE_MODEL_3D=ON` and
`NOVELTEA_ENABLE_OZZ_ANIMATION=ON`; worker shaders were staged using
`noveltea-stage-engine-worker`. CLI SHA-256:
`640d845c8ef1ae319587f169159f3216f918fc7ce2e31df6cc7cf4434f674c85`.
These are development results, not a complete clean-revision V2 matrix.

## Historical development evidence (superseded by the clean matrix below)

| Gate | Disposition |
| --- | --- |
| Procedural fixture | Generated GLB byte check passed. Two meshes, joint 255 of a 256-joint skin, sparse position/normal/tangent deltas, all three scalar interpolation types, lit and shadow Stage records, a singular weighted-skin-basis asset, and a semantic 3D Character Room. |
| Native admission and deformation | `animated_model_reference_native` passed (90.04 s): asset inspection, multi-mesh morph binding, pinned binding rejection, analytical position and silhouette checks, eight layers with masked additive contributions, STEP/LINEAR/CUBICSPLINE, mirrored and non-uniform skin transforms, mesh visibility, repeated scrub, focused Model and Character pose/appearance renders. |
| Lit and shadow Stages | Expanded native CTest passed (309.10 s). Independent normal/tangent encoding, mirrored/nonuniform skinning and singular weighted-basis fallback passed. Lit opaque and masked shadows passed; disabling casting or removing the silhouette morph removed the corresponding shadow. |
| Editor WebGL2 | Fresh `web-editor-preview` build and `cxx-policy` passed earlier. Aggregate native/Web readbacks at clean checkout `5f99b4fa6` passed all 70 compared regions, with 100% matching pixels and zero maximum channel error (thresholds: 99.5%, 3/255); six Stages, 500 and 1200 ms, repeated scrub. The retained Web artifact predates observer-only native changes; rebuild it and rerun on the final acceptance revision. |
| Renderer lifetime/counters | Actual Debug-player rest witness passed: zero dynamic morph vertex-buffer allocations across 11 observed frames with two independent zero-weight Model occurrences. Material dissolve development witness passed: separate retained source and target revisions reuse their own morph allocations throughout the transition, with independent source/target morph-expanded pixel regions at midpoint; old revisions are released on completion. GPU pool regression independently checks distinct revision/immutable geometry keys. |
| Runtime Model semantics | Actual Debug-player two-mesh Composition morph binding, analytically expanded dynamic bounds and authoritative joint-tracked input region hit passed at 500 and 1200 ms. Recorded durable morph override replay passed. Live interrupted TRS and scalar crossfades passed 97 samples, preserving the visual result at both admission cuts while gameplay picking follows the incoming pose; Save/Load and Semantic Skip settle the incoming writers. Native mounted Model negative regression passed for explicitly blocked tracking and ambient tracked ancestry. |
| Character semantics | Focused CLI pose/appearance and native plus interactive Web Room cast readbacks at 500 and 1200 ms passed independent position, Idle additive translation, Expression morph and Appearance visibility expectations. Live Scene actor Pose, Dialogue text-driven mouth morph with locked pause and input wait, finite Gesture, appearance hiding and return to Rest passed. Live fixed interval, independent random double-blink streams, Save preservation, Load and Rollback reset passed; focused interval blink is neutral during static scrubs. Shared layered-2d interval/random/restore tests passed. The separate morph-only facial witness passed 77 samples, looping mouth clip, blink-clip precedence, stop on locked pause and wait, and preservation of an independent brow Expression. Live Voice/auto dry PCM and unvoiced auto fallback probes passed. Integrated Gesture SFX exposed an invalid disposable audio request; fix committed at `4d31c8419`, rebuilt player verification pending. |
| Six-axis and tooling | Permanent six-axis Stage with a two-mesh Composition morph binding passed targeted native/Web parity (eight exact region matches). Actual Debug-player Save/Load, Rollback, Semantic Skip, Replay and Pause passed, with independent static-scrub and live 30/60 Hz cadence oracles at 500 and 1200 ms. Morph-only package requires model-3d and spatial-3d but not model-3d-ozz, despite the unused rigged Asset library. Native CMake link-closure policy and dynamic link scan passed; native editor skinned/morphed raycast regression passed. Release build and editor symbol exclusion passed on the source revision preceding the audio fix; repeat on the final revision. Feature-disabled player verification remains open. |
| Feature Lab applicability | Dedicated animated Model certification belongs here. At `5f99b4fa6`, all 44 authored Feature Lab tests passed; independent package exports using the historical #805 and current identity-bound CLIs yielded the identical `sc2:9f3ce26570183f77a2a144b5d6c8aaeb` Save Contract. |
| Matched #653 baseline | Two-leg matched `--check-phase4-gates` report not yet produced. |
| Remaining build and policy matrix | Linux Debug targeted builds, C++ formatting, compiler/dependency policy, module boundaries, schema policy and editor checks passed. Domain (53), runtime (139) and presentation (310) test cases passed at the prior documentation revision. Full editor suite initially had four failures; all 33 tests in the three affected files passed on targeted rerun after staging the CLI and reducing concurrency. Full green editor rerun, full native CTest, final Web builds, and release-player build remain open. Android debug build/policy is also open: no Java executable or configured ANDROID_HOME was found on this host. No waiver is assumed. |

An initial probe against the older CLI showed correct morph stretching but
no joint-255 translation. That binary predated the normalized joint attribute
correction in #813. The fresh native build passed the independent geometric
oracle without weakening its expected positions. The old-binary result is
not a failure of the development revision above.

Expanded readback evidence is retained in
`build/linux-debug/reports/animated-model-reference/run-zfn3mn7p/report.json`
(development checkout `e4c811107`, dirty; includes the CLI, preparation and Web
artifact hashes and independent semantic measurements). The report is overall
failed, not a full parity pass. The Character Room's two native samples passed,
but the interactive preparation helper aborted before a Web document was emitted.
The debugger located the abort in `character_visual` in
`native_focused_room_projection.cpp`, indexing absent layered-2D `layers` on a
`model-3d` profile. An initial explicit rejection prevented SIGABRT.

The subsequent fix adds a typed presentation-only Model Character catalog to
interactive Room documents, deduplicated by Character and prepared Model Asset,
and reuses the runtime semantic Model resolver. It excludes gameplay property,
trait and inventory authority and does not transport `staticProject`. The Room
sample-time command admits Model Character Rooms while retaining the existing
generation and request sequence checks. Layered-2D Room wire behavior is unchanged.
The native focused preparation CTest passed (6.52 s), the editor shared contract
tests passed (10/10), and the rebuilt Web editor passed the targeted
`--stage character-3d` witness. The separate development evidence is
`build/linux-debug/reports/animated-model-reference/run-gtx1tnxv/report.json`
(checkout `3ab8308cc`, dirty): all six regions matched exactly with independent
geometry/visibility checks at 500 and 1200 ms and a repeat scrub. This resolves
the observed interactive Room parity blocker, not the full V2 matrix.

The initial six-axis development parity report is
`build/linux-debug/reports/animated-model-reference/run-er9mdjii/report.json`
(checkout `d6ec46050`, dirty). It records eight exact region matches at
500 and 1200 ms and the repeated scrub; the Composition input fans out to
both meshes. The subsequent Controller addition requires rerunning this
fixture on the clean revision. The dirty CLI initially correctly rejected
Runtime Package export without a bound compiler identity. After committing
and rebuilding with identity `1.0.0:git:d20fad01980c3f48b471779d57ef6e8c4e2f8b8a`,
the actual Debug player completed all ten witness groups. Evidence:
`build/linux-debug/reports/animated-model-reference/player-1797272794/player/report.json`.
This was a development run with a corrected Python oracle (dirty checkout):
joint matrices include the Stage occurrence's +2 metre Y translation,
while draw bounds are in Model occurrence space. Assertions independently
predict the exact translated and morph-expanded bounds for both meshes.
The replay issues the recorded durable Controller batch at 30 Hz rather
than replaying the physical key; both morph targets retain weight .25.
The registered Debug player and aggregate Web parity tests subsequently
passed together in 107.73 s at clean checkout `4b1eb55b3`:
`build/linux-debug/reports/animated-model-reference/player-x8jbwiht/witness/player/report.json`
and `build/linux-debug/reports/animated-model-reference/run-_z6qjg39/report.json`.
The latter records 70/70 exact region comparisons. The Web artifact identity
is retained in the report; rebuild it at the final acceptance revision.

Expanded live development evidence (CLI and player from the identity-bound
`4b1eb55b3` build, subsequently authored fixture and test changes):

- `nt815-cue-verify-iq7c0k5u/player/crossfade*.log`: analytical incoming and
  outgoing translations, scalar STEP and CUBICSPLINE interpolation during
  two consecutive 1000 ms fades; 97 samples, no visual discontinuity, no
  gameplay hit displacement from the visual blend, and settled reconstruction
  via Load and Semantic Skip.
- `nt815-cue-verify-iq7c0k5u/character-cues/player/report.json`: live
  upright Scene actor, scoped Dialogue actor, mouth morph rise/release
  correlated with actual ActiveText reveal and waits, finite Gesture
  and appearance visibility, no durable Character clip phases.
- `nt815-blink-jrt7usxq/verified-player/blink-*.log`: 220 samples, fixed
  600 ms interval with a 300 ms blink; two independent 500–900 ms streams
  with forced secondary blinks separated by the 140 ms gap; Save leaves
  schedules untouched and Load restarts them. All three cast actors
  remain upright and at Rest. These are Model blink morph witnesses,
  not voice or layered-2d blink certification.

All three development evidence directories are beneath
`build/linux-debug/reports/animated-model-reference/`.

## Clean implementation revision `5f99b4fa6`

The identity-bound Linux Debug CLI, player and preparation helper were rebuilt
at this clean implementation revision. All three registered animated-model
CTests passed: native (238.29 s), Web (99.51 s), and actual Debug player
(279.64 s). The player passed 13 witness groups, including interrupted fades,
Character cues and blink clocks. Retained evidence beneath
`build/linux-debug/reports/animated-model-reference/`:

- `run-kxq60vbj/report.json`: 70 exact native/Web region matches, clean
  checkout; earlier Web artifact identity is recorded separately.
- `player-5gysgpxo/witness/player/report.json`: clean checkout, all 13 groups.
- `feature-lab-5f99b4fa6/test.json`: 44/44 passed, zero blocked, failed or error.
- `feature-lab-5f99b4fa6/save-contract-comparison.json`: identical Save Contract
  from independently exported packages of the unchanged Feature Lab project,
  using historical #805 compiler `9d0881c56773e8ddfc58dbdcfa57b2494f2f4fc0`
  and current compiler `5f99b4fa65c6e916bb013f6254daabb0054eb17d`, with the same
  pinned FFmpeg. Both compiler digests and packages are retained.
- `policy-5f99b4fa6.log`: successful formatting, C++ compiler/dependency,
  module-boundary and schema-version policy targets.
- `editor-check-5f99b4fa6.log`: successful editor checks.
- `editor-test-5f99b4fa6.log`: full editor run, 2847 passed, 291 skipped,
  four failed across three files. The CLI wrapper expected a staged CLI;
  candidate revalidation timed out, Interactable creation timed out and Room
  entrypoint selection did not reach the expected state. This run overlapped
  native certification and package exports on a heavily loaded host.
- `editor-failed-files-retest-5f99b4fa6.log`: all 33 tests in the three affected
  files passed, with two workers and the current native CLI exposed at the
  expected ignored build path via a symlink. This is a targeted rerun, not a
  green full editor suite or production CLI packaging attestation. The other
  failures did not reproduce under reduced concurrency; their exact causes
  are not established.

## Further development witnesses

The following tests extend the permanent fixture and registered player
test using the native engine from the preceding implementation revision.
They must be rerun together at the final acceptance revision.

- `nt815-facial-final-kdsrj05m/facial-cues/player/report.json`: 77 live
  samples. The independent 0.4 s looping mouth clip overrides an overlapping
  constant blink clip; the brow remains at .35. Text pauses and waits
  stop speech while allowing scheduled blink. Initial text admission was
  observed one tick apart across runs, so the analytical curve requires
  a single consistent origin within that one-tick range. The trimmed
  package preserves the unused rigged source library but includes only
  the facial prepared Model, and requires exactly model-3d and spatial-3d.
- `nt815-transition-9axolfqr/verified-player/morph-transition*.log` and
  `morph-transition-mid.png`: the actual Material dissolve retains both
  source and target revisions (33 and 34); two new morph-buffer allocations
  for the incoming meshes, no further allocations while the revisions are
  retained, two on completion publication, no continued allocations.
  Four independently selected source/target morph-expanded interior
  pixels show both revisions at midpoint. The source's animated
  publications before the transition allocate new revision-scoped
  buffers; this witness does not claim zero allocations during animation.
- `renderer-pool-transition-tests.log`: 64 assertions in four GPU pool,
  Material transition retention, Gesture crossing and cancellation cases.
- `domain-suite-1b7cc6b8c.log`, `runtime-suite-1b7cc6b8c.log` and
  `presentation-suite-1b7cc6b8c.log`: 502 test cases passed, including
  memoized Edit-mode skinned/morphed triangle picking, blocked tracking,
  and shared automatic motion tests. The focused missing-catalog negative
  protocol test also passed. The native dry PCM Voice RMS test (82
  assertions), speaker/clock routing test (40), and automatic Model
  morph/clip test (41) passed separately; this is not an integrated
  Voice/SFX witness.
- `cli-dynamic-closure-1b7cc6b8c.log`: native CLI dynamic dependencies
  contain only the standard C/C++ runtime and math libraries.

## Gesture audio and automatic-clock follow-up

- `nt815-voice-agdllkaj/player/voice.log`: live generated 16 kHz PCM
  Voice, dry amplitude approximately .4, playback gain .5. Both Voice
  and Auto mouth envelopes settle at .393 during a locked text pause;
  the independent brow remains .35. The initial probe also demonstrated
  that advancing within the same Dialogue does not retire the existing
  Voice owner. The permanent unvoiced leg uses a separate entrypoint
  rather than claiming a within-Dialogue owner transition.
- `nt815-unvoiced-gesture-t8q9cdm8/unvoiced-player/unvoiced.log`: the
  voice-only profile remains zero throughout unvoiced text; Auto rises,
  releases during the locked pause, and resumes afterward, without
  changing the brow.
- `nt815-unvoiced-gesture-t8q9cdm8/character-cues/player/character-cues.log`:
  the actual Gesture cue was rejected with
  `presentation.invalid_audio_operation` at its 500 ms crossing. The
  operation supplied no Audio Owner and set the synchronized flag on
  disposable audio. Commit `4d31c8419` carries the initiating Dialogue
  Owner through the finite operation and cue crossing, and submits
  an unsynchronized disposable SFX through the typed audio path. The
  permanent fixture asserts exactly one backend playback at the crossing
  and no runtime diagnostic. Native rebuild and post-fix execution
  are not yet attested.
- `nt815-blink-rollback-6xxy5ytf/player/rollback.log`: actual player
  Rollback after Load and Room departure resets an active interval and
  both random schedules. The independent interval and double-blink
  oracles passed 65 post-Rollback samples.
- `nt815-static-blink-cfjjoy1v/`: four pixel-identical focused Character
  renders at 0, 800, 1400, and repeat 800 ms; no automatic blink at a
  time that would be active in live playback. Layered-2d interval/random
  and World sprite post-picking restore tests also passed (32 assertions
  across two renderer test cases).
- `release-build-25ebb609d.log` and `release-exclusion-25ebb609d.log`:
  Linux Release player built with Model and Ozz enabled,
  `NOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF`, `BUILD_TESTING=OFF` (the
  release test dependency cache did not contain Catch2). The executable
  SHA-256 is recorded. The demangled exclusion scan produced an empty
  `release-excluded-symbols-25ebb609d.txt`, with a positive control from
  the Debug presentation test binary. This build predates the audio
  fix and is not a final exact-revision attestation.

The historical #653 matched report is available under
`/home/dev/certification-reports/noveltea/phase5a-68903b2b9/w5-historical-matched/`.
The preparation/comparator test suite passed 13/13; candidate benchmark
measurement and matched gate evaluation remain pending.

These results qualify the recorded implementation revision only. This
documentation update does not change the implementation. Rebuild and retain
the complete final matrix after the remaining witness work.

## Clean V2 implementation matrix — `e74e54396`

The clean candidate `e74e543964872ace730f6213c1dd9d9ba6a74fda` includes
the Gesture Audio Owner correction and all permanent fixture extensions.
The complete Linux Debug build, Web Debug and Web Editor Preview builds,
and repository formatting, dependency/compiler, module and schema policy
checks passed. Evidence below is relative to
`build/linux-debug/reports/animated-model-reference/` unless specified.

| Gate | Evidence |
| --- | --- |
| Native animated Model fixture | `ctest-e74e54396.log`: passed, 218.46 s. |
| Editor WebGL2 at 1280x720 | `run-vsvtngo8/report.json`: 70/70 region comparisons with 100% matching pixels and zero maximum channel error across all six Stages, including the five required named witness Stages, independently measured geometry and repeat scrubs. CTest passed in 105.16 s against rebuilt Web artifacts. |
| Actual Debug player | `player-tw7s09jj/witness/player/report.json`: all 16 witness groups passed, CTest 265.67 s. Player SHA-256 `ccd0e1f534adfadfa201d95f9254c1a01544a65abcc78283dccffbe07db3e238`. Includes post-fix Gesture SFX crossing, Voice/Auto, facial clip, blend interruption, blink reset, transition lifetime and zero rest allocations. |
| Actual feature-disabled players | `disabled-players-e74e54396/`: Ozz-disabled player admits and renders the morph-only package and rejects the rigged package before boot; Model-disabled player rejects both packages with the missing `model-3d` feature. Both complete player builds and all admission checks passed. |
| Release exclusion | `release-build-e74e54396.log`: Release player with editor viewport OFF passed; SHA-256 `e95bbc1119ee654a4e85e89989dcbc9b1a3c2f1feeb813db5beb4f45b218a067`. Demangled symbol scan found no editor skinned/morphed raycast or edit-overlay symbols; the Debug positive control contains `pick_model_draws`. |
| Feature Lab | `feature-lab-e74e54396/save-contract-comparison.json`: 44/44 authored tests passed; unchanged `sc2:9f3ce26570183f77a2a144b5d6c8aaeb` compared with the historical #805 package. |
| Editor | Full check passed; `editor-test-quiet-e74e54396.log`: 354 files passed, 15 skipped; 2864 tests passed, 278 skipped, zero failures. Prior contended run had seven failures and one unhandled error; all disappeared on the quiet full rerun. |
| Policy | `policy-e74e54396.log`: pinned clang-format on 906 files, native compiler/dependency, module and schema policies passed. Native CLI dynamic link closure is graphics-free. `web-debug-e74e54396.log`: Web Debug required targets and C++ policy passed. |
| Android | Explicitly waived by the maintainer on 2026-12-14. `android-debug-e74e54396.log` records the unavailable Java prerequisite; SDK and Android build/policy qualification are not claimed. |

### Matched #653 timing and counters — PASS

`build/reports/issue-815/matched-2d-e74e54396/phase4-gates.json` records
`passed: true` and no failures from the unmodified `--check-phase4-gates`
comparator. The retained historical revision is `c1c7a9667812106ca9ae496bea812ad50d6c01b7`,
same Linux host, Debug, GCC 12.2, devtools disabled, 1280x720, 300 fixed-step
frames and three trials per workload/profile. Graphics settings match.

| Clean timing (median of three trial quantiles) | Historical ms | Candidate ms | Change |
| --- | ---: | ---: | ---: |
| Static p50 | 59.007 | 59.997 | +1.68% |
| Static p95 | 93.053 | 95.603 | +2.74% |
| Active p50 | 59.503 | 56.529 | -5.00% |
| Active p95 | 94.049 | 91.272 | -2.95% |

All diagnostic samples satisfy the Phase 4 limits: depth allocations 0,
color allocations at most 1, spatial passes at most 4, unchanged structure
rebuilds 0, idle Controller callbacks and transient allocations 0; static
and active unchanged batch rebuilds 0, and motion merged quads at least 63.

### Broader regression disposition

The full native CTest at `e74e54396` executed 2150 cases and reported nine
failures (not a clean full-suite pass). The three dedicated animated-model
cases all passed. Comparison against the retained #805 `ctest.log` in
`nt-792b0fee/build/reports/issue-805/` establishes that eight failures
predate #815. The two duplicate compiler differential tests reproduce the
same 90 versus 91 Flow Prediction dependency-group mismatch documented by
#805 and assigned by the maintainer to #817. They remain enabled; do not
claim parity or remove those tests as part of this ticket.

The current integration branch incorporates the concurrent #814, #828 and
#829 work (merge `5918a4074`). The rebuilt native CLI, worker, Debug player,
focused-preparation helper and UI backend tests compiled successfully.
Five nonpassing checks were corrected without changing the runtime or
loosening the underlying contracts:

- Public CLI inventory now includes `render character`; full relocated
  public-contract CTest passed (222.34 s).
- Daemon ownership checks distinguish retained earlier validation evidence
  from admission of a current result: inspecting a record named `validate`
  must neither change retention count nor consume an exact-result hit.
  The next actual validation must succeed and match direct execution.
  Full daemon-owner CTest passed (60.92 s).
- LayoutSurface now checks the actual 216 video + 16 shadow view partition,
  retaining the first LayoutSurface view at 232; both material sections passed.
- Fixture G's captured TextLog contains 64 red and 64 green pixels, but the
  second line's icon was at y=322–329, outside the original y=200–319 oracle.
  The corrected history-body rectangle retains the original color threshold;
  complete actual-player CTest passed (45.40 s).
- Real file-texture release test originally laid out both icons on one line
  in an unstyled standalone RmlUi context. The corrected nested entry/body
  fixture uses block display and a font, requires a 400 px scroll extent, and
  preserves all original actual-handle assertions. All 12 assertions passed;
  measured icon y positions move from 2.6/302.6 to -297.4/2.6 on scroll.

The targeted logs are `native-contract-retest-8c8c09399.log`,
`history-player-retest-8c8c09399.log`, `ui-retest-8c8c09399.log` (LayoutSurface
passed; the old texture fixture still failed) and `history-unit-fixed.log`.
Test-only corrections are committed at `8c8c09399` and `2540a417c`.
The isolated sequential retry of `native_cli_focused_render` again reached
its 240 s limit (240.15 s; llvmpipe; no assertion failure reported before
timeout). `native_cli_focused_feature_lab` passed that sequential retry in
253.27 s. See `focused-timeout-retest-8c8c09399.log`.

After merging #834 into the certification branch at `059016a97`, the native
CLI and worker build completed and both focused tests passed sequentially
with unchanged assertions and timeouts: `native_cli_focused_render` in
223.91 s (240 s limit), and `native_cli_focused_feature_lab` in 249.03 s
(300 s limit). See `focused-retest-with-834.log`. The earlier timeouts are
no longer reproduced in this targeted run; the full parallel CI matrix
has not been rerun. No separate timeout follow-up is required on this evidence.

## Post-certification review (#806)

The review corrects the prepared Model morph identity to `(node, target)`:
shared immutable mesh geometry no longer couples node-specific defaults,
animation channels, ordinal node bindings, subtree masks or clip root
membership. The compiled and save wire records use node ordinals, and the
prepared morph section rejects the previous mesh-indexed representation.
These are pre-release contract corrections, not public version bumps.

The renderer now reuses dynamic morph buffers across publication revisions
for the same immutable geometry and occurrence, while protecting different
samples submitted in the same bgfx frame. Per-primitive rest and morph
envelopes are computed once at asset admission and used for deformed draw
sorting and picking. Character Pose/Expression clip removal fades to the
underlying semantic layers without persisting outgoing writers. Interrupted
fades capture the composed semantic layer, including static overrides.

Review verification on the working tree based on `2e85cf8b2`: native domain
(53), content (189), presentation (310), non-GPU render backend (146),
focused GPU morph pool (2), Lua Model runtime (8), and focused editor (57)
tests passed. Native CLI Model import and Stage Controller tests passed.
The full `animated_model_reference_native` analytical pixel suite passed in
166.08 s after rebuilding `noveltea-stage-engine-worker` (the bare CLI
target had left stale generated vertex shaders). The expanded import fixture
also passed, checking independent shared-mesh node curves and single-node
clip root membership. These are targeted review retests, not a new full
platform or WebGL qualification. The prior certification evidence above
remains historical; its revision-scoped allocation behavior is superseded
by the stable geometry/occurrence pool.

## Acceptance

The animated-model contract, matched performance, platform feature gates,
Feature Lab and editor matrix are certified at the clean implementation
revision above. The later merge and test-only corrections have separate
build and targeted regression evidence; the entire matrix was not rerun on
that merge. ADR 0016 is accepted for integration on this evidence. The
remaining native compiler-parity failures are pre-existing suite issues
assigned to #817, not waived passing checks. Android alone is explicitly waived.
Integration CI must continue to run the normal matrix; physical device and
driver qualification remains at the V3 release boundary.
