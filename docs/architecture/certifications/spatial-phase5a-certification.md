# Spatial Phase 5A V2 integration certification — #767

Status: **V2 accepted** (2026-12-11), certified implementation revision
`68903b2b913a45a7e7863e60168d18fbe0eb88e2` on `refactor/spatial-presentation`.

This ledger tracks the six mandatory cross-feature witnesses in #767, the final
convergence gate for #758. ADR 0011 is accepted and the roadmap records the
certified revision. This does not promote the integration branch to `master`.
Subsequent Phase 5B changes are not part of this certificate.

## Revision and host provenance

- Starting assembled revision: `f47c3807be96d45be57334ef0c3afb77b75ade51`
  (`refactor/spatial-presentation`, #766 closed).
- Editor gate repairs: `1e9df8cb9880eb17adc015bff369e520704b8453`.
- Feature Lab witness and 44-test cold-suite contract:
  `b89ccea6f3d809f17e10865193fc774189104abf`.
- Host: Linux x86-64, kernel 6.1.0-35-amd64, AMD Ryzen 7 5700G (16 logical CPUs),
  125 GiB RAM, 123 GiB free disk at the end of the run. GCC 12.2.0,
  CMake 3.31.6, Node 24.16.0, pnpm 11.15.0. Node is below the Editor's
  pinned 24.18.0; commands emitted the engine-version warning.
- Direct checkout contained pre-existing Phase 5B documentation changes in
  `CONTEXT.md`, the spatial roadmap, and the untracked ADR 0012. These were
  preserved. No clean-revision native/benchmark evidence is claimed.
- Exploratory native executable and tooling tests were taken from a retained
  workspace at `4eb3bcf81cbdc2bc149f5312cbe5409ad4a6e233`. Binary hashes,
  respectively: `331a66faa26b12f8d7cc19a970ead03869efd92de624312f52bb2ebd09f4e0cd`
  and `0b3b242ac67ddd4753558655410b6b2a4fcd1c9c91ad8df8a500819ea508c21c`.
  Workspace HEAD and binary hash alone do not establish a sealed compiler
  identity; this is exploratory evidence only.

Raw local reports: `build/reports/spatial-phase5a/`. The complete evidence
was also copied outside disposable build directories to
`/home/dev/certification-reports/noveltea/phase5a-68903b2b9/` on the measured host.
All 5,089 files in `SHA256SUMS` were verified; the manifest SHA-256 is
`8801090941f88ed8e9a3f675df82f3a85dae05617d3fb2ece602083cba3c1c3c`.
This preserves the raw reports and matched packages for later reuse, without
committing build artifacts. A report path is not a substitute for its contents.

## Witness matrix

| Witness | Evidence so far | Status / outstanding work |
| --- | --- | --- |
| W1 Profile switch safety and flush recovery | Current Debug host witness exercises cancellation, failed flush/load, retained history and save checkpoint identity, stale input/thumbnail rejection and pending autosave isolation during an active Stage Activity. Repository tests cover registry recovery, deletion publication ordering and restart/retry. Shell confirmation and RuntimeUI Profile projection also pass. | Pass — W1, including the final native regression. |
| W2 Repeated-line Rollback × completed Activity × Profile | Combined typed-runtime witness passes 98 assertions: repeated Dialogue occurrences, failed restore, Activity hold, exact first-visit jump, durable Profile progression, forward-history divergence and isolated replay. Existing host rollback/coalescing and Lab player-loop checks pass. | Pass — W2 at typed runtime, real host/controller and public headless CLI boundaries. |
| W3 Dialogue Window × purpose-aware Voice locale | Expanded mixed Window/child Scene witness passes 276 assertions including Save/Load and current-text-locale rewind/forward without reevaluating Lua; live seen projection and purpose-aware mid-cue Voice resolution pass in UI/host tests. Readiness/prefetch direct variant, missing variant and explicit Source pass 78 assertions; package Source inventory passes 15 assertions. | Pass — W3, including physical package export and real host Voice playback for missing/explicit Source mappings. |
| W4 Input arbitration × active Voice × playback | Tagged host router, audio-adapter/Auto timer, later-page lock, and UI strip tests pass; remap conflict resolution, focus release, Android Back/swipe/DevTools non-collision, seen/unseen Skip, and host generation replacement tested. | Pass — W4 under the existing causal barrier contract: actual Voice during locale/load/profile transitions, active-Voice Rollback rejection preserving state, and stale generation rejection after settled Rollback. See qualification below. |
| W5 Matched #653 parity and long-history budget | Full 100-entry Window at each of 101 retained checkpoints, 100-step backward/forward, deterministic FIFO count/byte eviction and one replacement per coalesced traversal pass twice in Linux Release (11,333 assertions per run). Peak 15,268,017 bytes of 32 MiB, capture p50/p95 1.255/1.985 ms, rewind 1.694/1.833 ms on repeat. Candidate archive static/active package preparation and comparator tests pass. | History budget/coalescing gate passed. Fresh clean historical #653 measurement completed, original package hashes reproduced; clean candidate build and admission pass. Matched #653 gate passed: all counters and static timing passed in the full run; the independently observed compilation overlap invalidated active timing. Uncontended exact-profile retry passed the unchanged comparator. W5 complete. |
| W6 Feature Lab, Web and Editor | Editor checks and all enabled Vitest tests pass; current headless player-loop tests, native policies and CLI link closure pass. Identity-bound Debug CLI passes all 44 authored Feature Lab Tests. | Pass — W6: 44/44 Feature Lab, full relocated cold package/player qualification, Web/WASM reload persistence, full Editor regression, all 1,910 native registrations and policy/link-closure gates pass. |

The recorded functional witness passes below are distinct from final V2
consolidation. Component references alone are not current-binary passes.

## Executed checks

| Command | Result | Report |
| --- | --- | --- |
| `pnpm -C editor run check` | Pass on Editor source corresponding to 1e9df8cb9; zero lint warnings/errors, TypeScript, formatting, schema policy and generation checks pass. | `editor-check-rerun.log` |
| `pnpm -C editor run test` | 345 files passed, 18 skipped; 2,746 tests passed, 286 skipped, zero failed (92.31 s). | `editor-test-rerun.log` |
| Retained `noveltea_tooling_tests '[player-loop]' --reporter compact` | 5 tests, 140 assertions passed; includes disabled-policy and ordinary-headless capture suppression tests. Not current-binary certification. | `player-loop-historical.log` |
| Retained `noveltea --no-daemon --json --project tests/projects/feature-lab test run vn-player-loop-flow` with `NOVELTEA_FFMPEG=$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg` | 13/13 handled steps, all expectations passed on the revised fixture before the preview-only selected-step metadata edit. Existing hotspot info and a stale/missing selected-step warning reported; final fixture explicitly selects `navigate`. | `lab-vn-loop-room-boundary-historical.json` |
| Retained `noveltea --no-daemon --json --project tests/projects/feature-lab validate` | Final fixture validates, with only the existing hotspot informational diagnostics. | `lab-validation-final-historical.json` |
| `cmake --build --preset linux-debug --target help` | Failed: shared vcpkg fingerprint changed; fresh build directory required to avoid stale package discovery. | Configure diagnostic |

The initial Editor static checks exposed missing control and field classification
inventory. After those were repaired, the first full test run had four failures:
a slow classification test, a stale dirty-state expectation, duplicated shared
schema reference, and an export orchestration unit test reaching the installed
native tool.
The repairs classify 14 new tooling-only fields (9,759 total generated schema
fields), classify 1,604 JSX callbacks across 80 modules, share the recursive
State Shape reference with its semantic constraints, include Input Actions in
Project Settings ownership, and isolate the export unit test using the existing
native-tool injection seam. The graph test passed in isolation (2.868 s) but
timed out twice under parallel load; a test-local 15 s timeout accommodates
its independent full-schema oracle, which took 5.286 s in the final run.
No assertion was removed. Native export still needs its independent integration
gate; the mock is not native-export certification.

The initial Lab probe tried to rewind between lines of the pilot Dialogue
called during the Room's `afterEnter` transition. The older executable
rewound to the prior Room and retained Profile credit, but Rollforward was
unavailable (`rollback.target_unavailable`). See
`lab-vn-loop-historical.json`. The checkpoint service excludes stacks with
Room-transition frames from interactive history boundaries; the probe did not
establish a settled Dialogue-to-Dialogue timeline. The committed W6 witness
therefore tests Room history at settled boundaries and Dialogue save/load
separately. This does not resolve or replace the required W2 repeated-line
Dialogue witness. The cold-suite assertions now explicitly require 44 authored
tests, including `vn-player-loop-flow`.

## Remaining certification commands and gates

### Continued native admission and W1 witness (2026-12-11)

The existing `build/issue-762-debug` configuration successfully regenerated with
the matching shared vcpkg fingerprint; no cache bypass or deletion was needed.
The initial native build exposed a stale 26-alternative assertion for the
29-alternative Gameplay Command vocabulary. The repository policy then rejected
the JSON DOM returned from `PreviewHost`. Both are repaired in
`3e7bc609dd657c8fa935dac18f51a17859629737`: the three Profile command variants
are explicitly checked and the preview reply is typed, with its unchanged wire
encoding confined to the existing controller protocol adapter.

The same commit extends the existing modal Stage Activity host fixture, tagged
`[phase5a][profile]`, to exercise pending deferred autosave and thumbnail
capture through cancellation, failed durable flush, failed target data load
and confirmed replacement. Failed attempts preserve the old session, Profile
generation, encoded checkpoint, history snapshot identity/depth/bytes and
pending work; the new store receives neither the old save nor stale thumbnail.
The Profile read remains current after a failed flush and switching back
observes the successfully retried durable value. Existing repository tests
cover active/last deletion ordering, corrupt registry scan recovery with
fallback labels, and failed-flush restart/retry. No new runtime or authored
behavior was introduced by the witness.

Native development build identity:
`dev:phase5a-c80eb974c75b-8a4838cb491a0d60e1fc` (parent revision and digest of
the engine/test diff subsequently committed as 3e7bc609d). The checkout still
had unrelated Phase 5B documentation changes during configure; these were
subsequently committed independently as 131507904 (documentation only).
This is a bound development build, not a clean production release identity.
CLI SHA-256:
`092edcc73bb9c93f057998ade0110c35fab4366f173bc6979cbc01c49db39eda`.
Engine worker SHA-256:
`f383d77c9a8f3849ed6f65e7aed68271953fed837a54fefe09d8e583ac020e1d`.

The following commands used binaries under `build/issue-762-debug/tests/`
unless otherwise specified. Source and build inputs affecting the previously
built domain/runtime/Lua/UI/tooling tests were unchanged by the final Preview
Host repair; their results remain applicable at this revision.

| Command / selection | Result | Raw report |
| --- | --- | --- |
| `noveltea_host_tests '[phase5a][profile]' --reporter compact` | 103 assertions, 1 case passed (both sections). | `w1-host-final.log` |
| `noveltea_host_tests '[profile],[rollback],*PreviewHost exact-exit navigation*,*locale-positioned Dialogue Cues*,*HostInputRouter*' --reporter compact` | 990 assertions, 30 cases passed; includes W1 above. | `host-phase5a-final.log` |
| `noveltea_domain_tests --reporter compact` | 481 assertions, 39 cases passed. | `domain-current.log` |
| `noveltea_runtime_tests '[profile],[rollback]' --reporter compact` | 382 assertions, 17 cases passed. | `runtime-phase5a-current.log` |
| `noveltea_script_lua_tests '[rollback],[profile],*Dialogue Window*' --reporter compact` | 773 assertions, 14 cases passed. | `script-phase5a-current.log` |
| `noveltea_ui_backend_tests '*VN strips*,*ActiveText playback snapshot*,*Dialogue Window*,[profile]' --reporter compact` | 160 assertions, 4 cases passed. | `ui-backend-phase5a-expanded.log` |
| `noveltea_ui_tests '[profile],[rollback],[vn-playback],*ActiveTextPlayback*' --reporter compact` | 100 assertions, 12 cases passed; profile and vn-playback tags had no matches in this target. | `ui-phase5a-current.log` |
| `noveltea_presentation_tests '*Shell profile operations*' --reporter compact` | 26 assertions, 1 case passed. | `presentation-profile-current.log` |
| `noveltea_tooling_tests '[player-loop]' --reporter compact` | 140 assertions, 5 cases passed, including automatic capture disable and disabled project policy. | Focused current build execution |
| `cmake --build build/issue-762-debug --target cxx-policy module-boundary-policy noveltea-schema-version-policy module-dependency-inventory public-header-probes` | Passed after typed preview reply repair. | `native-policy-retry.log` |
| `cmake -DSOURCE_ROOT=$PWD -DMODE=check -P cmake/RunClangFormat.cmake` | All 862 files passed. | `native-format-final.log` |
| `cmake -S . -B build/issue-762-debug -DNOVELTEA_NATIVE_CLI_BUILD_IDENTITY=<identity above>` | Configured; mandatory deferred graphics-free CLI link closure passed. `ldd` lists only standard system libraries. | `native-identity-configure.log` |
| `NOVELTEA_FFMPEG=$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg xvfb-run -a build/issue-762-debug/tools/editor_tool/native-cli/noveltea --no-daemon --json --project tests/projects/feature-lab test run` | 44/44 passed (including `vn-player-loop-flow`), zero failed/blocked/errors; existing hotspot informational diagnostic only. Cache stale due to compiler identity change, rebuilt and published. Not an independent relocated cold/package qualification run. | `lab-current-suite.json` |

These results are focused evidence, not a full native CTest run. At this
point, the W2–W4 combined witnesses, W5 Release timing and matched #653 parity, and the Web
reload witness remain to be completed. The missing historical baseline remains
a blocker; it was not replaced by an unmatched result.

### Continued W2–W4 integration witnesses (2026-12-11)

Test-only revision `799d5746c17a3fb24703809733f90747c3c6dea5` extends the
existing native test fixtures; production code, authored Feature Lab fixtures,
compiler inputs and Editor code are unchanged. The preceding Editor, native
policy and 44-test Feature Lab results remain applicable to those inputs.
The same Debug build directory and host were used as in the preceding section.

W2 combines a looping Dialogue, two distinct line occurrences, two Profile
increments and an unlock, a nested modal Stage Activity and a settled Scene
Text after the outcome. It checks rejected hydration without timeline changes,
pre-entry hold while time advances, first-occurrence Text Log jump, non-rewinding
Profile state, Rollforward to the completed outcome, divergence and isolated
replay using the recording's initial Profile. Early fixture failures were
corrected: locate Dialogue by ID rather than array position, and use authored
Scene Text for the post-Activity capture boundary (a generic wait-input does
not capture a new Rollback entry). The final test passes without an engine fix.

W3 extends the mixed localized/frozen Lua Window fixture to rewind and
roll forward after switching the text locale, with both child Scene visibility
policies. It checks live Profile seen identities and absence of Lua
re-evaluation in the hydrated runtime. The host audio witness now drives the
Auto controller from actual adapter voice-pending and completion state; a
mid-cue voice locale change preserves the active cue and its completion, and
new Voice/SoundEffect requests resolve separately. The existing live seen
projection test is included in the tagged UI backend selection.

W4 extends the later-page presenter test to check that unseen Skip honors
the lock and seen Skip bypasses it, and extends the router's custom Controller
action case to rebind an overlapping key, remove the conflicting binding,
and preserve VN priority. Tagged cases include existing focus-loss release,
Android Back, swipe-up, DevTools non-collision, Skip choice-resume and UI
strip/fallback touch admission. The audio-adapter witness rejects a stale
completed frame after generation replacement and requires a fresh Auto delay.
The actual host replacement test covers rollback/load/profile timer identity;
it does not yet exercise a real active Voice in all of those replacement paths.

Commands below were run from the direct checkout, using the binaries in
`build/issue-762-debug/tests/` and the indicated Catch2 filters with
`--reporter compact`:

| Command / selection | Result | Raw report |
| --- | --- | --- |
| `noveltea_script_lua_tests '[phase5a]'` | 374 assertions, 2 cases passed (W2 98, W3 276). | `w2-w3-final-test.log` |
| `noveltea_host_tests '[phase5a][input]'` | 385 assertions, 8 cases passed. | `w4-host-input.log` |
| `noveltea_host_tests '[phase5a][voice-locale]'` | 54 assertions, 1 case passed (also included in the previous row). | `w3-voice-locale.log` |
| `noveltea_host_tests '*GameHost VN Auto and Skip*,*GameHost coalesces rollback*,*GameHost defers locale-positioned*'` | 336 assertions, 3 cases passed. | `w2-w4-host-generation.log` |
| `noveltea_domain_tests '*resolves audio by purpose*'` | 10 assertions, 1 case passed; existing unchanged binary. | `w3-audio-purpose.log` |
| `noveltea_ui_tests '[phase5a][playback]'` | 32 assertions, 1 case passed. | `w4-ui-playback.log` |
| `noveltea_ui_backend_tests '[phase5a]'` | 123 assertions, 2 cases passed. | `w3-w4-ui-backend.log` |
| `cmake -DSOURCE_ROOT=$PWD -DMODE=check -P cmake/RunClangFormat.cmake` | 862 files passed. | `w2-w4-format-check.log` |

Test binary SHA-256 (Lua, host, UI, UI backend respectively):
`4cbad22769f59f9c2ccd0d24186053352a0128d0b88168028400764e8e45cb5f`,
`66828e5b42dcadb9b3c854c26ac0534ba18d634b578d87e3c168934aea726d21`,
`1870b6a28c0903d9bfde111a6dff3ff5253239b52886d0f8713e6d64d5076a3d`,
`994cfc6811cd674405bbac52c864089a6d1779d2938f25d572e61a296d417343`.

The W2 semantic witness is green; the corresponding combined host/headless
scenario remains to be added. W3 and W4 have passing focused layer witnesses,
not complete end-to-end certification. W3 readiness/prefetch/export, W4
actual active Voice across all replacement paths, W5 and W6 outstanding
gates are not waived. Feature Lab remains covered by the existing 44-test
suite; these test-only extensions introduce no new authorable behavior.
Review: candidate runtimes and their ScriptInvocationPorts have independent
lifetimes; the source timeline remains intact during rejected preparation;
the router test refreshes its catalog span after extending the catalog.
The new coverage does not change public APIs or production ownership.

### Continued W5 long-history and W3 audio admission witnesses (2026-12-11)

Test-only revision `1f58c1926f5d27595b19022e46f560fd16fd8193` adds
`GameHost bounds populated Dialogue history and coalesces 100-step traversal`
(`[phase5a][history-budget][rollback]`). The authored test project contains
220 distinct lines, append Window with `maxWindowEntries: 100`, 32 MiB
budget, and 101 checkpoint slots (100 backward transitions plus the current
checkpoint). The oldest surviving checkpoint is visit 120: all 101 retained
checkpoints therefore contain the full 100-entry Window. The test independently
models FIFO removal from each accounted checkpoint size and checks retained
bytes, cursor depth, oldest retained ID, evicted predecessor and window
contents at every capture. Ten traversals each issue ten queued ten-step
requests and verify exactly one session generation increment per 100-step
hydration, preserved bytes, correct oldest/newest Window contents, and
100 forward/backward entries as applicable. A second generated case uses a
1 MiB budget to force byte eviction before the step cap; the production
default budget and maxSteps are unchanged. Both cases pass in Debug and Release.

Release build reused the previously available `build/linux-authoring-release`
directory; enable the test dependency explicitly rather than bypass a
fingerprint check:

```sh
cmake -S . -B build/linux-authoring-release \
  -DBUILD_TESTING=ON -DVCPKG_MANIFEST_FEATURES=tests
cmake --build build/linux-authoring-release --parallel 12 --target noveltea_host_tests
build/linux-authoring-release/tests/noveltea_host_tests '[phase5a][history-budget]' --reporter compact
```

The local Release configuration remains test-enabled for reproducibility.
Release build completed all 185 steps (`w5-release-build.log`). Host:
AMD Ryzen 7 5700G, 16 logical CPUs, 125 GiB RAM, Linux 6.1.0-35-amd64,
GNU 12.2.0, `-O3 -DNDEBUG`, DevTools/editor viewport off, vcpkg
`x64-linux-authoring-noveltea`. The test uses FakeRuntimeUiHost and the
real GameHost runtime/session admission; it measures host wall-clock
dispatch plus capture/hydration, not rendering or physical storage latency.
Retained bytes are the runtime's structured checkpoint accounting, not RSS.
Nearest-rank p50/p95 use 219 capture samples and ten rewind/forward
traversals; values are observational baselines, not new latency hard gates.

| Run | Peak retained (bytes) | Capture p50 / p95 (ms) | Coalesced rewind p50 / p95 (ms) | Coalesced forward p50 / p95 (ms) |
| --- | ---: | ---: | ---: | ---: |
| Debug, initial full-window run | 15,268,017 | 26.501 / 73.636 | 34.572 / 44.130 | 53.096 / 55.557 |
| Release, first | 15,268,017 | 1.277 / 2.024 | 1.711 / 1.881 | 2.467 / 2.619 |
| Release, repeat at 07:53:55 UTC | 15,268,017 | 1.255 / 1.985 | 1.694 / 1.833 | 2.428 / 2.714 |

All three rows passed 11,333 assertions in one generated test case. Both
Release runs meet the 32 MiB hard gate (45.5% utilization); the 1 MiB
stress case peaks at 1,048,491 bytes, oldest retained visit 215, in all
three runs. The Debug and first Release runs shared the host with builds;
the repeat had no active Ninja build and one-minute load average 3.34.
Raw logs: `w5-debug-populated-test.log`, `w5-release-test.log`,
`w5-release-repeat.log` under `build/reports/spatial-phase5a/`.
The initial 120-line exploratory run also passed, but did not populate
all retained Windows and is superseded by the 220-line witness.
Release host binary SHA-256:
`c441ddcc2fca66eee95ce8b570997dc15b97993063f19cad2b79bca293cc7365`;
Debug host binary:
`37eb82b9d7bc652ed4afb85ef451ca5525592ab94bc6dd25ccc2cf427e18e856`.
These are exact source-equivalent test binaries for the test-only revision;
the checkout contained unrelated untracked research documentation.

Matched #653 parity is still blocked. The retained detached historical
checkout `/home/dev/.devspace/worktrees/nt-d8640301` is clean at
`c1c7a9667812106ca9ae496bea812ad50d6c01b7` but has neither a build
directory nor the required CLI/benchmark binaries. Search of current
build reports and retained worktrees found no `spatial-653*` report directory.
Do not synthesize raw timing samples from the old documentation's summary.
`python3 scripts/test-spatial-2d-baseline.py` passed 10 tests
(`w5-comparator-tests.log`). The following preparation-only probe
successfully exported both archived candidate packages using the earlier
source-equivalent identity-bound Debug CLI at a989bd589 (only tests and
documentation changed after the production repair):

```sh
NOVELTEA_FFMPEG=$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg \
  python3 scripts/spatial-2d-baseline.py \
  --cli build/issue-762-debug/tools/editor_tool/native-cli/noveltea \
  --revision a989bd589 --prepare-only \
  --output build/reports/spatial-phase5a/w5-preparation-probe
```

Actual command used `--revision HEAD` at a989bd589. The manifest records
the `room-stage-v1` pinned transformation and package SHA-256 values
`1d3fcdb2773622463314b17e72e60dde7c565efce4894b20a7c307759ed2e489`
(static) and
`985ff13f8123986b35985c37b359ee799cfded493e38905b4c39dd7179a870a1`
(active). This proves archive preparation/package admission only, not
clean build provenance or renderer counter/timing parity. No original
historical timing report was recreated. A fresh historical CLI/benchmark
build and matched candidate measurement remain required.

Test-only revision `4a1a5337f61cfed4085512becbf5242e21424a0a` extends
the W3 readiness/prefetch witness across three combinations: English
text/Spanish Voice direct variant; Spanish text/Japanese Voice with no
Japanese realization on the shared asset (both resolve Spanish with
distinct Voice/SFX cache kinds); and explicit Japanese Source (Voice
source, SFX Spanish). A separate asset supplies the Japanese variant
required to admit the voice-only locale. The initial invalid fixture
without any Japanese variant was corrected, not waived. The following
focused current Debug tests passed:

| Command (from build/issue-762-debug/tests/) | Result | Raw report |
| --- | --- | --- |
| `noveltea_asset_tests '[phase5a][voice-locale]' --reporter compact` | 78 assertions, one case, all three combinations. | `w3-asset-purpose-retry.log` |
| `noveltea_content_tests '*retains source audio for explicit voice-only Source realizations*' --reporter compact` | 15 assertions, one case, package inventory admission. | `w3-package-purpose-test.log` |

Asset binary SHA-256:
`a92e38296a7f2dc03681853cb29cc1bcc6b64bc9ebb5ad47e1efb0cb5c46a6f1`;
content binary:
`2814e728e8c677ffbaeaf4449944f8deb9e72443539c70ba99ea3a46a22862ae`.
The pinned clang-format 18.1.8 check passed for both modified C++ files.
The physical-export and combined active Voice replacement paths remain
outstanding. No production code changed.

### Continued headless, physical package, Voice and relocated Lab witnesses

Test-only revision `d89b8ac492ec7802eddf7e713ac1d7c5b31e5021` extends the
public native CLI Stage Activity test with a looping Dialogue and two Profile
increments, an unlock, modal Activity completion, Rollback pre-entry hold,
Rollforward and divergent outcome. Two independent executions produce identical
reports. The authored Test input vocabulary has no Text Log jump or candidate
fault injection; those are tested through the typed runtime and host boundary.
The new `native_cli_phase5a_voice_package` CTest exports and reopens two actual
Runtime Package ZIPs with French text, Korean voice-only locale, a shared
Voice/SoundEffect cue asset and either absent Korean mapping or explicit Source.
It checks exact retained audio payloads, mappings and cue-purpose references.
The separate asset with a Korean variant ensures that the voice-only locale is
valid rather than relying on an inadmissible fixture. No production inputs of
the previously identity-bound CLI or worker changed.

Test-only revision `2aef0cb634b756a7e8db293f374aba392049c5d1` shares the
compiled W2 fixture between typed runtime and GameHost. Its optional unrelated
shader references are removed so a graphics-free package without material
assets is admissible. The host runs the actual Stage Controller callback
through key routing, rejects an injected layout-mount failure without changing
the timeline or durable Profile, rewinds to the Activity pre-entry position,
holds it across time advance, jumps to the exact first Text Log occurrence,
rolls forward to the completed payload and diverges. The shared typed-runtime
case retains all 98 assertions, including isolated replay.

The real GameHost/RuntimeUI audio-adapter test uses a deterministic recording
backend rather than a physical audio device. Its two mapping variants preserve
an unchanged playing cue during Voice locale and text locale changes; a real
cue completion followed by the configured Auto delay admits the next line.
The new cue resolves to the French variant or explicit Source respectively.
Load and Profile replacement retire active voices; old-generation Continue and
Voice termination acknowledgements cannot advance the new session. An attempted
Rollback while the Voice is active is deliberately rejected with
`rollback.target_unavailable`: Dialogue Voice is a causal checkpoint barrier
under the existing #763/ADR 0011 contract. The rejected attempt preserves the
session generation, history and voice. After completion settles that barrier,
Rollback is admitted before the Auto delay expires, and the retired generation's
termination acknowledgement is rejected. This is not evidence of an admitted
Rollback while Voice is still playing, nor a change to causal checkpoint policy.

The relocated authored Lab test copies the CLI, engine worker, system assets
and FFmpeg to a temporary install, copies the authored project without its
`.noveltea` cache, restricts PATH to the install, clears Node-specific environment
variables, sets `NOVELTEA_NO_DAEMON=1` and `NOVELTEA_FFMPEG` to the relocated
binary, then executes `xvfb-run -a` with `noveltea --no-daemon --json --project
<relocated-project> test run`. The report has 44 passed, zero failed, blocked
or errors, empty stderr, cache miss (`current-generation-missing`) and successful
cache publication. Wall time 151.512 s. This is an independently cold, relocated
authored suite, not the separate full cold package and player smoke script.

| Command / selection | Result | Raw report |
| --- | --- | --- |
| `ctest --test-dir build/issue-762-debug --output-on-failure -R 'native_cli_(stage_activity\|phase5a_voice_package\|player_loop)$' -j 3` | 3/3 passed, 7.04 s. | `w2-w3-cli-ctest.log` |
| Public CLI Activity/Dialogue/Profile repeated runs | Identical passing reports. | `w2-cli-stage-activity-retry2.log` |
| Public CLI physical Voice package export | Both absent/explicit Source cases passed. | `w3-physical-package.log` |
| `noveltea_host_tests '*active Voice remains occurrence-bound*' --reporter compact` | 922 assertions, one generated case (both mapping variants and three replacement sections). | `w4-active-voice-final.log` |
| `noveltea_host_tests '*restores exact repeated Dialogue visit*' --reporter compact` | 47 assertions passed. | `w2-host-shared-retry.log` |
| `noveltea_script_lua_tests '[phase5a][rollback]' --reporter compact` | 98 assertions passed. | `w2-script-shared-retry.log` |
| `xvfb-run -a noveltea_host_tests --reporter compact` | Entire host executable: 201 cases, 17,866 assertions passed. | `w2-w4-host-full.log` |
| `noveltea_script_lua_tests --reporter compact` | Entire Lua executable: 255 cases, 8,367 assertions passed. | `w2-w3-script-full.log` |
| Relocated cache-free Feature Lab authored suite | 44/44 passed; native CLI source-equivalent to 3e7bc609d. | `w6-relocated-lab-suite.log`, `w6-relocated-lab-suite.json` |

### W6 native package and Web persistence continuation (2026-12-11)

Test-only commits `da4162911ae9502b9174f7a94fe96f20255fde64` and
`5f042d62f92dc3966468c830de342e01d0701730` add the authored Web persistence
fixture and normal-browser reload witness. Production source remains
unchanged from the previous identity-bound native build. The direct checkout
contains unrelated roadmap/research edits, preserved unstaged. No clean
production or matched performance gate is claimed.

The authored fixture runs a Scene containing a Dialogue; Profile counters
`starts`, `visits`, and `resumes` distinguish a fresh session from a restored
Quicksave. Its headless semantic Test verifies non-rewinding progression and
unlock across Quickload. The browser witness observes actual outbound IDBFS
callbacks without invoking its own sync or modifying persisted files; it
requires an acknowledgement covering the exact Quicksave bytes, then checks
normal reload and gameplay continuation through ordinary inputs. On failure,
it now reports observed Profile state, browser errors, and optional screenshot
(`NOVELTEA_WEB_PROFILE_FAILURE_SCREENSHOT`).

Reproduction from this checkout:

```sh
python3 tests/native_cli/phase5a_web_persistence.py \
  --cli build/issue-762-debug/tools/editor_tool/native-cli/noveltea \
  --source-root . --output build/reports/spatial-phase5a/web-persistence.ntpkg
source /home/dev/dev/emsdk/emsdk_env.sh
cmake --preset web-debug -B build/phase5a-web-player -G Ninja \
  -DNOVELTEA_BUILD_SANDBOX=OFF -DNOVELTEA_BUILD_HOST_TOOLS=OFF \
  -DNOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF \
  -DNOVELTEA_PREBUILT_SHADER_ASSET_ROOT="$PWD/build/web-editor-preview/generated-assets"
cmake --build build/phase5a-web-player --parallel 10 --target noveltea-player
NOVELTEA_WEB_SMOKE_ANGLE_BACKEND=swiftshader \
  NOVELTEA_WEB_PLAYER_SMOKE_TIMEOUT_MS=30000 \
  NOVELTEA_WEB_PROFILE_FAILURE_SCREENSHOT="$PWD/build/reports/spatial-phase5a/web-profile-failure.png" \
  node scripts/web-player-package-smoke.mjs --build-dir build/phase5a-web-player-stripped \
    --package build/reports/spatial-phase5a/web-persistence.ntpkg --profile-persistence
```

The new Debug Web player build completed successfully (initial 491/619 actions,
then 128/128 on incremental resume). The existing editor preview build was
not reconfigured. Unstripped WASM size 1,074,142,679 bytes exceeds Chromium's
1,073,741,824-byte module limit, so the unstripped smoke fails during startup.
A separate test directory copies player HTML/JS/data unchanged and uses
`/home/dev/dev/emsdk/upstream/bin/llvm-objcopy --strip-debug` on the WASM
(391 MiB; no production code change). The original remains intact. The stripped
player boots, reports completed startup and initializes the default Profile.
Three browser attempts fail before the required unlock/save/reload sequence:
the rendered title's first action is at (480,248), confirmed by button fill
runs, but a focused delayed click still leaves all three Profile counters at
zero. This is a title/input or gameplay-start admission failure, not yet proof
of an IDBFS durability defect. Investigate the post-click frame and browser
runtime diagnostics before any reload certification. Do not waive this gate.

| Command / selection | Result | Raw report |
| --- | --- | --- |
| Authored fixture validate, headless Test, package export | Passed. | `w6-web-fixture.log` |
| `cmake -DPLAYER=$PWD/build/issue-762-debug/apps/player/noveltea-player -DPACKAGE=$PWD/build/reports/spatial-phase5a/web-persistence.ntpkg -DWORK_DIR=$PWD/build/reports/spatial-phase5a/native-persistence-startup -DXVFB_RUN=/usr/bin/xvfb-run -P tests/cmake/player_runtime_package_smoke.cmake` | Passed; ready marker, five frames and default Profile documents. | `w6-native-persistence-startup.log` |
| Web configure and Debug build | Passed; incremental resume after bounded first invocation. | `w6-web-configure.log`, `w6-web-build.log`, `w6-web-resume.log` |
| Browser persistence, unstripped Debug | Failed before startup: Chromium module size limit. | `w6-web-profile-smoke.log` |
| Browser persistence, stripped Debug | Startup/default Profile passed; title action does not produce expected start counter. | `w6-web-profile-stripped.log`, `w6-web-profile-title-retry.log`, `w6-web-profile-input-retry.log` |
| `xvfb-run -a ctest --test-dir build/issue-762-debug --output-on-failure -R '^native_cli_feature_lab_cold$'` | Timed out at 900.19 s; earlier individual phases passed, final complete certification not claimed. | `w6-cold-lab-ctest.log` |
| Native all-target incremental build | All previously missing certification binaries except `noveltea-schema-certify` linked. That single translation unit was interrupted by bounded invocations including a dedicated 480 s retry; no compile diagnostic or complete build pass. | `w6-native-all-build.log`, `w6-native-final-targets.log`, `w6-native-schema-retry.log` |
| `node --check` for both Web witness scripts; Python bytecode compile; `git diff --check` | Passed. | Command output |

The cold CTest logged 44/44 authored tests (266.60 s), independent cold
package export and ZIP readback (75.50 s), warm media drift/repair and incumbent
ZIP preservation (340.92 s), named/UI/stdin/human Test entrypoints (95.40 s),
and cold runtime ZIP readback (38.66 s). It was executed concurrently with
builds; the remainder hit the existing test timeout. Rerun without build
contention rather than treating an interrupted test as success. A full native
CTest run is blocked on the remaining schema-certification executable. All
bounded commands from this continuation have exited.

Artifact SHA-256:
- Fixture package: `5a4c427b89966fa8737259b4977444365f57d27d60a2fc80a2d1dd667325f433`.
- Native Debug player: `970911475d09808179d62792150356953d5177ad21e8a09fee71c260022b9a81`.
- Web player WASM: `30c2d12dda88247a454e8206252fc66e7bef371c1468d0a8b866a2bb1f0c8dfb`.
- Stripped WASM: `8dd641d73a29a759e11eded68d851ff3b7d49ca22cfc16d84ab34ae885f7ace0`.
- Web player HTML: `02d140d5d9cdd1be45f8e60a7c2776d717c3e19c7e4ce5e98682d490e72faf35`.
- Web player JS: `cd4bd6fb7db9c1b942b97b848066c44427de11fb8b38747489fb7c36035c18d5`.
- Web player data: `5f1704d8fb6c48bea8692e64839a147b609a294df0bcbf7d9e002ca370be5288`.

The #653 issue closure comment confirms the historical report location but
contains no raw report artifact; the pinned detached source remains clean.
Matched baseline reconstruction remains open.

### W6 Title lifecycle and Web persistence repair (2026-12-11)

Production repair `68903b2b913a45a7e7863e60168d18fbe0eb88e2` follows the
browser diagnostic `runtime_shell.start_failed`. A stopped Title is now
prepared without executing the entrypoint, rather than starting gameplay and
then discarding its speculative Profile transaction. Returning to Title uses
one stopped reset; a stopped Start may pass the mounted Title layout pause,
but explicit and platform/engine pauses still block it. An unhandled Start
is not reported as a successful lifecycle transition. The headless/non-title
stopped preview path retains its prior preparation behavior.

The new regression uses a foreground Scene Lua instruction (the first
fixture attempted a forbidden Profile write in a Room entry hook). It checks
zero initial progression, suspended Start rejection, one accepted Start,
duplicate Start, return to Title and a second accepted Start. Shell tests
check the single stopped reset. The browser smoke checks fatal native log
severity and JS/browser errors rather than treating all ordinary native
stderr as failures; the exact optional template license-index and favicon
404s are not fatal.

Rebuilt the existing Web Debug configuration with only the local linker
flag `-DCMAKE_EXE_LINKER_FLAGS_DEBUG=-g0`, avoiding Chromium's module-size
limit without changing Debug compilation, assertions, stack checks or
production build defaults. The resulting 58,377,763-byte WASM has SHA-256
`379ddd155dc6fa2ded4be8107065efb4b54f797ff701913dc91a34e7d28b45b7`.
The unchanged authored package SHA-256 is
`5a4c427b89966fa8737259b4977444365f57d27d60a2fc80a2d1dd667325f433`.

```sh
NOVELTEA_WEB_SMOKE_ANGLE_BACKEND=swiftshader \
  NOVELTEA_WEB_PLAYER_SMOKE_TIMEOUT_MS=30000 \
  node scripts/web-player-package-smoke.mjs --build-dir build/phase5a-web-player \
    --package build/reports/spatial-phase5a/web-persistence.ntpkg --profile-persistence
```

The actual browser run exited zero: normal reload restored the acknowledged
6,582-byte Quicksave and durable Profile; after Quickload and continuation,
`starts=2`, `visits=1`, `resumes=1`, `unlocked=[ending]`. Outbound
acknowledgements per browser instance were 7 and 5. All package startup
phases completed. This is a functional Web/WASM reload witness, not the
excluded long-duration storage endurance test.

| Current repaired-code check | Result | Report |
| --- | --- | --- |
| Web Debug incremental configure/build | Passed | `w6-title-web-configure.log`, `w6-title-web-build.log` |
| Browser Profile persistence | Passed, exit 0 | `w6-web-title-final.log` |
| Native Title regression | 36 assertions, 1 case passed | `w6-title-native-retry.log` |
| Native host complete executable | 17,902 assertions, 202 cases passed | `w6-title-host-regression.log` |
| Native Lua complete executable | 8,367 assertions, 255 cases passed | `w6-title-script_lua-regression.log` |
| Native presentation complete executable | 65,655 assertions, 269 cases passed | `w6-title-presentation-regression.log` |

Repaired native test binaries (host, Lua, presentation respectively):
`0f780c99bc753d217eb4b8b2f564d72482f6c219a846ba428840e9537f29b281`,
`cf2411a5da75b1544d40865b43c9a91a13b56e4892f1731c9a35d174015c7e4a`,
`03849c065ed41d79453082f8d91b99794754e5755e793ff7688303414e99b2d8`.
Full native CTest, cold Lab and the matched historical rendering measurement
are not implied by these passes. The native rebuild is bound to development
identity `dev:phase5a-68903b2b913a45a7e7863e60168d18fbe0eb88e2`.

### W6 repaired-revision native regression and clean benchmark preparation (2026-12-11)

The repaired runtime revision is `68903b2b913a45a7e7863e60168d18fbe0eb88e2`;
`2eaef4d50` changes only this ledger. The development CLI identity was rebound
to `dev:phase5a-68903b2b913a45a7e7863e60168d18fbe0eb88e2` and the CLI/worker
were rebuilt. SHA-256 respectively:
`1b5bca39937ce0b65f44535bf4b236aa36bd070fbe3194f5b304081d316f0c6a`,
`ccf2c88afb40296a9888a6a788c0254fbaabb37e52d03e261f43e4207a1b378b`.
The only remaining native all-target build actions are the schema-certification
translation unit and its link. The compile is active, not a passing build yet.

The CTest inventory contains 1,910 registrations. To avoid repeating already
completed runtime/graphics tests while the remaining schema executable builds,
run the two disjoint selections by the original inventory:

```sh
NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg" \
  xvfb-run -a ctest --test-dir build/issue-762-debug \
  -I 107,1910 -j 4 --output-on-failure
```

All **1,804/1,804** registrations in this selection pass, zero failures,
zero skips, 287.32 seconds elapsed. Includes full registered native runtime,
host, Lua, domain, content, presentation, asset, tooling, UI, rendering and
native player/graphics readback smoke cases. Raw output:
`final-native-runtime-ctest.log`; original numbered inventory:
`final-native-inventory.log`. The first 106 authoring/CLI registrations are
not certified by that selection. The next invocation selects the first 53
registrations *after* excluding `native_authoring_contracts` (missing pending
executable); CTest renumbers after filtering, so this includes original
registration 54, `native_focused_preview_preparation`. Preserve the exact
selection from `final-authoring-ctest-inventory.json` when determining the
remaining tests. That authoring invocation is not yet complete.

Source-level runtime, JSON boundary, module boundary and schema version policy
checks and their checker self-tests all returned zero. Full clang-format
18.1.8 check passes all 863 files. `ldd` of the rebuilt native CLI shows only
standard system libraries, no graphics/SDL/RmlUi dependencies. Dependency
compiler-policy check verifies 353 first-party, 386 dependency and 240 fetched
RmlUi compile commands for Linux. Reports `final-source-policy.log`,
`final-dependency-policy.log`, `final-native-configure.log`. The previously
passed public-header probes and module dependency inventory must be confirmed
against the completed native build; no claim of a new complete policy target
run yet.

Matched benchmark reconstruction: the exact historical source remains clean
at `c1c7a9667812106ca9ae496bea812ad50d6c01b7` in
`/home/dev/.devspace/worktrees/nt-d8640301`. A historical Linux Debug configure
initially failed because the historical CLI was absent; historical authoring
Release configure then required the pinned Node dependencies. `pnpm install
--frozen-lockfile --offline` passed, and the historical authoring Release
configuration now succeeds. Its native CLI is building with an explicit
revision-bound development identity; the historical Debug benchmark still
requires that executable for its shader preparation. No historical timing or
renderer gate result yet.

The direct checkout has concurrent, unrelated tracked roadmap edits and an
untracked model-format research document. To preserve clean benchmark source
provenance without touching that work, a separate detached candidate benchmark
checkout was prepared at `68903b2b9`:
`/home/dev/.devspace/worktrees/nt-phase5a-benchmark-68903b2b9`. Linux Debug
configuration with devtools enabled, host tools/player/sandbox/tests disabled,
and `NOVELTEA_BUILD_BENCHMARK_APP=ON` passed, using the exact-revision rebuilt
CLI for shader preparation. The benchmark target is compiling. Both legs
must complete before running the matched timing trials without build/test
contention. Reports `historical-configure.log`, `historical-pnpm-install.log`,
`historical-cli-configure.log`, `historical-cli-build.log`,
`candidate-benchmark-configure.log`, `candidate-benchmark-build.log`.
Neither the initial configure failures nor the running builds are evidence
of passing matched parity. The original acceptance thresholds are unchanged.

### W6 native build completion and pinned Phase 5A test inputs (2026-12-11)

The complete native all-target build finished 49/49 actions, including the
previously lengthy schema-certification translation unit and link. The
`native_authoring_contracts` self-test passed (1.06 s). This is the build of
`68903b2b913a45a7e7863e60168d18fbe0eb88e2`, not a build of the subsequently
merged Phase 5B audio changes.

The first authoring shard completed 52 passes and one failure in 635.17 s.
The failing localization certification asserted that correcting a named
Message restores runtime preparation. During that test run the separate
Phase 5B #769 merge (`43b401dce122548f18cfc234196068ab28285feb`, 04:39:18
host local time) changed the authored `sound-desk` Scene and Test. A direct
rerun of the identical localization executable against the exact Phase 5A
checkout passed. Independent confirmation: the Phase 5A CLI validating a
fresh archive of the newer Phase 5B Feature Lab exits 4 with
`schema.discriminator` at `/scenes/sound-desk/data/events/2/type` and
`/scenes/sound-desk/data/events/4/type`. This is a mixed-revision input
failure, not evidence of a regression in Phase 5A localization. Do not
interpret the Phase 5A certification as certifying Phase 5B.

The native test artifacts remain at `build/issue-762-debug`. All remaining
source inputs are now taken from the clean detached Phase 5A checkout
`/home/dev/.devspace/worktrees/nt-phase5a-benchmark-68903b2b9`, which also
successfully installed the locked Editor dependencies offline. Do not
reconfigure the original build against the advanced branch. The exact
original CTest JSON inventory is `final-native-full-inventory.json`. The
first 106 registrations are replayed from
`pinned-ctest/CTestTestfile.cmake`: same test names, commands and properties,
with only source-root path arguments redirected to the pinned checkout;
original build paths, binaries, working directories, timeouts and private
media tools are preserved. The remaining 47 non-exhaustive tests are selected
by `pinned-pending-light.txt`; six exhaustive/relocation registrations are
listed in `pinned-pending-heavy.txt` and remain outstanding. The 16 passed
authoring tests that might have overlapped the merge (including a conservative
30-second margin before the merge) are also rerun using the exact pinned
inputs, selected by `pinned-overlap-authoring.txt` in a separate replay
directory. No original test is removed, and no acceptance threshold is
relaxed. Report those invocations as incomplete until their exits are known.

| Command / selection | Result | Report |
| --- | --- | --- |
| Current Phase 5A native all-target rebuild | 49/49 actions complete | `final-native-build.log` |
| `noveltea-schema-certify --self-test` (CTest) | Passed | `final-native-pinned-cli-ctest.log` |
| First authoring shard | 52/53 passed; mixed-revision localization failure | `final-native-authoring-ctest.log` |
| `build/issue-762-debug/tools/project_authoring/noveltea-localization-certify /home/dev/.devspace/worktrees/nt-phase5a-benchmark-68903b2b9/tests/projects/feature-lab` | Passed | `final-localization-pinned.log` |
| Phase 5A CLI validate fresh Phase 5B Feature Lab archive | Expected input incompatibility; exit 4, two new Scene instruction discriminators rejected | `phase5b-input-incompatibility.log` |

### W5 historical toolchain reconstructed (2026-12-11)

Historical authoring Release CLI at `c1c7a9667812106ca9ae496bea812ad50d6c01b7`
finished all 1,705 build actions. The historical Linux Debug benchmark now
configures successfully using that exact CLI for shader preparation, with
`NOVELTEA_BUILD_BENCHMARK_APP=ON`, tests/player/sandbox/host tools disabled.
Historical benchmark compilation is in progress, as is the clean Phase 5A
candidate benchmark build. Both worktrees remain clean. The historical CLI
SHA-256 is `766612e5a5aec86b882221b77f27f772bbdb2c7a0076bf31396c737df2e5e8cc`.

The current Phase 5A script's historical preparation-only invocation
(`--revision c1c7a9667812106ca9ae496bea812ad50d6c01b7 --prepare-only`)
passes; its manifest identifies the original unconverted archived Feature
Lab tree. The rebuilt CLI produces *exactly* the original #653 package hashes:

- Static: `0967608062251991b6efbab2995fba9829ae9f6aa4b3128c8ebef302c062262f`.
- Active: `de4d94e877b9fdf436ca19b814304945af2ccea974deed48621c06d4a93ba714`.

Reports `historical-cli-build.log`, `historical-benchmark-configure.log`,
`historical-benchmark-build.log`, `w5-historical-preparation.log`, and
`w5-historical-preparation/manifest.json`. The final candidate preparation
probe (`--workload all --prepare-only`) is also running, to check admission
before timing. Preparation success is not a renderer counter or timing
pass. Run both matched timing legs after compilation and competing tests
settle; no acceptance waiver or change to parity thresholds.

### W5 matched-run admission and W6 regression consolidation (2026-12-11)

Both benchmark builds completed: historical 546/546 and candidate 246/246.
The historical and candidate preparation manifests contain the exact expected
revision-bound CLI/package provenance. The candidate additionally passes
`c-motion-perf` archive readback (features, Save Contract, Stage mounts,
assets). Prepared candidate SHA-256 values:

- Static: `1d3fcdb2773622463314b17e72e60dde7c565efce4894b20a7c307759ed2e489`.
- Active: `985ff13f8123986b35985c37b359ee799cfded493e38905b4c39dd7179a870a1`.
- Motion: `8facad9fb4d481513d990d29f5926bec40a9f06915b36a722cc0eb9aed194295`.

Both executables completed a 3-frame, one-repeat diagnostic admission run on
the static package. Runtime report metadata identifies clean Debug builds
with GNU 12.2.0 and devtools inactive; full graphics metadata matches
(OpenGL 4.3, Linux/X11, 1280x720 world/UI raster, 1920x1080 UI reference).
The candidate's three snapshots each have four spatial passes, one color
allocation, zero depth allocations, zero unchanged structure/batch rebuilds,
and zero Controller callbacks/transient nodes. Reports
`w5-historical-admission-smoke.json` and `w5-candidate-admission-smoke.json`.
This is admission evidence only, not the 300-frame/3-repeat parity gate.

To avoid invalidating the timing measurement with concurrent certification
work, the remaining CLI CTest scheduler was deliberately interrupted after
its in-flight focused Feature Lab case passed; the next room-query case was
interrupted and remains unverified. The focused-render test previously timed
out at 240.30 s while both benchmark builds were still compiling; it remains
unverified and requires an uncontended retry. All 16 pinned authoring overlap
reruns passed (251.71 s). The pinned localization rerun also passed. In the
47-case CLI shard, seven registrations passed, including the formerly missing
schema certification, focused worker, stage text, stage preparation and
focused Feature Lab rendering (224.51 s). No other failure before the
intentional interruption.

Deduplicate the original 1,910 registration names from the raw completed
results: 1,804 runtime/graphics + 53 authoring (including localization) + 7
additional CLI/schema = **1,864 distinct passed registrations**. The 16
replayed authoring successes are not double-counted. Exact pending set:
`pinned-remaining-cli.txt` (40 non-exhaustive tests including the focused
render timeout and interrupted room queries), `pinned-pending-heavy.txt`
(6 exhaustive/relocation tests). Reports
`final-native-pinned-authoring-overlap.log`, `final-native-pinned-cli-ctest.log`,
`final-native-full-inventory.json`, `final-localization-pinned.log`.

The public-header probes and module dependency inventory from the earlier
passing policy target remain applicable: `git diff 3e7bc609d..68903b2b9 --
engine/include cmake CMakeLists.txt engine/CMakeLists.txt` is empty. The
intervening production changes are confined to four implementation files
(GameHost, RuntimeSystemLayouts, RunningGame, RuntimeSession); the later
source-policy, formatting, dependency and link-closure checks passed with
the repaired implementation. This does not certify the subsequent Phase 5B
header/schema changes.

The full matched runs were started sequentially with no competing NovelTea
build or test jobs (original CLI scheduler interrupted as above), on the
same host, with exact Phase 5A script and clean benchmark binaries. Output
`w5-historical-matched` / `w5-candidate-matched` and corresponding `.log`
files. Both run `--frames 300 --repeats 3 --require-clean`; historical uses
`--workload baseline` at `c1c7a966...`; candidate uses `--workload all
--check-phase4-gates --matched-baseline <historical>` at `68903b2b9`.
No matched parity pass claimed until the final comparison exits successfully.

Historical full-length leg completed: all four profiles have 3 complete trials
of 300 frames each, 900 raw samples per profile, clean exact-revision build
identity, and matching graphics metadata. Both workload package hashes match
the original #653 values. Median of per-trial wall-frame percentiles:

| Historical workload/profile | p50 ms | p95 ms |
| --- | ---: | ---: |
| Static clean | 59.007 | 93.053 |
| Static diagnostic | 59.234 | 93.076 |
| Active clean | 59.503 | 94.049 |
| Active diagnostic | 59.433 | 93.203 |

Full raw reports and manifest are in \`w5-historical-matched/\`; the candidate
leg has started. The historical medians closely reproduce the archived #653
clean medians (59.14/92.25 static, 59.03/92.25 active). Do not substitute
archived values or the 3-frame smoke for the fresh matched comparison.

### W5 completed counters, contended timing and W6 additional CLI checks (2026-12-11)

The exact candidate command finished all six profiles (900 measured frames
per profile) and the unchanged Phase 4 gate comparator ran. It **failed**
only the active-workload p50/p95 thresholds; all other gates passed. Raw
manifest/reports, log and failed `phase4-gates.json` remain in
`w5-candidate-matched/` and `w5-candidate-matched.log`.

| Workload | Historical p50/p95 ms | Candidate p50/p95 ms | Limit p50/p95 ms | Result |
| --- | --- | --- | --- | --- |
| Static clean | 59.007 / 93.053 | 60.396 / 93.821 | 61.957 / 102.359 | Pass |
| Active clean | 59.503 / 94.049 | 195.316 / 287.903 | 62.478 / 103.454 | Failed (contended) |

Every diagnostic profile has 300 snapshots per trial. All three workloads
have at most four spatial passes, one color allocation, zero depth
allocations, zero unchanged structure rebuilds, zero Controller callbacks
and zero transient Controller node allocations. Static and active also have
zero unchanged batch rebuilds. Motion has a minimum of 63 merged quads.

Host observation explains why active timing cannot be treated as a matched
comparison: the static-clean report completed at 05:08:32.598 (host local
time); the separate Phase 5B worktree `nt-f786ba1f` launched Ninja PID
3557796 with 16 jobs at 05:08:35. Static diagnostic completed at 05:11:26,
active clean at 05:14:47, active diagnostic at 05:18:04, and motion ran while
that build was still active. The observed load average exceeded 30 on the
16-logical-CPU host. All three active clean trials were affected. No other
workspace process was terminated or modified. The original failed run
remains part of the record, rather than being overwritten or having its
thresholds relaxed.

Only active clean wall-clock timings require repetition; the static clean
profile finished before that competing build, and the diagnostic gates
check deterministic counters, not elapsed time. The local reproducibility
helper `build/reports/spatial-phase5a/retry-active-matched.py` copies the
verified packages, manifest and five other complete profiles to a new
`w5-candidate-matched-active-retry/` directory, waits for a quiet interval,
reruns exactly three 300-frame active-clean trials using the identical
benchmark binary and options, records competing jobs/load during the run,
and invokes the original pinned `check_matched_baseline` function over the
complete report set. It rejects any overlapping observed build or test.
Do not count this pending retry as a pass. No thresholds or production code
are changed. The complete original full command, including its failure,
remains in the ledger.

With the original active timing already invalidated by the competing build,
23 additional functional CLI registrations were executed against the same
pinned Phase 5A inputs and binary identity. Both batches passed completely:

| Selection | Result | Report |
| --- | --- | --- |
| Platform publication/export, Phase 5A Activity/player loop/Voice package, Fixture F, production regressions and ComfyUI (11 cases) | 11/11, 96.55 s | `final-native-priority-cli.log` |
| Narrative metrics/routes/coverage/Git, agent tools, repair, cold runtime, incremental/mutation coverage, CLI text-stage/Feature Lab (12 cases) | 12/12, 126.48 s | `final-native-quick-cli.log`, `pinned-quick-cli.txt` |

Deduplicated original CTest registrations: **1,887/1,910 passed**. The exact
remaining 17 ordinary CLI cases are in `pinned-remaining-cli-v2.txt`;
the six exhaustive/relocation cases in `pinned-pending-heavy.txt` are
unchanged. The focused render timeout is still outstanding. The separate
incremental Phase 5B build at 05:21:45 delayed the guarded active timing
retry; its raw results will be recorded when available. The pinned Phase 5A
artifacts and input paths remain unchanged across these Phase 5B merges.

### W5 final matched-host rendering parity — PASS (2026-12-11)

The guarded active-clean retry finished successfully. The exact same clean
Phase 5A benchmark binary (SHA-256
`01ae61f165e64151c1e0d6655bafc7ad0cb0bcf8f0ae96953376c6df2b77b1bd`)
and active package SHA-256 were used, with the exact historical-profile
options. The retry ran three independent trials, 300 measured raw frames
per trial, 900 total, in 55.877148 s. All 57 sampled host observations
reported zero competing NovelTea build/CTest/benchmark/CLI jobs. The
original contended failed report is retained unchanged; no timing sample
is removed from either run. This is a repeat of the objectively invalidated
profile, not a threshold adjustment or selection of individual fast trials.

The unchanged pinned Phase 4 comparator read the complete report set,
including the unaffected static timing, deterministic diagnostic counter
reports, all three verified packages, the new active-clean report and the
four historical profiles. It returned `passed: true`, `failures: []`.

| Matched clean workload | Historical p50 ms | Candidate p50 ms | Change | Historical p95 ms | Candidate p95 ms | Change |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Static | 59.007 | 60.396 | +2.35% | 93.053 | 93.821 | +0.82% |
| Active | 59.503 | 59.070 | -0.73% | 94.049 | 92.100 | -2.07% |

Limits remain +5% p50 and +10% p95. All counters pass (4 spatial passes,
0 depth allocations, 1 color allocation, 0 unchanged structure rebuilds,
0 unchanged batch rebuilds on static/active, 0 idle Controller callbacks
and transient node allocations; motion minimum 63 merged quads).
Raw evidence: `w5-candidate-matched-active-retry/phase4-gates.json`,
`manifest.json`, `active-clean.json`, `active-clean.log`,
`retry-command.json`, `host-observations.jsonl`, and `w5-active-retry.log`;
original full contended candidate and historical report directories are
retained. Reproducibility helper `retry-active-matched.py` invokes the
pinned comparator directly with `phase4=True`. No production changes.

**W5 is complete**: the matched renderer parity gate and earlier Linux
Release 100-entry/100-step history budget, eviction and coalescing witness
both pass. Phase 5B changes remain outside this exact-revision certificate.

The final 17 ordinary CLI registrations are running serially using their
original CTest timeouts. The independently relocated, no-daemon cold
Feature Lab qualification is also running with its original 900 s timeout,
in an isolated CTest replay directory. No competing compilation was active
at launch. Neither running invocation is counted as a pass. The five other
exhaustive CLI certifications remain outstanding.

### W6 complete ordinary CLI and relocated cold Feature Lab qualification (2026-12-11)

Both final ordinary native invocations passed on the unchanged, exact
Phase 5A binaries and pinned source checkout at `68903b2b9`. The final
17-case CLI selection (`pinned-remaining-cli-v2.txt`) passed 17/17 in
1,013.16 s, including the previously timed-out `native_cli_focused_render`
(210.35 s, original 240 s timeout). Room queries, public contract, Stage
preparation/controllers/mounts, daemon ownership/idle validation, platform
commands, Stage video, runtime cache publication, typography, shader
integrity, compiled Project/runtime artifact parity, physical runtime and
validation generation all passed without a skip or a relaxed timeout.
Report `final-native-remaining-cli.log`.

The full original `native_cli_feature_lab_cold` registration passed in
696.92 s under its 900 s timeout. It used the relocated CLI/worker and system
assets, locked FFmpeg, no daemon, no Node or ScriptC on the child PATH, and
a fresh source Project with no compiled runtime cache. The same generated
package was opened by the built native player via the production bootstrap
smoke; the recorded script emitted no skip for that subcase. The player
checks the default Profile registry, settings and progression documents.
Exact CTest command and complete output are retained in
`final-native-cold-feature-lab.log` (verbose replay with pinned source root).

| Cold qualification phase | Result / wall time |
| --- | --- |
| All authored Feature Lab Tests | 44/44 passed, 155.89 s |
| Independent cold Runtime Package export and ZIP readback | Passed, 55.94 s |
| Warm physical-source drift, prepared-media repair, incumbent ZIP preservation | Passed, 294.61 s |
| Named, UI, stdin and human Test entrypoints | Passed, 86.60 s |
| Cold Runtime Package ZIP readback | Passed, 33.20 s |
| Native player startup, Profile overrides, failure-preserving outputs | Passed, 62.05 s for the combined reported phase |
| Missing physical source and final preservation assertions | Passed, final success marker and CTest exit zero |

This supersedes the prior 900.19 s interrupted cold run; it is full cold
qualification, not only the authored Test suite. The original failure and
partial reports remain retained. The exact registration inventory, previous
source-pinned reruns, and this result now establish **1,905/1,910 distinct
native registrations passed**. The remaining five are the exhaustive
shader-cache, portable-cache, incremental validation, dependency mutation
and authoring CLI command certifications. They are selected by
`pinned-final-five.txt` and running serially under original test timeouts;
see `final-native-exhaustive-cli.log`. Do not count pending checks as passes.

### W6 final exhaustive native certification — PASS (2026-12-11)

All five remaining registrations passed on the same repaired native artifacts
and exact pinned source inputs. Original registered names and timeout policies
were retained. Command (report directory is under the main checkout):

```sh
NOVELTEA_FFMPEG="$PWD/build/cli/linux/tools/ffmpeg/bin/ffmpeg" \
  xvfb-run -a ctest --test-dir build/reports/spatial-phase5a/pinned-ctest \
  --tests-from-file "$PWD/build/reports/spatial-phase5a/pinned-final-five.txt" \
  -j 1 --verbose --output-on-failure
```

| Registration | Result | Wall time (s) |
| --- | --- | ---: |
| `native_cli_shader_validation_cache` | Pass | 90.40 |
| `native_cli_portable_validation_cache` | Pass | 334.96 |
| `native_cli_incremental_validation_certification` | Pass — Feature Lab and 1/101/501-record fixtures; fresh/warm/cold parity, recovery, diagnostics, export | 347.40 |
| `native_cli_dependency_mutation_certification` | Pass — 2/4/101/501-room and Feature Lab fixtures, 756 assertions, zero failures | 381.46 |
| `native_authoring_cli_commands` | Pass | 560.05 |

Full verbose command output `final-native-exhaustive-cli.log`: 5/5, zero
failures, 1,714.28 s total. `final-native-coverage.json` independently maps
all 1,910 distinct names in `final-native-full-inventory.json` to their
passing evidence, including the exact-input localization rerun. The
1,804 runtime/graphics registrations and all 106 authoring/CLI/policy
registrations are accounted for. Replayed authoring overlaps are not counted
twice; the earlier mixed-revision failure and focused-render/cold timeouts
were resolved by their passing pinned-input retries. No native registration
is skipped or waived. Editor has 2,746 passing tests and 286 declared skips;
no Editor failure. These skips are not counted as passes.

### Final V2 acceptance

| Gate | Final outcome |
| --- | --- |
| W1 Profile safety & flush recovery | Pass |
| W2 repeated occurrence / Activity / durable Profile rollback | Pass |
| W3 localized/frozen-Lua Window and purpose-aware Voice | Pass |
| W4 input arbitration and active Voice lifecycle | Pass with the existing causal-barrier admission rule documented above |
| W5 matched 2D parity and 32 MiB long-history/eviction/coalescing | Pass |
| W6 Feature Lab, native, Editor, Web/WASM, and policies | Pass |

Exact certified native and Web implementation revision `68903b2b913a45a7e7863e60168d18fbe0eb88e2`.
The earlier Editor and optimized history witnesses are reused on their
recorded source-equivalence basis; Phase 5B production changes are excluded.
The native runtime settings integration `df7f7968a` (#761) and its focused
verification `2bb89cf54` are ancestors of this revision. Its open tracker
state was a bookkeeping omission; V1 integration and the V2 checks are
complete. All other Phase 5A implementation tickets are already closed.

## Reuse and closure

Reuse exact-revision evidence only when the relevant source, fixtures,
generated artifacts, build configuration, dependencies and execution
environment are unchanged or their equivalence is explicitly reviewed and
recorded. A later commit must identify its changes and rerun affected gates.
Do not carry forward exploratory binaries or superseded failing attempts as
V2 passes. For performance evidence, preserve raw samples and matched workload,
host, clock, build and profiling parameters.

V3 exclusions: full packaged Desktop/Web/Android release matrix, long-running
physical Web IDBFS / Android storage endurance, physical Bluetooth/controller
and touch hardware checks, and manual perceptual playtesting. Phase 5B
miniaudio DSP reconstruction across Rollback belongs to Phase 5B convergence
and Phase 5C combined Fixture G, not #767.

Standards review: source classification uses the existing reviewed/generated
metadata and shared-schema mechanisms; formatting and lint pass; fixture uses
canonical YAML, not a new playback protocol. Spec review: W1–W6 pass with
the existing causal-barrier qualification above. The final inventory matches
all required native registrations and no acceptance threshold was relaxed.
Independent parallel review agents were not available; standards and spec
review were performed directly. This is V2 integration acceptance, not V3
release qualification. ADR 0011 and the Phase 5A roadmap entry record the
accepted revision. Keep `master` promotion a separate explicit decision.
