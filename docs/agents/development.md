# Development Policy

Apply this policy to NovelTea planning, ticket decomposition and implementation, including
`noveltea-to-spec`, `noveltea-to-tickets`, `noveltea-implement`, `noveltea-test-audit` and
optional upstream skills such as `tdd`.
NovelTea-specific rules take precedence over generic skill guidance. Keep the policy here rather
than duplicating it across skills.

## Area guides

[`docs/guides.json`](../guides.json) lists the area guides and the source folders each one covers.
A file belongs to the guide with the longest matching folder.

- Before planning or changing an area, find its guide through [`docs/OVERVIEW.md`](../OVERVIEW.md)
  and read it first. Open other documents only when the guide points to them.
- A change to behavior, ownership, main files or common steps updates the affected guide, or the
  reference it links to, in the same change.
- Completion reports, audits, certification results, performance logs and other findings go in a
  comment on the owning GitHub issue, never in new files under `docs/`. Move any lasting rule into
  the guide or reference that owns it. `docs/archive/` holds existing history, not new reports.

## Verification boundaries

Test continuously, certify at integration boundaries, and qualify at release boundaries.
Each ticket declares its verification level and the owner of any deferred acceptance checks.
These levels describe scope, not a fixed command list.

| Level | Boundary | Required scope |
| --- | --- | --- |
| V1 — Implementation | Individual implementation ticket (default) | Compile affected targets, exercise focused behavioral and regression tests, run relevant typechecking and contract/policy checks (including the documentation check, live contract parity tests, codegen `--check`, and affected `tests/doc-examples/` checks), and review the change. |
| V2 — Integration certification | Assembled specification or integration ticket | Full relevant regression suites, cross-feature interactions, applicable Feature Lab, Web/WASM and platform integration, Agent Kit drift review (`node scripts/contracts/check-docs-drift.mjs --target agent-kit`), performance and specification acceptance gates. |
| V3 — Release qualification | Production or release boundary | Required platform matrix, packaged artifacts, Website release-checkout drift gate (`node scripts/contracts/check-docs-drift.mjs --target site --root <release-checkout>`), deployment/distribution checks, Extended Qualification and human acceptance where applicable. |

- Do not routinely run complete native/editor suites, exhaustive certification, full Feature Lab,
  statistical benchmarks, or release/platform matrices for V1. Escalate only when a concrete risk,
  downstream dependency, or explicit acceptance requirement warrants it; explain why.
- Substantial multi-ticket specifications must have a final V2 certification owner blocked by all
  required implementation slices. Assign broader checks there or to an existing V3 release
  qualification owner; do not repeat them in each implementation ticket.
- Implementation tickets may close once their own requirements and focused verification pass
  and their changes are integrated into the owning branch. This is not specification certification
  or release qualification. Do not integrate known correctness failures attributable to the change.
- Existing explicit ticket acceptance criteria remain binding until reconciled with maintainer
  approval. Transfer deferred requirements to an identified owning ticket without losing coverage;
  do not create another follow-up solely to defer checks already assigned to that owner.
- Reuse verification evidence when the artifact, revision and contract remain applicable. Preserve
  exact-revision requirements where specified. Report unverified, failed and passed separately;
  unavailable evidence is not a pass.
- Do not weaken required CI checks, bypass policies, or relax acceptance thresholds merely because
  local implementation verification is focused. Explicitly document any approved exception.

Use [Build and Verify](../build/BUILD_AND_VERIFY.md) for commands and test tiers. On Linux hosts
with Clang 22 installed, prefer `linux-clang-debug` (`clang++-22`, `lld-22`, and cross-worktree-safe
shared external PCH) for daily-driver V1 iteration, and keep `linux-debug` (GCC) for parity
verification and CI matching.

## C++ headers and compile boundaries

Keep public headers lean so changes stay fast to compile across Clang, GCC, and Emscripten:

1. Keep leaf IDs, enums, keys, and request/handle structs in small leaf headers — never include
   multi-thousand-LOC hubs (`engine/include/noveltea/core/compiled_project.hpp`,
   `engine/include/noveltea/core/spatial_stage.hpp`, `engine/include/noveltea/core/session_state.hpp`,
   `engine/include/noveltea/core/runtime_messages.hpp`) for a single enum or interface.
2. Wrap wide `std::variant`s (>= ~10–12 alternatives) in named structs with out-of-line Rule-of-5
   (`= default` in one owning `.cpp`), keep wide `std::visit` calls out of headers, and
   forward-declare the struct in headers that only pass references or pointers.
3. Hide private state and subsystem headers of long-lived owners behind Pimpl
   (`std::unique_ptr<Impl>`) or narrow opaque seams.
4. Keep test fixtures slim and out-of-lined in `*_fixture.cpp`; write new tests at the lowest
   sufficient architectural layer.
5. Include deterministic `#ifndef NOVELTEA_<UPPER_REL_PATH>_HPP` guards alongside `#pragma once` on
   new public headers under `engine/include/noveltea/` so cross-worktree Clang PCH reuse stays safe.

## Meaningful tests

NovelTea is a rapidly evolving pre-release engine; test compile time, CI minutes, and refactor
friction are real engineering costs. Keep test code proportionate to the risk and stability of the
change.

- Add or update tests when they protect meaningful externally observable behavior, contracts,
  invariants, failure modes, or integration boundaries. Identify a plausible, high-impact
  regression the test would catch; implementation changes alone do not warrant a test. There is no
  one-new-test-per-change rule.
- Prefer a small number of coarse, high-leverage boundary or table-driven tests over fine-grained
  micro-tests for every helper, struct default, flag, or volatile UI wiring detail.
- `/tdd` is **opt-in** for tricky pure algorithms, codecs, or state machines—not the default. If
  you write TDD stepping-stone tests while developing, prune them before committing once a stronger
  boundary test covers the feature.
- Avoid mocking or spying on volatile internals (`toHaveBeenCalledWith` chains, prop plumbing,
  private helper call sequences) and avoid replaying the same validation or projection rule across
  multiple layers without a distinct boundary risk (relocation, IPC, process isolation, crash
  atomicity, or cross-target parity).
- Use the lowest sufficient layer: unit/component → semantic integration → authored semantic Test
  → authored UI Test → selected visual/readback integration → manual Feature Lab. Prefer existing
  seams over parallel test infrastructure; use visual tests when appearance itself is the contract.
- Add a permanent bug-regression test only when the bug is **silent, high-blast-radius, or
  structurally likely to recur** (e.g., save/schema corruption, determinism/rollback desync, crash
  atomicity, path/security containment, or subtle async/race/rendering invariants not caught
  immediately in ordinary use). Prefer adding one case or row to an existing boundary test rather
  than a standalone `TEST_CASE` with fresh boilerplate, and use test-first reproduction where
  practical. Do **not** keep permanent regression tests for incidental coding-time mistakes
  (missed prop/field wiring, typos, one-off review findings, or trivial edge guards in fast-moving
  UI) once the fix is verified.
- Source/configuration tests are appropriate when the artifact itself is the external contract,
  rather than a proxy for runtime behavior. Assert the externally meaningful declarative property,
  not incidental source text or command syntax; do not restate an implementation as presence/absence
  checks when the behavior can be exercised through a semantic seam.
- Keep ordinary implementation work focused on directly affected tests. Unrelated test cleanup
  belongs in a separately scoped audit or follow-up; use `/noveltea-test-audit`
  (`.agents/skills/noveltea-test-audit/`) for write-time test gating and risk-budgeted pruning
  audits/campaigns.
- Use targeted CTest selections or the quick native tier for ordinary development. Do not
  repeat an exhaustive certification matrix on every implementation slice; run the regression
  and optimized certification tiers at their owning integration boundary, according to
  [Native test consolidation](../build/NATIVE_TEST_CONSOLIDATION.md).
- For 3D Model, animation and humanoid integration coverage, follow the
  [practical model corpus and fixture retirement policy](../../tests/assets/README.md).
  Prefer reusing real assets and existing witnesses to adding another generated
  end-to-end fixture. Independent reference-renderer review is on demand, not
  an additional routine CI suite.

## Feature Lab applicability

Feature Lab is the in-tree authored Project at `tests/projects/feature-lab/` for runtime
acceptance and working reference examples, not a replacement for focused automated tests. For authorable/runtime-observable changes, explicitly
choose **added/updated**, **already covered**, or **not applicable**, with a brief reason or coverage
pointer. This is a judgment call, not a requirement to modify the Lab for every change.

Implementation-only invariants without a meaningful manual manifestation are automation-only;
editor-only capabilities are outside the runtime Lab. If applicable Lab coverage cannot yet be added
because the Lab or required infrastructure is unavailable, record that gap and its follow-up rather
than claiming coverage or silently treating it as not applicable.

## Public contract and documentation gates

Follow [ADR 0022](../adr/0022-public-contracts-agent-kit-and-site-docs.md) for the separation
between machine-checked contracts (`engine/contracts/`, Zod workspace schemas, source-codec
defaults, CLI help, system UI assets), runnable examples (`tests/doc-examples/`), and
audience-specific prose (`editor/agent-kit/` vs. `site/`):

- **V1 (contract/example parity):** Ordinary internal C++ refactors never require touching contract
  JSONs or prose provenance. Changes to public APIs, schemas, attachment rules, Material presets,
  system UI files, or runnable doc examples must update their owning contract/example and pass
  parity/codegen checks.
- **V2 (Agent Kit drift review):** Run `node scripts/contracts/check-docs-drift.mjs --target agent-kit`
  and review any flagged guides under `editor/agent-kit/` before updating their section-level
  content fingerprints in `editor/agent-kit-provenance.json`.
- **V3 (Website release-checkout drift gate):** Run
  `node scripts/contracts/check-docs-drift.mjs --target site --root <release-checkout>` against the
  exact release checkout being promoted so public docs never ship stale feature guides.

The drift checker is strictly offline (no git history required, safe on shallow CI clones) and
never watches `.cpp` implementation files.

## Documentation

Run `node scripts/check-docs.mjs` after changing `docs/` or adding, moving or removing files and
source folders. It also runs in CI. [`docs/guides.json`](../guides.json) lists each guide with its
source folders and documents:

- Every main source folder and every active document must belong to one guide.
- Documents may only name files that exist, and must be reachable from the map.
- A guide needs the seven headings listed in `scripts/check-docs.mjs`, in order, within 1,000 words.
- Name generated or external files in a marker inside the document that mentions them:
  `<!-- not-in-repo: build/ bgfx.h -->`. A trailing slash covers the whole folder.
- `docs/archive/` is exempt.

Document architecture, ownership boundaries, non-obvious rationale, and working procedures. Keep
code, schemas, manifests, validators, and generated references authoritative for facts they can
express clearly; link to them instead of duplicating their contents. Prefer executable validation
or CI enforcement for cheap structural rules.

Follow [documentation maintenance and routing](../OVERVIEW.md#documentation-maintenance-rules)
for placement and behavior-change updates. Keep each rule in one authoritative document and use
agent guidance and overviews as pointers.

## Completion report

Give the report in the final response and, for ticket work, in a comment on the issue when
publishing is authorized. Do not save it in the repository. Briefly state:

- **Tests:** the layer and checks run, coverage added/updated/already sufficient, or why no test was
  warranted; identify the verification level, results, known failures, and deferred or unavailable
  checks with their reason and owning certification boundary. Use the repository's
  [verification guidance](../build/BUILD_AND_VERIFY.md) for commands.
- **Feature Lab:** added/updated, already covered, or not applicable with a reason; disclose any
  applicable coverage gap and follow-up.
- **Documentation:** which area guide or reference changed, or why no update was needed.
