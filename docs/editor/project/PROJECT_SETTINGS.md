# Project Settings

Project Settings is the editor surface for authoring-project settings that belong to the game/project itself. It is distinct from the existing Settings page, which is for editor preferences such as theme, density, window chrome, and restore behavior.

## Access

The editor exposes Project Settings in two places:

- `Project > Project Settings…`
- the command palette/quick-open surface;
- Package Export diagnostics, when export is blocked by project-level settings such as a missing entrypoint.

## Category Navigation

Project Settings uses the same compact category selector as editor-wide Settings. A vertical selector
is shown beside the active category on ordinary editor widths and becomes a horizontally scrollable
selector on narrow panes. Only the selected category is rendered, so unrelated controls do not form
one long settings page.

The Project Settings categories are General, Runtime, Profiles, Input Actions, Rollback, Asset Memory, Display, Audio, Cursors, Title Screen, App Identity, Distribution Notices,
Integrations, Transitions, and Status. The active category is tab-scoped view state and is restored
with the tab. Workbench targets and diagnostic links select the owning category before revealing,
flashing, or focusing a section or field.

## Stored Data

Distribution Notices authors `/settings/distributionNotices` as undoable Project-wide references
to existing `.txt` or `.md` Project files, each with an optional display name. The Project-wide
relationship is unconditional: every Runtime Package includes the notice. An Asset's
`distribution-notice` attachment instead applies only when that physical Asset is included by the
export's pruning and localization closure. Shared references to a single Project path do not
duplicate its packaged bytes, and missing/invalid applicable notices block export. The editor
watches Project-wide notice paths for external changes and missing-file diagnostics. The CLI's
`validate` command verifies authored notices; Runtime Package preparation and verification also
pin their exact original bytes. See `docs/runtime/PACKAGE_EXPORT.md` for the package contract.

Project Settings edits the authoring project document through undoable command-bus operations. It
does not write editor preferences, runtime user settings, or game progress. Editor preferences remain
in the Electron `noveltea-preferences` store; runtime user settings and typed saves use their separate
C++ versioned contracts.
Runtime → Session Stages edits the ordered `/sessionStages` manifest list. Each
entry has a unique slot, standalone Stage, optional order and viewport bounds,
visibility, input admission and modal-activity policy. Moving a row changes the
equal-order tie break without changing its slot. Each list operation is a separate
undoable Project Settings command and uses the same scoped autosave owner.

Profiles edits the Project's Player Profile multiplicity, Unlock declarations and recursive
Profile Property State Shapes with typed defaults. Unlocks select named Messages for their
optional title and description and an optional Asset. Input Actions declares custom action IDs
and up to two default keys per keyboard/gamepad device. Both use the Project Settings
save owner and native validation; they do not change any live Player Profile or player
input override. Runtime also owns the optional non-null object State Shape for Dialogue
line metadata and the Dialogue System Layout selection.

Audio links directly to voice-only locale declarations in Localization → Languages, because
the Localization save unit owns `i18n/project.yaml`, not `project.yaml`. Voice-only locales
are selectable in Localization → Assets, restricted to Audio Assets; they are never offered
as text translation targets. A locale with mappings cannot be removed until those mappings
are removed, and native validation requires at least one localized audio variant.

Rollback edits the authored Runtime Session history policy at `/settings/rollback`: enablement,
maximum steps, byte budget, and whether traversal may cross choices, Room transitions, or Stage
activities. Empty numeric overrides retain the engine defaults. These controls use the same
undoable Project Settings owner; they do not toggle capture in an individual Live Preview.

The Project owns one canonical Inventory (`inventory`, displayed as `Inventory`). Project Settings
authors its starting contents directly: adding an Interactable creates an exact declared Interactable
Instance located in that Inventory, stackable Definitions expose an initial quantity, and removing a
row moves that exact Instance to `unplaced` rather than deleting its identity. Characters,
Interactables, and Features may still declare their own owner-local Inventories independently.
ComfyUI connection settings and workflow-library management are machine/user-level surfaces shared with the headless CLI. Shared user workflow packages live beneath the NovelTea user configuration root, while project-local packages remain contextual to the saved Project. Project Settings only shows a compact workflow summary and a Manage button; it must not write server URLs, enablement, default workflow preferences, or workflow-library state into the authoring project document.

The Cursors category owns Project-wide cursor semantics. Defaults select the Project Default and Pointer cursors from explicit system, named, or hidden targets; Hotspot additionally supports inheriting Pointer and does so by default. Named cursors are flat Project-global records containing only a lowercase kebab-case ID, one physical Image Asset reference, and integer source-pixel hotspot coordinates. System semantic names and the `rmlui-` prefix are reserved. Artwork must be a valid static image no larger than 128×128, and hotspots must remain strictly inside its source dimensions. Cursor artwork is not localized: runtime and focused Layout preview use the source physical Asset. The editor previews the artwork and hotspot and changes the OS cursor only inside the explicit Test Cursor area, never merely by hovering a settings row. Renaming a named cursor is an explicit reference-safe refactor: Project defaults, Room and Interactable Hotspot fields, recognized inline RCSS `cursor:` declarations, and statically provable `noveltea.presentation.cursor.set("...")` calls are rewritten in the same undoable command. Computed Lua cursor names are surfaced as refactor risk instead of guessed. Normal deletion is blocked while known references remain; Force Delete removes only the definition and deliberately leaves references untouched so validation can report the dangling usages rather than silently retargeting them to a system cursor.

The Asset Memory category owns reusable Project deployment/simulation policies at
`/export/assetMemoryPolicies`. A named policy has a stable generated ID, editable unique name,
Low/Balanced/High base, and explicit inherited/override controls. Total and absolute Warm
prepared-CPU/GPU/audio overrides are edited in MiB, and the editor shows resolved
Desktop/Android/Web values together. Warm percentages are not an active authoring setting; older
percentage-authored Project data is converted to absolute Warm bytes at load before Project Settings
edits it. Export profiles reference these policies by ID; deletion
is disabled while references remain. The policies are deployment/tooling configuration and are not
compiled into gameplay content.

## Editing and Save Behavior

Project Settings has no whole-form draft and no Apply action. Every structurally representable
control edit is dispatched immediately through an undoable command and becomes part of the
authoritative working document. This includes semantically invalid but representable values such as
empty required strings, malformed colors, zero or negative numeric values, and unresolved record
references. Project loading also retains an invalid-but-present string at
`/settings/display/worldRasterPolicy` for settings recovery, with an error diagnostic; a missing or
non-string value remains structural corruption. This does not relax strict validation for saving,
compilation, or export. Validation reports those values without reverting, normalizing, or unloading the
project. Mode-switching controls may atomically replace fields that are inactive under the selected
mode so the command never creates a transiently invalid combination.

Numeric text that is not yet representable by the project type, such as an empty required number,
`-`, or `1.`, is stored as one field-level pending input keyed by the `project:settings` save unit and
the field's JSON pointer. Pending input preserves the exact text through tab switches, project or
window close, and reopen. It remains internally dirty for recovery and close protection, appears as
an error in Problems when invalid, and blocks only the Project Settings save unit. It clears only
after the field commits a representable number or Project Settings is explicitly discarded. Ordinary
in-progress typing does not flash a manual-unsaved dot on the Project Settings tab.

Project Settings edits are autosaved after a 550 ms trailing debounce, once their native field
acknowledgments have settled. Typing updates its field presentation immediately; the native field
transport already coalesces keystrokes independently, and disk writes are never dispatched for
each keystroke. Autosave uses the ordinary native `project:settings` scoped Save, not Save All;
it must never persist unrelated dirty Rooms, records, or export profiles. The native working/saved document
difference for this Save unit determines when to queue persistence, including Undo/Redo; there is no
separate guess based on mutation event path prefixes. The tab dot indicates an owner that requires
attention (recovered changes, a blocked Save, or a failed Save), not an ordinary pending or in-flight
autosave. Raw-only invalid input triggers its own debounced blocked-attention check even when
no acknowledged content Save is queued. A blocked Settings unit cannot starve an independent
Export-profile Save; eligible units continue while the blocked unit retains recovery.
Absence of a queued timer is not evidence of a failed Save. Each Save acknowledges the
specific edit generation it persisted; newer accepted edits require a later scoped Save, rather than
being mistaken for an unsuccessful earlier Save. The recovery journal retains the physical dirty state throughout, even though ordinary autosave
is excluded from the editor-wide manual-Save indicator, status bar, toolbar Save icon, and File
menu Save/Save All enablement. Those surfaces share one Save-unit-policy calculation, so an
unrelated dirty Room still enables manual Save. Closing a normally autosaving Settings tab does
not prompt, since its native field intents and autosave controller survive the view's lifetime;
invalid raw input or a blocked/failed/recovered Save still requires resolution on final close.
Existing recovery is not silently committed merely because the Project is opened. Invalid raw input, external
conflicts, native mutation failures, and atomic groups spanning other Save units block autosave rather
than weakening native validation or widening the transaction. A failed Save retains its recovery,
reports its actual error in Project Settings, and stays visibly unsaved through further typing until
a subsequent native Save succeeds.

`Ctrl+S` still explicitly saves only `project:settings` when its tab is active. Save All can still
save unrelated valid units while leaving blocked settings dirty. Duplicate tabs share one logical
working/save state; closing the final view of settings requiring manual intervention uses the
normal Save / Don't Save / Cancel flow. Project and window close preserve any outstanding dirty settings and raw
input through editor recovery metadata; they must not silently commit an invalid value. Save As
copies the saved baseline and retained recovery without forcing invalid values into project content.
See `PROJECT_SAVE_UNITS_AND_RECOVERY.md` for the complete save and recovery contract.

Metadata uses existing project root fields:

```ts
project.name
project.version
project.author
project.description
```

Startup uses:

```ts
entrypoint
bootstrapModule // typed Script Module reference
```

Runtime defaults use:

```ts
inventories[0] // fixed { id: "inventory", label: "Inventory" }
interactableInstances // exact starting Inventory membership/location + quantity
settings.inventory.defaultLayout
settings.ui.systemLayouts.title
settings.ui.systemLayouts.game-hud
settings.ui.systemLayouts.command-builder
settings.ui.systemLayouts.pause-menu
settings.ui.systemLayouts.load-menu
settings.ui.systemLayouts.settings-menu
settings.ui.systemLayouts.modal
settings.ui.systemLayouts.debug-overlay
settings.text.defaultFont
settings.text.fontStack // ordered Project fallback font Assets
```

Title-screen and app/package identity use:

```ts
settings.titleScreen.titleImage
settings.titleScreen.showProjectTitle
settings.titleScreen.showAuthor
settings.titleScreen.subtitle
settings.titleScreen.startLabel
settings.app.icon
settings.app.displayName
settings.app.shortName
settings.app.publisher
settings.app.description
settings.app.defaultLocale
settings.app.localized
settings.app.applicationId
settings.app.saveNamespace
settings.app.versionName
settings.app.buildNumber
settings.app.launchImage
settings.app.themeColor
settings.app.accentColor
settings.app.launchBackgroundColor
settings.app.desktop
settings.app.web
settings.app.android
settings.display.referenceResolution
settings.display.worldRasterPolicy
settings.display.barColor
settings.accessibility.uiScale
settings.accessibility.textScale
```

Display settings default to a `1920 × 1080` reference resolution, `capped` world raster policy, and
black presentation bars. Aspect ratio and orientation are derived from the reference dimensions and
are read-only. `Change Reference Resolution...` opens an explicit confirmation dialog; both
dimensions must be positive integers, and the resulting undoable command changes only the two
reference-dimension fields inside the Project Settings save unit.

The world raster policy is either `capped` or `native`. UI and text accessibility policies are
independent and each store `enabled`, `minimum`, and `maximum`. Their defaults are enabled with a
`1.0` to `2.0` range. Disabling a policy makes its effective scale `1.0` without deleting or changing
the authored range. Positive dimensions, raster-policy values, six-digit colors, and finite positive
scale ranges are semantic requirements enforced through diagnostics and Save blocking rather than
lossy input coercion. Enabled ranges must include `1.0`.

Invalid present values remain authoritative in the Project Settings editing view. Missing fields use
schema defaults, while malformed but structurally recoverable values remain visible for correction.

Room navigation transition controls are conditional. `Cut` hides duration and fade color, while
`Fade` and `Dissolve` expose duration and only `Fade` exposes the shared color picker. Inactive
duration and fade-color values remain stored so authors can cycle between kinds without re-entering
them. Compilation canonicalizes the active runtime transition: Cut uses zero duration, and non-Fade
kinds ignore the stored color. Selecting an animated kind supplies a valid default only when no
positive duration has been authored yet.

## Built-In Fallbacks

System layout roles and text fonts support built-in fallback behavior. A `null` or an
absent system layout role means the built-in engine layout for that role is used. Text shaping
prefers an explicitly authored Layout/text family (or the Project default font), then the active
locale's configured fallback stack, then the safe engine/system fallback. `settings.text.fontStack`
is the ordered Project-wide fallback stack; Localization language settings may replace that stack for
one locale. This keeps built-in title/menu/HUD documents and multilingual text compatible with
project-authored replacements.

```ts
settings.ui.systemLayouts.title = null       // built-in title layout
settings.ui.systemLayouts.game-hud = null         // built-in gameplay HUD layout
settings.ui.systemLayouts.command-builder = null  // built-in Command Builder layout
settings.ui.systemLayouts.pause-menu = null       // built-in pause menu layout
settings.text.defaultFont = null             // built-in default font
settings.text.fontStack = []                 // no Project-specific fallback families before system fallback
```

Project layout/font records can override those fallbacks. The editor writes only `settings.ui.systemLayouts` for engine UI role overrides.

## Entrypoint and startup

The entrypoint is a strict Room, Scene, or Dialogue union. Project Settings exposes only those three collections for the entrypoint. Bootstrap is configured separately by selecting one Script Module through `bootstrapModule`; Project Settings does not embed startup Lua. The selected module executes synchronously in each fresh Project VM and may import other Script Modules by stable ID.

Package Export remains strict: a missing or unresolved entrypoint blocks export.

## Validation

Project Settings adds typed validation for:

- project title;
- semver-like project version warnings;
- required Bootstrap Module reference and target existence;
- system layout role refs;
- default font refs, which must point to font assets;
- title image refs, which must point to image assets;
- project icon refs, which must point to image assets.
- required display name, canonical reverse-DNS application ID, save namespace, and version name;
- positive shared and platform build numbers/version codes;
- normalized BCP 47 default and localized locale tags;
- launch image refs, which must point to image assets;
- six-digit identity and launch colors;
- positive integer reference-resolution dimensions;
- `capped` or `native` world raster policy;
- six-digit presentation bar color;
- finite positive UI/text scale ranges with ordered bounds and `1.0` included while enabled;
- platform-specific Android, Apple, Linux, and Windows identifier overrides.

Ordinary validation failures are shown in Problems and through `aria-invalid` field highlighting.
Selecting a Project Settings diagnostic opens the logical settings tab, scrolls the internal editor
container to the owning control, flashes it, and focuses it. Save does not open a separate validation
modal.

New projects persist a stable default identity derived from the project ID. Existing projects with
only `settings.app.icon` retain that icon and receive normalized defaults from project metadata when
read. Identity edits replace the normalized app object through the command bus, which persists those
defaults instead of regenerating them later.

`editor.lastSuccessfulPlatformExportIdentity` is exporter-owned editor metadata, not project
content. The retired project-content export identity field is invalid under the current strict
project schema and is not migrated or stripped during project open or persistence. Platform
readiness compares the selected target's effective application ID and save namespace with the last
successfully published identity. A change requires explicit confirmation because installed
application identity or save locations may change; cancellation publishes nothing, and existing
save data is never moved silently. The metadata record is flushed only after final target
publication succeeds and does not dirty a content save unit.

Missing default layout/font is not a validation error because built-in fallbacks exist. Missing entrypoint remains a general authoring warning but a package-export error.

Stable diagnostic codes, ownership paths, runtime/package classification, platform target scope,
and permitted fallbacks are listed in `PROJECT_VALIDATION_DIAGNOSTIC_MATRIX.md`.

## ComfyUI Workflows

Project Settings no longer manages workflow packages directly. It shows:

- total active workflows visible to the project;
- project-local workflow count;
- invalid project-local workflow count;
- a `Manage` button that opens the editor-owned `ComfyUI Workflows` tab.

The `ComfyUI Workflows` tab manages built-in, shared-user, and project-local workflow sources. Project-local workflow files still live under the authoring project's `workflows/` directory, but importing, copying, deleting, repairing, revealing, and verifying workflow packages belongs in the manager instead of Project Settings. Shared server URL, request timeout, and workflow defaults keyed by extensible dotted classifications live in the NovelTea user configuration root; ComfyUI enablement and periodic connection cadence remain editor preferences. Global Settings derives its default-workflow selectors from the effective generic catalog, preserves configured IDs that are temporarily unavailable, and does not write ComfyUI machine state into the Project document.

Workflow import expects ComfyUI API workflow JSON exported with `File -> Export Workflow (API)`. Ordinary ComfyUI save files include visual editing data and are not the import format for this editor path. Installed manifests use the generic Workflow Manifest V1 public-ID contract documented in `../comfyui/WORKFLOW_IMPORT.md`; optional image classifications guide current editor inference but are not the manifest execution schema.

Renaming important ComfyUI nodes before export is optional but improves automatic binding and later repair. Recommended title markers are:

```text
noveltea.prompt
noveltea.negativePrompt
noveltea.sourceImage
noveltea.maskImage
noveltea.width
noveltea.height
noveltea.seed
noveltea.steps
noveltea.cfg
noveltea.filenamePrefix
noveltea.output
```
