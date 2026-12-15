# Native validation: compact dependency-keyed caches and cold admission (#834)

## Summary of architectural changes

Without incrementing any schema, protocol, or compatibility version number (per
`docs/architecture/SCHEMA_VERSION_POLICY.md`, ADR 0006, ADR 0009, and ADR 0018),
#834 replaces bloated disposable cache payloads and eliminates redundant admission
work across the shared CLI and editor working-validation pipeline:

1. **Compact dependency-keyed font coverage and projection caches:**
   - Replaced serialized JSON cache keys (`font-coverage-groups-v1:<1.72 MB JSON>`)
     and raw-text shape keys (`typography-shape-v1:` / `typography-shape-v2:`)
     with streaming length-delimited XXH3-128 digests (`font-coverage:xxh3-128:`,
     `font-coverage-failure:xxh3-128:`, `typography-shape:xxh3-128:...:<bytes>`).
     Retired key prefixes are rejected atomically on restore.
   - Replaced the persisted `stages.projection.fontCoverageInputs` array (~8.6 MB
     on Feature Lab) with compact per-locale digests in
     `stages.projection.fontCoverageKeys` (~1.6 KB on Feature Lab). Retired
     `fontCoverageInputs` ledger shapes are rejected atomically.
   - Removed the 16 KB cap on resident shape caching with bounded LRU half-eviction
     (`shape_resident_limit = 8192`), eliminating repeated shaping of untouched
     large prose paragraphs on dirty edits.
   - Added zero-JSON-roundtrip `validate_font_coverage_structured(...)`, cross-locale
     rich-text parse memoization, fast non-regex angle-tag stripping, distinct
     per-record cache keys for `forFontCoverage` vs full localization views, and
     an incremental per-record `WorkingFontLocalizationCache` in the working worker.
   - Eliminated O(N²) `rooms`/`maps` deep copies in `label_independent_record()`
     and made `capture_external_projection_records()` incremental.

2. **Single-pass persisted stage-ledger hydration (`clean_validation_cache.cpp`):**
   - `read_saved_validation_stage_ledger()` now scans top-level JSON structure
     with a bounded-depth RFC 8259 validator without allocating `jsoncons::ojson`
     DOM nodes for `sources`, `result`, `resident`, or `stages`, verifying
     `stageRevision` directly against the raw `stages` byte slice (with canonical
     fallback for externally reformatted JSON).
   - `read_clean_cache()` and `publish_clean_cache_raw()` verify `payloadRevision`
     and `stageRevision` using streaming XXH3-128 over raw slices and splice
     compact JSON without full-DOM deep copies or redundant `stages` reparses.

3. **Cold editor Stage 1 read-only hydration and equivalent scoped Save reuse:**
   - `ProjectSession::validate_working_project()` now hydrates cold Stage 1 state
     read-only from `.noveltea/cache/authoring/native-clean-current.json` without
     ever acquiring `native-clean-writer.lock` or writing saved caches, verifies
     disk revisions against opened `project.yaml` and loaded owners so external
     drift still surfaces `source.conflict`, and shares `exact_asset_proofs_`
     across `fork_working_validation()` / `adopt_working_validation()`.
   - Entry fencing in `validate_working_project()` uses non-revoking
     `source_authority_->fence(false)` so own-write hints after `save_owners()`
     take the scoped observation path instead of invoking `coverage_lost()` and
     forcing a full 44-directory rescan.
   - `validate_project()` preserves verified contributions, normalized graph edges,
     and the global stage across equivalent `dirty -> clean` saved-source
     transitions when all pending source revisions belong to equivalent saved
     owners (including `project.yaml`).

4. **Bounded parallel independent cold shader compilation (Linux):**
   - When `MaterialShaderValidationCache::validate()` faces `>= 2` uncached
     canonical programs on the `noveltea` CLI executable, it pre-materializes
     embedded bgfx/engine shader resources once in the parent and shards disjoint
     programs round-robin across up to `min(4, misses, hw_concurrency / 2)`
     isolated `noveltea __editor-native compile-shaders` subprocesses (avoiding
     process-global `glslang::InitializeProcess()`/`FinalizeProcess()` races,
     using pre-fork `argv`, `socketpair` + `MSG_NOSIGNAL`, and fail-closed
     `stdout` isolation).
   - Each worker writes only to its private manifest shard; the parent polls
     `checkpoint()` continuously (terminating and reaping children via RAII on
     cancellation), merges shards into `shader-cache/manifest.json` once
     atomically, removes shard files, and assembles outputs/diagnostics in
     deterministic canonical order. Non-Linux hosts, non-CLI test executables, and
     `NOVELTEA_DISABLE_PARALLEL_SHADER_COMPILE=1` fall back cleanly to serial
     in-process compilation.

## Persisted ledger size (Feature Lab)

Measured on a disposable copy of `tests/projects/feature-lab` after cold
`noveltea --json --no-daemon validate`:

| Ledger component | Baseline (`630341cf9`) | After #834 | Reduction |
| --- | ---: | ---: | ---: |
| `native-clean-current.json` total | 23,554,370 B | **5,052,157 B** | **4.66× smaller** |
| `stages` | ~18,600,000 B | **671,440 B** | **27.7× smaller** |
| `stages.fonts` | ~9,970,000 B | **74,653 B** | **133× smaller** |
| `stages.projection.fontCoverageInputs` → `fontCoverageKeys` | ~8,600,000 B | **1,634 B** | **5,260× smaller** |

## Matched comparative benchmarks (Debug and Release)

### Environment and build identities

- **Environment:** Linux `x86_64`, Node `v24.18.0`, `linux-debug` and
  `linux-authoring-release` presets (same machine for matched baseline and
  post-#834 runs).
- **Base revision:** `630341cf91079ec40aa2c0bc4920b9c68a425eb6`.
- **Harness:** identical `editor/scripts/benchmark-native-working-validation-transport.mjs`
  invocations (`--startup-only`, `--startup-only --disk-cold`, default prediction/edit/invalid/repair/save
  sequence, and `500-10m-sparse-markup` delta workload).
- **Artifact SHA-256 prefixes:**
  - Debug baseline: `cli=aa523dbd0d5d`, `addon=cc6b0d5f16d8`; Debug post-#834: `cli=61b18afd36bb`, `addon=04671e4c58b5`.
  - Release baseline: `cli=e5009824066b`, `addon=6a795c220fa7`; Release post-#834: `cli=dce2ddf8672e`, `addon=7f944e8e02d5`.
- **Shared-host load caveat:** during the post-optimization sweep, shared host
  CPU load averaged ~11.6 (visible in unchanged `open`, `patch`, and Stage 1
  invalid/repair timings being ~1.5×–1.8× slower than during the quieter baseline
  run), making the reported post-optimization wall-clock speedups conservative.

### Linux Debug (`build/linux-debug`, Feature Lab)

| Scenario / State | Baseline (`630341cf9`) | After #834 | Transfer / Counters | Speedup / Change |
| --- | ---: | ---: | --- | ---: |
| CLI `disk-cold` | 30,086.23 ms | **27,239.69 ms** | `shdr=17`, `font=5`, `rec=323`, `dirs=44` | **1.10×** (under load) |
| CLI `process-cold` (saved cache) | 12,359.95 / 12,284.42 ms | **6,254.38 / 6,038.28 ms** | `shdr=0`, `font=0/5`, `rec=0`, `dirs=44` | **1.98×–2.03×** |
| CLI `daemon-first` (saved cache) | 9,612.09 ms | **6,115.85 ms** | `shdr=0`, `font=0/5`, `rec=0`, `dirs=44` | **1.57×** |
| CLI `daemon-warm` / repeat | 256.30 / 257.49 ms | **256.70 / 240.83 ms** | `shdrStageReuse=1`, `font=0/5`, `dirs=0` | parity (~1.00×–1.07×) |
| Editor `worker-init` (saved cache) | 3,422.08 ms | **172.94 ms** | — | **19.8×** |
| Editor `cold-saved` (saved cache) | 10,801.17 ms (`s1=4,013.5`, `fCov=2,070.0`) | **5,453.34 ms** (`s1=625.7`, `fCov=529.8`) | `sent=1,512,234 B` (3 frames) | **1.98×** (`s1` **6.4×**) |
| Editor `cold-saved` (disk-cold) | 22,986.92 ms (`shdr=9,275.6`, `rss=326 MB`) | **16,051.54 ms** (`shdr=4,520.9`, `rss=159 MB`) | `sent=1,512,234 B` (3 frames) | **1.43×** (`rss` **2.05×** lower) |
| Editor `warm-saved` / `pred-warm-saved` | 164.95 / 176.71 ms | **76.05 / 105.23 ms** (47.84 ms startup-cold) | `sent=332 / 368 B` (3 frames) | **2.17× / 1.68×** (3.48×) |
| Editor `dirty-edit` (single record) | 7,562.54 ms (`fIn=1,526.4`, `fCov=3,942.4`, `mat=445.5`) | **2,447.55 ms** (`fIn=163.2`, `fCov=682.6`, `mat=3.0`) | `sent=3,717 B`, `rss` 427→172 MB | **3.09×** (`rss` **2.48×** lower) |
| Editor `warm-dirty` / `pred-warm-dirty` | 151.48 / 176.99 ms | **54.78 / 92.65 ms** | `sent=332 / 368 B` (3 frames) | **2.77× / 1.91×** |
| Editor `invalid` (Stage 1 only) | `s1=371.05 ms` | `s1=703.00 ms` (load ~11.6) | `sent=0 B`, `parsedYaml=2`, `recContrib=87` | unchanged work counters |
| Editor `repair` | 543.08 ms (`s1=379.5`, `wrk=151.7`) | **724.83 ms** (`s1=646.7`, `wrk=53.2`) | `sent=328 B` (3 frames) | `wrk` **2.85×** faster (`s1` under load) |
| Editor `saved-after-edit` (equiv Save) | 6,686.01 ms (`s1=4,508.4`, `wrk=2,156.7`) | **190.88 ms** (`s1=127.7`, `wrk=45.9`) | `sent=391 B` (3 frames) | **35.0×** |
| Isolated CLI cold shader stage | 9,779.0 ms (serial) | **3,972.2 ms** (parallel, 4 workers) | `shdr=17`, 0 leftover shards | **2.46×** (100% parity) |

### Linux Release (`build/linux-authoring-release`, Feature Lab & `500-10m-sparse-markup`)

| Scenario / State | Baseline (`630341cf9`) | After #834 | Transfer / Counters | Speedup / Change |
| --- | ---: | ---: | --- | ---: |
| CLI `disk-cold` | 3,877.57 ms | **3,906.42 ms** (load ~11.6) | `shdr=17`, `font=5`, `rec=323`, `dirs=44` | ~1.00× (load-masked) |
| CLI `process-cold` (saved cache) | 1,712.12 / 1,723.62 ms | **1,057.31 / 1,098.22 ms** | `shdr=0`, `font=0/5`, `rec=0`, `dirs=44` | **1.57×–1.62×** |
| CLI `daemon-first` (saved cache) | 1,410.12 ms | **1,018.11 ms** | `shdr=0`, `font=0/5`, `rec=0`, `dirs=44` | **1.39×** |
| CLI `daemon-warm` / repeat | 55.58 / 53.04 ms | **57.10 / 59.42 ms** | `shdrStageReuse=1`, `font=0/5`, `dirs=0` | parity (~0.97×–0.89× under load) |
| Editor `worker-init` (saved cache) | 430.35 ms | **34.71 ms** | — | **12.4×** |
| Editor `cold-saved` (saved cache) | 1,472.93 ms (`s1=559.0`, `fCov=277.5`, `mat=62.8`) | **960.48 ms** (`s1=147.8`, `fCov=28.2`, `mat=6.3`) | `sent=1,512,234 B`, `rss` 241→123 MB | **1.53×** (`s1` **3.8×**, `rss` **1.96×** lower) |
| Editor `cold-saved` (disk-cold, pred) | 3,116.68 ms (`shdr=1,253.9`, `rss=291 MB`) | **2,023.06 ms** (`shdr=765.9`, `rss=124 MB`) | `sent=1,512,234 B` | **1.54×** (`rss` **2.35×** lower) |
| Editor `warm-saved` / `pred-warm-saved` | 42.85 / 52.03 ms | **12.56 / 15.95 ms** | `sent=332 / 368 B` | **3.41× / 3.26×** |
| Editor `dirty-edit` (Feature Lab) | 1,037.39 ms (`fIn=164.5`, `fCov=535.9`, `mat=61.8`) | **413.67 ms** (`fIn=31.4`, `fCov=40.1`, `mat=0.9`) | `sent=3,717 B`, `rss` 382→135 MB | **2.51×** (`rss` **2.83×** lower) |
| Editor `warm-dirty` / `pred-warm-dirty` | 39.78 / 40.69 ms | **16.21 / 42.06 ms** | `sent=332 / 368 B` | **2.45× / 0.97×** |
| Editor `invalid` (Stage 1 only) | `s1=53.16 ms` | `s1=86.67 ms` (load ~11.6) | `sent=0 B`, `parsedYaml=2`, `recContrib=87` | unchanged work counters |
| Editor `repair` | 101.77 ms (`s1=53.5`, `wrk=45.2`) | **109.82 ms** (`s1=85.2`, `wrk=14.5`) | `sent=328 B` | `wrk` **3.12×** faster (`s1` under load) |
| Editor `saved-after-edit` (equiv Save) | 978.61 ms (`s1=678.3`, `wrk=292.1`) | **48.80 ms** (`s1=26.9`, `wrk=19.0`) | `sent=391 B` | **20.1×** |
| `500-10m-sparse-markup` `cold-saved` | 6,638.54 ms (`fIn=929.2`, `fCov=2,908.8`, `rss=767 MB`) | **4,905.69 ms** (`fIn=361.4`, `fCov=1,927.6`, `rss=287 MB`) | `sent=11,765,686 B` | **1.35×** (`rss` **2.67×** lower) |
| `500-10m-sparse-markup` `dirty-edit` | 5,546.74 ms (`fIn=789.3`, `fCov=4,284.3`, `rss=976 MB`) | **2,122.50 ms** (`fIn=104.2`, `fCov=1,694.7`, `rss=346 MB`) | `sent=107,556 B` | **2.61×** (`rss` **2.82×** lower) |

Targeted invalidation for dirty text, font, and shader edits is additionally
verified deterministically by `noveltea_tooling_tests` (`font coverage*`,
`*disk*`), `tests/native_cli/shader_validation_cache.py`, and
`tests/native_cli/portable_validation_cache.py` (confirming only affected
locales/programs/records re-execute).

## Investigation of the older Release binary crash

The earlier `#829` baseline noted an older Release binary aborting with
`free(): invalid pointer`. On the current `linux-authoring-release` preset
(`build/linux-authoring-release/tools/editor_tool/native-cli/noveltea` and
`noveltea-authoring-node.node`), that failure is **no longer reproducible**:
all matched Release benchmarks (Feature Lab startup, disk-cold, prediction,
edit/invalid/repair/save, and `500-10m-sparse-markup`) as well as
`shader_validation_cache.py` and `portable_validation_cache.py` executed to
completion with zero crashes or heap errors.

## Remaining bottlenecks and #817 / #829 budget retention

- **Remaining cold costs:**
  - On `cold-saved` CLI/editor runs with an already-populated saved cache,
    remaining wall time is dominated by exact disk-source verification across
    the 44 Feature Lab directories (`fileBytesRead ≈ 20.4 MB`,
    `contentBytesHashed ≈ 20.5 MB`), `completeProject` JSON preparation and
    transport (`1.51 MB` on Feature Lab; `11.77 MB` on `500-10m-sparse-markup`),
    and single-threaded FreeType/HarfBuzz initial shaping on disk-cold runs.
  - On `500-10m-sparse-markup` `dirty-edit`, `fCov` (`1,694.7 ms` Release) is
    dominated by scanning and hashing the remaining multi-megabyte prose payload
    in the touched locale and IPC delta transfer (`107.6 KB`); untouched
    paragraphs already hit the resident shape cache.
  - On `dirty-edit` / `invalid` / `repair`, Stage 1 reverse-closure checks
    (`recordContributions=87` on the shared Feature Lab Room target) scale with
    graph fan-out rather than total project size.
- **Budget and structural gate retention:** All `#817` and `#829` structural
  gates and retention budgets remain intact and unweakened (single saved-cache
  writer, zero editor writes to `.noveltea/build/` or
  `native-clean-current.json`, exact dependency/source proof checks, unchanged
  schema/protocol/compatibility versions, and atomic rejection of retired cache
  shapes).

## Verification scope boundary

These results are V1 implementation measurements for #834. They do **not** claim
that #805's independent performance gate passed, and they do **not** replace #832's
V2 integrated specification certification matrix. Historical #828 and #829
baselines remain preserved in their respective documents.
