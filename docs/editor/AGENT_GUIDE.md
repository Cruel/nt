# Editor Agent Guide

## Purpose

This is the operational guide for agentic work on the Electron editor. `docs/editor/OVERVIEW.md` is the editor documentation entrypoint; read that overview and this guide before editing code under `editor/`, then follow the more specific documents linked below for the area being changed.

The goal is to keep editor work consistent across many agent sessions. Cross-cutting behavior should be documented here or linked from here instead of being rediscovered from individual components.

## Current Editor Direction

- The editor is the new Electron/TanStack/Vite editor, not the old Qt editor.
- The editor should be new-engine-first. Do not preserve old NovelTea editor behavior unless the current task explicitly requires it.
- Every versioned editor boundary follows `docs/architecture/SCHEMA_VERSION_POLICY.md`: normal open,
  restore, preview, cache, and export readers accept only their declared current identity/version and
  reject or discard incompatible state instead of migrating it.
- The workbench is the main shell for editor tabs, project-scoped tools, global tools, preview panes, tab state, and navigation.
- User-facing editor features should behave like a normal multi-tab editor: opening a record focuses the relevant tab, switching tabs preserves user-facing state, and diagnostics or validation messages should take the user directly to the problematic location whenever possible.

## Documentation Map

Use these documents as the main references for editor work:

- `docs/editor/OVERVIEW.md` is the editor documentation map.
- `docs/editor/TECH_STACK.md` describes the editor technology direction.
- `docs/editor/IMAGE_THUMBNAIL_CACHE.md` describes direct image-asset thumbnail cache ownership,
  requests, lifecycle, clearing, and full-source exceptions.
- `docs/editor/IPC_TRUST_BOUNDARY.md` owns renderer-to-main sender authorization, runtime argument
  admission, approved editor documents, and navigation denial.
- `docs/editor/HOTKEYS.md` owns the authoritative TanStack Hotkeys registry, user-config overrides,
  three-mode preview frame routing, Electron main interception/recording lock, focus/scope rules,
  and live shortcut label formatting.
- `docs/editor/OVERVIEW.md` and the subsystem docs it links describe the current workbench behavior.
- the editor agent guide describes tab-state preservation and preview host ownership.
- `docs/editor/LOCALIZATION.md` describes localization status and conventions.
- `docs/editor/preview/ENGINE_PREVIEW_COMMUNICATION.md` describes renderer-to-preview communication.
- `docs/editor/preview/PREVIEW_AND_TEST_PLAYBACK.md` describes preview and test playback direction.
- `docs/editor/project/PROJECT_EXPLORER.md` describes project explorer behavior.
- `docs/editor/project/PROJECT_SETTINGS.md` describes project settings behavior.
- `docs/editor/project/PROJECT_WORKSPACE_FORMAT.md` is the tracked workspace-v1 filesystem contract.
- `docs/editor/project/ACTIVE_PROJECT_SESSION.md` owns the main-process active-Project authority and
  renderer session-capability lifecycle.
- `docs/editor/project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md` owns watcher, revision, rebase, and conflict-resolution behavior.
- `docs/editor/CLI.md` is the permanent public `noveltea` command/protocol contract.
- `docs/editor/AGENT_KIT.md` owns generated agent-kit versioning and sync behavior.
- `docs/editor/export/EXPORT_AND_PACKAGING.md` describes export and packaging behavior.

When a task materially changes one of these areas, update the relevant document or explicitly report why no documentation change was needed.

## Editor-Wide Practices

### Main-process IPC

Register new or migrated privileged preload invocations through the guarded main-process registrar
described in `docs/editor/IPC_TRUST_BOUNDARY.md`. Authenticate the owning live top-level editor frame
before parsing, and parse the exact argument tuple from unknown before invoking a service. Do not add
another direct `ipcMain.handle` registration for a privileged channel.

### Workbench Navigation and Deep Links

Do not add one-off `window` events or editor-local scroll callback props for navigation between editor surfaces. Use a workbench-level navigation/deep-link mechanism so links to settings sections, project settings sections, source sections, record fields, and diagnostics all behave consistently.

Tabs should still deduplicate by their stable workbench resource identity. A target inside the tab, such as `settings.comfyui` or `layout.source.rcss`, must not become part of the tab ID or `resource.stableId` unless the target is genuinely a different resource.

Explicit navigation should win over restored tab state. If a tab restores scroll/source/splitter state on activation and a user action requested a target, the target reveal should run after restoration.

### Bottom Panel Availability

The bottom-panel host exists independently of whether a Project is open. Each bottom-panel definition declares an availability predicate over explicit workbench context; do not hide panels through Terminal-specific or component-local Project checks. Registry order is the deterministic fallback order when the persisted/current panel is unavailable. The fallback is presentation-only so temporarily missing context does not overwrite a Project's persisted bottom-panel visibility, size, or active-panel preference. `Activity` (the existing `output` panel ID) and `Terminal` are global, while `Problems` requires an open Project. Result panels are demand-driven: `Package Export` is available only while export work is running or a retained export result exists, `Test Playback` only while a retained playback report exists, and `References` only while a Find Usages result exists. `Shader Compile` and `Command History` are developer-only Project tooling. `Console` (the persisted `preview-events` panel ID), `Trace`, and `Asset Performance` require an open Play preview tab, while `Preview Diagnostics` remains available after the Play tab closes for as long as retained preview diagnostics exist. Console presents the structured engine-owned Console stream, including semantic debugger mutation results produced at the engine boundary; severity/category/text filters, freeze/autoscroll, and Clear operate on that one author-facing history. Do not add a renderer-local parallel mutation log. It is not a preview-protocol inspector: continuous snapshots, telemetry, request acknowledgements, hover/focus traffic, and other transport plumbing do not belong there. `Trace` is the separate developer routing surface: it consumes the engine-owned bounded Trace stream, exposes pointer-routing/debugger-mutation/generation records, reports retention gaps, and provides filtering plus freeze/autoscroll and native Clear without stopping capture. Extend the shared context/predicates rather than adding component-local visibility rules when future panels depend on additional capabilities or workbench state.

Each editor tab-state or serializable draft owner must declare its exact schema identity and version.
The shared restoration boundary discards a mismatch before invoking editor-specific restore logic.

### Diagnostics and Validation Messages

Diagnostics displayed in the editor should be actionable when they refer to project/editor data. If a diagnostic includes a JSON-pointer-like path or entity reference, the UI should attempt to resolve it to a workbench target and render the diagnostic as clickable.

Ordinary project validation warnings and errors belong in the Problems panel, not as summary cards in record editor bodies. Record tabs and matching Project Explorer items should reflect their highest current diagnostic severity so users can locate affected records without sacrificing editor space. Project Explorer collection rows should also show compact warning and error counts alongside their record count. Keep technical diagnostic paths hidden from ordinary users and show them in Problems only when Developer Mode is enabled.

Problems displays active-Project and candidate diagnostics by severity (Error, Warning, Info),
preserving source order within each severity. Active-Project findings are grouped after severity
filtering when one record owns at least five visible diagnostics; within an expanded record, codes
with at least five findings form another collapsible group when multiple such codes exist.
The record header previews qualifying code labels after its severity counts. A lone code group
is flattened directly into the record's leaves, including any other individual findings.
Groups are initially collapsed and
retain their expansion state across validation updates while the panel is open. Headers report
visible counts by severity; every leaf retains its original navigation and repair target. Groups
occupy the position of their highest-severity first finding. Candidate and operation-specific lists
retain their ordinary flat presentation. Large compact lists virtualize visible rows within the panel
scroll viewport; navigation and dirty-owner metadata are prepared only for mounted active-Project
rows. Large noncompact diagnostic lists use a bounded, variable-height virtualized card
viewport where operation-specific diagnostics are needed. Record editors do not repeat
ordinary Project validation findings; retain source-editor markers, preview/run readiness
and operation-specific failures. This is presentation-only: native diagnostic order
and Fix/agent prompt targeting remain unchanged. The Problems toolbar persists Project severity
filters locally (Errors and Warnings enabled, Info disabled by default). Its tab badge and bulk
repair scopes always count/use all actionable Project findings; candidate rows remain unfiltered.
Native validation publishes Stage 1 immediately for the acknowledged session, working revision,
and renderer projection; previous downstream findings remain visible until the current pass
settles. Only a complete pass enables downstream-dependent actions. A skipped or failed pass is
settled but not action-ready. Checking appears after 400 ms of downstream work (not the settle
debounce), or during explicit Validate. Validate drains pending fields and text before requesting
the acknowledged revision, and records its terminal outcome in Activity.
Rejected Save operation errors are shown in
status and Activity without temporarily replacing the last native validation findings; persistent
recovery conflicts remain actionable in Problems until reconciled.

Native editor admission must accept a revision-pinned Project whose localization catalog is
structurally valid but contains unresolved named-Message references. The existing native
validation pipeline reports those as ordinary Problems diagnostics with an exact record owner;
editor-only complete projection retains the editable records while runtime, Test, and export
preparation still reject the invalid localization. Do not make semantic localization findings
fatal to editor Open or suppress them by substituting invented Message values. A structurally
unusable catalog remains outside this fallback and follows normal source-recovery admission.

Developer Mode is an editor-wide persisted preference that defaults off. Use it for optional technical detail or developer-focused behavior; ordinary editing, validation, and navigation must not depend on enabling it.

Clickable diagnostics should open or focus the relevant tab, scroll to the closest meaningful section or field, and briefly highlight the destination. If exact field-level navigation is not available yet, link to the closest section and document the limitation in the implementation plan or follow-up notes.

Do not duplicate diagnostic card markup across editors when adding new diagnostic surfaces. Prefer a shared diagnostic list/card component that accepts severity, message, path/detail, and an optional navigation target. Problems and Preview Diagnostics share a diagnostic context menu for copying the message or full details, opening a navigable source, and launching the existing repair-prompt dialog for Explain or Fix. Individual diagnostic rows never show an inline Fix button; the right-click action preserves space and avoids extra controls. Bulk Fix All and candidate-level recovery actions remain separate. Explain requests investigation and no file edits; it neither flushes the active Project's working source publication nor prepares an Agent Kit, but the external AI tool retains its configured permissions (this is disclosed to the user). Preview diagnostic prompts are identified as preview evidence, not validation findings, and must not presume authored Project files are corrupt. Existing native working-source authorization and root checks still gate Fix.

### Project Save and Structural Persistence

Project-scoped privileged operations use the one main-owned active Project session described in
`docs/editor/project/ACTIVE_PROJECT_SESSION.md`. Renderer state carries its opaque
`projectSessionId`; Project close/switch and window/application teardown revoke it. Do not restore
path-nominated Project authority or a text-read-specific session alias.

`Ctrl+S` saves only the active tab's logical save unit. Resolve ownership through
`project/save-unit-registry.ts`; never replace this with a full working-document write. Save All
selects the maximal stable valid set, writes it once, and leaves blocked units dirty. Save As is a
copy of the saved baseline plus complete editor metadata and recovery overlays, so it preserves dirty
work without committing it, then opens the copy as the active Project. Its new native session and
path become authoritative for subsequent edits and saves; a rejected Open leaves the original active.

Project and window close flush editor metadata/recovery only. They must not commit content. Closing a
non-final duplicate tab never prompts; the final dirty view uses the shared Save / Don't Save /
Cancel save-unit dialog.

Structural `auto-commit` commands must be classified by
`docs/editor/project/PROJECT_STRUCTURAL_COMMAND_PERSISTENCE.md` and produce an `AutoCommitPlan`.
Do not add an ad-hoc filesystem write or call the legacy full-project save after a command. Persisted
Undo/Redo, recovery rebase, identity remap, and the declared unsafe policy belong to the structural
persistence coordinator.

The complete save-unit ownership and recovery contract is documented in
`docs/editor/project/PROJECT_SAVE_UNITS_AND_RECOVERY.md`. Workspace/source changes from external tools
must use the three-way reconciliation contract in
`docs/editor/project/PROJECT_EXTERNAL_CHANGES_AND_CONFLICTS.md`; do not reintroduce whole-project
fingerprint blocking or a separate asset watcher. Diagnostic producers and boundary owners
must remain consistent with `docs/editor/project/PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md`.
The latest repository-level certification record is
`docs/editor/project/PROJECT_VALIDATION_AND_SAVING_CERTIFICATION.md`.

### Tab State

Record tab titles resolve from the current record label, including when tabs
restore from an earlier session or an external edit updates a record. Serialized
titles are only fallback display text; a record's stable resource identity owns
the tab. A Room editor with no valid restored category opens on General, while a
previously selected category is restored for that tab.

Open tabs should preserve expected user-facing state: scroll positions, source-editor selection/scroll, selected panels, split sizes, graph viewports, and similar state. See the editor agent guide before changing tab mounting, restoration, or preview ownership.

For any tab with a collapsible preview widget, preview collapse is tab-scoped view state. Collapsing
one tab must not collapse other tabs, while the expanded preview size remains an editor-wide
orientation-specific preference. A collapsed preview releases its active preview lease so the
retained dedicated host follows the same inactive pacing and visibility behavior as an open tab that
is not currently visible.

Tabs with collapsible preview widgets expose preview visibility through the tab context menu, the
renderer-owned View menu, and the Command Palette. These entry points share one tab-state command; do
not add editor-local floating controls or independent visibility state. Tabs without that capability
omit the context-menu item, while the stable View-menu item remains disabled. No default keyboard
shortcut is assigned.

Restore project-scoped tabs only after the opened document has passed the current authoring-project schema check. An unsupported or legacy project must clear project-scoped tabs instead of attempting to restore its saved editor session.

Editors registered as `keep-mounted-while-open` are owned by the stable
workbench host layer, not a tab group. Moving or docking one must preserve its
React subtree and live resources; cross-group state capture must not be restored
over that still-mounted state. See
`docs/editor/workbench/PERSISTENT_EDITOR_HOSTS.md` for the complete contract.

### Preview Ownership

Preview iframe/runtime ownership is separate from editor mounting. Built-in derived entity editors
remain `active-only`, but their visual preview uses a workbench-hosted `dedicated-while-open` iframe
keyed by tab ID. Switching tabs, moving between existing groups, and edge docking may remount the
editor subtree while retaining that tab's iframe and engine state. Closing the tab removes the host.
Use `pooled-per-tab-group` only as an explicit logical allocation policy when semantic host reuse is
intentionally required and covered by transfer tests; pooled iframe DOM ownership still belongs to
the stable workbench manager. Stateful runtime previews keep their dedicated lifecycle explicit.

The Play editor is the stronger persistence case: both its editor subtree and its audio-capable
preview stay mounted for the open-tab lifetime. Derived preview iframes are visual-only, audio-off by
default, and suspended while inactive. See `docs/editor/workbench/PERSISTENT_EDITOR_HOSTS.md`.

### Localization

Stable user-facing editor strings should use i18n resources under `editor/src/renderer/i18n/locales/`. Keep `en-US` as the editor source locale and keep other maintained editor locales key-compatible. Fast-moving experimental text may stay inline only while the UI is still unstable.

Game Project localization is a separate authoring/runtime subsystem. A target locale may declare one explicit authoring parent; target storage stays sparse and resolves the nearest whole-Message parent target for authoring status and preview. Inherited targets are read-only in the Localization workspace until the author creates a whole-Message override. `Use source intentionally` is persisted target intent and counts as an effective target rather than Missing; it may itself be inherited. Do not treat ordinary runtime source fallback as localization completeness.

Localized physical Assets follow the same sparse target/inheritance rule for image, audio, and video Assets. Gameplay and authoring references always keep the semantic base Asset ID; target mappings either explicitly use source or point at another ordinary compatible Asset. Inherited Asset mappings remain read-only until overridden. Base-content fingerprints drive Current/Outdated status, while fonts continue to use locale font stacks and scripts/shaders/data are never implicitly localized.

Compilation flattens explicit authoring inheritance into each locale catalog. Runtime locale negotiation must not consult `parentLocale`: it selects an exact Supported locale, then an available less-specific Supported locale, and finally falls back to packaged Project source content for an unresolved Message. This keeps BCP 47-style runtime matching independent from author-defined translation inheritance.

### UI Components

Use shadcn Base UI components whenever an appropriate component exists. Keep generated components close to upstream output and adapt usage code rather than rewriting generated primitives.

Workbench editor panes establish a Tailwind container-query context at the pane root. Other independently resizable workbench surfaces that use container-responsive layouts, such as the bottom panel, establish their own container at that surface root. Responsive layout inside these surfaces should therefore use container variants rather than viewport variants. For the current coarse migration, use the larger container thresholds that roughly preserve the old viewport behavior: `sm:` → `@xl:`, `md:` → `@3xl:`, `lg:` → `@5xl:`, and `xl:` → `@7xl:`. These thresholds are intentionally provisional and may be refined per editor as UI/UX work continues. Viewport variants remain appropriate for UI whose layout is genuinely tied to the application viewport, such as top-level dialogs or application-shell chrome. Do not add nested `@container` boundaries unless a component intentionally needs to respond to its own allocated width rather than the enclosing editor pane.

All authored typed Property surfaces use the shared Property Manager under
`editor/src/renderer/components/properties/`. Variables establish the canonical compact table/dialog
interaction language; Rooms, Characters, Features, Traits, Archetypes, Interactable definitions, and
exact Interactable Instances adapt their semantic Property model into that same manager rather than
rendering editor-local Property tables or dialogs. Keep schema editing in `PropertySchemaFields`,
typed scalar/null editing in `PropertyValueInput`, and the combined create/edit form behind the shared
Property dialog. Owner/Instance adapters may resolve inheritance, Trait provenance, reset/delete
semantics, and persistence actions, but they must not duplicate the Property table or typed-value UI.

Compact image-asset UI must use the cached thumbnail contract in
`docs/editor/IMAGE_THUMBNAIL_CACHE.md`. Do not route reduced cards/results through
`resolveProjectOriginalAssetUrl`, and do not conflate direct-image derivatives with engine-rendered entity
preview thumbnails.

Editors that divide a large form into a left category rail must use
`editor/src/renderer/components/CategorizedEditorLayout.tsx`. This shared shell owns the responsive
vertical/sidebar and narrow horizontal navigation patterns, active-category accessibility state,
optional category counts, content scrolling, header placement, and sidebar footer. Settings, Project
Settings, and the Room editor use this same component; do not create editor-local copies of the
category list layout or its responsive behavior.

Editor-wide Settings and Project Settings share the compact category-selector layout. Keep new
settings in the narrowest existing category where possible; when adding a category, preserve the
responsive horizontal selector used by narrow editor panes and map workbench targets to the owning
category so deep links do not point at unrendered content.

The editor-wide Reset All Settings action lives in the category sidebar footer. It is explicitly
editor-wide, requires confirmation, and restores every visible settings category rather than only
the selected category. The Command Palette exposes the same action and routes through the same
Settings confirmation dialog rather than maintaining a second reset implementation. Both entry
points are disabled when the resettable preference store and the platform-dependent native-frame
preference already match their defaults.

## Verification

For editor changes, run the smallest relevant checks first, but finish with the standard editor checks unless the environment blocks them:

```sh
pnpm -C editor run check
pnpm -C editor run test
```

Run `pnpm -C editor run build` when build configuration, main/preload code, shared production code, or Node
tools change. Distribution changes additionally require the stage, package verification, and package
smoke commands in `docs/editor/BUILD_AND_DISTRIBUTION.md`.

Run the editor application or a narrow UI smoke test for changes that affect rendering, interaction, routing, preview behavior, or workbench navigation. If a full app run is not practical, state that and list the closest completed verification.
