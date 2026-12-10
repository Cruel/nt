# Phase 4 spatial presentation certification (#756)

Status: **Accepted (2026-12-10) under maintainer-approved reduced certification scope.** Implementation revision `8e3519b0c26ae1ef733f1d6f738e4ee0bf5dfe9f`; timing recheck recorded at `6f3902903`. ADR 0010 accepted; the separate qualification follow-up `#757` was closed by maintainer direction without running the deferred gates. This ledger distinguishes passing implementation evidence from unexecuted formal qualification.

## Implementation evidence

The initial certification slice was implemented on top of `7d6891d05699dc679d49bc7b7e894de3a4d82ccc` on `refactor/spatial-presentation`. These checks were performed against the working tree, not a clean certification revision.

| Check | Result |
| --- | --- |
| `cmake --fresh --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON` (with the configured vcpkg root) | Passed; stale shared dependency cache fingerprint required regeneration |
| `cmake --build --preset linux-debug --target noveltea-benchmark-runner-tests noveltea-benchmark-app` | Passed |
| `build/linux-debug/apps/benchmark/noveltea-benchmark-runner-tests` | Passed |
| `python3 scripts/test-spatial-2d-baseline.py` | 10 passed |
| `python3 -m py_compile scripts/spatial-reference-fixtures.py` | Passed |
| Native CLI `validate` on Fixture F using the #755 development build | Passed, zero diagnostics |
| Native CLI `test run` using that development build | Blocked: `CLI_NATIVE_RUNTIME_COMPILER_UNBOUND` |

The compiler identity prerequisite was resolved by configuring and building the native CLI and staged worker from clean revisions `f2f6b1560d7cc08451d5656df542311bc5ea9107` and `566665a168ed3ffcb5f708f975feddf864121da0`. The latter fixes detached Room compilation: Session mounts are outside the detached Room resource closure and must not be copied into its synthetic compiled Project. The regression driver `tests/native_cli/spatial_reference_f.py` passed Activity mock, three-state verdicts, validation warning isolation and repeated Neutral Stage/Room PNG hashes using that CLI.

The subsequent live-input implementation checks used the working tree on top of `566665a168ed3ffcb5f708f975feddf864121da0` (not final clean certification evidence):

| Check | Result |
| --- | --- |
| `cmake --build --preset linux-debug --target noveltea-player noveltea_ui_backend_tests noveltea_host_tests` | Passed |
| `xvfb-run -a build/linux-debug/tests/noveltea_ui_backend_tests 'private RuntimeUI is a view and input adapter without runtime authority,Layout admission rejection preserves the live RmlUi document and its cursor' --reporter compact` | 2 cases, 54 assertions passed; the root-focus regression failed before the fix |
| `xvfb-run -a build/linux-debug/tests/noveltea_host_tests 'HostInputRouter*,*Stage Controller*,*Stage Activity*' --reporter compact` | 24 cases, 1200 assertions passed |
| `scripts/spatial-reference-fixtures.py package/readback/capture/verify --fixture f`, Linux X11/OpenGL 4.3, staged native CLI at 566665a16, rebuilt Debug player | Passed; captures and logs in `build/reports/spatial-756-local/player-final/f` |

RuntimeUI must not treat its internal context root or bare document focus as keyboard capture. Controller input arbitration now respects the relevant modality rather than letting unconsumed keyboard focus suppress pointer input (or pointer hover suppress keys). Actual RuntimeUI consumption and mounted Layout admission remain authoritative. The native player regression demonstrated both defects before the fix and confirmed delivery afterwards.

## Reference Fixture F

The authored project is `tests/projects/spatial-reference-f`. The existing reference-fixture harness accepts `--fixture f` and `--fixture f-extended` for `package`, `readback`, `capture` and `verify`. The first witness checks the Session compass, viewport hit and miss, Room changes and a live Activity win with saved property values. The extended witness drives real SDL keyboard and pointer events against the same authored Project. The project also contains an Activity mock and neutral clickability expectations. The contract uses an integer payload, as required by the current scalar Activity outcome schema, rather than a Lua table payload.

The passing local real-player witness now checks independent hit and miss saves, the same Session compass occurrence at the Hall, Gallery and modal visibility boundaries, Lua-local presses 1 then 2 across navigation, white mesh pixels in the compass and Activity viewports, an actual rejected background write at both live and restored modal entry, the pre-entry Save cursor, successful load and re-entry, and identical durable post-win presentation, flow, property and Room-visit state from live, deferred autosave and restored play. These are implementation results; the final clean-revision run remains required.

The extended witness first reproduced a runtime lifecycle defect: a loaded checkpoint published valid Controller occurrences but left `RuntimeSession::m_running` false, rejecting all subsequent ambient command batches as stale. Restore now marks the Session running after the checkpoint is admitted, without executing Start or repeating the entry flow.

Implementation checks on the working tree based on `0183ae9b1`:

| Check | Result |
| --- | --- |
| `cmake --build --preset linux-debug --target noveltea-player noveltea_script_lua_tests noveltea_host_tests` | Passed |
| `build/linux-debug/tests/noveltea_script_lua_tests 'Stage Controller*,*Stage Activity*' --reporter compact` | 15 cases, 730 assertions passed, including the post-load Controller command regression |
| `xvfb-run -a build/linux-debug/tests/noveltea_host_tests '*Stage Controller*,*Stage Activity*,*Controller SFX*' --reporter compact` | 9 cases, 1084 assertions passed |
| `scripts/spatial-reference-fixtures.py package/readback/capture/verify --fixture f-extended` | Passed; `build/reports/spatial-756-local/extended-sfx/f-extended` |
| Same harness with `--fixture f` | Passed; `build/reports/spatial-756-local/base-sfx/f` |
| `xvfb-run -a python3 tests/native_cli/spatial_reference_f.py build/linux-debug/tools/editor_tool/native-cli/noveltea .` | Passed; staged CLI at 566665a16 |

The extended witness checks actual mounted stack order before and after V1 Save/Load (reverse lexical equal-order slots), dynamic unmount, a buffered write followed by a Lua throw, a clean callback whose subsequent navigation guard rejects the whole batch, sibling interactivity, visible display-only versus hidden modal overlays with pixel evidence, semantic Skip rejection, Escape cancellation, and primary finish-then-throw into the fault branch. The authored Activity admits a synthesized 0.5-second PCM WAV through `ctx:play_sfx` on each entry; the audio-adapter test covers owner retirement and clock behavior. The host has no physical audio device; these are admission and lifecycle witnesses, not acoustic measurements. Exactly two intentional Controller faults and one rejected navigation batch are expected in the extended run.

The authored coverage Rooms and `coverage` Test now cover a 0.02-reference-pixel exposed sliver, an interior 0.02 × 0.02 opening missed by bounded sampling, a zero-neutral-region Interactable beneath a Controller, an undecoded nearer World mask, and provisional target mask/custom Material hits. The CLI driver additionally checks exhaustive opaque World occlusion, solid higher-viewport exclusion, offscreen tolerance exclusion, hard failures for unallowed inconclusive results, and absence of test-run warnings in Project validation. An inconclusive pre-action dispatches a Property-changing interaction; a proven-unreachable pre-action must not dispatch it. The Activity now increments a non-idempotent entry counter before its pre-entry boundary, and `activity-restore-mock` checks that restoring and settling the retained checkpoint does not repeat that write.

Implementation evidence for these authored additions (working tree based on `4504675d94c996eac0640d248c5d85adc16ab9d2`): the main checkout's previous `build/` directory and local reports were no longer present at the start of this pass. The surviving staged CLI in `/home/dev/.devspace/worktrees/nt-e9042f70/build/linux-debug/tools/editor_tool/native-cli/noveltea` has sealed identity `1.0.0:git:0e67897857cf52c60732aec9cd243144751511e4`. Using that older executable, `python3 tests/native_cli/spatial_reference_f.py <cli> . --semantic-only` passed, including zero validation diagnostics, negative verdicts and headless checkpoint reconstruction. Package export/readback also passed. Full driver rendering was attempted but that executable lacks its system shader closure (`render.system_assets_unavailable`). None of these runs establishes current-revision native certification; the previous Neutral render and real-player results are historical implementation evidence only. The lost matched-host raw baseline must be recovered or reproduced before the final performance comparison.

The maintainer intentionally cleared the previous build directory to reclaim disk space and rebuilt the production CLI. The new staged CLI identity is `1.0.0:git:2eed26eba89189fda38edd8f203e4fee75dba4d1:dirty:d1edba39932ecb51bd6157f5ea1c5b113b146ca727d80fd756c0306ead977dbb` (the tracked roadmap has unrelated local edits). Executable SHA-256 `42013304011800eeb650a3d35173c78ddaecd0a419646a43e9a85a7adb77537f`; engine worker SHA-256 `4502941392c84e533b320535816de3e75e48a0c9ba496f2ca16e78801d9493e1`. Its full Fixture F driver, including Neutral render parity, passed. A single fresh Debug tree was configured and the player and host test targets rebuilt; no duplicate Debug worktree was created.

Additional local implementation checks on top of `2eed26eba89189fda38edd8f203e4fee75dba4d1` (not clean-revision certification):

| Check | Result |
| --- | --- |
| `xvfb-run -a python3 tests/native_cli/spatial_reference_f.py build/cli/linux/noveltea .` | Passed semantic and repeated Neutral Stage/Room renders, including the non-idempotent restore witness |
| `cmake --preset linux-debug -DNOVELTEA_BUILD_BENCHMARK_APP=ON` and `cmake --build --preset linux-debug --target noveltea-player noveltea_host_tests` | Passed |
| `xvfb-run -a build/linux-debug/tests/noveltea_host_tests '*Stage Controller*,*Stage Activity*,*Controller SFX*' --reporter compact` | 9 cases, 1090 assertions passed; includes actual host pause pointer admission and disposable rollback/retirement tests |
| Fixture harness package/readback/capture/verify for `f`, `f-extended`, and `f-replay` | Passed; Linux X11/OpenGL, Debug player, production CLI above; `build/reports/spatial-756-local/replay-signal/` |

`f-replay` records exactly one accepted Controller batch containing the compass Property write and committed needle transform at 30 Hz, an accepted Room-local Composition Signal through real pointer picking, and one accepted Activity outcome. A rejected navigation batch must not enter the recording. It restores the starting checkpoint, switches to 120 Hz, and submits those typed records through the normal runtime gateway in their authored causal order, with no replay pointer events. The signal interaction requires the committed compass Property and increments a non-idempotent counter. The live and replay V1 saves compare equal in every field except elapsed play time, with the exact committed needle transform, signal and Activity counters, and won branch. The original live and extended witnesses also pass with the new non-idempotent Activity entry counter. The graphics-free subset is registered as `native_cli_spatial_reference_f`; full render parity remains an explicit certification invocation.

### Rendered RuntimeUI input arbitration

The authored `ui-probe` Room has no authored Input Regions. Its Controller creates a sprite and a child `live-only` region. The ordinary RuntimeUI Layout `ui-probe` covers that region with a normal-input button; dismissing it increments a separate Property. The authored `ui-probe` Test exercises the named document's selector and proves UI input increments only its own Property. The `f-runtime-ui` rendered-player witness exercises the same Layout and actual host picker: a pointer press on the cover is consumed by RuntimeUI, the same coordinates after dismissal increment the Controller's Property once, and an outside click does not increment either count. Package readback proves there is no authored Input Region; screenshot assertions prove both the cover and the transient sprite render, and the DevTools input trace identifies the live region and shows the UI consuming the earlier press. This is a rendered RuntimeUI integration test through the real player, not a new graphics requirement for the existing selector-only `runtime-ui` CLI runner. The generic CLI runner remains graphics-free; no new public coordinate-click or rendered-runner Test input contract has been introduced.

Local implementation evidence on top of `f92591c96`:

| Check | Result |
| --- | --- |
| `noveltea test run ui-probe` and full `tests/native_cli/spatial_reference_f.py` | Passed; selector, all negative spatial witnesses, mock, and Neutral renders |
| `scripts/spatial-reference-fixtures.py package/readback/capture/verify --fixture f-runtime-ui` | Passed; `build/reports/spatial-756-local/ui-probe/f-runtime-ui/` |
| `python3 scripts/test-spatial-2d-baseline.py` | 10 passed |
| `noveltea --no-daemon --project tests/projects/feature-lab --json test run` | 43/43 passed, 0 blocked/failed/errors; existing informational diagnostic `hotspot.authoring.target.none` |
| `cmake --build --preset linux-debug --target noveltea-benchmark-app cxx-policy module-boundary-policy noveltea-schema-version-policy public-header-probes module-dependency-inventory` | Passed |
| `pnpm -C editor run check` | Passed; schema, generated contracts, lint, typechecking |
| `pnpm -C editor run test` (concurrent with native build) | 2717 passed, 286 skipped, 1 Project Explorer test timed out; the same file passed in isolation (26/26) |

The harness accepts `--fixture phase4` to run all four permanent Fixture F schedules. The CLI driver executes every negative coverage witness and the selector Test before its `--semantic-only` early return. Feature Lab is already covered by its existing tests and was not edited; the transient/UI arbitration case belongs to dedicated Fixture F.

The complete Editor test rerun passed (2718 passed, 286 skipped; no failures), and `pnpm -C editor run engine:preview:build` completed with the installed Emscripten SDK. The integration reports are in `build/reports/spatial-756-local/integration/`. The subsequent test-only addition for the exact Save Contract passed its 25-case TypeScript suite.

### Room query and detached Stage closure regression

The Session compass reads the Hall-owned `compass-speed` Property as well as the global click count. Gallery entry changes the Hall Property from 60 to 90, which the same mounted Controller observes immediately and the restored Session observes on reconstruction. All four rendered schedules passed again with that change; reports are in `build/reports/spatial-756-local/room-query/`. The additional Room dependency legitimately introduces other Stage records into the focused source closure. Detached Stage preparation and the private render worker previously rejected multiple Stage definitions even though there was only one exact requested mount. They now permit the admitted dependencies, retain exact mount identity, and select an explicit camera by the requested Stage's wire identity instead of the first Stage definition. The CLI driver reproduces the prior preparation failure and verifies repeated Neutral Stage/Room renders and explicit camera parity after the fix.

Additional local evidence on top of `731c09b446a1307725749c9626e7479cb7ce5c02`:

| Check | Result |
| --- | --- |
| Native domain closed SceneInstruction vocabulary | 65 assertions passed; fixed stale count (31 → 32) and asserted `RunStageActivityInstruction` |
| Native Controller resource/Save Contract test | 14 assertions passed |
| Native representative compiled Project golden | 47 assertions passed |
| TypeScript compiled-project-wire suite | 25 cases passed |
| Exact unchanged minimal golden Save Contract | C++ and TypeScript both produce `sc2:d10b8a2c1704d33e625412fc2e6cb69a`, unchanged from `c48bbc6de82b79304436c491df2d31c7e05ea5e4` |
| Focused host Controller, Activity, SFX and FocusedPreviewPresenter tests | 10 cases, 1155 assertions passed; includes restoring a retained checkpoint while a live Activity owns a transient subtree, fresh Activity Session identity, reset/scrub Neutral behavior and disposal |
| Debug CLI driver with staged worker | Passed, including explicit camera parity and Neutral renders; development identity `dev:phase4-focused-731c09b44` |
| Pinned clang-format on touched C++ files | Passed |

The first full native build failed on the stale SceneInstruction vocabulary assertion; the already-failed invocation was interrupted while draining the long schema-certifier translation unit. The corrected domain, content, tooling, host, CLI and worker targets built successfully, but the full native build/quick lane has not completed. A clean historical checkout at `c1c7a9667812106ca9ae496bea812ad50d6c01b7` is prepared for rebuilding the lost matched baseline. Full clean-revision verification, including the remaining native save-codec and finite-operation Skip witnesses and matched performance, remains pending. The unrelated roadmap edits have not been staged.

## Performance gate

Use the matched-host command from #756, including `--workload all --frames 300 --repeats 3 --require-clean --check-phase4-gates --matched-baseline <historical-report-dir>`. The comparator writes `phase4-gates.json`. Both historical #653 workloads require zero depth allocations, at most one color allocation, at most four spatial passes, zero unchanged structure and batch rebuilds, and zero controller work. The independent animated motion workload intentionally rebuilds moving batches and retains its merge-efficiency check; all other Phase 4 counter limits still apply. Median trial p50/p95 tolerances remain +5%/+10%.

Controller counters are cumulative Engine-lifetime diagnostics: host callback dispatch attempts (including a missing-method probe) and successfully admitted transient nodes, including expanded subtrees. They cannot reset when a controller is unmounted or a session is replaced. Zero is therefore evidence of no controller dispatch or admitted transient work, not an estimate based on authored definitions. A missing counter or incomplete diagnostic sample set fails the gate.

### Maintainer-requested minimal verification pass

At source revision `8e3519b0c26ae1ef733f1d6f738e4ee0bf5dfe9f`, the maintainer requested minimal checks rather than the lengthy native suites. Reused the passing functional, Editor, Web, policy and Feature Lab evidence above, and reran the already-built focused host tests (10/10, 1155 assertions), domain vocabulary test (65 assertions), native Save Contract test (14 assertions), benchmark runner tests and Python comparator tests (10/10). No additional broad native test suite was run. No production source changed in this pass.

The previous historical raw reports and binaries were removed during disk-space recovery. Instead of rebuilding the historical toolchain, ran the following deliberately reduced performance smoke test with the existing production CLI (the Debug CLI lacks the pinned FFmpeg distribution):

```sh
xvfb-run -a python3 scripts/spatial-2d-baseline.py \
  --cli build/cli/linux/noveltea \
  --benchmark build/linux-debug/apps/benchmark/noveltea-benchmark-app \
  --revision 731c09b446a1307725749c9626e7479cb7ce5c02 \
  --workload all --frames 30 --repeats 1 \
  --output build/reports/spatial-756-local/final-short-benchmark-production
```

All six reports completed. Host `cluster0.lawdeep.com`, Linux 6.1.0-35-amd64 x86_64, X11/OpenGL 4.3, GNU 12.2.0 Debug, benchmark DevTools false, tracked source dirty true (unrelated roadmap changes). Benchmark binary SHA-256 `99d1ce875dcb1e685e9b42d344902710cc4a42e4a284431ff179e7dec8f4f4e5`; production CLI SHA-256 `42013304011800eeb650a3d35173c78ddaecd0a419646a43e9a85a7adb77537f`. The static, active and motion package SHA-256 values match the previously certified Phase 3 candidate exactly. The benchmark's engine source is unchanged between its recorded revision and the current implementation revision.

| Diagnostic maximum (30 snapshots each) | Static | Active | Motion |
| --- | ---: | ---: | ---: |
| Spatial passes | 4 | 4 | 4 |
| Spatial depth allocations | 0 | 0 | 0 |
| Spatial color allocations | 1 | 1 | 1 |
| Unchanged structure rebuilds | 0 | 0 | 0 |
| Unchanged batch rebuilds | 0 | 0 | 34 (animated batches) |
| Controller callbacks invoked | 0 | 0 | 0 |
| Controller transient nodes allocated | 0 | 0 | 0 |
| Minimum merged quads | 0 | 0 | 63 |

All sampled deterministic counter limits passed, including the explicit motion-batch exception. Timing observations (milliseconds; historical values from the Phase 3 ledger, not a fresh matched run):

| Workload | Historical median p50 / p95 | Smoke p50 / p95 |
| --- | ---: | ---: |
| Static | 59.544 / 93.485 | 93.285 / 172.666 |
| Active | 60.580 / 94.287 | 89.465 / 94.061 |
| Motion | Not a timing gate | 22.217 / 29.571 |

The smoke timings warrant caution: static p50/p95 and active p50 exceed the nominal historical tolerances. A single short, non-clean run with no fresh historical leg cannot establish or rule out a regression. No matched timing pass is claimed, and the formal thresholds remain unchanged. The complete matched-host check is deferred, not passed. No full lengthy suites were started during this pass.

### Timing recheck

At the maintainer's request, repeated both pinned workloads with the same benchmark executable and byte-identical packages above, using the full three trials of 300 measured frames in the clean profile, sequentially under Xvfb with no concurrent build or test-suite execution. Raw reports and host observations: `build/reports/spatial-756-local/timing-recheck/`. The benchmark invocation used `--scenario engine-feature-lab --feature-lab-package <existing-package> --width 1280 --height 720 --clock-policy fixed-step --warmup-seconds 0 --frames 300 --repeats 3 --raw-samples --profile clean --output <report>`. All six trials completed.

| Workload | Historical median p50 / p95 (ms) | Recheck median p50 / p95 (ms) | Change p50 / p95 |
| --- | ---: | ---: | ---: |
| Static | 59.544 / 93.485 | 57.136 / 89.689 | -4.04% / -4.06% |
| Active | 60.580 / 94.287 | 57.943 / 90.611 | -4.35% / -3.90% |

The initial smoke timing concern did not reproduce. All four rechecked timing values satisfy the numerical tolerances against the historical ledger. This is strong scoped evidence, not a formal matched-host gate pass: the original historical raw files remain unavailable, the existing benchmark identifies its tracked source as dirty, and the diagnostic counter run remains 30 frames per workload. No acceptance thresholds changed.

## Accepted exceptions and deferred qualification

All six invariance axes have functional witnesses above; the dedicated native illegal persisted Activity-blocker and finite-operation Skip test executions were not repeated after the build directory was cleared. The full native build/quick lane, exact clean-revision consolidation and fresh matched-host timing remain unverified. Feature Lab remains unchanged; prior 43/43 passing evidence is retained. Following the passing three-by-300-frame timing recheck, the maintainer approved closing #756 on this reduced scope. ADR 0010 is accepted; the maintainer subsequently closed #757 as unnecessary after #756 acceptance. No additional Phase 4 qualification issue remains open, and no formal gate pass is implied. The scoped smoke test and timing recheck are not a full V2 certification pass.
