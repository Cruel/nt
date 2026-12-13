# Canonical sparse YAML and VN player loop (#794)

**Status: In progress — V2 not certified.** ADR 0014 remains proposed. This
ledger records partial implementation evidence, not acceptance of #787.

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

## Remaining acceptance work

- Certify GPU speech-driven rendering. Repeat the six-axis witnesses and
  Editor/CLI round-trip as part of the exact final-revision gates.
- Resolve the three full Editor test failures and certify the pinned historical
  benchmark archive under the canonical YAML reader without changing its
  workload or relaxing the matched-host comparator.
- Run the complete required native and CLI certification selection including
  Feature Lab cold/warm tests, agent kit synchronization and generated-schema
  hash parity, and all repository policy checks.
- Run the integrated Web/WASM player and preview/audio/profile smoke gates,
  Electron checks/tests, graphics-free CLI candidate closure, and matched-host
  2D baseline gate with matching build configurations. Prior #793 or Phase 5B results are not substitutes
  for current-revision V2 evidence.
- Only after all gates pass, record the exact certified revision, accept ADR
  0014, update the spatial roadmap and close the issue. V3 remains separate.
