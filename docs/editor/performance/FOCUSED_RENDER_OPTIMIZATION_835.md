# Native CLI focused render admission and reproof optimization (#835)

## Summary of architectural changes

Without changing any schema, protocol, or compatibility version number (per
`docs/architecture/SCHEMA_VERSION_POLICY.md`) and without introducing a second
semantic compiler or weakening source-proof / drift / isolation invariants,
#835 eliminates redundant admission, schema-compilation, staging, and reproof
work in `noveltea render`:

1. **Authoritative closure-boundary reproof fence (`native_cli_render.cpp`, `native_focused_preview_preparation.{hpp,cpp}`):**
   - `prepare_body()` now captures a reproof fence alongside `proof` (`extraRevisions` for required Project files outside `source_revisions`, sorted directory listings across all authored directories ignoring `.noveltea`/`.git`/`node_modules`/`build`/`.cache`/`workflows`, and POSIX `lstat` `(dev, ino, size, mtime, ctime)` fingerprints for non-closure regular files; any symlink sets `fastReproofEligible = false`).
   - `reprove()` verifies `--inputs` (SHA-256) and every path in `proof["sourceRevisions"]` via `verify_focused_source_revision_map()` (`read_pinned`: containment, no symlinks, `O_NOFOLLOW`, exact XXH3-128 or `"absent"`), failing closed immediately with exit code 5 on closure drift (while still accepting transiently modified and restored identical bytes).
   - When `verify_fast_reproof_fence()` proves all required files, directory listings, and ambient files are unchanged, `reprove()` completes in-process under `Deadline` without spawning a second `__render-preparation` subprocess. On any ambient/directory difference or non-POSIX host, it falls back seamlessly to the full supervised `reprove_body` subprocess.

2. **Compact embedded contracts, lazy JSON Schema compilation, and index-based validation (`tools/project_authoring/CMakeLists.txt`, `contracts.cpp`):**
   - Strips the unused top-level `"schemas"` section before chunking `embedded_contracts.hpp` (`6.75 MB` → `1.73 MB` embedded; `generated/contracts.json` on disk is untouched).
   - Replaces eager startup compilation of all 3,388 `jsoncons::jsonschema` validators (and 83 pattern regexes) in `Contracts::Contracts()` with thread-safe `std::call_once` lazy per-node compilation, dense integer node indices, precomputed `unwrapped_index`, memoized `UnionMeta`, in-place move traversal in `Validator::parse`, and zero-roundtrip `validate_record_value()` in `validate_yaml_source()`.

3. **Cold clean-cache hydration and zero-roundtrip semantic graph (`semantic_graph.cpp`, `room_session.hpp`):**
   - `rebuild_semantic_graph()` attempts cold read-only hydration via `try_hydrate_working_from_clean_cache()` before falling back to full `validate_project()` (never acquiring `native-clean-writer.lock` or writing saved caches).
   - Eliminated the `rebuild_semantic_graph()` `to_string()` → `Json::parse()` roundtrip and deferred `encoded_body` serialization until `reply()` actually needs a full serialized graph string.

4. **Zero-allocation YAML scalar and ID checks (`yaml_codec.cpp`, `room_session.cpp`):**
   - Replaced the four hot `std::regex` checks in `yaml_codec.cpp` (`wrong_version`, `ambiguous`, `json_number`, `other_number`) and `is_id()` in `room_session.cpp` with exact zero-allocation ASCII parsers.

5. **Zero-duplicate staged source copy/hash (`native_focused_preview_preparation.cpp`):**
   - Avoids recomputing XXH3-128 in `Staging::stage_source()` when `read_pinned()` already verified the exact revision, and stages already-pinned files (such as Feature Lab's 8.05 MB of fonts) from `staging/sources` to `staging/resources` via hardlink (with copy fallback) while reusing the already-computed SHA-256 and byte size.

6. **Disposable verified focused-admission cache (`native_cli_render.cpp`):**
   - Caches accepted `FocusedWorkingPreparation` snapshots and their authoritative fence under `.noveltea/cache/focused-render/<sha256>.json` (unversioned disposable cache per `SCHEMA_VERSION_POLICY.md`, keyed by sealed `compilerIdentity` or dev executable `(size, mtime)` plus `(subject, id, locale, inputOwners, sampleText)`).
   - On lookup before `ProjectSession::open_editor()`, rejects symlinks, validates exact keys and payload SHA-256, verifies every closure file byte-for-byte (`verify_focused_source_revision_map`), and verifies the full ambient/directory fence (`verify_fast_reproof_fence`). Any mismatch, edit, or corruption falls back cleanly to full `ProjectSession::open_editor` + `prepare_focused_working` and atomically regenerates the cache (best-effort; read-only projects succeed silently).

## Matched comparative benchmarks (Debug and Release)

### Environment and build identities

- **Host:** Linux `x86_64`, 16 CPUs, headless software OpenGL (`llvmpipe`), `env -u DISPLAY -u WAYLAND_DISPLAY LIBGL_ALWAYS_SOFTWARE=1 NOVELTEA_FFMPEG=/tmp/nt-835-absent-ffmpeg`, `--backend software --json`.
- **Host load during paired A/B run:** `/proc/loadavg` `1.17 1.91 2.28` → `2.20 2.33 2.35`.
- **Fixture:** Fresh disposable copies of `tests/projects/feature-lab` excluding `.noveltea`.
- **Builds (same revision `456bbcccd50b` baseline vs. candidate, matched `noveltea` + sibling `noveltea-engine-worker`):**
  - Release: `linux-authoring-release` (`-O3 -DNDEBUG -std=c++20`)
  - Debug: `linux-debug` (`-g1 -std=c++20 -gsplit-dwarf`, implicit `-O0`)
- **PNG parity:** 100% byte-identical PNG SHA-256 between baseline and candidate within Release and within Debug across every measured command and scenario (`alpha-occupancy-loop` `--time-ms 250`: `7a22a35f3efe4da0...` across all Release and Debug runs).

### Primary: `render animation alpha-occupancy-loop --time-ms 250` (192×128)

#### Linux Release (`build/linux-authoring-release`)

| Scenario | Wall (ms) | Speedup | Peak RSS (MiB) | Prep (ms) | Worker (ms) | Reproof Subproc (ms) | Supv + FastReproof (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Baseline cold | 3,754.3 | 1.00× | 178.4 | 1,226.5 | 1,443.3 | 1,117.9 | 24.4 |
| Baseline repeat | 3,712.3 | 1.00× | 174.7 | 1,225.5 | 1,452.5 | 1,118.6 | 23.8 |
| **Candidate cold** | **2,241.1** | **1.68×** | 184.6 | 834.4 | 1,471.3 | 0 | 31.9 |
| **Candidate warm repeat** | **1,464.7** | **2.53×** | 174.6 | **66.9** | 1,426.9 | 0 | 30.3 |
| Candidate warm `--time-ms 1750` | **1,485.7** | **2.50×** | 174.5 | **65.6** | 1,455.9 | 0 | 30.7 |
| Candidate changed-source (miss) | 2,221.6 | 1.69× | 182.3 | 803.0 | 1,441.6 | 0 | 30.4 |
| Candidate warm after edit (hit) | **1,465.9** | **2.53×** | 176.4 | **64.2** | 1,427.0 | 0 | 30.5 |
| Candidate clean-cache hit (after `validate`) | **1,927.5** | **1.95×** | 176.5 | **477.8** | 1,435.7 | 0 | 41.5 |

Non-worker CPU overhead on Release `alpha-occupancy-loop` dropped from **~2,368 ms** to **~866 ms** cold (**2.74×**) and **~97 ms** warm repeat (**24.4×**); `noveltea-engine-worker` (`llvmpipe`) now accounts for **~93.6%** of warm Release wall time.

#### Linux Debug (`build/linux-debug`)

| Scenario | Wall (ms) | Speedup | Peak RSS (MiB) | Prep (ms) | Worker (ms) | Reproof Subproc (ms) | Supv + FastReproof (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Baseline cold | 25,511.2 | 1.00× | 200.1 | 11,362.7 | 2,033.7 | 10,177.9 | 30.8 |
| Baseline repeat | 23,557.1 | 1.00× | 187.4 | 11,417.7 | 2,043.0 | 10,169.1 | 31.2 |
| **Candidate cold** | **9,009.4** | **2.83×** | 196.5 | 6,901.0 | 2,004.4 | 0 | 52.5 |
| **Candidate warm repeat** | **2,664.6** | **8.84×** | 195.8 | **655.6** | 2,001.1 | 0 | 52.6 |
| Candidate warm `--time-ms 1750` | **2,652.4** | **8.88×** | 187.6 | **669.8** | 2,005.1 | 0 | 53.2 |
| Candidate changed-source (miss) | 8,961.2 | 2.85× | 197.8 | 6,906.1 | 2,058.8 | 0 | 53.1 |
| Candidate warm after edit (hit) | **2,659.8** | **8.86×** | 199.9 | **670.3** | 1,996.6 | 0 | 52.4 |
| Candidate clean-cache hit (after `validate`) | **5,522.7** | **4.62×** | 195.9 | **3,542.2** | 2,019.7 | 0 | 57.1 |

### Representative Feature Lab commands (untraced wall ms, baseline → candidate)

| Command | Release Cold | Release Warm | Debug Cold | Debug Warm |
| --- | ---: | ---: | ---: | ---: |
| `room properties-and-traits --width 480 --time-ms 250` | 3,987.7 → **2,416.3** (1.65×) | 3,950.4 → **1,635.2** (2.42×) | 25,136.0 → **10,237.1** (2.46×) | 24,688.3 → **3,843.3** (6.42×) |
| `animation custom-board-loop` | 3,750.1 → **2,215.3** (1.69×) | 3,738.7 → **1,455.4** (2.57×) | 23,930.8 → **8,876.0** (2.70×) | 23,491.0 → **2,655.5** (8.85×) |
| `layout effects-panel --width 480` | 3,890.3 → **2,261.2** (1.72×) | 3,761.0 → **1,533.3** (2.45×) | 23,591.2 → **8,940.2** (2.64×) | 23,632.0 → **2,741.5** (8.62×) |
| `layout notice-board --width 480` | 3,845.3 → **2,263.0** (1.70×) | 3,771.3 → **1,556.1** (2.42×) | 24,544.0 → **8,947.8** (2.74×) | 23,659.0 → **2,742.7** (8.63×) |

### Sub-phase attribution inside `prepare` (cold Feature Lab `alpha-occupancy-loop`, Debug `perf` call-graph + strace)

On cold uncached Debug `alpha-occupancy-loop` (`~9.0 s` total after Slices 1–4, `~6.9 s` after Slice 5 YAML regex cleanup), wall time breaks down across the five #835 phases as:

| Phase | Owner | Cold Debug Share / Estimate | Warm Repeat (Release / Debug) |
| --- | --- | --- | --- |
| Source admission | `ProjectSession::open_editor` (`inventory_project`, `open_yaml_source`, `SourceAuthority`, `validate_project_localization`, lazy `Contracts`) | ~18.4% of total (~1.7–1.9 s before Slice 5; ~35% of `open_yaml_source` removed by Slice 5) | ~5 ms (exact XXH3-128 + fence check; `open_editor` skipped) |
| Graph & validation | `prepare_focused_working` → `rebuild_semantic_graph` (`validate_project` ~36.7%, graph assembly ~5.1%, focused closure ~3.6%) | ~47.3% of total (~4.5–4.9 s; ~50% lower when clean-validation ledger hits) | 0 ms (verified focused-admission cache hit) |
| Focused staging | `prepare_focused_stage` (`read_pinned`, `FeatureContractGraph::compile`, hardlinked `stage_resource`, `verify_focused_source_revisions`) | ~5.9% of total (~0.55–0.60 s) | ~60 ms Release / ~650 ms Debug |
| Graphics worker | `noveltea-engine-worker` (`llvmpipe` software OpenGL + readback + PNG) | ~22% of cold Debug total (~2.0 s) | ~1,427 ms Release (~94% of total) / ~2,001 ms Debug |
| Final proof & publication | `reprove()` (in-process `verify_focused_source_revision_map` + `verify_fast_reproof_fence`) + PNG verify + atomic publish | <1% (~52 ms Debug / ~30 ms Release, down from 10.18 s Debug / 1.12 s Release) | ~30 ms Release / ~53 ms Debug |

### Registered Debug focused render CTests (unchanged limits and assertions)

| CTest | Before (#834 baseline) | After (#835) | Limit |
| --- | ---: | ---: | ---: |
| `native_cli_focused_render` | 223.91 s | **129.36 s** | 240 s |
| `native_cli_focused_feature_lab` | 249.03 s | **83.58 s** | 300 s |

*(After adding focused-admission cache corruption, symlink, restored-mtime invalidation, and non-closure `traits.yaml` drift regression assertions to `tests/native_cli/focused_render.py`, `native_cli_focused_render` passed in **141.46 s** / 240 s.)*

## Remaining bottlenecks

- **Software graphics worker (`noveltea-engine-worker` / `llvmpipe`):** Now accounts for **88–95%** of warm Release wall time (~1,427–1,511 ms per invocation, dominated by LLVM/llvmpipe shader JIT and OpenGL initialization per one-shot worker process).
- **Cold uncached admission (first render of a new subject without `.noveltea`):** Still runs whole-Project admission, localization validation, record validation, and semantic graph assembly across all 310 Feature Lab records (~803–964 ms Release / ~6.8–7.8 s Debug; drops to ~478 ms Release / ~3.54 s Debug when `.noveltea/cache/authoring/native-clean-current.json` is already warm).
- **Windows fast reproof / focused-admission cache:** Currently POSIX-only (`lstat` `ctime` + `O_NOFOLLOW`); Windows retains the conservative full supervised `reprove_body` fallback while still benefiting from the `Contracts`, `yaml_codec`, `semantic_graph`, and `prepare_focused_stage` speedups.
