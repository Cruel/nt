import type { JsonPatchOperation } from '../../renderer/project/json-patch';
import { diffJsonDocuments } from '../../renderer/project/project-external-reconciliation';
import type { JsonValue } from '../../renderer/project/json-value';
import type { SpeechTrackKey } from '../../shared/project-schema/authoring-speech';
import { isAuthoringCollectionKey } from '../../shared/project-schema/authoring-collections';
import {
  nativeDirtyPathsForOwner,
  type NativeDirtyOwnerPaths,
} from '../../shared/native-dirty-owner-paths';
import type { NativeAuthoringCommand } from './native-authoring-worker-contract';
import type { NativeAuthoringPreparation } from './native-authoring-worker-contract';
import type {
  NativeFocusedWorkingPreparation,
  NativeFocusedWorkingRequest,
} from './native-authoring-worker-contract';
import type { PatchAck } from './native-authoring-worker-contract';
import type {
  NativeSemanticGraph,
  NativeSemanticGraphReply,
  NativeSpeechTextReply,
} from './native-authoring-worker-contract';
import type { NativeAuthoringSessionBridge } from './native-authoring-session-bridge';
import type {
  WorkingValidationDiagnostic,
  WorkingValidationProjection,
} from '../../shared/working-validation-worker-contract';
import type { z } from 'zod';
import {
  nativeAuthoringResultSchema,
  nativeAuthoringSnapshotSchema,
  nativeSaveUnitPathsSchema,
} from './native-authoring-worker-contract';

type Snapshot = z.infer<typeof nativeAuthoringSnapshotSchema>;
type OwnerSnapshot = NonNullable<Snapshot['recordSnapshots']>[string];
type PatchResult = z.infer<typeof nativeAuthoringResultSchema>;
type NativePatch = Extract<NativeAuthoringCommand, { operation: 'patch' }>['patches'][number];
type Edit = Readonly<{ forward: NativePatch[]; inverse: NativePatch[] }>;
type RetainedBatch = Readonly<{
  patches: NativePatch[];
  diskPreconditions: Record<string, string>;
  layoutCopySources?: Record<string, string>;
}>;
type RetainedTextSource = Readonly<{
  text: string;
  diskRevision: string;
  /** Set only after native staging accepted an existing admitted source. */
  admittedAtStage?: true;
  /** Original physical revision when an unresolved offline conflict was found. */
  conflictBaseRevision?: string;
}>;
type RecoveryOwnerEvidence = Readonly<{
  diskRevision: string;
  baseline: Record<string, unknown>;
  working: Record<string, unknown>;
}>;

/** Worker IPC creates mutable structured clones. Publish graph snapshots as
 * deep-frozen read-only evidence so presentation consumers cannot corrupt a
 * preflight baseline before the next native revision. */
function freezeNativeDto<T>(value: T): T {
  if (value && typeof value === 'object' && !Object.isFrozen(value)) {
    for (const child of Object.values(value)) freezeNativeDto(child);
    Object.freeze(value);
  }
  return value;
}

/** A checkpoint contains only worker-acknowledged mutations. Renderer drafts and
 * pending invalid inputs remain in the existing local editor-state file. */
export interface NativeDirtyCheckpoint {
  batches: RetainedBatch[];
  /** Bounded to dirty physical owners; a native B/L preimage for offline reconciliation. */
  ownerEvidence?: Record<string, RecoveryOwnerEvidence>;
  textSources: Record<string, RetainedTextSource>;
  conflicts: Record<string, string[]>;
  pendingFields: Record<string, string>;
}

function nativePatches(patches: readonly JsonPatchOperation[]): NativePatch[] {
  return patches.map((patch) =>
    patch.op === 'remove'
      ? { operation: 'remove', path: patch.path }
      : { operation: patch.op, path: patch.path, value: patch.value },
  );
}

function logicalOwnerPath(owner: string): string {
  const locale = /^i18n\/(locales|assets)\/([^/]+)\.yaml$/.exec(owner);
  if (locale)
    return `/localization/${locale[1] === 'locales' ? 'translations' : 'assets'}/${locale[2]}`;
  const fixed: Record<string, string> = {
    'i18n/project.yaml': '/localization',
    'i18n/messages.yaml': '/localization',
    'i18n/usage-notes.yaml': '/localization/usageNotes',
    'i18n/tracking.yaml': '/localization/sourceMessageTracking',
    'i18n/orphans.yaml': '/localization/orphanedMessages',
  };
  return fixed[owner] ?? `/${owner}`;
}

function sourceRevisions(snapshot: Snapshot, owners: readonly string[]): Record<string, string> {
  const result: Record<string, string> = {};
  for (const owner of owners) {
    const revision =
      owner === 'project'
        ? snapshot.diskSourceRevision
        : snapshot.recordSnapshots?.[owner]?.diskSourceRevision;
    if (!revision) throw new Error(`Native working owner ${owner} lacks a disk baseline.`);
    result[owner] = revision;
  }
  return result;
}

export function patchOwner(path: string): string {
  if (path === '/editor') return 'editor';
  if (path === '/traits') return 'traits';
  if (path.startsWith('/editor/')) return 'editor';
  if (path.startsWith('/traits/')) return 'traits';
  const match = /^\/([^/]+)\/([^/]+)(?:\/|$)/.exec(path);
  return match && (match[1] === 'speech' || isAuthoringCollectionKey(match[1]))
    ? `${match[1]}/${match[2]}`
    : 'project';
}

function overlaps(a: string, b: string): boolean {
  return a === b || a === '/' || b === '/' || a.startsWith(`${b}/`) || b.startsWith(`${a}/`);
}

function ownerPath(owner: string, relative: string): string {
  if (relative === '/') return owner === 'project' ? '/' : `/${owner}`;
  return owner === 'project' ? relative : `/${owner}${relative}`;
}

/**
 * Certification-only mirror of existing editor command patches and undo/redo.
 * The production command bus remains authoritative until atomic Project cutover.
 * This is a main-owned replay journal; it does not persist invalid form input to YAML.
 */
export class NativeAuthoringWorkingProject {
  private view: Snapshot | null = null;
  private patchDiagnostics: { generation: number; entries: Snapshot['diagnostics'] } | null = null;
  // Lifecycle reads may retain a full view. Detach the record table once
  // after such a publication; subsequent ordinary patches update the
  // resident table in place until another full view is requested.
  private recordTableShared = true;
  private readonly recoveryRecords = new Map<string, OwnerSnapshot>();
  private history: Edit[] = [];
  private cursor = 0;
  private retained: RetainedBatch[] = [];
  private readonly retainedTextSources = new Map<string, RetainedTextSource>();
  private readonly recoveryOwnerEvidence = new Map<string, RecoveryOwnerEvidence>();
  // Resident snapshots are immutable per publication. Detached, frozen
  // evidence may therefore be shared by successive recovery checkpoints
  // without copying an untouched dirty owner's entire document.
  private readonly checkpointEvidence = new WeakMap<
    OwnerSnapshot['dirtyPatches'],
    RecoveryOwnerEvidence
  >();
  private readonly checkpointPatches = new WeakMap<OwnerSnapshot['dirtyPatches'], NativePatch[]>();
  private readonly pendingFields = new Map<string, string>();
  private readonly pendingDeletedOwners = new Map<string, string>();
  private readonly pendingLayoutCopySources = new Map<string, string>();
  private queue: Promise<unknown> = Promise.resolve();
  private projectSessionId: string | null = null;

  constructor(private readonly bridge: NativeAuthoringSessionBridge) {}

  snapshot(): Snapshot | null {
    this.recordTableShared = true;
    return this.view;
  }

  workingRevision(): number | undefined {
    return this.view?.workingRevision;
  }

  /** Lifecycle-only evidence, including dirty deleted owners whose record
   * snapshots are necessarily absent. The manifest's dirty flag is aggregate. */
  dirtyOwnerPaths(): NativeDirtyOwnerPaths {
    const result: Record<string, readonly string[]> = {};
    if (this.view?.dirtyPatches.length)
      result.project = nativeDirtyPathsForOwner('project', this.view);
    for (const [owner, snapshot] of this.recoveryRecords)
      if (snapshot.dirty) result[owner] = nativeDirtyPathsForOwner(owner, snapshot);
    for (const owner of this.pendingDeletedOwners.keys())
      result[owner] = nativeDirtyPathsForOwner(owner, null);
    return result;
  }

  /** Captured publisher view contains only owners that can produce recovery
   * files, never the complete admitted record inventory. */
  recoverySnapshot(): Snapshot | null {
    return (
      this.view && {
        ...this.view,
        recordSnapshots: Object.fromEntries(this.recoveryRecords),
      }
    );
  }

  sessionId(): string | null {
    return this.projectSessionId;
  }

  historyCursor(): number {
    return this.cursor;
  }

  pendingFieldText(path: string): string | undefined {
    return this.pendingFields.get(path);
  }

  setPendingFieldText(path: string, text: string | null): void {
    if (text === null) this.pendingFields.delete(path);
    else this.pendingFields.set(path, text);
  }

  dirtyCheckpoint(): NativeDirtyCheckpoint {
    const conflicts: Record<string, string[]> = {};
    const ownerEvidence: Record<string, RecoveryOwnerEvidence> = {};
    for (const [owner, source] of [
      ...this.recoveryRecords,
      ...(this.view ? [['project', this.view] as const] : []),
    ]) {
      if (source.conflictingPaths?.length) conflicts[owner] = [...source.conflictingPaths];
      if (
        source.dirtyPatches.length > 0 &&
        (source.baseline || source.diskSourceRevision === 'absent') &&
        source.source &&
        (source.diskSourceRevision === 'absent' ||
          (typeof source.baseline === 'object' && !Array.isArray(source.baseline))) &&
        typeof source.source === 'object' &&
        !Array.isArray(source.source)
      ) {
        let evidence = this.checkpointEvidence.get(source.dirtyPatches);
        if (!evidence) {
          evidence = freezeNativeDto({
            diskRevision: source.diskSourceRevision,
            baseline:
              source.diskSourceRevision === 'absent'
                ? {}
                : structuredClone(source.baseline as Record<string, unknown>),
            working: structuredClone(source.source as Record<string, unknown>),
          });
          this.checkpointEvidence.set(source.dirtyPatches, evidence);
        }
        ownerEvidence[owner] = evidence;
      }
    }
    return {
      batches: this.currentDirtyBatches().map((entry) => ({
        patches: [...entry.patches],
        diskPreconditions: { ...entry.diskPreconditions },
        ...(entry.layoutCopySources ? { layoutCopySources: { ...entry.layoutCopySources } } : {}),
      })),
      ownerEvidence,
      textSources: Object.fromEntries(this.retainedTextSources),
      conflicts,
      pendingFields: Object.fromEntries(this.pendingFields),
    };
  }

  hasDirtyCheckpoint(): boolean {
    const checkpoint = this.dirtyCheckpoint();
    return Boolean(
      checkpoint.batches.length ||
      Object.keys(checkpoint.textSources).length ||
      Object.keys(checkpoint.conflicts).length ||
      Object.keys(checkpoint.pendingFields).length,
    );
  }

  /** Only valid after opening the matching main-authorized Project. A failed
   * replay leaves the durable checkpoint untouched for explicit recovery. */
  async restoreDirtyCheckpoint(
    sessionId: string,
    checkpoint: NativeDirtyCheckpoint,
  ): Promise<Snapshot> {
    if (!this.projectSessionId || this.projectSessionId !== sessionId)
      throw new Error('Cannot restore native recovery into another Project session.');
    this.retained = structuredClone(checkpoint.batches);
    this.recoveryOwnerEvidence.clear();
    for (const [owner, evidence] of Object.entries(checkpoint.ownerEvidence ?? {}))
      this.recoveryOwnerEvidence.set(owner, structuredClone(evidence));
    this.retainedTextSources.clear();
    for (const [path, source] of Object.entries(checkpoint.textSources))
      this.retainedTextSources.set(path, { ...source });
    this.pendingFields.clear();
    for (const [path, text] of Object.entries(checkpoint.pendingFields))
      this.pendingFields.set(path, text);
    // Undo/redo intent is renderer-local; restored edits form a new baseline
    // for subsequent session history, matching the existing reopen policy.
    this.history = [];
    this.cursor = 0;
    return this.replayDirtyCheckpoint(sessionId, checkpoint.conflicts);
  }

  async open(sessionId: string): Promise<Snapshot> {
    return this.serial(async () => {
      this.patchDiagnostics = null;
      this.view = null;
      this.recoveryRecords.clear();
      this.projectSessionId = null;
      this.history = [];
      this.cursor = 0;
      this.retained = [];
      this.recoveryOwnerEvidence.clear();
      this.retainedTextSources.clear();
      this.pendingDeletedOwners.clear();
      this.pendingLayoutCopySources.clear();
      this.pendingFields.clear();
      const opened = await this.bridge.open(sessionId);
      this.view = opened.snapshot;
      this.rebuildRecoveryRecords(opened.snapshot);
      this.projectSessionId = sessionId;
      return opened.snapshot;
    });
  }

  // Load the initial working value of a visible record without producing a
  // content mutation or consuming an undo slot.
  async inspectRecord(owner: string): Promise<PatchResult> {
    return this.serial(async () => {
      const result = await this.bridge.request({ operation: 'inspect', owner });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a record snapshot.');
      if (result.accepted) {
        const merged = this.mergeSnapshot(result.snapshot, result.affectedRecords);
        this.view = merged;
        return { ...result, snapshot: merged };
      }
      return result;
    });
  }

  /** Capture the native working generation for the certification-only
   * preview/Test adapter. Neither this method nor the worker saves files. */
  async prepareWorking(testId = ''): Promise<NativeAuthoringPreparation> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const result = await this.bridge.request({
        operation: 'prepareWorking',
        expectedRevision: this.view.workingRevision,
        testId,
      });
      if (!result || !('sourceRevisions' in result))
        throw new Error('Native Project did not return a preparation snapshot.');
      if (result.workingRevision !== this.view.workingRevision)
        throw new Error('Native Project preparation advanced past the active working generation.');
      return result;
    });
  }

  /** All effective native records, with verified source revisions, for editor
   * cutover certification. No saved TypeScript Project is used to fill gaps. */
  async prepareCompleteWorking(
    testId = '',
    editorProjection = false,
  ): Promise<NativeAuthoringPreparation> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const expectedRevision = this.view.workingRevision;
      const result = await this.bridge.request({
        operation: 'prepareCompleteWorking',
        expectedRevision,
        testId,
        editorProjection,
      });
      if (result.workingRevision !== expectedRevision)
        throw new Error('Native complete Project preparation advanced the working generation.');
      if (result.accepted && !result.completeProject)
        throw new Error('Native complete Project omitted its effective records.');
      return result;
    });
  }

  /** Detach a focused closure at the caller's exact working revision. */
  async prepareFocusedWorking(
    expectedRevision: number,
    request: NativeFocusedWorkingRequest,
  ): Promise<NativeFocusedWorkingPreparation> {
    return this.serial(async () => {
      if (!this.view || this.view.workingRevision !== expectedRevision)
        throw new Error('Stale focused working Project preparation revision.');
      const result = await this.bridge.request({
        operation: 'prepareFocusedWorking',
        expectedRevision,
        request,
      });
      if (
        result.workingRevision !== expectedRevision ||
        this.view.workingRevision !== expectedRevision
      )
        throw new Error('Native focused Project preparation returned a stale working revision.');
      return result;
    });
  }

  /** Validate every native working owner without conflating preparation and admission.
   * The resulting diagnostics remain pinned to the observed working revision. */
  async validateWorking() {
    // Only enqueue the revision-pinned capture on the command lane. Its
    // detached native computation must not delay subsequent editor commands.
    const { expectedRevision, completion } = await this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const expectedRevision = this.view.workingRevision;
      return {
        expectedRevision,
        completion: this.bridge.request({ operation: 'validateWorking', expectedRevision }),
      };
    });
    const result = await completion;
    if (result.workingRevision !== expectedRevision)
      throw new Error('Native validation advanced past the active working generation.');
    return result;
  }

  async workingValidationProjection(baseProjectionId: string | null) {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const expectedRevision = this.view.workingRevision;
      return this.bridge.request({
        operation: 'workingValidationProjection',
        expectedRevision,
        baseProjectionId,
      });
    });
  }

  async observeValidationSources() {
    return this.serial(async () => {
      const result = await this.bridge.request({ operation: 'observe' });
      if (!result || !('authoritative' in result))
        throw new Error('Native validation source observation is unavailable.');
      return result;
    });
  }

  hasStagedTextSource(path: string): boolean {
    return this.retainedTextSources.has(path);
  }

  async locateWorkingDiagnostics(
    projection: WorkingValidationProjection,
    diagnostics: WorkingValidationDiagnostic[],
  ) {
    return this.serial(async () => {
      if (this.view?.workingRevision !== projection.workingRevision)
        throw new Error('Stale working diagnostic revision.');
      const result = await this.bridge.request({
        operation: 'locateWorkingDiagnostics',
        expectedRevision: projection.workingRevision,
        projectionId: projection.projectionId,
        diagnostics,
      });
      return result.diagnostics;
    });
  }

  /** Native-owned, immutable-by-publication semantic graph for the active
   * working generation. No TypeScript authoring graph is consulted. */
  async semanticGraph(knownGraphGeneration?: undefined): Promise<NativeSemanticGraph>;
  async semanticGraph(knownGraphGeneration?: number): Promise<NativeSemanticGraphReply>;
  async semanticGraph(knownGraphGeneration?: number): Promise<NativeSemanticGraphReply> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const expectedRevision = this.view.workingRevision;
      const result = await this.bridge.request({
        operation: 'semanticGraph',
        expectedRevision,
        ...(knownGraphGeneration === undefined ? {} : { knownGraphGeneration }),
      });
      if (
        result.workingRevision !== expectedRevision ||
        this.view.workingRevision !== expectedRevision
      )
        throw new Error('Native graph query returned a stale working revision.');
      return freezeNativeDto(result);
    });
  }

  async speechText(assetId: string, key: SpeechTrackKey): Promise<NativeSpeechTextReply> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      return this.bridge.request({
        operation: 'speechText',
        expectedRevision: this.view.workingRevision,
        assetId,
        key,
      });
    });
  }

  async stageTextSource(
    path: string,
    text: string,
    diskPrecondition?: string,
    keepMine = false,
    expectedWorkingRevision?: number,
  ): Promise<PatchResult> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      if (
        expectedWorkingRevision !== undefined &&
        this.view.workingRevision !== expectedWorkingRevision
      )
        throw new Error('Native working text was superseded before external admission.');
      if (keepMine && !diskPrecondition)
        throw new Error('Keep Mine requires the exact current physical source revision.');
      // An empty local draft is still a real overlay when its physical source
      // was deleted. The normal empty/absent native stage means Use Disk;
      // explicit Keep Mine must instead retain the empty draft for recreation.
      const result = await this.bridge.request(
        keepMine && diskPrecondition === 'absent' && text === ''
          ? {
              operation: 'recoverDeletedTextSource',
              expectedRevision: this.view.workingRevision,
              path,
              text,
              diskPrecondition: 'absent',
            }
          : {
              operation: 'stageTextSource',
              expectedRevision: this.view.workingRevision,
              path,
              text,
              ...(diskPrecondition ? { diskPrecondition } : {}),
            },
      );
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a text-source result.');
      if (result.accepted) {
        if (result.textSourceStaged === undefined || !result.textSourceDiskRevision)
          throw new Error('Native text source omitted its acknowledged recovery evidence.');
        this.view = this.mergeSnapshot(result.snapshot);
        if (result.textSourceStaged)
          this.retainedTextSources.set(path, {
            text,
            diskRevision: result.textSourceDiskRevision,
            admittedAtStage: true,
            ...(!keepMine && this.retainedTextSources.get(path)?.conflictBaseRevision
              ? { conflictBaseRevision: this.retainedTextSources.get(path)!.conflictBaseRevision }
              : {}),
          });
        else this.retainedTextSources.delete(path);
      }
      return result;
    });
  }

  async saveTextSources(expectedRevision: number, paths: readonly string[]): Promise<PatchResult> {
    return this.serial(async () => {
      if (!this.view || this.view.workingRevision !== expectedRevision)
        throw new Error('Stale native Project text Save revision.');
      for (const path of paths)
        if (this.retainedTextSources.get(path)?.conflictBaseRevision)
          return {
            accepted: false,
            error: `Resolve offline text-source conflict before Save: ${path}`,
            snapshot: this.snapshot()!,
            affectedRecords: [],
            diagnosticsAdded: [],
            diagnosticsRemoved: [],
          };
      const result = await this.bridge.request({
        operation: 'saveTextSources',
        expectedRevision,
        paths: [...paths],
        diskPreconditions: Object.fromEntries(
          paths.flatMap((path) => {
            const retained = this.retainedTextSources.get(path);
            return retained ? [[path, retained.diskRevision]] : [];
          }),
        ),
      });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not acknowledge the physical text Save.');
      if (result.accepted) {
        if (!result.textSourceDiskRevisions)
          throw new Error('Native text Save omitted its physical source revision evidence.');
        for (const path of paths) {
          if (!result.textSourceDiskRevisions[path])
            throw new Error('Native text Save omitted source revision for ' + path);
          this.retainedTextSources.delete(path);
        }
        this.view = this.mergeSnapshot(result.snapshot);
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: this.view };
      }
      return result;
    });
  }

  /** Bring one verified external source into the dirty Project, without losing
   * local fields. Conflicts remain unresolved until Use Disk or Keep Mine. */
  async reconcile(owner: string, expectedWorkingRevision?: number): Promise<PatchResult> {
    return this.serial(async () => {
      if (
        expectedWorkingRevision !== undefined &&
        this.view?.workingRevision !== expectedWorkingRevision
      )
        throw new Error('Stale native Project reconciliation revision.');
      if (owner.startsWith('source:')) return this.reconcileTextBaseline(owner.slice(7));
      const result = await this.bridge.request({ operation: 'reconcile', owner });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a reconciliation result.');
      if (result.accepted) {
        const prior = this.view;
        const merged = this.mergeSnapshot(result.snapshot, result.affectedRecords);
        this.view = merged;
        const previous = owner === 'project' ? prior : prior?.recordSnapshots?.[owner];
        const current = owner === 'project' ? merged : merged.recordSnapshots?.[owner];
        if (previous?.baseline !== undefined && current?.baseline !== undefined) {
          const changed = diffJsonDocuments(
            previous.baseline as JsonValue,
            current.baseline as JsonValue,
          ).map((patch) => ownerPath(owner, patch.path));
          if (changed.length) this.invalidateHistoryPaths(changed);
        }
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: merged };
      }
      return result;
    });
  }

  private async reconcileTextBaseline(path: string): Promise<PatchResult> {
    if (!this.view) throw new Error('Native working Project has not opened.');
    const retained = this.retainedTextSources.get(path);
    const unchanged = (): PatchResult => ({
      accepted: true,
      error: '',
      snapshot: this.snapshot()!,
      affectedRecords: [],
      diagnosticsAdded: [],
      diagnosticsRemoved: [],
    });
    // Never use an observer hint as authorization to open an arbitrary file.
    // Only previously acknowledged overlays can enter this path.
    if (!retained) return unchanged();
    const revision = await this.bridge.currentTextSourceRevision(path);
    if (revision === retained.diskRevision) return unchanged();
    const result = await this.bridge.request(
      revision === 'absent'
        ? {
            operation: 'recoverDeletedTextSource',
            expectedRevision: this.view.workingRevision,
            path,
            text: retained.text,
            diskPrecondition: 'absent',
          }
        : {
            operation: 'stageTextSource',
            expectedRevision: this.view.workingRevision,
            path,
            text: retained.text,
            diskPrecondition: revision,
          },
    );
    if (!result || !('accepted' in result))
      throw new Error('Native text reconciliation response is unavailable.');
    if (!result.accepted) return result;
    if (result.textSourceStaged === undefined || result.textSourceDiskRevision !== revision)
      throw new Error('Native text reconciliation omitted the current baseline proof.');
    this.view = this.mergeSnapshot(result.snapshot);
    if (result.textSourceStaged)
      this.retainedTextSources.set(path, {
        ...retained,
        diskRevision: revision,
        conflictBaseRevision: retained.conflictBaseRevision ?? retained.diskRevision,
      });
    else this.retainedTextSources.delete(path);
    this.checkpointDirtyWorkingState();
    return { ...result, snapshot: this.view, affectedRecords: [`source:${path}`] };
  }

  /** Reuse the native recovery conflict boundary for an externally edited
   * working projection. Both the native checkpoint and the agent file survive. */
  async markExternalWorkingConflicts(
    owner: string,
    paths: readonly string[],
    expectedWorkingRevision?: number,
  ): Promise<PatchResult> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      if (
        expectedWorkingRevision !== undefined &&
        this.view.workingRevision !== expectedWorkingRevision
      )
        throw new Error('Native working conflict admission was superseded.');
      const source = owner === 'project' ? this.view : this.view.recordSnapshots?.[owner];
      if (!source?.dirty || !paths.length)
        throw new Error(`No dirty native owner to retain working conflict: ${owner}`);
      const retained = [...new Set([...(source.conflictingPaths ?? []), ...paths])];
      const result = await this.bridge.request({
        operation: 'restoreConflicts',
        expectedRevision: this.view.workingRevision,
        conflicts: { [owner]: retained },
      });
      if (!result || !('accepted' in result) || !result.accepted)
        throw new Error(
          `Native working-source conflict admission failed: ${result && 'error' in result ? result.error : 'invalid response'}`,
        );
      this.view = this.mergeSnapshot(result.snapshot);
      this.checkpointDirtyWorkingState();
      return { ...result, snapshot: this.view };
    });
  }

  /** Discard exactly one native Save owner's dirty edits and unresolved conflicts. */
  async useDisk(owner: string): Promise<PatchResult> {
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const result = await this.bridge.request({
        operation: 'useDisk',
        owner,
        expectedRevision: this.view.workingRevision,
      });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a Use Disk result.');
      if (result.accepted) {
        const kept = this.history
          .map((entry, index) => ({
            entry: {
              forward: entry.forward.filter((patch) => patchOwner(patch.path) !== owner),
              inverse: entry.inverse.filter((patch) => patchOwner(patch.path) !== owner),
            },
            index,
          }))
          .filter(({ entry }) => entry.forward.length && entry.inverse.length);
        this.cursor = kept.filter(({ index }) => index < this.cursor).length;
        this.history = kept.map(({ entry }) => entry);
        for (const path of this.pendingFields.keys())
          if (patchOwner(path) === owner) this.pendingFields.delete(path);
        const merged = this.mergeSnapshot(result.snapshot);
        this.view = merged;
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: merged };
      }
      return result;
    });
  }

  async mutateSourceDirectory(
    expectedRevision: number,
    kind: 'create' | 'move' | 'delete',
    from: string,
    to = '',
  ): Promise<PatchResult> {
    return this.serial(async () => {
      if (!this.view || this.view.workingRevision !== expectedRevision)
        throw new Error('Stale native source directory revision.');
      const result = await this.bridge.request({
        operation: 'mutateSourceDirectory',
        expectedRevision,
        kind,
        from,
        to,
      });
      if (!result || !('accepted' in result))
        throw new Error('Native source directory response is invalid.');
      if (result.accepted) {
        this.view = this.mergeSnapshot(result.snapshot, result.affectedRecords);
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: this.view };
      }
      return result;
    });
  }

  /** Scoped native Save: an exact-revision multi-owner YAML transaction. */
  async saveOwners(
    owners: readonly string[],
    options: {
      keepMine?: boolean;
      comments?: 'keep' | 'remove' | 'cancel' | 'perEdit';
      pathsByOwner?: Record<string, string[]>;
      textPaths?: string[];
      textContents?: Record<string, string>;
      expectedRevision?: number;
      assetTransition?: import('./native-authoring-worker-contract').NativeAssetTransition;
      saveMode?: 'journaled' | 'explicit-single-file';
    } = {},
  ): Promise<PatchResult> {
    for (const owner of owners)
      if (
        owner !== 'project' &&
        !this.pendingDeletedOwners.has(owner) &&
        !this.view?.recordSnapshots?.[owner]
      ) {
        const inspected = await this.inspectRecord(owner);
        if (!inspected.accepted)
          throw new Error(
            `Native structural Save owner ${owner} is unavailable: ${inspected.error}`,
          );
      }
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      if (
        options.expectedRevision !== undefined &&
        options.expectedRevision !== this.view.workingRevision
      )
        throw new Error('Stale native working Project Save revision.');
      if (options.textPaths?.length) {
        for (const path of options.textPaths)
          if (
            !this.retainedTextSources.has(path) ||
            this.retainedTextSources.get(path)!.text !== options.textContents?.[path] ||
            this.retainedTextSources.get(path)!.conflictBaseRevision
          )
            throw new Error(
              `Native staged source changed before mixed Save (or conflicts): ${path}`,
            );
      }
      const result = await this.bridge.request({
        operation: 'saveOwners',
        owners: [...owners],
        expectedRevision: this.view.workingRevision,
        keepMine: options.keepMine ?? false,
        comments: options.comments ?? 'keep',
        saveMode: options.saveMode ?? 'journaled',
        ...(options.pathsByOwner ? { pathsByOwner: options.pathsByOwner } : {}),
        ...(options.textPaths ? { textPaths: options.textPaths } : {}),
        ...(options.assetTransition ? { assetTransition: options.assetTransition } : {}),
      });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a scoped Save result.');
      if (result.accepted) {
        const merged = this.mergeSnapshot(result.snapshot, result.affectedRecords);
        this.view = merged;
        for (const owner of result.affectedRecords) {
          this.pendingDeletedOwners.delete(owner);
          this.pendingLayoutCopySources.delete(owner);
        }
        if (options.textPaths?.length) {
          for (const path of options.textPaths) {
            if (!result.textSourceDiskRevisions?.[path])
              throw new Error(`Native mixed Save omitted text source acknowledgment: ${path}`);
            this.retainedTextSources.delete(path);
          }
        }
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: merged };
      }
      return result;
    });
  }

  /** The native working session, not TypeScript, decides which physical owners
   * and paths a logical tab Save can commit. */
  private async resolveSaveUnits(
    saveUnitIds: readonly string[],
  ): Promise<Record<string, string[]>> {
    if (!saveUnitIds.length) return {};
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      const revision = this.view.workingRevision;
      const result = await this.bridge.request({
        operation: 'resolveSaveUnits',
        expectedRevision: revision,
        saveUnitIds: [...new Set(saveUnitIds)].sort(),
      });
      if (this.view.workingRevision !== revision)
        throw new Error('Native Save unit resolution became stale.');
      return nativeSaveUnitPathsSchema.parse(result).pathsByOwner;
    });
  }

  async saveUnits(
    saveUnitIds: readonly string[],
    options: {
      keepMine?: boolean;
      comments?: 'keep' | 'remove' | 'cancel' | 'perEdit';
      textPaths?: string[];
      textContents?: Record<string, string>;
      saveMode?: 'journaled' | 'explicit-single-file';
    } = {},
    expectedRevision?: number,
  ): Promise<PatchResult> {
    const pathsByOwner = await this.resolveSaveUnits(saveUnitIds);
    for (const owner of Object.keys(pathsByOwner))
      if (
        owner !== 'project' &&
        !this.pendingDeletedOwners.has(owner) &&
        !this.view?.recordSnapshots?.[owner]
      ) {
        const inspected = await this.inspectRecord(owner);
        if (!inspected.accepted)
          throw new Error(`Native Save unit owner ${owner} is unavailable: ${inspected.error}`);
      }
    return this.saveOwners(Object.keys(pathsByOwner).sort(), {
      ...options,
      pathsByOwner,
      expectedRevision,
    });
  }

  async saveUnit(
    saveUnitId: string,
    options: { keepMine?: boolean; comments?: 'keep' | 'remove' | 'cancel' | 'perEdit' } = {},
    expectedRevision?: number,
  ): Promise<PatchResult> {
    return this.saveUnits([saveUnitId], options, expectedRevision);
  }

  async useDiskUnit(
    saveUnitId: string,
    options: { conflictsOnly?: boolean } = {},
  ): Promise<PatchResult> {
    const pathsByOwner = await this.resolveSaveUnits([saveUnitId]);
    for (const owner of Object.keys(pathsByOwner))
      if (
        owner !== 'project' &&
        !this.pendingDeletedOwners.has(owner) &&
        !this.view?.recordSnapshots?.[owner]
      ) {
        const inspected = await this.inspectRecord(owner);
        if (!inspected.accepted)
          throw new Error(`Native Use Disk unit owner ${owner} is unavailable: ${inspected.error}`);
      }
    return this.serial(async () => {
      if (!this.view) throw new Error('Native working Project has not opened.');
      // The native snapshots own the conflict paths. Restrict the explicit
      // conflict action to those paths, even when the Save unit also contains
      // independent dirty fields or other owners in tracked editor metadata.
      const selectedPaths = options.conflictsOnly
        ? Object.fromEntries(
            Object.entries(pathsByOwner).flatMap(([owner, fields]) => {
              const source = owner === 'project' ? this.view : this.view!.recordSnapshots?.[owner];
              const conflicts = (source?.conflictingPaths ?? []).filter((path) =>
                fields.some((field) => overlaps(field, path)),
              );
              return conflicts.length ? [[owner, conflicts]] : [];
            }),
          )
        : pathsByOwner;
      if (!Object.keys(selectedPaths).length)
        throw new Error('Selected Save unit has no unresolved native conflicts.');
      const result = await this.bridge.request({
        operation: 'useDiskOwners',
        expectedRevision: this.view.workingRevision,
        pathsByOwner: selectedPaths,
      });
      if (!result || !('accepted' in result))
        throw new Error('Native Project did not return a logical Use Disk result.');
      if (result.accepted) {
        this.view = this.mergeSnapshot(result.snapshot, result.affectedRecords);
        for (const owner of result.affectedRecords) this.pendingDeletedOwners.delete(owner);
        const paths = Object.entries(selectedPaths).flatMap(([owner, fields]) =>
          fields.map((field) => ownerPath(owner, field)),
        );
        this.invalidateHistoryPaths(paths);
        for (const path of this.pendingFields.keys())
          if (paths.some((selected) => overlaps(path, selected))) this.pendingFields.delete(path);
        this.checkpointDirtyWorkingState();
        return { ...result, snapshot: this.view };
      }
      return result;
    });
  }

  // Existing editor CommandHandlerResult.patches and history.inversePatches are
  // passed verbatim as intent, not translated into per-action native commands.
  /** The production IPC command seam supplies its own undo/redo intent and
   * authoritative expected revision. Unlike applyAction this does not keep
   * a second main-side command-history cursor: the editor's history remains
   * UI intent, while only the native worker can admit an actual mutation. */
  async applyRevisionedPatches(
    expectedRevision: number,
    patches: readonly JsonPatchOperation[],
    layoutCopySources?: Record<string, string>,
  ): Promise<PatchAck> {
    return this.serial(async () => {
      if (!this.view || this.view.workingRevision !== expectedRevision)
        throw new Error('Stale native Project mutation revision.');
      return this.submit(nativePatches(patches), layoutCopySources);
    });
  }

  async applyAction(
    patches: readonly JsonPatchOperation[],
    inversePatches: readonly JsonPatchOperation[],
  ): Promise<PatchAck> {
    return this.serial(async () => {
      const forward = nativePatches(patches);
      const inverse = nativePatches(inversePatches);
      const result = await this.submit(forward);
      if (result.accepted && result.affectedRecords.length) {
        this.history = this.history.slice(0, this.cursor);
        this.history.push({ forward, inverse });
        ++this.cursor;
      }
      return result;
    });
  }

  async undo(): Promise<PatchAck> {
    return this.serial(async () => {
      if (!this.cursor) throw new Error('No native Project command to undo.');
      const result = await this.submit(this.history[this.cursor - 1]!.inverse);
      if (result.accepted) --this.cursor;
      return result;
    });
  }

  async redo(): Promise<PatchAck> {
    return this.serial(async () => {
      if (this.cursor >= this.history.length) throw new Error('No native Project command to redo.');
      const result = await this.submit(this.history[this.cursor]!.forward);
      if (result.accepted) ++this.cursor;
      return result;
    });
  }

  async reopenAndReplay(sessionId: string): Promise<Snapshot> {
    const checkpoint = this.dirtyCheckpoint();
    this.recoveryOwnerEvidence.clear();
    for (const [owner, evidence] of Object.entries(checkpoint.ownerEvidence ?? {}))
      this.recoveryOwnerEvidence.set(owner, evidence);
    return this.replayDirtyCheckpoint(sessionId, checkpoint.conflicts);
  }

  private async replayDirtyCheckpoint(
    sessionId: string,
    conflicts: Record<string, string[]>,
  ): Promise<Snapshot> {
    return this.serial(async () => {
      if (!this.projectSessionId || this.projectSessionId !== sessionId)
        throw new Error('Cannot replay native edits into a different Project session.');
      // Never replay an unacknowledged response: only retained accepted batches
      // have a known semantic effect. Every replayed owner is pinned to the
      // original exact source identity, not the worker's new revision zero.
      const batches = [...this.retained];
      const textSources = [...this.retainedTextSources];
      const evidence = new Map(this.recoveryOwnerEvidence);
      const reconciledOwners = new Set<string>();
      const unresolvedWithoutBase: Record<string, string[]> = {};
      this.patchDiagnostics = null;
      const opened = await this.bridge.open(sessionId);
      this.view = opened.snapshot;
      this.rebuildRecoveryRecords(opened.snapshot);
      this.pendingDeletedOwners.clear();
      this.pendingLayoutCopySources.clear();
      try {
        // Older journals have no owner evidence. An exact absent-source
        // precondition plus a whole-record Add is sufficient to restore a
        // creation without reconstructing any other old source values.
        for (const batch of batches) {
          if (batch.patches.length !== 1) continue;
          const [patch] = batch.patches;
          if (
            patch.operation !== 'add' ||
            !patch.value ||
            typeof patch.value !== 'object' ||
            Array.isArray(patch.value)
          )
            continue;
          const locale = /^\/localization\/(translations|assets)\/([^/]+)$/.exec(patch.path);
          const owner = locale
            ? `i18n/${locale[1] === 'translations' ? 'locales' : 'assets'}/${locale[2]}.yaml`
            : patchOwner(patch.path);
          if (
            owner === 'project' ||
            batch.diskPreconditions[owner] !== 'absent' ||
            patch.path !== logicalOwnerPath(owner) ||
            evidence.has(owner)
          )
            continue;
          evidence.set(owner, {
            diskRevision: 'absent',
            baseline: {},
            working: structuredClone(patch.value as Record<string, unknown>),
          });
        }
        for (const [owner, base] of evidence) {
          if (!batches.some((batch) => Object.hasOwn(batch.diskPreconditions, owner))) continue;
          const restored = await this.bridge.request({
            operation: 'recoverOwner',
            expectedRevision: this.view.workingRevision,
            owner,
            diskRevision: base.diskRevision,
            baseline: base.baseline,
            working: base.working,
          });
          if (!restored || !('accepted' in restored) || !restored.accepted)
            throw new Error(
              `Native Project recovery cannot reconcile ${owner}: ${restored && 'error' in restored ? restored.error : 'invalid response'}`,
            );
          this.view = this.mergeSnapshot(restored.snapshot, restored.affectedRecords);
          reconciledOwners.add(owner);
        }
        for (const batch of batches) {
          const remaining = batch.patches.filter(
            (patch) =>
              !reconciledOwners.has(patchOwner(patch.path)) &&
              !(
                patch.path.startsWith('/localization/') &&
                Object.keys(batch.diskPreconditions).every((owner) => reconciledOwners.has(owner))
              ),
          );
          if (!remaining.length) continue;
          // A historical batch can contain multiple physical owners. Native
          // recovery already verified/rebased some of them, so stale source
          // preconditions must not be submitted a second time for those owners.
          const remainingPreconditions = Object.fromEntries(
            Object.entries(batch.diskPreconditions).filter(
              ([owner]) => !reconciledOwners.has(owner),
            ),
          );
          let result = await this.requestPatch(
            remaining,
            remainingPreconditions,
            batch.layoutCopySources,
          );
          if (!result.accepted && result.error.startsWith('Recovery source conflict for ')) {
            // Checkpoints from before bounded native preimages cannot prove a
            // disjoint change. Retain working intent against today's native
            // disk baseline, but require explicit whole-owner resolution.
            const changedOwner = result.error.slice('Recovery source conflict for '.length);
            if (evidence.has(changedOwner))
              throw new Error(`Native Project recovery unexpectedly rejected ${changedOwner}`);
            result = await this.requestPatch(remaining, undefined, batch.layoutCopySources);
            if (result.accepted)
              for (const changed of Object.keys(remainingPreconditions)) {
                const state = result.affectedSnapshots[changed];
                // Older journals have no B values, so every retained dirty
                // path must be resolved; no path can be proved disjoint.
                const paths = state?.dirtyPatches.map((patch) => patch.path) ?? [];
                if (paths.length) unresolvedWithoutBase[changed] = paths;
              }
          }
          if (!result.accepted) throw new Error(`Native Project replay conflict: ${result.error}`);
          this.applyPatchAck(result);
          for (const patch of batch.patches) {
            if (patch.operation === 'add' && /^\/layouts\/[a-z][a-z0-9-]*$/.test(patch.path)) {
              const owner = patch.path.slice(1);
              if (batch.layoutCopySources?.[owner])
                this.pendingLayoutCopySources.set(owner, batch.layoutCopySources[owner]);
            }
            if (patch.operation === 'remove' && /^\/layouts\/[a-z][a-z0-9-]*$/.test(patch.path))
              this.pendingLayoutCopySources.delete(patch.path.slice(1));
            if (
              patch.operation !== 'remove' ||
              (!/^\/[a-z]+\/[a-z][a-z0-9-]*$/.test(patch.path) &&
                !/^\/localization\/(translations|assets)\/[^/]+$/.test(patch.path))
            )
              continue;
            const localized = /^\/localization\/(translations|assets)\/([^/]+)$/.exec(patch.path);
            const owner = localized
              ? `i18n/${localized[1] === 'translations' ? 'locales' : 'assets'}/${localized[2]}.yaml`
              : patch.path.slice(1);
            if (
              !this.view.recordSnapshots?.[owner] &&
              batch.diskPreconditions[owner] &&
              batch.diskPreconditions[owner] !== 'absent'
            )
              this.pendingDeletedOwners.set(owner, batch.diskPreconditions[owner]);
          }
        }
        for (const [path, retained] of textSources) {
          let restored = await this.bridge.request({
            operation: 'stageTextSource',
            expectedRevision: this.view.workingRevision,
            path,
            text: retained.text,
            diskPrecondition: retained.diskRevision,
          });
          if (
            restored &&
            'accepted' in restored &&
            !restored.accepted &&
            (restored.error.startsWith('Text overlay requires an admitted ') ||
              restored.error.startsWith('External source conflict for ') ||
              restored.error.startsWith('Native Project text-source recovery conflict for ') ||
              restored.error.startsWith('filesystem error: cannot make canonical path:'))
          ) {
            // Reopening an old overlay is not an authorization to write the
            // newer physical bytes. Stage only in native memory against a
            // freshly checked physical revision and retain the old revision
            // as unresolved editor conflict evidence.
            const current = await this.bridge.currentTextSourceRevision(path);
            if (current === 'absent' && retained.admittedAtStage !== true)
              throw new Error(
                `Native Project cannot prove deleted text source was previously admitted: ${path}`,
              );
            restored =
              current === 'absent'
                ? await this.bridge.request({
                    operation: 'recoverDeletedTextSource',
                    expectedRevision: this.view.workingRevision,
                    path,
                    text: retained.text,
                    diskPrecondition: 'absent',
                  })
                : await this.bridge.request({
                    operation: 'stageTextSource',
                    expectedRevision: this.view.workingRevision,
                    path,
                    text: retained.text,
                    diskPrecondition: current,
                  });
            if (
              restored &&
              'accepted' in restored &&
              restored.accepted &&
              restored.textSourceStaged
            )
              this.retainedTextSources.set(path, {
                text: retained.text,
                diskRevision: current,
                admittedAtStage: retained.admittedAtStage,
                conflictBaseRevision: retained.conflictBaseRevision ?? retained.diskRevision,
              });
          }
          if (!restored || !('accepted' in restored) || !restored.accepted)
            throw new Error(
              `Native Project text-source replay failed for ${path}: ${restored && 'error' in restored ? restored.error : 'invalid response'}`,
            );
          if (restored.textSourceStaged === false) this.retainedTextSources.delete(path);
          if (
            restored.textSourceDiskRevision !==
              (this.retainedTextSources.get(path)?.diskRevision ?? retained.diskRevision) &&
            restored.textSourceStaged !== false
          )
            throw new Error(`Native Project text-source recovery conflict for ${path}`);
          this.view = this.mergeSnapshot(restored.snapshot);
        }
        // The native three-way merge may have found new overlaps while the
        // editor was closed. Carry those forward alongside still-unresolved
        // older conflicts, rather than replacing them with the old snapshot.
        const allConflicts: Record<string, string[]> = {};
        for (const owner of new Set([
          ...Object.keys(conflicts),
          ...Object.keys(unresolvedWithoutBase),
        ])) {
          const state = owner === 'project' ? this.view : this.view.recordSnapshots?.[owner];
          if (!state?.dirty) continue;
          const retained = [
            ...(conflicts[owner] ?? []),
            ...(unresolvedWithoutBase[owner] ?? []),
          ].filter((path) => state.dirtyPatches.some((patch) => overlaps(path, patch.path)));
          const paths = [...new Set([...(state.conflictingPaths ?? []), ...retained])];
          if (paths.length) allConflicts[owner] = paths;
        }
        if (Object.keys(allConflicts).length) {
          const restored = await this.bridge.request({
            operation: 'restoreConflicts',
            expectedRevision: this.view.workingRevision,
            conflicts: allConflicts,
          });
          if (!restored || !('accepted' in restored) || !restored.accepted)
            throw new Error(
              `Native Project conflict recovery failed: ${restored && 'error' in restored ? restored.error : 'invalid response'}`,
            );
          this.view = this.mergeSnapshot(restored.snapshot);
        }
      } catch (error) {
        this.bridge.close();
        this.view = null;
        this.recoveryRecords.clear();
        throw error;
      }
      this.checkpointDirtyWorkingState();
      return this.snapshot()!;
    });
  }

  private async submit(
    patches: NativePatch[],
    layoutCopySources?: Record<string, string>,
  ): Promise<PatchAck> {
    const result = await this.requestPatch(patches, undefined, layoutCopySources);
    if (result.accepted) {
      this.applyPatchAck(result);
      const merged = this.view!;
      if (!result.affectedRecords.length) return result;
      for (const patch of patches) {
        const localized = /^\/localization\/(translations|assets)\/([^/]+)$/.exec(patch.path);
        if (!localized && !/^\/[a-z]+\/[a-z][a-z0-9-]*$/.test(patch.path)) continue;
        const owner = localized
          ? `i18n/${localized[1] === 'translations' ? 'locales' : 'assets'}/${localized[2]}.yaml`
          : patch.path.slice(1);
        if (patch.operation === 'add' && merged.recordSnapshots?.[owner])
          this.pendingDeletedOwners.delete(owner);
        if (patch.operation === 'add' && layoutCopySources?.[owner])
          this.pendingLayoutCopySources.set(owner, layoutCopySources[owner]);
        if (patch.operation === 'remove') this.pendingLayoutCopySources.delete(owner);
      }
      if (
        result.affectedRecords.some(
          (owner) => owner !== 'project' && !merged.recordSnapshots?.[owner],
        )
      ) {
        this.checkpointDirtyWorkingState();
      } else {
        this.retained.push({
          patches,
          diskPreconditions: sourceRevisions(merged, result.affectedRecords),
          ...(layoutCopySources ? { layoutCopySources } : {}),
        });
      }
    }
    return result;
  }

  private applyPatchAck(ack: PatchAck): void {
    if (!this.view || !ack.accepted || ack.baseWorkingRevision !== this.view.workingRevision)
      throw new Error('Native PatchAck cannot advance this working Project.');
    let records = this.view.recordSnapshots;
    if (
      ack.affectedRecords.some((owner) => owner !== 'project') &&
      (this.recordTableShared || !records)
    ) {
      records = { ...records };
      this.recordTableShared = false;
    }
    for (const owner of ack.affectedRecords) {
      if (owner === 'project') continue;
      const snapshot = ack.affectedSnapshots[owner];
      const status = ack.dirtyOwnerUpdates[owner]!;
      if (snapshot) {
        records![owner] = snapshot;
        this.updateRecoveryRecord(owner, snapshot);
        this.pendingDeletedOwners.delete(owner);
      } else {
        delete records![owner];
        this.recoveryRecords.delete(owner);
        if (status.dirty) this.pendingDeletedOwners.set(owner, status.diskSourceRevision);
        else this.pendingDeletedOwners.delete(owner);
      }
    }
    const diagnostics = this.patchDiagnostics;
    if (!diagnostics || diagnostics.generation !== ack.diagnosticsGeneration)
      throw new Error('Native PatchAck diagnostics publication is unavailable.');
    this.view = {
      ...this.view,
      ...ack.affectedSnapshots.project,
      workingRevision: ack.workingRevision,
      dirty: ack.projectDirty,
      valid: ack.projectValid,
      diagnostics: diagnostics.entries,
      recordSnapshots: records,
    };
  }

  private mergeSnapshot(incoming: Snapshot, affectedRecords: readonly string[] = []): Snapshot {
    const records = { ...this.view?.recordSnapshots, ...incoming.recordSnapshots };
    for (const owner of affectedRecords)
      if (owner !== 'project' && !incoming.recordSnapshots?.[owner]) delete records[owner];
    const merged = {
      ...incoming,
      recordSnapshots: records,
    };
    this.rebuildRecoveryRecords(merged);
    return merged;
  }

  private rebuildRecoveryRecords(snapshot: Snapshot): void {
    this.recordTableShared = true;
    this.recoveryRecords.clear();
    for (const [owner, record] of Object.entries(snapshot.recordSnapshots ?? {}))
      this.updateRecoveryRecord(owner, record);
  }

  private updateRecoveryRecord(owner: string, record: OwnerSnapshot): void {
    if (record.dirty || record.dirtyPatches.length || record.conflictingPaths?.length)
      this.recoveryRecords.set(owner, record);
    else this.recoveryRecords.delete(owner);
  }

  private invalidateHistoryPaths(changedPaths: readonly string[]): void {
    const kept = this.history
      .map((entry, index) => ({ entry, index }))
      .filter(
        ({ entry }) =>
          ![...entry.forward, ...entry.inverse].some((patch) =>
            changedPaths.some((changed) => overlaps(patch.path, changed)),
          ),
      );
    this.cursor = kept.filter(({ index }) => index < this.cursor).length;
    this.history = kept.map(({ entry }) => entry);
  }

  /** Recreate a minimal replayable journal from the current verified baselines.
   * This is necessary after reconciliation or Save advances source revisions. */
  private checkpointDirtyWorkingState(): void {
    this.retained = this.currentDirtyBatches();
  }

  private currentDirtyBatches(): RetainedBatch[] {
    if (!this.view) return [];
    const batches: RetainedBatch[] = [];
    const owners: Array<[string, Snapshot | NonNullable<Snapshot['recordSnapshots']>[string]]> = [
      ['project', this.view],
      ...this.recoveryRecords,
    ];
    for (const [owner, state] of owners) {
      if (!state.dirty) continue;
      if (state.baseline === undefined)
        throw new Error(`Native owner ${owner} has no saved baseline for recovery.`);
      const prefix = owner === 'project' ? '' : logicalOwnerPath(owner);
      // The native owner computes the canonical B->L diff. Do not interpret
      // sparse source semantics a second time in the Electron host.
      let patches = this.checkpointPatches.get(state.dirtyPatches);
      if (!patches) {
        patches = freezeNativeDto(
          structuredClone(
            state.dirtyPatches.map((patch) => ({
              ...patch,
              path:
                state.diskSourceRevision === 'absent' && owner !== 'project' && patch.path === '/'
                  ? prefix
                  : prefix + patch.path,
            })),
          ),
        );
        this.checkpointPatches.set(state.dirtyPatches, patches);
      }
      if (patches.length)
        batches.push({
          patches,
          diskPreconditions: sourceRevisions(this.view, [owner]),
          ...(this.pendingLayoutCopySources.has(owner)
            ? {
                layoutCopySources: { [owner]: this.pendingLayoutCopySources.get(owner)! },
              }
            : {}),
        });
    }
    for (const [owner, revision] of this.pendingDeletedOwners)
      batches.push({
        patches: [{ operation: 'remove', path: logicalOwnerPath(owner) }],
        diskPreconditions: { [owner]: revision },
      });
    return batches;
  }

  private async requestPatch(
    patches: NativePatch[],
    diskPreconditions?: Record<string, string>,
    layoutCopySources?: Record<string, string>,
  ): Promise<PatchAck> {
    if (!this.view) throw new Error('Native working Project has not opened.');
    const result = await this.bridge.request({
      operation: 'patch',
      expectedRevision: this.view.workingRevision,
      patches,
      ...(diskPreconditions ? { diskPreconditions } : {}),
      ...(layoutCopySources ? { layoutCopySources } : {}),
      ...(this.patchDiagnostics
        ? { knownDiagnosticsGeneration: this.patchDiagnostics.generation }
        : {}),
    });
    if (!result || !('baseWorkingRevision' in result))
      throw new Error('Native Project did not return a patch result.');
    if (!result.accepted && result.workingRevision !== this.view.workingRevision)
      throw new Error('Native working Project revision diverged.');
    if (result.projectDiagnostics !== null) {
      this.patchDiagnostics = {
        generation: result.diagnosticsGeneration,
        entries: result.projectDiagnostics,
      };
    } else if (this.patchDiagnostics?.generation !== result.diagnosticsGeneration) {
      throw new Error('Native PatchAck omitted the required diagnostics publication.');
    }
    return result;
  }

  private serial<T>(operation: () => Promise<T>): Promise<T> {
    const next = this.queue.then(operation, operation);
    this.queue = next.catch(() => undefined);
    return next;
  }
}
