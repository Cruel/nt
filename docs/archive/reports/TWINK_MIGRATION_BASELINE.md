# Twink migration baseline (#700)

For final-revision combined gate progress and before/after performance,
see [the #704 certification ledger](TWINK_MIGRATION_CERTIFICATION.md).

## Scope and provenance

This is the characterization baseline for the migration of the independently consumable Twink
components. The source behavior is NovelTea `cb8d8d561deb01e3bbf070d4f38caf4bb3fd99ea` and the
unchanged Twink pin `6ea7d7a6816fd80c4d25d8c2d20711595201fc2b`. The tests are intentionally
independent of the future Twink implementation. No new component is linked in #700, and no
runtime evaluation, public domain interface, authored record or save format is changed.

ADR 0005 and [module boundary policy](../../architecture/MODULE_BOUNDARY_POLICY.md) distinguish pure private domain
math/evaluation from full playback and backend dependencies. The upstream certification and exact
v0.2.0 release pin are separate gates for #701 (Twink #1, #14, and corrective #15).

## Behavior-parity witnesses

| Contract | Independent evidence (under `tests/`) |
| --- | --- |
| All 31 easing presets | `support/twink_legacy_easing_reference.hpp` freezes 101 samples per preset (including exact endpoints) from the corrected legacy pin; both `core/motion_track_tests.cpp` and `animation/tween_service_tests.cpp` consume the same data with explicit enum names. |
| Cubic-bezier, keyframe endpoints, interpolation | `core/motion_track_tests.cpp`: CSS-like ease at 0.5 (0.8024033876), symmetric ease (0.5), overshoot, corrected quintic/circular analytic references, outgoing keyframe easing, endpoint/hold behavior and left-continuous interior boolean keys. |
| Finite scalar service | `animation/tween_service_tests.cpp`: exact source/destination, zero duration, microsecond partition and completion, maximum microsecond delta, negative delta, independent active tracks, retention, release, cancellation and stale handles after reset. |
| Track scheduling | `core/motion_track_tests.cpp`: once/loop/ping-pong endpoints and reflected samples; fractional and out-of-order seeks; nested sequence/parallel and stagger, absent before activation, held after completion, later adjacent writer wins, simultaneous writer rejection (including instantaneous same-channel boundary collisions). |
| Typed composition | `core/motion_track_tests.cpp` and `core/spatial_math_tests.cpp`: shortest-arc quaternion sampling, ordered noncommuting base-times-delta quaternion composition, component scale multiplication, degenerate-transform rejection, additive opacity and material arrays, RGBA clamping and replace-only restrictions. |
| Markers and gameplay ownership | `core/motion_track_tests.cpp`, `core/composition_contract_tests.cpp`, and `render/motion_track_realization_tests.cpp`: finite forward windows, time-zero admission, equal-time authored order, annotation exclusion, no reverse crossing in the existing finite query; causal barrier, Skip, replacement, exact typed instance and consume-once delivery. Ambient loop phase and editor scrub do not emit gameplay signals. |
| Reactive drivers | `core/reactive_driver_tests.cpp`: scalar and radial vector first-order exponential damping, cap before offset publication, zero/invalid delta, target changes, neutral reset, pointer parallax radial clamp before smoothing, critical/near-critical/under/over-damped spring references, displacement clamp and subsequent velocity reset, deterministic seeded bounded drift. |
| Live realization, precedence and neutral picking | `render/motion_track_realization_tests.cpp` and `render/world_presentation_tests.cpp`: ambient epochs, finite/ambient precedence, material realization, sprite oscillation parity, atomic failed-resource preparation, neutral ancestor/node picking and camera behavior, scrub and gameplay/unscaled clocks. |

The easing table records `TweenEquations::compute(step / 100.f)` for integer steps 0 through 100,
printed with nine significant decimal digits (round-trip float precision). To reproduce, use the
named equation array in `git show cb8d8d561:tests/core/motion_track_tests.cpp`, compile a small
host executable against the exact legacy Twink headers and library, and print each equation at
those steps with `printf("%.9g", equation->compute(step / 100.f))`. Do not regenerate the reference
from the migrated implementation. The historical oracle's absolute tolerance is 1e-5 for easing
fractions (legacy float versus double computation). Other expectations are worked examples or
analytic values, not another implementation of the scheduler or solver.

For reactive damping, a unit time constant gives the residual factor `exp(-1)`; the vector
speed-cap case uses a 3-4-5 direction and a movement budget of 0.2 per 100 ms. The parallax case
clamps that direction to length 2 before smoothing. Spring scalar references are the response to
a unit step from rest with stiffness 100 and the stated damping ratios, at 100 ms. Near-critical
legacy treatment is deliberately characterized. Vector tests also observe the next sample after
clamping, rather than asserting on internal solver fields. Fixture tolerances are absolute where
specified (1e-9 for first-order double scalar examples, 1e-7 for spring regime parity,
1e-6 for float vector/transform examples). Discrete values, completion, absence and marker order
are exact. These are fixture-specific tolerances, not permission to accept arbitrary drift in
large-amplitude or steep-curve tracks.

## Canonical time and representability

The old public seams are not interchangeable:

- `evaluate_motion_track(track, int64_ms)` clamps input to 0..86,400,000 ms before calling the
  continuous evaluator. Authored duration, keyframes, offsets and marker times remain bounded
  integer milliseconds. `evaluate_motion_track_at(track, double_ms)` rejects non-finite raw time
  with `motion.invalid_time`, clamps negative finite time to zero, and retains fractional
  milliseconds. Once tracks cap raw time at 86,400,000 ms before applying the positive rate and
  clamping to duration. Loop and ping-pong instead reduce the scaled time modulo duration or
  twice duration; the reverse leg reflects the phase. The integral wrapper's clamping is not
  applied to live continuous loop samples.
- Canonical Twink time is signed 64-bit nanoseconds. At the authored duration limit, 86,400,000 ms
  is 86,400,000,000,000 ns; even scaling that bound by 64 remains representable. The full signed
  positive nanosecond range corresponds to about 9,223,372,036,854.775807 ms. The old continuous
  loop accepts finite times beyond that range: the fixture at `1e13 + 25` ms on a 100 ms track
  must still sample phase 25 ms. A checked conversion must not cast an overflowing input or
  reject a reducible finite phase merely because the absolute coordinate does not fit.
- The conversion contract for #703 is checked nanosecond quantization toward zero of nonnegative
  representable time. Preserve exact integral authored boundaries, and retain fractional
  millisecond samples to canonical precision (less than one nanosecond quantization error, apart
  from floating representation). At a nonzero fractional distance less than one nanosecond from
  a key, a canonical sample may land on that key; the canonical side determines the discrete
  result. Tests at exact keys and two nanoseconds to either side are not subject to a discrete
  tolerance. Marker times and finite crossing window endpoints remain exact integer semantics.
  Quantization is not an excuse to round every sample to milliseconds.
- Rate belongs to the NovelTea authored definition (`0 < rate <= 64`, finite). A positive
  `1e-12` rate is valid in the legacy evaluator and can produce a meaningful phase at a large
  time. Twink's Q31.32 transport rate cannot represent every valid authored rate; using it to
  quantize these rates can introduce substantially more than nanosecond error. Apply the
  authored double rate once, retain its semantics, and use checked pure mapping where the
  scaled coordinate fits; for very large finite coordinates reduce the phase before canonical
  conversion as necessary. Do not silently narrow the accepted authored rate range or apply
  the rate a second time in Twink.
- An extreme finite raw loop time times rate can overflow to infinity in the legacy evaluator.
  Its `fmod` then produces NaN: keyframe lookup can fall back to the first value, whereas
  oscillation produces an invalid sample. This is not a well-defined timeline contract and is
  not a golden expectation. #703 must explicitly diagnose or safely define this boundary;
  an intentional invalid-input change must be recorded separately rather than masked by a
  parity tolerance. Do not introduce unbounded conversion or UB.
- `TweenService` accepts integral microseconds, clamps negative delta to zero, and saturates
  elapsed at duration. A short track with a maximum signed microsecond delta is valid and
  completes exactly; clamp before a potentially overflowing nanosecond conversion. The old
  API accepts nonnegative signed microsecond durations beyond the nanosecond range
  (greater than floor(INT64_MAX / 1000) microseconds). #701 must make the deterministic
  representability decision explicit, including any rejection diagnostic; no accidental wrap
  or partially admitted state. This baseline does not change duration validation. In #701 the
  public seam rejects durations greater than `floor(INT64_MAX / 1000)` microseconds with
  `animation.tween_spec_invalid` and saturates a positive advance before conversion/addition.
- Reactive drivers own their Disposable state in NovelTea, not a serialized Twink object.
  Legacy delta is seconds, non-finite/negative delta is zero, positive delta is capped at
  100 ms, and scrub or invalid target/definition resets to exact neutral. #702 converts the
  capped delta with checked canonical time, preserving first-order time constants, radial
  constraints and initialization; no default velocity-aware smoothing or spring settling
  snap may be introduced as an incidental library substitution.

## Downstream sequence

1. **#701:** verify upstream #15 and renewed #14 certification and released tag/SHA, admit the
   exact dependency components with actual C++20/no-exceptions/no-RTTI compile settings, migrate
   scalar service and all legacy API usage. The frozen easing table and service tests stay in
   place; no old API oracle or floating second pin is needed.
2. **#702:** adopt shared pure math for Disposable reactive solvers; use the scalar/vector,
   reset, drift, cap and neutral picking witnesses above. Keep existing first-order semantics.
3. **#703:** prepare and reuse pure typed Motion Track definitions, preserve time and writer
   contracts above, keep gameplay markers owned by NovelTea, and test prepared evaluation
   lifecycle and allocation/throughput independently from preparation.
4. **#704:** certify combined integration on relevant platforms, exact dependency identity,
   old/new parity, public headers, runtime/editor/save/replay behavior and performance.
   This is not the unrelated Phase 2 viewport certification.

## Re-run the baseline

With the legacy pin and ordinary host build prerequisites configured:

```sh
cmake --preset linux-debug
cmake --build --preset linux-debug --target module-boundary-policy \
  noveltea_domain_tests noveltea_presentation_tests noveltea_tween_tests \
  noveltea_host_tests noveltea_render_backend_tests
build/linux-debug/tests/noveltea_presentation_tests '[motion-track],[reactive-driver],[spatial]'
build/linux-debug/tests/noveltea_tween_tests
build/linux-debug/tests/noveltea_domain_tests
build/linux-debug/tests/noveltea_presentation_tests
build/linux-debug/tests/noveltea_host_tests
xvfb-run -a build/linux-debug/tests/noveltea_render_backend_tests
```

Use the CMake target for the repository checker and its synthetic fixtures; it tests allowed
private pure components even while the old pin has no such targets. The tests above exercise
existing production seams, not a replacement evaluator. Feature Lab requires no new authored
fixture for this policy/characterization-only slice; existing spatial behavior is unchanged.

### #700 verification

The isolated Linux debug build on `refactor/spatial-presentation` passed with the legacy Twink
revision above. All cases in the five affected suites ran under Xvfb from the build's `tests/`
directory:

| Suite | Cases passed | Assertions |
| --- | ---: | ---: |
| `noveltea_domain_tests` | 29 | 313 |
| `noveltea_presentation_tests` | 210 | 26,738 |
| `noveltea_tween_tests` | 8 | 9,524 |
| `noveltea_render_backend_tests` | 121 | 2,936 |
| `noveltea_host_tests` | 167 | 3,312 |

`module-boundary-policy` (including checker self-tests), `format-check` (clang-format 18.1.8),
and `git diff --check` also passed. The isolated configure reused the existing host CLI and
generated native schema artifacts (`NOVELTEA_NATIVE_SCHEMA_PREGENERATED=ON`); no schema inputs
changed in this slice. Other test targets and cross-platform certification are not claimed by
this verification; #704 owns the combined migration certification.

### #701 scalar cutover evidence

The [v0.2.0 release](https://github.com/Cruel/twink/releases/tag/v0.2.0) points at
`5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee`, the production commit from upstream
[certification run 47496636542](https://github.com/Cruel/twink/actions/runs/47496636542)
after #15. All ten jobs passed; the subsequent upstream commit only records certification.
NovelTea links `twink::evaluation` privately (`twink::math` transitively), not the full
playback component. All three targets use C++20 and NovelTea's runtime compiler policy.

Focused tests built directly with the certified source and C++20/no-exceptions/no-RTTI
passed 11 cases and 9,554 assertions, also under ASan/UBSan. They include the frozen
31-preset references, checked canonical duration limits, fade reconstruction and extreme
float overshoot. The new duration-rejection case failed on the legacy service as expected.
The unchanged domain and presentation suites from #700 passed again. Relinking the existing
render backend and host test objects with the new service and certified math objects passed
121 cases / 2,936 assertions and 167 cases / 3,312 assertions, respectively, under Xvfb.
These relinks are integration witnesses, not fresh whole-application builds.
Emscripten 6.0.0 compiled all eleven Twink implementation translation units and the new
service with C++20, no RTTI, no exceptions and the forced runtime policy header.

Fresh `linux-debug` configure, all three Twink component targets, `cxx-policy`, the
five rebuilt test suites (538 cases / 42,853 assertions), and `noveltea-player` passed.
The player completed the Spatial Reference A 120-frame smoke with screenshot and exit 0.
The generated player link graph contains only the evaluation and math archives.
The dependency checker verified 338 first-party and 386 dependency commands; all eleven
Twink commands explicitly use `-std=c++20 -fno-rtti -fno-exceptions` and the policy header.
The configure reused unchanged pregenerated native schema artifacts and the existing host CLI.
Full pinned clang-format (801 files) and whitespace checks passed.

The actual `web-editor-preview` CMake configure and `twink` / `cxx-dependency-policy`
targets also passed (197 first-party and 338 dependency commands), with the same eleven
Twink commands verified individually and the same evaluation/math-only preview link graph.
The full `noveltea-editor-preview` and `cxx-policy` targets passed. The existing
`editor/scripts/certify-builtin-viewport.cjs` Electron/native WASM readback witness passed
under Xvfb against the freshly built preview, including the hit-region feedback fade and
its hold/release behavior. It reused the unchanged #700 editor source and installed Node
dependencies, not a previously built WASM preview.
Android configuration/compilation is unverified: this host has no located Android SDK/NDK.

### #702 Reactive Driver cutover evidence

The domain privately links only `twink::math`. The adapter retains the existing
first-order time constant, radial constraints, target-relative state, near-critical
spring band, overflow fallback and noise phase. No serialized or public interface
changes are required. Shared solver arithmetic is compared with the legacy solver
within numerical tolerances rather than bitwise (including rounding at canonical
nanosecond conversion); noise retains the existing double-second phase exactly.
No implicit settling tolerance is enabled. See the Reactive Driver section of
`SPATIAL_STAGE_CONTRACTS.md` for the conversion and reset policy.

The focused Linux parity executable passed 10 cases / 347 assertions, including
the #700 witnesses, captured irregular moving-target spring samples, three-component
radially limited damping and canonical-time boundary cases. The new canonical-time
case failed on the legacy implementation as expected. A domain-only standalone
allocation witness passed 10,240 samples with zero C++ heap allocations. The
changed solver was compiled with C++20, no exceptions/RTTI and the runtime policy
header, and also compiled with the existing Emscripten preview flags.

Relinking the five affected Linux suites with the new solver and certified math
archive passed all suites under Xvfb (including presentation: 213 cases / 26,809
assertions; domain: 29 / 313; host: 167 / 3,312; tween: 11 / 9,554; render backend:
all cases). This exercises the existing realization, picking, scrub and reset
witnesses with the migrated implementation.

After fast-forwarding `dda3e0dff` onto `refactor/spatial-presentation`, the existing
`~/dev/nt/build/linux-debug` directory was reconfigured with `cmake --fresh` to
resolve the changed shared-vcpkg fingerprint. The configure reused the published
vcpkg, bgfx, RmlUi, rmlui-bgfx and LIEF packages and regenerated the native schema.
The incremental build of all five affected suites and the standalone allocation
test completed successfully, as did `cxx-policy`, `public-header-probes` and
`module-dependency-inventory`. The compiler policy verified 380 first-party,
386 dependency and 240 fetched RmlUi commands. Full clang-format passed for
802 files. The allocation CTest passed, and the rebuilt suites passed under the
normal native/Xvfb test environments:

| Suite | Cases | Assertions |
| --- | ---: | ---: |
| Domain | 29 | 313 |
| Presentation | 213 | 26,809 |
| Host | 167 | 3,312 |
| Render backend | 121 | 2,936 |
| Tween | 11 | 9,554 |
| Total | 541 | 42,924 |

The configured headless CLI closure links only the Twink math archive at the
#702 boundary. The existing production CLI also passed the full public contract
suite (including Reactive Driver validation, formatting and package export) with
its embedded compiler identity. This is unchanged-authoring baseline evidence,
not a newly built CLI qualification. A concurrent #703 fast-forward occurred
near the end of the suite build, without changing the Reactive Driver solver or
its tests; these results certify the #702 slice, not the exact final combined
revision. Full combined fresh-build, CLI and cross-platform qualification belong
to #704. Feature Lab records are unchanged.
