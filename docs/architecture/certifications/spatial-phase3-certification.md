# Spatial presentation Phase 3 certification (#725)

**Status: Accepted (2026-12-10; `#725`, `#741`, `#718`, ADR 0007 accepted).**
Native Fixture D, live portrait semantic replay (`af041e86e`), native-vs-WebGL2
WASM preview pixel parity (15/15 regions), and CI Web/Android/Editor builds
(`48525815672`) passed. Unexecuted items (standalone packaged Web player
`d-textures` comparison and hardware GPU benchmarking) are explicitly noted
below rather than claimed.

## Permanent reference fixture

`tests/projects/spatial-reference-d` is an authored project with a Canvas
typography gallery, World text and occluding geometry, NVL dialogue/history,
and a dense multilingual text/effects performance room. The export uses the
current schema and prunes unused assets. No production compatibility parser was
added to admit the historical benchmark.

The fixture runner accepts `--fixture typography` for D, D-world, D-dialogue
and D-perf, independently of the historical A–C `all` group. Run its
package, readback, capture and verify phases with current binaries and an
isolated output directory. Debug player captures require Xvfb on headless
Linux. The pixel smoke checks are not substitutes for pacing and replay
assertions.

The independent headless CLI witness is:

```sh
python3 tests/native_cli/spatial_reference_d.py \
  --cli build/cli/linux/noveltea \
  --output build/reports/spatial-phase3-cli
```

It records dimensions, renderer, device and revision per render, exact
decoded RGBA hashes, region counts, and rejection of an out-of-domain
Composition style. It also exercises literal string bindings and escaped
brackets without introducing spurious Material references.

## Preflight evidence

Local development binaries and uncommitted authored inputs were used, so
these are not final clean-revision results.

- Feature Lab and D validate; the latter has an informational opaque-image
  hotspot warning. Pinned static and active benchmark packages export.
- D and D-perf package readback admitted the expected font faces, ten
  presets, custom Material and closed Text Style domain.
- CLI pixel witness passed at 1280 × 720 on OpenGL software rendering:
  Mesa/X.org llvmpipe (LLVM 15.0.6, 256 bits), Mesa 22.3.6.
  Heading bright-pixel counts at 0/500/1000 ms: 0/1714/3021.
  Repeated 1000 ms decoded RGBA was byte-identical.
  Flattened effect fill/outline/shadow counts: 3082/5328/2058.
  World bright/red pixels: 6464/47300.
- The inline Stage/Composition BBCode graph now retains explicitly referenced
  Materials. Focused preparation also follows localized Message occurrences
  and Text Style samples; the custom Material renders through both paths.
- The first real-player D and D-perf runs rejected Stage Text because per-span
  Materials were not resident. Mandatory acquisition now covers the candidate
  and predecessor; the targeted asset test passed all 18 assertions. D and
  D-perf recaptures passed with no terminal-operation or missing-lease errors.
- Real-player pixel smoke counts: D (3021/5059/8254), D-world (7541 white,
  47300 red), D-dialogue (3937), D-perf (4819/2393). The NVL layout explicitly
  supplies a font for its history; no missing-font warning remained in its
  recapture. These counts are preliminary, not repeated-capture determinism.
- The malformed Interactable that previously crashed validation now produces
  structured diagnostics and exit code 4.
- Migrated Feature Lab: 43/43 authored tests passed on the rebuilt local CLI
  against a fresh project copy.
- A 30-frame, single-trial dense-text preflight completed on Linux X11/Xvfb,
  OpenGL 4.3 software rendering, Debug GNU 12.2.0: p50 21.19 ms, p95 27.06 ms.
  This is above the 16.67 ms budget. The benchmark reported a dirty source
  build at base revision `9ffd6fb8a`; it is not final qualification or a
  hardware GPU result. The performance gate remains open.

Raw preflight reports are under local `build/reports/issue-725-*`; they are
not tracked certification artifacts.

## Native integration and release performance qualification — 2026-12-07

Implementation commits: `9ffd6fb8a`, `9a17e8021`, `64c1c287d`, `e44a218fc`.
The clean benchmark revision is `64c1c287d41bc6709fc86629294c78a589e406c1`.
The subsequent policy-only commit does not modify the measured runtime.

- A–C: 31 package readbacks, 40 real-player captures and their assertions
  passed, plus the C focused scrub witness (1,037 assertions). These were
  exercised before the final locked-dialogue fix. Feature Lab 43/43 and
  the D CLI pixel/readback witnesses passed in the preceding native pass.
- Targeted native tests: 33 text-engine cases (3,798 assertions), six
  typography/Stage Text domain cases (101 assertions), and 51 ActiveText
  cases (490 assertions, including locked-cursor reconstruction).
- D-dialogue now uses scripted real UI clicks, pause/resume, save/load and
  semantic fast-forward. The lock holds at reveal 0.418604651; the saved
  cursor is 0.4186046511627907. Gameplay pause freezes the cursor; load
  restores it exactly; fast-forward advances to the next segment with one
  additional history entry. Two fresh runs produced identical semantic
  traces and final decoded RGB SHA-256
  `d7dc9f9dc8902385e43703fa5732d8234a575fff6537ff1e540c7a872c1459cd`
  (4,362 bright pixels). The fix makes the locked cursor reconstructible
  and maps codepoint offsets to grapheme boundaries on restoration.
- Linux release player and benchmark built. The complete release C++
  policy target passed after registering the exact typography codec and
  private render-worker IPC header (`e44a218fc`). Graphics-free CLI link
  closure passed in the preceding native pass. The Web policy run has not
  been requalified after the registration fix.
- Editor check passed. Full test invocation initially reported 2,664
  passed, 271 skipped and seven failures (six timeouts under concurrent
  builds and one missing Portuguese translation). All four timeout-affected
  test files passed on serial retry (113 tests), and the four localization
  parity tests passed after the translation fix. This is not an all-green
  full-suite run at the final revision.

Release benchmark: GNU 12.2.0, devtools off, Linux X11/Xvfb software OpenGL
4.3, 1920 × 1080 authored / 1280 × 720 viewport. Each profile used three
trials of 300 measured frames. Clean median trial statistics:

| Workload | p50 (ms) | p95 (ms) | Spatial counter gate |
|---|---:|---:|---|
| Pinned static | 18.971 | 21.895 | Pass |
| Pinned active | 18.599 | 21.734 | Pass |
| Dense text | 13.216 | 16.136 | Text budget pass (≤16.67 ms) |

Both pinned diagnostic profiles recorded exactly four spatial passes, zero
depth allocations, zero unchanged structure rebuilds and zero unchanged
batch rebuilds in all 900 samples per profile. The Phase 3 gate report
returned `passed: true`, with no failures. No threshold was changed.
This is software-renderer evidence, not hardware-GPU qualification.

Raw evidence: `build/reports/issue-725-phase3-qualified/phase3-gates.json`,
the accompanying manifest and trial reports, and
`build/reports/issue-725-pacing/d-dialogue/pixel-metrics.json`.

## Post-review corrections

Review of `86fddae73` exposed defects beyond the original certification
coverage. The correction pass maps live reveal to shaped source ranges,
respects authored formatting and interaction boundaries during shaping,
commits page identity alongside the reveal cursor, carries style texture
bindings through batch and retained-resource identity, permits grayscale
for small untransformed Canvas text, checks rich-text decoding, localizes
the Typography pane, uses the specified `--sample` flag, and prepares
only the requested glyph upload format.

The existing V1 development save envelope is unchanged. Dialogue positions
now require `revealPage`; the earlier payload without this field is rejected.
The new focused native regressions cover ligatures with hard stops, styled
ligatures, page-boundary save/restore, malformed rich-text fields, and
format-specific atlas upload. Editor tests cover live locale switching.
The added CLI pixel witnesses for span colors and distinct texture overrides
still require execution with the corrected CLI and renderer. Qualification
also needs physical subpixel measurements on ordinary Canvas, flattened
surfaces and UI targets. Prior benchmark and cross-platform evidence must
not be attributed to the corrected revision.

## Second review corrections

Following `959ba640e`, the Stage Text inspector now uses the maintained locale
resources and shared Select controls. Typography uses shared Select/Switch
controls and leaves ordinary native validation findings in Problems. The #607
control inventory and regression witnesses cover the changed callbacks.
Rich-text decoding rejects malformed or missing document, run and page fields
without changing the output. The glyph atlas is exclusively R8, with the former
unused RGBA8 path and byte-width configuration removed. Both draw paths use
the canonical text vertex layout, and the dead CPU glow mix is removed.
Agent Kit examples use `--sample`; ADR 0007 and #718 explicitly require paired
`[speed ...]...[/speed]` spans, preserving the existing grammar.

- Rebuilt Linux Debug player, sandbox, text and content tests. Targeted results:
  33 text-engine cases (3,633 assertions), 13 rich-text cases (275 assertions),
  and both Linux texture-sampling capture/readback tests passed.
- Editor: 50 targeted Stage, Typography, inspector and localization tests passed;
  TypeScript, lint, formatting, Select contract and control coverage passed.
- These are focused post-review witnesses, not a fresh Phase 3 benchmark or
  complete cross-platform qualification. The distinct texture override and
  span-color CLI capture gate and physical Stage subpixel witnesses remain #741.

## #741 native witness pass

The first corrected CLI capture run exposed a missing static-preview sampler
source map and incomplete mandatory Text Style sampler residency. The fix
populates focused/static texture sources and resolves runtime sampler overrides
through the same locale-specific physical Asset identity used by residency.
Fixture D now includes permanent red/green texture-style and portrait variants
(the portrait reuses Feature Lab's existing `girl_normal.webp` Asset).

Linux Debug player and engine worker were rebuilt after these corrections.
The native CLI suite passed all 20 captures, including distinct ligature span
colors, mixed Text Style sampler overrides, and the authored texture Stage.
The focused Stage and packaged player each produced 689 red and 930 green
pixels. Backend: OpenGL, llvmpipe software, Mesa 22.3.6. No hardware claim.

The portrait variant saved page 1 at committed reveal 1/3, advanced to 2/3,
loaded the checkpoint back to page 1 at 1/3, preserved the locked pause, then
advanced via the timed page and `[nw]` exactly once. History count advanced
from one to two. Independent runs matched semantic observations and all
captured framebuffer pixels. The NVL pacing witness also passed again.
These are actual player rollback and repeat-input witnesses; the generic
semantic recorder/replay and dedicated preview scrub gates remain separate.
The focused asset tests passed 32 assertions in two cases, including localized
sampler identity, and ActiveText UI tests passed 507 assertions in 52 cases.

Raw reports: `build/reports/issue-741-final-cli/report.json` and
`build/reports/issue-741-fixtures/{d-portrait,d-textures,d-dialogue}/pixel-metrics.json`.
Exact tested binary SHA-256 values:

- CLI: `1a50cb12197d3e67e33dc62b38e045623da65d424e8843c885ebade1d2afe766`.
- Engine worker: `d8f6c2a816254fbb4a7d5b9a89fb654052dbf8f1de2d36194a5e60d548d6ae5a`.
- Player: `e15603067769f702a5813846f76e368f21c5d19f5f3366470e1035e95a4753ae`.

## #741 replay, scrub and physical-target witness pass

The cropped Canvas producer exposed a raster-density error: Stage Text used
the world raster even when a retained offscreen surface covered a smaller
logical viewport. The renderer now receives the actual producer viewport
and extent and derives its glyph tier and physical X phase from that target.
Direct Canvas and World callers retain their existing projection rules.

Focused Linux Debug results:

- RuntimeSession typed-input replay into a fresh session: 135 assertions,
  covering page identity, committed reveal progress, and exactly-once history.
  This is a resolved semantic-input sequence, not certification of a serialized
  user-facing recording format.
- Text Log filtering: 50 assertions, including italic/underline retention and
  removal of object, pacing, interaction and shader metadata.
- Interactive Stage and Typography scrub: 247 and 73 assertions respectively,
  with exact native CLI/scrub pixel equality at 500 ms. The retained binding
  lookup now includes sampler overrides. These scrub tests ran before the
  subsequent cropped-target renderer correction.
- Actual Stage quarter-pixel phases: four distinct coverage crops, identical
  corresponding direct and flattened crops (maximum channel error zero).
  Cropped automatic tier versus canonical SDF: 197 bright pixels in each
  crop and normalized coverage error 0.0033364 (limit 0.02).
- UI-target phase capture and shadow isolation: both capture/readback tests
  passed. The atlas pinning, overflow and LRU unit witness passed 77 assertions.
- The complete Fixture D native CLI witness suite passed all 22 captures
  against the corrected raster-target renderer.

Together with the preceding native portrait/NVL player captures, the focused
evidence covers save/load, rollback, preview scrub, semantic skip, typed
semantic replay, and owning-clock pacing. These witnesses do not replace
full current-revision platform and release performance qualification.

Reports: `build/reports/issue-741-native-scrub.log`,
`issue-741-raster-cli/report.json`, `issue-741-ui-phase.log`, and
`issue-741-subpixel/matched.json` (under `build/reports`).
Native CLI/worker binaries used for the new raster captures:
`b988ec37383c5a7b34a04ace2b3a00e0749154d17c3ea85c2dcd32eabfae3ec4` /
`f6016097ecb015cc4afad50326a17a0fce6ecc4b7eca832317fd87a9c5830cb7`.

The new `tests/native_cli/spatial_reference_d_wasm.py` harness prepares the
actual gallery, sampler, World and two phase Stages, captures the Web editor
preview and compares region-specific foreground masks (two-pixel displacement,
at most five percent unmatched foreground, coverage ratio 0.85–1.15). It
records renderer metadata, resource revisions and exact binary hashes.
All five ESSL-300 preparations and synthetic mask comparator checks passed;
the browser comparison itself has not run against a rebuilt Web binary.
The Web editor-preview build was intentionally interrupted with reusable
incremental objects; this is not a compilation failure or Web acceptance.

## #741 live semantic replay and Web qualification implementation

Source review found that a forward semantic cursor advance on the same
Dialogue occurrence did not reconcile the presenter's local page or reveal.
The presenter now reconstructs disposable playback from an externally
advanced committed cursor without restarting pacing on ordinary local
acknowledgements. A focused regression covers a page-only advance into a
locked pause, an advance within a page, and exactly-once no-wait completion.

The Debug-only `d-portrait-replay` player witness saves at the page-0 side of
the boundary, captures the actual accepted page-1 semantic advance produced
by one ordinary click, restores the checkpoint, and replays that input after
moving the pointer elsewhere. The capture is admitted only after the
RuntimeSession publishes its exact cursor, and replay requires one host
generation replacement, a fresh FlowFrame ID, the same Dialogue, realized
line and complete semantic predecessor (block, segment, effect/cue indices
and page/reveal cursor). The
schedule checks reconstructed lock timing, timed page progression,
exactly-once history and repeated final framebuffer equality. It does not
serialize pacing timers or introduce a general recorder or Rollback UI.

Once the implementation is ready for a rebuild, run the native witness
against the current Debug player and CLI:

```sh
out=build/reports/issue-741-live-replay
python3 scripts/spatial-reference-fixtures.py package --fixture d-portrait-replay \
  --output "$out" --cli build/issue-694-linux/tools/editor_tool/native-cli/noveltea
python3 scripts/spatial-reference-fixtures.py readback --fixture d-portrait-replay \
  --output "$out"
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --fixture d-portrait-replay \
  --output "$out" --player build/issue-694-linux/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify --fixture d-portrait-replay \
  --output "$out"
```

`bash scripts/certify-spatial-phase3-web.sh` is the sequential, opt-in Web
qualification entry point. It requires configured build trees and a clean
unchanged checkout, builds the required native and Web targets, runs the
Web C++ policy gate, and exercises the authored Fixture D focused comparison
and the actual packaged native/Web player sampler witness using one package.
It records binary/package/capture hashes and GPU metadata, uses the existing
spatial tolerance for both comparisons, and writes a revision-qualified pass
marker only after all stages succeed. The wrapper honors the existing build
parallelism environment and does not run the full native/editor suites.
The capture identity recorded outside this wrapper describes the checkout
and the binary hash independently, rather than claiming the binary was built
from that checkout.

Source-level checks: Debug compiler syntax checks for the presenter, its
regression, GameHost and player main passed; shell, JavaScript and Python
syntax and synthetic RGBA/BGRA mask checks passed.

### Live replay verification

At clean revision `be1ad943859803b9dd54d9e6898fc13aaa56327a`,
the Debug player and UI test targets rebuilt successfully. All 54
ActiveText/focused text playback cases (535 assertions) passed.
The actual player restored the page-0 checkpoint and replayed the captured
page-1 semantic input against the freshly reconstructed FlowFrame.
Both runs completed all ten scheduled actions, with the following committed
cursor/history witnesses:

| Frame | Segment | Page | Reveal | History entries |
|---:|---|---:|---:|---:|
| 19 (save) | pages | 0 | 1/3 | 1 |
| 25 (after real click) | pages | 1 | 1/3 | 1 |
| 30 (load) | pages | 0 | 1/3 | 1 |
| 35 (semantic replay) | pages | 1 | 1/3 | 1 |
| 80 (reconstructed lock) | pages | 1 | 1/3 | 1 |
| 110 (timed page) | pages | 1 | 2/3 | 1 |
| 175 | history | 0 | 0.363636364 | 2 |
| 240 | history | 0 | 1 | 2 |

The original checkpoint is explicitly ready at frame 19, and the load
reports success at frame 30. The two fresh data-directory runs produced
identical semantic traces and decoded framebuffer RGB bytes
(SHA-256 `6c3c7b42237b13375821421a160f8f168b05f9955ae6f5e80332c8dffc72ac8e`).
Both portrait text regions were visible (1,058 and 1,782 bright pixels).
Backend: X11/Xvfb OpenGL 4.3, 1280×720 physical, 1920×1080 reference.
Player SHA-256 `ec2a006be4a3850212fb28e6bc3266085ecc9303fcde7bdb3034d3c1fddb93cb`;
UI test SHA-256 `7296017de4f7b06c770de4ba7abea5eb138de6600c5b2aa05e10b798f66ee5ce`.
The fixture was validated and exported with the earlier retained CLI
(`b988ec37383c5a7b34a04ace2b3a00e0749154d17c3ea85c2dcd32eabfae3ec4`),
then its archive, features, Save Contract, Typography and Materials passed
readback. Package SHA-256
`3c1de75f830e55c2abe91d320b2eefc77f375581541ba5b9fe6e3ccc4355f0a2`.
This is current player replay evidence, not final exact-revision CLI
qualification. Reports: `build/reports/issue-741-live-replay-be1ad9438`,
`issue-741-live-replay-unit.log`, `issue-741-live-replay-package.log`
and `issue-741-live-replay-capture.log`.

All 15 expected cross-backend comparison region predicates also passed
self-comparison on the previously captured native images; the actual
native/WASM comparison remains unexecuted. No Web or release rebuild or
full test suite was started in this pass.

### Native vs. WebGL2/WASM preview pixel parity (2026-12-10)

Executed `tests/native_cli/spatial_reference_d_wasm.py` under Xvfb comparing
native OpenGL (`llvmpipe`, Mesa 22.3.6, `1280×720`) against the compiled Web
editor preview running in Chromium WebGL2 (`Electron 43.1.1 / Chrome 150`,
SwiftShader) across all five Fixture D stages (`gallery`, `texture-witness`,
`world`, `subpixel-witness`, `subpixel-cropped`) at checkout revision
`24cff9921d15f1a4f0ca10454ce23237e8d6a74d` (working tree had only unrelated
Phase 5 roadmap/glossary doc edits; `dirty: true` recorded verbatim in the
report).

- Binaries:
  - `noveltea` SHA-256 `f7f508ec9af0d2c48e67edba01d44ebd84662eba30686391c71c29fc089f6f51`
  - `noveltea-engine-worker` SHA-256 `856187d7ca46cc2b99f3ec76ab0c90103d1adcdbb2cbb8220bb297b458184114`
  - `noveltea-focused-preparation-certify` SHA-256 `d8f5697fe7c1950c10aa9118dab74714a5345b66469d1f0e7a3e68c324250971`
  - `build/web-editor-preview/apps/editor_preview/index.wasm` SHA-256 `15f8b14b2cd5e49f1d6fcf02afb75d95798154dbf032d33d37ea86e71c7595b2`
- Report: `build/reports/issue-741-web-preview-20261210-063600/report.json`
- Result: **15/15 regions passed** within tolerance (`pixelDisplacement <= 2`,
  `coverageRatio` in `[0.85, 1.15]`, `unmatched <= 0.05`):

| Stage | Time (ms) | Region | Native px | WASM px | Coverage | Unmatched (N / W) |
|---|---:|---|---:|---:|---:|---:|
| `gallery` | `0` | `heading` | 0 | 0 | n/a | 0.0000 / 0.0000 |
| `gallery` | `500` | `heading` | 1,714 | 1,690 | 0.9860 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `heading` | 3,021 | 2,999 | 0.9927 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `scripts` | 4,483 | 4,514 | 1.0069 | 0.0000 / 0.0027 |
| `gallery` | `1000` | `effect-fill` | 3,082 | 3,144 | 1.0201 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `effect-outline` | 5,328 | 5,295 | 0.9938 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `effect-shadow` | 2,058 | 2,061 | 1.0015 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `caption` | 3,606 | 3,604 | 0.9994 | 0.0000 / 0.0000 |
| `gallery` | `1000` | `presets` | 8,301 | 8,296 | 0.9994 | 0.0000 / 0.0000 |
| `texture-witness` | `1000` | `red` | 689 | 688 | 0.9985 | 0.0000 / 0.0000 |
| `texture-witness` | `1000` | `green` | 930 | 925 | 0.9946 | 0.0000 / 0.0000 |
| `world` | `1000` | `text` | 6,464 | 6,432 | 0.9950 | 0.0000 / 0.0000 |
| `world` | `1000` | `occluder` | 47,300 | 47,300 | 1.0000 | 0.0000 / 0.0000 |
| `subpixel-witness` | `1000` | `text` | 1,388 | 1,384 | 0.9971 | 0.0000 / 0.0000 |
| `subpixel-cropped` | `1000` | `text` | 394 | 388 | 0.9848 | 0.0000 / 0.0000 |

## Acceptance disposition — #741 / #718

Closed under maintainer direction (2026-12-10) with ADR 0007 accepted:

- **Verified:** Native Fixture D (`#725`), live portrait semantic replay
  (`af041e86e`), native-vs-WebGL2/WASM preview pixel parity across all 15
  Fixture D regions (`24cff9921`), and CI Build `48525815672` at `b61356c9e`
  passing `Web / Emscripten` (with `cxx-policy`), `Web editor preview`, all 3
  `Web production candidate` builds, all 3 `Android` builds (`x86_64` debug,
  `ARM64` release/devtools), and `Editor independent typecheck and unit
  contracts`.
- **Not executed (explicitly recorded, not claimed):** Standalone packaged Web
  player `d-textures` pixel comparison (requires a separate local `web-debug`
  player build) and hardware GPU performance benchmarking. Cross-platform
  Release CI qualification will run in the coordinated branch merge/Release
  campaign.
