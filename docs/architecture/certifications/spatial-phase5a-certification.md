# Spatial Phase 5A V2 integration certification — #767

Status: **in progress; not certified** (2026-12-11).

This ledger tracks the six mandatory cross-feature witnesses in #767, the final
convergence gate for #758. ADR 0011 remains proposed. Neither the roadmap nor
the release branch is promoted by this partial run.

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

Raw local reports: `build/reports/spatial-phase5a/`. Retain the raw reports
outside disposable build directories before cleaning them. A report path is not
a substitute for the report itself.

## Witness matrix

| Witness | Evidence so far | Status / outstanding work |
| --- | --- | --- |
| W1 Profile switch safety and flush recovery | Current Debug host witness exercises cancellation, failed flush/load, retained history and save checkpoint identity, stale input/thumbnail rejection and pending autosave isolation during an active Stage Activity. Repository tests cover registry recovery, deletion publication ordering and restart/retry. Shell confirmation and RuntimeUI Profile projection also pass. | Functional witness passed; clean final V2 consolidation remains outstanding. |
| W2 Repeated-line Rollback × completed Activity × Profile | Combined typed-runtime witness passes 98 assertions: repeated Dialogue occurrences, failed restore, Activity hold, exact first-visit jump, durable Profile progression, forward-history divergence and isolated replay. Existing host rollback/coalescing and Lab player-loop checks pass. | Core functional witness passed; same combined scenario at host/headless boundary and final V2 consolidation remain outstanding. |
| W3 Dialogue Window × purpose-aware Voice locale | Expanded mixed Window/child Scene witness passes 276 assertions including Save/Load and current-text-locale rewind/forward without reevaluating Lua; live seen projection and purpose-aware mid-cue Voice resolution pass in UI/host tests. | Partial: combined readiness/prefetch/export evidence, including explicit Source and missing Voice variant fallback, still needs consolidation. |
| W4 Input arbitration × active Voice × playback | Tagged host router, audio-adapter/Auto timer, later-page lock, and UI strip tests pass; remap conflict resolution, focus release, Android Back/swipe/DevTools non-collision, seen/unseen Skip, and host generation replacement tested. | Functional layer witnesses passed; actual combined active-Voice host replacement through all locale/rollback/load/profile paths and final V2 consolidation remain outstanding. |
| W5 Matched #653 parity and long-history budget | No new measured evidence. Existing coalescing and budget tests are component coverage, not the requested 100-entry benchmark. | Blocked: recover or reconstruct a valid pinned matched-host raw baseline, obtain clean candidate binaries, run both matched 300-frame × 3 trials and Release 100-entry/100-step history witness with peak bytes, eviction order, hydration count and capture/rewind p50/p95. |
| W6 Feature Lab, Web and Editor | Editor checks and all enabled Vitest tests pass; current headless player-loop tests, native policies and CLI link closure pass. Identity-bound Debug CLI passes all 44 authored Feature Lab Tests. | Partial: relocated cold Lab/package qualification, full native CTest and Web/WASM browser reload/reopen persistence pending. |

The existing component tests are source pointers, not a recorded current-binary
pass of W1–W5. Dedicated `[phase5a]` witness tags and the remaining combined
fixtures must be supplied before declaring those witnesses green.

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

Use a freshly configured build directory (or restore the original verified
dependency-cache environment); do not bypass the fingerprint check. Rebuild
the native CLI and all test targets for the exact candidate, run full CTest,
the 44-test cold Lab and ordinary/headless-disabled capture witnesses, native
format/module/schema policies, public header probes, module dependency
inventory and graphics-free CLI link closure. Rebuild Web/WASM and run the
player smoke including outbound IDBFS acknowledgement and a normal browser
reload/reopen. Skipped cases are not passes.

The required matched-host command remains:

```sh
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --cli build/cli/linux/noveltea \
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --revision HEAD --workload all --frames 300 --repeats 3 \
  --require-clean --check-phase4-gates \
  --matched-baseline <historical-report-dir> \
  --output build/reports/spatial-phase5a-candidate
```

Raw #653 matched baseline reports were lost during prior build-directory
cleanup (see Phase 4 ledger). The Phase 4 reduced-scope approval is not a
waiver of #767. Require <=4 spatial passes, zero depth allocations, <=1 color
allocation, zero unchanged static rebuilds, zero idle controller callbacks,
and matched p50 <=+5% / p95 <=+10%. The Linux Release history witness must
exercise an append Window of 100 entries, 100-step deep rewind/forward,
<=32 MiB retained, deterministic oldest-first eviction and single hydration
for coalesced requests. Record actual timings and peak bytes; none have been
measured here.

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
canonical YAML, not a new playback protocol. Spec review: W6 partial, W1–W5
open as listed; no independent parallel review agents were available. Do not
close #767 or accept ADR 0011 until the required witnesses are green or the
maintainer explicitly changes the gate.
