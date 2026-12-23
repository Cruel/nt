---
name: noveltea-test-audit
description: Gate new or changed tests at write time, audit existing unit tests and certification suites for redundant or implementation-coupled coverage, and run whole-subsystem test-pruning campaigns across NovelTea's C++, CLI, fixture, and Editor suites.
argument-hint: "Optional mode (gate | audit | campaign) and scope or path"
disable-model-invocation: true
---

# NovelTea Test Audit

Read `docs/agents/development.md` (verification boundaries and meaningful-test policy) and
[`references/noveltea-boundaries.md`](references/noveltea-boundaries.md) (NovelTea's six
test/certification surfaces, repo-specific junk patterns, retention bar, and validation commands)
before judging or editing tests.

## Modes

All three modes enforce one shared value bar: optimize for fault-detection confidence and low
maintenance cost, not raw deletion count.

| Mode | When to use | Default authority |
| --- | --- | --- |
| **Gate** (`gate`) | Reviewing or writing tests for a diff, ticket, or PR | Reject or rewrite low-value additions before they land |
| **Audit** (`audit`, default) | Sweeping a directory, subsystem, or certification family | Read-only discovery and candidate evidence table first; edit only after user confirmation (or when invoked explicitly with edit authority) |
| **Campaign** (`campaign`) | Pruning a whole subsystem, certification group, or cross-surface suite | Read [`references/campaign.md`](references/campaign.md) first; execute step by step |

## Authoring Gate

Before adding or keeping a new test or certification suite, answer four questions. A missing answer
means do not add it yet:

1. **Contract:** What externally observable behavior, invariant, failure mode, or independent
   contract does it protect?
2. **Regression:** What credible regression makes it fail?
3. **Unique owner:** Why does existing coverage not already catch that failure? Each contract has
   one primary owner at the lowest sufficient boundary (`docs/agents/development.md`); another
   layer needs its own distinct boundary risk (e.g., process isolation, relocation, IPC transport,
   or cross-target parity). Extend an existing test, parametrized case, or shared fixture before
   creating a new file, binary, or fixture project.
4. **Seam cost:** Does it require a production export, flag, wrapper, or injection hook that no
   production caller needs? If yes, move the test to the real boundary instead.

Check the test against the junk patterns below and in
[`references/noveltea-boundaries.md`](references/noveltea-boundaries.md). Bug regression tests
must fail pre-fix for the intended reason and pass after repair; report unavailable baseline proof
explicitly. If a behavior-preserving refactor breaks a test, confirm whether the contract changed
first—if not, rewrite the test at the owning boundary rather than preserving old internals.

## Junk Patterns

Reject new matches unless the retention bar names an independent contract; hunt for existing
matches during audits:

- Assertion-free coverage probes, or "does not throw" checks on paths that cannot throw.
- Self-comparisons, identity copiers, or expected values computed by the helper under test.
- Copied inventories, manifests, or export lists; exact source, import, or workflow-YAML greps
  that break on identifier/layout refactors while missing real behavior changes.
- Private predicate or call-shape tests (`toHaveBeenCalledWith` on internals) duplicating stronger
  boundary proof.
- Duplicate invocations of one contract across layers, or repeated heavy fixture builds checking
  overlapping properties.
- Tests whose sole purpose is keeping a test-only export, flag, wrapper, or dead production path
  alive.
- Mocks that implement the asserted behavior, or fixtures that supply the ordering/receipt/state
  the production owner should produce.
- Capability or config checks that restate declared flags instead of exercising what they promise.
- Negative controls that pass for an unrelated reason (e.g., an earlier guard).
- Test names that promise more than the assertions actually check—always judge by assertions.

See [`references/noveltea-boundaries.md`](references/noveltea-boundaries.md#noveltea-specific-junk-patterns)
for NovelTea-specific accumulation patterns (`feature-lab` re-copying, Cartesian matrices,
phase-era fixtures, and multi-layer certification replays).

## Misplaced and Skipped Tests

Neither is a deletion candidate on that fact alone:

- **Misplaced:** A test living in one suite that only exercises another owner's contract. Move it
  to the canonical owner's suite (or appropriate tier) instead of deleting its coverage.
- **Skipped:** A disabled or silently skipping test (`.skip`, `xit`, `SKIP 77`, or unfulfilled
  prerequisite). Unskip or diagnose it first; never delete on sight. If it passes, keep it enabled
  and evaluate it normally; if it fails, treat it as a possible product bug under the retention
  bar. Conditional skips for genuine platform/tool availability are not findings.

## Retention Bar

Keep a test when it independently enforces a public API, CLI/IPC protocol, schema/save contract,
security/containment, platform/cross-target parity, determinism, visual/readback, packaging, or
architectural boundary contract. Also keep:

- Observable call ordering, diagnostic codes, and source positions where user-facing.
- Regressions with a credible failure mode.
- Source inspection only when it is the cheapest independent guard of a user-facing key, byte, or
  path and survives identifier-only refactors.
- Baseline failures: treat as potential product bugs—reproduce and fix at the owner rather than
  deleting the test.

**Load-bearing rules:**
- Slow or static is never a deletion reason by itself; move expensive valid suites to the right
  tier (`quick` / `regression` / `optimized certification`) rather than deleting unique contracts.
- **Coverage equality is not assertion equality.** Two tests hitting the same lines can verify
  different oracles or edge cases; never delete solely on line/branch coverage overlap.

See [`references/noveltea-boundaries.md`](references/noveltea-boundaries.md#noveltea-retention-bar)
for NovelTea's mandatory protected contracts.

## Discovery and Candidate Evidence

Keep discovery read-only and report findings before editing (unless the user explicitly grants
edit authority upfront). Before judging any candidate, read the full test (including tables,
`SECTION`s, and fixture helpers), its production owner, callers, overlapping suites across all
relevant NovelTea surfaces, CTest/CI routing, and git/doc history.

Record every field below for each candidate before editing. A missing field means the candidate is
not ready:

1. **Test name & location** (file, symbol/`TEST_CASE`/registration name).
2. **Detectable failure** (exact behavior or fault it can actually catch).
3. **Non-test callers** of the covered production or test-support seam.
4. **Surviving owner-boundary proof** (name the exact keeper test, or explain why no contract
   exists). Unless the keeper carries the removed assertions verbatim, prove it with a deliberate
   **mutation** of the production owner that turns the keeper red, then revert the mutation byte
   for byte.
5. **History & rationale** (why the test or certification suite was introduced).
6. **Unlocked deletions** (test-only production seams, helper files, obsolete fixtures, CTest
   targets, or stale CI/shard wiring).
7. **Risk & focused validation command** (plus matched-host timing command when runtime cost is a
   goal).

Prefer a small, high-confidence owner batch over a large speculative inventory. Never turn
uncertainty into a deletion.

## Edit Shape, Validation, and Handoff

Edit in coherent owner-boundary batches:

- Merge distinct edge cases into the keeper that already builds the fixture; delete unlocked
  test-only production seams, dead wrappers, and orphaned helpers in the same batch rather than
  leaving compatibility aliases.
- Update CTest registrations, `scripts/ci/linux-native-shards.py`, `editor/vite.config.ts`, or
  workflow references only as a clean side-effect of the test/suite changes—never weaken required
  policy gates or acceptance thresholds.
- Follow `docs/build/BUILD_AND_VERIFY.md` strictly: reuse standard preset build directories, run
  CMake builds sequentially, inherit `CMAKE_BUILD_PARALLEL_LEVEL`, run `format-check` on C/C++
  edits, and run affected owner/sibling tests plus policy targets (see
  [`references/noveltea-boundaries.md`](references/noveltea-boundaries.md#validation-and-timing)).
- Commit, push, or open a PR only when authorized by the user.

Report in handoff:

- Removed/consolidated categories, root causes of accumulation, and the surviving keeper per
  contract (noting mutation proofs run).
- Retained false positives and why each stays.
- Production and test-support simplifications separately from test line counts (`git diff --numstat`).
- Focused verification run, results, and matched-host before/after timings when applicable.
- Durable anti-regrowth rules added to the owning guide or reference (e.g.,
  `docs/build/NATIVE_TEST_CONSOLIDATION.md`), and follow-ups.

Put the report and any retirement ledger in the owning GitHub issue, not in files under `docs/`.

## Provenance

Adapted from OpenClaw's `test-audit` skill and NVIDIA Isaac Lab's `isaaclab-auditing-tests`
adaptation (MIT licensed; see [`LICENSE-openclaw.txt`](LICENSE-openclaw.txt)).
