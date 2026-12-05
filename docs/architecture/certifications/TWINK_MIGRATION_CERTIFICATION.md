# Combined Twink migration certification (#704)

**Status: incomplete; not approved for closure.** This is the downstream gate for
#700–#703, distinct from upstream Twink #14 and downstream viewport #687.
The native candidate and benchmark witness are NovelTea
`66b3699f61d045a90720bea46d414ccd1b26a067` (including #703 at `9b31b8378`).
The subsequent Clang portability correction is `2eb80a83a8baca9326c833b2651fef2f8fe1ce41`;
it obtains the same duration from the prepared track rather than capturing a
redundant duration in each keyframe sampler. Results below identify which
revision was actually exercised.
The legacy comparison is NovelTea `cb8d8d561deb01e3bbf070d4f38caf4bb3fd99ea`
with Twink `6ea7d7a6816fd80c4d25d8c2d20711595201fc2b`.

## Identity, ownership and precision

The fetched, clean Twink source and remote v0.2.0 tag both resolve to
`5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee`. Upstream #14 and corrective #15
are closed; [run 47496636542](https://github.com/Cruel/twink/actions/runs/47496636542)
passed all ten jobs. No floating reference or downstream fork is introduced.
The Linux candidate compile database contains eleven Twink source commands
(four math, five evaluation, two full), each with C++20, no exceptions and no
RTTI. The dependency policy additionally verifies the forced policy header.
The native player privately links math and evaluation, not full playback.

`noveltea_domain` owns the authored Motion Track contract, validation, writer
and blend semantics, typed channel and marker mappings, and Reactive Driver
constraints/reset/noise. Twink supplies pure math and immutable evaluation
definitions. The engine owns scalar tween handles, occurrence-local prepared
evaluation scratch and clocks, finite marker delivery and presentation
admission. Shared definitions can be sampled concurrently with independent
evaluator instances, not through the same scratch owner. No clock, gameplay
event delivery, authored field or save state moves into Twink. See
[Motion Track](../../engine/MOTION_TRACK.md), the
[runtime dependency policy](../CXX_RUNTIME_DEPENDENCY_POLICY.md), and the
[baseline and owning-slice evidence](TWINK_MIGRATION_BASELINE.md) for the
exact parity witnesses, canonical nanosecond conversion and tolerances.
The existing authored integer-millisecond bounds, typed interpolation,
legacy easing tolerance, discrete endpoint/marker ordering, and near-critical
spring behavior remain the contract, not bitwise parity of floating samples.

## Native Linux results

Fresh configuration in the existing `build/linux-debug` directory reused
the established dependency cache identity. `cxx-policy`,
`module-boundary-policy` (including self-tests), `public-header-probes`,
`module-dependency-inventory`, all three Twink targets and `noveltea-player`
built successfully. The dependency checker verified 339 first-party, 386
dependency and 240 fetched RmlUi compile commands. Pinned clang-format
18.1.8 checked 804 files. The combined source policy initially rejected the
non-throwing Twink `MarkerCrossings::at` call; the checked nullable return,
typed payload and authored index validation plus one documented non-throwing
accessor allowance resolve that failure without enabling standard container
throwing APIs.

| Suite | Cases passed | Assertions |
| --- | ---: | ---: |
| Domain | 29 | 313 |
| Presentation | 218 | 27,150 |
| Tween | 11 | 9,554 |
| Host | 167 | 3,312 |
| Render backend | 121 | 2,936 |
| Runtime | 105 | 2,683 |
| **Total** | **651** | **45,948** |

The standalone Reactive Driver allocation witness passed 10,240 samples with
zero C++ allocations. The focused ASan/UBSan run of Motion Track, Reactive
Driver and TweenService tests (including eight concurrent independent prepared
evaluators with 512 seeks apiece) passed 44 cases / 13,862 assertions with
leak detection enabled. This instruments the animation sources and all linked
Twink math/evaluation sources, not the entire renderer or Catch2 library.

The first render run and isolated CTest rerun failed (five isolated aborts).
Valgrind identified mixed object layouts: an old allocator reserved a 344-byte
map node for `RealizedStageFrame::AmbientMotion`, but the new constructor
wrote the additional prepared evaluator beyond the node. This occurred in an
existing build directory reused across integration of #703. Rebuilding all
affected Stage presentation/transition translation units after invalidating
their header timestamps, with `CCACHE_DISABLE=1`, fixed the failures. The
previously failing epoch case then reported 0 Valgrind errors, all 1,749 heap
allocations freed; all 121 individual CTest cases and the full render suite
passed again. The full host suite also passed after the rebuild. This is
evidence of a contaminated incremental build, not a waiver of a failing test.
Host/render logs also contain missing optional editor-viewport shader notices;
these native tests are not a substitute for the real editor pixel witness.

Reproduce from the checkout using the repository's normal development
environment (with a stable `PATH`, `VCPKG_ROOT`, and build concurrency):

```sh
cmake --fresh --preset linux-debug
cmake --build --preset linux-debug --target \
  noveltea_domain_tests noveltea_presentation_tests noveltea_tween_tests \
  noveltea_host_tests noveltea_render_backend_tests noveltea_runtime_tests \
  noveltea_reactive_driver_allocation_tests noveltea-player twink \
  cxx-policy public-header-probes module-dependency-inventory module-boundary-policy format-check
cd build/linux-debug/tests
for suite in domain presentation tween host render_backend runtime; do
  xvfb-run -a ./noveltea_${suite}_tests --reporter compact || exit 1
done
./noveltea_reactive_driver_allocation_tests
valgrind --error-exitcode=88 --leak-check=full \
  ./noveltea_render_backend_tests 'Ambient Motion Track epochs*'
```

For the focused sanitizer run from the root, use the Catch2 installation from
the configured Linux build:

```sh
p="$(sed -n 's/^VCPKG_INSTALLED_DIR:PATH=//p' build/linux-debug/CMakeCache.txt)/x64-linux-noveltea"
t=build/linux-debug/_deps/twink-src
mkdir -p build/reports/issue704
c++ -std=c++20 -O1 -g -fno-exceptions -fno-rtti -pthread \
  -fsanitize=address,undefined -fno-omit-frame-pointer \
  -include engine/include/noveltea/core/compiler_policy.hpp \
  -Iengine/include -I"$t/include" -I"$p/include" \
  tests/core/motion_track_tests.cpp tests/core/reactive_driver_tests.cpp \
  tests/animation/tween_service_tests.cpp engine/src/core/motion_track.cpp \
  engine/src/core/reactive_driver.cpp engine/src/core/spatial_math.cpp \
  engine/src/animation/tween_service.cpp "$t"/src/math/*.cpp "$t"/src/evaluation/*.cpp \
  "$p/debug/lib/manual-link/libCatch2Maind.a" "$p/debug/lib/libCatch2d.a" \
  -o build/reports/issue704/animation-sanitized
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  build/reports/issue704/animation-sanitized --reporter compact
```

## Before/after animation workloads

Run `python3 scripts/benchmark-twink-migration.py` on the clean candidate.
It extracts the exact archived legacy sources and old/new Twink sources without
changing the checkout; the current adapter sources are compiled from the working
checkout. Both versions use identical workloads and GCC 12.2, `-O2 -DNDEBUG`,
C++20, exceptions/RTTI disabled. The following are medians of three alternating
runs on dev-lawdeep (AMD Ryzen 7 5700G, Linux x86-64), microseconds per operation.
Allocation counts below are the total C++ allocations per repetition, not bytes
or a claim about every system allocation. Checksums are emitted for every run.

| Workload (operations per repetition) | Legacy µs/op | Current µs/op | Legacy allocations | Current allocations |
| --- | ---: | ---: | ---: | ---: |
| Scalar start (64) | 0.578 | 0.234 | 585 | 7 |
| Scalar frame, 64 tweens (1,024) | 3.399 | 1.983 | 0 | 0 |
| Reactive frame, 64 mixed spring/damping drivers (4,096) | 4.616 | 81.517 | 0 | 0 |
| Small nested track, owning sample (5,000) | 0.550 | 3.597 | 59,950 | 689,950 |
| Small nested track, definition preparation (200) | — | 3.082 | — | 25,800 |
| Small nested track, first sample on fresh scratch (200) | — | 0.232 | — | 1,000 |
| Small nested track, warmed prepared sample (5,000) | — | 0.127 | — | 0 |
| Large nested track, owning sample (5,000) | 49.660 | 181.409 | 1,263,318 | 17,158,318 |
| Large nested track, definition preparation (200) | — | 171.479 | — | 662,200 |
| Large nested track, first sample on fresh scratch (200) | — | 2.798 | — | 1,000 |
| Large nested track, warmed prepared sample (5,000) | — | 2.614 | — | 0 |

The small and large nested workloads each contain two sequential stagger
segments (two or 64 target channels, respectively), with fractional,
out-of-order sampling. Prepared sampling improves the legacy per-sample cost
by about 4.3x and 19.0x; current owning sampling is 6.5x and 3.7x slower than
legacy because it rebuilds the definition and returns owning channel maps.
Keep the owning convenience path out of repeated realization/scrub loops.
Scalar start and frame stepping improve, including start allocations. The
motion checksum differs at the expected floating-point rounding level
(large: 2195036.58517 vs 2195036.5875); the reactive checksum is identical
(-79711.0740352). The exact fixture assertions, not aggregate checksums alone,
are the behavioral parity gate.

**Unaccepted regression:** the reactive workload is about 17.7x slower
(+76.9 µs per 64-driver frame; roughly 1.27 µs per driver in this workload).
The adapter reconstructs validated Twink solver state for each step and the
certified Twink solver uses robust long-double coefficients and checked
numerics. These are candidate contributors, not a profiling-proven split of
the cost. Do not bypass the certified library or restore a duplicate legacy
solver to conceal this result. Maintainer acceptance or further optimization
and measurements are required, as is representative actual editor/player
frame/scrub timing; this microbenchmark is not an end-to-end frame gate.
Raw output: `build/reports/issue704/benchmark.csv` on the development host.

## Production CLI and editor authoring witnesses

`pnpm -C editor run noveltea:build` rebuilt the installed Linux release CLI
from `66b3699f6` and passed the relocated CLI, bundled FFmpeg, and project
creation smoke tests. `node editor/scripts/certify-native-cli-public-contracts.mjs
build/cli/linux/noveltea --production` passed 27 JSON commands and human help.
The spatial reference fixture script passed package, readback, capture and
verify for all 13 variants against that CLI and the rebuilt Linux Debug player,
with 90 verification checks. These are broad admission, rendering and input
witnesses, not a motion-specific matched-time pose comparison. Reproduce:

```sh
o=build/reports/issue704/spatial-reference
python3 scripts/spatial-reference-fixtures.py package --output "$o" --fixture both \
  --cli build/cli/linux/noveltea
python3 scripts/spatial-reference-fixtures.py readback --output "$o" --fixture both
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --output "$o" \
  --fixture both --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify --output "$o" --fixture both
pnpm -C editor test src/renderer/test/motion-track-timeline.test.tsx \
  src/renderer/test/stage-editor.test.tsx src/renderer/test/composition-editor.test.tsx \
  src/renderer/test/focused-stage-preview.test.ts
```

All four editor unit test files passed, 43 tests total (including authored
timeline commands, undo/redo, pointer-retime cancellation, and preview
document construction). These tests emit React `act(...)` warnings; they
are not the physical native record round-trip or browser pixel witness.

## WebAssembly component verification

The actual `web-editor-preview` configuration and `twink cxx-dependency-policy`
targets passed with the rebuilt host CLI and Emscripten. All eleven Twink
commands individually carry C++20, no-exceptions and no-RTTI flags; the
checker verified 197 first-party, 338 dependency and 240 fetched RmlUi
commands. The first full Web preview build failed due to Clang treating the
unused lambda capture in non-boolean keyframe template instantiations as an
error. Commit `2eb80a83a` removes the capture and reads the prepared track's
duration for the boolean endpoint rule. The full optimized Web editor preview
and `cxx-policy` then passed. The native presentation rebuild, `cxx-policy`,
`format-check` and focused `[motion-track]` run also passed (24 cases, 3966
assertions) at that revision.

The optimized Electron/WASM Stage transform delta certification passed,
including standalone Composition scrub, native gesture, mounted handle and
retirement (`stage-transform-delta.log`). The built-in viewport witness first
failed its intermediate diagnostic-fade pixel assertion while other builds
and the Stage witness were running (`builtin-viewport.log`). An isolated
rerun passed all assertions, including fade, cancellation, rapid releases,
camera orbit, retained revision and project revocation
(`builtin-viewport-isolated.log`). This is a timing-sensitive witness, not
proof that the first failure was caused by contention. Retain both logs.
These runs use the rebuilt Web preview at `2eb80a83a`; they do not establish
a matched authored Motion Track pose across every surface.

## Remaining combined gates

The source-level parity and Linux suites above do not independently prove
equivalent pose across exported project, native player, and native WASM
editor. The physical native record/edit/revalidation/undo/redo/export
round-trip and motion-specific matched-time scrub still require witnesses;
the available authoring addon was built before migration. The full native
player/CLI package and sanitizer suites predate the final portability-only
correction; the focused native recheck above covers that correction.
Verify release package/cache/license outputs, the Web player build and
applicable Windows and Android package gates. Android SDK/NDK and Windows
cross compiler were not located on dev-lawdeep; no platform waiver has been
granted for #704. #703 remains open. This gate must remain open pending
remaining evidence and maintainer disposition of measured tradeoffs and
required unavailable platforms.
