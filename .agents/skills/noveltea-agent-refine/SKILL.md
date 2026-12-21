---
name: noveltea-agent-refine
description: Investigate a NovelTea agent-audit report against full engine source and refine the canonical Agent Kit contract.
argument-hint: "<audit-report-path>"
disable-model-invocation: true
---

The invocation must identify the audit report file produced by `noveltea-agent-audit`. Treat the
supplied path as input evidence and read that exact file; do not search temporary directories for a
report or guess which audit the user intended. If no report path is supplied, ask for one and stop.

Read [`../../noveltea-agent-audit-report.md`](../../noveltea-agent-audit-report.md), the supplied audit
report file, and `docs/editor/AGENT_KIT.md` before editing. The audit report is **consumer evidence**,
not a root-cause analysis: treat each finding as a hypothesis to investigate against the current
repository.

## Process

1. Inventory every audit finding by ID. Preserve its original question, evidence, and recorded workaround. If the report is
   `clean`, do not invent remediation work; note any successful guidance worth preserving and stop
   unless independent verification exposes a real contradiction.

   This step is complete when every reported symptom has a stable ID and none has silently become a
   presumed diagnosis.

2. Establish the intended current behavior for each finding from authoritative repository evidence.
   Inspect the relevant canonical schemas, runtime/editor implementation, internal engine docs, tests,
   and public Agent Kit sources as needed. Reproduce the behavior when practical. Separate:

   - intended behavior that is already implemented;
   - public material that is missing, misleading, or hard to route to;
   - implementation behavior that contradicts the intended contract;
   - test/tooling behavior that fails to prove the intended contract.

   This step is complete only when the finding can be explained without relying on the consumer
   agent's guess.

3. Classify each finding before changing files. Use the narrowest applicable class:

   - **routing/discoverability** — the fact already exists on the correct public surface but agents are
     not reliably led to it;
   - **shared concept gap** — audience-neutral meaning, relationships, invariants, lifecycle, or
     author-visible behavior are missing or unclear;
   - **schema/reference gap** — exact structure, field-local surprising semantics, cross-field
     constraint, lifecycle note, or checked example belongs beside the canonical Zod schema;
   - **agent workflow gap** — coding-agent operating procedure or testing discipline is missing;
   - **technical contract gap** — exact Lua/RmlUi/shader/Layout/runtime authoring behavior is outside
     Project schema semantics and belongs in focused technical guidance;
   - **diagnostic contract gap** — validation/CLI/runtime rejection is correct but its supported
     diagnostic does not give an author enough stable information to understand or correct the issue;
   - **tooling/automation contract gap** — a supported workflow lacks a stable semantic tool/UI surface;
   - **coverage/witness gap** — a canonical example or test can pass without distinguishing correct
     behavior from a plausible wrong implementation;
   - **implementation defect** — engine/editor/CLI behavior contradicts the intended public contract;
   - **stale public contract** — public guidance states behavior that is no longer intended/current;
   - **no actionable gap** — the public contract and routing are sufficient and the reported friction
     does not justify a product/docs change.

4. Route confirmed gaps through the canonical ownership map below. Prefer one authoritative owner for
   each fact. When one confirmed gap reveals an adjacent cluster of the same public semantics, audit
   that bounded cluster so the result is coherent rather than a one-sentence patch.

5. Implement the remediation at the owning surface and add the highest useful verification seam.
   Generated Agent Kit Markdown and raw schemas are outputs: change their canonical source or metadata,
   then verify generation. When a workflow needs stable interaction identity, establish a semantic
   product/tooling hook and test/document that supported hook rather than teaching positional or
   incidental selectors.

   Retire consumer workarounds when the remediation makes them unnecessary. Search the affected
   canonical examples, Feature Lab content, tests, and guidance for each workaround recorded by the
   audit; remove or replace it with the supported path, or record the independent reason it remains.
   Prefer an end-to-end canonical witness of the supported path over retaining the workaround beside a
   lower-level regression test.

   For executable coverage, require a **witness**: the assertion must turn red under the plausible
   wrong behavior it claims to distinguish. Reset or establish authoritative state before checks when
   inherited state could create a false positive.

   This step is complete when every audit workaround is removed, superseded, or explicitly justified,
   and every confirmed behavior change has a witness at the highest useful supported seam.

6. Verify the source-less contract. Generate/sync the Agent Kit through the repository's normal seam
   and answer the original consumer question using the installed/generated kit alone. Run focused
   schema/generation tests and the relevant behavioral/Feature Lab/native tests; follow repository
   formatting, lint, and validation requirements for touched code.

   For every changed hand-authored Agent Kit payload document, update its section-level content
   fingerprints in `editor/agent-kit-provenance.json` and run
   `node scripts/contracts/check-docs-drift.mjs --target agent-kit`. Never watch `.cpp`
   implementation files.

   Inventory the final working tree and classify modified and untracked paths as refinement-produced or
   pre-existing/unrelated. Keep unrelated state out of the refinement change set and report it explicitly
   when it remains in the checkout.

   This step is complete when the original friction is intentionally resolved or explicitly classified
   as no-action, every confirmed fix is observable through the supported public surface, every changed
   payload has substantiating provenance, and the refinement change set is separated from unrelated
   working-tree state.

7. Report disposition by original finding ID: classification, intended behavior, authoritative
   evidence, canonical owner changed (if any), workaround disposition, verification, and any remaining
   limitation. Call out implementation bugs separately from documentation gaps so historical broken
   behavior does not become public contract. Also report any unrelated working-tree state excluded from
   the refinement.

## Canonical ownership map

Use the current architecture in `docs/editor/AGENT_KIT.md` as authority if it evolves. The baseline is:

- `editor/agent-kit/guides/` owns coding-agent invariant guides covering domain ownership, state
  boundaries, spatial/3D/humanoid, Stage Controllers, interactions, story/VN/Profiles/Rollback,
  audio/video, presentation/localization, and authored Tests (human creator guides live independently
  in `site/src/content/docs/docs/dev/guides/`).
- `editor/agent-kit/GUIDE.md` owns top-level task and diagnostic routing among `guides/`, generated
  `reference/`, `types/noveltea.lua`, `examples/`, `workflows/`, `technical/`, `system-layouts/`,
  and raw `schemas/`. Fix a weak pointer here instead of copying the routed fact into another surface.
- `engine/contracts/*.json` own declarative single-source public registries (Materials, Stage Node
  attachments, RmlUi `noveltea` data model, runtime Lua API, Stage Controller API), paired with live
  runtime parity tests and codegen under `scripts/contracts/`.
- Canonical Zod schemas plus `withSchemaDocumentation` own exact serialized shape and non-obvious
  field-local semantics, constraints, lifecycle notes, relationships, and schema-checked examples.
  Generated compact reference and raw schemas derive from this source; do not hand-maintain a parallel
  domain reference.
- `tests/doc-examples/` owns minimal two-seam runnable example Projects (verified by headless CLI and
  live `GameHost` tests) projected into both Agent Kit `examples/` and website reference pages.
- `editor/agent-kit/workflows/` owns concise coding-agent procedure: file-first editing, command choice,
  validation/testing discipline, and operational gotchas. It is not a second engine-domain manual.
- `editor/agent-kit/technical/` owns focused authoring/runtime surfaces that Project schemas cannot
  express, such as ActiveText, Lua 5.5, Stage Controllers, RmlUi, shader invariants, and system Layout behavior.
- `engine/assets/system/ui/` plus the generated system-layout manifest own exact built-in UI source and
  role/path facts. Stable automation identities are supported tooling contracts and should be semantic.
- Feature Lab is a warning/error-clean canonical demonstration of supported behavior. Put deliberately
  invalid or statically contradictory authoring in focused validation/native negative tests. Use manual
  coverage only when an actual tooling limitation prevents an authoritative executable seam, and record
  that limitation precisely.
- Engine/editor/CLI defects are fixed in implementation with behavior tests. Public docs describe the
  intended current contract rather than preserving historical bugs or workarounds.
- Supported author-facing diagnostics are executable contract too. Improve the validator/CLI/runtime
  diagnostic and test it when the behavior is correct but the reported reason/action is insufficient;
  do not use prose documentation as a substitute for an actionable diagnostic at the failing seam.
- `editor/agent-kit-provenance.json` owns granular non-C++ watch entries and SHA-256 content
  fingerprints verified offline by `scripts/contracts/check-docs-drift.mjs`.

## Refinement bar

For every confirmed public-contract gap, a source-less authoring agent should be able to determine the
correct behavior from `noveltea agent sync` output without repository source access. Preserve useful
existing guidance, avoid duplicated meanings across surfaces, and prefer a checked example or executable
witness when prose alone would leave the same ambiguity possible.
