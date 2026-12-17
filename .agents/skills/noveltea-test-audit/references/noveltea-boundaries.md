# NovelTea Test & Certification Boundaries

Use this reference alongside `docs/agents/development.md`, `docs/build/BUILD_AND_VERIFY.md`,
`docs/build/NATIVE_TEST_CONSOLIDATION.md`, `docs/build/COVERAGE.md`, and `tests/assets/README.md`.

## NovelTea's Six Test and Certification Surfaces

Audits must look *across* all six surfaces owned by a subsystem—most test sprawl in `nt` comes from
replaying the same contract at multiple layers rather than obvious single-file duplication.

| Surface | Locations | Typical Role |
| --- | --- | --- |
| **1. C++ Catch2 suites** | `tests/*/*_tests.cpp` (`noveltea_*_tests`) | Fast component, domain, codec, runtime, UI, text, and host contracts |
| **2. Standalone C++ certify & benchmark targets** | `tools/project_authoring/*_certify.cpp`, `tools/editor_tool/*_certify.cpp`, `apps/benchmark/CMakeLists.txt` | Authoring/session/graph/CLI authority proofs and representative perf/GPU smokes |
| **3. Python CLI & certification harnesses** | `tests/native_cli/*.py` (incl. `practical_model_reference*.py`) | Real-process CLI JSON/exit/diagnostic contracts, cache/daemon lifecycle, relocation, scale probes, and cross-target readback |
| **4. Permanent authored fixtures & model corpus** | `tests/projects/*` (`feature-lab`, `spatial-reference-a..g`, `model-reference`, `lighting-reference`, `animated-model-reference`, `humanoid-character-reference`), `tests/assets/models.lock.json` | End-to-end authored/runtime witnesses and pinned practical GLB/VRM/VRMA corpus |
| **5. Electron Editor suites & scripts** | `editor/src/**/*.test.ts(x)` (`node` vs. `jsdom` split in `editor/vite.config.ts`), `editor/scripts/certify-*.mjs`, `editor/scripts/*closure*.test.mjs` | Schema/projection parity, IPC/workbench behavior, production closure, and Editor↔CLI integration |
| **6. CI & policy gates** | `tests/ci/*.mjs`, `CMakeLists.txt` (`cxx-policy`, `module-boundary-policy`, `noveltea-schema-version-policy`, `json-boundary-policy`, `public-header-probes`) | Build/dependency/schema/header boundaries and CI sharder/receipt behavior |

## NovelTea-Specific Junk Patterns

Hunt for these concrete sprawl patterns already observed in `nt`:

- **Repeated `feature-lab` cloning:** Copying and cold-compiling `tests/projects/feature-lab` in
  every Catch2 `SECTION`, mutation case, or negative-path test when `minimal-project` or
  `spatial-reference-a` has the exact same proof authority. Keep one rich `feature-lab` integration
  witness and move isolated fault/invalidation checks to minimal fixtures.
- **Multi-layer contract replays:** Verifying the exact same semantic rule across Catch2 unit
  tests, `tools/*_certify.cpp`, `tests/native_cli/*.py`, Release CLI certification, and
  `editor/scripts/certify-*.mjs` without a distinct boundary risk (relocation, daemon/worker
  isolation, IPC framing, or crash atomicity).
- **Phase-era reference fixture sprawl:** Keeping a broad procedural fixture under
  `tests/projects/*-reference` or a duplicate procedural 3D integration suite alive solely because
  an earlier phase introduced it, after `tests/assets/models.lock.json` (practical corpus) or a
  smaller focused test protects the same contract (`tests/assets/README.md`).
- **Cartesian fault × fixture-size products:** Replaying every fault mode across every fixture size
  (`1`, `101`, `501`, `feature-lab`) or repeating valid-to-valid `--no-daemon` parity calls already
  proven equal to a cold-certified baseline (`docs/build/NATIVE_TEST_CONSOLIDATION.md`).
- **Brittle source/workflow regex greps:** CMake or `tests/ci/*.mjs` regex assertions over source
  text or `.github/workflows/*.yml` when an executable test, CTest inventory, or owner-derived
  contract already proves the behavior.
- **Hand-copied "all/complete" lists:** Policy or schema gates that check a duplicated manual list
  instead of deriving their universe from the owning schema, registry, or CTest inventory—or gates
  with no negative fixture proving they actually fail when violated.
- **Historical certification ledgers treated as permanent CI mandates:** Reports in
  `docs/architecture/certifications/*.md` and `docs/runtime/certifications/*.md` are historical
  evidence; they do not require keeping superseded tests running once an equivalent surviving
  witness passes.
- **Silent `SKIP 77` or pre-warmed checkout assumptions:** Tests that silently skip on a clean
  checkout instead of self-preparing a minimal temp fixture (see `native_runtime_cache_publish` in
  `docs/build/NATIVE_TEST_CONSOLIDATION.md`).
- **Wrong Vitest environment:** Non-DOM `.test.ts` files running under `jsdom` instead of `node` in
  `editor/vite.config.ts`.

## NovelTea Retention Bar

Never delete or weaken these contracts merely for being slow, static, or verbose:

- **Public CLI & relocation contracts:** JSON envelope, exit codes, diagnostic codes with source
  positions, CLI↔daemon parity, and relocated production CLI execution.
- **Single-current-schema fail-closed rejection:** Rejection of unsupported/legacy versions and
  replaced shapes (`docs/architecture/SCHEMA_VERSION_POLICY.md`, `contracts.tsv`), plus unchanged
  `sc2:` Save Contract hash invariance.
- **Enforced architectural policy targets:** `cxx-policy`, `module-boundary-policy`,
  `json-boundary-policy`, `noveltea-schema-version-policy`, `public-header-probes`, graphics-free
  ordinary CLI link-closure, and `NOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF` release-player exclusion.
- **Failure-atomicity & isolation boundaries:** Crash interruption during staging/export, working
  vs. saved cache write-root isolation, concurrent disk-drift/mtime/same-size invalidation,
  lock ownership, and symlink containment.
- **Visual, readback, and invariance witnesses:** Native/WebGL2 pixel parity and six-axis runtime
  invariance where appearance or determinism *is* the contract. Two visual fixtures are not
  duplicates just because images look similar—verify whether their *observable contracts* overlap.
- **Tiered execution ownership:** Do not delete an expensive scale/relocation suite just to shorten
  local runs; ensure it lives in its proper tier (`quick`, `regression`, or `optimized
  certification`) per `docs/build/NATIVE_TEST_CONSOLIDATION.md`.

## Validation and Timing

Follow `docs/build/BUILD_AND_VERIFY.md` strictly:

- Reuse the worktree's standard preset build directories (`build/linux-debug`, `build/linux-release`,
  `build/web-debug`, etc.); do not create per-audit `-B` directories.
- Run CMake builds sequentially and inherit `CMAKE_BUILD_PARALLEL_LEVEL` (never override with `-j`
  or `--parallel`).
- **Catch2 executables (`noveltea_*_tests`):** `catch_discover_tests` registers individual
  `TEST_CASE` names without target prefixes. Build the target and invoke the binary directly
  (e.g., `./build/linux-debug/tests/noveltea_runtime_tests "<case-or-tag>"`, prefixed with
  `xvfb-run -a` for UI/render tests), or pass a `TEST_CASE` regex to `ctest -R`.
- **CTest-named suites (`native_authoring_*`, `native_cli_*`, readback verifiers):**
  `ctest --test-dir build/linux-debug --output-on-failure -R '<regex>' --no-tests=error`
  (with `xvfb-run -a` when display-backed).
- **Local tiers:** `./scripts/run-tests.sh --quick` or `./scripts/run-tests.sh --regression`.
- **Editor:** `pnpm -C editor run typecheck`, `pnpm -C editor run test '<file>'`, and affected
  `editor/scripts/*.test.mjs` or `noveltea:certify:*` scripts. Stop any running `test:watch`
  session before editing test batches.
- **Formatting & policy checks:** On C/C++ edits, run
  `cmake --build --preset linux-debug --target format-check` plus any affected policy target
  (`cxx-policy`, `module-boundary-policy`, `noveltea-schema-version-policy`,
  `json-boundary-policy`, `public-header-probes`). Run `git diff --check`.
- **Coverage note:** Coverage in `nt` is informational (`docs/build/COVERAGE.md`)—use it as a hole
  detector, never as proof that assertions are redundant. Confirm non-verbatim keepers with a
  deliberate production mutation instead.
- **Matched-host timing:** When consolidating expensive suites, time the exact command before and
  after on the same host with warm build/model/shader caches, and record Debug vs. Release mode
  explicitly.

## Side-Effect Wiring Cleanup

When removing, merging, or re-tiering tests or fixtures, keep repository routing consistent in the
same batch:

- CMake registrations & targets: `tests/CMakeLists.txt`, `tools/*/CMakeLists.txt`,
  `apps/benchmark/CMakeLists.txt`.
- Local/CI sharding & cost tables: `scripts/ci/linux-native-shards.py`,
  `scripts/ci/linux-native-test-costs.json`, `scripts/ci/linux-coverage-test-costs.json` (only when
  registrations or shard rules actually change).
- Editor config & scripts: `editor/vite.config.ts`, `editor/package.json`.
- Workflows: `.github/workflows/*.yml` only where a removed/renamed target or script was invoked
  directly (do not weaken unrelated CI gates).
- Consolidation & retirement ledgers: update `docs/build/NATIVE_TEST_CONSOLIDATION.md` or record a
  replacement-evidence ledger (like `docs/architecture/certifications/NATIVE_AUTHORING_RETIRED_TESTS.md`)
  when retiring a major suite or permanent reference fixture.
