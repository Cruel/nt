# NovelTea Test-Pruning Campaign

Use campaign mode to prune a whole subsystem, certification family, or cross-surface test area in
one coherent effort. The risk-budgeted Tier A / Tier B pruning bar, active 20–40% challenge rule,
and validation rules in [`../SKILL.md`](../SKILL.md) and
[`noveltea-boundaries.md`](noveltea-boundaries.md) apply to every lane. Complete each step's exit
criterion before starting the next.

Honor `AGENTS.md`'s **Subagent Policy** throughout: perform steps in the root task by default;
delegate read-only lane discovery (`nt_scout`) or independent preservation review (`nt_reviewer`)
only when permitted by the user and genuinely justified by independent scope. Never spawn subagents
when the user prohibits delegation.

## 1. Baseline

Record the pinned `HEAD` SHA, tracked line counts separated into **production**, **tests**, and
**test support/fixtures** (`git ls-files`), and matched-host pass/fail + compile/run wall times for
every in-scope test executable, CTest registration, or Vitest suite.

- Separate build, model-cache (`scripts/fetch-test-models.py`), and shader-compilation warm-up from
  test execution time, and note preset/compiler explicitly.
- Keep baseline failures and silent skips (`SKIP 77`, `.skip`) in their own list—diagnose whether
  they mask a Tier A product defect or an obsolete Tier B check.

**Done when:** Every in-scope target/file has a recorded baseline result and line-count snapshot.

## 2. Lanes and Inventory

Partition the target area into **lanes** along production owner boundaries, not file names or
language folders (e.g., validation & clean cache, semantic graph & YAML session, rendering/readback
& 3D models, audio/playback, editor workbench & IPC).

Include all six NovelTea surfaces (`noveltea-boundaries.md`) that touch each owner—Catch2 tests,
`tools/*_certify.cpp`, `tests/native_cli/*.py`, `tests/projects/*`, `editor/` Vitest &
`certify-*.mjs`, and `tests/ci/*.mjs`—so cross-layer duplication is visible inside one lane.

**Done when:** Every in-scope test file, certification target, and fixture belongs to exactly one
lane.

## 3. Read-Only Risk-Budgeted Ledger per Lane

Inspect each lane read-only (sequentially in the root task, or via independent read-only `nt_scout`
lanes if permitted). Read every assigned test in full—including Catch2 `SECTION`s, parameter tables,
fixture builders, production owners, callers, CTest/shard routing, and relevant git/certification
history.

Record every test declaration, file cluster, or certification scenario in a written **ledger** with
one mark (actively challenging the lowest-ROI 20–40% as Tier B candidates):

- `R` — **Retain (Tier A / high-ROI boundary):** name the contract and high-impact failure it
  catches.
- `F` — **Fix assertion (Tier A):** retain the contract but repair a vacuous, flaky, or
  mis-targeted check (including unskipping a valid Tier A test or fixing a `SKIP 77` prerequisite).
- `C` — **Consolidate (Tier A):** name the surviving keeper that absorbs the distinct Tier A edge
  case (a sibling table case, a shared minimal fixture, or a stronger boundary suite).
- `M` — **Move / Re-tier (Tier A):** keep the contract, move it to its canonical owner suite,
  proper execution tier (`quick` / `regression` / `optimized certification`), or Vitest `node`
  project.
- `D-dup` — **Delete duplicate (Tier A covered elsewhere):** name the stronger surviving
  owner-boundary proof.
- `D-risk` — **Delete low-ROI bloat (Tier B accepted risk):** delete outright **without** copying
  assertions into another test and **without** needing a surviving keeper or mutation proof; record
  the bloat category and a 1-line accepted-risk note.

Judge every case by its assertions and maintenance/compile rent, never by its title.

**Done when:** Every in-scope entry has a mark and a complete evidence line.

## 4. Layer & Whole-Surface Retirement Plan per Lane

Run a second read-only pass over the ledger to spot redundant **layers**, **whole files**, and
**heavy fixtures**:

- Identify multi-layer replays (e.g., identical semantics checked in Catch2, `*_certify.cpp`,
  Python CLI, and `editor/scripts/certify-*.mjs`) and pick one primary owner per contract.
- Prefer retiring entire Tier B test files, spy-heavy wrappers, redundant `*_certify.cpp` binaries,
  overlapping `certify-*.mjs` scripts, or superseded `tests/projects/*-reference` fixtures rather
  than nibbling a few lines inside them.
- Split the plan into two lists:
  1. **Autonomous cutover** (if authorized): Tier B unit/Vitest/CLI deletions (`D-risk`), Tier A
     consolidations/dedupes (`C`, `D-dup`), `jsdom` → `node` moves, and unlocked test-only
     production seams.
  2. **Maintainer-approval retirements:** permanent `tests/projects/*` fixtures, standalone
     `tools/*/*_certify.cpp` binaries, `editor/scripts/certify-*.mjs` scripts, or top-level
     CI/policy gates.

**Done when:** Every lane plan names its autonomous cuts, pending major retirements, Tier A
keepers, unlocked production seams, and routing edits.

## 5. Cutover

Edit lane by lane. Serialize edits to shared fixtures, helpers, `CMakeLists.txt`,
`scripts/ci/linux-native-shards.py`, `editor/vite.config.ts`, and `.github/workflows/*.yml` through
one writer.

- Execute Tier B `D-risk` deletions cleanly—do **not** copy-paste Tier B assertions into surviving
  tests.
- For Tier A `C` consolidations, transfer distinct edge cases into the keeper *before* deleting the
  superseded test.
- Remove unlocked test-only production exports, flags, wrappers, `data-testid` hooks, and dead
  support files in the same lane rather than preserving compatibility aliases.
- Update CMake/CTest/shard/Vitest wiring cleanly as a side-effect of the test changes.
- Verify each lane's keepers, affected builds, `format-check`, and policy targets before moving to
  the next lane.

**Done when:** Every authorized lane plan is applied and every lane's remaining tests and policy
targets pass.

## 6. Tier A Preservation Review

Review **Tier A** deletions (`D-dup`) and consolidations (`C`) against their keepers per boundary
group (in the root task by default, or via independent `nt_reviewer` when permitted and justified).
Look specifically for:

- Tier A contracts that accidentally lost their only independent assertion (especially under
  coverage overlap).
- Transferred or rewritten Tier A assertions that cannot actually fail.
- Broken negative controls or weakened schema/save/numerical/diagnostic contracts.

For every non-verbatim **Tier A** keeper and every restored Tier A contract, make one deliberate
**mutation** of the production owner, confirm the keeper turns red, and restore the production
source byte for byte. *(Do not run mutation proofs for Tier B `D-risk` accepted-risk deletions.)*

**Done when:** Every unintended Tier A gap is restored or refuted with source evidence, and every
non-verbatim Tier A keeper has a verified caught mutation.

## 7. Product Defects

A baseline failure or unskipped Tier A test that fails in a keeper is a product defect, not cleanup
noise:

- Fix in-scope owner defects in a separate commit with a failing control (pre-fix) and passing
  candidate (post-fix) on the same harness.
- Record unrelated product discrepancies as explicit follow-up issues instead of burying them in
  the pruning diff.

**Done when:** Every repaired defect has failing-control and passing-candidate proof, and unrelated
defects are logged.

## 8. Reconcile and Hand Off

Run final verification on the complete campaign head: affected builds (sequentially, inheriting
`CMAKE_BUILD_PARALLEL_LEVEL`), owner/tier test runs (`./scripts/run-tests.sh --quick` or targeted
regression/Editor runs), `format-check`, affected policy targets (`cxx-policy`,
`module-boundary-policy`, `noveltea-schema-version-policy`, `json-boundary-policy`,
`public-header-probes`), and `git diff --check`. Measure matched-host after-timings on the same
suites baselined in Step 1.

Record durable anti-regrowth rules where warranted in the owning guide (e.g.,
`docs/build/NATIVE_TEST_CONSOLIDATION.md`, `docs/editor/OVERVIEW.md`). Post the full retirement
ledger on the owning GitHub issue, never in new files under `docs/`.

Hand off with the [`../SKILL.md`](../SKILL.md) report plus:

- Baseline vs. final test, support/fixture, and production line counts (`git diff --numstat`).
- Matched-host before/after compile and execution wall times plus file/case counts.
- Separate tables for **Tier B accepted-risk deletions** (category + 1-line rationale) and **Tier A
  consolidations/dedupes** (surviving keeper + mutation proof).
- Pending maintainer-approval retirements (`tests/projects/*`, `*_certify.cpp`, `certify-*.mjs`,
  policy gates).
- Product defects fixed (with control/candidate proof) or filed as follow-ups.
