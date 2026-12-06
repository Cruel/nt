# Native test consolidation

## Baseline: 2026-12-06, Phase 2

Measured on dev-lawdeep, Debug (`-g1`, no optimization), revision
`24c5e171471496715b696bc9815cf37058ff85b5`.
The original sequential CTest run had 1,790 registrations. The first 77
completed in 2,962.95 seconds; the next case timed out after 900.13 seconds.
The latter completed Room fixtures of sizes 2, 101 and 501 but not Feature
Lab. This is a real timeout, not a hypothetical extrapolation.

| Test | Observed seconds |
|---|---:|
| native_cli_dependency_mutation_certification | 900.13 (timeout) |
| native_cli_feature_lab_cold | 568.02 |
| native_cli_incremental_validation_certification | 509.84 |
| native_cli_portable_validation_cache | 289.21 |
| native_cli_public_contract | 194.38 |
| native_authoring_semantic_graph | 169.01 |
| native_cli_shader_integrity | 142.72 |
| native_authoring_project_validation | 129.58 |
| native_authoring_project_session | 96.56 |
| native_cli_daemon_owner | 89.23 |
| native_authoring_clean_cache_offline | 73.81 |
| native_cli_daemon_idle_validation | 73.79 |
| native_cli_shader_validation_cache | 67.36 |
| native_authoring_localization | 65.88 |

Original evidence:
`build/reports/spatial-phase2-24c5e171471496715b696bc9815cf37058ff85b5/debug-ctest.log`.
Historical CI costs are separately recorded in
`scripts/ci/linux-native-test-costs.json`. They are not matched-host
measurements and omit new registrations: of the 1,486 quick registrations,
1,280 have a combined historical cost of 36.56 seconds; 206 have no weight.
The 298 additional regression registrations have 2,411.81 weighted seconds
and 93 unweighted entries. Registration count and weighted time are not
interchangeable; the component tests are not the main measured bottleneck.

## Execution ownership

Use the existing CTest inventory and CI sharder rather than maintain another
test registry. The local tiers are cumulative (quick, regression), with a
separate optimized certification obligation:

| Tier | Baseline registrations | Intended feedback |
|---|---:|---|
| Quick | 1,486 | Component/semantic correctness; target under 60 s |
| Regression, additional | 298 | Remaining functional integrations; combined target under 5 min after consolidation |
| Optimized certification | 6 | Full relocation, public authority, scale and cache matrices |

Targets are development objectives, not established timings or hard caps.
The explicit `all` mode retains all 1,790 Debug registrations for diagnosis.
It is not the default. Coverage and existing CI shards retain their original
selection and instrumentation. Local regression preserves all representative
Debug witnesses and runs native integration groups with configured CTest
parallelism, public CLI cases serially; dependencies and implicit fixture
selection are checked before execution. A missing test executable fails
before execution. No tests are deleted merely because they are expensive.

The Phase 2 runner moves the four already-optimized-in-CI public matrices
and the exhaustive CLI command certification to their optimized artifacts.
The relocated production CLI Feature Lab test is run once, not once in
Debug CTest, once against Release, and again as an authored suite. It still
requires the 43 authored Tests, the real cold package, actual player startup
and the existing atomic-publication witnesses. The original in-progress
certification is not changed retroactively.

## Contract ownership and consolidation queue

This is an initial inventory and source-level audit of expensive families,
not a proof that every assertion in every registration is redundant.
Delete or consolidate a scenario only after identifying its owner, unique
boundary/fault model, and surviving equivalent assertion. Retain independent
oracles, observable diagnostics including source positions, real
process/relocation tests, concurrency failures and negative controls where
they protect distinct behavior. Do not replace the production boundary with
a second implementation of the same authority.

| Family | Owner and necessary witness | Consolidation candidate |
|---|---|---|
| Incremental validation (`incremental_validation_certification.py`, #594) | Independent cold public diagnostic/export parity; warm unchanged, saved edits, cold admission and work counters on 1/101/501/Feature Lab | Keep the scale assertions at all required sizes; partition rare corruption, source containment, negative lookup and portable-export scenarios by the smallest sufficient fixture. Re-evaluate three repeated corruption-recovery attempts at size 101. The 1-record coverage invocation is an instrumented subset, not another full matrix. |
| Dependency mutation (`dependency_mutation_certification.py`, #595) | Exact affected owners, public diagnostic parity and bounded work for add/delete/rename/rewire/cycles and external stages | Every mutation currently makes an independent cache-free copy and cold validation. Retain small exhaustive mutation taxonomy and required scale-sensitive scenarios; avoid the full Cartesian product of all fault types and unrelated record counts. Retain separate representative instrumentation only in coverage/Debug. Feature Lab file mutations should use minimal typed fixtures wherever equivalent. |
| Portable and shader validation caches | Physical file provenance, external stage invalidation, independent byte parity, cache admission | Crosswalk the 520-line portable harness with incremental export parity and shader validation cache/integrity; retire repeated checks of the same stable generation only after unique cold, same-size/mtime, symlink and corruption paths are owned. |
| Source generation final proof | `tests/tooling/native_disk_project_validation_tests.cpp`, case “validation final proof reuses admission and rejects intervening disk changes” | Nine Catch2 SECTION branches rerun the entire cold Feature Lab copy, font-input admission and warm label-edit setup. Historical CI cost 325.96 s. Keep one rich integration witness; move individual intervening-change rejection cases to a minimal source-generation fixture with equivalent proof authority and fresh baseline per mutation. |
| Other native disk validation cases | Same file: warm font coverage vs cold recomputation (historical 50.85 s), resident disk validation (30.44 s), localization projections (23.75 s), complete assembly reuse (19.08 s) | Share minimal typed fixture builders; separate rich font/shader and source-fence contracts from unrelated Feature Lab content. Check overlap with #594/#595 and the authoring layer. |
| Native semantic graph and Project session | `semantic_graph_certify.cpp`, `project_session_certify.cpp`; real graph/session behavior and mutation ownership | Inventory command modes, graph/validation/project-session assertions, and native CLI equivalents. Use lower-layer graph tests for dependency shape and owner invalidation; reserve public CLI for actual transport and authority seams. Reduce repeated full Project opens and projections in the same test. |
| Cold relocated Feature Lab | `feature_lab_cold.py`, production CLI distribution | Full authored suite and independent cold Test versus package bootstrap; real pinned media, interruption during preparation/generation/ZIP, asset drift, package ZIP and startup. Split phase timing; retain one relocated full suite. Compare named/UI/stdin entrypoints and package failure cases with `editor/scripts/certify-native-cli-tests.mjs` and `certify-native-cli-package.mjs`; preserve relocation and daemon/direct parity as distinct boundaries. |
| Public CLI contract | `tests/native_cli/contract.py` (1,043 lines), plus native inventory and lifecycle scripts | Own CLI JSON/exit/diagnostic/argument contracts centrally; move repetitive semantic validation to existing authority tests. Preserve independent expected values, rather than merely comparing two calls into the same code. |
| Runtime/renderer and benchmarks | Catch2 component suites; real readback, package smoke, focused preview; benchmark CTests | Do not blanket-delete cheap semantic cases. Audit visual fixtures for duplicate *observable* contracts, not equal-looking images. Benchmark harness functionality is functional coverage; repeat statistical performance/capacity sweeps separately and retain actual pixel witnesses. |

## Next implementation slices and acceptance

1. Measure each heavy phase and subprocess, fixture sizes, number of cold
   admissions, bytes copied, shader/font/media preparation and daemon
   restarts using the same machine and build identity; emit per-scenario
   durations (not just one CTest total). Produce complete inventory and
   timings for Debug and optimized paths; use existing CI history when
   coverage is incomplete. Do not increase timeouts to obtain a pass.
2. Consolidate #594/#595 and portable/shader cache scenario matrices first.
   Keep the smallest fixture for correctness and vary Project size only
   for a demonstrated work-scaling contract. Retain the required #594
   and #595 behavior and platform evidence; document any changed
   certification interpretation before deleting coverage. Split separately
   runnable fixture families. Avoid copying a rich Project for purely
   synthetic Room/reference mutations.
3. Consolidate native authoring and C++ tooling suites, particularly the
   repeated SECTION setup above. Reuse existing local fixture/builders
   where possible. Move appropriate broad authoring parity to optimized
   host executables. Compare before/after timings and prove each removed
   scenario's equivalent witness, including deliberate negative controls.
4. Consolidate CLI distribution/package/Test overlap and route certification
   through exactly one owner per artifact/platform/contract. Audit CI and
   local commands together, including existing optimized Build job and
   coverage subsets, so removing a Debug duplicate does not remove the
   sole correctness gate. Keep Feature Lab authored content unchanged.
5. Apply the same contract audit to remaining runtime, GPU, benchmark
   and editor suites. Record test cases removed, merged or narrowed,
   wall time and retained assertions. Establish quick <60 s and full
   functional regression <5 min as measured goals on dev-lawdeep
   with bounded workers; report genuine remaining bottlenecks instead of
   hiding them in certification. Separately run exhaustive certification.

No broad CI gate has been removed by the first local scheduling change.
Actual duplicate-scenario elimination and optimized-host requalification
remain implementation work; the fast-tier historical estimate is not a
measured speedup. Do not integrate these changes into a checkout while an
exact-revision certification is active.
