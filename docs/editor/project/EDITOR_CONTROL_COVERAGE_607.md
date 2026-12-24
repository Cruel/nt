# #607: Project-wide editor control audit and coverage gate

#927 records the controls added since the previous snapshot. The Stage scene tree,
node inspectors, scrub fields, text inspector and viewport toolbar publish authored
changes through Stage-owned manual-save semantic commands (S); search, expansion,
popover, selection and uncommitted numeric drafts are local (O), and scrub fields
debounce live commits. Stage video transport controls are preview-local (O). Scene
video step fields and Stage playback fields replace the owning Scene instruction (S).
Full Game Preview video quality, reset, resume, retry and background-task controls,
the Asset "open" actions, and the Script Module source link are local (O).
Evidence: `stage-scene-tree.test.tsx`, `stage-node-inspector.test.tsx`,
`stage-text-inspector.test.tsx`, `stage-editor.test.tsx`, `scene-editor.test.tsx`
and `full-game-preview-editor.test.tsx`.

#784 adds Model Asset inspection refresh, scene/preview selection, binding
drafts and cancellation, and Stage import dialog choices/review as local (O)
controls. Binding Apply and Remove are Asset-owned manual-save semantic (S)
commands, guarded by current Project and Model source revisions. Texture
extraction publishes staged bytes and both Asset owners in one auto-commit
workflow (S); failure discards staged bytes. Stage import re-plans before
publication and commits the Model binding changes and new Stage atomically
(S), then opens the Stage locally. The Model Asset inspector, Model Stage
import dialog, binding operations, and native command store tests cover
the inspection, review, transaction, cancellation and Undo/Redo boundaries.

#785 adds Model Asset and Stage occurrence clip audition, focused-document
admission/failure, lease and playhead callbacks, asset/scene selection before
attachment, viewport Model Node selection and override mode drafts as local
controls (O). Stage Model attachment/removal, scene and root membership,
root ownership (including compensating Stage transform), exclusions, texture
overrides, initial clips, sparse node channel edits and tracked Input Region
selectors use native Stage-owned manual-save semantic commands (S). The
inspector checks the current Model source and Project revision before the
attachment transaction; a failed or stale selection cannot publish a partial
root ownership change. Motion Track Model Node lane selectors edit the
Motion Track owner (S), while preview sampling remains disposable (O).
The shared Model playback fields keep owner, address, action and parameters
in a local draft until validated Apply (S) replaces the owning Scene
instruction or Dialogue cue atomically and strips irrelevant action fields.
Evidence: `model-asset-inspector.test.tsx`, `stage-editor.test.tsx`,
`motion-track-timeline.test.tsx`, `scene-editor.test.tsx` and
`dialogue-editor.test.tsx`, covering focused selection, admission, native
history, Model Node gesture undo/redo, qualified playback and lane identity.

#807 extends the shared Model playback draft with eight local (O) controls:
morph binding, animation layer, blend mode, layer weight, subtree mask, morph
weight, node visibility and crossfade duration. Each change stays in the
component draft; validated Apply remains a single owner-scoped semantic (S)
Scene instruction or Dialogue cue replacement. Action changes strip irrelevant
parameters, and acknowledged Undo/Redo resets the local draft. The shared
Model playback field tests exercise these draft and Apply boundaries.

#810 separates the Motion Track Model Node and morph selectors. The morph
selector is a validated Motion Track-owned semantic edit (S), requiring a
nonempty logical morph binding on scalar keyframe lanes. The node selector
remains limited to non-morph lanes. Neither changes the preview clock.
`motion-track-timeline.test.tsx` verifies the required morph selector,
scalar values, additive mode and rejection of a conflicting node selector.

#806 adds Model Asset and Stage layered audition controls (O), including
clip add/remove, playback policy, layer masks, fades, sparse morph weights,
and visibility overrides. Asset audition updates only focused preview state;
Stage audition sends revision-qualified disposable preview requests. The
shared Stage `ModelPlaybackFields` also edits authored initial clips and
sparse morph/visibility overrides through the parent Stage-owned semantic
command (S). Numeric inputs retain raw text until valid blur (F); selectors,
checkboxes and explicit add/remove actions pass sparse updates to their
owner. Character Model profile, Pose, Expression, Appearance, Gesture, Idle,
and automatic animation controls in `ModelCharacterFields` use the parent
Character record's manual-save edit path (S), with local selection/name
drafts and numeric blur validation (F). Profile preview selection remains
disposable (O), never an authored default selection. Evidence:
`model-asset-inspector.test.tsx`, `stage-editor.test.tsx`, and
`character-editor.test.tsx` cover the focused audition, native owner edits,
and Character profile/automatic animation boundaries.

#800/#804 extend the Model Asset binding draft with per-channel Image and
Material selectors (O until the existing revision-checked Apply command).
The Model Stage import default-light checkbox is a local review option (O);
changing it invalidates the staged import plan and the final import remains
atomic (S). Engine3D Material alpha mode and sidedness selectors commit
through the Material owner (S); cutoff is an uncontrolled numeric field
validated on blur (F/S). The World3D Stage tone-mapping selector and Light,
Mesh, and per-slot Model Material application controls use revision-checked
Stage-owned semantic leaf updates (S). Light numeric fields and inherited
alpha cutoffs retain their local raw input until blur, reject out-of-domain
values and do not issue a patch per keystroke (F/S); toggle/select controls
commit the corresponding validated sparse override (S). These controls
introduce no separate Save unit. Evidence: `material-editor.test.tsx`,
`stage-editor.test.tsx`, `model-stage-import-dialog.test.tsx` and
`model-asset-inspector.test.tsx`; the Stage editor covers Undo/Redo and
removing inherited overrides, and import review covers disabling light seeding.

#774 adds local (O) waveform loading, retry, playback, scrub/playhead and Test Loop
audition controls to the Audio Asset editor. Numeric and drag drafts are local;
enable, clear, and valid blur/Enter or pointer-release edits are one atomic,
Asset-owned manual-save CommandBus transaction (S) for the entire loop range.
Cancellation and audition do not change the Project. `asset-editor.test.tsx`
covers fallback edits, drag, undo/redo and audition cleanup.

The Stage editor introduced by #661 classifies Layers selection and
Edit/Preview switching as local controls. Native viewport moves produce a
disposable sample until release, then one manual-save CommandBus transform
transaction attributed to the Stage record. Inherited Composition children
are inspectable only. The coverage snapshot includes the Stage route and its
lease/document callbacks; transaction and widget gesture tests exercise the
release and cancellation boundaries.

The resident Stage preview playhead is a local control (O): Live, Scrub, and
time changes send generation-scoped preview commands, never Project patches or
Command History entries. Stage editor tests cover the preview-only boundary.

The shared Motion Track timeline extends O controls to play/pause, loop,
zoom, row selection and preset inspection/navigation. Track structure, policies,
keyframes and markers are S controls: one validated native CommandBus mutation
per choice, blur/Enter or pointer release, with transient field/drag drafts
registered for gesture cancellation. Inline edits use the Stage or Composition
Save Unit; preset edits use the standalone Motion Track record Save Unit.
`motion-track-timeline.test.tsx`, `stage-editor.test.tsx` and
`composition-editor.test.tsx` cover canonical edits and owner boundaries.

Composition preview space and test inputs are local controls (O), with
numeric/vector/text drafts held until blur or Enter. Mounted Composition
inputs use the same typed controls, but the commit is a Stage-owned semantic
edit (S); reset removes the sparse override rather than writing a copy of the
definition default. Composition and Stage editor tests exercise those boundaries.

Composition Contract controls stage a local draft (O), registered with the
workbench draft-dirty store. Applying that draft is one native Composition-owned
semantic edit (S), including input declarations, defaults, signal declarations,
and selected-node bindings and emissions. Applying a stale draft is rejected,
and discarding it does not mutate the Project.

Stage and Composition Edit share the native viewport transaction queue (S).
Standalone gestures target only the Composition Save Unit, whereas mounted
position/scale/pivot handles target the Stage's sparse input map. Selecting
an exposed handle and choosing a tool are local controls (O). Preview
space/input changes invalidate the previous gesture configuration.

World3D Grid visibility and World/Local manipulation orientation (#691/#692)
are local controls (O). They reconfigure the lease-scoped native preview
without writing a Project field or adding Command History entries. The
orientation selector adds one onChange callback and Grid adds one onClick;
the existing tool callback also handles Select. The combined native
viewport pixel and gesture certification exercises these configurations.
#693 adds the local (O) Canvas Pivot Edit toggle to StageEditor. It changes
the native viewport configuration only; a completed pivot drag submits one
Stage- or standalone Composition-owned speculative CommandBus transaction (S)
carrying both position and pivot. Both fields must be writable. Mounted
Composition pivot-input handles and World3D retain raw pivot manipulation.
Cancellation creates no history. The Stage editor and viewport
pivot-edit tests cover the atomic command and wire boundaries.

#694 adds local (O) snapping enable/step controls and Frame selection, with
orientation and axis controls disabled for multi-node selection. These alter
only the lease-scoped editor view or native gesture policy, not Project data.

#733 adds the Edit Regions button for an eligible standalone Stage Visual.
Opening Hotspot Focus is a local navigation action (O): it captures the selected
Visual and its canonical Input Regions into a tab-owned draft without changing
the Project. Draft edits are local (F); Apply is a Stage-owned semantic
transaction (S), guarded by the captured origin and mask-source evidence.
The Stage Visual Focus session and fields tests exercise the projection,
editing and transaction boundaries.

#734 adds the Stage ownership panel and neutral attachment inspector. Opening a
referencing Room is local navigation (O). Continuity, Region and Drop Surface
declarations are Stage-owned semantic edits (S) through the acknowledged
native command queue. Number and ID entry remains local until blur; discrete
choices and explicit add/remove actions commit one command. Stage editor
tests exercise Room navigation and undo of continuity and attachment edits.
World InputBox face and Drop Plane edge resizing uses the native viewport
gesture queue (S), preserving other attachments and node transforms.

Phase 1 spatial authoring completion adds local Stage/Composition new-node
drafts and selection (O), with explicit root/child creation and removal (S)
committing only the owning record's tree through the native command queue.
Room Stage selection for a new mount and opening the referenced Stage tab are
local controls (O); adding, removing, reordering and restoring implicit Room
presentation are native semantic list edits (S) owned by the Room Save unit.
Stage, Composition and Room editor tests cover those boundaries, including
undo, and native reconciliation tests exercise physical Save/reopen.

#684 distinguishes selecting an existing Room mount by its slot ID (O) from
opening the referenced Stage (O, double-click or explicit Open button). Both
are local selection/navigation controls, not Project or Save Unit mutations;
the Room editor test covers repeated mounts, reorder, selection and navigation.
The native Room viewport lease and mount-selection event are also O controls.
They correlate native picks with the admitted revision and slot; selection and
opening an external Stage or Composition editor never issue a Room or Stage
Project mutation. The Room native parity test covers this boundary and revocation
on entering Preview.

#735 removes the legacy Room composition, camera collections, visibility,
material and geometry controls. Room Stage mount selection, Edit/Preview,
inline Stage opening/closing, extraction dialog and pending choices are local
(O); extraction is one acknowledged cross-record semantic command (S). Camera
selection, slot claims and occupants, group IDs (blur), conditions, ordered
reachability rules, Drop Surface claims and neutral Input Region bindings are
Room-owned semantic edits (S), using native CommandBus mutations. The candidate
node, instance, region and reachability selectors remain local (O) until the
explicit add action. Stage attachment editing owns inline changes through the
Room Save Unit, while external Stage navigation changes no Project data.
Interactable legacy hotspot collection controls are retired; visual selection
and the Visual Focus editor retain their existing local/semantic boundary.
The Room editor mount, slot-claim, reachability and region-binding tests cover
these commands and undo; the Stage editor tests cover inline owner routing.

#826 adds the humanoid asset metadata inspector (read-only, O), local
revision-qualified VRMA catalog loading, expression/spring/clip audition (O),
and humanoid fields in the Stage and Character editors. Gaze, IK and wind
fields use local validated drafts followed by explicit owner-scoped semantic
Apply (S); Character profile changes belong to the Character Save Unit and
Stage attachment changes to the Stage/Composition owner. External VRMA
selection and humanoid Expression/automatic animation edits preserve the
same authored ownership. Scene/Dialogue playback instruction fields remain
local drafts until the owning instruction's validated atomic Apply (S).
The coupled MToon pipeline controls commit Material-owned parameter updates
(S), not independent writes of the packed vector's components. Existing
`model-asset-inspector.test.tsx`, `stage-editor.test.tsx`,
`character-editor.test.tsx`, `model-playback-fields.test.tsx` and
`material-editor.test.tsx` cover the relevant preview-only versus authored
history boundaries, including sparse history restoration.

This is the closed-world inventory of the editor's visible control callbacks
following the immediate-native-field migrations in #603–#606. Its machine-readable
counterpart is `editor/scripts/editor-control-coverage.json`. Every `.tsx` module
under `editor/src/renderer/editors/` is inventoried, including nested property,
selection, list, preview and import controls, whether or not it contains a JSX
callback. The inventory currently covers **92 modules and 1,968 JSX callback
sites** (`onChange`, `onBlur`, `onClick`, `onValueChange`, custom semantic callbacks,
etc.). This count is a *source coverage* measure, not a claim that there are
1,968 distinct native mutations. The Stage focused-document failure callback
retires a released speculative sample; it issues no Project mutation.

Phase 5A (#766) adds Dialogue Window and seen identity fields, Scene Rollback
barriers, typed Profile declarations, Input Action bindings, Rollback settings,
Voice locale declarations, and authored Test seed/history fields. Their accepted
record and Project edits are native commands (S); local new-ID and JSON drafts,
selection, invalid intermediate JSON and popover state (O) do not independently
mutate the Project. Preview Player controls are runtime-only (O): inspect,
seed, reset and settings commands target the admitted ephemeral preview
generation, not an authored Save unit. Evidence is in the Dialogue, Scene,
Project Settings, Localization, Tests editor and Preview Player controls
regression tests, including undo/redo for accepted authored changes.

The Play runtime startup recovery adds one non-content (`O`) Retry Play preparation
button to `preview/FullGamePreviewEditor.tsx` (`onClick`: 34 → 35). It only
reissues native working-revision preparation after a failed startup; it does
not mutate authored Project state or bypass native admission. Regression
coverage includes `full-game-preview-editor.test.tsx` and
`full-game-preview-bootstrap-race.test.tsx`.

The #617 candidate repair source editor extends the inventory by one route and
module. It uses an explicit source buffer and candidate-specific physical CAS
instead of an admitted Project Save unit. Its regression evidence is
`project-candidate-repair.test.ts`.

The former #619 Fix/All/All Errors buttons have been removed from the
candidate YAML editor. Failed-Project Open now offers **Manual Edit** (opens
this raw source editor) or **Fix** with a Sparkles icon (opens the separate
AI Repair dialog). Its former Open Project button was removed: Save now
performs a native read-only validation and automatically opens the candidate
only if ready, the tab is still active and no Project switch intervened.
The sole remaining click callback is the conflict-only Use Disk action.
Ctrl+S and the workbench Save command now share the same native Save, validation,
and automatic-open path. Source Save remains **F**, subject to main-owned
candidate CAS; admission still requires the exact revision-bound native
readiness token. There are no duplicate Save or Inspect Disk buttons. Diagnostic
markers remain visible in the source editor. The candidate Problems panel likewise shows just one
Manual Edit and one Sparkles Fix action, not per-diagnostic Fix buttons.
Both Problems and the source editor read syntax feedback for the same
unsaved buffer from the candidate store; native results remain authoritative
for saved source and independently diagnosed files. The no-Fix-toolbar
regression is `candidate-repair-editor.test.tsx`; Problems synchronization
is tested in `bottom-panel.test.tsx`. AI prompt regression coverage is in
`repair-prompt.test.ts`, `repair-prompt-dialog.test.tsx`, and
`workspace-new-project.test.tsx`.

The gate is run by `pnpm -C editor exec vp run check:editor-control-coverage` and by
`pnpm -C editor run check` (through `check:types`). It fails for a new or removed
editor module, an added/renamed route-to-component binding, and any changed
set/count of JSX callbacks in a known module. The route inventory covers **39
registered editor types**.
Each affected control must be reviewed for its owner, projection, command,
Save semantics, and test before updating the manifest. A same-count replacement
is **not** mechanically detected: code review and the per-family regression
tests remain necessary. The gate does not prove a physical desktop frame-time
bound. No renderer-owned authoritative Project or second YAML writer was added.

## Contract classifications

- **N — Native field draft.** Editable fields with a stable JSON Pointer and
  logical Save owner use `useProjectField`/`ProjectField*` and synchronous
  overlays. Native acknowledgments, Undo, validation, persistence and Save
  barriers remain authoritative. Errors and conflict resolution remain visible.
- **S — Semantic transaction.** Stable-ID list changes, reference moves,
  discriminated variants, structural edits and exact Instance edits use the
  shared semantic planner/command. Local member fields are projected when
  independently editable; multi-owner changes are never broken into unsafe
  scalar patches or array-index identities.
- **F — Explicit form or source buffer.** A transient input or multi-field form
  changes only a local staging buffer until a deliberate Apply, Save, Create,
  rename-on-blur, import or transaction commit. It does not await native ack to
  display entered text. A form's pending command must still obey the Save barrier
  and session boundary. This classification does **not** authorize a direct
  native-acknowledgment-gated controlled value.
- **O — Non-content.** Search, selection, diagnostics, preview navigation,
  zoom, playback and external-generator parameter controls do not mutate
  authored Project state during input.

## Per-route and nested-component crosswalk

Paths with `<id>` denote an exact stable record or item ID, not array indexes.
Each row represents the named control family/group; the full JSX callback
manifest enumerates every contributing file, including children with zero
callbacks. `record:<collection>:<id>` is the logical Save unit unless noted.

| Routes/modules | Controls or groups and authoritative backing | Projection and commit boundary | Classification; regression evidence |
| --- | --- | --- | --- |
| Asset Detail (`assets/AssetEditor`) | Sampling `/assets/<id>/data/sampling`; Asset tag chips `/editor/recordMetadata/assets/<id>/tags` | N: `useProjectField`, native `addAtPath` for optional sampling, semantic `entity.updateMetadata` for tags plus registry. Alias rename/import and deletion are separate explicit commands | N/S/F; `asset-editor.test.tsx` (500/1,000-ms tag hold) |
| Video Asset (`assets/VideoEncodingInspector`, `VideoMarkersInspector`) | Encoding, source cues and localized timing | F/O. Local add form and locale selection. Commit encoding and marker changes as explicit patches. Unchanged inherited times remain sparse. Replace Source uses the existing file transaction. | F/O. `asset-editor.test.tsx`, `asset-operations.test.ts`, `video-import-queue.test.ts` |
| Asset Attachments (`assets/AssetAttachments`, `AssetEmbeddedMetadata`) | File paths, attachment-purpose, display names, sidecar metadata and preview | F/S: local relink/move/rename drafts; attachment purpose selection staged immediately across inspection/native acknowledgment with recoverable failure status; validated file transactions and typed attachment operations; inspection/preview is O. Do not turn a physical file or multi-asset operation into a field patch | F/S/O; `asset-attachments.test.ts`, `asset-editor.test.tsx` (500/1,000-ms purpose hold) |
| Asset Library (`assets/AssetLibraryEditor`, `AssetPreview`) | Search/filter, tag filters, browse/selection; inline rename; drag Image Asset to Canvas viewport | O for filters and drag initiation (no mutation), F for staged rename followed by `entity.updateMetadata`, workflow for import/generation; drop commits a Stage-owned command only after native projection and revision checks | O/F; `asset-library-editor.test.tsx`, `stage-editor.test.tsx`, `stage-viewport-widget.test.ts` |
| Archetypes (`archetypes/ArchetypeEditor`) | Kind `/archetypes/<id>/data/instanceKind`, base `/archetypes/<id>/data/base`, inherited property and override configuration | N: immediate `useProjectField` with semantic `archetype.setKind`/`archetype.setBase` that atomically clear incompatible overrides; F: explicit configuration/Property Manager Apply | N/S/F; `archetype-editor.test.tsx` (500/1,000-ms hold), `archetype-semantics.test.ts` |
| Chapters (`project/ChaptersEditor`) | Existing chapter label and color `/editor/chapters/records/<id>/{label,color}`, chapter create/delete/assignment controls | N: `ProjectFieldInput` with `project.renameChapter`/`project.setChapterColor`; F/S: local create/assignment state until explicit structural command | N/F/S; `chapters-editor-buffering.test.tsx`, `project-chapters-operations.test.ts` |
| Tags (`project/TagsEditor`) | Registry color `/editor/tags/records/<key>/color`; unused-tag deletion | N: shared Project field plus `project.setTagColor` (creates missing registry entries); S: explicit unused-tag remove | N/S; `tags-editor-buffering.test.tsx`, `authoring-tags.test.ts` |
| Project Settings (`project/ProjectSettingsEditor`) | Project name, app, display, accessibility, audio, cursor, notices and individual selectors | N: narrow `/settings`, `/project`, `/entrypoint` and related owned paths via `useProjectField`/`ProjectField*`, with grouped semantic settings commands; F/S for resolution/asset/import dialogs and coordination | N/F/S; `project-settings-editor.test.tsx`, `native-field-drafts.test.tsx` |
| Room navigation transition policy (`rooms/RoomNavigationPolicyFields`, Project Settings and Room Exit editors) | Material, continuous Stage, motion track and easing selectors; project default at `/settings/presentation/roomNavigationTransition`, per-exit override owned by the Room | S: the nested selector emits a coherent transition to its owning editor; the project default uses `project.setRoomNavigationTransition`, and an Exit uses the existing stable-ID Room Exit update. No separate Save owner or direct document writes. | S; existing project-settings transition and Room Exit editing tests; dedicated nested-selector buffering is not independently certified here. |
| Typography (`typography/TypographyEditor`) | Font faces, defaults, fallback ordering, Text Styles, Material and locale overrides | F/S: validated local ID/field drafts and shared Select/Switch semantic commands against `/typography`, committed via the native CommandBus and scoped manual Save; O: preview-only sample, locale, style selection and playback controls. Pending/failing mutations disable effect switches and guard commits; ordinary validation findings stay in Problems. | F/S/O; `typography-editor.test.tsx` (shared select/switch, pending guard, diagnostics separation), native focused-preparation and parity witnesses |
| Stage Text (`stages/StageTextInspector`) | Text attachment content source, Message, markup, Text Style, alignment, wrapping, reveal and bounds | F: inline text and numeric drafts commit on blur; S: shared Select changes validate the complete attachment before passing it to the Stage-owned native command, preserving exact node ownership. Disabled inspector controls cannot initiate changes. | F/S; `stage-text-inspector.test.tsx` (localized labels, rejected invalid edit, selection and disabled state), `stage-editor.test.tsx` |
| Stage Controller (`stages/StageControllerInspector`) | Exact authored Stage/Composition node attachment, Activity declarations, explicit dependency families | S: validated attachment edits via a stable node path and native leaf patches; F: numeric/domain text committed on blur with recoverable semantic drafts via DurableStageInput, new names staged until Add; O: script quick-open | S/F/O; `stage-editor.test.tsx` |
| Controller preview (`stages/FocusedControllerControls`, `rooms/RoomNativeViewport`) | Play/Pause/Reset, typed Activity test inputs, terminal result; timeline playback availability; Inspect and Refresh native DevTools; Room ambient Controller controls and error display | O: disposable preview state, generation-scoped native commands; inputs never patch the authored contract or gameplay; timeline scrubbing resets preview; inspection reads native host snapshots and buffers. Room controls are available only for a committed current preview generation outside mount selection; errors update local preview state, not authored fields or Save units. | O; `focused-controller-controls.test.tsx`, native Room focused-preview host and preparation regressions |
| Stage mount and Activity authoring (`stages/StageMountFields`, `scenes/SceneStageFields`, `project/SessionStagesEditor`) | Scene Event Activity inputs/outcomes/branches, Scene mount/unmount and ordered `/sessionStages` | S: typed selectors, atomic list and slot operations through the existing Scene and Project Settings owners; F: validated slot/bounds/order text committed on blur with recoverable semantic drafts via DurableStageInput; O: contract inspection | S/F/O; `scene-editor.test.tsx`, `project-settings-editor.test.tsx` |
| Localization (`localization/LocalizationEditor`, `localization/VirtualTranslationList`) | `/localization` named/local messages, source, translations, usage notes, per-locale target, cue offsets, reconciliation and asset variants | F: uncontrolled source/translation and named-message metadata text is mounted only for the expanded row and held until blur; S: full target, locale, promotion/merge/demotion and reference rewrite transactions, with per-path Save ownership; O: filters, row expansion, numeric-only source visibility toggle and action-menu presentation. Both named and translation queues virtualize, retaining their expanded editor while scrolled away. Pure ASCII-digit local Messages with no authored locale target are hidden by default **only in the Translations queue**; extraction, target status, and stored project content do not change. No controlled native-acknowledged textarea | F/S/O; `localization-editor.test.tsx` (250-row virtualization, compact rows, numeric filtering and expansion), `localization-message-operations.test.ts` |
| Platform export/workflow imports (`project/PlatformExportEditor`, `ComfyUiWorkflowImportDialog`) | Profiles, source files, validation and import options | F/S: locally staged settings until explicit Apply/import/export; export writes are not Project field keystrokes | F/O; `platform-export-contracts.test.ts`, `comfyui-workflow-import-service.test.ts` |
| Animation (`animations/AnimationEditor`, `MotionPlaybackEditor`) | `/animations/<id>` canvas/track metadata, clip values, local playback | N for scalar fields, S for stable-ID track/clip edits, O for player controls | N/S/O; `animation-editor.test.tsx` (500/1,000-ms hold) |
| Character (`characters/CharacterEditor`) | `/characters/<id>` scalar presentation, state, location, inventory, traits | N for scalar fields; S for coherent location/state and stable-ID inventory or reference transactions | N/S; `character-editor.test.tsx` |
| Room and Stage mounts (`rooms/*`) | `/rooms/<id>` metadata, exits, Stage mounts, claims, camera selection, reachability, region bindings, inline Stage extraction; `/interactableInstances/<id>` exact occurrences | N for ordinary text; O for selection/navigation and pending choices; S for Room-owned mount and policy edits, exact Instance moves and inline Stage extraction. Nested presenters are not separate Save owners. | N/S/O; `room-editor.test.tsx`, `interactable-property-editors.test.tsx`, `stage-editor.test.tsx` |
| Interactable (`interactables/InteractableEditor`) | `/interactables/<id>` properties and traits; exact Instance fields with owner-resolved Save units | N for ordinary fields; S/F for Property Manager, nested definitions, exact Instance and graph-sensitive changes | N/S/F; `interactable-editor.test.tsx`, `interactable-property-editors.test.tsx` |
| Scene and shared Scene/Dialogue (`scenes/SceneEditor`, `scene-dialogue-fields`) | `/scenes/<id>` display/stage; stable-ID Event/track/terminal configuration | N for scalar/independent members; S for stable Event IDs, ordered timeline operations and referenced outcomes; O for scrub/preview | N/S/O; `scene-editor.test.tsx` and #604 audit below |
| Dialogue (`dialogues/DialogueEditor`, `DialogueGraph`) | `/dialogues/<id>` display and stage; stable-ID block, edge, media, cue and graph properties | N for independent fields; S for stable-ID membership, linked graph changes and semantic moves; O for graph viewport | N/S/O; `dialogue-editor.test.tsx`, #604 audit below |
| Speech synchronization and Voice ducking (#770, #771; Character, Dialogue, Scene and Project Settings) | Character profile speaking sync mode and voice RMS threshold; Dialogue Voice cue duck and speech sync; Scene Voice Event duck, speaker and speech sync; Project audio duck attack, hold and release milliseconds | S: Character profile changes use the existing stable-ID profile field draft (invalid RMS values are ignored); Dialogue replaces the addressed cue through its owning segment/block; Scene replaces the stable-ID Event and clears incompatible Voice attribution when purpose/action changes. N/F: Project Settings timing inputs retain invalid raw numeric input in the existing pending-input store and commit accepted integers through the audio settings owner. All accepted edits use the existing native mutation/Undo and manual Save ownership; no independent persistence or preview mutation. | S/N/F; existing `character-editor.test.tsx`, `dialogue-editor.test.tsx`, `scene-editor.test.tsx`, `project-settings-editor.test.tsx` suites; dedicated ducking toggle and timing tests in the latter three. |
| Phase 5B audio authoring (#775; Dialogue, Scene, Stage, Composition and Tests) | Dialogue Voice start offset; Scene Audio Event owner, start offset, loop mode/range and filter; Stage/Composition speech reactive drivers; typed desired-audio and filter expectations | S: Dialogue and Scene edits use existing cue/Event owner operations, with purpose/action-dependent fields changed together; Stage/Composition driver selectors and list operations commit the node's complete driver list through its revision-checked spatial owner. F: driver numeric fields use DurableStageInput with scoped recovery, and list removal is disabled while driver inputs are pending. Test expectation selectors and valid operands update the existing expectation owner; invalid operands remain in scoped pending-input recovery. Scene/Dialogue numeric playback controls use their existing direct replacement paths. No new Save unit or preview-only mutation. | S/F; `dialogue-editor.test.tsx`, `scene-editor.test.tsx`, `stage-editor.test.tsx`, `composition-editor.test.tsx`, `tests-editor.test.tsx`; `editor/scripts/certify-phase5b-audio-editor.mjs` exercises real Electron Undo/Redo, native Save All, exact scoped YAML serialization, CLI validation and reopen. Broader integration certification #776. |
| Test authoring (`tests/TestsEditor`, `TestSuiteEditor`) | `/tests/<id>` metadata, steps, assertions and run selection | N for independent fields; S for stable-ID step/expectation edits and structural test commits (including spatial targets, verification switches and Activity outcomes); incomplete Activity JSON input participates in normal pending-input recovery; O for run/diagnostics and spatial report warnings | N/S/O; `tests-editor.test.tsx`, `test-playback-panel.test.tsx`, #605 audit below |
| Interaction (`interactions/InteractionEditor`, `InteractionProgramEditor`, `SubjectSelectorEditor`) | `/interactions/<id>` typed rules, subjects and nested interaction program | N for independent values; S for typed rule/subject transitions and stable-ID arrays | N/S; `interaction-operations.test.ts`, #605 audit in the parent Save-unit documentation |
| Verb (`verbs/VerbEditor`) | `/verbs/<id>` labels, slot and interaction bindings | N for independent values; S for slot identity/ref changes and nested collections | N/S; `authoring-verbs.test.ts`, #605 audit in the parent Save-unit documentation |
| Layout/Map (`layouts/LayoutEditor`, `maps/MapEditor`) | `/layouts/<id>`, `/maps/<id>` scalar fields, geometry, nodes, locations | N for labels/scalars; S for stable-ID node/location changes and gestures, no positional-array native patches | N/S; `layout-editor.test.tsx`, `map-editor-buffering.test.tsx`, #606 audit below |
| Materials (`materials/MaterialEditor`, `MaterialsLibraryEditor`) | `/materials/<id>` sampler, shader path and parameter data | N for independent metadata; S/F for shader source, preset and compilation operations; O for list filters and native Material swatch Cube/Plane selection (#802), which changes only tab-local preview shape, not authored data | N/S/F/O; `material-editor.test.tsx`, #606 audit below |
| Traits and Variables (`traits/TraitsEditor`, `variables/VariablesEditor`) | `/traits` and `/variables` entries, typed properties and IDs | F: form-local modal or Property Manager edits until Create/Apply; S: atomic entity rename, type and property-list operations | F/S; `traits-editor.test.tsx`, `variables-editor.test.tsx` |
| Scripts, raw JSON and source (`scripts/ScriptModuleEditor`, `raw-json/RawJsonEditor`, `source/*`) | Authored script/JSON or source-file text; pre-admission candidate manifest | F: local editor buffer and explicit Save/Apply; source-revision and compiler transactions retain their own lifecycle, no per-keystroke Project clone. Source conflict **Continue Editing** is non-content (O): it returns focus without changing either version or clearing the Save barrier; Use Disk and Keep Mine remain explicit revision-checked choices. Candidate repair is independently scoped physical CAS, never a normal Project Save unit | F/O; `raw-json-editor.test.tsx`, `engine-shader-source-editor.test.tsx`, `project-files-navigation.test.tsx`, `project-candidate-repair.test.ts` |
| ComfyUI (`comfyui/*`) | Generator parameters, external workflows, generation instructions | F/O: local form and external service status; publication/import of produced assets is an explicit transaction | F/O; `comfyui-workflows-editor.test.tsx`, `comfyui-generation-service.test.ts` |
| Preview, utility and placeholder (`preview/*`, `utility/*`, `placeholder/*`) | Runtime controls, debugging, inspection, selection, saved test recorder, placeholder views | O: preview/selection does not change authored Project; F/S only for explicit recorder publish to Tests. Never treat runtime state as a Project field | O/F/S; `full-game-preview-editor.test.tsx`, `editor-registry.test.tsx` |

## Safety and acceptance invariants

1. **Synchronous presentation:** a controlled value changes in the same input
   event without waiting for `nativeProjectPatch`; a test may hold native
   acknowledgment 500/1,000 ms. A local-only source/form buffer also paints
   without native acknowledgment, but only its explicit commit is authored.
2. **Native authority:** one native ProjectSession working revision and one
   native patch/Save pipeline. Field commands are prepared from the latest
   acknowledged Project, with field-granular CAS; no full normalized Project
   replacement on a single keystroke.
3. **Owner and identity:** Save unit checks on every native field path;
   projected exact Instance fields must pass concrete Room/Definition ownership.
   IDs, graph refs, order, type variants and source-owned file operations remain
   semantic and atomic. Invalid raw input is recoverable and blocks its owner.
4. **Barriers and recovery:** Save/Undo/close/Use Disk wait for or resolve
   pending native fields; failures and concurrent changes do not silently
   discard drafts. Source, import and structural forms preserve their separate
   review, validation and publish boundaries.
5. **Future changes:** any JSX callback change must update the generated
   inventory **after** per-control classification, relevant 500/1,000-ms
   regression tests for controlled native inputs, and review of YAML source
   locality. A passing source snapshot is not a substitute for those tests.

## #607 focused automated evidence (2026-11-12)

- All field/ownership paths added here are covered in
  `project-field-identity-607.test.ts`: allowed exact paths reject mismatched
  Save owners; chapter/tag structural paths remain semantic-only.
- `asset-editor.test.tsx` covers 500/1,000-ms native holds for tag additions,
  optional image sampling and attachment-purpose selection; a native rejection
  persists across two views with explicit retry. `archetype-editor.test.tsx`,
  `chapters-editor-buffering.test.tsx`, and `tags-editor-buffering.test.tsx`
  cover 500/1,000-ms holds and native readback for independent fields.
- The control gate and its rejection test pass with 55 inventoried TSX modules,
  34 registered editor routes and 1,284 JSX callback sites. The complete
  editor `check` pipeline (format/lint/type/schema/coverage) passes without
  warnings or errors.
- The addon-backed full renderer suite was run on Linux x86_64 with Node
  24.16.0 and a native addon SHA-256 beginning
  `ec7b029a2e478a486aaec9f3bf3c26b24ca2`. Final verification passed:
  **310 test files / 2,352 tests passed**, 9 files / 94 tests skipped.
  An earlier full run had one `native-editor-session-controller.test.ts`
  source-transaction failure amid concurrent preview work; its standalone
  32-test rerun and the final full rerun both passed. This is automated
  evidence only, not physical interaction/packaged approval for #608/#609.

The host-specific physical next-frame target and human Feature Lab checks in
`PROJECT_SAVE_UNITS_AND_RECOVERY.md` are separate certification items and must
not be presented as passed merely because this source gate passes.
