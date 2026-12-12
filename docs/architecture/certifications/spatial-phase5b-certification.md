# Spatial Phase 5B V2 integration certification (#776)

**Status: Accepted 2026-12-11 (V2, #776).** Certified implementation:
`71cbab7f79d9364a8ac7cfdf2ca4b078fc6b3360`. ADR 0012 is accepted.
This certification does not accept Phase 5C Reference Fixture G or V3 release qualification.

## Provenance

- Starting implementation: `1d3de6a18c56599c09446c31c348a7a81a8a78ac` (local
  `master` checkout, with #776 changes applied on top).
- Integrated Phase 5A rollback witness: `8c2c9ae069fc1cb6c7e3dc0a838f26e1518a61ff`.
  `git merge-base --is-ancestor 8c2c9ae06 HEAD` succeeded before the #776 changes.
- #774 and #775 were closed before work began.
- Native build directory: `build/phase5b-debug`, configured on the same Linux
  host with `VCPKG_ROOT=$HOME/dev/vcpkg cmake --fresh --preset linux-debug
  -B build/phase5b-debug -DVCPKG_INSTALLED_DIR=$PWD/build/phase5b-debug/vcpkg_installed`.
  The existing `linux-debug` build was rejected because its shared dependency
  fingerprint had changed; it was not used as evidence.

## Invariance axes

The initial joint semantic fixture is the `[phase5b][rollback]` case in
`tests/script/typed_runtime_session_tests.cpp`. It combines a Session-owned
radio loop, Session/Scene bus-filter precedence, a Scene filter on the
Session-owned instance, range changes, seeks, transient UI audio, Save/Load,
and Rollback/Rollforward. Its presentation port is a fake; it is not a PCM
reconstruction oracle. The independent native and portable browser DSP probes
do not by themselves satisfy the six-axis joint gate.

The semantic witness now passes (81 assertions). Loop creation and seek must
be separate instructions: the first publishes desired state before the seek
queries it. The fixture advances the runtime to each captured checkpoint
instead of assuming that a single dispatch settles the Scene. Both rollback
directions and disk-slot restore preserve the exact owner-qualified filters
and loop overrides without resubmitting seek/UI operations or restoring
the initial-only `start_ms`.

| Axis | Joint evidence |
| --- | --- |
| Save/Load | Native PCM reconstruction passes with all five owner declarations, Dialogue winner, localized loop and clean disposable mixer history; the retained Stage witness restores neutral speech-driven geometry. |
| Rollback/Rollforward | Dialogue winner and Current Room fallback survive replacement, with lower owner declarations retained and exact PCM. |
| Replay across cadences | Passed in the expanded native fixture: live recording at 5 ms, replay at 20 ms, recorded physical EOF completion and byte-identical authoritative save-state encoding. |
| Skip | Passed: semantic FastForward on an authored text boundary snaps a 1,000 ms Music low-pass ramp; immediate PCM attenuation and the following awaited Voice EOF completion are checked. |
| Pause clocks | Passed: actual PCM ducking hold/release advances during gameplay pause; retained Stage gameplay position and signal-driven speaking track freeze, unscaled position responds to unpaused Voice, and Always retains its authored animation clock. |
| Static scrub and CLI render | Passed: combined live mixer/retained Stage static scrub and separate authored CLI two-clock and Character speaking-track pixel witness. |

### Physical checkpoint reconstruction

The native `[phase5b][rollback][audio]` host test drives real RuntimeSession
Save/Load and Rollback/Rollforward through RuntimePresentationBridge,
RuntimeAudioAdapter and cooperative miniaudio. It localizes a streamed radio
asset, checks inherited and explicit loop ranges and owner-qualified filters,
changes a loop range and seeks, and dirties active DSP and Voice ducking/speech
state before replacement. Each restored second of stereo PCM is compared from
sample zero against a separately initialized mixer with the expected physical
asset, range, and immediate DSP targets (maximum absolute error < 0.0001).
The test also checks Voice retirement, speech reset and zero backend errors
or stream underruns. The expanded witness establishes an actual Room visit
inside the Scene, declares Session (2200 Hz), Named Room (1800 Hz), Current
Room (1200 Hz), Scene (600 Hz), and Dialogue (300 Hz) low-pass filters, then
returns from Dialogue and removes Scene's filter. Save/Load and rollback
restore the Dialogue winner and inherited localized loop; rollforward
restores the Current Room winner and explicit loop range. The five-owner
reconstruction run passed 798 assertions (`nt776-owner-pcm4.log`).

The same fixture now records a Lua `audio.play_and_wait` Voice, advances
the actual PCM mixer at 5 ms cadence, seeks the active Voice beyond physical
EOF, requires the single expected clamp warning, and polls the production
bridge for the causal completion. A fresh replay at 20 ms cadence consumes
the two recorded seek receipts without applying a physical EOF seek and
remains blocked until the recorded completion input is delivered. Both runs
resume Lua, set the same authored property, reach the fourth checkpoint
with no presentation barriers, and encode byte-identical authoritative save
states. The complete native witness passed **1,042 assertions**
(`nt776-replay-host5.log`). The synthetic frame loop must both flush newly
accepted operations and poll physical audio completions; earlier failed
fixture runs omitted one of these phases.

The next expansion measures the Music filter's in-flight 1,000 ms ramp,
dispatches semantic FastForward, and requires attenuation below one
percent of the dry PCM carrier within the first measured post-snap window.
The next awaited Voice must complete at physical EOF. During gameplay
pause, a separate unscaled Music measurement carrier proves the authored
ducking hold and release continue in audio-engine time. A paused gameplay
Voice is excluded from Speech Signal while an unscaled Voice remains
eligible. UiSound PCM is compared against an independently initialized
dry mixer while the other buses are filtered/ducked and muted for
measurement; the comparison uses the same sample-error tolerance.

The same test mounts a synthetic retained Canvas Stage using real
`StagePresentationBackend`, with two speech-reactive position drivers and
two lowered Character speaking sprite tracks (Voice and Always).
Color-only resource resolution is synthetic, not the renderer's geometry
or clock evaluation. Actual mixer signals drive the Stage's sampled
geometry. The paused gameplay offset and speaking width hold, the
unscaled offset responds to a separate Voice and Always advances.
Restoring the visual revision clears speech-driven offsets and the
signal-driven speaking pose; a fixed preview ignores both live signals
at repeated timestamps and neutralizes both speaking tracks. The Stage
is mounted explicitly at the realization seam; the authored compiled
project exercises the audio/checkpoint flow, not Character cast lowering,
which is independently exercised by the render backend suite.
The integrated witness passed **1,422 assertions**
(`nt776-joint-visual.log`). Its final expansion also dirties disposable
UiSound before rollback (all transient voices must retire), samples the
retained Stage during both replay cadences, and verifies that the physical
Voice is still eligible in replay before the recorded EOF completion is
delivered, whereas it has already retired in the live recording.
The final joint witness passed **1,461 assertions**
(`nt776-joint-final.log`).

The focused Stage speech test now deliberately supplies nonzero speech while
scrubbing a fixed sample in both clock domains. Character speaking tests
verify that fixed previews ignore live Voice samples in every sync mode
without suppressing non-speech authored blinking. Both tests passed (212
assertions, `nt776-speech-static2.log`). The new registered
`native_cli_phase5b_static_render` Python test renders an authored Stage with
and without two speech-reactive drivers; the complete RGBA pixel buffers are
equal at 125, 750, 0, and 125 ms. The test uses a fresh Project copy and the
actual staged native CLI worker (`nt776-static-cli2.log`); the registered CTest
also passed in 14.85 seconds (`nt776-static-cli-ctest.log`).

The test caught two disposable-history leaks: pinned miniaudio's biquad
cache-clear implementation resets only channel zero; and the bus pitch
resampler retained a predecessor sample. The repair clears every preallocated
biquad channel and coefficient tick, and bypasses pitch resampling on fixed-rate
bus groups (voice pitch processing is retained). The original audio-loop
oracles now account for one rather than two frames of startup latency.
With both fixes, the combined `[phase5b],[audio-loop]` run passed **8 cases,
4,912 assertions**. The separate all-channel-only experiment still failed
three exact PCM comparisons; no tolerance was relaxed.

## Device-free idle DSP

`cmake --build build/phase5b-debug --target noveltea_host_tests` succeeded;
`build/phase5b-debug/tests/noveltea_host_tests '[phase5b]' --reporter compact`
passed the original idle probe (630 assertions, one case) on the initial #776
working tree. Each sample rendered 20 seconds of PCM.

| Condition | Wall time | HPF / LPF / reverb processed blocks |
| --- | ---: | --- |
| Dry | 75.945 ms | 0 / 0 / 0 |
| Active | 868.834 ms | 2800 / 2800 / 2800 |
| Cleared | 77.442 ms | 0 / 0 / 0 |

The counters instrument actual stage execution only in the cooperative
device-free backend. They establish zero inactive filter DSP work, not zero
audio graph traversal overhead or a statistically matched timing equivalence.
The separate #653 matched-host 2D workload (which disables audio) remains due.

The subsequent native run including the portable Web PCM witness passed both
`[phase5b]` host cases (631 assertions). Dry/active/cleared timings were
124.926/1259.350/106.795 ms for the same 20 seconds of PCM; counts were
unchanged. The portable witness reported ducking gain `0.921 -> 0.200 ->
1.000` and passed the active-filter/pre-filter Voice RMS checks. The timing
variation illustrates why these samples are not a matched-host performance
qualification.

## Feature Lab accounting

- Updated `sound-desk-flow` to assert the exact Scene-owned 400 Hz low-pass on
  Session music, its removal, retained music identity and removed right
  Ambience identity. Existing scene notification and logical flow checks remain.
- Existing `sound-desk` / `mix-and-duck` listening scenarios and
  `sound-desk-ui` catalog launch witness remain useful; no new media required.
- Physical decoder position, filter history, RMS, ducking shape, replay cadence,
  and neutral static render are automated oracle responsibilities, not claims
  based on logical Feature Lab expectations or manual listening instructions.
- Native CLI validation of an isolated cold Feature Lab copy passed with zero errors
  and two informational diagnostics for the deliberately target-less hotspot.
  The sealed development CLI then ran the isolated Feature Lab copy: **44/44
  passed**, zero failed, blocked or error, including `sound-desk-flow` with the
  new owner-qualified expectations. The only diagnostic was the existing
  target-less hotspot informational message. Report: `nt776-lab-current-suite.json`.
  This is a cold runtime-cache Test-suite run, not the separate relocated cold
  package certification. The pinned implementation archive was independently
  validated and run on the commit-identified CLI with pinned FFmpeg. All 44
  Tests again passed, with zero failed, blocked or error; the runtime-cache
  status was `miss` and the generation was published. Reports:
  `nt776-pinned-lab-validate.json`, `nt776-pinned-lab-suite.json`.

## Other gates

| Gate | Status |
| --- | --- |
| `pnpm -C editor run check` | Passed after correcting a pre-existing record-ID stringification lint warning in the Phase 5B editor certification script. |
| Native module-boundary, JSON-boundary and schema-version policy | Passed on revised working tree, including checker self-tests. |
| Native host and Lua/runtime executables | 223/223 host cases (26,533 assertions on the pinned implementation); 263/263 Lua/runtime cases (8,766 assertions). Domain 40/40 (498 assertions), runtime 126/126 (3,353), presentation 275/275 (66,175), render backend 138/138 (4,205). All 1,065 individual registrations of these six suites passed again in the pinned CTest run. |
| Native CLI | Audio-loop validation CTest passed; configure link-closure guard passed and `ldd` showed no graphics or audio device dependencies. The initially unsealed CLI correctly rejected Test execution; the sealed development rebuild passed all three audio-loop, player-loop and voice-package CTest witnesses. |
| Editor Vitest | Full default selection: 2,785 passed, 286 skipped, zero failures/unhandled errors (346 passed files, 18 skipped). Supplemental real-native runs cover 277 previously conditional cases: 3,062 distinct passing cases and nine explicitly accounted conditional skips, no unresolved failures. |
| Extended Web/WASM smoke and player/preview build | Threaded Emscripten player, sandbox and optimized editor preview builds passed; extended Chromium smoke passed (browser-device notification Voice plus actual cooperative WASM PCM DSP, ducking and RMS). |
| `cxx-policy` and final formatting | Passed on revised working tree (872 files checked with clang-format 18.1.8). |
| #653 matched-host parity | Passed on pinned implementation `71cbab7f7`; unchanged Phase 4 comparator, zero failures. |

The portable smoke exercises active HPF/LPF/reverb, pre-filter Voice RMS and
ducking attack/hold/release using the same miniaudio backend in a deterministic
noDevice run, in addition to the pre-existing browser-device notification
voice test. It does not claim DSP verification on a physical browser audio
device.

### Web/WASM qualification (2026-12-11)

Reused `build/phase5a-web-player` with `web-debug`, Ninja, threaded runtime,
player and sandbox enabled, host tools and editor viewport disabled, and
`NOVELTEA_PREBUILT_SHADER_ASSET_ROOT=$PWD/build/web-editor-preview/generated-assets`.
The first compile found two missing designated-field initializers in the new
portable smoke under Clang `-Werror`; default construction now initializes
all playback fields. After linking, the first browser smoke exposed a missing
demo project in the reused player-only CMake cache. Explicitly setting
`NOVELTEA_PROJECT_ASSET_SOURCE=$PWD/apps/sandbox/assets` and rebuilding
corrected the staged assets. Both player and sandbox linked successfully.

`node scripts/web-audio-smoke.mjs --build-dir build/phase5a-web-player
--expected-mode threaded` passed. Raw logs: `nt776-web-config.log`,
`nt776-web-build.log` (initial compiler diagnostic), `nt776-web-retry.log`,
`nt776-web-assets-config.log`, `nt776-web-assets-build.log`, and
`nt776-web-smoke-retry.log`. WASM SHA-256 identities:

- Player: `9a2397ca52114c09647e7b20526655b2fad5bb0dfa288cfaaeb2350eec7c450e`.
- Sandbox: `0a34489c633fe6e84f66d3ae557da6d3408f7536ae76b9198b23905ddaef659c`.

This is a development build of the #776 working tree on `1d3de6a18`;
the native fixture and CLI test edits made afterward do not affect the
Web player/sandbox runtime sources.

The actual optimized threaded editor preview was subsequently configured with
`cmake --preset web-editor-preview` and built with
`cmake --build build/web-editor-preview --target noveltea-editor-preview`
on pinned implementation `71cbab7f7`. Both configure and build passed;
logs: `nt776-web-preview-config.log`, `nt776-web-preview-build.log`.
`build/web-editor-preview/apps/editor_preview/index.wasm` SHA-256:
`bb83e8d5a39337ba6a46325de1f492717ae826525d32b095ad23fd9156dab9ed`.
Emscripten reported its pthread/memory-growth performance and experimental
SDL3 port warnings, not build failures.

### Regression reconciliation (2026-12-11)

The first full Lua/runtime executable failed an inherited detached locale
catalog test: `b5f07f8bc` intentionally retains inline catalogs for later
profile locale selection. The detached witness now declares its reloadable
catalog path, and a separate inline-catalog test verifies the intended
retention. Production catalog behavior is unchanged. The full executable
passed after rebuilding.

The initial Editor runs had three 5-second timeouts and a deferred CodeMirror
range-measurement exception. The jsdom test setup now supplies empty Range
geometry when missing. The remaining full-schema generation timeout did not
reproduce in isolation (9/9 tests; affected case 1.726 seconds); its 30-second
allowance now matches the neighboring full-generation reproducibility test.
`pnpm -C editor exec vp test run --maxWorkers=4` then passed, and
`pnpm -C editor run check` also passed on the revised test setup.

The combined native policy run exposed an inherited #773 JSON-boundary
classification gap: the existing editor playback expectation/report adapter
uses JSON explicitly. The checker now recognizes that exact adapter source,
with a positive checker fixture and documented ownership; no runtime-state
exception or blanket exemption was introduced. The combined policy and
formatting rerun passed. The final test-source edit adds an explicit non-null
assertion before dereferencing the restored loop; the executable counts below
are from the preceding successful build, before that assertion was added.

Raw logs are retained under `build/reports/spatial-phase5b/`:
`nt776-host-suite.log`, `nt776-script-checkpoints.log`,
`nt776-script-suite-retry.log`, `nt776-vitest-final.log`,
`nt776-editor-final-check.log`, `nt776-schema-isolated.log`,
`nt776-idle-probe.log`, `nt776-joint-host.log` and
`nt776-policies-final.log`.
Test executable SHA-256 identities:

- Host: `e646a953631d36d29b0812205705d864679448909b32329759c6582753ec727a`.
- Lua/runtime: `f2707953381aef5eb3aa1e5de29ddc459c73211b83992730773ec0aa6cc41af3`.

Additional raw reports: `nt776-domain-suite.log`, `nt776-runtime-suite.log`,
`nt776-presentation-suite.log`, `nt776-render-focused.log`, `nt776-cli-loop.log`,
`nt776-lab-validate.json`, `nt776-stereo-reset-tests.log` (partial fix, failed),
and `nt776-stereo-bus-tests.log` (combined fix, passed). The final idle probe
reported 56.319/832.274/56.290 ms dry/active/cleared with 0/2800/0 processed
blocks per filter stage. This still does not replace matched-host #653 evidence.

Post-fix native evidence is retained in `nt776-host-post-fix.log`,
`nt776-render-post-fix.log`, `nt776-script-post-fix.log`,
`nt776-cli-sealed-tests.log` and `nt776-policies-post-fix.log`. The rebuilt
native CLI and player used the explicit development identity
`dev:phase5b-1d3de6a18c56-12e01a2bf7b243d2220d` (source diff SHA-256
`12e01a2bf7b243d2220de6e2fdd79c355400f20b0f7467cd87543f2ebc0f41a8`);
see `native-identity.txt`. This is not a clean-commit release identity.
CLI SHA-256: `71fa9f9401f0a6340b824bff05fa0bbd4dac1bee7634e6f52b0268edf050f10f`.
Host SHA-256: `f492cd5239c622013af4c6dcb54ffada5b73015e2b85bd44d6cdcbde195894d0`.

### Pinned implementation and expanded native qualification (2026-12-11)

Implementation revision `71cbab7f79d9364a8ac7cfdf2ca4b078fc6b3360`
contains the completed six-axis joint witness (1,461 assertions) and all
audio runtime fixes; the integrated #763 revision is an ancestor. The
full host executable passed 223 cases and 26,533 assertions under Xvfb
(`nt776-pinned-host.log`, executable SHA-256
`470ec753ee72e4ff9dadb6911f8516baf58227ffa35cd5cf12b2c8971c427c74`).
The clean tracked-source benchmark and native CLI were built with
`NOVELTEA_NATIVE_CLI_BUILD_IDENTITY=git:71cbab7f79d9364a8ac7cfdf2ca4b078fc6b3360`.
Benchmark SHA-256 `44bef598afeb2a493e1a4fe1a59f2c75fce377788462f1e9b703b7d20fdd695f`;
CLI SHA-256 `f87ef250065bfc028773514e4e89c6c6fee8596c4d628fe256685d10098108ad`.
The policy targets, format check and configure-time CLI dependency guard
passed on this revision. The clean historical same-host comparison data
is `build/reports/spatial-phase5a/w5-historical-matched`; the candidate's
first preparation-only run failed because the pinned FFmpeg was not on
the tool path, so no timing result is claimed. The corrected invocation
uses `NOVELTEA_FFMPEG=$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg`.

With the corrected pinned media tool, preparation succeeded for the static,
active and 64-quad motion packages. The clean Debug benchmark ran all six
profiles on the same host (Xvfb, OpenGL 4.3, GNU 12.2.0, 1280×720, fixed
1/60 s, 300 measured frames × three trials, no warmup, audio disabled).
No build or project Test suite overlapped the measurements. The unchanged
`scripts/spatial-2d-baseline.py` `check_matched_baseline(..., phase4=True)`
accepted the reports against historical `c1c7a9667812106ca9ae496bea812ad50d6c01b7`.
All graphics, compiler, fixture and timing provenance checks matched.

| Workload | Historical p50 / p95 (ms) | Candidate p50 / p95 (ms) | Relative change |
| --- | ---: | ---: | ---: |
| Static | 59.007 / 93.053 | 60.416 / 94.307 | +2.39% / +1.35% |
| Active | 59.503 / 94.049 | 60.151 / 94.789 | +1.09% / +0.79% |

Both clean timing workloads meet +5% p50 / +10% p95 limits. Static and
active diagnostics report zero unchanged structure/batch rebuilds; all
three workloads have four passes, one color allocation, zero depth
allocations, zero idle Controller callbacks and transient nodes, with 300
counter snapshots per trial. Motion merges at least 63 compatible quads.
`phase4-gates.json` has `passed: true` and an empty failures array. All raw
reports, package hashes, build provenance and comparator output are retained
in `build/reports/spatial-phase5b/nt776-candidate-preparation-ffmpeg/` and
`nt776-matched-benchmark.log`. This qualifies audio-disabled 2D frame parity
only, separately from the noDevice active/idle DSP measurements.

The actual Electron smoke passed Scene, Dialogue, Stage and Test authoring,
Undo/Redo, native validation, exact scoped YAML serialization and reopen
(`nt776-editor-ack-smoke.log`). Its first run attempted Undo before the
DurableStageInput native acknowledgement (`nt776-editor-pinned-smoke.log`).
The smoke now waits for the input to be enabled as well as displaying the
expected value, rather than equating the displayed draft with a committed
edit. No editor production behavior changed. The broader native-addon
Vitest selection initially failed `native-editor-candidate-ipc.test.ts`
without the pinned FFmpeg environment and was interrupted after a Save
worker remained CPU-bound for over seven minutes. The isolated IPC retry
with the pinned FFmpeg passed (54.12 seconds), and all 38 Save/recovery cases
passed in four non-overlapping bounded batches (10 + 10 + 10 + 8).
The exact pinned Feature Lab archive also validated and passed its full
Test-suite rerun (44/44, cold runtime cache).

### Pinned native and Editor regression reconciliation

The native CTest inventory selected every registration belonging to
`noveltea_domain_tests` (40), `noveltea_runtime_tests` (126),
`noveltea_presentation_tests` (275), `noveltea_script_lua_tests` (263),
`noveltea_host_tests` (223) and `noveltea_render_backend_tests` (138),
plus native authoring contracts, public CLI contract, audio-loop validation,
player loop, Voice package, Stage Activity, and Phase 5B static render.

```sh
NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg" \
  xvfb-run -a ctest --test-dir build/phase5b-debug \
  --tests-from-file /tmp/nt776-relevant-ctest.txt --output-on-failure -j 6
```

**1,072/1,072 registrations passed, zero failures or skips**, in 187.75 s.
The registration inventory and detailed native output are retained in
`nt776-relevant-ctest.txt`, `nt776-pinned-native-ctest.log` and
`nt776-pinned-native-ctest-details.log`. In that run, the idle DSP probe
rendered 20 seconds of PCM per condition: 56.690 ms dry, 892.761 ms active,
59.029 ms cleared; active blocks 2,800 per stage, inactive blocks zero.
These counts prove no inactive filter algorithm execution; the measured
wall times include non-DSP audio graph traversal and host scheduling.
The selected registrations are the affected runtime/graphics/CLI regression
scope, not a claim to have repeated every unrelated platform, media-cache
mutation or release-package registration from Phase 5A. In particular,
the full relocated `native_cli_feature_lab_cold` package/interrupt/cache
matrix was not repeated; the Phase 5B cold authored Test suite and separate
native Voice package, CLI contract and benchmark package admissions passed.

The CLI static-render witness was subsequently strengthened with a real
authored Character and mounted Stage cast. Its neutral green face and the
red reference sprite must both appear; the speaking track would replace
the face with blue or hide it. Two speech-reactive position drivers and
Voice/Always speaking modes produce exactly the neutral RGBA buffer at
125, 750, 0 and 125 ms in `noveltea render room`. The unchanged pinned
CLI passed the strengthened registered test in 43.51 s
(`nt776-character-cli-static3.log`). Initial fixture-only failures (wrong
Character clock spelling and absent cast in standalone Stage preview)
were corrected; the visible Room cast is the actual Character render path.

Additional Editor parity/preview runs enabled the pinned native addon,
schema, YAML, Room Map/session and focused-preview certifiers, native CLI
and FFmpeg: 169/169 tests passed, no skips
(`nt776-pinned-parity-vitest.log`); native alpha encoding passed 3/3.
The completed files in the original native-addon run, the isolated IPC
retry, the four Save/recovery batches, and the parity/alpha runs are
merged with the full default Vitest selection by test file, counting
overlapping passes only once. The resulting `nt776-editor-coverage.json`
accounts for 3,062 distinct passing tests and nine declared skips out of
3,071, with no unresolved failure. The skips are three platform release
template qualifications, two transparent-video tracer qualifications
(native video executable and stress mode), one transparent-video opt-in
qualification, one renderer graph benchmark, one thumbnail stress run,
and one user-supplied recovery checkpoint. None is an audio/DSP or
Phase 5B semantic witness. The final `pnpm -C editor run check` passed
format, lint (zero warnings), and TypeScript checks
(`nt776-pinned-editor-check.log`). The Editor smoke synchronization and
strengthened CLI fixture are test-only changes on top of the pinned
implementation; they do not affect the measured engine or CLI binaries.

## Final V2 disposition and V3 deferrals

All six joint invariance axes, the relevant assembled native and Editor
regressions, cold Feature Lab Tests, threaded Web/WASM builds and audio
smoke, matched rendering parity, inactive DSP execution probe, and policy
and CLI link-closure gates pass. The final test-only follow-up strengthens
the static CLI and editor acknowledgement witnesses without changing the
certified implementation binaries. Direct standards and specification
review found no outstanding correctness or policy violation: the mixer
reset remains private to the miniaudio backend, the execution counters are
cooperative noDevice-only, and the fixed-rate group change does not alter
voice pitch behavior. The large joint host fixture deliberately retains
one lifecycle for the interacting invariance axes; the authored Room
render additionally exercises Character lowering. The scope and skipped
opt-in qualifications are accounted for above.

The implementation checkout is `master`, the current integration branch
following the prior spatial branch merge. The original ticket names
`refactor/spatial-presentation`; no branch promotion is implied by this
ledger. ADR 0012 and the roadmap record the certified implementation SHA.

Desktop/Web/Android physical audio-device latency/glitch soak matrices and
release package distribution checks remain deferred to V3. Reference
Fixture G remains the separate Phase 5C convergence gate.

## Parent #768 review corrections

The post-certification review of `13a6c9d2a` identified two Editor-only defects.
The waveform inspector trusted a nonzero FLAC STREAMINFO sample count as an
allocation bound; a 66,112-byte file declaring one second actually decoded
360 seconds (138,240,000 Float32 PCM bytes) in Chromium, exceeding the 128 MiB
budget before the original post-decode rejection. The corrected main-process
path uses the existing pinned FFmpeg to stream actual Float32 output under
the prospective reservation and returns only exact-length canonical PCM WAV
bytes at the requesting AudioContext's rate. Excess or unverifiable output is
refused before browser decode, independent of container format. Numeric loop
editing and authorized original-media playback remain available, with a
localized refusal notice. The prospective estimate rounds up complete frames.
No new dependency, project schema, CSP relaxation or native runtime change is
introduced. The tradeoff is a bounded media preparation pass and PCM transport
instead of compressed original bytes for waveform audition only.

Audio Filter authoring labels and the Dialogue Add Audio Filter button now use
the maintained en-US, pt-BR and pseudo translation resources.

Focused V1 review-correction verification on the integrated source:

- Six Editor test files (80 tests) passed with the pinned FFmpeg, including
  valid FLAC and MP3, an actual generated 360-second FLAC whose header
  understates its extent, renderer refusal before `decodeAudioData()`,
  PCM reservation accounting, Scene/Dialogue authoring and locale key parity.
- `pnpm -C editor run check` and `pnpm -C editor run build` passed, including
  TypeScript, lint, format, native schema and bundle policy.
- Real Electron waveform smoke passed: authorized WAV waveform, playback,
  handle drag, Undo/Redo, Test Loop and tab cleanup.
- Phase 5B Electron authoring smoke passed against the pinned #776 native CLI
  and addon: Scene, Dialogue, Stage and Test edits, Undo/Redo, native validation,
  exact YAML serialization and reopen. The first invocation accidentally
  selected the older staged default CLI; explicitly setting `NOVELTEA_CLI`
  to the certified binary resolved its schema mismatch.

These corrections leave the previously certified native binaries and Feature
Lab behavior unchanged; the V2 native and Web matrix was not repeated.
