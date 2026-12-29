# NovelTea Test & Certification Boundaries

Use this reference alongside `docs/agents/development.md`, `docs/build/BUILD_AND_VERIFY.md`,
`docs/build/NATIVE_TEST_CONSOLIDATION.md`, `docs/build/COVERAGE.md`, and `tests/assets/README.md`.

## NovelTea's Six Test and Certification Surfaces

Audits must look *across* all six surfaces owned by a subsystem—most test sprawl in `nt` comes from
replaying the same contract at multiple layers and accumulating TDD micro-tests across rapid
feature iterations.

| Surface | Locations | Typical Role & Main Bloat Risk |
| --- | --- | --- |
| **1. C++ Catch2 suites** | `tests/*/*_tests.cpp` (`noveltea_*_tests`) | Domain, codec, runtime, UI, render, text, and host contracts. *Bloat risk:* TDD stepping-stone cases, one-case-per-flag boilerplate, repeated giant fixture setup. |
| **2. Standalone C++ certify & benchmark targets** | `tools/project_authoring/*_certify.cpp`, `tools/editor_tool/*_certify.cpp`, `apps/benchmark/CMakeLists.txt` | Authoring/session/graph/CLI authority proofs and perf/GPU smokes. *Bloat risk:* replaying rules already proven by `tests/tooling/` and `tests/native_cli/`. |
| **3. Python CLI & certification harnesses** | `tests/native_cli/*.py` (incl. `practical_model_reference*.py`) | Real-process CLI JSON/exit/diagnostic contracts, cache/daemon lifecycle, relocation, scale probes, cross-target readback. *Bloat risk:* Cartesian fault × size matrices, `feature-lab` re-cloning, redundant `--no-daemon` replays. |
| **4. Permanent authored fixtures & model corpus** | `tests/projects/*` (`feature-lab`, `spatial-reference-a..g`, `model-reference`, `lighting-reference`, `animated-model-reference`, `humanoid-character-reference`, `compositing-deformation-reference`, `illustrated-alley-reference`), `tests/assets/models.lock.json` | End-to-end authored/runtime witnesses and pinned practical GLB/VRM/VRMA corpus. *Bloat risk:* phase-era procedural fixtures superseded by practical models or narrower witnesses (`tests/assets/README.md`). |
| **5. Electron Editor suites & scripts** | `editor/src/renderer/test/*.test.ts(x)` (`node` vs. `jsdom` split in `editor/vite.config.ts`), `editor/scripts/certify-*.mjs`, `editor/scripts/*.test.mjs` | Schema/projection parity, IPC/workbench behavior, production closure, Editor↔CLI integration. *Bloat risk:* spy-heavy React tests (`toHaveBeenCalled*`), repeated full-shell editor mounts per field, C++ schema validation replays, non-DOM `.test.ts` running in `jsdom`, overlapping `certify-*.mjs` scripts. |
| **6. CI & policy gates** | `tests/ci/*.mjs`, `tests/cmake/*.cmake`, `CMakeLists.txt` (`cxx-policy`, `module-boundary-policy`, `noveltea-schema-version-policy`, `json-boundary-policy`, `public-header-probes`) | Build/dependency/schema/header boundaries and CI sharder/receipt behavior. *Bloat risk:* brittle source/workflow-YAML regex greps and hand-copied lists duplicating executable checks. |

## Tier A (Hard Keep) vs. Tier B (Direct-Delete Candidates) in NovelTea

### Tier A — Always Protect (Keep or Prove Surviving Keeper via Mutation)

- **Public CLI & relocation contracts:** JSON envelope, exit codes, diagnostic codes with source
  positions, CLI↔daemon parity, and relocated production CLI execution.
- **Single-current-schema fail-closed rejection:** Rejection of unsupported/legacy versions and
  replaced shapes (`docs/architecture/SCHEMA_VERSION_POLICY.md`, `contracts.tsv`), unchanged `sc2:`
  Save Contract hash invariance, and save/load round-trips.
- **Enforced architectural policy targets:** `cxx-policy`, `module-boundary-policy`,
  `json-boundary-policy`, `noveltea-schema-version-policy`, `public-header-probes`, graphics-free
  ordinary CLI link-closure, and `NOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF` release-player exclusion.
- **Failure-atomicity & isolation boundaries:** Crash interruption during staging/export, working
  vs. saved cache write-root isolation, concurrent disk-drift/mtime/same-size invalidation, lock
  ownership, and path/symlink containment.
- **Visual, readback, and determinism witnesses:** Native/WebGL2 pixel parity, six-axis runtime
  invariance, and resource-budget ceilings where appearance, determinism, or GPU safety *is* the
  contract.
- **Tiered execution ownership:** Keep valid expensive scale/relocation suites in their proper tier
  (`quick`, `regression`, or `optimized certification`) per
  `docs/build/NATIVE_TEST_CONSOLIDATION.md`.

### Tier B — Hunt Aggressively and Delete With 1-Line Accepted-Risk Notes

Do **not** preserve these by copy-pasting their assertions into surviving tests:

- **TDD stepping-stone micro-tests:** Per-default, per-getter, per-enum, or per-flag tests left
  over from red-green-refactor once a coarser happy-path + representative-failure boundary test
  exists. Collapse or delete exhaustive single-field permutations that don't protect a security,
  schema-version, or save-corruption boundary.
- **Spy-heavy & full-shell Editor React tests:** Tests built around `toHaveBeenCalled*` chains,
  internal hook/prop assertions, CSS/DOM markup trivia, or mounting a giant shell (`<StageEditor>`,
  `<SceneEditor>`, `<DialogueEditor>`, etc.) just to verify a single input control or prop toggle.
  Keep concise end-to-end user-flow / CommandBus / Undo-Redo / IPC witnesses and delete the noisy
  middle layer.
- **Cross-layer schema/validation replays:** Editor Vitest or `certify-*.mjs` or `*_certify.cpp`
  or `tests/native_cli/*.py` re-testing the exact same authoring rule already enforced by a primary
  owner without an independent boundary risk (relocation, IPC framing, sparse-YAML projection, or
  crash atomicity). Where an entire `*_certify.cpp` binary or `certify-*.mjs` script is a replay,
  propose retiring the whole binary/script for maintainer approval rather than trimming 5 lines.
- **Repeated `feature-lab` cloning:** Copying and cold-compiling `tests/projects/feature-lab` per
  `SECTION`, mutation, or negative case when a minimal fixture has the same proof authority.
- **Phase-era reference fixture sprawl:** Broad procedural `tests/projects/*-reference` projects
  superseded by `tests/assets/models.lock.json` or smaller focused tests (pause for approval before
  retiring permanent fixtures under `tests/projects/*`).
- **Cartesian fault × fixture-size products:** Replaying every fault mode across every fixture size
  (`1`, `101`, `501`, `feature-lab`) or repeating valid-to-valid `--no-daemon` parity calls already
  proven equal to a cold-certified baseline.
- **Brittle source/workflow regex greps & hand-copied inventories:** CMake or `tests/ci/*.mjs`
  regex checks over source text or `.github/workflows/*.yml`, or manual "all/complete" lists that
  duplicate an owning schema/registry/CTest inventory.
- **Historical one-off bug-fix tests on volatile code:** Tests retained solely because a past
  commit fixed an incidental wiring bug, typo, review finding, or UI glitch. Unless the bug class
  is silent, high-blast-radius, or structurally likely to recur (Tier A), delete it with a 1-line
  accepted-risk note rather than treating git history as a retention mandate.
- **Historical certification ledgers treated as permanent CI mandates:** Finished certification
  reports in `docs/archive/` or GitHub issues are historical evidence, never a mandate to keep
  superseded tests alive.
- **Wrong Vitest environment:** Non-DOM `.test.ts` files running under `jsdom` instead of `node` in
  `editor/vite.config.ts`.
- **Silent `SKIP 77` / `.skip`:** Diagnose first—fix if Tier A, delete if obsolete Tier B.

## Validation and Timing

Follow `docs/build/BUILD_AND_VERIFY.md` strictly:

- Reuse the worktree's standard preset build directories (`build/linux-clang-debug`,
  `build/linux-debug`, `build/linux-release`, `build/web-debug`, etc.); do not create per-audit
  `-B` directories.
- Run CMake builds sequentially and inherit `CMAKE_BUILD_PARALLEL_LEVEL` (never override with `-j`
  or `--parallel`).
- **Catch2 executables (`noveltea_*_tests`):** `catch_discover_tests` registers individual
  `TEST_CASE` names without target prefixes. Build the target and invoke the binary directly
  (e.g., `./build/linux-clang-debug/tests/noveltea_runtime_tests "<case-or-tag>"`, prefixed with
  `xvfb-run -a` for UI/render tests), or pass a `TEST_CASE` regex to `ctest -R`.
- **CTest-named suites (`native_authoring_*`, `native_cli_*`, readback verifiers):**
  `ctest --test-dir build/linux-clang-debug --output-on-failure -R '<regex>' --no-tests=error`
  (with `xvfb-run -a` when display-backed).
- **Local tiers:** `./scripts/run-tests.sh --quick` or `./scripts/run-tests.sh --regression`.
- **Editor:** `pnpm -C editor run typecheck`, `pnpm -C editor run check`,
  `pnpm -C editor run test '<file>'`, and affected `node --test editor/scripts/*.test.mjs`. Stop
  any running `test:watch` session before editing test batches.
- **Formatting & policy checks:** On C/C++ edits, run
  `cmake --build --preset linux-clang-debug --target format-check` plus any affected policy target
  (`cxx-policy`, `module-boundary-policy`, `noveltea-schema-version-policy`,
  `json-boundary-policy`, `public-header-probes`). Run `git diff --check`.
- **Coverage note:** Coverage in `nt` is informational (`docs/build/COVERAGE.md`)—use it as a hole
  detector, never as proof that Tier A assertions are redundant. Confirm non-verbatim Tier A
  keepers with a deliberate production mutation; do not waste mutation runs on Tier B accepted-risk
  deletions.
- **Matched-host timing:** Time the exact compile (`CCACHE_DISABLE=1`) or test command before and
  after on the same host with warm build/model/shader caches, and record preset/compiler
  explicitly.

## Side-Effect Wiring Cleanup

When removing, merging, or re-tiering tests or fixtures, keep repository routing consistent in the
same batch:

- CMake registrations & targets: `tests/CMakeLists.txt`, `tools/*/CMakeLists.txt`,
  `apps/benchmark/CMakeLists.txt`.
- Local/CI sharding & cost tables: `scripts/ci/linux-native-shards.py`,
  `scripts/ci/linux-native-test-costs.json`, `scripts/ci/linux-coverage-test-costs.json` (only when
  registrations or shard rules actually change).
- Editor config, control coverage & scripts: `editor/vite.config.ts`, `editor/package.json`,
  `editor/scripts/editor-control-coverage.json` (when removing unlocked test-only UI hooks).
- Workflows: `.github/workflows/*.yml` only where a removed/renamed target or script was invoked
  directly (do not weaken unrelated CI gates).
- Consolidation & retirement ledgers: update ownership rules in
  `docs/build/NATIVE_TEST_CONSOLIDATION.md` only when test tiers or durable rules change; post the
  full retirement ledger on the owning GitHub issue.
