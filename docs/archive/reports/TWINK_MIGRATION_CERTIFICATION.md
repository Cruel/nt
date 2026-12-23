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
[runtime dependency policy](../../architecture/CXX_RUNTIME_DEPENDENCY_POLICY.md), and the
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

## Continued certification: exported pose, authoring and reactive profile

Witness commit `f07d13709e982c02a74d5ca9d36086cbed694359` changes tests and
certification tooling only, leaving the production source at the certified
pin and portability correction above. All six native suites were rebuilt
and rerun after that correction (651 cases, 45,948 assertions), with
`cxx-policy` and pinned formatting passing. The explicitly selected package
certificate adds 193 assertions. The newly rebuilt native authoring addon,
editor typecheck and expanded `motion-track-native-roundtrip.test.tsx` pass.
The round-trip exports before edits, replays the actual undo/redo command
patches through native authority, checks intermediate undo and redone native
preparations, saves each owner, reloads/fmts/validates, then compares changed
package checksums and bytes with the original and identical repeated exports.
This demonstrates native source/cache invalidation; it does not instrument
every internal cache entry. React act warnings remain non-failing.

The optional `b-motion` variant derives a temporary authored Project from
Spatial Reference B without modifying the tracked fixture. One standalone
linear once Motion Track moves a Stage marker and a Composition marker from
`[300, 200, 0]` to `[1500, 200, 0]` in 1000 ms; the Composition mount adds
400 to y. The native CLI compiles and exports the exact binding and frames.
The hidden native package certificate explicitly reads that exported `game`,
decodes it through the production content codec and compares pure domain
evaluation with both occurrence-local live Stage samples (0, 250, 500,
750, 1000, 1500 ms) and reverse/repeated fixed-time scrubs. No native marker
dispatch or publication-generation change is allowed during scrubbing. The
actual Debug player reaches the held endpoint in its 120-frame fixed-delta
smoke, with both white marker pixel regions passing and no stale initial
pose. The optimized Electron/WASM Stage and standalone Composition previews
read the same exported compiled track and white asset, verify seven
non-monotonic timestamps, and reject white pixels at all other sampled
positions. Only the player's held endpoint is pixel-checked; its precise
intermediate pose is witnessed in the native live realization test.

Reproduce on Linux from the root, using a fresh output directory for package
creation. The normal Catch2 discovery excludes the explicit package test.

```sh
o="$PWD/build/reports/issue704/motion-reference"
python3 scripts/spatial-reference-fixtures.py package --output "$o" --fixture b-motion \
  --cli build/cli/linux/noveltea
python3 scripts/spatial-reference-fixtures.py readback --output "$o" --fixture b-motion
xvfb-run -a python3 scripts/spatial-reference-fixtures.py capture --output "$o" \
  --fixture b-motion --player build/linux-debug/apps/player/noveltea-player
python3 scripts/spatial-reference-fixtures.py verify --output "$o" --fixture b-motion
NOVELTEA_MOTION_CERT_GAME="$o/b-motion/compiled/game" \
  build/linux-debug/tests/noveltea_render_backend_tests '[.motion-package-certification]'
xvfb-run -a pnpm -C editor exec electron scripts/certify-stage-transform-delta.cjs \
  "$PWD/build/web-editor-preview/apps/editor_preview" "$o/b-motion/compiled" --motion-pose-only
node editor/scripts/build-native-authoring-addon.mjs --addon-only
NOVELTEA_AUTHORING_NODE_ADDON="$PWD/build/native-authoring-host/noveltea-authoring-node.node" \
NOVELTEA_CLI_PATH="$PWD/build/cli/linux/noveltea" \
  pnpm -C editor test src/renderer/test/motion-track-native-roundtrip.test.tsx
```

The real Web Debug player rebuilt with the certified pin, all three Twink
components and `cxx-dependency-policy` (194 first-party, 343 dependency, 240
fetched RmlUi commands). `node scripts/web-player-package-smoke.mjs --build-dir
build/web-debug --package "$o/b-motion/fixture.ntpkg"` passed the package
download, verification, index and startup-content phases. This is a Debug
browser package startup witness, not release player-template certification.

### Representative current runtime and scrub measurements

In addition to the pose checks, the real native WASM scrub export was timed
over 64 further out-of-order requests for each owner. The median/p95 native
call times were 0.115/0.150 ms for Stage (two markers), and 0.100/0.140 ms for
standalone Composition (one marker). Message polling and raster readback are
excluded from native call times. The 64-request wall loops took 1089/1078 ms;
the harness's 20 ms acknowledgment polling contributes to that latency.
The Linux Debug player ran 600 fixed-delta frames of the same fixture with
`--render-perf`: median across 16 one-second windows was 37.1 fps, CPU-owner
tick 26.95 ms, runtime 1.54 ms, render 24.95 ms (Xvfb, vsync on; not GPU
execution timing). Most of these frames sample a held once endpoint. These
are reproducible current-candidate whole-path observations, not historical
before/after timings or a large-project performance threshold. Raw evidence:
`motion-pose-electron-timed.log`, `native-player-frame-perf.log`.

### Reactive performance isolation

`python3 scripts/benchmark-twink-migration.py --reactive-only` repeats the
original mixed workload and separates spring-only and damping-only cases
with the same archived legacy adapter and certified dependency. The median
of three alternating trials (microseconds per 64-driver frame) is:

| Workload | Legacy | Current | Ratio |
| --- | ---: | ---: | ---: |
| Mixed | 4.598 | 90.668 | 19.7x |
| Spring only | 5.855 | 107.835 | 18.4x |
| First-order damping only | 3.335 | 73.064 | 21.9x |

All corresponding checksums match exactly; all six workload/version pairs
allocate zero C++ heap blocks in the measured loops. The original 17.7x
mixed result remains recorded above; variation between runs is not a fix.
Linux `perf record -F 999 -g --call-graph dwarf -- <optimized-debug-symbols-
benchmark> reactive` captured 1013 cycle samples, none lost. Self overhead
was `__fmal` 18.26%, `fesetround` 15.66%, `feclearexcept` 14.29%, `fesetenv`
12.84%, `feholdexcept` 9.34%, `fetestexcept` 2.46%, `feupdateenv` 1.87%.
The sampled fmal stacks resolve to Twink `reactive_blend`, `ReactiveMotion::advance`
and `DampedValue::update`. Thus the dominant observed work is software wide
fused arithmetic and floating-point environment handling on this host, not
primarily adapter construction. This is tracked upstream in
[Twink #16](https://github.com/Cruel/twink/issues/16), with a requirement to
preserve extreme-range numerics and recertify before a new immutable pin.
No downstream solver fork or unchecked precision shortcut was introduced.
Raw data: `reactive-breakdown.csv`, `reactive-profile.txt`, `reactive.perf`.

## v0.2.1 adoption and downstream recertification

Upstream [Twink #16](https://github.com/Cruel/twink/issues/16) closed after
[v0.2.1](https://github.com/Cruel/twink/releases/tag/v0.2.1) was released at
`ede964ff3c47127c8c92ea1c131c4e4f43e1561e`. The remote tag and exact
[certification run 47510466513](https://github.com/Cruel/twink/actions/runs/47510466513)
agree; all 13 jobs passed (strict GCC/Clang/MSVC/Emscripten, both native
sanitizer jobs and three performance comparisons). The pin adoption is
`2f4e517af`; the license provenance corrections are `a53b264ad` and `4bdb41d3f`. Earlier
results above remain historical v0.2.0 evidence, not silently relabeled.
No NovelTea solver implementation or authored format changed in this update.

The release uses the original wide equations and a guarded projection trial
with an exact stored-rounding certificate. Fallback preserves the original
extreme-range and cancellation behavior; equal-precision platforms retain
the reference FMA. See upstream `docs/reactive-performance.md` for its
independent parity and performance evidence. Library-only speedups do not
replace downstream measurement.

### Same-host three-way reactive comparison

Run `python3 scripts/benchmark-twink-migration.py --reactive-only --include-v020`.
The historical adapter is archived at its original revision; both v0.2.0
and v0.2.1 use the same current NovelTea adapter. Three alternating trials
on the same Ryzen 7 5700G with GCC 12.2 `-O2 -DNDEBUG -std=c++20` and
exceptions/RTTI disabled, with no concurrent build during these measurements:

| Workload, µs per 64-driver frame | Legacy | v0.2.0 | v0.2.1 | v0.2.1 vs legacy |
| --- | ---: | ---: | ---: | ---: |
| Mixed | 4.634 | 84.535 | 59.201 | 12.8x |
| Spring only | 5.898 | 99.256 | 92.600 | 15.7x |
| First-order damping only | 3.339 | 70.092 | 25.530 | 7.6x |

Every workload's checksum matches across all three builds and all measured
loops allocate zero C++ heap blocks. v0.2.1 reduces mixed latency by 30%,
damping by 63.6%, but spring latency by only 6.7%. The mixed frame costs
0.0592 ms total, +0.0546 ms vs legacy; spring-only costs 0.0926 ms total,
+0.0867 ms vs legacy. This is a meaningful improvement but not restoration
of legacy latency. `reactive-v021-isolated.csv` contains the raw repetitions.
The initial `reactive-v021.csv` run overlapped a dependency build and is
not used as timing qualification.

The updated profile (`reactive-v021-profile.txt`, 661 cycle samples) still
shows software wide FMA/floating-point environment work, dominated by the
spring position projection fallback, and both projection certificate
functions themselves (7.88% and 7.61% self). This is not evidence that
downstream solver object construction is the main remaining cost. A
maintainer must explicitly accept the remaining absolute/relative tradeoff
or require further upstream optimization; #16 is complete but the residual
downstream performance gate is not automatically waived.

### Native and Web reruns

The Linux Debug build reconfigured and built all six suites, the player,
all three Twink components and the C++ dependency/source policy, module
boundary checker/self-tests, public header probes, inventory and formatting.
All 651 cases / 45,948 assertions passed, 10,240 reactive samples allocated
zero C++ heap blocks, and the hidden actual-package pose test passed 193
assertions. The focused sanitizer command above was repeated using an
archive of the exact v0.2.1 source (`twink-v021-source`, 44 cases / 13,862
assertions with ASan, UBSan and leak detection). No renderer-wide sanitizer
coverage is claimed.

`pnpm -C editor run noveltea:build` rebuilt the Linux release CLI; relocation,
FFmpeg and project initialization smoke passed. The 27 public JSON command
contracts and human help passed. The physical editor/native authoring
round-trip plus four timeline/preview unit files passed 44 tests against
the rebuilt CLI (the authoring-only addon is unchanged). The new `b-motion`
export from this CLI is byte-identical to the prior fixture
(SHA256 `0471ab24dfd56472c81dfc85888e71e05f0629612bd24669f84d312ddc05fb9e`),
and native player endpoint pixels, archive readback and 193 pose assertions
passed again. Both real Web configurations (optimized editor preview and
Debug player) rebuilt at the exact new pin, including all three Twink
targets and dependency policy. The optimized preview passed the seven
reverse/repeated sample pixel checks per owner and 64 additional scrubs
per owner. The Debug browser package startup passed. These are not a
release Web template build or a historical whole-path performance comparison.

The independent production Runtime Package certificate also passed: default
and developer-overrides cold/daemon packages have matching bytes, manifest,
checksums, diagnostics and gameplay, and pinned daemon source drift was
rejected without overwriting incumbent bytes. All 65 build-workflow tests
passed. See `v021-cli-package-contract.log` and `v021-build-workflow-tests.log`.

The native dependency cache intentionally fingerprints the root CMakeLists;
the new pin invalidated unrelated bgfx/RmlUi/LIEF compiled package identities.
The first configure was stopped to isolate timing; the subsequent configure
completed all packages and rebuilt the native targets. A warm configure
then reused the new cache identities in 5.9 seconds with no Twink rebuild;
the dependency checker passed again. No cache-key override or stale object
shortcut was used. Linux Debug, Linux authoring release, Web Debug and
optimized Web preview compile databases each contain eleven Twink commands
with C++20, no exceptions and no RTTI.

### Packaging provenance correction

The real Web metadata generator initially rejected bgfx's unchanged version
because its `FetchContent_Declare` now names a `noveltea_cached_source`
output variable rather than a literal upstream URL. The fix resolves the
wrapper's declared origin and checksum, requires the same declaration's
hash, accepts the canonical configured source-archive cache path only for
that wrapper, and still attests the actual archive and extracted notice
bytes. Direct and cached resolution produce identical notice indexes;
corrupt archive bytes and inconsistent wrapper/FetchContent hashes fail.
The actual Web Debug source inventory
also passed; the SBOM and notice index name the exact v0.2.1 SHA and the
MIT notice has SHA256 `bd3faec73b582b1a99c3e4eaa37cb2f590a9a78e6e05b47ddb4751256a0bf2eb`,
matching upstream `HEAD:LICENSE`. This proves license metadata against the
real fetched sources; it is not a release template archive certification.

The Linux Release player and all three Twink components rebuilt, and the
dependency checker passed (194 first-party, 375 dependency, 240 fetched
RmlUi compile commands). The first release template attempt exposed a
regression in the stricter version check: nv-codec-headers uses a commit
archive with an explicit `# Pinned ...` release annotation. The correction
preserves that convention while retaining exact archive URL, checksum and
notice verification. All 15 license-generator tests then passed, including
the annotated-commit archive positive and negative controls. The actual
`cmake -DNOVELTEA_TEMPLATE_PRESET=linux-release
-DNOVELTEA_TEMPLATE_PLATFORM=linux -DNOVELTEA_TEMPLATE_ARCH=x64
-DNOVELTEA_RELEASE_TAG=local-issue704-v021 -P
cmake/PackageNovelTeaPlayerTemplate.cmake` rerun produced the release
template and separate symbol archive. `verifyEngineNoticeIndex` reconciled
the staged SBOM, notice index, inventory and notice bytes; Twink identifies
the exact v0.2.1 SHA. The production CLI installed the actual release archive
in an isolated template registry with `verified: true` and local-untrusted
trust (no published attestation claimed). Raw logs: `v021-linux-release-build.log`,
`v021-linux-release-package.log` (initial failure),
`v021-linux-release-package-recheck.log`, `v021-linux-template-install.log`,
and `v021-license-final-tests.log`. This is local Linux release packaging,
not a glibc 2.28 deployment/CI certification.

## Final local integration qualification and disposition

The maintainer accepted the measured v0.2.1 reactive performance tradeoff
for this integration (see [#704](https://github.com/Cruel/nt/issues/704#issuecomment-7437009211)).
Further upstream optimization is nonblocking and independently tracked in
[Twink #16](https://github.com/Cruel/twink/issues/16#issuecomment-7437008832).
Earlier unaccepted-regression statements in this ledger are historical.

### Matched historical runtime measurement

`b538b91a3` adds a reproducible actual-player benchmark. The derived
`b-motion-perf` fixture has 64 mounted Composition instances sharing an
authored, continuously ping-ponging Motion Track, distributed over 64
distinct screen cells. CLI validation, export and compiled binding readback
passed. Package SHA256:
`7ce2efc1c5dd68e031b9da7b8e90f4b0ad1f79e2339cabbba7ef786dd1c2cd51`.
Package and player digests are recorded in `runtime-perf-comparison/identity.json`.

The preserved #700 baseline checkout (`7b187d213`) has identical tracked
`engine/` and `apps/player/` sources to pre-migration `cb8d8d561`; its player
was built in its existing build directory without changing tracked files.
Its resolved Twink pin is `6ea7d7a6816fd80c4d25d8c2d20711595201fc2b`.
The candidate player is the previously rebuilt v0.2.1 native Debug player.
Both configurations use GCC 12.2, Debug, C++20, exceptions/RTTI disabled,
split DWARF, threads, editor viewport, devtools and render performance
instrumentation; screenshot mode disables debug UI and fixes delta to 1/60 s.
The two actual players run under Xvfb at 1280x720 with vsync enabled.
No concurrent builds were running during the comparison. Commands:

```sh
o="$PWD/build/reports/issue704"
python3 scripts/spatial-reference-fixtures.py package --output "$o/runtime-perf" \
  --fixture b-motion-perf --cli build/cli/linux/noveltea
python3 scripts/spatial-reference-fixtures.py readback --output "$o/runtime-perf" \
  --fixture b-motion-perf
python3 scripts/benchmark-twink-player.py \
  --legacy /home/dev/.devspace/worktrees/nt-7c7c52b0/build/linux-debug/apps/player/noveltea-player \
  --candidate build/linux-debug/apps/player/noveltea-player \
  --fixture "$o/runtime-perf/b-motion-perf/player.json" \
  --output "$o/runtime-perf-comparison" --frames 360 --repetitions 3
```

Fresh output directories are required. Three alternating trials per player,
360 frames each, ten one-second windows per trial after discarding startup;
median of trial medians:

| Actual player measurement | Legacy | v0.2.1 |
| --- | ---: | ---: |
| FPS | 31.10 | 31.15 |
| CPU-owner tick (ms) | 32.155 | 32.090 |
| Runtime (ms) | 4.580 | 4.535 |
| Render (ms) | 25.650 | 25.685 |
| bgfx frame (ms) | 23.570 | 23.595 |

All six captured frames were byte-identical (SHA256
`2a8e1dc133f6f04b15656a59e89e6a65685e16d3242cfd7f1f4eb20c8101a69b`),
and every cell contained exactly 400 bright marker pixels. The committed
benchmark enforces cell visibility and screenshot hash parity; these checks
were also run on the six captured frames. Logs and raw timings are in
`runtime-perf-comparison/` and `runtime-perf-comparison.log`. This meets the
representative runtime-loop before/after witness; the separately measured
actual editor scrub observations remain current-candidate measurements,
not a historical editor comparison. The small differences in the table do
not establish a meaningful speedup or regression, and Xvfb/vsync timings
are not a hardware GPU performance claim.

### Optimized threaded Web release qualification

The standard `web-release` preset built the actual player and all three
Twink targets at the clean exact v0.2.1 SHA. `cxx-dependency-policy` passed
(189 first-party, 338 dependency, 240 fetched RmlUi commands). The release
WASM audit passed (14,637,683-byte runtime Wasm, 63,338,324-byte separate
DWARF). The normal Web template packaging script produced both the template
and symbols ZIP; `verifyEngineNoticeIndex` verified the actual SBOM, notice
index and inventory, with Twink at `ede964ff3c47127c8c92ea1c131c4e4f43e1561e`.
The production CLI installed the actual archive into the isolated registry
with `verified: true` and local-untrusted trust. Browser startup smoke of
the 64-instance exported package passed download, hash verification, package
index opening and startup-content loading. Logs: `web-release-configure.log`,
`web-release-build.log`, `web-release-package.log`,
`web-release-template-install.log`, `web-release-smoke.log`.

### Closure scope

All locally executed integration gates are complete at v0.2.1. The maintainer
requested #704 closure; unavailable downstream platform release qualification
is explicitly carried forward in [#706](https://github.com/Cruel/nt/issues/706),
not marked as passed or waived. Windows and Android toolchains/runners were
not available here; the applicable Web single-threaded/other release
variants and release CI matrix remain to be qualified there. The existing
remote branch runs predate the pin and do not count as evidence. The base
branch is intentionally unpushed; maintainer owns the push and CI. #703's
implementation is integrated and its local owning-slice witnesses are
covered here, but its separate issue disposition remains with its owner.
No unrelated tickets are closed, no downstream solver fork is introduced,
and no further Twink optimization is required for this integration closure.

## Subsequent v0.2.2 dependency update

The independent second reactive optimization pass is released at
`63db875f21eae5373c6fdc9c6fe0d13705bcebc4` ([v0.2.2](https://github.com/Cruel/twink/releases/tag/v0.2.2)).
The exact upstream [certification run](https://github.com/Cruel/twink/actions/runs/47518986132)
passed all 13 jobs, including MSVC, Emscripten, sanitizers and differential
parity. Extended-range literals are now formed only within representable
exponent limits; the native rounding-mode transition tests explicitly enable
rounding-aware compilation. NovelTea continues using its existing transient
solver ownership; no persisted or authored contract changes.

On the Intel Core Ultra 7 265K development host, GCC 13.3, strict C++20
`-O2 -DNDEBUG`, median of five trials (microseconds per 64-driver frame):

| Workload | Legacy | v0.2.1 | v0.2.2 |
| --- | ---: | ---: | ---: |
| Mixed | 2.821 | 45.587 | 18.796 |
| Spring only | 3.885 | 69.241 | 23.484 |
| Damping only | 1.871 | 21.339 | 14.057 |

All checksums match and measured C++ heap allocations are zero. The measured
source revision `9846ac8445b533447afa4cea8ba8de4c987648f1` has identical
production headers and sources to the release; the intervening commit changes
the certification flags and documentation only. Reproduce from the updated
pin with `python3 scripts/benchmark-twink-migration.py --twink-source ~/dev/twink --reactive-only --include-v021 --repetitions 5`.
The exact released archive passed the focused downstream ASan/UBSan/leak
check (44 cases, 13,862 assertions) and the allocation witness (10,240 samples,
zero allocations). Logs are in `build/reports/twink-v022/`. The full downstream
release-platform matrix remains #706's responsibility; prior #704 evidence is
historical, not an assertion that all packages have been rebuilt at v0.2.2.
