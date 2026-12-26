---
name: noveltea-test-audit
description: Gate new or changed tests at write time and run risk-budgeted test pruning audits and campaigns across NovelTea's C++, CLI, fixture, and Editor suites to eliminate low-ROI TDD bloat and slow-down drag.
argument-hint: "Optional mode (gate | audit | campaign) and scope or path"
disable-model-invocation: true
---

# NovelTea Test Audit

Read `docs/agents/development.md` (verification boundaries and meaningful-test policy) and
[`references/noveltea-boundaries.md`](references/noveltea-boundaries.md) (NovelTea's six
test/certification surfaces, Tier A vs. Tier B classification, junk patterns, and validation
commands) before judging or editing tests.

## Core Philosophy: Risk-Budgeted Pruning (Not Lossless Dedupe)

NovelTea is a rapidly evolving pre-release engine. Test compile time, CI runner minutes, and
refactor drag are real engineering costs. Optimize for **maximum fault-detection value per line of
test and compile minute**—NOT 100% preservation of every historical TDD assertion.

Do **not** fold low-value tests verbatim into another `TEST_CASE` just to keep assertion counts
constant. Deleting genuinely low-ROI tests outright (with a brief accepted-risk note) is the point.

## Modes

| Mode | When to use | Default authority |
| --- | --- | --- |
| **Gate** (`gate`) | Reviewing or writing tests for a diff, ticket, or PR | Reject or collapse low-value / overly granular additions before they land |
| **Audit** (`audit`, default) | Sweeping a directory, subsystem, or certification family | Read-only discovery first unless the user or owning ticket grants upfront edit authority for Tier B cuts (always pause before retiring permanent fixtures, `*_certify` targets, or policy gates) |
| **Campaign** (`campaign`) | Pruning a whole subsystem, certification group, or cross-surface suite | Read [`references/campaign.md`](references/campaign.md) first; execute step by step |

## Tier A vs. Tier B Classification

Classify every audited test, `SECTION`, or certification scenario into **Tier A** or **Tier B**
before deciding what to keep, consolidate, or delete.

### Tier A — Hard Contracts (Keep or Prove Replacement)

High-blast-radius, stable contracts where silent regression is costly:

- Public CLI, IPC, and file-format contracts (JSON envelope, exit codes, diagnostic codes/positions,
  relocated binary execution, daemon/worker parity).
- Single-current-schema fail-closed rejection (`docs/architecture/SCHEMA_VERSION_POLICY.md`,
  `contracts.tsv`), `sc2:` Save Contract hash invariance, and save/load round-trips.
- Determinism, rollback, clock-domain, and six-axis invariance guarantees.
- Crash atomicity, working vs. saved cache isolation, lock ownership, and path/symlink containment.
- Visual readback, WebGL2/native parity, and resource-budget/limit failure boundaries.
- Enforced architectural policy gates (`cxx-policy`, `module-boundary-policy`,
  `json-boundary-policy`, `noveltea-schema-version-policy`, `public-header-probes`, graphics-free
  CLI link-closure, `NOVELTEA_ENABLE_EDITOR_VIEWPORT=OFF`).

**Tier A rule:** Never delete a Tier A contract without a named surviving owner-boundary keeper.
Unless the keeper already carries the removed assertions verbatim, prove it with a deliberate
**mutation** of the production owner that turns the keeper red, then revert byte for byte.

### Tier B — Low-ROI, Volatile, or TDD Bloat (Delete Directly With Accepted-Risk Note)

Tests whose maintenance, compile, or refactor cost outweighs the pre-release risk they guard:

- **TDD stepping-stone micro-tests:** Small unit checks written during red-green-refactor (struct
  defaults, trivial getters/enums, per-flag boilerplate, exhaustive single-field validation
  permutations) where a coarse happy-path + representative failure boundary test gives adequate
  pre-release confidence.
- **Volatile UI / mock-echo / spy-chain tests:** React/Editor tests asserting internal hook calls,
  prop-plumbing spies (`toHaveBeenCalled*`), CSS/DOM implementation details, mock-implemented
  behavior, or repeated full-editor shell mounts (`<StageEditor>`, `<SceneEditor>`, etc.) checking
  single minor field tweaks.
- **Multi-layer contract replays:** Re-checking the same schema, validation, or projection rule
  across Catch2, `tools/*_certify.cpp`, `tests/native_cli/*.py`, Editor Vitest, and
  `editor/scripts/certify-*.mjs` without a distinct boundary risk (process isolation, relocation,
  IPC framing, crash atomicity, or WebGL2 parity).
- **Heavy boilerplate & Cartesian sprawl:** Repeated `tests/projects/feature-lab` clones per
  `SECTION`/case, Cartesian `fault × fixture-size` matrices, redundant valid-to-valid
  `--no-daemon` replays, and one-`TEST_CASE`-per-ticket copies duplicating setup.
- **Incidental historical bug-fix tests:** Permanent tests left behind from one-off coding-time
  mistakes, missed prop/field wiring, review-round nits, or transient UI glitches on volatile
  surfaces. Coming from a past bug-fix commit does **not** make a test Tier A; keep a historical
  regression test only if the failure mode is silent, high-blast-radius, or structurally likely to
  recur.
- **Tautologies, brittle greps & test-only seams:** Assertion-free probes, self-comparisons,
  copied inventories, source/workflow-YAML regex greps duplicating executable checks, negative
  controls passing for an unrelated earlier guard, and tests whose sole purpose is keeping a
  test-only export, flag, wrapper, or dead production path alive.

**Tier B rule:** Delete Tier B tests **directly**—do **not** copy-paste their assertions into a
surviving test, and do **not** require a surviving keeper or mutation proof. Record a concise
**1-line accepted-risk note** explaining what low-probability or low-blast-radius check is dropped
and why its maintenance/compile cost is not justified.

## Active Pruning Bar (Anti-Timidity Rule)

Open-ended audits stall when agents rationalize keeping ~99% of every file because each test sounds
plausible in isolation. Counter that bias directly:

- **Actively challenge the lowest-ROI 20–40%** of test declarations/LOC in every audited lane
  (higher in spy-heavy Editor suites and multi-layer certification overlays).
- **Do not treat a <2% trim via verbatim folding as a completed audit** unless you explicitly
  document why the remaining suite is overwhelmingly Tier A contracts (for example, a small pure
  math or security-boundary file).
- **Prefer whole-file and whole-suite retirements** where an entire test file, helper harness,
  `*_certify.cpp` binary, or `certify-*.mjs` script is a Tier B replay or spy-heavy wrapper—rather
  than trimming 5 lines inside a 600-line file.
- **Retain only what earns its compile/maintenance rent.** When a volatile UI or helper test is
  borderline Tier B, bias toward deleting it with an accepted-risk note rather than preserving it
  "just in case."

## Authoring Gate (`gate` mode)

Before adding or keeping a new test or certification suite in a PR/ticket, answer four questions:

1. **Tier & risk:** Does it guard a Tier A contract or a high-impact regression? Reject fine-grained
   TDD stepping-stone tests and volatile internal wiring checks.
2. **Coarse boundary:** Is it at the lowest sufficient public boundary using table-driven or shared
   fixtures—rather than adding a new file, binary, fixture project, or full-shell UI mount per
   flag?
3. **Unique owner:** Does another layer already own this contract? Never replay the same rule
   across C++, CLI, and Editor without a distinct boundary risk.
4. **Seam cost & proportionality:** Does it force a test-only production export, flag, or wrapper,
   or add more test code than the change's risk justifies? If yes, move to a real boundary or trim.

Permanent bug-regression tests are reserved for silent, high-blast-radius, or structurally
recurring bugs (failing pre-fix and passing post-fix); reject permanent tests for incidental
coding-time wiring mistakes or one-off review nits. If a behavior-preserving refactor breaks a
Tier B test, delete or move it to the real boundary rather than preserving old internals.

## Misplaced, Skipped, and Major Retirements

- **Misplaced:** A Tier A test living in the wrong suite moves to its canonical owner suite instead
  of being deleted. (A misplaced Tier B test is simply deleted.)
- **Skipped:** Diagnose `.skip`, `xit`, or `SKIP 77` before deleting on sight—if it hides a broken
  Tier A contract or product defect, surface or fix it; if it is an obsolete Tier B check, delete
  it. Conditional skips for genuine platform/tool availability are not findings.
- **Major-retirement approval gate:** Even when upfront edit authority is granted for Tier B unit
  tests, **pause and post the candidate ledger for maintainer approval before** deleting any
  permanent authored fixture under `tests/projects/*`, retiring a standalone `tools/*/*_certify.cpp`
  binary or `editor/scripts/certify-*.mjs` script, or removing a top-level CI/policy gate.
- **Coverage equality is not assertion equality:** Never judge Tier A redundancy by line-coverage
  overlap alone.

## Candidate Evidence & Edit Shape

Record concise evidence per candidate before editing:

- **For Tier A consolidations / duplicate deletions (`C`, `D-dup`):** location, contract protected,
  surviving owner-boundary keeper, mutation proof (if assertions are not verbatim), unlocked
  test-only seams, and focused validation command.
- **For Tier B risk-budgeted deletions (`D-risk`):** location, bloat category (TDD stepping stone,
  spy chain / full-shell UI mount, multi-layer replay, Cartesian/boilerplate, dead seam), **1-line
  accepted-risk note**, and any unlocked test-only seams/helpers deleted with it.

Edit in coherent owner-boundary batches:

- Delete unlocked test-only production exports, flags, wrappers, `data-testid` hooks, and orphaned
  helpers in the same batch rather than leaving compatibility aliases.
- Update CTest registrations, `scripts/ci/linux-native-shards.py`,
  `scripts/ci/linux-{native,coverage}-test-costs.json`, `editor/vite.config.ts`, or
  `editor/package.json` cleanly as a side-effect of the test changes.
- Follow `docs/build/BUILD_AND_VERIFY.md` strictly: reuse standard preset build directories, run
  CMake builds sequentially, inherit `CMAKE_BUILD_PARALLEL_LEVEL`, run `format-check` on C/C++
  edits, and run affected owner tests plus policy targets (see
  [`references/noveltea-boundaries.md`](references/noveltea-boundaries.md#validation-and-timing)).
- Commit, push, or open a PR only when authorized by the user.

## Handoff Report

Post the retirement ledger on the owning GitHub issue, never in new files under `docs/`:

- **Tier B accepted-risk deletions:** grouped by category with 1-line accepted-risk notes and
  removed test/file counts.
- **Tier A consolidations / duplicate deletions:** surviving keeper per contract and mutation
  proofs run.
- **Pending major retirements (if any):** permanent `tests/projects/*` fixtures, `*_certify.cpp`
  binaries, `certify-*.mjs` scripts, or policy gates awaiting maintainer approval.
- **Diff & timing impact:** separate production, test, and test-support `git diff --numstat`,
  before/after test case & file counts, and matched-host compile/run timings.
- **Retained clusters & anti-regrowth:** brief rationale for large retained Tier A suites and any
  durable ownership rule added to the owning guide.

## Provenance

Originally adapted from OpenClaw's `test-audit` skill and NVIDIA Isaac Lab's
`isaaclab-auditing-tests` adaptation (MIT licensed; see [`LICENSE-openclaw.txt`](LICENSE-openclaw.txt)),
extended with risk-budgeted Tier A / Tier B pruning for NovelTea's pre-release pace.
