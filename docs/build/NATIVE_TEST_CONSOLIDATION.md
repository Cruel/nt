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

## Consolidation results and measured timings

Measured on dev-lawdeep after deduplicating redundant cold copies, Cartesian
fault-by-size replays, repeated Catch2 Feature Lab `SECTION` setups, and
duplicate CTest invocations, while keeping `tests/projects/feature-lab/`
unchanged and preserving every unique correctness, diagnostic-parity,
relocation, failure-atomicity, and scale-work assertion.

### Local tiers (Debug `-g1`, `build/issue-694-linux`)

- **Inventory (`1,790` baseline -> `1,699` registrations)**: `quick=1,435`,
  `additional regression=258`, `optimized certification=6` (`local regression`
  selects `1,693`).
- **Quick tier** (`1,435` registrations, `xvfb-run -a ... --parallel 4`): **16.97 s**
  (100% passed; under the 60 s development objective).
- **Regression tier** (`1,693` registrations, `xvfb-run -a ... --parallel 4`):
  **11 m 06 s** (`362.19 s` for 1,677 parallel native/stateless-CLI tests +
  `303.45 s` for 16 serial daemon CLI tests, 100% passed).
- **Coverage subsets** (`native_cli_incremental_validation_coverage` +
  `native_cli_dependency_mutation_coverage`): **24.84 s** combined (`11.16 s` +
  `13.68 s`, 100% passed).
- **CI selector / workflow tests** (`tests/ci/*.mjs`, excluding host Python 3.11
  `windows_native_test_build_tests.mjs` compatibility issue): **153 passed**,
  `0` failed (`1` skipped pre-existing APT mirror test).
- **Editor check and test suite** (`pnpm -C editor run check && pnpm -C editor run test`):
  `0` warnings/errors, **333 passed | 15 skipped** test files (`2,670 passed |
  223 skipped` tests) in **72.98 s** (down from **91.53 s** baseline;
  `environment` CPU `342.22 s -> 130.27 s`, `setup` CPU `355.55 s -> 184.35 s`).

### Before/after timings on consolidated suites

| Suite / test | Mode | Before | After | Consolidation and surviving equivalent witness |
|---|---|---:|---:|---|
| `native_cli_dependency_mutation_certification` | Release CLI (Debug baseline) | 138.39 s (900.13 s timeout) | **44.72 s** | Exhaustive mutation taxonomy + cold parity per edit on small fixtures (`2`, `4`); O(1) bounded-work scale probes on `101`/`501` with cold parity on baseline, state-changing faults (`rewire-to-missing`, `delete-target`, `add-unreferenced`, `duplicate-id`), and final repair; dropped 4 redundant comment-only pairs on `feature-lab` already covered by semantic edits; valid-to-valid repairs verify exact parity against cold-certified baseline. All 756 assertions pass. |
| `native_cli_incremental_validation_certification` | Release CLI (Debug baseline) | 67.56 s (509.84 s) | **41.67 s** | Retained cold/warm/label/scoped-text/persisted-ledger scale checks across all four fixtures (`1`, `101`, `501`, `feature-lab`); partitioned size-independent truncated-ledger corruption recovery to `1` and `101` (once each, not 3x at `101` or on `501`/`feature-lab`), and invalid-YAML/negative-lookup/portable-export parity to `1` and `feature-lab`. |
| `native_cli_portable_validation_cache` | Release CLI (Debug baseline) | 39.02 s (289.21 s) | **32.15 s** | Retained all cold-restart, malformed-ledger, failure-path (`assert_public_parity` against `--no-daemon`), workflow, asset, and notice/symlink checks; removed 7 redundant `--no-daemon` validations on valid-to-valid edits whose diagnostics already match the cold-certified `initial` oracle. |
| `native_cli_shader_validation_cache` | Release CLI (Debug baseline) | 11.43 s (67.36 s) | **10.22 s** | Retained baseline and failure `--no-daemon` parity plus all nested-include, corruption, inheritance, and interface-reflection checks; removed 2 redundant valid-state `--no-daemon` calls already proven equal to `initial_diagnostics`. |
| `validation final proof` (`native_disk_project_validation_tests.cpp`) | Debug CTest | 325.96 s (CI) | **37.73 s** (36.30 s + 1.43 s) | Kept one rich Feature Lab admission-reuse + `displayName` localization-rebuild witness (1 cold setup instead of 9); moved the 8 intervening-disk-change rejection `SECTION`s, `same-size binary Asset edits`, and `portable validation checks` (0.59 s each) to the canonical `minimal-project` fixture with fresh baseline per mutation. |
| `native_cli_shader_integrity` | Debug CTest (Release CLI) | 142.72 s | **5.22 s** (1.17 s) | Replaced full Feature Lab copy + FFmpeg transcoding with a minimal 1-Room + `lab-invert` shader fixture; retains cold export, direct writer rejection of altered bytes, warm stale repair, missing-binary regeneration, unrecorded-binary exclusion, and symlink safety. |
| `native_cli_daemon_owner` | Debug CTest (Release CLI) | 89.23 s | **35.51 s** (6.59 s) | Retained real Feature Lab `entity inspect` and all broker/worker/crash/barrier/concurrency checks; narrowed daemon-vs-direct custom shader compile parity to a minimal copy with `lab-invert` instead of compiling all Feature Lab shaders twice. |
| `native_compiled_project_parity` | Debug | 178.28 s | **120.56 s** | Reused the admitted `feature-lab` payload in memory for pure projection cases (`prediction-hints`, `extended-locales`), combined non-overlapping valid Feature Lab edits (`source-drift`, `rml-arguments`, `selector-order`, `scene-control-flow`) into `feature-lab-variants`, and reused one Feature Lab copy with single-file restore across the 5 invalid-record cases. |
| `native_authoring_semantic_graph` | Debug | 169.01 s | **121.32 s** | Moved isolated graph invariants (`invalid_fixture`, `scoped_fixture`, `shared`, `cycle`) to `minimal-project`, eliminated 2 redundant intermediate cold opens in the external-edit sequence while retaining final cold parity, and replaced O(N^2) `apply_delta` list scans with keyed maps. |
| `native_authoring_project_session` | Debug | 96.56 s | **61.31 s** | Removed duplicate `source_analysis_roundtrip` and `structural_record_roundtrip` calls from default `argc == 2` mode because `native_authoring_source_analysis` and `native_authoring_structural_records` already own those exact CTest registrations. |
| `native_cli_public_contract` | Debug CTest | 194.38 s | **147.92 s** | Narrowed the shader contract-violation and 3-Material orphan-warning witness from full Feature Lab (3 cold compiles of all shaders) to a minimal project with `engine2d-draw-contract`, `lab-inherited`, and `lab-strong`. |
| `noveltea_editor_asset_profiler_build_policy` | Debug CTest | 64.95 s | **0.04 s** | Replaced quadratic per-entry `string(JSON ...)` loop over `compile_commands.json` with a single-pass `REGEX MATCHALL` + targeted `string(FIND)` + 1 `string(JSON)` slice while keeping full compile-command isolation verification. |
| `native_authoring_clean_cache_offline` | Debug CTest | 73.81 s | **1.31 s** | Moved the offline clean-cache invalidation/delete/add/rename matrix from Feature Lab to `spatial-reference-a`; full Feature Lab `retained_records >= 200` scale assertion remains covered by `native_authoring_semantic_graph`. |
| `native_authoring_cli_validation_generation` | Debug CTest | 57.72 s | **1.09 s** | Switched `certify_validation_exact_asset_boundary` and `certify_deferred_cache_hit_asset_proof` from full Feature Lab copies to `spatial-reference-a` + copied `LiberationSans.ttf`, testing the exact same room/image/font/shader byte & mtime invalidation and deferred cache hit fence. |
| `native_runtime_cache_publish` | Debug CTest | 46.54 s | **2.26 s** | Switched `tooling_runtime_cache_publish_certify` from loading a pre-warmed Feature Lab `.noveltea/cache/runtime` tree to self-preparing a `spatial-reference-a` artifact in a temp root, eliminating Feature Lab copies and silent `SKIP 77` on clean checkouts. |
| `native_cli_daemon_idle_validation` + `native_authoring_cache_writer_processes` | Debug CTest | ~96 s combined (73.79 s + ~22 s) | **26.92 s** (`22.95 s` + `3.97 s`) | Added `NOVELTEA_CLI_CERTIFICATION_IDLE_QUIET_MS` (`[50, 5000]` ms) in `clean_validation_cache.cpp` (`cache_quiet_window()`); production default stays 5,000 ms while certification tests run at 600 ms / 300 ms and `cache_writer_cli_editor.py` drops a duplicate Feature Lab copy. |
| `native_cli_platform_commands` | Debug CTest | ~108 s | **37.33 s** | Switched profile host-compatibility checks in `platform.py` from `tests/projects/feature-lab` to the local synthetic `web-project` fixture with `web-threaded` and `android` profiles. |
| `native_authoring_path_precise_room` | Debug CTest | 45.75 s | **28.87 s** | Reused one Feature Lab temp workspace across both valid edits and the invalid/cold-parity exit-target sequence instead of copying Feature Lab two extra times. |
| Benchmark suite (`apps/benchmark/CMakeLists.txt`) | Debug CTest | 91 tests | **54 tests** (86.96 s) | Removed 37 duplicate `--dashboard-smoke`, overlapping `quick_suite` sweep, duplicate `compiled-menu`/`empty`, `aba_geometry_smoke`, and single-trial inspection smokes while retaining all 18 unit/CPU tests + representative GPU/visual/batching/dashboard smokes. |
| `native_cli_feature_lab_cold` | Release CLI | 568.02 s (Debug) | Optimized-only + phase timing | Runs once against optimized Release CLI (not duplicated in Debug CTest or as a second authored suite); emits per-phase elapsed seconds while keeping all 43 authored Tests, independent cold package bootstrap, media drift/corruption, 3 crash-atomicity interrupts, and player smoke intact. |

### Removed duplicate targets and brittle source-grep suites

- **CTests & native targets (`tests/CMakeLists.txt`, `tools/editor_tool/CMakeLists.txt`)**: Removed duplicate asset TUs from `noveltea_asset_telemetry_tests`, 4 redundant tag-wrapper CTests (`noveltea_asset_{residency_matrix,mandatory_asset_matrix,telemetry_matrix}`, `noveltea_structured_prefetch`), `noveltea_sandbox_runtime_compiled_package_repeat_smoke`, manual `noveltea_focused_video_sampling`, `noveltea_rmlui_patch_framework_test`, duplicate `noveltea_rmlui_resize_readback_verifier` binary (routed `noveltea_rmlui_resize_readback_verify` via `NOVELTEA_RMLUI_READBACK_PPM` to `noveltea_rmlui_readback_verifier`), 2 duplicate `TEST_CASE`s in `tests/render/reference_resolution_contract_tests.cpp`, duplicate `native_authoring_cli_commands` default calls already owned by `--validation-generation`, and `native_cli_runtime_cache` / `tests/native_cli/runtime_cache.py`.
- **Source-grep / regex policy tests**: Deleted the 5 pure source-text CMake policy tests (`production_asset_path_policy`, `asset_lifecycle_boundary_policy`, `speculative_prefetch_boundary_policy`, `editor_asset_profiler_preset_policy`, `web_audio_build_policy`), deleted `tests/ui/rmlui_advanced_gallery_asset_tests.cpp` and `tests/ci/release_examples_tests.mjs`, narrowed `tests/ui/title_layout_asset_tests.cpp` and `tests/core/presentation_checkpoint_contracts_tests.cpp` to retain only semantic/header-isolation checks, narrowed `tests/ci/{build_workflow,extended_qualification,premerge_qualification,cli_certification_synchronization}_tests.mjs` to keep executable behavioral/receipt tests while removing workflow regex checks, and trimmed source-grep blocks from `editor/src/renderer/test/{preview-widget-resize,preview-widget-focused-command-ingress,shared-contracts-characterization,image-thumbnail-characterization}.test.ts`, `preview-wheel-routing.test.tsx`, and `material-preset-sources.test.ts` (plus obsolete `.snap`).
- **Editor trivial tests, dead scripts & Vitest environment split (`editor/`)**: Deleted dead/redundant scripts (`certify-native-authoring-electron-loader.{mjs,test.mjs}`, `cleanup-cli-relocation.test.mjs`, `certify-native-{authored-record,scene-dialogue,layout-map-material-animation}-save.mjs`) and trivial UI/wrapper tests (`utils.test.ts`, `i18n-conventions.test.ts`, `native-editor-ipc-routing.test.ts`, `fill-picker-base.test.tsx`, `raw-json-editor.test.tsx`), and split `editor/vite.config.ts` into `node` (`setup-node.ts`, `css: false`, ~210 non-DOM `.test.ts` files) and `jsdom` (`setup.ts`, `css: true`, `.test.tsx` + DOM-dependent `.test.ts` files).
- **Local sharder (`scripts/ci/linux-native-shards.py`)**: `run_local()` runs stateless `--no-daemon`/isolated CLI suites (`native_cli_narrative*`, `native_cli_comfyui*`, `native_cli_cold_runtime`, `native_cli_repair_project`) in the parallel `native` pool while preserving shared daemon serial execution (`jobs=1`) and unchanged CI shard partitioning.

### Remaining bottlenecks and follow-ups

- `native_cli_public_contract` (147.92 s Debug serial tail),
  `native_authoring_project_validation` (134.59 s Debug),
  `native_authoring_semantic_graph` (121.32 s Debug), and
  `native_compiled_project_parity` (120.56 s Debug) remain the largest
  single-test costs in unoptimized `-g1` Debug builds because they exercise
  full Feature Lab YAML/JSON/graph serialization under unoptimized STL/jsoncons.
- Splitting `contract.py` or running read-only Feature Lab parity against
  optimized host binaries can compress the remaining serial CLI tail if needed.
