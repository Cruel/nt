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

## Remaining acceptance work

- Extend Fixture G beyond this initial witness: multi-profile isolation and
  user-settings persistence, real remapped input dispatch, shell TextLog jump,
  rollback barrier, Hide UI, Auto-Advance, hold/toggle skip and locked-pause
  behavior; integrated physical DSP/ducking, seek and speech-driven rendering.
  The headless test port intentionally does not provide physical audio seek.
- Complete all six joint invariance axes and actual pixel witnesses for active
  text and sanitized history; verify CLI/Electron round-trip on Fixture G.
- Run the complete required native and CLI certification selection including
  Feature Lab cold/warm tests, agent kit synchronization and generated-schema
  hash parity, and all repository policy checks.
- Run the integrated Web/WASM player and preview/audio/profile smoke gates,
  Electron checks/tests, graphics-free CLI candidate closure, and matched-host
  release 2D baseline gate. Prior #793 or Phase 5B results are not substitutes
  for current-revision V2 evidence.
- Only after all gates pass, record the exact certified revision, accept ADR
  0014, update the spatial roadmap and close the issue. V3 remains separate.
