# Spatial presentation Phase 3 certification (#725)

**Status: in progress; not accepted.** The remaining gates below must be
qualified before changing ADR 0007 to accepted. This ledger distinguishes
preflight observations from clean-revision qualification.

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

## Outstanding acceptance gates

- Real-player scripted pacing, lock versus skip, page and history semantics;
  save/load, rollback, scrub, semantic skip, replay and pause-clock evidence.
- Native/WASM comparison with declared backend-specific tolerance, atlas
  eviction/overflow, subpixel phases, detailed glyph shaping and shadow
  isolation witnesses.
- A–C and all authored Feature Lab tests at the candidate revision, CLI
  graphics-free verification, Linux debug/release, Web and policy gates,
  editor and Android qualification where available.
- Exact #653 parity counters and text frame budget at a clean measured
  revision. The benchmark script prepares both workloads; the Phase 3 gate
  uses 300 samples in each of three trials, with the text budget applied to
  the median trial p95 at 1920 × 1080 reference / 1280 × 720 viewport.
  Software-renderer observations must not be represented as hardware-GPU
  qualification.
