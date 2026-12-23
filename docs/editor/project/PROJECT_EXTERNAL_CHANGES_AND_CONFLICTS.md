# Project External Changes and Conflicts

Native candidate lifecycle sessions use `NativeEditorObserverWatchService`
instead of the legacy watcher documented in the historical sections below.
Only one observer holds the current native `projectSessionId`; closing or
replacing that session disposes its subscriptions, and late events retain the
old session ID so renderer reconciliation discards them. The native worker
retains exact source revisions, per-owner conflicts and dirty recovery; the
main process does not reassemble a legacy Workspace after native observation.
The old watcher remains in the ordinary production path until #521, not
alongside an admitted native session. See the
[native main authority ledger](../../architecture/certifications/NATIVE_EDITOR_MAIN_AUTHORITY_BOUNDARY.md).

NovelTea projects are ordinary source trees, so the editor must coexist with file edits made by coding agents, source-control tools, and other editors. The project workspace watcher and reconciliation layer are the authority for those changes; there is no separate asset-only watcher and no whole-project content-fingerprint conflict gate.

## Watching and coherent publication

The main process owns one active-session-bound project-root watcher in `editor/src/main/services/project-workspace-watcher-service.ts` and one `ActiveProjectWorkspaceSession` for the active `projectSessionId`. Initial project open performs the cold authoritative authoring-source assembly and seeds that live session. `ActiveProjectWorkspaceSession` is the editor host adapter for the shared `ResidentProjectWorkspaceSession`; the shared core retains the coherent parsed project, per-authoring-file exact revisions, source ownership/index data, cached source reads, invalid-source state, transaction recovery, and the per-session serialization lane. Renderer/session-token lifecycle and watcher ownership remain Electron-main concerns rather than shared-core concerns. Renderer code starts and stops the watcher with the opaque session id; main derives the root from active authority, and watcher events carry that session id rather than a renderer-comparable root or manifest path. Every observed path is classified exactly once as authoring source, asset source, transaction observation, or ignored state. `.noveltea/` generated/local state and project-local `workflows/` are ignored except for transaction-settling observation. Canonical authored source is limited to the workspace manifests/fragments, `records/**`, `scripts/**`, and `shaders/**`; unrelated root files such as notes or agent documentation do not enter reconciliation. Asset routing includes both the conventional `assets/**` tree and every explicit project-relative Asset source path discovered from the loaded project, so a tracked source such as `images/custom/source.webp` is still treated as an asset rather than authoring JSON. Binary Asset source bytes are deliberately outside the authoring workspace revision inventory and are not synchronously hashed during project open or ordinary authoring saves. An Asset source is hashed when an Asset operation requires exact identity or when the watcher reports that specific Asset path changed. After a successful authoring-source reassembly, the watcher replaces the Asset routing set directly from the authoritative assembled `AuthoringProject`. Asset-source events never directly invoke authoring-document reconciliation. A mixed settled batch reconciles authoring source first and then audits assets against the reconciled document. The fixed chokidar settling contract is a 200 ms await-write stability threshold with a 50 ms poll interval followed by a 150 ms quiet batch before publication. The short stability window still waits for file size to stop changing, so large direct writes settle after completion while ordinary YAML/Lua/RML edits normally become visible well below one second after the final write.

A settled authoring batch invalidates only the physical paths reported by chokidar and reassembles through the live session's caching filesystem. Unchanged authoring text and exact revisions are reused; changed files are reread/rehashed once after they settle. The main process computes the logical authoring delta between the previous and new coherent project and sends only those affected paths/values and involved physical revisions to the renderer. Whole-project watcher candidates are reserved for initial load/full resynchronization, not normal external edits. A successful batch must still belong to the same active Project authority before publication. Failed or structurally unreadable source reports diagnostics without replacing the last coherent admitted project. The session separately records that the current physical source is invalid. Saves that directly own that physical file, or whose existing authoring dependency reverse-closure depends on the invalid logical owner, fail closed; unrelated save units remain writable. An invalid `project.yaml` or an unattributable structural/inventory failure blocks all tracked writes. If a referenced Asset source disappears, the last coherent authoring project remains loaded and the watcher publishes an Asset-source diagnostic rather than treating the binary as authoring state. When source becomes valid again, the latched diagnostic is cleared. If watcher trust is lost through a watcher error or system resume, the session performs a cheap authoring-file metadata/inventory resynchronization and rehashes only suspicious/new files; it does not answer watcher uncertainty with a binary-asset or whole-workspace hash sweep.

## Revisions and three-way reconciliation

Explicit Asset attachments participate in the same dynamically refreshed known-reference
watcher routing set. Unreferenced files beneath `support/` are ignored. Authoring Source
associations persist independent exact-byte source/Asset hash baselines per Asset. The watcher
caches the source revisions and invalidates only observed paths; source changes cause nonblocking
Asset-owned diagnostics, not content reassembly. An actual physical Asset-byte update advances
that Asset's baseline via the existing revision-CAS workspace writer and publishes the resulting
authoring delta. Timestamp-only updates do not advance baselines. An association missing a
baseline is reported as untracked until acknowledged. These warnings survive reopening.

Authoritative native authoring files use only exact-byte `xxh3-128:<32 lowercase hex>` revisions, with `absent` representing an expected missing path. Retired `sha256:<64 lowercase hex>` source revisions are invalid at native transaction, editor IPC and dirty recovery boundaries; older local checkpoints must be discarded or explicitly resolved rather than replayed against new source authority. An incompatible persisted native validation cache is a cache miss and must be recomputed. Stateless workspace tooling may still derive an aggregate `workspaceRevision`, but active-editor synchronization does not expose or compare that aggregate and does not replace it with another global generation counter. Exact hashes answer the narrow question “are these exact physical bytes still the bytes this operation was based on?” Renderer `projectRevision` remains the in-memory authoring-document revision used by authoring services such as the dependency graph; persistence-only Save does not advance it. Ignored editor-local/session state is outside tracked authoring identity; tracked `editor.yaml` organization remains an ordinary authoring source. Asset content hashes, package checksums and external trust identities retain their separate cryptographic SHA-256 contracts.

For every affected logical save unit reconciliation compares:

- `B`: the editor's last common saved baseline;
- `L`: the current local working value;
- `E`: the newly assembled external disk value.

If the editor is clean, `E` becomes both baseline and working state. If local and external deltas from `B` touch disjoint logical paths, the local delta is rebased onto `E`, the saved baseline advances to `E`, and the unit remains dirty only for the rebased local work. This same path-level rule is applied inside an explicit Save transaction: the main process verifies only the selected changed paths against `B`, overlays those paths onto the newest disk snapshot, and can therefore preserve an external change to another field in the same Room YAML file. Equal or ancestor/descendant JSON paths conflict. Insert/remove/reorder changes under the same array root are conservatively conflicting.

Independent records and independent logical owners inside the same physical file, such as chapter, tag, and record-metadata state in `editor.yaml`, reconcile independently. Save IPC contains only the selected save units, affected logical paths, and their `B`/`L` values. Main overlays those values onto the live disk-side session project and validates the result in memory. A successful ordinary Save returns a targeted persistence acknowledgement: committed units, revisions for involved physical files, diagnostics, and only any external logical values that were discovered while resolving a transaction race. It does not return/reload the whole project. If exact target CAS loses a race, main refreshes only that target, performs the same path-level comparison, retries once for a disjoint edit, and returns the discovered external delta so renderer reconciliation cannot miss it. External create/delete updates clean records normally; deleting a locally dirty record conflicts.

Foreground editor-owned saves do not wait for the workspace watcher's write-stability or quiet-period timers and do not call `ProjectWorkspaceService.open()` on the common active-session path. The session already owns the coherent disk baseline. Main applies the selected logical mutation in memory, derives the union of before/after physical targets, and the transaction layer freshly hashes only those target files for exact CAS immediately before replacement (and again before application as required by the transaction protocol). Post-commit source revisions for bytes NovelTea just wrote are derived from those already-known bytes and synchronously adopted into the session. The final recovery/local editor state is then written once. Chokidar's later event for a NovelTea-owned source compares the observed exact revision with the session's known post-write revision; a match is a no-op, while different bytes are a genuine subsequent external edit. Never reintroduce a full workspace open, directory walk, unrelated authoring-file hash, or Asset hash into ordinary Ctrl+S.

## Conflict state and resolution

The native addon publishes both `normalized` (effective working content) and
`normalizedBaseline` (effective saved content) for each record. They are distinct
when a source is dirty: the saved YAML `baseline` can be sparse and must never
be published as a complete effective renderer record. Renderer reconciliation
uses the two native normalized values and treats native `conflictingPaths` as
the source of conflict authority; renderer B/L/E values are presentation and
recovery metadata only.

The source editor retains its immediate typed buffer in TypeScript, but
`Use Disk` and discard must stage their chosen exact disk revision in the
native session before clearing the visible dirty state. A newer external text
revision may be explicitly adopted only with byte-exact matching content and
revision; Keep Mine may stage local text against the explicitly selected,
byte-verified latest disk revision before the native transaction's second
revision check. A verified removal may discard a previously staged overlay
using the `absent` revision. Use Disk and deletion never write physical bytes.

On native Project reopen, a valid independent dirty text-source checkpoint is
replayed even if that source changed or was deleted while the editor was closed.
The original acknowledged bytes remain the local overlay; an exact fresh
physical revision becomes the native stage fence, while the checkpoint keeps
the original `conflictBaseRevision` to project a persistent source-editor
conflict. Neither replay nor Continue Editing writes to disk. Ordinary scoped
Save and mixed Save All reject the unresolved source; Keep Mine must explicitly
send its authorization and the exact current physical revision through native
Save, which checks the same revision again before writing. Use Disk discards
the overlay. A subsequent external edit or recreation between review and Save
loses the exact revision check; the local text remains recoverable. Recovery of
an absent source uses a dedicated native-only path and never implicitly creates
the file. That path requires native-acknowledged prior source admission evidence
in the checkpoint; an unknown missing path or older entry without that evidence
cannot be treated as an admitted deleted source. Independent clean owners remain
writable throughout.

The admitted native editor route consumes watcher **path hints** rather than the
legacy reassembled authoring document. It maps each changed tracked YAML path to
its native physical owner, serializes revision-gated native reconciliation with
ordinary editor commands, and publishes the worker's verified per-owner working
source and saved baseline. Localization source fragments update only their owned
logical localization keys. The editor recovery projection retains local patches
and presents overlapping native conflict paths in the existing Problems panel
and conflict dialog. The original TypeScript three-way merge remains available
only for legacy sessions; it is not a native authoring authority.

First-discovered **offline** YAML changes use that same resident reconciler on
native dirty checkpoint replay. Per-dirty-owner checkpoint baselines supply the
previous `B`/`L` source values, and current disk supplies `E`; the editor Open
result carries the native `conflictingPaths` through `nativeRecoveredConflicts`.
Unresolved conflicts do not block unrelated Save units or trigger an implicit
disk write during admission. This native recovery rule supersedes the historical
TypeScript checkpoint behavior described below.

In an admitted session, **Use Disk** selects only the native session's unresolved
conflicting paths within the chosen logical Save unit. The native partial-path
resolution adopts the verified disk values before the renderer publishes the
acknowledged snapshots; other dirty fields in the same Room, Project Settings,
or tracked `editor.yaml` metadata remain dirty and Saveable. Native command
history and buffered input invalidation are restricted to overlapping paths.
**Keep Mine** sends an explicit native Save override and remains subject to
exact physical revision checks; **Continue Editing** closes the dialog without
discarding either side or resolving the conflict. Ordinary Save still refuses
unresolved native conflicts and reopens the dialog on the next attempt.
Both choices act only on a disk revision that the session has already reconciled. A failed Save does not
allow either one: reconcile the owner first. If the file changes again afterwards, the choice is refused and
the owner must be reconciled again. Do not bypass this check.
Conflicts and reconciliation errors do not cause an automatic legacy reload.
An external deletion of a clean optional YAML owner removes the renderer's
admitted record; a dirty owner instead retains its local value and publishes a
whole-owner conflict with an `absent` disk revision. Ordinary native Save cannot
recreate that record until Keep Mine explicitly authorizes the overwrite.
Native YAML parse failures remain attributed to the physical owner and clear
once that source becomes valid; external Lua/RML/RCSS diagnostics continue to
use their source watcher path. For native scoped Save, comment-bearing record
deletions require a review of every affected file before a single grouped
Remove Comments approval is allowed to enter the revision-checked transaction.

Overlapping changes preserve `B`, `L`, and `E` in ignored editor recovery state and block ordinary Save for that save unit. The conflict dialog identifies the affected unit and logical paths and offers:

- **Use Disk**: adopt `E` only at the native conflicting logical paths and preserve independent dirty fields even within the same Save unit, as well as other dirty units.
- **Keep Mine**: explicitly commit the selected local result against the current external file revisions. If disk changes again before the commit, nothing is overwritten; the editor re-reads and keeps the unit conflicted against the new external state.
- **Continue Editing**: retain the conflict, its verified disk baseline, and local work unchanged; the user can revise the field and retry Save later.

Conflict recovery is save-unit state, not a global dirty flag. Each dirty recovery save unit in `.noveltea/editor/state.json` records only the exact physical baseline revisions it depends on. There is no root `workspaceRevision` in the local-state format. On reopen, NovelTea checks those recovery-dependent files only. If one changed while the editor was closed, recovered local values remain visible but that affected recovery unit reopens as an explicit conflict requiring **Use Disk** or **Keep Mine**; unrelated source changes do not invalidate it. When one successful save changes a physical file shared by another dirty logical owner (for example `editor.yaml`), the remaining unit's persisted baseline revision advances to the newly committed physical revision. NovelTea does not persist historical three-way base snapshots or guess a base after restart. The local-state format is an internal hard cutover; unsupported local state is discarded rather than migrated into tracked source.

## Transaction recovery and writer locking

NovelTea-owned tracked writes serialize through `.noveltea/transactions/.writer-lock/` and journal multi-file changes under `.noveltea/transactions/<id>/`. Asset import/reimport/trash/restore operations use the same revision-CAS transaction layer: a move's source precondition is the hash of the exact bytes captured for the move, destinations that must be empty use the explicit `absent` precondition, and intentional replacement such as reimport carries the destination revision captured before the replacement interaction. Helpers never discover a newer source/destination revision after operation intent has already been established. Transaction-path watcher noise alone does not cause a workspace reassembly: once the writer lock is gone, the live session checks whether a real journal remains. With no pending journal it does nothing. If an orphan journal exists, recovery is serialized through the same session mutation lane, after which only authoring files whose exact revisions actually changed are published. A clean workspace with no transaction entries performs no recovery mutation and does not manufacture a writer lock. If recovery work exists, a live or unverifiable lock owner fails closed with `WORKSPACE_BUSY`. A proven-dead lock is reclaimed only by the process that first acquires the exclusive reclaim guard and atomically claims the stale lock directory; owner identity/liveness is revalidated under that guard, competing reclaimers cannot enter journal recovery, and every claimed/active directory removal verifies its owner token. Missing/malformed journals, or a target whose bytes match neither the recorded before nor after revision, are retained and block mutation with `WORKSPACE_TRANSACTION_RECOVERY_CONFLICT`; recovery never overwrites an unknown external edit.

Raw external editors do not honor the NovelTea writer lock, so every NovelTea write still verifies expected target revisions immediately before replacement.

## Verification

The regression matrix lives primarily in `project-file-service.test.ts`, `project-workspace-watcher-service.test.ts`, `workspace-new-project.test.tsx`, external reconciliation/conflict tests, save/recovery tests, and `project-workspace-transactions.test.ts`. In addition to reconciliation behavior it enforces architectural performance invariants: an active scoped Save performs zero workspace opens, exact revision reads are limited to its transaction targets, cold authoring load does not hash referenced binary Assets, a persistence-only Save does not advance renderer `projectRevision` or publish a dependency-graph mutation, and NovelTea's own post-write revision is recognized as a watcher no-op. Coverage also includes invalid-source direct/dependency scoping, watcher-trust resynchronization discovering a missed new source, orphan-journal recovery with no-op clean transaction observation, low-latency settling, dynamic Asset routing, asset-only audit, missing tracked assets, invalid-to-valid source recovery, tracked `editor.yaml` reconciliation, disjoint same-record Save merging, same-path conflict, conservative arrays, per-unit recovery baselines, create/delete, Asset move/replacement revision preconditions, transaction coalescing, Use Disk, Keep Mine, a second edit during Keep Mine, immediate Save versus recovery debounce, and ignored `.noveltea/`/`workflows/` changes.
