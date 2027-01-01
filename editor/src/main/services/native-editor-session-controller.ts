import { constants } from 'node:fs';
import { open, realpath, mkdtemp, readFile, rm, lstat } from 'node:fs/promises';
import os from 'node:os';
import { createHash } from 'node:crypto';
import sharp from 'sharp';
import path from 'node:path';
import { yamlCommentImpacts } from '../../shared/project-workspace/yaml-comment-impact';
import type { SpeechTrackKey } from '../../shared/project-schema/authoring-speech';
import type { AuthoringProject } from '../../shared/project-schema/authoring-project';
import { canonicalProjectPersistenceContentJson } from '../../shared/project-schema/editor-project-state';
import { projectFromNativeCompletePreparation } from './native-authoring-runtime-preparation';
import type { NativeAuthoringSessionBridge } from './native-authoring-session-bridge';
import type { NativeAuthoringWorkingProject } from './native-authoring-working-project';
import type { ActiveProjectSessionService } from './active-project-session-service';
import type { JsonPatchOperation } from '../../renderer/project/json-patch';
import {
  prepareNativeFocusedWorking,
  type PreparedFocusedWorking,
} from './native-focused-preview-preparation';
import type { EnginePreviewServer } from '../engine-preview-server';
import type { ShaderVariant } from '../../shared/shader-variants';
import type {
  PlaybackReportResponse,
  NativeTestProgress,
  NativeRecoveredInvalidDrafts,
  NativeProjectValidationResponse,
  NativeValidationStatus,
} from '../../shared/editor-tooling';
import { invokeNovelTeaNativeOperation } from '../../shared/noveltea-cli-subprocess';
import {
  modelAssetInspectionSchema,
  modelStageImportPlanSchema,
  type ModelAssetInspection,
  type ModelStageImportRequest,
  type ModelTextureExtractionRequest,
} from '../../shared/model-asset-inspection';
import { assetFolderForKind, parseAssetData } from '../../shared/project-schema/authoring-assets';
import type { ImportedAssetMetadata } from '../../shared/asset-import';
import { z } from 'zod';
import { NativeDirtyCheckpointStore } from './native-dirty-checkpoint-store';
import { profileProjectEdit } from './project-edit-profile';
import { patchOwner, type NativeDirtyCheckpoint } from './native-authoring-working-project';
import { NativeAssetStagingService } from './native-asset-staging-service';
import type { ProjectSourceStructuralRequest } from '../../shared/project-source-files';
import { planNativeProjectSourceTransaction } from './native-project-source-transactions';
import { projectSourceUsages } from './project-source-usage-reader';
import { diffJsonDocuments } from '../../renderer/project/project-external-reconciliation';
import { jsonValuesEqual, type JsonValue } from '../../renderer/project/json-value';
import { nativeAssetContentHashes, verifyNativeSourceBytes } from './native-authoring-source-proof';
import {
  classifyProjectValidationDiagnostics,
  collectProjectValidationDiagnostics,
  projectValidationBlocksBoundary,
} from '../../shared/project-schema/project-diagnostic-projection';
import type { NativeExportAssessmentResult } from '../../shared/native-export-assessment';
import { NativeWorkingValidationWorker } from './native-working-validation-worker';
import { projectFlowPredictionIndexForTooling } from '../../shared/flow-prediction-tooling';
import { flowPredictionIndexSchema } from '../../shared/project-schema/compiled-project';
import {
  workingValidationFailureCode,
  workingValidationSourceConflict,
} from './working-validation-error';
import {
  nativeOwnersForChangedSources,
  nativeTextReconciliationOwner,
} from '../../shared/native-external-source-owners';
import type {
  WorkingValidationDiagnostic,
  WorkingValidationProjection,
  WorkingRuntimeArtifactLease,
  WorkingRuntimePreparation,
  WorkingTestOperation,
  WorkingTestResult,
  WorkingTestResponse,
  WorkingValidationAck,
} from '../../shared/working-validation-worker-contract';
import {
  NativeWorkingSourcePublisher,
  nativeWorkingSourceProjection,
} from './native-working-source-publisher';
import type { WorkingSourceRepresentations } from '../../shared/editor-tooling';
import type {
  NativeAuthoringPatchResult,
  NativeFocusedWorkingRequest,
} from './native-authoring-worker-contract';
import {
  planOfflineWorkingSourceImport,
  workingSourceRevision,
} from './native-working-source-import';

export interface NativeCleanExportAdmission {
  readonly project: AuthoringProject;
  readonly diagnostics: ReturnType<typeof classifyProjectValidationDiagnostics>;
  readonly runtimeAssetReferences: readonly string[];
  readonly workingRevision: number;
  readonly sourceRevisions: Readonly<Record<string, string>>;
}

/**
 * Editor-main integration for the native Project admission lifecycle.
 *
 * Native admission is independent of the TypeScript Workspace. The candidate
 * parity entrypoint can additionally compare against a saved legacy snapshot,
 * but production entrypoints must consume admitFromNative instead.
 */
export class NativeEditorSessionController {
  private publicationDrain: Promise<void> = Promise.resolve();
  private activeId: string | null = null;
  private generation = 0;
  private readonly unsubscribeFailure: () => void;
  private checkpointWrites: Promise<void> = Promise.resolve();
  private recoveredProject: AuthoringProject | null = null;
  private recoveryFailure: string | null = null;
  private assetStaging: NativeAssetStagingService | null = null;
  private readonly modelTextureClaims = new Set<string>();
  private readonly workingSourcePublisher: NativeWorkingSourcePublisher;
  private validationWorker: NativeWorkingValidationWorker | null = null;
  private readonly testFlights = new Map<
    string,
    Promise<
      | Exclude<WorkingTestResult, { status: 'executed' }>
      | { status: 'executed'; response: WorkingTestResponse }
      | { status: 'blocked'; diagnostics: NativeProjectValidationResponse['diagnostics'] }
    >
  >();
  private validationSequence = 0;
  private validationFlight: {
    sessionId: string;
    generation: number;
    workingRevision: number;
    projectionRevision: number;
    physicalSequence: number;
    includePrediction: boolean;
    immediate: boolean;
    publish?: (result: NativeProjectValidationResponse) => void;
    promise?: Promise<NativeProjectValidationResponse>;
  } | null = null;
  private validationDiagnosticSequence = 0;
  private retainedValidationDiagnostics: {
    projection: WorkingValidationProjection;
    physicalSequence: number;
    stage1: WorkingValidationDiagnostic[];
    downstream: WorkingValidationDiagnostic[];
    diagnostics: NativeProjectValidationResponse['diagnostics'];
    id: string;
  } | null = null;
  private validationPhysicalSequence = 0;
  private readonly validationSourceOwners = new Map<string, number>();
  private readonly validationSourceFailures = new Map<string, string>();
  private readonly validationSourceWaiters = new Set<() => void>();
  private readonly modelInspectionCache = new Map<
    string,
    { key: string; result: ModelAssetInspection }
  >();
  private readonly unsubscribeSourceObservation?: () => void;

  constructor(
    private readonly authority: Pick<
      ActiveProjectSessionService,
      'isCurrent' | 'requireActiveProjectRoot'
    >,
    private readonly bridge: Pick<NativeAuthoringSessionBridge, 'close' | 'onFailure'> &
      Partial<
        Pick<
          NativeAuthoringSessionBridge,
          'sourceRevision' | 'exchangeWorkingSource' | 'closeAndWait' | 'subscribe'
        >
      >,
    private readonly working: Pick<
      NativeAuthoringWorkingProject,
      | 'open'
      | 'prepareCompleteWorking'
      | 'prepareFocusedWorking'
      | 'validateWorking'
      | 'semanticGraph'
      | 'applyRevisionedPatches'
      | 'saveUnits'
      | 'saveOwners'
      | 'mutateSourceDirectory'
      | 'stageTextSource'
      | 'saveTextSources'
      | 'snapshot'
      | 'workingRevision'
      | 'recoverySnapshot'
      | 'reconcile'
      | 'useDiskUnit'
      | 'dirtyCheckpoint'
      | 'restoreDirtyCheckpoint'
      | 'reopenAndReplay'
      | 'markExternalWorkingConflicts'
      | 'setPendingFieldText'
    > &
      Partial<
        Pick<
          NativeAuthoringWorkingProject,
          | 'dirtyOwnerPaths'
          | 'workingValidationProjection'
          | 'locateWorkingDiagnostics'
          | 'observeValidationSources'
          | 'hasStagedTextSource'
          | 'speechText'
        >
      >,
    private readonly checkpoints: Pick<
      NativeDirtyCheckpointStore,
      'readResult' | 'write'
    > = new NativeDirtyCheckpointStore(),
    private readonly validationOptions: {
      reconcileThroughRenderer?: boolean;
      publishTestProgress?: (event: NativeTestProgress) => void;
    } = {},
  ) {
    this.workingSourcePublisher = new NativeWorkingSourcePublisher(
      200,
      this.sourceRevisionFor(),
      bridge.exchangeWorkingSource?.bind(bridge),
    );
    this.unsubscribeFailure = bridge.onFailure((error) => {
      const sessionId = this.activeId;
      if (!sessionId) return;
      this.activeId = null;
      this.notifyValidationSourceWaiters();
      const validationDrain = this.validationWorker?.close();
      this.validationWorker = null;
      this.retainedValidationDiagnostics = null;
      this.publicationDrain = Promise.all([this.publicationDrain, validationDrain]).then(
        () => undefined,
      );
      const generation = ++this.generation;
      this.recoveryFailure = `Native Project worker failed: ${error.message}. Reopen the Project to restore acknowledged unsaved changes.`;
      void this.recoverWorker(sessionId, generation);
    });
    this.unsubscribeSourceObservation = bridge.subscribe?.((delta) => {
      if (delta.sessionId !== this.activeId || !this.isAdmitted(delta.sessionId)) return;
      this.validationPhysicalSequence++;
      if (
        delta.changedSourcePaths.length ||
        !delta.observation.authoritative ||
        !delta.observation.scopedAuthority
      )
        this.validationWorker?.supersede();
      if (!delta.observation.authoritative || !delta.observation.scopedAuthority) return;
      const owners = new Set(nativeOwnersForChangedSources(delta.changedSourcePaths));
      for (const path of delta.changedSourcePaths) {
        const owner = nativeTextReconciliationOwner(path);
        if (owner && this.working.hasStagedTextSource?.(path)) owners.add(owner);
      }
      for (const owner of owners) {
        this.validationSourceOwners.set(owner, delta.sequence);
        this.validationSourceFailures.delete(owner);
      }
      this.notifyValidationSourceWaiters();
    });
  }

  private notifyValidationSourceWaiters(): void {
    for (const waiter of this.validationSourceWaiters) waiter();
  }

  /** A renderer watcher can attach after a native observation was consumed.
   * Replay only still-unacknowledged native reconciliation owners. */
  pendingValidationSourceOwners(projectSessionId: string): string[] {
    if (!this.isAdmitted(projectSessionId)) return [];
    return [...this.validationSourceOwners.keys()].sort();
  }

  private async fenceValidationObservation(
    physicalSequence: number,
    requireAuthority: boolean,
  ): Promise<void> {
    const observation = await this.working.observeValidationSources?.();
    if (
      physicalSequence !== this.validationPhysicalSequence ||
      (requireAuthority &&
        observation &&
        (!observation.authoritative || !observation.scopedAuthority))
    )
      throw workingValidationSourceConflict(
        'Working validation sources changed before publication.',
      );
  }

  /** Renderer-owned structured projections must be rebased on their existing
   * native command queue. Never advance that projection behind the renderer.
   * Main-only callers instead reconcile directly against the same native owner. */
  private async reconcileValidationSources(
    sessionId: string,
    sequence: number | undefined,
    expectedRevision: number,
  ): Promise<number | undefined> {
    await this.working.observeValidationSources?.();
    const superseded = () =>
      !this.isAdmitted(sessionId) ||
      (sequence !== undefined && sequence !== this.validationSequence);
    if (superseded()) return;
    const failure = () => {
      const error = this.validationSourceFailures.values().next().value;
      if (error)
        throw workingValidationSourceConflict('Working validation sources changed: ' + error);
    };
    failure();
    if (!this.validationSourceOwners.size) return;
    if (!this.validationOptions.reconcileThroughRenderer) {
      let revision = expectedRevision;
      for (const owner of [...this.validationSourceOwners.keys()].sort()) {
        if (superseded()) return;
        const result = await this.reconcile(sessionId, revision, owner);
        if (!result.accepted)
          throw workingValidationSourceConflict(
            'Working validation sources changed: ' + result.error,
          );
        revision = result.snapshot.workingRevision;
      }
      return revision;
    }
    // The native observation event is already on the renderer's normal
    // reconciliation lane. Wait for its acknowledged owner operations, not a
    // speculative second native mutation or an arbitrary filesystem read.
    await new Promise<void>((resolve, reject) => {
      const finish = (error?: Error) => {
        clearTimeout(timer);
        this.validationSourceWaiters.delete(check);
        if (error) reject(error);
        else resolve();
      };
      const check = () => {
        if (superseded() || !this.validationSourceOwners.size || this.validationSourceFailures.size)
          finish();
      };
      const timer = setTimeout(
        () =>
          finish(
            workingValidationSourceConflict(
              'Working validation sources changed: native reconciliation did not acknowledge the observed owners.',
            ),
          ),
        30_000,
      );
      this.validationSourceWaiters.add(check);
      check();
    });
    failure();
  }

  sourceRevisionFor(): ((bytes: Uint8Array) => string) | undefined {
    return this.bridge.sourceRevision?.bind(this.bridge);
  }

  private async recoverWorker(sessionId: string, generation: number): Promise<void> {
    try {
      await this.checkpointWrites;
      if (generation !== this.generation || !this.authority.isCurrent(sessionId)) return;
      const root = this.authority.requireActiveProjectRoot(sessionId);
      const projectId = this.projectIdentity;
      if (!projectId) throw new Error('Native Project identity is no longer available.');
      const { checkpoint } = await this.checkpoints.readResult(root, projectId);
      if (generation !== this.generation || !this.authority.isCurrent(sessionId)) return;
      if (checkpoint) await this.working.restoreDirtyCheckpoint(sessionId, checkpoint);
      else await this.working.open(sessionId);
      if (generation !== this.generation || !this.authority.isCurrent(sessionId)) return;
      // A renderer whose request was interrupted has an uncertain revision;
      // reopen is required to resynchronize its command and Save baselines.
    } catch (error) {
      if (generation === this.generation)
        this.recoveryFailure = `Native Project recovery blocked: ${error instanceof Error ? error.message : String(error)}. Unsaved changes remain in the local recovery journal; reopen the Project to recover them.`;
    }
  }

  private async persistAcknowledged(projectSessionId: string, generation: number): Promise<void> {
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Project changed before recovery checkpoint publication.');
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    const projectId = this.projectIdentity;
    if (!projectId) throw new Error('Native recovery Project identity is unavailable.');
    const checkpointStarted = performance.now();
    const checkpoint = this.working.dirtyCheckpoint();
    // Capture the same revision as the checkpoint before awaiting fsync.
    const nativeSnapshot = this.working.recoverySnapshot();
    const next = this.checkpointWrites.then(() =>
      this.checkpoints.write(root, projectId, checkpoint),
    );
    this.checkpointWrites = next.catch(() => undefined);
    try {
      await next;
      profileProjectEdit('recovery-checkpoint', checkpointStarted);
    } catch (error) {
      this.recoveryFailure = `Native recovery checkpoint failed: ${error instanceof Error ? error.message : String(error)}. Reopen this Project before editing.`;
      this.activeId = null;
      this.bridge.close();
      throw error;
    }
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Project was superseded during recovery checkpoint publication.');
    if (nativeSnapshot && Array.isArray(nativeSnapshot.dirtyPatches))
      this.workingSourcePublisher.schedule(root, projectId, nativeSnapshot, checkpoint);
  }

  /** Flush publisher without treating agent-modified files as native or saved Project content. */
  async flushWorkingSources(
    projectSessionId = this.activeId ?? '',
  ): Promise<WorkingSourceRepresentations> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Working-source publication requires the admitted Project session.');
    const expectedRevision = this.working.workingRevision();
    await this.checkpointWrites;
    await this.workingSourcePublisher.flush();
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Working-source publication completed for a superseded Project.');
    const snapshot = this.working.snapshot();
    if (!snapshot) throw new Error('Native working-source snapshot is no longer available.');
    if (snapshot.workingRevision !== expectedRevision)
      throw new Error(
        'Native working revision changed during publication; regenerate the repair prompt.',
      );
    return Object.fromEntries(
      [...nativeWorkingSourceProjection(snapshot, this.working.dirtyCheckpoint())].map(
        ([owner, projection]) => [owner, projection.representation],
      ),
    );
  }

  workingSourcePublicationError(): string | null {
    return this.workingSourcePublisher.error;
  }

  private projectIdentity: string | null = null;

  private async importOfflineWorkingSources(
    root: string,
    projectId: string,
    projectSessionId: string,
    generation: number,
    checkpoint: NativeDirtyCheckpoint | null,
    expectedRevision?: number,
  ): Promise<{
    warnings: { code: string; severity: 'warning'; path: string; message: string }[];
    blocked: boolean;
    changed: boolean;
    affectedOwners: string[];
    textOwners: string[];
    pendingFields: Record<string, string | null>;
  }> {
    const current = this.working.snapshot();
    if (!current) throw new Error('Native recovery lacks a working snapshot.');
    const plan = await planOfflineWorkingSourceImport(
      root,
      projectId,
      current,
      checkpoint,
      this.sourceRevisionFor(),
    );
    const warnings = plan.warnings.map(({ sourcePath, message }) => ({
      code: 'native.working_source.conflict',
      severity: 'warning' as const,
      path: `/${sourcePath}`,
      message,
    }));
    let blocked = plan.obstructed;
    let acknowledged = false;
    const affectedOwners = new Set<string>();
    const textOwners = new Set<string>();
    const pendingFields: Record<string, string | null> = {};
    let revision = expectedRevision;
    if (plan.obstructed || plan.changes.length) await this.workingSourcePublisher.cancel();
    for (const change of plan.changes) {
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Offline working-source admission was superseded.');
      try {
        if (revision !== undefined && this.working.workingRevision() !== revision)
          throw new Error(
            'Native working revision changed during import; retry against the new revision.',
          );
        const path = change.sourcePath;
        const artifact =
          change.sourceChanged || change.text ? `files/${path}` : `pending/${path}.json`;
        const expected = artifact.startsWith('pending/') ? change.pendingObserved : change.observed;
        if ((await workingSourceRevision(root, artifact)) !== expected)
          throw new Error('Agent changed working source during admission.');
        if (revision !== undefined && this.working.workingRevision() !== revision)
          throw new Error('Native editor advanced while working-file bytes were inspected.');
        if (change.patches.length) {
          const currentRevision = revision ?? this.working.workingRevision();
          if (currentRevision === undefined)
            throw new Error('Native Project revision is unavailable.');
          const result = await this.working.applyRevisionedPatches(currentRevision, change.patches);
          if (!result.accepted) throw new Error(result.error);
          acknowledged = true;
          affectedOwners.add(change.owner);
        }
        if (change.text) {
          const result = await this.working.stageTextSource(
            path,
            change.text.value,
            change.text.diskRevision,
            false,
            revision,
          );
          if (!result.accepted) throw new Error(result.error);
          acknowledged = true;
          textOwners.add(change.owner);
        }
        if (change.pending) {
          for (const [field, text] of Object.entries(change.pending)) {
            this.working.setPendingFieldText(field, text);
            pendingFields[field] = text;
          }
          acknowledged = true;
        }
        if (change.conflicts.length) {
          const result = await this.working.markExternalWorkingConflicts(
            change.owner,
            change.conflicts,
            revision,
          );
          if (!result.accepted) throw new Error(result.error);
          blocked = true;
          acknowledged = true;
          affectedOwners.add(change.owner);
        }
        if (revision !== undefined) revision = this.working.workingRevision();
        if ((await workingSourceRevision(root, artifact)) !== expected)
          throw new Error('Agent edited the working file again during admission.');
        if (!change.conflicts.length) {
          if (change.pendingObserved)
            this.workingSourcePublisher.adoptExternalPending(path, change.pendingObserved);
          if (change.sourceChanged || change.text)
            this.workingSourcePublisher.adoptExternal(path, change.observed);
        }
      } catch (error) {
        blocked = true;
        warnings.push({
          code: 'native.working_source.conflict',
          severity: 'warning',
          path: `/${change.sourcePath}`,
          message: `Working file not fully admitted; external evidence retained: ${String(error)}`,
        });
      }
    }
    if (acknowledged) {
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Offline working-source recovery was superseded.');
      // This is the only promotion boundary: native acknowledgment is durable
      // before any new working-file publication can run.
      await this.checkpoints.write(root, projectId, this.working.dirtyCheckpoint());
      if (!blocked) {
        const latest = this.working.snapshot();
        if (latest)
          this.workingSourcePublisher.schedule(
            root,
            projectId,
            latest,
            this.working.dirtyCheckpoint(),
          );
      }
    }
    return {
      warnings,
      blocked,
      changed: acknowledged,
      affectedOwners: [...affectedOwners],
      textOwners: [...textOwners],
      pendingFields,
    };
  }

  /** Live counterpart of cold-open import. Called inside the renderer's native
   * command queue, so it cannot publish a stale UI revision while typing. */
  async importLiveWorkingSources(
    projectSessionId: string,
    expectedRevision: number,
  ): Promise<{
    result: NativeAuthoringPatchResult;
    warnings: { sourcePath: string; message: string }[];
    textSources: Record<string, { text: string; diskRevision: string }>;
    pendingFields: Record<string, string | null>;
  }> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Working-source import requires the current native Project.');
    const generation = this.generation;
    const snapshot = this.working.snapshot();
    if (!snapshot || snapshot.workingRevision !== expectedRevision)
      throw new Error('Stale working-source import revision; retry after current editor edit.');
    await this.checkpointWrites;
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Working-source import was superseded.');
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    if (!this.projectIdentity) throw new Error('Working-source import lacks Project identity.');
    const imported = await this.importOfflineWorkingSources(
      root,
      this.projectIdentity,
      projectSessionId,
      generation,
      this.working.dirtyCheckpoint(),
      expectedRevision,
    );
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Working-source import completed for a superseded Project.');
    const latest = this.working.snapshot();
    if (!latest) throw new Error('Native Project snapshot disappeared during import.');
    return {
      result: {
        accepted: true,
        error: '',
        snapshot: latest,
        dirtyOwnerPaths: this.working.dirtyOwnerPaths?.(),
        affectedRecords: imported.affectedOwners,
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
      },
      warnings: imported.warnings.map(({ path, message }) => ({
        sourcePath: path.slice(1),
        message,
      })),
      textSources: Object.fromEntries(
        Object.entries(this.working.dirtyCheckpoint().textSources)
          .filter(([owner]) => imported.textOwners.includes(owner))
          .map(([owner, source]) => [
            owner,
            {
              text: source.text,
              diskRevision: source.diskRevision,
            },
          ]),
      ),
      pendingFields: imported.pendingFields,
    };
  }

  recoveredContentProject(): AuthoringProject | null {
    return this.recoveredProject;
  }

  recoveredTextSources(): NativeDirtyCheckpoint['textSources'] {
    return this.recoveredProject ? this.working.dirtyCheckpoint().textSources : {};
  }

  recoveredInvalidDrafts(): NativeRecoveredInvalidDrafts {
    if (!this.recoveredProject) return {};
    return Object.fromEntries(
      Object.entries(this.working.snapshot()?.recordSnapshots ?? {}).flatMap(([owner, record]) =>
        record.dirty &&
        !record.valid &&
        record.normalized === null &&
        record.normalizedBaseline != null
          ? [[owner, structuredClone(record.editableDraft ?? record.source)]]
          : [],
      ),
    );
  }

  recoveredConflicts(): Record<string, { paths: string[]; revision: string }> {
    if (!this.recoveredProject) return {};
    const snapshot = this.working.snapshot();
    const sources = [
      ...(snapshot ? [['project', snapshot] as const] : []),
      ...Object.entries(snapshot?.recordSnapshots ?? {}),
    ];
    return Object.fromEntries(
      sources.flatMap(([owner, source]) =>
        source.conflictingPaths?.length
          ? [[owner, { paths: [...source.conflictingPaths], revision: source.diskSourceRevision }]]
          : [],
      ),
    );
  }

  recoveryError(): string | null {
    return this.recoveryFailure;
  }

  /** Revoke authority immediately, but keep the native worker until any
   * already-started publication settles. Teardown owners must await
   * waitForPublicationDrain() before removing/reusing Project files. */
  close(): void {
    const validationDrain = this.validationWorker?.close();
    this.validationWorker = null;
    this.retainedValidationDiagnostics = null;
    this.validationSequence++;
    this.validationSourceOwners.clear();
    this.validationSourceFailures.clear();
    this.notifyValidationSourceWaiters();
    const drainPublication = this.workingSourcePublisher.cancel();
    this.assetStaging?.close();
    this.assetStaging = null;
    this.modelTextureClaims.clear();
    this.generation++;
    this.activeId = null;
    this.projectIdentity = null;
    this.recoveredProject = null;
    this.recoveryFailure = null;
    this.publicationDrain = Promise.all([
      this.publicationDrain,
      drainPublication,
      validationDrain,
    ]).then(() => {
      this.bridge.close();
    });
  }

  waitForPublicationDrain(): Promise<void> {
    return this.publicationDrain;
  }

  /** Open only through native Project authority and recover against the native
   * identity. No TypeScript workspace or caller-supplied Project is required. */
  async admitFromNative(projectSessionId: string): Promise<{
    revision: number;
    dirtyOwnerPaths?: import('../../shared/native-dirty-owner-paths').NativeDirtyOwnerPaths;
    savedProject: AuthoringProject;
    sourceRevisions: Record<string, string>;
    diagnostics: {
      code: string;
      severity: 'error' | 'warning' | 'info';
      path: string;
      message: string;
    }[];
  }> {
    return this.admitInternal(projectSessionId);
  }

  /** Differential certification only: reject a native/legacy Project mismatch. */
  async admit(projectSessionId: string, saved: AuthoringProject): Promise<number> {
    return (await this.admitInternal(projectSessionId, saved)).revision;
  }

  private async admitInternal(
    projectSessionId: string,
    legacySaved?: AuthoringProject,
  ): ReturnType<NativeEditorSessionController['admitFromNative']> {
    // There is no arbitrary renderer-selected worker root. The trusted main
    // Project session is rechecked before and after asynchronous admission.
    this.authority.requireActiveProjectRoot(projectSessionId);
    this.close();
    await this.waitForPublicationDrain();
    const generation = this.generation;
    try {
      await this.checkpointWrites;
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Native Project admission was superseded.');
      const root = this.authority.requireActiveProjectRoot(projectSessionId);
      await this.working.open(projectSessionId);
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Native Project admission was superseded.');
      let prepared = await this.working.prepareCompleteWorking('', true);
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Native Project admission was superseded.');
      if (!prepared.accepted)
        throw new Error(`Native Project admission rejected: ${prepared.error}`);
      let native = projectFromNativeCompletePreparation(prepared);
      if (
        legacySaved &&
        canonicalProjectPersistenceContentJson(native) !==
          canonicalProjectPersistenceContentJson(legacySaved)
      )
        throw new Error('Native Project admission differs from the saved editor Workspace.');
      const recovery = await this.checkpoints.readResult(root, native.project.id);
      const { checkpoint } = recovery;
      if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
        throw new Error('Native Project admission was superseded during recovery lookup.');
      let finalRevision = prepared.workingRevision;
      let recoveryDiagnostics: typeof prepared.diagnostics | null = null;
      let workingImportWarnings: {
        code: string;
        severity: 'warning';
        path: string;
        message: string;
      }[] = [];
      let workingImportBlocked = false;
      if (
        checkpoint &&
        (checkpoint.batches.length ||
          Object.keys(checkpoint.textSources).length ||
          Object.keys(checkpoint.conflicts).length ||
          Object.keys(checkpoint.pendingFields).length)
      ) {
        try {
          await this.working.restoreDirtyCheckpoint(projectSessionId, checkpoint);
          if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
            throw new Error('Native Project recovery was superseded.');
          const recovered = await this.working.prepareCompleteWorking('', true);
          if (!recovered.accepted)
            throw new Error(
              `Native Project recovery cannot prepare dirty content: ${recovered.error}`,
            );
          this.recoveredProject = projectFromNativeCompletePreparation(recovered);
          recoveryDiagnostics = recovered.diagnostics;
          finalRevision = recovered.workingRevision;
          if (recovery.warning) recovery.warning += ' Native replay restored the retained entries.';
        } catch (error) {
          if (
            (!recovery.warning && !recovery.archiveRejected) ||
            generation !== this.generation ||
            !this.authority.isCurrent(projectSessionId)
          )
            throw error;
          // Re-admit the saved baseline before detaching any rejected journal.
          // A worker or disk failure must not destroy recoverable edits.
          await this.working.open(projectSessionId);
          const fresh = await this.working.prepareCompleteWorking('', true);
          if (generation !== this.generation || !this.authority.isCurrent(projectSessionId))
            throw new Error('Native Project recovery was superseded.');
          if (!fresh.accepted)
            throw new Error(`Native saved Project could not be reopened: ${fresh.error}`);
          const freshProject = projectFromNativeCompletePreparation(fresh);
          if (freshProject.project.id !== native.project.id)
            throw new Error('Project identity changed during recovery.');
          if (!recovery.warning) {
            const archive = await recovery.archiveRejected!();
            recovery.warning = `The recovery checkpoint could not be replayed. The original recovery is preserved at ${archive}.`;
          }
          await this.checkpoints.write(root, native.project.id, {
            batches: [],
            textSources: {},
            conflicts: {},
            pendingFields: {},
          });
          prepared = fresh;
          native = freshProject;
          finalRevision = fresh.workingRevision;
          this.recoveredProject = null;
          recovery.warning += ` Native replay rejected the retained entries (${error instanceof Error ? error.message : String(error)}); none were restored. The saved Project opened without them.`;
        }
      }
      const imported = await this.importOfflineWorkingSources(
        root,
        native.project.id,
        projectSessionId,
        generation,
        recovery.warning ? null : checkpoint,
      );
      workingImportWarnings = imported.warnings;
      workingImportBlocked = imported.blocked;
      if (imported.changed || imported.warnings.length) {
        const refreshed = await this.working.prepareCompleteWorking('', true);
        if (!refreshed.accepted)
          throw new Error(
            `Offline working-source recovery cannot prepare Project: ${refreshed.error}`,
          );
        finalRevision = refreshed.workingRevision;
        // Warning-only inspection retains evidence without restoring content.
        // Refresh an existing recovered projection or an acknowledged import,
        // but do not present the saved Project as recovered on a warning alone.
        if (imported.changed || this.recoveredProject)
          this.recoveredProject = projectFromNativeCompletePreparation(refreshed);
        recoveryDiagnostics = refreshed.diagnostics;
      }
      this.projectIdentity = native.project.id;
      this.assetStaging = new NativeAssetStagingService(root, this.sourceRevisionFor());
      this.activeId = projectSessionId;
      // Older acknowledged checkpoints may predate working-file publication.
      // Reopen schedules only the dirty native owners; the publisher must CAS
      // against any agent-owned bytes already changed while the editor was closed.
      const recoveredSnapshot = this.working.snapshot();
      const retained = this.working.dirtyCheckpoint();
      if (
        !workingImportBlocked &&
        recoveredSnapshot &&
        Array.isArray(recoveredSnapshot.dirtyPatches) &&
        (retained.batches.length ||
          Object.keys(retained.textSources).length ||
          Object.keys(retained.pendingFields).length ||
          Object.keys(retained.conflicts).length)
      )
        this.workingSourcePublisher.schedule(root, native.project.id, recoveredSnapshot, retained);
      return {
        revision: finalRevision,
        dirtyOwnerPaths: this.working.dirtyOwnerPaths?.(),
        savedProject: native,
        sourceRevisions: { ...prepared.sourceRevisions },
        diagnostics: [
          ...(recoveryDiagnostics ?? prepared.diagnostics),
          ...workingImportWarnings,
          ...(recovery.warning
            ? [
                {
                  code: 'native.recovery.quarantined',
                  severity: 'warning' as const,
                  path: '/recovery',
                  message: recovery.warning,
                },
              ]
            : []),
        ],
      };
    } catch (error) {
      if (generation === this.generation) {
        this.close();
        await this.waitForPublicationDrain();
      }
      throw error;
    }
  }

  /** An admitted native Project is the only mutable authority in certification mode. */
  isAdmitted(projectSessionId: string): boolean {
    return this.activeId === projectSessionId && this.authority.isCurrent(projectSessionId);
  }

  currentRevision(projectSessionId: string): number {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const revision = this.working.workingRevision();
    if (revision === undefined) throw new Error('Native Project working revision is unavailable.');
    return revision;
  }

  private async modelAssetFileFingerprint(
    projectRoot: string,
    record: AuthoringProject['assets'][string],
  ): Promise<string | null> {
    const data = parseAssetData(record.data);
    if (!data || data.kind !== 'model') return null;
    const paths = [data.source.path, ...(data.modelDependencies ?? [])];
    const stats: string[] = [];
    for (const relativePath of paths) {
      try {
        const resolved = path.resolve(projectRoot, relativePath);
        const info = await lstat(resolved, { bigint: true });
        if (!info.isFile()) return null;
        stats.push(
          `${relativePath}:${info.dev}:${info.ino}:${info.size}:${info.mtimeNs}:${info.ctimeNs}`,
        );
      } catch {
        return null;
      }
    }
    return `${JSON.stringify(record)}|${stats.join('|')}`;
  }

  async inspectModelAsset(projectSessionId: string, expectedRevision: number, assetId: string) {
    const generation = this.generation;
    if (this.currentRevision(projectSessionId) !== expectedRevision)
      throw new Error('Stale Model Asset inspection revision.');
    const projectRoot = this.authority.requireActiveProjectRoot(projectSessionId);
    const snapshotRecord = this.working.snapshot()?.recordSnapshots?.[`assets/${assetId}`];
    const record =
      snapshotRecord?.valid && snapshotRecord.normalized
        ? (snapshotRecord.normalized as AuthoringProject['assets'][string])
        : (await this.currentWorkingProject(projectSessionId)).assets[assetId];
    if (!record || parseAssetData(record.data)?.kind !== 'model')
      throw new Error('Model Asset does not exist.');
    const cacheId = `${projectSessionId}:${assetId}`;
    const fingerprint = await this.modelAssetFileFingerprint(projectRoot, record);
    if (fingerprint !== null) {
      const cached = this.modelInspectionCache.get(cacheId);
      if (cached && cached.key === fingerprint) return cached.result;
    }
    const result = modelAssetInspectionSchema.parse(
      await invokeNovelTeaNativeOperation('inspect-model-asset', { projectRoot, record }),
    );
    if (
      generation !== this.generation ||
      this.currentRevision(projectSessionId) !== expectedRevision
    )
      throw new Error('Model Asset inspection was superseded.');
    if (fingerprint !== null && result.ok) {
      this.modelInspectionCache.set(cacheId, { key: fingerprint, result });
    }
    return result;
  }

  async planModelStageImport(
    projectSessionId: string,
    expectedRevision: number,
    request: ModelStageImportRequest,
  ) {
    const generation = this.generation;
    if (this.currentRevision(projectSessionId) !== expectedRevision)
      throw new Error('Stale Model Stage import revision.');
    const projectRoot = this.authority.requireActiveProjectRoot(projectSessionId);
    const project = await this.currentWorkingProject(projectSessionId);
    const record = project.assets[request.assetId];
    if (!record || parseAssetData(record.data)?.kind !== 'model')
      throw new Error('Model Asset does not exist.');
    if (project.stages[request.stageId]) throw new Error('Stage already exists.');
    const result = modelStageImportPlanSchema.parse(
      await invokeNovelTeaNativeOperation('plan-model-stage-import', {
        projectRoot,
        record,
        request,
        resolution: project.settings.display.referenceResolution,
      }),
    );
    if (
      generation !== this.generation ||
      this.currentRevision(projectSessionId) !== expectedRevision
    )
      throw new Error('Model Stage import plan was superseded.');
    return result;
  }

  async extractModelTexture(
    projectSessionId: string,
    expectedRevision: number,
    request: ModelTextureExtractionRequest,
  ): Promise<ImportedAssetMetadata> {
    const generation = this.generation;
    const assertCurrent = () => {
      if (
        generation !== this.generation ||
        this.currentRevision(projectSessionId) !== expectedRevision
      )
        throw new Error('Model texture extraction was superseded.');
    };
    assertCurrent();
    const projectRoot = this.authority.requireActiveProjectRoot(projectSessionId);
    const project = await this.currentWorkingProject(projectSessionId);
    const record = project.assets[request.assetId];
    if (!record || parseAssetData(record.data)?.kind !== 'model')
      throw new Error('Model Asset does not exist.');
    const temporary = await mkdtemp(path.join(os.tmpdir(), 'noveltea-model-texture-'));
    try {
      const output = path.join(temporary, 'image');
      const result = z
        .object({
          mimeType: z.enum(['image/png', 'image/jpeg']),
          byteSize: z.number().int().positive(),
        })
        .parse(
          await invokeNovelTeaNativeOperation('extract-model-texture', {
            projectRoot,
            record,
            output,
            sourceRevision: request.sourceRevision,
            material: request.material,
          }),
        );
      const bytes = await readFile(output);
      if (bytes.length !== result.byteSize)
        throw new Error('Extracted Model texture size changed.');
      const metadata = await sharp(bytes, { failOn: 'error' }).metadata();
      if (!metadata.width || !metadata.height || metadata.width > 65535 || metadata.height > 65535)
        throw new Error('Extracted Model texture dimensions are invalid.');
      const extension = result.mimeType === 'image/png' ? '.png' : '.jpg';
      const stem = `${request.assetId}-texture-${request.material + 1}`;
      const folder = assetFolderForKind('image');
      const reserved = new Set(
        Object.values(project.assets).map((item) => parseAssetData(item.data)?.source.path),
      );
      let originalName = stem + extension;
      let projectRelativePath = `${folder}/${originalName}`;
      for (let suffix = 2; ; suffix++) {
        const exists = await lstat(path.join(projectRoot, projectRelativePath)).then(
          () => true,
          (error: NodeJS.ErrnoException) => {
            if (error.code !== 'ENOENT') throw error;
            return false;
          },
        );
        if (
          !exists &&
          !reserved.has(projectRelativePath) &&
          !this.assetStaging?.hasAll([projectRelativePath])
        )
          break;
        originalName = `${stem}-${suffix}${extension}`;
        projectRelativePath = `${folder}/${originalName}`;
      }
      assertCurrent();
      await this.stageAsset(projectSessionId, projectRelativePath, bytes);
      try {
        assertCurrent();
      } catch (error) {
        if (generation === this.generation && this.assetStaging?.hasAll([projectRelativePath]))
          await this.discardStagedAssets(projectSessionId, [projectRelativePath]);
        throw error;
      }
      this.modelTextureClaims.add(projectRelativePath);
      return {
        kind: 'image',
        originalPath: record.data.source.path,
        originalName,
        projectRelativePath,
        extension,
        mimeType: result.mimeType,
        byteSize: bytes.length,
        contentHash: `sha256:${createHash('sha256').update(bytes).digest('hex')}`,
        importedAt: new Date().toISOString(),
        imageMetadata: {
          width: metadata.width,
          height: metadata.height,
          hasAlpha: metadata.hasAlpha,
          orientation: (metadata.orientation ?? 1) as 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8,
        },
      };
    } finally {
      await rm(temporary, { recursive: true, force: true });
    }
  }

  async discardModelTextureExtraction(projectSessionId: string, projectRelativePath: string) {
    if (!this.isAdmitted(projectSessionId)) return;
    if (
      this.modelTextureClaims.delete(projectRelativePath) &&
      this.assetStaging?.hasAll([projectRelativePath])
    )
      await this.discardStagedAssets(projectSessionId, [projectRelativePath]);
  }

  async stageAsset(projectSessionId: string, path: string, bytes: Uint8Array): Promise<void> {
    if (!this.isAdmitted(projectSessionId) || !this.assetStaging)
      throw new Error('Native Project Asset import requires an admitted Project session.');
    const generation = this.generation;
    await this.assetStaging.stage(path, bytes);
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Project Asset import was superseded.');
  }

  async discardStagedAssets(projectSessionId: string, paths: string[]): Promise<void> {
    if (!this.isAdmitted(projectSessionId) || !this.assetStaging)
      throw new Error('Native Asset staging cleanup requires an admitted Project session.');
    await this.assetStaging.discard(paths);
  }

  async publishAttachments(
    projectSessionId: string,
    files: ReadonlyArray<{ path: string; bytes: Uint8Array }>,
  ): Promise<void> {
    if (!files.every((file) => file.path.startsWith('support/') || file.path.startsWith('assets/')))
      throw new Error('Native supporting files must be placed under support/ or assets/.');
    const staged: string[] = [];
    try {
      for (const file of files) {
        await this.stageAsset(projectSessionId, file.path, file.bytes);
        staged.push(file.path);
      }
      const saved = await this.saveUnit(
        projectSessionId,
        this.currentRevision(projectSessionId),
        [],
        {
          structuralPathsByOwner: {},
          assetTransition: { kind: 'publish', projectRelativePaths: staged },
        },
      );
      if (!saved.accepted)
        throw new Error(saved.error || 'Native supporting file publication failed.');
    } catch (error) {
      if (staged.length && this.assetStaging?.hasAll(staged))
        await this.assetStaging.discard(staged);
      throw error;
    }
  }

  async transitionAssetFiles(
    projectSessionId: string,
    transition: Exclude<
      NonNullable<
        import('../../shared/editor-tooling').ProjectWorkspaceCommitOptions['assetTransition']
      >,
      { kind: 'publish' }
    >,
  ) {
    const result = await this.saveUnit(
      projectSessionId,
      this.currentRevision(projectSessionId),
      [],
      {
        structuralPathsByOwner: {},
        assetTransition: transition,
      },
    );
    if (!result.accepted) throw new Error(result.error || 'Native Asset file transition rejected.');
    return result;
  }

  async trashOrDiscardAssetFiles(projectSessionId: string, paths: string[]) {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project Asset cleanup requires an admitted session.');
    if (this.assetStaging?.hasAll(paths)) {
      await this.assetStaging.discard(paths);
      return { ok: true, success: true, diagnostics: [], moved: [] };
    }
    const result = await this.transitionAssetFiles(projectSessionId, {
      kind: 'trash',
      projectRelativePaths: paths,
    });
    return { ok: true, success: true, diagnostics: [], moved: result.assetTrashMoves ?? [] };
  }

  async organizeUntrackedAsset(
    projectSessionId: string,
    fromPath: string,
    toPath: string,
  ): Promise<void> {
    if (
      !fromPath.startsWith('assets/') ||
      !(toPath.startsWith('assets/') || toPath.startsWith('support/'))
    )
      throw new Error('Native Asset organization has invalid Project-relative paths.');
    const result = await this.saveUnit(
      projectSessionId,
      this.currentRevision(projectSessionId),
      [],
      {
        structuralPathsByOwner: {},
        assetTransition: { kind: 'move', moves: [{ fromPath, toPath }] },
      },
    );
    if (!result.accepted) throw new Error(result.error || 'Native Asset organization rejected.');
  }

  /** File bytes and affected semantic owners share one native crash-journal commit.
   * Planning only reads bytes. No legacy workspace writer is invoked. */
  async mutateProjectSources(request: ProjectSourceStructuralRequest) {
    const { projectSessionId } = request;
    const generation = this.generation;
    const revision = this.currentRevision(projectSessionId);
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    const prepared = await this.working.prepareCompleteWorking();
    if (!prepared.accepted || !prepared.completeProject)
      throw new Error(prepared.error || 'Native source transaction cannot prepare Project.');
    if (generation !== this.generation || revision !== this.currentRevision(projectSessionId))
      throw new Error('Native source transaction was superseded.');
    const pendingText = Object.keys(this.working.dirtyCheckpoint().textSources);
    const operation = request.operation;
    const relocating =
      operation.kind === 'move'
        ? operation.fromPath
        : operation.kind === 'delete'
          ? operation.path
          : operation.kind === 'material-shader-copy' &&
              operation.sourceIdentity.startsWith('project:/')
            ? operation.sourceIdentity.slice('project:/'.length)
            : null;
    if (
      relocating &&
      pendingText.some((source) => source === relocating || source.startsWith(`${relocating}/`))
    )
      throw new Error('Save or discard staged source text before relocating this source.');
    const previous = projectFromNativeCompletePreparation(prepared);
    const plan = await planNativeProjectSourceTransaction(
      root,
      previous,
      request.operation,
      request.expectedRevisions ?? {},
      prepared.sourceRevisions,
      this.sourceRevisionFor(),
    );
    if (!plan.response.success) return plan.response;
    if (generation !== this.generation || revision !== this.currentRevision(projectSessionId))
      throw new Error('Native source transaction was superseded.');
    if (
      plan.transition?.kind === 'source-files' &&
      plan.transition.files.some((file) => pendingText.includes(file.path))
    )
      throw new Error('Save or discard staged source text before changing its physical file.');
    if (plan.emptyDirectory) {
      const { from, to, kind } = plan.emptyDirectory;
      const moved = await this.working.mutateSourceDirectory(revision, kind, from, to);
      if (!moved.accepted)
        throw new Error(moved.error || 'Native source folder transaction failed.');
      if (generation !== this.generation || !this.isAdmitted(projectSessionId))
        throw new Error('Native source folder operation was superseded.');
      await this.persistAcknowledged(projectSessionId, generation);
      return {
        ...plan.response,
        nativeWorkingRevision: this.currentRevision(projectSessionId),
        nativeDirtyOwnerPaths: this.working.dirtyOwnerPaths?.(),
      };
    }
    if (!plan.transition) throw new Error('Native source transaction has no physical targets.');
    let patched = false;
    try {
      if (plan.patches.length) {
        const result = await this.applyRevisionedPatches(projectSessionId, revision, plan.patches);
        if (!result.accepted) throw new Error(result.error || 'Native source references rejected.');
        patched = true;
      }
      const saved = await this.working.saveOwners(Object.keys(plan.savePaths).sort(), {
        expectedRevision: this.currentRevision(projectSessionId),
        pathsByOwner: plan.savePaths,
        assetTransition: plan.transition,
      });
      if (!saved.accepted) throw new Error(saved.error || 'Native file transaction failed.');
      // The files and references have committed together; never roll them
      // back because a now-empty directory cannot be pruned. Directory
      // removal itself is still native-session revisioned and checks emptiness.
      patched = false;
      for (const folder of plan.cleanupDirectories ?? []) {
        try {
          const cleaned = await this.working.mutateSourceDirectory(
            this.currentRevision(projectSessionId),
            'delete',
            folder,
          );
          if (!cleaned.accepted)
            throw new Error(cleaned.error || 'Native source folder cleanup rejected.');
        } catch (error) {
          console.warn('Retained source folder after native file transaction:', folder, error);
          break;
        }
      }
      if (generation !== this.generation || !this.isAdmitted(projectSessionId))
        throw new Error('Native Project changed after source transaction.');
      await this.persistAcknowledged(projectSessionId, generation);
      return {
        ...plan.response,
        nativeWorkingRevision: this.currentRevision(projectSessionId),
        nativeDirtyOwnerPaths: this.working.dirtyOwnerPaths?.(),
      };
    } catch (error) {
      if (patched && generation === this.generation && this.isAdmitted(projectSessionId)) {
        try {
          const latest = await this.working.prepareCompleteWorking();
          if (latest.accepted && latest.completeProject) {
            const rollback = diffJsonDocuments(
              projectFromNativeCompletePreparation(latest) as unknown as JsonValue,
              previous as unknown as JsonValue,
            );
            if (rollback.length) {
              const restored = await this.applyRevisionedPatches(
                projectSessionId,
                this.currentRevision(projectSessionId),
                rollback,
              );
              if (!restored.accepted) throw new Error(restored.error);
            }
          }
        } catch (rollbackError) {
          this.recoveryFailure =
            'Native source transaction failed and working reference rollback requires recovery: ' +
            String(rollbackError);
        }
      }
      throw error;
    }
  }

  async sourceUsages(projectSessionId: string, sourcePath: string) {
    if (
      !/^(?:scripts|shaders)\/(?:[A-Za-z0-9_.-]+\/)*[A-Za-z0-9_.-]+$/u.test(sourcePath) ||
      sourcePath.split('/').some((part) => part === '.' || part === '..')
    )
      throw new Error('Project source usages require a contained scripts/ or shaders/ path.');
    const native = await this.currentWorkingProject(projectSessionId);
    const scriptSourcePaths = Object.fromEntries(
      Object.entries(native.scripts).flatMap(([id, record]) =>
        record.data.source.kind === 'project-file' ? [[id, record.data.source.path]] : [],
      ),
    );
    return {
      usages: await projectSourceUsages(
        this.authority.requireActiveProjectRoot(projectSessionId),
        { project: native, scriptSourcePaths },
        sourcePath,
      ),
    };
  }

  /** Preparatory native query seam for the #521 renderer migration. Caller
   * identity and latest working revision must still match after worker I/O. */
  async semanticGraph(
    projectSessionId: string,
    expectedRevision: number,
    knownGraphGeneration?: undefined,
  ): Promise<import('./native-authoring-worker-contract').NativeSemanticGraph>;
  async semanticGraph(
    projectSessionId: string,
    expectedRevision: number,
    knownGraphGeneration?: number,
  ): Promise<import('./native-authoring-worker-contract').NativeSemanticGraphReply>;
  async semanticGraph(
    projectSessionId: string,
    expectedRevision: number,
    knownGraphGeneration?: number,
  ) {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project graph requires the active admitted session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Project graph query revision.');
    const graph = await this.working.semanticGraph(knownGraphGeneration);
    if (
      generation !== this.generation ||
      !this.isAdmitted(projectSessionId) ||
      graph.projectSessionId !== projectSessionId ||
      graph.workingRevision !== expectedRevision ||
      this.working.workingRevision() !== expectedRevision
    )
      throw new Error('Native Project graph completed for a superseded session or revision.');
    return graph;
  }

  async speechText(projectSessionId: string, assetId: string, key: SpeechTrackKey) {
    if (!this.isAdmitted(projectSessionId) || !this.working.speechText)
      throw new Error('Speech text requires the active admitted session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    const reply = await this.working.speechText(assetId, key);
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Speech text completed for a superseded session.');
    return reply;
  }

  /** The first mutation boundary for native-backed renderer commands. It is
   * only callable from a trusted, separately gated main IPC handler, never
   * the legacy TypeScript Save path. Native is the sole mutation authority. */
  async applyRevisionedPatches(
    projectSessionId: string,
    expectedRevision: number,
    patches: readonly JsonPatchOperation[],
    layoutCopySources?: Record<string, string>,
  ) {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    const workerStarted = performance.now();
    const result = layoutCopySources
      ? await this.working.applyRevisionedPatches(expectedRevision, patches, layoutCopySources)
      : await this.working.applyRevisionedPatches(expectedRevision, patches);
    profileProjectEdit('worker-roundtrip-and-main-merge', workerStarted);
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Project mutation completed for a superseded session.');
    if (result.accepted) {
      if (this.working.workingRevision() !== expectedRevision) this.validationWorker?.supersede();
      await this.persistAcknowledged(projectSessionId, generation);
    }
    return result;
  }

  async saveUnit(
    projectSessionId: string,
    expectedRevision: number,
    saveUnitIds: string | readonly string[],
    options: {
      keepMine?: boolean;
      comments?: 'keep' | 'remove' | 'cancel' | 'perEdit';
      textPaths?: string[];
      textContents?: Record<string, string>;
      structuralPathsByOwner?: Record<string, string[]>;
      assetTransition?: import('../../shared/editor-tooling').ProjectWorkspaceCommitOptions['assetTransition'];
      saveMode?: 'journaled' | 'explicit-single-file';
    },
  ): Promise<NativeAuthoringPatchResult> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Project Save revision.');
    if (options.assetTransition?.kind === 'publish' && !this.assetStaging)
      throw new Error('Native Asset staging authority is unavailable.');
    const assetTransition =
      options.assetTransition?.kind === 'publish'
        ? this.assetStaging!.publication(options.assetTransition.projectRelativePaths)
        : options.assetTransition;
    const result = options.structuralPathsByOwner
      ? await this.working.saveOwners(Object.keys(options.structuralPathsByOwner).sort(), {
          pathsByOwner: options.structuralPathsByOwner,
          comments: options.comments,
          keepMine: options.keepMine,
          expectedRevision,
          assetTransition,
        })
      : await this.working.saveUnits(
          typeof saveUnitIds === 'string' ? [saveUnitIds] : saveUnitIds,
          options,
          expectedRevision,
        );
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Project Save completed for a superseded session.');
    if (result.accepted) {
      if (options.assetTransition?.kind === 'publish') {
        this.assetStaging?.committed(options.assetTransition.projectRelativePaths);
        for (const path of options.assetTransition.projectRelativePaths)
          this.modelTextureClaims.delete(path);
      }
      await this.persistAcknowledged(projectSessionId, generation);
    }
    if (
      options.structuralPathsByOwner &&
      !result.accepted &&
      result.error.includes('Deleting commented records requires explicit Remove Comments approval')
    ) {
      const root = this.authority.requireActiveProjectRoot(projectSessionId);
      const canonicalRoot = await realpath(root);
      const impacts = [] as Array<{ file: string; path: string; comment: string; kind: 'deleted' }>;
      for (const [owner, fields] of Object.entries(options.structuralPathsByOwner)) {
        const match = /^([a-z]+)\/([a-z][a-z0-9-]*)$/u.exec(owner);
        // Speech Sidecars are JSON, so they have no comments to lose.
        if (!match || match[1] === 'speech' || !fields.includes('/')) continue;
        const relative =
          match[1] === 'layouts'
            ? `records/layouts/${match[2]}/layout.yaml`
            : `records/${match[1]}/${match[2]}.yaml`;
        const canonical = await realpath(path.join(root, relative));
        const inside = path.relative(canonicalRoot, canonical);
        if (
          !inside ||
          inside === '..' ||
          inside.startsWith(`..${path.sep}`) ||
          path.isAbsolute(inside)
        )
          throw new Error('Native structural comment source escaped the active Project.');
        const file = await open(canonical, constants.O_RDONLY | constants.O_NOFOLLOW);
        let source: string;
        try {
          source = await file.readFile('utf8');
        } finally {
          await file.close();
        }
        for (const impact of yamlCommentImpacts(source)) {
          if (impact.kind !== 'deleted') continue;
          impacts.push({
            file: relative,
            path: impact.path,
            comment: impact.comment,
            kind: 'deleted',
          });
        }
      }
      return { ...result, commentImpacts: impacts.slice(0, 256) };
    }
    return result.accepted
      ? { ...result, dirtyOwnerPaths: this.working.dirtyOwnerPaths?.() }
      : result;
  }

  /** Stage in native working memory and journal the exact source bytes through
   * the same physical Save authority. A rejected Save retains the overlay for
   * retry/reconciliation rather than falling back to the legacy source writer. */
  async saveText(
    projectSessionId: string,
    expectedRevision: number,
    path: string,
    diskRevision: string,
    text: string,
    keepMine = false,
  ): Promise<NativeAuthoringPatchResult> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native text source Save revision.');
    const staged = await this.working.stageTextSource(
      path,
      text,
      diskRevision,
      ...(keepMine ? ([true] as const) : ([] as const)),
    );
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native text source stage was superseded by another Project.');
    if (!staged.accepted) return staged;
    await this.persistAcknowledged(projectSessionId, generation);
    const saved = await this.working.saveTextSources(staged.snapshot.workingRevision, [path]);
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native text source Save was superseded by another Project.');
    if (saved.accepted) await this.persistAcknowledged(projectSessionId, generation);
    return { ...saved, dirtyOwnerPaths: this.working.dirtyOwnerPaths?.() };
  }

  async stageText(
    projectSessionId: string,
    expectedRevision: number,
    path: string,
    diskRevision: string,
    text: string,
  ): Promise<NativeAuthoringPatchResult> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native text source stage revision.');
    const staged = await this.working.stageTextSource(path, text, diskRevision);
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native text source stage completed for a superseded Project.');
    if (staged.accepted) {
      if (this.working.workingRevision() !== expectedRevision) this.validationWorker?.supersede();
      await this.persistAcknowledged(projectSessionId, generation);
    }
    return staged.accepted
      ? { ...staged, dirtyOwnerPaths: this.working.dirtyOwnerPaths?.() }
      : staged;
  }

  /** Reconcile one native source owner; never trust renderer-supplied disk values. */
  async reconcile(
    projectSessionId: string,
    expectedRevision: number,
    owner: string,
  ): Promise<NativeAuthoringPatchResult> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Project reconciliation revision.');
    const observed = this.validationSourceOwners.get(owner);
    const acknowledge = (error?: string) => {
      if (observed !== undefined && this.validationSourceOwners.get(owner) === observed) {
        this.validationSourceOwners.delete(owner);
        if (error) this.validationSourceFailures.set(owner, error);
        else this.validationSourceFailures.delete(owner);
        this.notifyValidationSourceWaiters();
      } else if (observed === undefined && !error) this.validationSourceFailures.delete(owner);
    };
    try {
      const result = await this.working.reconcile(owner, expectedRevision);
      if (generation !== this.generation || !this.isAdmitted(projectSessionId))
        throw new Error('Native reconciliation completed for a superseded Project.');
      if (result.accepted) {
        if (this.working.workingRevision() !== expectedRevision) this.validationWorker?.supersede();
        await this.persistAcknowledged(projectSessionId, generation);
      }
      acknowledge(result.accepted ? undefined : result.error);
      return result.accepted
        ? { ...result, dirtyOwnerPaths: this.working.dirtyOwnerPaths?.() }
        : result;
    } catch (error) {
      acknowledge(error instanceof Error ? error.message : String(error));
      throw error;
    }
  }

  /** Adopt only conflicting native logical paths, preserving other dirty
   * fields in the selected Save unit after exact disk revision verification. */
  async useDiskUnit(
    projectSessionId: string,
    expectedRevision: number,
    saveUnitId: string,
    discardAll = false,
  ): Promise<NativeAuthoringPatchResult> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Use Disk revision.');
    const result = await this.working.useDiskUnit(saveUnitId, { conflictsOnly: !discardAll });
    if (generation !== this.generation || !this.isAdmitted(projectSessionId))
      throw new Error('Native Use Disk completed for a superseded Project.');
    if (result.accepted) await this.persistAcknowledged(projectSessionId, generation);
    return result.accepted
      ? { ...result, dirtyOwnerPaths: this.working.dirtyOwnerPaths?.() }
      : result;
  }

  async validate(
    projectSessionId: string,
    expectedRevision: number,
    fullStages = false,
    projectionRevision = expectedRevision,
    publish?: (result: NativeProjectValidationResponse) => void,
    includePrediction = false,
  ): Promise<NativeProjectValidationResponse> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native validation working revision.');
    const prior = this.validationFlight;
    if (
      prior?.promise &&
      prior.sessionId === projectSessionId &&
      prior.generation === this.generation &&
      prior.workingRevision === expectedRevision &&
      prior.projectionRevision === projectionRevision &&
      prior.physicalSequence === this.validationPhysicalSequence &&
      prior.includePrediction === includePrediction
    ) {
      if (fullStages) {
        prior.immediate = true;
        this.validationWorker?.prioritizePending();
      }
      prior.publish ??= publish;
      return prior.promise;
    }
    const flight: NonNullable<NativeEditorSessionController['validationFlight']> = {
      sessionId: projectSessionId,
      generation: this.generation,
      workingRevision: expectedRevision,
      projectionRevision,
      physicalSequence: this.validationPhysicalSequence,
      includePrediction,
      immediate: fullStages,
      publish,
    };
    this.validationFlight = flight;
    flight.promise = this.validateGeneration(flight).finally(() => {
      if (this.validationFlight === flight) this.validationFlight = null;
    });
    return flight.promise;
  }

  private async validateGeneration(
    flight: NonNullable<NativeEditorSessionController['validationFlight']>,
  ): Promise<NativeProjectValidationResponse> {
    const { sessionId: projectSessionId, includePrediction } = flight;
    let { workingRevision: expectedRevision, projectionRevision } = flight;
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native validation working revision.');
    const sequence = ++this.validationSequence;
    this.notifyValidationSourceWaiters();
    this.validationWorker?.supersedeValidation();
    let projectionId: string | null = null;
    let semanticValid = false;
    let entrypointConfigured = false;
    let prediction: NativeProjectValidationResponse['prediction'] = null;
    const current = () =>
      generation === this.generation &&
      this.isAdmitted(projectSessionId) &&
      this.working.workingRevision() === expectedRevision &&
      sequence === this.validationSequence;
    const result = (
      validationStatus: NativeValidationStatus,
      entries: WorkingValidationDiagnostic[],
      retained?: NonNullable<NativeEditorSessionController['retainedValidationDiagnostics']>,
    ): NativeProjectValidationResponse => {
      const diagnostics =
        retained?.diagnostics ??
        classifyProjectValidationDiagnostics(
          entries
            .filter((entry) => entry.code !== 'AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE')
            .map((entry) => ({
              ...entry,
              ...(entry.sourcePath?.startsWith('project:/')
                ? { sourcePath: entry.sourcePath.slice('project:/'.length) }
                : {}),
            })),
          { producer: 'authoring' },
        );
      const success =
        validationStatus === 'complete' &&
        semanticValid &&
        !diagnostics.some((diagnostic) => diagnostic.severity === 'error');
      const response = {
        ok: validationStatus !== 'failed' && validationStatus !== 'superseded',
        success,
        semanticValid,
        compiledEligible: semanticValid && entrypointConfigured,
        validationStatus,
        projectSessionId,
        workingRevision: expectedRevision,
        projectionRevision,
        projectionId,
        diagnostics,
        ...(validationStatus === 'complete'
          ? { diagnosticsId: retained?.id ?? String(++this.validationDiagnosticSequence) }
          : {}),
        ...(includePrediction && validationStatus === 'complete'
          ? { prediction: success ? prediction : null }
          : {}),
      };
      if (current() && validationStatus !== 'superseded') flight.publish?.(response);
      return response;
    };
    for (let attempt = 0; attempt < 2; attempt++) {
      try {
        const reconciledRevision = await this.reconcileValidationSources(
          projectSessionId,
          sequence,
          expectedRevision,
        );
        if (!current()) {
          if (
            !this.validationOptions.reconcileThroughRenderer &&
            reconciledRevision !== undefined &&
            reconciledRevision === this.working.workingRevision() &&
            generation === this.generation &&
            sequence === this.validationSequence &&
            this.isAdmitted(projectSessionId) &&
            projectionRevision === expectedRevision
          ) {
            // A standalone main caller has no renderer projection to rebase.
            // The newly acknowledged owner revision is its validation target.
            expectedRevision = reconciledRevision;
            projectionRevision = expectedRevision;
          } else return result('superseded', []);
        }
        const physicalSequence = this.validationPhysicalSequence;
        let reuse = this.retainedValidationDiagnostics;
        if (
          !reuse ||
          reuse.projection.workingRevision !== expectedRevision ||
          reuse.physicalSequence !== physicalSequence ||
          !this.working.locateWorkingDiagnostics
        ) {
          reuse = null;
        } else {
          // The retained projection is not authority on its own. Native
          // admission verifies the exact saved revisions and watcher epoch
          // before we reuse Stage 1 or avoid assembling a full projection.
          try {
            await this.working.locateWorkingDiagnostics(reuse.projection, []);
            await this.fenceValidationObservation(physicalSequence, true);
          } catch {
            // The native admission may have been revoked by another operation.
            // Fresh Stage 1 and projection admission remain the fallback.
            reuse = null;
            this.retainedValidationDiagnostics = null;
          }
          if (!current()) return result('superseded', []);
        }
        const validated = reuse
          ? {
              semanticValid: true,
              entrypointConfigured: reuse.projection.entrypointConfigured,
              workingRevision: expectedRevision,
              diagnostics: reuse.stage1,
            }
          : await this.working.validateWorking();
        if (!current() || validated.workingRevision !== expectedRevision)
          return result('superseded', []);
        semanticValid = validated.semanticValid;
        entrypointConfigured = validated.entrypointConfigured;
        if (!semanticValid) {
          if (
            validated.diagnostics.some((entry) =>
              ['source.revision', 'source.authority', 'source.conflict'].includes(entry.code),
            )
          )
            throw workingValidationSourceConflict(
              'Working validation sources changed during Stage 1.',
            );
          await this.fenceValidationObservation(physicalSequence, false);
          if (!current()) return result('superseded', []);
          const diagnostics = [...validated.diagnostics];
          if (!diagnostics.some((entry) => entry.severity === 'error'))
            diagnostics.push({
              code: 'editor.native-validation.rejected',
              severity: 'error',
              path: '/',
              message: 'Native working Project validation rejected the current revision.',
            });
          return result('skipped-stage1', diagnostics);
        }
        if (!this.working.workingValidationProjection || !this.working.locateWorkingDiagnostics)
          throw new Error('Native downstream validation tooling is unavailable.');
        await this.fenceValidationObservation(physicalSequence, true);
        if (!current()) return result('superseded', []);
        // Publish Stage 1 before the settle delay and before assembling the
        // potentially large detached projection. Obsolete pending jobs never
        // serialize a complete Project.
        result('pending', validated.diagnostics);
        this.validationWorker ??= new NativeWorkingValidationWorker(root, projectSessionId);
        const admission: { projection?: WorkingValidationProjection } = {};
        const downstream = await this.validationWorker
          .validate(
            async (baseProjectionId) => {
              if (!current()) return null;
              const projection = await this.working.workingValidationProjection!(baseProjectionId);
              if (!current() || projection.workingRevision !== expectedRevision) return null;
              if (projection.status === 'resync-required') return projection;
              if (
                projection.status !== 'ok' ||
                !projection.semanticValid ||
                projection.entrypointConfigured !== entrypointConfigured
              )
                throw workingValidationSourceConflict(
                  'Working validation sources changed during projection.',
                );
              await this.fenceValidationObservation(physicalSequence, true);
              if (!current()) return null;
              const { payload: _payload, ...metadata } = projection;
              projectionId = metadata.projectionId;
              admission.projection = metadata;
              // Expose the detached native projection identity before dispatch.
              result('pending', validated.diagnostics);
              return projection;
            },
            flight.immediate,
            includePrediction,
          )
          .catch(async (error: unknown) => {
            // The detached pipeline can reject a stale physical read before
            // returning findings. Ask the native owner to prove the generation:
            // only actual source drift permits a retry, not a crash or timeout.
            if (
              current() &&
              admission.projection &&
              workingValidationFailureCode(error) ===
                'editor.native-validation.source-generation-unproved'
            ) {
              await this.working.locateWorkingDiagnostics!(admission.projection, []);
              await this.fenceValidationObservation(physicalSequence, true);
            }
            throw error;
          });
        if (!current() || downstream.status === 'superseded') return result('superseded', []);
        // The detached process resolves its own potentially large diagnostic
        // batch. The mutable authoring owner only enriches Stage 1 and proves
        // the admitted source generation before publication.
        const newlyLocated = await this.working.locateWorkingDiagnostics(
          downstream.projection,
          reuse ? [] : validated.diagnostics,
        );
        const locatedStage1 = reuse?.stage1 ?? newlyLocated;
        await this.fenceValidationObservation(physicalSequence, true);
        if (!current()) return result('superseded', []);
        if (includePrediction)
          prediction = projectFlowPredictionIndexForTooling(
            flowPredictionIndexSchema.nullable().parse(downstream.ack.prediction),
          );
        const prior = this.retainedValidationDiagnostics;
        if (
          prior?.downstream === downstream.ack.diagnostics &&
          jsonValuesEqual(prior.stage1, locatedStage1)
        ) {
          this.retainedValidationDiagnostics = {
            ...prior,
            projection: downstream.projection,
            physicalSequence,
          };
          return result('complete', [], prior);
        }
        const complete = result('complete', [...locatedStage1, ...downstream.ack.diagnostics]);
        const retained = {
          projection: downstream.projection,
          physicalSequence,
          stage1: locatedStage1,
          downstream: downstream.ack.diagnostics,
          diagnostics: complete.diagnostics,
          id: complete.diagnosticsId!,
        };
        this.retainedValidationDiagnostics = retained;
        return complete;
      } catch (error) {
        if (!current()) return result('superseded', []);
        const message = error instanceof Error ? error.message : String(error);
        const code = workingValidationFailureCode(error);
        const drift = code === 'editor.native-validation.source-conflict';
        if (drift && attempt === 0) {
          this.retainedValidationDiagnostics = null;
          projectionId = null;
          semanticValid = false;
          entrypointConfigured = false;
          continue;
        }
        return result('failed', [
          {
            code:
              code === 'editor.native-validation.source-generation-unproved'
                ? 'editor.native-validation.failed'
                : code,
            severity: 'error',
            path: '/',
            message,
          },
        ]);
      }
    }
    throw new Error('Unreachable native validation retry state.');
  }

  /** Read-only Asset discovery and other editor file consumers use the same
   * native working generation as commands and source editing, even when a
   * different Save unit remains dirty. */
  async currentWorkingProject(projectSessionId: string): Promise<AuthoringProject> {
    return (await this.currentWorkingProjectWithRevisions(projectSessionId)).project;
  }

  async currentWorkingProjectWithRevisions(projectSessionId: string): Promise<{
    project: AuthoringProject;
    sourceRevisions: Readonly<Record<string, string>>;
  }> {
    const generation = this.generation;
    // Field commands can advance the working revision while a read-only
    // capability refresh awaits the native worker. Retry the latest same-session
    // snapshot rather than surfacing a transient error to Asset consumers.
    for (let attempt = 0; attempt < 3; attempt++) {
      const revision = this.currentRevision(projectSessionId);
      const prepared = await this.working.prepareCompleteWorking('', true);
      if (generation !== this.generation || !this.isAdmitted(projectSessionId))
        throw new Error('Native working Project changed during Asset discovery.');
      if (
        revision !== this.currentRevision(projectSessionId) ||
        prepared.workingRevision !== revision
      )
        continue;
      if (!prepared.accepted || !prepared.completeProject)
        throw new Error(prepared.error || 'Native working Project is unavailable.');
      return {
        project: projectFromNativeCompletePreparation(prepared),
        sourceRevisions: prepared.sourceRevisions ?? {},
      };
    }
    throw new Error('Native working Project changed repeatedly during Asset discovery.');
  }

  /** Main-owned, read-only evidence for Export page readiness. Never infer
   * source cleanliness from the renderer's normalized document or dirty tabs. */
  pendingExportOwners(projectSessionId: string, expectedRevision: number): string[] {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Export requires an admitted native Project.');
    if (expectedRevision !== this.currentRevision(projectSessionId))
      throw new Error('Stale native Project export revision.');
    const dirty = this.working.dirtyCheckpoint();
    return [
      ...new Set([
        ...dirty.batches.flatMap((batch) => Object.keys(batch.diskPreconditions)),
        ...Object.keys(dirty.textSources),
        ...Object.keys(dirty.conflicts),
        ...Object.keys(dirty.pendingFields).map(patchOwner),
      ]),
    ].sort();
  }

  /** A saved native CLI operation reads physical sources itself. Pin the
   * interactive session and its source observation without materializing a
   * complete Project in JavaScript or authorizing a dirty working generation. */
  async prepareCleanExportFence(projectSessionId: string, expectedRevision: number) {
    if (!this.working.observeValidationSources || !this.bridge.subscribe)
      throw new Error('Native export source observation is unavailable.');
    const generation = this.generation;
    const assertClean = () => {
      if (generation !== this.generation)
        throw new Error(
          'Native Project sources changed during export; retry with current sources.',
        );
      if (this.pendingExportOwners(projectSessionId, expectedRevision).length)
        throw new Error('Save or resolve all dirty Project and source files before exporting.');
      if (this.working.dirtyCheckpoint().batches.length)
        throw new Error('Save or resolve all dirty Project and source files before exporting.');
    };
    assertClean();
    await this.reconcileValidationSources(projectSessionId, undefined, expectedRevision);
    assertClean();
    const physicalSequence = this.validationPhysicalSequence;
    const assertPublicationCurrent = async () => {
      assertClean();
      await this.fenceValidationObservation(physicalSequence, true);
      assertClean();
    };
    await assertPublicationCurrent();
    return assertPublicationCurrent;
  }

  /** Non-publishing projection from the same retained native compilation as
   * validation and Play. Only the profile selector and compact summary travel. */
  async assessCleanExport(
    projectSessionId: string,
    expectedRevision: number,
    profileId: string | null,
  ): Promise<NativeExportAssessmentResult> {
    const assertCurrent = await this.prepareCleanExportFence(projectSessionId, expectedRevision);
    if (!this.working.workingValidationProjection || !this.working.locateWorkingDiagnostics)
      throw new Error('Native export assessment is unavailable.');
    const validated = await this.working.validateWorking();
    await assertCurrent();
    const finish = (
      status: 'prepared' | 'blocked',
      findings: Parameters<typeof classifyProjectValidationDiagnostics>[0],
      summary?: import('../../shared/working-validation-worker-contract').NativeExportSummary,
    ): NativeExportAssessmentResult => {
      const diagnostics = collectProjectValidationDiagnostics(
        classifyProjectValidationDiagnostics(findings, { producer: 'runtime-export' }),
      );
      const runtimeDiagnostics = diagnostics.filter((item) =>
        item.boundaries.includes('runtime-package'),
      );
      const runtimeBlockers = runtimeDiagnostics.filter((item) =>
        projectValidationBlocksBoundary(item, 'runtime-package'),
      );
      if (status === 'blocked' && runtimeBlockers.length === 0) {
        const blocker = classifyProjectValidationDiagnostics(
          [
            {
              code: 'native.export.assessment.blocked',
              severity: 'error',
              path: '/export',
              message: 'Native runtime export assessment did not admit this Project.',
            },
          ],
          { producer: 'runtime-export' },
        )[0];
        diagnostics.push(blocker);
        runtimeDiagnostics.push(blocker);
        runtimeBlockers.push(blocker);
      }
      return {
        status,
        assessment: {
          sourceFingerprint: '',
          ...summary,
          diagnostics,
          runtimeDiagnostics,
          runtimeBlockers,
        },
      };
    };
    if (!validated.semanticValid) return finish('blocked', validated.diagnostics);
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    this.validationWorker ??= new NativeWorkingValidationWorker(root, projectSessionId);
    const projectionFor = this.working.workingValidationProjection.bind(this.working);
    const outcome = await this.validationWorker.assessExport(
      async (base) => {
        await assertCurrent();
        const projection = await projectionFor(base);
        await assertCurrent();
        return projection.workingRevision === expectedRevision ? projection : null;
      },
      { profileId },
    );
    if (outcome.status !== 'complete') return { status: 'superseded' };
    const assessment = outcome.ack.exportAssessment;
    if (!assessment) throw new Error('Native export assessment response missing.');
    const stage1 = await this.working.locateWorkingDiagnostics(
      outcome.projection,
      validated.diagnostics,
    );
    await assertCurrent();
    return finish(
      assessment.status,
      [...stage1, ...outcome.ack.diagnostics, ...assessment.diagnostics],
      assessment.status === 'prepared' ? assessment.summary : undefined,
    );
  }

  /** Export uses admitted, *saved* native source, never a renderer document or
   * the TypeScript workspace reader. Check every admitted source against the
   * physical bytes at the start and publication boundary. */
  async prepareCleanExportAdmission(projectSessionId: string): Promise<NativeCleanExportAdmission> {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Export requires an admitted native Project.');
    const revision = this.currentRevision(projectSessionId);
    const dirty = this.working.dirtyCheckpoint();
    if (
      dirty.batches.length ||
      Object.keys(dirty.textSources).length ||
      Object.keys(dirty.pendingFields).length ||
      Object.keys(dirty.conflicts).length
    )
      throw new Error('Save or resolve all dirty Project and source files before exporting.');
    const prepared = await this.working.prepareCompleteWorking();
    if (
      !prepared.accepted ||
      !prepared.completeProject ||
      prepared.diagnostics.some((diagnostic) => diagnostic.severity === 'error')
    )
      throw new Error(prepared.error || 'Native Project export source is invalid.');
    if (!Array.isArray(prepared.referencedAssetIds))
      throw new Error('Native Project export admission omitted Runtime Asset references.');
    const nativeProject = projectFromNativeCompletePreparation(prepared);
    const assetHashes = nativeAssetContentHashes(nativeProject);
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    const canonicalRoot = await realpath(root);
    for (const [relative, revisionHash] of Object.entries(prepared.sourceRevisions)) {
      if (
        !relative ||
        path.isAbsolute(relative) ||
        relative.includes('\\') ||
        path.posix.normalize(relative) !== relative ||
        relative.split('/').includes('..')
      )
        throw new Error('Invalid native export source path.');
      const absolute = path.resolve(root, relative);
      const canonical = await realpath(absolute).catch((error: NodeJS.ErrnoException) => {
        if (revisionHash === 'absent' && error.code === 'ENOENT') return null;
        throw error;
      });
      if (revisionHash === 'absent') {
        if (canonical !== null)
          throw new Error(`Native export source unexpectedly exists: ${relative}`);
        continue;
      }
      if (
        !canonical ||
        path.relative(canonicalRoot, canonical) !== relative.split('/').join(path.sep)
      )
        throw new Error(`Native export source escaped its verified path: ${relative}`);
      const file = await open(canonical, constants.O_RDONLY | constants.O_NOFOLLOW);
      let bytes: Buffer;
      try {
        bytes = await file.readFile();
      } finally {
        await file.close();
      }
      verifyNativeSourceBytes(relative, revisionHash, bytes, assetHashes, this.sourceRevisionFor());
    }
    if (revision !== this.currentRevision(projectSessionId))
      throw new Error('Native Project changed during export preparation.');
    return {
      project: nativeProject,
      diagnostics: classifyProjectValidationDiagnostics(prepared.diagnostics, {
        producer: 'authoring',
      }),
      runtimeAssetReferences: prepared.referencedAssetIds,
      workingRevision: revision,
      sourceRevisions: prepared.sourceRevisions,
    };
  }

  async prepareCleanExport(projectSessionId: string): Promise<AuthoringProject> {
    return (await this.prepareCleanExportAdmission(projectSessionId)).project;
  }

  copyRecovery(projectSessionId: string) {
    if (!this.isAdmitted(projectSessionId) || !this.projectIdentity)
      throw new Error('Project Copy requires an admitted native Project.');
    return {
      projectId: this.projectIdentity,
      revision: this.currentRevision(projectSessionId),
      checkpoint: this.working.dirtyCheckpoint(),
    };
  }

  /** Save Copy As copies saved physical sources, not the unsaved working
   * projection. Dirty editor edits are deliberately allowed: the caller
   * carries only their local recovery metadata to the copy. */
  async verifySavedCopySources(projectSessionId: string): Promise<void> {
    const generation = this.generation;
    const revision = this.currentRevision(projectSessionId);
    const prepared = await this.working.prepareCompleteWorking('', true);
    if (!prepared.sourceRevisions || !Object.keys(prepared.sourceRevisions).length)
      throw new Error('Native saved source inventory is unavailable.');
    if (!prepared.accepted || !prepared.completeProject)
      throw new Error(prepared.error || 'Native saved Project could not be prepared.');
    const assetHashes = nativeAssetContentHashes(projectFromNativeCompletePreparation(prepared));
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    const canonicalRoot = await realpath(root);
    for (const [relative, revisionHash] of Object.entries(prepared.sourceRevisions)) {
      if (
        !relative ||
        path.isAbsolute(relative) ||
        relative.includes('\\') ||
        path.posix.normalize(relative) !== relative ||
        relative.split('/').some((part) => part === '..' || part === '.')
      )
        throw new Error('Invalid native source inventory path.');
      const absolute = path.join(root, relative);
      const resolved = await realpath(absolute).catch((error: NodeJS.ErrnoException) => {
        if (revisionHash === 'absent' && error.code === 'ENOENT') return null;
        throw error;
      });
      if (revisionHash === 'absent') {
        if (resolved !== null)
          throw new Error('Native saved source unexpectedly exists: ' + relative);
        continue;
      }
      if (
        !resolved ||
        path.relative(canonicalRoot, resolved) !== relative.split('/').join(path.sep)
      )
        throw new Error('Native saved source escapes its admitted identity: ' + relative);
      const file = await open(resolved, constants.O_RDONLY | constants.O_NOFOLLOW);
      try {
        verifyNativeSourceBytes(
          relative,
          revisionHash,
          await file.readFile(),
          assetHashes,
          this.sourceRevisionFor(),
        );
      } finally {
        await file.close();
      }
    }
    if (generation !== this.generation || revision !== this.currentRevision(projectSessionId))
      throw new Error('Native Project changed during saved-source copy verification.');
  }

  /** Admit focused documents from the exact working Project, without
   * compiling or copying an entire runtime package. */
  async prepareFocusedWorking(
    projectSessionId: string,
    expectedRevision: number,
    request: NativeFocusedWorkingRequest,
    shaderVariant: ShaderVariant,
    previewServer: Pick<EnginePreviewServer, 'captureFocusedGeneration' | 'registerFocusedAssets'>,
    demandVideo: import('./native-focused-preview-preparation').DemandFocusedVideo,
    settleVideos?: import('./native-focused-preview-preparation').SettleFocusedVideos,
  ): Promise<PreparedFocusedWorking> {
    if (!this.isAdmitted(projectSessionId) || this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native focused working preparation revision.');
    const generation = this.generation;
    const projectRoot = this.authority.requireActiveProjectRoot(projectSessionId);
    return prepareNativeFocusedWorking({
      projectSessionId,
      expectedWorkingRevision: expectedRevision,
      projectRoot,
      request,
      shaderVariant,
      previewServer,
      demandVideo,
      settleVideos,
      captureSnapshot: () => this.working.prepareFocusedWorking(expectedRevision, request),
      isSupersededByEdit: () =>
        generation === this.generation &&
        this.isAdmitted(projectSessionId) &&
        (this.working.workingRevision() ?? -1) > expectedRevision,
      isCurrent: () =>
        generation === this.generation &&
        this.isAdmitted(projectSessionId) &&
        this.working.workingRevision() === expectedRevision,
    });
  }

  /** Demand a lease from the retained native working generation. Only the
   * admitted delta and source fences cross the authoring owner boundary. */
  async prepareRuntime(
    projectSessionId: string,
    expectedRevision: number,
    shaderVariant: ShaderVariant,
    previewLocale: string | null = null,
    videoQuality?: 'editor' | 'export',
    profileId?: string | null,
    deferUnreadyVideos = false,
  ): Promise<
    | {
        status: 'prepared';
        lease: WorkingRuntimeArtifactLease;
        release: () => Promise<boolean>;
        assertPublicationCurrent: () => Promise<void>;
      }
    | { status: 'blocked'; diagnostics: NativeProjectValidationResponse['diagnostics'] }
  > {
    const result = await this.requestRetainedWorking(projectSessionId, expectedRevision, {
      runtime: {
        shaderVariant,
        previewLocale,
        ...(videoQuality !== undefined ? { videoQuality } : {}),
        ...(profileId !== undefined ? { profileId } : {}),
        ...(deferUnreadyVideos ? { deferUnreadyVideos: true } : {}),
      },
    });
    if (result.status === 'blocked') return result;
    const artifact = result.ack.runtimeArtifact;
    if (!artifact) throw new Error('Native runtime preparation did not return an artifact result.');
    if (artifact.status === 'blocked') {
      const severityRank = (severity: 'error' | 'warning' | 'info') =>
        severity === 'error' ? 0 : severity === 'warning' ? 1 : 2;
      const diagnostics = classifyProjectValidationDiagnostics(
        [...artifact.diagnostics, ...result.diagnostics],
        { producer: 'runtime-export' },
      ).sort((left, right) => severityRank(left.severity) - severityRank(right.severity));
      return { status: 'blocked', diagnostics };
    }
    return {
      status: 'prepared',
      lease: artifact,
      release: result.release,
      assertPublicationCurrent: result.assertPublicationCurrent,
    };
  }

  private async requestRetainedWorking(
    projectSessionId: string,
    expectedRevision: number,
    operation: { runtime: WorkingRuntimePreparation } | { test: WorkingTestOperation },
  ): Promise<
    | {
        status: 'complete';
        ack: WorkingValidationAck;
        testResponse?: WorkingTestResponse;
        diagnostics: WorkingValidationDiagnostic[];
        release: () => Promise<boolean>;
        assertPublicationCurrent: () => Promise<void>;
      }
    | { status: 'blocked'; diagnostics: NativeProjectValidationResponse['diagnostics'] }
  > {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    const generation = this.generation;
    const root = this.authority.requireActiveProjectRoot(projectSessionId);
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native runtime preparation revision.');
    const current = () =>
      generation === this.generation &&
      this.isAdmitted(projectSessionId) &&
      this.working.workingRevision() === expectedRevision;
    const assertCurrent = () => {
      if (!current())
        throw new Error('Native runtime preparation was superseded by another edit or Project.');
    };
    const blocked = (diagnostics: Parameters<typeof classifyProjectValidationDiagnostics>[0]) => {
      const severityRank = (severity: 'error' | 'warning' | 'info') =>
        severity === 'error' ? 0 : severity === 'warning' ? 1 : 2;
      return {
        status: 'blocked' as const,
        diagnostics: classifyProjectValidationDiagnostics(diagnostics, {
          producer: 'runtime-export',
        }).sort((left, right) => severityRank(left.severity) - severityRank(right.severity)),
      };
    };
    if (!this.working.workingValidationProjection || !this.working.locateWorkingDiagnostics)
      throw new Error('Native downstream runtime preparation is unavailable.');
    const locate = this.working.locateWorkingDiagnostics.bind(this.working);
    const projectionFor = this.working.workingValidationProjection.bind(this.working);
    // Use the same reconciliation and physical fence as explicit Validate.
    await this.reconcileValidationSources(projectSessionId, undefined, expectedRevision);
    assertCurrent();
    const physicalSequence = this.validationPhysicalSequence;
    const validated = await this.working.validateWorking();
    assertCurrent();
    await this.fenceValidationObservation(physicalSequence, validated.semanticValid);
    assertCurrent();
    if (!validated.semanticValid) return blocked(validated.diagnostics);
    if (!validated.entrypointConfigured)
      return blocked([
        {
          code: 'runtime-package.entrypoint.required',
          severity: 'error',
          path: '/entrypoint',
          message: 'Choose a gameplay entrypoint before running or packaging the project.',
        },
      ]);
    this.validationWorker ??= new NativeWorkingValidationWorker(root, projectSessionId);
    const worker = this.validationWorker;
    const prepareProjection = async (base: string | null) => {
      if (!current()) return null;
      const projection = await projectionFor(base);
      if (!current() || projection.workingRevision !== expectedRevision) return null;
      if (projection.status === 'resync-required') return projection;
      if (
        projection.status !== 'ok' ||
        !projection.semanticValid ||
        !projection.entrypointConfigured
      )
        throw workingValidationSourceConflict('Working runtime sources changed during projection.');
      await this.fenceValidationObservation(physicalSequence, true);
      return current() ? projection : null;
    };
    const downstream = await ('runtime' in operation
      ? worker.prepareRuntime(prepareProjection, operation.runtime)
      : operation.test.execute
        ? worker.requestTest(prepareProjection, operation.test, (progress) => {
            if (!current() || physicalSequence !== this.validationPhysicalSequence) return;
            this.validationOptions.publishTestProgress?.({
              projectSessionId,
              workingRevision: expectedRevision,
              requestedTestId: operation.test.testId,
              testId: progress.testId,
              completed: progress.completed,
              total: progress.total,
            });
          })
        : worker.requestTest(prepareProjection, operation.test));
    if (downstream.status !== 'complete')
      throw new Error('Native runtime preparation was superseded.');
    const artifact = downstream.ack.runtimeArtifact;
    const release = () =>
      artifact?.status === 'prepared'
        ? worker.releaseRuntimeArtifact(artifact.leaseId)
        : Promise.resolve(false);
    try {
      assertCurrent();
      const stage1 = await locate(downstream.projection, validated.diagnostics);
      await this.fenceValidationObservation(physicalSequence, true);
      assertCurrent();
      const assertPublicationCurrent = async () => {
        assertCurrent();
        await this.fenceValidationObservation(physicalSequence, true);
        assertCurrent();
      };
      return {
        status: 'complete',
        ack: downstream.ack,
        testResponse: downstream.testResponse,
        diagnostics: stage1,
        release,
        assertPublicationCurrent,
      };
    } catch (error) {
      await release();
      throw error;
    }
  }

  async testReadiness(
    projectSessionId: string,
    expectedRevision: number,
    testId: string,
  ): Promise<import('../../shared/project-schema/test-run-readiness').TestRunReadiness> {
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Test readiness revision.');
    const result = await this.requestTestOperation(projectSessionId, expectedRevision, {
      testId,
      execute: false,
    });
    if (result.status === 'blocked')
      return {
        runnable: false,
        reason: 'not-runnable-project-compilation-failed',
        diagnostics: result.diagnostics,
      };
    if (result.status !== 'ready')
      throw new Error('Native Test readiness returned an execution result.');
    return { runnable: true, reason: 'runnable', diagnostics: [] };
  }

  async runTest(
    projectSessionId: string,
    expectedRevision: number,
    testId: string,
  ): Promise<PlaybackReportResponse> {
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Test execution revision.');
    return this.executeTestOperation(projectSessionId, expectedRevision, testId);
  }

  async runSuite(
    projectSessionId: string,
    expectedRevision: number,
  ): Promise<PlaybackReportResponse> {
    if (this.working.workingRevision() !== expectedRevision)
      throw new Error('Stale native Test-suite execution revision.');
    return this.executeTestOperation(projectSessionId, expectedRevision, null);
  }

  private async requestTestOperation(
    projectSessionId: string,
    expectedRevision: number,
    test: WorkingTestOperation,
  ) {
    if (!this.isAdmitted(projectSessionId))
      throw new Error('Native Project is not admitted for this editor session.');
    // Join only concurrent requests for the same admitted generation, source
    // observation and operation. A completed execution is never cached.
    const key = JSON.stringify([
      projectSessionId,
      this.generation,
      expectedRevision,
      this.validationPhysicalSequence,
      test.testId,
      test.execute,
    ]);
    const active = this.testFlights.get(key);
    if (active) return active;
    const flight = this.performTestOperation(projectSessionId, expectedRevision, test);
    this.testFlights.set(key, flight);
    try {
      return await flight;
    } finally {
      if (this.testFlights.get(key) === flight) this.testFlights.delete(key);
    }
  }

  private async performTestOperation(
    projectSessionId: string,
    expectedRevision: number,
    test: WorkingTestOperation,
  ) {
    const result = await this.requestRetainedWorking(projectSessionId, expectedRevision, {
      test,
    });
    if (result.status === 'blocked') return result;
    const testResult = result.ack.testResult;
    if (!testResult) throw new Error('Native Test operation did not return a result.');
    // The worker has already released its private lease. Fence again after
    // all native execution and release work, including source reconciliation.
    await result.assertPublicationCurrent();
    if (testResult.status === 'executed') {
      if (!result.testResponse) throw new Error('Native Test operation did not return a report.');
      return { status: 'executed' as const, response: result.testResponse };
    }
    return testResult;
  }

  private async executeTestOperation(
    projectSessionId: string,
    expectedRevision: number,
    testId: string | null,
  ): Promise<PlaybackReportResponse> {
    const result = await this.requestTestOperation(projectSessionId, expectedRevision, {
      testId,
      execute: true,
    });
    if (result.status === 'blocked')
      return { ok: false, success: false, diagnostics: result.diagnostics };
    if (result.status !== 'executed')
      throw new Error('Native Test execution returned a readiness result.');
    return result.response;
  }

  dispose(): void {
    this.close();
    this.unsubscribeFailure();
    this.unsubscribeSourceObservation?.();
  }

  /** Fully retire the Project before the caller deletes or reuses its source tree.
   * Synchronous dispose() revokes authority immediately but cannot wait for
   * an in-flight working-source publication or native worker termination. */
  async waitForShutdown(): Promise<void> {
    await this.waitForPublicationDrain();
    // A resolved publication drain only means that the worker was asked to
    // close. The worker can still write .noveltea/cache while terminating;
    // callers deleting/reusing the Project must wait for its actual exit.
    await this.bridge.closeAndWait?.();
  }

  async disposeAndWait(): Promise<void> {
    this.dispose();
    await this.waitForShutdown();
  }
}
