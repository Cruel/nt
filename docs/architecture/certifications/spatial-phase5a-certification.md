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
| W1 Profile switch safety and flush recovery | Existing GameHost Profile persistence candidate and RuntimeUI Profile tests provide component coverage. | Open: combined cancellation, failed flush/load, stale thumbnail/autosave, registry recovery, deletion publication ordering and restart/retry witness on current binaries. |
| W2 Repeated-line Rollback × completed Activity × Profile | Existing typed-runtime Dialogue rollback, repeated Scene Text Log visit and rejected restore tests; new Lab witness exercises non-rewinding Profile across settled Room rewind/forward and Dialogue Quicksave. | Open: one combined repeated Dialogue occurrence, completed Stage Activity pre-entry hold, exact Text Log jump, failed restore, divergence and isolated deterministic replay witness. |
| W3 Dialogue Window × purpose-aware Voice locale | Existing typed-runtime mixed Window/child Scene and RuntimeUI projection tests. Lab sets Voice locale and observes seen credit. | Open: combined locale changes, frozen Lua, selected choice, preserve/conceal, dual-purpose asset resolution across playback/readiness/prefetch/export and live seen projection. |
| W4 Input arbitration × active Voice × playback | Existing host input router and ActiveText tests plus #764 host/UI playback coverage. | Open: current-binary combined voice/timer/locale, locked later-page, Skip policies, remap conflict and Android gesture arbitration witness. |
| W5 Matched #653 parity and long-history budget | No new measured evidence. Existing coalescing and budget tests are component coverage, not the requested 100-entry benchmark. | Blocked: recover or reconstruct a valid pinned matched-host raw baseline, obtain clean candidate binaries, run both matched 300-frame × 3 trials and Release 100-entry/100-step history witness with peak bytes, eviction order, hydration count and capture/rewind p50/p95. |
| W6 Feature Lab, Web and Editor | Editor checks and all enabled Vitest tests pass; representative 13-step Lab witness passes on exploratory older CLI; five older tooling tests pass. | Partial: exact-current 44/44 cold Lab, full native CTest, Web/WASM browser reload/reopen persistence, all native policy/link-closure gates pending. |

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
