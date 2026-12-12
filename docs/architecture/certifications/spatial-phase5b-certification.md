# Spatial Phase 5B V2 integration certification (#776)

**Status: In progress; not certified.** ADR 0012 remains proposed. This ledger
records partial evidence, not acceptance of Phase 5B or Reference Fixture G.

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
| Static scrub and CLI render | Passed: combined live mixer/retained Stage static scrub and separate authored CLI two-clock pixel witness. |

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
  package certification.

## Other gates

| Gate | Status |
| --- | --- |
| `pnpm -C editor run check` | Passed after correcting a pre-existing record-ID stringification lint warning in the Phase 5B editor certification script. |
| Native module-boundary, JSON-boundary and schema-version policy | Passed on revised working tree, including checker self-tests. |
| Native host and Lua/runtime executables | 223/223 host cases (26,114 assertions; final expanded fixture, Xvfb, `nt776-host-final-xvfb.log`); 263/263 Lua/runtime cases (8,766 assertions). Domain 40/40 (498 assertions), runtime 126/126 (3,353), presentation 275/275 (66,175) also passed. The old speaking animation fixture was reconciled with live Speech Signal sampling and passed its focused rerun. Full post-fix render backend: 138/138 (4,205 assertions). |
| Native CLI | Audio-loop validation CTest passed; configure link-closure guard passed and `ldd` showed no graphics or audio device dependencies. The initially unsealed CLI correctly rejected Test execution; the sealed development rebuild passed all three audio-loop, player-loop and voice-package CTest witnesses. |
| Editor Vitest | 2,785 passed, 286 skipped, zero failures/unhandled errors (346 passed files, 18 skipped); four-worker run. Conditional native/qualification skips must still be accounted for. |
| Extended Web/WASM smoke and player/preview build | Threaded Emscripten player and sandbox build passed; extended Chromium smoke passed (browser-device notification Voice plus actual cooperative WASM PCM DSP, ducking and RMS). |
| `cxx-policy` and final formatting | Passed on revised working tree (872 files checked with clang-format 18.1.8). |
| #653 matched-host parity | Not certified. |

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

## Remaining acceptance and V3 deferrals

Complete the joint fixture and all V2 gates on the same final implementation
revision, record exact artifacts and results, and only then accept ADR 0012
and record the certified revision in the roadmap. The implementation checkout
for this work is `master`; the ticket's named certification branch is
`refactor/spatial-presentation`. No branch promotion is implied by this ledger.

Desktop/Web/Android physical audio-device latency/glitch soak matrices and
release package distribution checks remain deferred to V3. No V2 requirement
is deferred to V3 by this partial ledger.
