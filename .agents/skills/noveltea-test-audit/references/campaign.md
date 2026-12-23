# NovelTea Test-Pruning Campaign

Use campaign mode to prune a whole subsystem, certification family, or cross-surface test area in
one coherent effort. The value bar, retention bar, candidate evidence, and validation rules in
[`../SKILL.md`](../SKILL.md) and [`noveltea-boundaries.md`](noveltea-boundaries.md) apply to every
lane. Complete each step's exit criterion before starting the next.

Honor `AGENTS.md`'s **Subagent Policy** throughout: perform steps in the root task by default;
delegate read-only lane discovery (`nt_scout`) or independent preservation review (`nt_reviewer`)
only when permitted by the user and genuinely justified by independent scope. Never spawn subagents
when the user prohibits delegation.

## 1. Baseline

Record the pinned `HEAD` SHA, tracked line counts separated into **production**, **tests**, and
**test support/fixtures** (`git ls-files`), and matched-host pass/fail + wall times for every
in-scope test executable, CTest registration, or Vitest suite.

- Separate build, model-cache (`scripts/fetch-test-models.py`), and shader-compilation warm-up from
  test execution time, and note Debug vs. Release mode explicitly.
- Keep baseline failures and silent skips (`SKIP 77`, `.skip`) in their own list—they may be real
  product bugs or broken prerequisites, not disposable tests.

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

## 3. Read-Only Ledger per Lane

Inspect each lane read-only (sequentially in the root task, or via independent read-only `nt_scout`
lanes if permitted). Read every assigned test in full—including Catch2 `SECTION`s, parameter tables,
fixture builders, production owners, callers, CTest/shard routing, and relevant git/certification
history.

Record every test declaration or certification scenario in a written **ledger** with one mark (mark
individual `SECTION`s or table rows separately when they differ):

- `R` — **Retain:** name the contract and credible failure it catches.
- `F` — **Fix assertion:** retain the contract but repair a vacuous, flaky, or mis-targeted check
  (including unskipping a valid test or fixing a `SKIP 77` prerequisite).
- `C` — **Consolidate:** name the surviving keeper that absorbs the assertion first (a sibling
  table case, a shared minimal fixture, or a stronger boundary suite).
- `M` — **Move / Re-tier:** keep the contract, move it to its canonical owner suite or proper
  execution tier (`quick` / `regression` / `optimized certification`).
- `D` — **Delete:** name the stronger surviving proof, or explain why no independent contract
  exists.

Judge every case by its assertions, never by its title.

**Done when:** Every in-scope entry has a mark and a complete evidence line.

## 4. Layer & Fixture Plan per Lane

Run a second read-only pass over the ledger to spot redundant **layers** and **heavy fixtures**:

- Identify multi-layer replays (e.g., identical semantics checked in Catch2, `*_certify.cpp`,
  Python CLI, and `editor/scripts/certify-*.mjs`) and pick one primary owner per contract.
- Identify repeated `tests/projects/feature-lab` copies or phase-era `tests/projects/*-reference`
  fixtures that can collapse onto minimal fixtures or `tests/assets/models.lock.json`.
- List retired files/targets/fixtures, surviving keeper per contract, assertions to transfer into
  keepers, unlocked test-only production seams, and CMake/shard/workflow wiring updates.

Present the lane plan for confirmation before destructive edits unless the user already authorized
full campaign cutover.

**Done when:** Every lane plan names its retired tests/fixtures, keeper per contract, transferred
assertions, unlocked production seams, and routing edits.

## 5. Cutover

Edit lane by lane. Serialize edits to shared fixtures, helpers, `CMakeLists.txt`,
`scripts/ci/linux-native-shards.py`, and `.github/workflows/*.yml` through one writer.

- Transfer distinct assertions into keepers *before* deleting superseded tests.
- Remove unlocked test-only production exports, flags, wrappers, and dead support files in the same
  lane rather than preserving compatibility aliases.
- Update CTest/shard/workflow wiring cleanly as a side-effect of the test changes.
- Verify each lane's keepers, affected builds, `format-check`, and policy targets before moving to
  the next lane.

**Done when:** Every lane plan is applied and every lane's keepers and policy targets pass.

## 6. Preservation Review

Review deletions against keepers per boundary group (in the root task by default, or via
independent `nt_reviewer` when permitted and justified). Look specifically for:

- Contracts that lost their only independent assertion (especially under coverage overlap).
- Transferred or rewritten assertions that cannot actually fail.
- Broken negative controls or weakened numerical/diagnostic tolerances.

For every non-verbatim keeper and every restored contract, make one deliberate **mutation** of the
production owner, confirm the keeper turns red, and restore the production source byte for byte.

**Done when:** Every reported gap is restored or refuted with source evidence, and every non-verbatim
or restored keeper has a verified caught mutation.

## 7. Product Defects

A baseline failure or unskipped test that fails in a keeper is a product defect, not cleanup noise:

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

Record durable anti-regrowth rules where warranted, in the guide or reference that owns them (e.g.,
`docs/build/NATIVE_TEST_CONSOLIDATION.md`). Post retirement evidence and results on the owning
GitHub issue, not in files under `docs/`.

Hand off with the [`../SKILL.md`](../SKILL.md) report plus:

- Baseline vs. final test, support/fixture, and production line counts (`git diff --numstat`).
- Matched-host before/after wall times and registration counts.
- Lanes, retired layers/fixtures, and surviving keepers.
- Preservation gaps found and mutation proofs performed.
- Product defects fixed (with control/candidate proof) or filed as follow-ups.
