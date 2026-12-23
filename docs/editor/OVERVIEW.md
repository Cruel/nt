# Editor Documentation Overview

## Purpose

Use this entrypoint before changing the Electron editor under `editor/`. It routes agents to current editor conventions and the specific docs for each major editor subsystem.

## Terminology

In editor-facing copy, documentation, diagnostics, and CLI help, call the editable file a
**project** (or **editor project** only when it must be distinguished from a runtime artifact).
Call the generated runtime JSON a **compiled project**, and call the ZIP export a **runtime package**
(`.ntpkg`). Do not expose “authoring project” as the ordinary user-facing term.

`AuthoringProject`, `compileAuthoringProject`, `authoring-*` module names, and the
`noveltea.authoring.project` schema remain the internal implementation vocabulary. They should not
be renamed merely to change product language.

Internal `authoring-*` collection/module names must not leak into visible editor labels or diagnostic
categories. Refer to collections as **Characters**, **Materials**, **Rooms**, and so on. Diagnostics
may retain stable technical codes such as `authoring.invalid_shader` for logs, support, and tests, but
their visible category and message must use plain, localizable product language (for example,
**Project validation · Materials**).

`docs/editor/AGENT_GUIDE.md` is the operational guide for editor-wide practices. Read it before editing editor code, then follow the subsystem docs below.

## Required Reading For Editor Work

- `docs/editor/AGENT_GUIDE.md` — editor-wide agent practices, workbench navigation, diagnostics, tab state, preview ownership, localization, UI components, and verification.
- `docs/editor/TECH_STACK.md` — editor dependency and component standards, shadcn/Base UI usage, forms, tables, source editing, preview, localization, and testing standards.
- `docs/editor/CLI.md` — public standalone `noveltea` command, JSON, exit-code, discovery, and transaction contract.
- `docs/editor/NARRATIVE_CLI.md` — read-only standalone Story validation, source diagnostics,
  bounded structural coverage, and pinned upstream catalog contract distribution.
- `docs/editor/CLI_PERFORMANCE.md` — native daemon validation profiling, reproducible size-scaling
  measurements, repeated source-proof/preparation costs, and optimization follow-up constraints.
- `docs/editor/AGENT_KIT.md` — embedded/generated coding-agent guidance, schemas, versioning, and sync behavior.
- `docs/editor/SCRIPTC_COMPATIBILITY.md` — archived ScriptC/QuickJS architecture and retirement
  notes; the current direct-C++ CLI contract is documented in `docs/editor/CLI.md`.
- `docs/editor/NATIVE_CLI_CUTOVER_HANDOFF.md` — classified shipped/candidate/build-only CLI roots,
  emitted provenance and exact #521 atomic switching/deletion/CI checklist.
- `docs/editor/IMAGE_THUMBNAIL_CACHE.md` — permanent direct-image thumbnail cache contract,
  request/lifecycle behavior, clearing, fallbacks, and retained original-image consumers.
- `docs/editor/TERMINAL.md` — embedded local Terminal ownership, trusted PTY creation, IPC lifecycle,
  remount behavior, and native distribution boundary.
- `docs/editor/IPC_TRUST_BOUNDARY.md` — main-process sender authorization, strict guarded invoke
  registration, approved editor origins/documents, and navigation denial.
- `docs/editor/HOTKEYS.md` — authoritative TanStack Hotkeys registry, user-config overrides,
  three-mode preview frame routing, Electron main adapter & recording lock, focus/scope rules, and
  Settings → Keyboard Shortcuts.
- `docs/editor/LOCALIZATION.md` — current locale status, namespace coverage, and translation conventions.
- `docs/architecture/SCHEMA_VERSION_POLICY.md` — mandatory current-only handling for project,
  metadata, session, tab/draft, preview, cache, package, and export contracts.

## Workbench, Tabs, Navigation, and Diagnostics

Workbench navigation, deep links, diagnostics, tab state, and preview ownership rules are currently centralized in `docs/editor/AGENT_GUIDE.md`.

- `docs/editor/workbench/PERSISTENT_EDITOR_HOSTS.md` — lifecycle, placement,
  visibility, group-service bridging, teardown, and verification for editors
  that remain mounted while open.

Deep links and diagnostic navigation are currently described by `AGENT_GUIDE.md`. If the system grows enough to need a dedicated document, create a reference under `docs/editor/workbench/` and link it here instead of adding one-off navigation rules to individual editor docs.

## Preview and Test Playback

- `docs/editor/preview/ENGINE_PREVIEW_COMMUNICATION.md` — preview iframe protocol, MessageChannel handshake, IPC, security, commands, events, and preview-managed authoring surfaces.
- `docs/editor/preview/PREVIEW_AND_TEST_PLAYBACK.md` — current preview and authoring-test playback direction.
- `docs/editor/preview/AUTHORING_WEBGL_RENDERER.md` — shared workbench-group WebGL2 authority, ordered authoring scene work, GPU caches, lifecycle, and recovery.
- `docs/editor/preview/MATERIAL_PREVIEW_RENDERER.md` — lightweight Project resources and Material-preview adapter behavior, representative harnesses, and Material-specific failures.
- `docs/editor/preview/ASSET_PROFILER_HANDOFF.md` — implemented Asset Performance ownership,
  snapshot/delta schema, retention, polling/store behavior, and Overview/Issues/Assets scope.
- `docs/editor/preview/ASSET_PROFILER_VERIFICATION.md` — final matrix, optimized stress measurements,
  environment limitations, and acceptance evidence.
- `docs/editor/preview/AUTHORING_GRAPH_AND_FOCUSED_PREVIEW_VERIFICATION.md` — final graph, repair,
  focused preview, native presenter, cross-platform, package-smoke, and manual-smoke certification.
- `docs/runtime/OVERVIEW.md` — runtime/package/test recorder context that editor preview work must align with.
- `docs/engine/TEST.md` — authoring test editor and playback integration.

Direct image-asset thumbnails are not rendered-preview sessions. See
`docs/editor/IMAGE_THUMBNAIL_CACHE.md` for their permanent authority.

## Project and Entity Editor Surfaces

- `docs/editor/project/PROJECT_EXPLORER.md` — project explorer persistence, ordering, categories, context menus, chapters, and visual identity.
- `docs/editor/project/PROJECT_SETTINGS.md` — project settings behavior, stored data, built-in fallbacks, validation, and the compact ComfyUI workflow summary.
- `docs/editor/project/PROJECT_SAVE_UNITS_AND_RECOVERY.md` — authoritative save-unit ownership,
  active Save, Save All, Save As, dirty recovery, duplicate views, and metadata-only close behavior.
- `docs/editor/project/PROJECT_WORKING_SOURCE_PROJECTION.md` — #624 contract for the
  agent-editable dirty-source projection, revision baselines, offline/live reconciliation and
  crash-safe publication to be implemented by #625–#629.
- `docs/editor/project/PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md` — classified Explorer/workflow
  auto-commit commands, persistence targets, filesystem coordination, and unsafe-rebase policies.
- `docs/editor/project/PROJECT_WORKSPACE_FORMAT.md` — current segmented workspace-v1 tracked source,
  local editor state, canonical paths, and cutover rules.
- `docs/editor/project/ACTIVE_PROJECT_SESSION.md` — main-owned active-Project authority, opaque
  session lifecycle, revocation, and Project text-source reads.
- `docs/editor/project/NATIVE_AUTHORING_WORKER.md` — opt-in Node-API Project session worker,
  revisioned main-process transport, certification and native ownership boundaries.
- `docs/editor/project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md` — workspace watcher, revisions,
  three-way external reconciliation, conflict resolution, and transaction recovery.
- `docs/editor/project/AUTHORING_DEPENDENCY_GRAPH.md` — pure structural graph ownership,
  incremental publication, semantic relationships, path-sensitive impact, repair transactions, field
  metadata, and graph-backed consumers.
- `docs/editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md` — stable diagnostic codes,
  ownership paths, boundary classification, target scope, and permitted fallbacks.
- `docs/editor/project/PROJECT_VALIDATION_AND_SAVING_CERTIFICATION.md` — save/validation cutover audit,
  automated certification results, environment notes, and the remaining manual acceptance checklist.
- `docs/editor/project/PROJECT_REPAIR_ACCEPTANCE.md` — #610/#622 end-to-end repaired-Project,
  offline recovery, CLI/harness and packaged-editor certification matrix; separates automated
  evidence from required interactive acceptance.
- `docs/engine/OVERVIEW.md` — component docs for individual project entity editors such as rooms, characters, dialogue, scenes, layouts, shaders, materials, variables, assets, and tests.

Scene editing follows `docs/engine/SCENE.md`: the current Scene record owns one Stage and one ordered
semantic Event sequence. The Scene editor may visualize those Events as tracks and overlapping clips
and supports scrub/playback preview, but it must not introduce an author-visible handler graph or
serialize transient playback state. Stage configuration and Event timeline/dependency fields are
project contract data and participate in normal validation, dependency metadata, undo/redo, and
compiled-project generation.

Scene Text, Scene Choice options, Dialogue lines, and Dialogue choice edges expose their seen
tracking policy and optional stable seen key in their inspectors. Runtime Scene Events and
Dialogue lines can block Rollback; Dialogue lines can also clear the retained Dialogue Window.
These edits belong to their authored records and participate in ordinary native command history.

The Stage, inline Room Stage, and Composition editors share a resizable Scene Tree, viewport, and
Inspector shell. Panel layouts are stored locally. Select the Root row for record-wide settings or
Composition declarations and test inputs; select a child for node properties and bindings. The
viewport toolbar’s eye button toggles Preview. The toolbar also provides manipulation tools, snap settings, and shortcut help. The Timeline
dock collapses independently.

In the Stage 3D Model inspector, Asset & Scene controls which roots appear and whether the Model
or Stage owns the root transform. With no roots selected, the whole scene is included. Use Clips &
Audition to preview, add, or exclude clips. Expression and morph controls appear when the model
offers those weights or the node already has values to edit.

## ComfyUI Workflow Integration

- `docs/editor/comfyui/WORKFLOW_IMPORT.md` — workflow library sources, manager actions, import guidance, node-title conventions, bindings, outputs, repair, verification, and default resolution.
- `docs/editor/project/PROJECT_SETTINGS.md` — Project Settings ComfyUI summary and handoff to the editor-owned workflow manager.

When changing ComfyUI workflows, update the user-facing import doc when behavior or validation changes.

## Export and Packaging

- `docs/editor/MEDIA_TOOLS.md` — pinned private FFmpeg staging, shared Editor/headless resolver,
  explicit external override, diagnosis, full source/license validation with trimmed installation, and
  relocation qualification.
- [Video authoring audit](performance/VIDEO_AUTHORING_AUDIT.md) covers placement, preview latency,
  cache reuse, localized package discrepancies and suggested acceptance checks.
- [Video authoring plan](plans/VIDEO_AUTHORING.md) records agreed changes to import, editing,
  playback and export.

- `docs/editor/BUILD_AND_DISTRIBUTION.md` — root workspace commands, Vite+ development, production
  staging, electron-builder packaging, package smoke, native artifacts, and signing limitations.
- `docs/editor/export/EXPORT_AND_PACKAGING.md` — editor export/package workflow, profiles, authoring-to-runtime export builder, assets, shaders, IPC surface, and verification.
- `docs/runtime/PACKAGE_EXPORT.md` — runtime package layout and manifest details.

## Implementation History

- `docs/archive/plans/EDITOR_IMPLEMENTATION_PLAN.md` — archived broad editor implementation plan.
- `docs/archive/plans/EDITOR_MILESTONE_1_WORKBENCH_PLAN.md` — archived workbench-shell milestone plan.
- `docs/archive/plans/AGENT_KIT_AND_SITE.md` — archived Agent Kit audit and public documentation proposal (implemented under `#895` / ADR `0022`, certified in `#904`).
- `docs/architecture/HOTSPOT_AUTHORING_INTERACTION_AND_RUNTIME.md` — permanent cross-cutting contract
  for nested Features, the reusable React Hotspot editor, semantic pointer targets, and
  compiled/runtime integration.
Completed plans belong under `docs/archive/plans/`; current behavior belongs in subsystem documentation.

## Editor Rules To Keep Centralized

- Use shadcn/Base UI components where appropriate. Keep generated component files close to upstream output.
- Stable user-facing strings belong in `editor/src/renderer/i18n/locales/`. Keep `en-US` as source copy and other maintained locales key-compatible.
- Use whole-message i18n keys with interpolation, not concatenated sentence fragments.
- Use the editor formatting helpers for locale-aware dates, times, relative time, numbers, percentages, and file sizes.
- Do not add or restore a native Electron application menu; the editor owns app chrome in renderer UI.
- Avoid one-off window events for navigation. Workbench navigation/deep-link behavior should be centralized.
- Tab state and preview ownership rules are documented in `docs/editor/AGENT_GUIDE.md` until a tracked workbench behavior doc is added.

## Verification

For editor code changes, run the narrow relevant tests first when useful, then finish with:

```sh
pnpm -C editor run check
pnpm -C editor run test
```

Run `pnpm -C editor run build` when main/shared/tooling/build configuration changes. Distribution
changes additionally follow `BUILD_AND_DISTRIBUTION.md` through stage, package verification, and
package smoke.

If UI behavior changes, run the editor app or a narrow UI smoke test when practical. Report any environment limitation explicitly.
