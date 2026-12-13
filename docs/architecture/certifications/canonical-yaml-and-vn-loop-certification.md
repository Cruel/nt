# Canonical sparse YAML and VN player loop (#794)

**Status: Accepted — V2 integration certified 2026-12-13.** ADR 0014 is
accepted. Integrated implementation revision `484751380d5162b10b9d0cb2134d5eddbf890899`;
final certification tooling revision `f2fc01abd0753b9edb4afaee81fceeeb2408d546`.
Individual tested artifact revisions and reused evidence are recorded below.
V3 release qualification is separate.

## Post-certification review corrections (#787)

History icon projection now reserves fixed inline dimensions without assigning a
file texture source to offscreen TextLog images. At the frame boundary, visible
images acquire their source and departing images drop it; the RmlUi file texture
cache explicitly releases paths no longer referenced by either visible TextLog
entries or the Dialogue Window. Typed asset leases remain separately bounded.
The pinned RmlUi adapter does not share the live typed texture handle, so the
visible set can still have two texture representations. Implicit `tint=current`
resolves against the computed RmlUi foreground color rather than the parser's
default black.

Native graph discovery, CLI usages and transactional rename now recognize icon
operands in inline ActiveText and its named/structured Message realizations,
including translated selector leaves. Plain-only Message text and escaped tags
are not rewritten. Unforced deletion of a referenced icon is blocked rather
than deleting authored prose. Localized icon binding changes conservatively
reassemble the resident graph.

Focused regression coverage: UI backend texture-handle lifecycle and inherited
tint tests; `native_authoring_cli_icon_references` using a disposable Fixture G;
and the Editor native semantic graph query/rename suite (16 tests passed).
Native implementation and UI test translation units passed compiler syntax
checks. Linked native regression execution is pending: the Debug build was
blocked by the shared vcpkg fingerprint guard, and the Release build required an
extensive rebuild which was interrupted. The earlier V2 results do not certify
these subsequent changes. Feature Lab already contains authored icon examples;
the new lifecycle and mutation cases belong in the focused regressions.

## Initial integration checkpoint

Starting integrated master: `e6592842e71b6687778ef67d746f666c0299141e`.
Initial implementation: `c298e1f5cd9bae6db9fd715430ed919817a32de8`.
The existing #793 worktree and `build/linux-debug` / `build/web-debug`
directories are reused. Reports are under `build/reports/issue-794`.

Fixture G authors a session-owned looping radio with an initial offset, a
settled Room with LPF/HPF/Reverb overrides, an ADV/NVL dialogue with retained
icons and a clear/rollback barrier, and Canvas/World Text reveal tracks.
The authored semantic test checks durable Profile progress, Quicksave/Load,
owner-filter reconstruction and Rollback/Rollforward. The UI test checks the
active Dialogue surface and the presence of an actual retained image element;
it does not certify history pixels or the complete shell interaction loop.
Feature Lab has matching dialogue and Stage Text icon examples.

Fixture G exposed two native tooling omissions: the workspace preflight
allowlist rejected `inputActions`, and the UI worker lacked the project
localization binding needed to resolve retained inline images. The fixture
exercises those paths rather than bypassing them.

## Initial evidence (December 12, 2026)

The following checks ran against the integrated implementation working tree
leading to the initial checkpoint above. They are preliminary, not a clean
revision V2 gate result.

| Check | Outcome |
| --- | --- |
| Fixture G `validate`, `fmt --check --strip-defaults` | Passed; zero diagnostics or formatting changes. |
| Feature Lab `validate`, `fmt --check --strip-defaults` | Passed; only the existing intentional custom-board hotspot informational diagnostics. |
| Fixture G `test run player-loop` | Passed; nine handled steps and all expectations. |
| Fixture G `test run dialogue-window-ui` | Passed after the UI worker localization correction. |
| CLI `render stage canvas`, `render stage world`, `render text-style icon` at 1000 ms, 640px | Passed; 1600 red, 3882 green, and 1156 red exact-color pixels respectively. |
| `noveltea_domain_tests` | 46 cases passed. |
| `noveltea_text_tests` | 36 cases passed. |
| `noveltea_presentation_tests` | 281 cases passed. |
| `noveltea_ui_tests` (Xvfb) | 90 cases passed. |
| `noveltea_ui_backend_tests` (Xvfb) | 107 cases passed. |
| `noveltea_host_tests` (Xvfb) | 223 cases passed. |
| `noveltea_render_backend_tests` (Xvfb) | 142 cases passed. |
| Registered `native_cli_spatial_reference_g` | Initial run stopped by the exact compiler-identity guard on an uncommitted tree. Passed in 76.77 s after rebuilding the CLI with exact identity `1.0.0:git:c298e1f5cd9bae6db9fd715430ed919817a32de8` (`fixture-g-direct-clean.log`). This checks two equal semantic replays, the retained Dialogue Window image, unchanged authored bytes and zero/half/full/repeated icon renders. |
| Pinned `format-check` | Passed on 902 C/C++ sources. |

The native player also linked in the reused Linux Debug directory. The original
full native target build had not completed its schema certification target at
this checkpoint; the successful individual executable tests and Fixture G do
not establish completion of that build or the full V2 selection.

## Expanded Fixture G checkpoint

Implementation checkpoint: `2982bfacd36b45cec3d56bad47144fa8116b7cac`.
The native build finished all original targets. The following additional
witnesses ran with the reused native CLI/player built from the initial
implementation and the expanded fixture; they are not a substitute for
retesting the eventual exact V2 revision.

| Check | Outcome |
| --- | --- |
| Initial Fixture G repeat | Passed in 61.11 s. |
| Expanded `player-loop` | Passed 12 handled steps, including seen credit surviving load and the rollback barrier. |
| Expanded `dialogue-window-ui` | Passed red/green NVL retention, clear-window removal, and active text retention. |
| Packaged native player witness (`fixture-g-player.log`) | Passed actual ADV, NVL and TextLog icon pixels, remapped physical Continue, seen-only toggle Skip respecting/bypassing a locked pause, and independent persisted Profile settings and progress. The alternate Profile/settings are seeded in a disposable store, not created through the UI. |
| Native authoring contracts, Dialogue/Scene, Project Session, typography, focused preview preparation | Passed. |
| `native_cli_focused_stage_text` | Passed in 83.67 s. |
| Public CLI contract, native player loop, agent tools | Passed in 210.57 s, 11.92 s and 23.37 s respectively. |
| Generated native schema `--check` | Passed (60 roots, 3800 nodes, 44 operations). |
| `native_cli_focused_render` | Timed out at 240.27 s on shared llvmpipe host; not passed and timeout unchanged. |
| Native YAML codec, canonical root flow replacement | Passed targeted regression. |
| Editor/CLI scoped save, rename, reopen, no-op save | Passed with rebuilt native addon and CLI in 9.14 s (`g-editor-roundtrip.log`); no corrective fmt pass needed. |
| CLI Stage rename and reverse rename | Passed; both fmt checks clean, same structured Text UUID, exact original Room reference bytes restored, validation clean. |

The real Editor/CLI round-trip exposed formatting churn in the structured
Message identity map on Stage rename. The opt-in canonical flow replacement
formats that map without touching unrelated source bytes; semantic validation,
comment checks and exact-revision transaction ownership remain in force.

## Authored speech and physical shell checkpoint

Implementation checkpoints: `680f2fcb3` and `635d999de`. Fixture G now enters
Dialogue through a settled Room feature interaction, and a speech laboratory
uses an authored seek, owner-scoped filters, a Voice cue, a speech-reactive
Canvas node and an automatic speaking Character. The radio's loop ends at
450 ms, inside the decoded duration, rather than assuming that a resampled
500 ms source contains exactly 24,000 output frames.

| Check | Outcome |
| --- | --- |
| Previous full native selection (`native-gates.log`) | 14/15 passed, including Feature Lab cold certification (791.52 s) and both presentation readback verifiers. Focused render still timed out at its unchanged 240 s limit. |
| Settled authored player loop and Dialogue Window UI | Passed 13 and seven steps respectively; zero diagnostics, canonical fmt unchanged. |
| Native host, UI, CLI and player build | Passed; the CLI was rebuilt with the exact clean checkpoint identity. |
| Quickload gateway regression (`quickload-gateway.log`) | Passed 16 assertions; gameplay Quickload no longer depends on a stale menu-slot projection. |
| Physical shell witness (`shell-interior.log`) | Hold Skip (seen and unseen), Hide UI and Quicksave/Quickload with seen credit passed before the Text Log jump assertion failed. |
| Physical Text Log jump reproduction (`jump-probe/jump.log`) | A real click on the painted jump button is rejected by `host.input.runtime_ui_input_blocked_by_layout`. The host currently classifies the captured jump as ordinary gameplay input while the Text Log owns mounted Layout input. This is a runtime routing defect, not a missing history target. |
| Authored PCM witness (`audio-final.log`) | Passed all 1,134 assertions, including independent reconstructed PCM, seek, ducking, both retained speech consumers and clean teardown. |

The PCM witness consumes the exported package, real miniaudio backend and actual
RuntimeSession and retained Stage snapshot. Texture handles and extents are
synthetic in this headless geometry witness; GPU speech pixels are not yet
certified. The new shell and PCM tests are registered independently; no timeout
or failing assertion has been relaxed.

## Physical shell, Profile and replay checkpoint

Implementation checkpoints: `0a7eed1c8`, `a068ffab5`, `245dbd561`,
`fe26efbc9`, and `17eb34086`. The history routing correction admits captured
rollback/rollforward only through the active Pause or TextLog shell and
captured jumps only through TextLog. Ordinary modal gameplay remains blocked;
the runtime retains checkpoint admission authority. Fixture G uses authored
Pause and Settings layouts to exercise real shell Profile and preference
callbacks without modifying the production stock layouts.

| Check | Outcome |
| --- | --- |
| Native runtime, player, host and CLI rebuild (`history-routing-build.log`) | Passed. |
| HostInputRouter (`history-routing-tests.log`) | Passed 24 tests, 437 assertions, including unrelated modal input rejection. |
| Physical TextLog jump (`jump-probe/jump-fixed.log`) | Passed; actual mouse input restores the first line and its one-entry history. |
| Full physical shell (`shell-history-final.log`) | Passed Hold Skip, Hide UI, Quicksave/Quickload, TextLog jump and Auto-Advance. |
| Profile shell (`profile-shell-probe.log`) | Passed actual create, rename, preferences, keyboard capture, confirmed switch and independent persisted progression/settings after relaunch. The direct player witness ran against the exported fixture; the new registered CTest still needs its final-revision run. |
| Pause and recorded page replay (`player-invariance.log`) | Passed exact paused pixel equality at different elapsed frame counts, resume, restoration and replay of the recorded physical page advance, and identical repeated semantic traces and screenshots. |
| Editor check (`editor-check-retry.log`) | Passed after formatting two inherited Model-region TypeScript files. |
| Editor full suite (`editor-tests.log`) | 2,803 passed, 292 skipped, three failed: Scene Voice speaker YAML round-trip, narrative Scene link YAML round-trip, and CLI development-wrapper invocation. The first two expose extra restored default fields; the wrapper exited with status 1. |
| Historical benchmark preparation (`baseline-preparation-probe.log`) | Blocked before package creation: the pinned archive retains a verbose bootstrapModule reference rejected by the canonical bare-reference reader. Same-host historical Debug reports exist at `build/reports/spatial-phase5a/w5-historical-matched` in the main checkout. No new timing or parity result. |

The new shell and invariance witnesses used the rebuilt runtime and sealed
CLI identity `1.0.0:git:a068ffab5331f3d9ac4f1768df4da2c5c4e1862d` with
subsequent fixture/script changes. These are component-level evidence, not
an exact final-revision certification. Fixture G now has witnesses for all
six invariance axes; GPU speech-driven pixels remain unverified. The benchmark
needs an audited schema-only conversion of the pinned workload, not a switch
to the evolving Feature Lab or relaxed reader. Its comparator requires Debug
reports; a Release candidate cannot be compared to the existing Debug baseline.

## Canonical source and Editor regression checkpoint

Implementation checkpoints: `d1fe13a36`, `97bf63ec4`, `20c067cd4` and
`8d693509f`. The effective Scene/Dialogue schemas and creation defaults
now agree with sparse source decoding. This preserves strict transaction
preconditions for newly created events, lines, and choice edges; the
authored YAML still omits matching defaults. The native schema generator
produces 60 roots, 3814 nodes and 44 operations.

| Check | Outcome |
| --- | --- |
| Focused YAML round-trip (`editor-default-regression.log`) | 33 passed, 39 conditional native skips. |
| CLI development wrapper (`editor-wrapper-regression.log`) | Passed with the existing Debug native CLI temporarily linked at the expected installed path. The earlier failure was an absent local installation; this is not production closure certification. |
| Editor command-boundary tests (`default-editor-command-recheck.log`) | 53 passed after aligning creation defaults with parsed values. The preceding full run had exposed four structural/field edit regressions. |
| Editor static checks (`editor-final-default-check.log`) | Passed using pinned Node 24.18.0. |
| Full Editor recheck (`editor-final-default-tests.log`) | 2,803 passed, 292 skipped, three failed: the explicit Dialogue default expectation needed updating to the normalized shape; Project Explorer and schema-reference tests timed out at their original 5 s limits during host filesystem activity. |
| Targeted retry (`editor-final-retry.log`) | All 50 tests in the three affected files passed, including the strengthened exact Dialogue default expectation and both formerly timed-out tests. No timeout changed. A clean complete rerun on final native artifacts remains required. |
| Pinned benchmark conversion (`baseline-canonical-audit.json`) | 139 files, 1,154 schema-identified source pointers, every modified parsed value reversibly audited. Historical archive and generated benchmark dialogue/cue remain unchanged. |
| Benchmark preparation/comparator tests (`baseline-preparation-tests.log`) | 12 passed, including wrong-target rejection and idempotency. |
| Static benchmark package (`baseline-canonical-export.log`) | Exported successfully after strict validation, two existing informational hotspot diagnostics only. SHA-256 `c6ef73146cc1c945301152cead80b5a9691def2fba2df6c7c439fd72effee514`. Existing sealed Debug CLI used; not a current-revision timing run. |
| Active benchmark package (`baseline-active-export.log`) | Exported successfully from the identical converted archive with only the pinned generated camera cue added. SHA-256 `0b6225e61198d4f8d300488c04eec50f2955f2ed8b6209a6b455a1c214cbdafb`. This direct probe is not an end-to-end matched baseline runner result. |

The host system-package inventory changed after the earlier native build
(`/var/lib/dpkg/status` modification time 2026-12-12 23:59:23 -05:00).
The existing shared dependency fingerprint guard correctly rejects
reconfiguration (`default-rebuild-config-retry.log`). A separate fresh
configure began rebuilding the newly fingerprinted bgfx closure (817
objects); interrupted before completion to preserve existing build
artifacts. No cache guard was disabled or falsified. Rebuild the final
native and Web artifacts against the current host dependencies before
claiming exact-revision evidence. The historical static/active timing
comparison itself has not been performed.

## Master integration and Web icon pixel checkpoint

Merged master `9f080cd4d6640cc71ac8f559b837c07dc78dc8fd` into the
certification branch at `fbeb231c6` without conflicts, retaining the newer
Model Controller changes. Web icon witness implementation: `d69186ae7`.
The witness exports a disposable Fixture G startup projection using the same
Canvas/World Stages and Dialogue record, so no tooling navigation is needed
in the browser. Reproduce with:

```sh
python3 tests/native_cli/spatial_reference_g.py \
  build/linux-debug/tools/editor_tool/native-cli/noveltea . \
  --web-icon-package build/reports/issue-794/web-icons.ntpkg
NOVELTEA_WEB_SMOKE_ANGLE_BACKEND=swiftshader \
  node scripts/web-player-package-smoke.mjs --build-dir build/web-debug-794-stripped \
    --package build/reports/issue-794/web-icons.ntpkg \
    --fixture-g-icons build/reports/issue-794/web-icons-browser
```

| Check | Outcome |
| --- | --- |
| Integrated Editor check (`integrated-editor-check.log`) | Passed; native schema 60 roots, 3816 nodes, 44 operations; 9992 graph metadata fields verified. |
| Integrated Editor suite (`integrated-editor-tests.log`) | 2805 passed, 292 conditional skips, one schema-generation timeout (30 s unchanged). |
| Isolated schema-generation retry (`integrated-schema-retry.log`) | All nine tests passed, including the timed-out case (19.748 s). |
| Existing native CLI ELF link table | Only libstdc++, libm, libgcc_s, libc and the dynamic loader; no graphics library dependency. This does not replace installed production-candidate provenance verification. |
| Web startup package | Validated and exported with the earlier sealed native CLI. SHA-256 `ed98c37d83fd68dd6b6a831625bdb2f1f8cba69ac8b23ced94f1ca3f0b23e815`. |
| Cached native and Web player icon surfaces | Native Canvas 6400 / World 15622 / Dialogue 256 pixels. Chromium WebGL2 Canvas 6400 / World 15621 / Dialogue 256 pixels. Independent screen regions, tolerance 3 RGB values and stable browser counts; `web-icons-browser/renderer.json` binds browser, package and artifact hashes. |

The cached Debug Web player originally exceeded Chromium's 1 GiB WASM module
limit (1,127,736,695 bytes). A separate copy stripped debug sections using the
pinned Emscripten LLVM objcopy, leaving HTML, JS, data and the original WASM
unchanged. The passing stripped WASM SHA-256 is
`36c5aa6fc8791b7408a09eaa1aeec0d3a2f26fc2125b74aa2d85eb1f3d93c4f6`.
These are compatibility witnesses using older binaries, not the integrated
revision's Web certification. The host is concurrently copying its home
filesystem to a new storage volume. Do not use timing data taken during that
copy as matched performance evidence.

## Physical Voice and rebuilt Web editor-preview checkpoint

Physical Voice pixel witness: `1b188e0f5`. Authored Fixture G preview
comparison: `535fed370480a472f74190ab374cae307d3320a1`, fast-forwarded
into local master. The preview was freshly built at that clean revision;
the native reference CLI and preparation executable were reused from the
earlier integration build. The report binds both native executable hashes
and the freshly built Web artifacts. This is a component parity result,
not the full exact-revision V2 result.

| Check | Outcome |
| --- | --- |
| Physical Voice (`speech-pixel-witness.log`) | Passed: reactive sprite coverage 14,400 pixels, displaced seven pixels during the authored Voice cue; speaking Character 36,380 red pixels, zero neutral green pixels, and exact neutral restoration. Registered separately as `native_cli_spatial_reference_g_speech_pixels`. Existing Debug player used. |
| Fresh Web editor-preview build (`preview-final-build-resume.log`) | Passed at `535fed370`; production preview shaders and WebGL2 runtime compiled. |
| Authored native/Web scrub comparison (`preview-icon-final/report.json`) | Passed at 0, 500, and 1,000 ms with exact repeat-scrub stability. Canvas 6,400/6,400 native/Web icon pixels; World 15,622/15,621; zero unmatched pixels within the existing spatial tolerance. The zero-time masks were both empty. |
| Editor static checks (`final-editor-static.log`) | Passed on Node 24.18.0, including generated inventory, format, lint, and TypeScript. |
| Benchmark preparation/comparator tests (`final-benchmark-tests.log`) | All 12 passed. |
| Motion benchmark preparation (`motion-preparation-probe.log`) | Package export and archive hash, features, Save Contract, Stage mount and asset readback passed; existing empty Room description warning. The three workloads are admissible; timing remains unmeasured. |
| Native repository policy checks (`sealed-native-build.log`) | JSON boundary and dependency isolation, schema version policy and self-tests, C++ dependency compiler flags/link inputs, and pinned clang-format 18.1.8 (902 files) passed. The PCM witness formatting was corrected before the successful check. |
| Exact-revision native domain suite (`final-domain-tests.log`) | Passed: 46 cases, 540 assertions, with the newly linked Debug executable from `535fed370`. |

Reproduce the authored preview witness (substitute the exact-revision
native compiler and preparation paths when available):

```sh
xvfb-run -a python3 tests/native_cli/spatial_reference_g_wasm.py \
  --cli build/linux-debug/tools/editor_tool/native-cli/noveltea \
  --preparation build/linux-debug/tools/editor_tool/noveltea-focused-preparation-certify \
  --web build/web-editor-preview/apps/editor_preview \
  --output build/reports/issue-794/preview-icon-repeat
```

The clean preview WASM SHA-256 is
`809ac4515b1b7c6c55d6736c2ed35f90e645254cab28653446aa1ca4e14a93d9`.
The host dependency fingerprint is now regenerated without disabling the
cache guard. The clean final native certification build has compiler
identity `1.0.0:git:535fed370480a472f74190ab374cae307d3320a1` in
`build/linux-debug-794-refresh`; the production CLI build uses the
checksum-verified r6 shaderc closure. A DevTools-disabled Debug benchmark
is configured in `build/linux-benchmark-debug`, matching the historical
Debug baseline rather than comparing unlike Release and Debug builds.

## Integrated regression and main-checkout handoff

Native Debug, production CLI and Web builds completed from the integrated
runtime revision `535fed370480a472f74190ab374cae307d3320a1`. Subsequent
commits `3ee6730b5` (Web witness acknowledgement), `d5f6e21d0` (Editor
message identity and invalid draft projection), the documentation-only
integration `5d5fd7641`, and `c1d3b5098` (Model Asset Inspector test
timing) do not change the runtime, native CLI compiler or authored fixtures.
The Editor recovery change is verified with its rebuilt Release addon,
not the earlier Debug addon. Retain the applicable evidence rather than
repeat the entire expensive matrix merely because the Git revision advanced.

| Check | Outcome |
| --- | --- |
| Native C++ (`final-*-suite.log`) | All seven suites passed: domain 46, text 36, presentation 282, UI 90, UI backend 107, host 227, render backend 142 (930 total). |
| Native contract/CLI selection (`sealed-native-ctest.log`) | 11 passed, one focused-render timeout, then interrupted during the redundant Feature Lab cold repeat when the worktree was purged. The earlier full Feature Lab cold run passed in 791.52 s; all four native presentation readback tests also passed in that selection (`native-gates.log`). |
| Relocated production focused render (`production-focused-render.log`) | Passed in 204 s with the installed Release CLI. The Debug timeout remains recorded, not reclassified as a Debug pass. |
| Packaged player (`fixture-g-player.log`, `shell-history-final.log`, `profile-shell-probe.log`, `player-invariance.log`, `speech-pixel-witness.log`) | Passed physical input, ADV/NVL/history icons, Profiles and settings, skip/lock behavior, rollback/history, pause/replay and real Voice-driven pixels at the earlier implementation checkpoints documented above. |
| Canonical format and validation (`final-*-fmt.json`, `final-*-validate.json`) | Both Fixture G and Feature Lab unchanged by fmt; Fixture G zero diagnostics; Feature Lab only the two existing informational forms of the intentional custom-board hotspot diagnostic. |
| Web (`final-web-icons-browser.log`, `final-web-smoke.log`, `final-web-audio.log`, `sealed-preview-icon-parity.log`) | Passed real WebGL player icons, sandbox readback, threaded audio and native/Web editor scrub parity. The browser smoke copies strip only WASM debug sections to satisfy the V8 module size limit. |
| Web Profile persistence (`final-web-profile-retry.log`, `3ee6730b5`) | Passed exact 6,588-byte Quicksave restoration and progression after ordinary reload/Quickload. The witness now waits for acknowledgement of the current slot bytes, not a preceding save; independent reload verification remains mandatory. |
| Production CLI (`production-cli-build-resume.log`, `production-cli-closure.log`) | Installed, relocated and smoke-tested; graphics-free ordinary CLI closure passed. The private render worker is separate. |
| Agent Kit (`final-agent-kit/parity.json`) | All 100 generated files, including 24 schemas, match the freshly generated payload and manifest hashes; ACTIVE_TEXT matches the tracked source. |
| Editor (`editor-corrected-check.log`, `editor-corrected-full.log`) | Static checks passed; full native-enabled suite at `5d5fd7641`: 3,000 passed, 98 skipped, one failed (asynchronous Model Asset Inspector popup). Both Stage Text owner identity and invalid localized draft recovery regressions passed. |
| Final Editor failure (`main-model-inspector-fixed-{1,2,3}.log`, `c1d3b5098`) | All three Model Asset Inspector cases passed in three separate reruns after awaiting popup options. This resolves the sole failure from the full run; no further full-suite run is claimed. |
| Repository policies (`corrected-native-policy.log`) | Pinned format, JSON boundary, schema version, production module and C++ policies passed after the addon/Editor fixes. |
| Benchmark package preparation (`final-benchmark-preparation/manifest.json`) | Static, active and motion packages exported by the installed `535fed370` CLI, with the audited canonical YAML conversion and motion package readback. Package provenance and SHA-256 values retained. |

All tracked implementation changes were integrated into `~/dev/nt` before
the isolated worktree was removed. The reports were copied to the main
checkout's `build/reports/issue-794/` (approximately 180 MiB). Worktree-local
executables and CMake build directories were removed, so any new measurements
must use the main checkout's standard preset builds. The existing report
manifests identify the previously tested artifacts and revisions; they are
not evidence for an unmeasured benchmark.

## Main-checkout performance preparation and interrupted attempts

- The main-checkout benchmark now builds successfully in the standard preset.
  Clean compiled revision `484751380d5162b10b9d0cb2134d5eddbf890899`, SHA-256
  `ff0fb50f930888c9e7f5e4d584b3d636b1a03485f4ca40f565f02e53c38ecedd`;
  the six existing tracked documentation/configuration edits were briefly
  stashed for the clean incremental relink, then restored and compared
  byte-for-byte. The untracked document was untouched. Static clean completed
  three trials of 300 frames with p50/p95 54.387/88.078 ms (historical
  59.007/93.053 ms), but 19 of 67 host observations detected another
  `linux-debug` compilation. **Not admissible as a timing pass.** Retained
  raw reports under `build/reports/canonical-yaml-vn-loop-2d-parity-contended/`;
  the next attempt refused to start while compilation remained active.
  No other user's build was interrupted. The exact clean benchmark and the
  three hash-verified packages remain available; the report-only driver
  `build/reports/issue-794/measure-preserved-packages.py` preserves original
  package/compiler provenance and invokes the unchanged Phase 4 comparator.
  The initial measurement command was:

  ```sh
  xvfb-run -a python3 -u build/reports/issue-794/measure-preserved-packages.py
  ```

  The driver refuses dirty builds, mismatched source inputs and package hashes.
  It binds the actual compiled revision rather than the later ledger commit.
- Resumed main-checkout measurements under `build/reports/canonical-yaml-vn-loop-2d-parity/`
  now contain five complete profiles (three trials of 300 frames each).
  Static clean p50/p95 medians are 54.673/88.356 ms versus historical
  59.007/93.053 ms; all 57 host observations were uncontended. Static and
  active diagnostic counters show four spatial passes, zero depth allocations,
  zero unchanged structure/batch rebuilds, and zero controller callbacks or
  transient nodes. Motion diagnostic shows four passes, zero depth allocations,
  zero unchanged structure rebuilds, and at least 63 merged quads. The motion
  workload intentionally rebuilds moving batches. Active diagnostic and motion
  measurements include competing compilation and are completion/counter evidence
  only, not timing comparisons. The active-clean attempt was rejected for
  contention and preserved under `invalid-attempts/`. The resumed driver
  (`main-matched-performance-counters.log`) retained the valid static and
  counter profiles and repeated active-clean after compilation finished:

  ```sh
  xvfb-run -a python3 -u build/reports/issue-794/measure-preserved-packages.py --resume --counters-first
  ```

## Final matched-host 2D parity — PASS

All six profiles completed, with 300 measured frames in each of three
independent trials. Historical baseline revision
`c1c7a9667812106ca9ae496bea812ad50d6c01b7`; candidate benchmark revision
`484751380d5162b10b9d0cb2134d5eddbf890899`, clean Linux Debug, GNU 12.2.0,
DevTools disabled, matching OpenGL/Xvfb graphics metadata. Each of the two
timed clean profiles recorded 57 host observations with no competing jobs.
Active diagnostic and motion profiles were collected during other builds
only for their deterministic completion/counter gates, as in Phase 5A.
No timing conclusion is drawn from their contended frame times.

| Workload | Historical p50 ms | Candidate p50 ms | Change | Historical p95 ms | Candidate p95 ms | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Static | 59.007 | 54.673 | -7.34% | 93.053 | 88.356 | -5.05% |
| Active | 59.503 | 54.957 | -7.64% | 94.049 | 88.854 | -5.52% |

The unchanged +5% p50 and +10% p95 thresholds pass. All three workloads
have at most four spatial passes, zero depth allocations, one color
allocation, zero unchanged structure rebuilds, and zero idle Controller
callbacks or transient nodes. Static and active have zero unchanged batch
rebuilds; the motion workload's intentional moving-batch rebuilds are
excluded by the existing gate, and its minimum merged quads is 63.
All required diagnostic counters have 300 snapshots per trial.

The first final comparator invocation rejected the two Dialogue source
hashes: the canonical benchmark generator had emitted a scalar plain-inline
TextContent instead of the original nested wrapper. The repaired generator
restores the historical literal and lets the existing schema adapter perform
the conversion. For already-measured canonical reports, the comparator
accepts only the exact historical and canonical template hashes, including
the unchanged active cue, with the canonical migration mode. Independently
running the adapter on the original historical static and active Dialogue
files produced **byte-for-byte identical** prepared candidate files; the
only converted path was `/data/blocks/0/segments/0/text`. The original
manifests and package digests were not rewritten. All 13 comparator and
preparation regression tests passed, including rejection of changed cues
and missing canonical projection provenance.

The final Phase 4 comparator returned `passed: true, failures: []`.
Evidence under `build/reports/canonical-yaml-vn-loop-2d-parity/`:
`manifest.json`, all six raw reports, host observations, preserved
`invalid-attempts/`, `dialogue-provenance-proof.json`, and
`phase4-gates.json`. Gate report SHA-256
`4b5874024bfc12c183ddce5ab7f109eb9bded5535045593b9cada1ec1585ba1a`.
Supporting logs: `build/reports/issue-794/final-comparator-regression.log`,
`dialogue-provenance-proof.log`, and `final-matched-comparator.log`.

## V2 disposition

The integrated Phase 5C runtime, canonical YAML, Fixture G, Feature Lab,
Editor, Web/WASM, Agent Kit, CLI closure, policy and matched-performance
acceptance evidence is complete. Prior applicable runtime evidence was
reused rather than repeating the cold Feature Lab suite. The recorded Debug
focused-render timeout was not a Debug pass; the installed optimized CLI
completed the identical relocated witness. The corrected full Editor run
had one Model Asset Inspector synchronization failure; its focused repair
passed three consecutive runs. No additional all-green full Editor or
exact-final-revision exhaustive native run is claimed. The final changes
after the benchmark revision affect only the certification driver/comparator
and documentation, not the measured engine or authored packages.

Accept ADR 0014 and close #794. Full cross-platform packaged qualification,
hardware audio soak and human sign-off remain at the V3 boundary.
