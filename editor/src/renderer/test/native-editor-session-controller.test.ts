import { describe, expect, it, vi } from 'vite-plus/test';
import path from 'node:path';
import { createHash } from 'node:crypto';
import { writeFileSync } from 'node:fs';
import {
  cp as copyDirectory,
  readFile,
  readdir,
  mkdir,
  mkdtemp,
  rm,
  writeFile,
} from 'node:fs/promises';
import { tmpdir } from 'node:os';
import {
  authoringProjectSchema,
  createAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import type {
  NativeAuthoringPreparation,
  NativeAuthoringWorkingValidation,
} from '../../main/services/native-authoring-worker-contract';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';
import { NativeWorkingValidationWorker } from '../../main/services/native-working-validation-worker';
import { WorkingValidationError } from '../../main/services/working-validation-error';
import type {
  AdmittedWorkingValidationOffer,
  WorkingValidationProjection,
} from '../../shared/working-validation-worker-contract';
import { projectFromNativeCompletePreparation } from '../../main/services/native-authoring-runtime-preparation';
import { openNativeEditorProject } from '../../main/services/native-editor-project-open';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeDirtyCheckpointStore } from '../../main/services/native-dirty-checkpoint-store';
import { createNativeEditorProject } from '../../main/services/native-editor-project-create';
import {
  NativeAuthoringWorkingProject,
  type NativeDirtyCheckpoint,
} from '../../main/services/native-authoring-working-project';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import {
  nativeProjectPatchArgumentsSchema,
  nativeProjectSaveUnitArgumentsSchema,
  nativeProjectSaveTextArgumentsSchema,
  nativeProjectReconcileArgumentsSchema,
  nativeProjectUseDiskUnitArgumentsSchema,
  nativeProjectValidateArgumentsSchema,
} from '../../main/editor-ipc-trust-boundary';
import { toJsonValue } from '../project/json-value';
import { applyJsonPatch } from '../project/json-patch';
import { createInitialCommandBusState, executeCommand } from '../commands/command-bus';
import { assertNativeProjection, confirmNativeCommand } from '../commands/native-command-execution';
import {
  adoptNativeRecoveredProject,
  reconstructEditorProject,
} from '../workbench/project-editor-state';

async function cp(source: string, destination: string, options: { recursive: true }) {
  await copyDirectory(source, destination, {
    ...options,
    filter: (candidate) => !candidate.split(path.sep).includes('.noveltea'),
  });
}

function fixture(projectRoot = '/trusted/project') {
  // Native admission always returns the Speech Sidecar container, even when it is empty.
  const saved = {
    ...createAuthoringProject({ id: 'native-open', name: 'Open Project' }),
    speech: {},
  };
  let active = 'one';
  let fail: ((error: Error) => void) | undefined;
  const authority = {
    requireActiveProjectRoot(id: string) {
      if (active !== id) throw new Error('Project session is stale or unknown.');
      return projectRoot;
    },
    isCurrent(id: string) {
      return active === id;
    },
  };
  const close = vi.fn();
  const closeAndWait = vi.fn(async () => {});
  const bridge = {
    close,
    closeAndWait,
    // The fixture supplies a deterministic XXH3-shaped oracle; real native
    // bridging is exercised by the integration cases later in this file.
    sourceRevision(bytes: Uint8Array) {
      return `xxh3-128:${createHash('sha256').update(bytes).digest('hex').slice(0, 32)}`;
    },
    onFailure(callback: (error: Error) => void) {
      fail = callback;
      return () => {
        fail = undefined;
      };
    },
  };
  const preparation: NativeAuthoringPreparation = {
    accepted: true,
    error: '',
    workingRevision: 0,
    project: saved,
    recordOverrides: {},
    completeProject: saved,
    sourceRevisions: {},
    textOverlays: {},
    shaderOverlays: {},
    diagnostics: [],
    referencedAssetIds: [],
  };
  const open = vi.fn(async () => ({}));
  const prepareCompleteWorking = vi.fn(async () => preparation);
  const validateWorking = vi.fn(
    async (): Promise<NativeAuthoringWorkingValidation> => ({
      valid: true,
      semanticValid: true,
      entrypointConfigured: true,
      workingRevision: 0,
      diagnostics: [],
    }),
  );
  const workingValidationProjection = vi.fn(
    async (baseProjectionId: string | null): Promise<AdmittedWorkingValidationOffer> => ({
      status: 'ok',
      baseProjectionId,
      workingRevision: 0,
      projectionId: 'test-projection',
      semanticValid: true,
      entrypointConfigured: true,
      sourceWatchEpoch: 1,
      payload: new TextEncoder().encode('{"replacements":{},"removals":[]}'),
    }),
  );
  const locateWorkingDiagnostics = vi.fn(
    async (
      _projection: WorkingValidationProjection,
      diagnostics: NativeAuthoringWorkingValidation['diagnostics'],
    ) => diagnostics,
  );
  const applyRevisionedPatches = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 1 },
  }));
  const snapshot = vi.fn(() => ({ workingRevision: 0 }));
  const saveUnits = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 0 },
    affectedRecords: ['project'],
  }));
  const saveOwners = vi.fn(async () => ({
    accepted: false,
    error: 'Deleting commented records requires explicit Remove Comments approval.',
    snapshot: { workingRevision: 0 },
    affectedRecords: [],
  }));
  const stageTextSource = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 1 },
  }));
  const saveTextSources = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 2 },
    textSourceDiskRevisions: {
      'scripts/game.lua': 'xxh3-128:' + 'a'.repeat(32),
    },
  }));
  const reconcile = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 1 },
    affectedRecords: ['rooms/hall'],
  }));
  const useDiskUnit = vi.fn(async () => ({
    accepted: true,
    error: '',
    snapshot: { workingRevision: 2 },
    affectedRecords: ['rooms/hall'],
  }));
  const dirtyCheckpoint = vi.fn(() => ({
    batches: [],
    textSources: {},
    conflicts: {},
    pendingFields: {},
  }));
  const restoreDirtyCheckpoint = vi.fn(async () => ({ workingRevision: 0 }));
  const reopenAndReplay = vi.fn(async () => ({ workingRevision: 0 }));
  const working = {
    open,
    prepareCompleteWorking,
    validateWorking,
    workingValidationProjection,
    locateWorkingDiagnostics,
    applyRevisionedPatches,
    snapshot,
    workingRevision: () => snapshot()?.workingRevision,
    recoverySnapshot: snapshot,
    saveUnits,
    saveOwners,
    stageTextSource,
    saveTextSources,
    reconcile,
    useDiskUnit,
    dirtyCheckpoint,
    restoreDirtyCheckpoint,
    reopenAndReplay,
  };
  const checkpoints = {
    readResult: vi.fn(
      async (): Promise<{
        checkpoint: NativeDirtyCheckpoint | null;
        warning?: string;
        archiveRejected?: () => Promise<string>;
      }> => ({
        checkpoint: null,
      }),
    ),
    write: vi.fn(async () => {}),
  };
  const controller = new NativeEditorSessionController(
    authority,
    bridge,
    working as unknown as ConstructorParameters<typeof NativeEditorSessionController>[2],
    checkpoints,
  );
  return {
    saved,
    close,
    closeAndWait,
    open,
    preparation,
    prepareCompleteWorking,
    validateWorking,
    workingValidationProjection,
    locateWorkingDiagnostics,
    applyRevisionedPatches,
    saveUnits,
    saveOwners,
    reconcile,
    useDiskUnit,
    dirtyCheckpoint,
    restoreDirtyCheckpoint,
    reopenAndReplay,
    checkpoints,
    stageTextSource,
    saveTextSources,
    snapshot,
    controller,
    setActive(id: string) {
      active = id;
    },
    fail(error: Error) {
      fail?.(error);
    },
  };
}

/** Exercise the shipped native candidate admission/promotion boundary, not
 * the retired TypeScript Project Workspace activation shortcut. */
async function admitNativeSession(
  sessions: ActiveProjectSessionService,
  controller: NativeEditorSessionController,
  root: string,
) {
  const generation = sessions.beginProjectActivation();
  const id = await sessions.stageNativeProjectFile(path.join(root, 'project.yaml'), generation);
  const admitted = await controller.admitFromNative(id);
  await sessions.acceptNativeProject(id, admitted.savedProject);
  sessions.commitStagedNativeProject(id, generation);
  return { id, admitted };
}

describe('native admission at the editor main Project lifecycle', () => {
  it('waits for native worker termination before completing asynchronous disposal', async () => {
    const test = fixture();
    let finishWorker!: () => void;
    const workerStopped = new Promise<void>((resolve) => {
      finishWorker = resolve;
    });
    test.closeAndWait.mockImplementationOnce(() => workerStopped);
    let finished = false;
    const dispose = test.controller.disposeAndWait().then(() => {
      finished = true;
    });
    await vi.waitFor(() => expect(test.closeAndWait).toHaveBeenCalledTimes(1));
    expect(test.close).toHaveBeenCalledTimes(1);
    expect(finished).toBe(false);
    finishWorker();
    await dispose;
    expect(finished).toBe(true);
  });

  it('retries a working Asset discovery read when another edit advances the same native session', async () => {
    const test = fixture();
    await test.controller.admitFromNative('one');
    let revision = 0;
    test.snapshot.mockImplementation(() => ({ workingRevision: revision }));
    test.prepareCompleteWorking
      .mockImplementationOnce(async () => {
        revision = 1;
        return { ...test.preparation, workingRevision: 0 };
      })
      .mockImplementationOnce(async () => ({ ...test.preparation, workingRevision: 1 }));

    expect(await test.controller.currentWorkingProject('one')).toEqual(test.saved);
    expect(test.prepareCompleteWorking).toHaveBeenCalledTimes(3); // admission + two reads
    test.controller.dispose();
  });

  it('never retries Asset discovery into a different active Project session', async () => {
    const test = fixture();
    await test.controller.admitFromNative('one');
    test.prepareCompleteWorking.mockImplementationOnce(async () => {
      test.setActive('two');
      return test.preparation;
    });
    await expect(test.controller.currentWorkingProject('one')).rejects.toThrow(
      'Native working Project changed during Asset discovery.',
    );
    expect(test.prepareCompleteWorking).toHaveBeenCalledTimes(2);
    test.controller.dispose();
  });

  it('opens without a TypeScript saved Workspace and reads recovery using native identity', async () => {
    const root = '/trusted/native-only';
    const test = fixture(root);
    const result = await test.controller.admitFromNative('one');
    expect(result).toEqual({
      revision: 0,
      savedProject: test.saved,
      sourceRevisions: {},
      diagnostics: [],
    });
    expect(test.open).toHaveBeenCalledExactlyOnceWith('one');
    expect(test.checkpoints.readResult).toHaveBeenCalledExactlyOnceWith(root, 'native-open');
    expect(test.controller.isAdmitted('one')).toBe(true);
    test.controller.dispose();
  });

  it('refuses an unsafe filesystem recovery lookup instead of ignoring it', async () => {
    const test = fixture();
    test.checkpoints.readResult.mockRejectedValueOnce(new Error('Unsafe recovery path'));
    await expect(test.controller.admitFromNative('one')).rejects.toThrow('Unsafe recovery path');
    expect(test.controller.isAdmitted('one')).toBe(false);
    expect(test.close).toHaveBeenCalled();
    test.controller.dispose();
  });

  it('admits saved native content if independently retained partial entries fail native replay', async () => {
    const test = fixture();
    const checkpoint: NativeDirtyCheckpoint = {
      batches: [
        {
          patches: [{ operation: 'replace', path: '/project/name', value: 'unverified' }],
          diskPreconditions: { project: `xxh3-128:${'a'.repeat(32)}` },
        },
      ],
      textSources: {},
      conflicts: {},
      pendingFields: {},
    };
    test.checkpoints.readResult.mockResolvedValueOnce({
      checkpoint,
      warning: 'Recovery Checkpoint was partially damaged; original preserved at /archive.',
    });
    test.restoreDirtyCheckpoint.mockRejectedValueOnce(
      new Error('Native physical revision conflict'),
    );
    const result = await test.controller.admitFromNative('one');
    expect(result.revision).toBe(0);
    expect(result.diagnostics).toEqual(
      expect.arrayContaining([
        expect.objectContaining({
          code: 'native.recovery.quarantined',
          severity: 'warning',
          message: expect.stringContaining('none were restored'),
        }),
      ]),
    );
    expect(test.checkpoints.write).toHaveBeenCalledWith('/trusted/project', 'native-open', {
      batches: [],
      textSources: {},
      conflicts: {},
      pendingFields: {},
    });
    expect(test.open).toHaveBeenCalledTimes(2);
    expect(test.controller.isAdmitted('one')).toBe(true);
    test.controller.dispose();
  });

  it('preserves a structurally valid but rejected checkpoint and opens a fresh saved baseline', async () => {
    const test = fixture();
    const archiveRejected = vi.fn(
      async () => '/trusted/project/.noveltea/editor/native-dirty-state.json.quarantine-test',
    );
    const checkpoint: NativeDirtyCheckpoint = {
      batches: [
        {
          patches: [{ operation: 'replace', path: '/project/name', value: 'Unreplayable' }],
          diskPreconditions: { project: `xxh3-128:${'a'.repeat(32)}` },
        },
      ],
      textSources: {},
      conflicts: {},
      pendingFields: {},
    };
    test.checkpoints.readResult.mockResolvedValueOnce({ checkpoint, archiveRejected });
    test.restoreDirtyCheckpoint.mockRejectedValueOnce(new Error('Replay rejected'));
    test.prepareCompleteWorking.mockResolvedValueOnce(test.preparation).mockResolvedValueOnce({
      ...test.preparation,
      workingRevision: 7,
    });
    try {
      const result = await test.controller.admitFromNative('one');
      expect(result.revision).toBe(7);
      expect(result.savedProject).toEqual(test.saved);
      expect(archiveRejected).toHaveBeenCalledOnce();
      expect(result.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'native.recovery.quarantined',
            severity: 'warning',
            message: expect.stringContaining('quarantine-test'),
          }),
        ]),
      );
      expect(test.controller.isAdmitted('one')).toBe(true);
      expect(test.controller.recoveredContentProject()).toBeNull();
    } finally {
      test.controller.dispose();
    }
  });

  it('identifies native dirty owners for Export readiness without permitting an unsafe export', async () => {
    const test = fixture();
    try {
      await test.controller.admit('one', test.saved);
      test.dirtyCheckpoint.mockReturnValue({
        batches: [
          {
            patches: [
              {
                operation: 'replace',
                path: '/rooms/inventory-workbench/data/interactables',
                value: [],
              },
            ],
            diskPreconditions: { 'rooms/inventory-workbench': 'xxh3-128:' + 'a'.repeat(32) },
          },
        ],
        textSources: {
          'records/layouts/title/layout.lua': { text: 'test', diskRevision: 'absent' },
        },
        conflicts: { 'rooms/inventory-workbench': ['/data/interactables'] },
        pendingFields: { '/rooms/inventory-workbench/data/displayName': 'work in progress' },
      } as unknown as ReturnType<typeof test.dirtyCheckpoint>);
      expect(test.controller.pendingExportOwners('one', 0)).toEqual([
        'records/layouts/title/layout.lua',
        'rooms/inventory-workbench',
      ]);
      expect(() => test.controller.pendingExportOwners('one', 1)).toThrow(/Stale/);
      await expect(test.controller.prepareCleanExportAdmission('one')).rejects.toThrow(
        /Save or resolve/,
      );
    } finally {
      test.controller.dispose();
    }
  });

  it('exports only a clean native snapshot whose saved file revisions are still current', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-native-export-'));
    try {
      const source = Buffer.from('project: native\n');
      await writeFile(path.join(root, 'project.yaml'), source);
      const test = fixture(root);
      test.preparation.sourceRevisions = {
        'project.yaml': `xxh3-128:${createHash('sha256').update(source).digest('hex').slice(0, 32)}`,
      };
      await test.controller.admit('one', test.saved);
      expect(await test.controller.prepareCleanExport('one')).toEqual(test.saved);
      expect(await test.controller.prepareCleanExportAdmission('one')).toMatchObject({
        project: test.saved,
        runtimeAssetReferences: [],
        workingRevision: 0,
        sourceRevisions: test.preparation.sourceRevisions,
      });
      test.dirtyCheckpoint.mockReturnValueOnce({
        batches: [{ patches: [], diskPreconditions: {} }],
        textSources: {},
        conflicts: {},
        pendingFields: {},
      } as unknown as ReturnType<typeof test.dirtyCheckpoint>);
      await expect(test.controller.prepareCleanExport('one')).rejects.toThrow(/Save or resolve/);
      await writeFile(path.join(root, 'project.yaml'), 'project: overwritten\n');
      await expect(test.controller.prepareCleanExport('one')).rejects.toThrow(
        /changed since admission/,
      );
      test.controller.close();
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('uses main-owned bytes rather than renderer-provided file targets for native publication', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-native-stage-'));
    try {
      const test = fixture(root);
      await test.controller.admit('one', test.saved);
      await test.controller.stageAsset(
        'one',
        'assets/images/imported.png',
        Buffer.from([0, 1, 255]),
      );
      test.saveOwners.mockResolvedValueOnce({
        accepted: true,
        error: '',
        snapshot: { workingRevision: 0 },
        affectedRecords: [],
      });
      const result = await test.controller.saveUnit('one', 0, [], {
        structuralPathsByOwner: {},
        assetTransition: { kind: 'publish', projectRelativePaths: ['assets/images/imported.png'] },
      });
      expect(result.accepted).toBe(true);
      const savedOptions = (
        test.saveOwners.mock.calls as unknown as Array<[string[], { assetTransition?: unknown }]>
      ).at(-1)?.[1];
      expect(savedOptions?.assetTransition).toMatchObject({
        kind: 'publish',
        files: [{ projectRelativePath: 'assets/images/imported.png' }],
      });
      await expect(
        test.controller.saveUnit('one', 0, [], {
          structuralPathsByOwner: {},
          assetTransition: {
            kind: 'publish',
            projectRelativePaths: ['assets/images/imported.png'],
          },
        }),
      ).rejects.toThrow(/not staged/);
      test.controller.close();
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });
  it('replays a durable checkpoint only after comparing clean native and editor sources', async () => {
    const test = fixture();
    const checkpoint = {
      batches: [
        {
          patches: [{ operation: 'replace' as const, path: '/project/name', value: 'Dirty' }],
          diskPreconditions: { project: `xxh3-128:${'a'.repeat(32)}` },
        },
      ],
      textSources: {},
      conflicts: {},
      pendingFields: {},
    };
    test.checkpoints.readResult.mockResolvedValueOnce({ checkpoint });
    const recovered = { ...test.saved, project: { ...test.saved.project, name: 'Dirty' } };
    test.prepareCompleteWorking.mockResolvedValueOnce(test.preparation).mockResolvedValueOnce({
      ...test.preparation,
      completeProject: recovered,
      workingRevision: 1,
    });
    expect(await test.controller.admit('one', test.saved)).toBe(1);
    expect(test.restoreDirtyCheckpoint).toHaveBeenCalledWith('one', checkpoint);
    expect(test.controller.recoveredContentProject()?.project.name).toBe('Dirty');
    test.controller.close();
    expect(test.controller.recoveredContentProject()).toBeNull();
    test.controller.dispose();
  });

  it('blocks publication when an acknowledged native mutation cannot be checkpointed', async () => {
    const test = fixture();
    await test.controller.admit('one', test.saved);
    test.checkpoints.write.mockRejectedValueOnce(new Error('disk full'));
    await expect(
      test.controller.applyRevisionedPatches('one', 0, [
        { op: 'replace', path: '/project/name', value: 'Dirty' },
      ]),
    ).rejects.toThrow('disk full');
    expect(test.controller.isAdmitted('one')).toBe(false);
    expect(test.controller.recoveryError()).toContain('disk full');
    test.controller.dispose();
  });

  it('worker failure restores the durable checkpoint rather than a possibly unacknowledged RAM batch', async () => {
    const test = fixture();
    await test.controller.admit('one', test.saved);
    const checkpoint = { batches: [], textSources: {}, conflicts: {}, pendingFields: {} };
    test.checkpoints.readResult.mockResolvedValueOnce({ checkpoint });
    test.fail(new Error('worker exited'));
    expect(test.controller.isAdmitted('one')).toBe(false);
    await vi.waitFor(() =>
      expect(test.restoreDirtyCheckpoint).toHaveBeenCalledWith('one', checkpoint),
    );
    // Renderer revision/undo state must be resynchronized by reopening the Project.
    expect(test.controller.isAdmitted('one')).toBe(false);
    test.controller.dispose();
  });

  it('guards scoped native Use Disk and rejects stale/conflicting sessions', async () => {
    const id = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    expect(
      nativeProjectUseDiskUnitArgumentsSchema.safeParse([id, 0, 'record:rooms:hall']).success,
    ).toBe(true);
    expect(
      nativeProjectUseDiskUnitArgumentsSchema.safeParse([id, 0, 'record:rooms:hall', 'discard'])
        .success,
    ).toBe(true);
    expect(
      nativeProjectUseDiskUnitArgumentsSchema.safeParse([id, 0, 'record:rooms:hall', 'overwrite'])
        .success,
    ).toBe(false);
    for (const unit of ['../hall', 'record:rooms:../hall', '/tmp/file', ''])
      expect(nativeProjectUseDiskUnitArgumentsSchema.safeParse([id, 0, unit]).success).toBe(false);
    const test = fixture();
    await expect(test.controller.useDiskUnit('one', 0, 'record:rooms:hall')).rejects.toThrow(
      'not admitted',
    );
    await test.controller.admit('one', test.saved);
    await expect(test.controller.useDiskUnit('one', 2, 'record:rooms:hall')).rejects.toThrow(
      'Stale',
    );
    await expect(test.controller.useDiskUnit('one', 0, 'record:rooms:hall')).resolves.toMatchObject(
      { accepted: true },
    );
    expect(test.useDiskUnit).toHaveBeenCalledWith('record:rooms:hall', {
      conflictsOnly: true,
    });
    await expect(
      test.controller.useDiskUnit('one', 0, 'record:rooms:hall', true),
    ).resolves.toMatchObject({ accepted: true });
    expect(test.useDiskUnit).toHaveBeenLastCalledWith('record:rooms:hall', {
      conflictsOnly: false,
    });
    test.setActive('other');
    await expect(test.controller.useDiskUnit('one', 0, 'record:rooms:hall')).rejects.toThrow(
      'not admitted',
    );
    test.controller.dispose();
  });
  it('admits only canonical native reconciliation owners and checks session/revision', async () => {
    const id = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    for (const owner of [
      'project',
      'editor',
      'traits',
      'rooms/hall',
      'stages/hall',
      'compositions/hall',
      'i18n/en',
      'i18n/project.yaml',
      'i18n/messages.yaml',
      'i18n/locales/fr-CA.yaml',
      'i18n/assets/en.yaml',
    ])
      expect(nativeProjectReconcileArgumentsSchema.safeParse([id, 0, owner]).success).toBe(true);
    for (const owner of [
      '../project',
      'rooms/../bad',
      'rooms/hall/file',
      'scripts/a.lua',
      '/project',
      'i18n/locales/../fr.yaml',
      'i18n/locales/name/extra.yaml',
    ])
      expect(nativeProjectReconcileArgumentsSchema.safeParse([id, 0, owner]).success).toBe(false);
    const test = fixture();
    await expect(test.controller.reconcile('one', 0, 'rooms/hall')).rejects.toThrow('not admitted');
    await test.controller.admit('one', test.saved);
    await expect(test.controller.reconcile('one', 5, 'rooms/hall')).rejects.toThrow('Stale');
    await expect(test.controller.reconcile('one', 0, 'rooms/hall')).resolves.toMatchObject({
      accepted: true,
      affectedRecords: ['rooms/hall'],
    });
    expect(test.reconcile).toHaveBeenCalledWith('rooms/hall', 0);
    test.setActive('other');
    await expect(test.controller.reconcile('one', 0, 'rooms/hall')).rejects.toThrow('not admitted');
    test.controller.dispose();
  });
  it('runs native working-generation validation without supplying a TypeScript authoring Project', async () => {
    const test = fixture();
    const session = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    expect(nativeProjectValidateArgumentsSchema.safeParse([session, 0]).success).toBe(true);
    expect(nativeProjectValidateArgumentsSchema.safeParse([session, -1]).success).toBe(false);
    expect(nativeProjectValidateArgumentsSchema.safeParse([session, 0, {}]).success).toBe(false);
    await expect(test.controller.validate('one', 0)).rejects.toThrow('not admitted');
    await test.controller.admit('one', test.saved);
    await expect(test.controller.validate('one', 9)).rejects.toThrow('Stale');
    test.validateWorking.mockResolvedValueOnce({
      valid: false,
      semanticValid: false,
      entrypointConfigured: true,
      workingRevision: 0,
      diagnostics: [
        {
          code: 'room.bounds.invalid',
          severity: 'error',
          path: '/rooms/start/data',
          message: 'Room invalid',
          sourcePath: 'records/rooms/start.yaml',
          line: 7,
        },
      ],
    });
    await expect(test.controller.validate('one', 0)).resolves.toMatchObject({
      ok: true,
      success: false,
      diagnostics: [
        expect.objectContaining({
          code: 'room.bounds.invalid',
          severity: 'error',
          sourcePath: 'records/rooms/start.yaml',
          line: 7,
          message: 'Room invalid',
        }),
      ],
    });
    test.controller.dispose();
  });
  it('preserves authoring Info findings and removes the legacy compiler Hotspot alias', async () => {
    const test = fixture();
    const validate = vi.spyOn(NativeWorkingValidationWorker.prototype, 'validate');
    const stage1 = [
      {
        code: 'authoring.interaction.selector-conditional',
        severity: 'info' as const,
        path: '/interactions/example',
        message: 'Conditional selector',
      },
      {
        code: 'hotspot.authoring.target.none',
        severity: 'info' as const,
        path: '/rooms/start/data/hotspots/0/target',
        message: 'Hotspot has no target and will not be interactive.',
      },
    ];
    try {
      await test.controller.admit('one', test.saved);
      test.validateWorking.mockResolvedValueOnce({
        valid: true,
        semanticValid: true,
        entrypointConfigured: true,
        workingRevision: 0,
        diagnostics: stage1,
      });
      const { payload: _payload, ...projection } = await test.workingValidationProjection(null);
      validate.mockImplementationOnce(async (capture) => {
        await capture(null);
        return {
          status: 'complete',
          projection,
          ack: {
            protocolVersion: 1,
            requestId: '1',
            status: 'ok',
            acknowledgedProjectionId: projection.projectionId,
            diagnostics: [{ ...stage1[1]!, code: 'AUTHORING_HOTSPOT_AUTHORING_TARGET_NONE' }],
          },
        };
      });
      const publish = vi.fn();
      const result = await test.controller.validate('one', 0, true, 17, publish);
      const codes = stage1.map((diagnostic) => diagnostic.code);
      expect(result.validationStatus).toBe('complete');
      expect(result.diagnostics.map((diagnostic) => diagnostic.code)).toEqual(codes);
      expect(test.locateWorkingDiagnostics).toHaveBeenCalledWith(projection, stage1);
      expect(publish.mock.calls[0]?.[0].validationStatus).toBe('pending');
      expect(
        publish.mock.calls[0]?.[0].diagnostics.map(
          (diagnostic: { code: string }) => diagnostic.code,
        ),
      ).toEqual(codes);
    } finally {
      validate.mockRestore();
      await test.controller.disposeAndWait();
    }
  });
  it('reuses a complete admission only after native source proof, then readmits on revocation', async () => {
    const test = fixture();
    const findings = [
      {
        code: 'localization.font_coverage',
        severity: 'error' as const,
        path: '/dialogues/line',
        message: 'Missing glyph',
      },
    ];
    const validate = vi
      .spyOn(NativeWorkingValidationWorker.prototype, 'validate')
      .mockImplementation(async (capture) => {
        const offer = await capture(null);
        if (!offer || offer.status !== 'ok') return { status: 'superseded' };
        const { payload: _payload, ...projection } = offer;
        return {
          status: 'complete',
          projection,
          ack: {
            protocolVersion: 1,
            requestId: '1',
            status: 'ok',
            acknowledgedProjectionId: projection.projectionId,
            diagnostics: findings,
          },
        };
      });
    try {
      await test.controller.admit('one', test.saved);
      const first = await test.controller.validate('one', 0, true);
      expect(first.validationStatus).toBe('complete');
      expect(test.validateWorking).toHaveBeenCalledTimes(1);
      expect(test.workingValidationProjection).toHaveBeenCalledTimes(1);
      const warm = await test.controller.validate('one', 0, true);
      expect(warm.diagnostics).toBe(first.diagnostics);
      expect(warm.diagnosticsId).toBe(first.diagnosticsId);
      expect(test.validateWorking).toHaveBeenCalledTimes(1);
      expect(test.workingValidationProjection).toHaveBeenCalledTimes(2);
      expect(test.locateWorkingDiagnostics).toHaveBeenCalledTimes(3);
      test.locateWorkingDiagnostics.mockRejectedValueOnce(new Error('Admission revoked'));
      const readmitted = await test.controller.validate('one', 0, true);
      expect(readmitted.diagnostics).toEqual(first.diagnostics);
      expect(readmitted.diagnosticsId).not.toBe(first.diagnosticsId);
      expect(test.validateWorking).toHaveBeenCalledTimes(2);
      expect(test.workingValidationProjection).toHaveBeenCalledTimes(3);
    } finally {
      validate.mockRestore();
      await test.controller.disposeAndWait();
    }
  });

  it('publishes failed downstream validation as a terminal error and fences the superseded renderer projection', async () => {
    const test = fixture();
    const validate = vi.spyOn(NativeWorkingValidationWorker.prototype, 'validate');
    try {
      await test.controller.admit('one', test.saved);
      const publish = vi.fn();
      validate.mockRejectedValueOnce(new Error('Working validation worker timed out.'));
      const failed = await test.controller.validate('one', 0, true, 17, publish);
      expect(failed).toMatchObject({
        ok: false,
        success: false,
        semanticValid: true,
        validationStatus: 'failed',
        projectSessionId: 'one',
        workingRevision: 0,
        projectionRevision: 17,
        diagnostics: [
          expect.objectContaining({ code: 'editor.native-validation.failed', severity: 'error' }),
        ],
      });
      expect(publish.mock.lastCall?.[0]).toEqual(failed);
      expect(test.locateWorkingDiagnostics).not.toHaveBeenCalled();
      validate.mockRejectedValueOnce(
        new WorkingValidationError(
          'editor.native-validation.payload-too-large',
          'Working validation request exceeds the protocol size limit.',
        ),
      );
      const oversized = await test.controller.validate('one', 0, true, 17, publish);
      expect(oversized).toMatchObject({
        validationStatus: 'failed',
        diagnostics: [
          expect.objectContaining({
            code: 'editor.native-validation.payload-too-large',
            severity: 'error',
          }),
        ],
      });
      expect(publish.mock.lastCall?.[0]).toEqual(oversized);
      expect(test.locateWorkingDiagnostics).not.toHaveBeenCalled();

      const { payload: _payload, ...projection } = await test.workingValidationProjection(null);
      let finish!: (value: Awaited<ReturnType<NativeWorkingValidationWorker['validate']>>) => void;
      validate.mockImplementationOnce(
        () =>
          new Promise((resolve) => {
            finish = resolve;
          }),
      );
      const olderEvents = vi.fn();
      const older = test.controller.validate('one', 0, true, 18, olderEvents);
      await vi.waitFor(() => expect(finish).toBeDefined());
      const complete = {
        status: 'complete' as const,
        projection,
        ack: {
          protocolVersion: 1 as const,
          requestId: '1',
          status: 'ok' as const,
          acknowledgedProjectionId: projection.projectionId,
          diagnostics: [],
        },
      };
      validate.mockResolvedValueOnce(complete);
      const latestEvents = vi.fn();
      const latest = await test.controller.validate('one', 0, true, 19, latestEvents);
      expect(latest).toMatchObject({
        validationStatus: 'complete',
        projectionRevision: 19,
        success: true,
      });
      finish(complete);
      expect(await older).toMatchObject({ validationStatus: 'superseded', projectionRevision: 18 });
      expect(olderEvents.mock.calls.every(([event]) => event.validationStatus === 'pending')).toBe(
        true,
      );
      expect(latestEvents.mock.lastCall?.[0]).toEqual(latest);
      expect(test.locateWorkingDiagnostics).toHaveBeenCalledTimes(1);
    } finally {
      validate.mockRestore();
      await test.controller.disposeAndWait();
    }
  });
  it('joins compatible explicit validation with speculative work and promotes its priority', async () => {
    const test = fixture();
    const validate = vi.spyOn(NativeWorkingValidationWorker.prototype, 'validate');
    const prioritize = vi.spyOn(NativeWorkingValidationWorker.prototype, 'prioritizePending');
    try {
      await test.controller.admit('one', test.saved);
      const { payload: _payload, ...projection } = await test.workingValidationProjection(null);
      let finish!: (value: Awaited<ReturnType<NativeWorkingValidationWorker['validate']>>) => void;
      validate.mockImplementationOnce(async (capture) => {
        await capture(null);
        return new Promise((resolve) => {
          finish = resolve;
        });
      });
      const speculative = test.controller.validate('one', 0, false, 17);
      await vi.waitFor(() => expect(finish).toBeDefined());
      const explicit = test.controller.validate('one', 0, true, 17);
      expect(prioritize).toHaveBeenCalledTimes(1);
      finish({
        status: 'complete',
        projection,
        ack: {
          protocolVersion: 1,
          requestId: '1',
          status: 'ok',
          acknowledgedProjectionId: projection.projectionId,
          diagnostics: [],
        },
      });
      const [first, second] = await Promise.all([speculative, explicit]);
      expect(first).toBe(second);
      expect(second).toMatchObject({ validationStatus: 'complete', success: true });
      expect(validate).toHaveBeenCalledTimes(1);
      expect(test.validateWorking).toHaveBeenCalledTimes(1);
    } finally {
      prioritize.mockRestore();
      validate.mockRestore();
      await test.controller.disposeAndWait();
    }
  });
  it('guards source Save schema and resolves revisioned Stage/Save through the admitted owner', async () => {
    const id = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    const hash = 'xxh3-128:' + '1'.repeat(32);
    const mixed = {
      textPaths: ['scripts/game.lua'],
      textContents: { 'scripts/game.lua': 'return true' },
    };
    expect(nativeProjectSaveUnitArgumentsSchema.safeParse([id, 0, [], mixed]).success).toBe(true);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        id,
        0,
        [],
        {
          textPaths: ['scripts/game.lua'],
        },
      ]).success,
    ).toBe(false);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        id,
        0,
        [],
        {
          textPaths: ['../escape.lua'],
          textContents: { '../escape.lua': 'return true' },
        },
      ]).success,
    ).toBe(false);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        id,
        0,
        [],
        {
          textPaths: ['scripts/game.lua'],
          textContents: { 'scripts/game.lua': 'return true', 'scripts/other.lua': 'return false' },
        },
      ]).success,
    ).toBe(false);
    expect(
      nativeProjectSaveTextArgumentsSchema.safeParse([
        id,
        0,
        'scripts/game.lua',
        hash,
        'return true',
      ]).success,
    ).toBe(true);
    expect(
      nativeProjectSaveTextArgumentsSchema.safeParse([
        id,
        0,
        'scripts/game.lua',
        `sha256:${'a'.repeat(64)}`,
        'return true',
      ]).success,
    ).toBe(false);
    for (const path of ['../escape.lua', '/tmp/script.lua', '.noveltea/config.lua'])
      expect(
        nativeProjectSaveTextArgumentsSchema.safeParse([id, 0, path, hash, 'return true']).success,
      ).toBe(false);
    expect(
      nativeProjectSaveTextArgumentsSchema.safeParse([
        id,
        0,
        'scripts/game.lua',
        'wrong',
        'return true',
      ]).success,
    ).toBe(false);
    const test = fixture();
    await expect(
      test.controller.saveText('one', 0, 'scripts/game.lua', hash, 'return true'),
    ).rejects.toThrow('not admitted');
    await test.controller.admit('one', test.saved);
    await expect(
      test.controller.saveText('one', 9, 'scripts/game.lua', hash, 'return true'),
    ).rejects.toThrow('Stale');
    await expect(
      test.controller.saveText('one', 0, 'scripts/game.lua', hash, 'return true'),
    ).resolves.toMatchObject({ accepted: true });
    expect(test.stageTextSource).toHaveBeenCalledWith('scripts/game.lua', 'return true', hash);
    expect(test.saveTextSources).toHaveBeenCalledWith(1, ['scripts/game.lua']);
    await expect(
      test.controller.stageText('one', 0, 'scripts/game.lua', hash, 'return 2'),
    ).resolves.toMatchObject({ accepted: true });
    expect(test.stageTextSource).toHaveBeenLastCalledWith('scripts/game.lua', 'return 2', hash);
    test.setActive('two');
    await expect(
      test.controller.saveText('one', 0, 'scripts/game.lua', hash, 'return true'),
    ).rejects.toThrow('not admitted');
    test.controller.dispose();
  });
  it('validates native scoped Save input without allowing arbitrary filesystem paths', () => {
    const sessionId = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        'record:rooms:foyer',
        { comments: 'keep', keepMine: false },
      ]).success,
    ).toBe(true);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        ['record:rooms:foyer', 'record:rooms:kitchen'],
        {},
      ]).success,
    ).toBe(true);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        ['project:settings', '../escape'],
        {},
      ]).success,
    ).toBe(false);
    for (const unit of [
      '',
      '../escape',
      'record:rooms:../../out',
      'project/settings',
      'a'.repeat(257),
    ])
      expect(nativeProjectSaveUnitArgumentsSchema.safeParse([sessionId, 0, unit, {}]).success).toBe(
        false,
      );
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        'project:settings',
        { comments: 'override' },
      ]).success,
    ).toBe(false);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([sessionId, -1, 'project:settings', {}])
        .success,
    ).toBe(false);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        [],
        { structuralPathsByOwner: { 'rooms/foyer': ['/'] } },
      ]).success,
    ).toBe(true);
    expect(
      nativeProjectSaveUnitArgumentsSchema.safeParse([
        sessionId,
        0,
        [],
        { structuralPathsByOwner: { 'i18n/messages.yaml': ['/structuredMessageIds'] } },
      ]).success,
    ).toBe(true);
    for (const owner of ['rooms/../../escape', '/tmp/escape', 'rooms/FOYER'])
      expect(
        nativeProjectSaveUnitArgumentsSchema.safeParse([
          sessionId,
          0,
          [],
          { structuralPathsByOwner: { [owner]: ['/'] } },
        ]).success,
      ).toBe(false);
  });

  it('returns source comments for native structural deletion approval without writing files', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-comment-approval-'));
    try {
      const relative = 'records/rooms/commented-room.yaml';
      await mkdir(path.dirname(path.join(root, relative)), { recursive: true });
      await writeFile(
        path.join(root, relative),
        'id: commented-room\n# Keep this explanation\nlabel: Room\n',
      );
      const test = fixture(root);
      await test.controller.admit('one', test.saved);
      const reviewed = await test.controller.saveUnit('one', 0, [], {
        comments: 'keep',
        structuralPathsByOwner: { 'rooms/commented-room': ['/'] },
      });
      expect(reviewed).toMatchObject({
        accepted: false,
        commentImpacts: [
          {
            file: relative,
            kind: 'deleted',
            comment: expect.stringContaining('Keep this explanation'),
          },
        ],
      });
      expect(test.saveOwners).toHaveBeenCalledWith(['rooms/commented-room'], {
        pathsByOwner: { 'rooms/commented-room': ['/'] },
        comments: 'keep',
        keepMine: undefined,
        expectedRevision: 0,
      });
      expect(await readFile(path.join(root, relative), 'utf8')).toContain('Keep this explanation');
      test.controller.dispose();
    } finally {
      await rm(root, { recursive: true, force: true });
    }
  });

  it('authorizes logical native Save only for the exact revision and admitted Project', async () => {
    const test = fixture();
    await expect(
      test.controller.saveUnit('one', 0, 'project:settings', { comments: 'keep' }),
    ).rejects.toThrow('not admitted');
    await test.controller.admit('one', test.saved);
    await expect(test.controller.saveUnit('one', 1, 'project:settings', {})).rejects.toThrow(
      'Stale',
    );
    expect(test.saveUnits).not.toHaveBeenCalled();
    await expect(
      test.controller.saveUnit('one', 0, 'project:settings', { comments: 'remove' }),
    ).resolves.toMatchObject({ accepted: true });
    expect(test.saveUnits).toHaveBeenCalledWith(['project:settings'], { comments: 'remove' }, 0);
    await expect(
      test.controller.saveUnit('one', 0, ['record:rooms:foyer', 'record:rooms:kitchen'], {}),
    ).resolves.toMatchObject({ accepted: true });
    expect(test.saveUnits).toHaveBeenLastCalledWith(
      ['record:rooms:foyer', 'record:rooms:kitchen'],
      {},
      0,
    );
    test.setActive('two');
    await expect(test.controller.saveUnit('one', 0, 'project:settings', {})).rejects.toThrow(
      'not admitted',
    );
    expect(test.saveUnits).toHaveBeenCalledTimes(2);
    test.controller.dispose();
  });

  it('rejects malformed, oversized and non-JSON native mutation IPC requests', () => {
    const sessionId = 'b107a86e-0e36-472d-8db1-1ab0de300e04';
    const valid = [sessionId, 0, [{ op: 'replace', path: '/project/name', value: 'Next' }]];
    expect(nativeProjectPatchArgumentsSchema.safeParse(valid).success).toBe(true);
    for (const patches of [
      [{ op: 'replace', path: '/project/~2bad', value: 'bad' }],
      [{ op: 'replace', path: '', value: 'bad' }],
      [{ op: 'replace', path: '/project/name', value: undefined }],
      [{ op: 'remove', path: '/project/name', value: true }],
      [{ op: 'add', path: '/project/name', value: Number.POSITIVE_INFINITY }],
      Array.from({ length: 2101 }, () => ({ op: 'remove', path: '/project/name' })),
    ])
      expect(nativeProjectPatchArgumentsSchema.safeParse([sessionId, 0, patches]).success).toBe(
        false,
      );
    expect(nativeProjectPatchArgumentsSchema.safeParse([sessionId, -1, valid[2]]).success).toBe(
      false,
    );
  });

  it('authorizes revision-checked generic patches for the currently admitted session only', async () => {
    const test = fixture();
    const patches = [{ op: 'replace' as const, path: '/project/name', value: 'New Name' }];
    await expect(test.controller.applyRevisionedPatches('one', 0, patches)).rejects.toThrow(
      'not admitted',
    );
    await test.controller.admit('one', test.saved);
    await expect(test.controller.applyRevisionedPatches('one', 0, patches)).resolves.toMatchObject({
      accepted: true,
    });
    expect(test.applyRevisionedPatches).toHaveBeenCalledWith(0, patches);
    test.setActive('two');
    await expect(test.controller.applyRevisionedPatches('one', 1, patches)).rejects.toThrow(
      'not admitted',
    );
    expect(test.applyRevisionedPatches).toHaveBeenCalledTimes(1);
    test.controller.dispose();
  });

  it('does not publish a late native response after session close', async () => {
    const test = fixture();
    await test.controller.admit('one', test.saved);
    let release!: () => void;
    test.applyRevisionedPatches.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve({ accepted: true, error: '', snapshot: { workingRevision: 1 } });
        }),
    );
    const pending = test.controller.applyRevisionedPatches('one', 0, [
      { op: 'replace', path: '/project/name', value: 'New' },
    ]);
    await vi.waitFor(() => expect(release).toBeTypeOf('function'));
    test.controller.close();
    release();
    await expect(pending).rejects.toThrow('superseded');
    test.controller.dispose();
  });
  it('tracks in-flight activation generations independently of the current Project ID', () => {
    const sessions = new ActiveProjectSessionService();
    const first = sessions.beginProjectActivation();
    expect(sessions.isProjectActivationCurrent(first)).toBe(true);
    const second = sessions.beginProjectActivation();
    expect(sessions.isProjectActivationCurrent(first)).toBe(false);
    expect(sessions.isProjectActivationCurrent(second)).toBe(true);
    sessions.closeActiveProject();
    expect(sessions.isProjectActivationCurrent(second)).toBe(false);
  });

  it('admits only current main-owned Projects after full saved-value parity', async () => {
    const test = fixture();
    await test.controller.admit('one', test.saved);
    expect(test.controller.isAdmitted('one')).toBe(true);
    expect(test.open).toHaveBeenCalledWith('one');
    expect(test.prepareCompleteWorking).toHaveBeenCalledWith('', true);
    test.setActive('two');
    expect(test.controller.isAdmitted('one')).toBe(false);
    await expect(test.controller.admit('one', test.saved)).rejects.toThrow('stale');
    expect(test.open).toHaveBeenCalledTimes(1);
    test.controller.dispose();
  });

  it('rejects native/Workspace divergence and rejected preparation rather than falling back', async () => {
    const test = fixture();
    test.prepareCompleteWorking.mockResolvedValueOnce({
      ...test.preparation,
      completeProject: {
        ...test.saved,
        project: { ...test.saved.project, name: 'Divergent Project' },
      },
    });
    await expect(test.controller.admit('one', test.saved)).rejects.toThrow('differs');
    expect(test.controller.isAdmitted('one')).toBe(false);
    test.prepareCompleteWorking.mockResolvedValueOnce({
      ...test.preparation,
      accepted: false,
      error: 'Invalid dirty owner',
      completeProject: null,
    });
    await expect(test.controller.admit('one', test.saved)).rejects.toThrow('Invalid dirty owner');
    expect(test.controller.isAdmitted('one')).toBe(false);
    test.controller.dispose();
  });

  it('revokes the old admission on worker failure, close and superseding activation', async () => {
    const test = fixture();
    await test.controller.admit('one', test.saved);
    test.fail(new Error('worker crashed'));
    expect(test.controller.isAdmitted('one')).toBe(false);
    await test.controller.admit('one', test.saved);

    let release!: () => void;
    test.prepareCompleteWorking.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = () => resolve(test.preparation);
        }),
    );
    const pending = test.controller.admit('one', test.saved);
    await vi.waitFor(() => expect(release).toBeTypeOf('function'));
    test.controller.close();
    release();
    await expect(pending).rejects.toThrow('superseded');
    expect(test.controller.isAdmitted('one')).toBe(false);
    test.controller.dispose();
  });
});

const nativeAddon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;
describe.skipIf(!nativeAddon)('real native worker admission of the editor Project', () => {
  it('publishes and prunes an acknowledged dirty Project source without saving its physical YAML', async () => {
    const parent = await mkdtemp(path.join(tmpdir(), 'native-working-source-cert-'));
    const root = path.join(parent, 'project');
    const created = await createNativeEditorProject({
      projectName: 'Working Source Certificate',
      projectDirectory: root,
    });
    expect(created.success, created.error).toBe(true);
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const opened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(opened.success, opened.error).toBe(true);
      expect(opened.nativeDirtyOwnerPaths).toEqual({});
      const physical = path.join(root, 'project.yaml');
      const original = await readFile(physical, 'utf8');
      const patched = await controller.applyRevisionedPatches(
        opened.projectSessionId!,
        opened.nativeWorkingRevision!,
        [{ op: 'replace', path: '/project/name', value: 'Acknowledged but not saved' }],
      );
      expect(patched.accepted, patched.error).toBe(true);
      expect(patched.dirtyOwnerUpdates.project?.dirty).toBe(true);
      expect(await controller.flushWorkingSources(opened.projectSessionId!)).toMatchObject({
        'project.yaml': 'file',
      });
      const projected = path.join(root, '.noveltea/editor/working/files/project.yaml');
      expect(await readFile(projected, 'utf8')).toContain('Acknowledged but not saved');
      expect(await readFile(physical, 'utf8')).toBe(original);
      const saved = await controller.saveUnit(
        opened.projectSessionId!,
        patched.workingRevision,
        'project:settings',
        {},
      );
      expect(saved.accepted, saved.error).toBe(true);
      expect(saved.dirtyOwnerPaths).toEqual({});
      expect(await controller.flushWorkingSources(opened.projectSessionId!)).not.toHaveProperty(
        'project.yaml',
      );
      await expect(readFile(projected)).rejects.toMatchObject({ code: 'ENOENT' });
      expect(await readFile(physical, 'utf8')).toContain('Acknowledged but not saved');
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(parent, { recursive: true, force: true });
    }
  }, 120_000);

  it.each(['malformed', 'truncated', 'oversized', 'unsupported', 'wrong-root', 'wrong-id'])(
    'opens and saves a native Project with %s recovery quarantined exactly once',
    async (kind) => {
      const parent = await mkdtemp(path.join(tmpdir(), 'native-editor-quarantine-'));
      const root = path.join(parent, 'project');
      const created = await createNativeEditorProject({
        projectName: 'Recovery Test',
        projectDirectory: root,
      });
      expect(created.success, created.error).toBe(true);
      const projectId = (await readFile(path.join(root, 'project.yaml'), 'utf8')).match(
        /^\s+id: (\S+)/m,
      )?.[1];
      expect(projectId).toBeTruthy();
      const store = new NativeDirtyCheckpointStore();
      const blank: NativeDirtyCheckpoint = {
        batches: [],
        textSources: {},
        conflicts: {},
        pendingFields: {},
      };
      await store.write(root, projectId!, blank);
      const location = path.join(root, '.noveltea/editor/native-dirty-state.json');
      const saved = JSON.parse(await readFile(location, 'utf8'));
      const evidence =
        kind === 'malformed'
          ? Buffer.from('{bad:')
          : kind === 'truncated'
            ? Buffer.from('{"version":1,"checkpoint":')
            : kind === 'oversized'
              ? Buffer.alloc(24 * 1024 * 1024 + 1, 65)
              : Buffer.from(
                  JSON.stringify({
                    ...saved,
                    ...(kind === 'unsupported' ? { version: 2 } : {}),
                    ...(kind === 'wrong-root' ? { projectRoot: '/another/root' } : {}),
                    ...(kind === 'wrong-id' ? { projectId: 'another-project' } : {}),
                  }),
                );
      await writeFile(location, evidence);
      const sessions = new ActiveProjectSessionService();
      const makeController = () => {
        const bridge = new NativeAuthoringSessionBridge(sessions, {
          addonPath: nativeAddon!,
          workerScript: path.resolve(
            process.cwd(),
            'dist-electron/authoring-worker/native-authoring-worker.cjs',
          ),
          pollIntervalMs: 100,
        });
        return new NativeEditorSessionController(
          sessions,
          bridge,
          new NativeAuthoringWorkingProject(bridge),
        );
      };
      let controller = makeController();
      try {
        const opened = await openNativeEditorProject(
          root,
          sessions.beginProjectActivation(),
          sessions,
          controller,
        );
        expect(opened.success, opened.error).toBe(true);
        expect(opened.diagnostics).toEqual(
          expect.arrayContaining([
            expect.objectContaining({
              code: 'native.recovery.quarantined',
              severity: 'warning',
              message: expect.stringContaining('preserved at'),
            }),
          ]),
        );
        const archives = (await readdir(path.dirname(location))).filter((name) =>
          name.includes('.quarantine-'),
        );
        expect(archives).toHaveLength(1);
        // Compare bytes directly; deep equality allocates per-byte assertion state
        // for the 24 MiB oversized checkpoint.
        expect(
          (await readFile(path.join(path.dirname(location), archives[0]))).equals(evidence),
        ).toBe(true);
        const patched = await controller.applyRevisionedPatches(
          opened.projectSessionId!,
          opened.nativeWorkingRevision!,
          [{ op: 'replace', path: '/project/name', value: 'Saved after recovery quarantine' }],
        );
        expect(patched.accepted, patched.error).toBe(true);
        const savedUnit = await controller.saveUnit(
          opened.projectSessionId!,
          patched.workingRevision,
          'project:settings',
          {},
        );
        expect(savedUnit.accepted, savedUnit.error).toBe(true);
        expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).toContain(
          'Saved after recovery quarantine',
        );
        await controller.disposeAndWait();
        sessions.closeActiveProject();
        controller = makeController();
        const reopened = await openNativeEditorProject(
          root,
          sessions.beginProjectActivation(),
          sessions,
          controller,
        );
        expect(reopened.success, reopened.error).toBe(true);
        expect(
          reopened.diagnostics.some(
            (diagnostic) => diagnostic.code === 'native.recovery.quarantined',
          ),
        ).toBe(false);
        expect(
          (await readdir(path.dirname(location))).filter((name) => name.includes('.quarantine-')),
        ).toHaveLength(1);
      } finally {
        await controller.disposeAndWait();
        sessions.dispose();
        await rm(parent, { recursive: true, force: true });
      }
    },
    120_000,
  );

  it('replays attributable native edits from a partially damaged journal and preserves the damaged bytes', async () => {
    const parent = await mkdtemp(path.join(tmpdir(), 'native-editor-partial-quarantine-'));
    const root = path.join(parent, 'project');
    const created = await createNativeEditorProject({
      projectName: 'Partial Recovery Test',
      projectDirectory: root,
    });
    expect(created.success, created.error).toBe(true);
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    try {
      const first = await admitNativeSession(sessions, controller, root);
      const patched = await controller.applyRevisionedPatches(first.id, first.admitted.revision, [
        { op: 'replace', path: '/project/name', value: 'Recovered partial journal edit' },
      ]);
      expect(patched.accepted, patched.error).toBe(true);
      // Retain real projected evidence to reproduce the warning-only cold-open
      // path even when the asynchronous publisher would otherwise prune it.
      await controller.flushWorkingSources(first.id);
      const workingRoot = path.join(root, '.noveltea/editor/working');
      const retainedWorking = path.join(parent, 'retained-working');
      await copyDirectory(workingRoot, retainedWorking, { recursive: true });
      const retainedManifest = await readFile(path.join(retainedWorking, 'manifest.json'));
      const retainedSource = await readFile(path.join(retainedWorking, 'files/project.yaml'));
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      const location = path.join(root, '.noveltea/editor/native-dirty-state.json');
      const original = JSON.parse(await readFile(location, 'utf8'));
      const damaged = Buffer.from(
        JSON.stringify({
          ...original,
          checkpoint: {
            ...original.checkpoint,
            textSources: {
              'scripts/corrupt.lua': { text: 'untrusted', diskRevision: 'sha256:invalid' },
            },
          },
        }),
      );
      await writeFile(location, damaged);
      controller = makeController();
      const reopened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(reopened.success, reopened.error).toBe(true);
      expect(
        reopened.diagnostics.some(
          (diagnostic) => diagnostic.code === 'native.recovery.quarantined',
        ),
      ).toBe(true);
      expect(controller.recoveredContentProject()?.project.name).toBe(
        'Recovered partial journal edit',
      );
      const archived = (await readdir(path.dirname(location))).filter((name) =>
        name.includes('.quarantine-'),
      );
      expect(archived).toHaveLength(1);
      expect(await readFile(path.join(path.dirname(location), archived[0]))).toEqual(damaged);
      const saved = await controller.saveUnit(
        reopened.projectSessionId!,
        reopened.nativeWorkingRevision!,
        'project:settings',
        {},
      );
      expect(saved.accepted, saved.error).toBe(true);
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).toContain(
        'Recovered partial journal edit',
      );

      // A structurally valid independent entry can still fail native disk
      // certification. Its original bytes remain archived and cannot leave a
      // new permanent Project Open/Save barrier.
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      const clean = JSON.parse(await readFile(location, 'utf8'));
      const unsafeReplay = Buffer.from(
        JSON.stringify({
          ...clean,
          checkpoint: {
            ...clean.checkpoint,
            textSources: {
              'scripts/unknown.lua': {
                text: 'unsaved',
                diskRevision: `xxh3-128:${'a'.repeat(32)}`,
              },
            },
            pendingFields: { '/project/name': 42 },
          },
        }),
      );
      await writeFile(location, unsafeReplay);
      await rm(workingRoot, { recursive: true, force: true });
      await copyDirectory(retainedWorking, workingRoot, { recursive: true });
      controller = makeController();
      const fallback = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(fallback.success, fallback.error).toBe(true);
      expect(fallback.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'native.recovery.quarantined',
            message: expect.stringContaining('none were restored'),
          }),
        ]),
      );
      expect(fallback.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'native.working_source.conflict',
            message: expect.stringContaining('No trusted native recovery checkpoint'),
          }),
        ]),
      );
      expect(controller.recoveredContentProject()).toBeNull();
      expect(fallback.nativeRecoveredContentProject).toBeUndefined();
      expect(fallback.contentProject).toMatchObject({
        project: { name: 'Recovered partial journal edit' },
      });
      expect(await readFile(path.join(workingRoot, 'manifest.json'))).toEqual(retainedManifest);
      expect(await readFile(path.join(workingRoot, 'files/project.yaml'))).toEqual(retainedSource);
      const revised = await controller.applyRevisionedPatches(
        fallback.projectSessionId!,
        fallback.nativeWorkingRevision!,
        [{ op: 'replace', path: '/project/name', value: 'Saved after rejected partial recovery' }],
      );
      expect(revised.accepted, revised.error).toBe(true);
      const savedAfterFallback = await controller.saveUnit(
        fallback.projectSessionId!,
        revised.workingRevision,
        'project:settings',
        {},
      );
      expect(savedAfterFallback.accepted, savedAfterFallback.error).toBe(true);
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).toContain(
        'Saved after rejected partial recovery',
      );
      const after = (await readdir(path.dirname(location))).filter((name) =>
        name.includes('.quarantine-'),
      );
      expect(after).toHaveLength(2);
      expect(
        (
          await readFile(
            path.join(path.dirname(location), after.find((name) => name !== archived[0])!),
          )
        ).equals(unsafeReplay),
      ).toBe(true);
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(parent, { recursive: true, force: true });
    }
  }, 120_000);

  it('rejects a broken unsaved shader source without modifying saved bytes', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-shader-validation-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id } = await admitNativeSession(sessions, controller, root);
      const shaderPath = path.join(root, 'shaders/lab-invert.fs.sc');
      expect((await controller.validate(id, 0, true)).success).toBe(true);
      const edited = await controller.applyRevisionedPatches(id, 0, [
        { op: 'replace', path: '/project/name', value: 'Unsaved working validation' },
      ]);
      expect(edited.accepted, edited.error).toBe(true);
      const original = await readFile(shaderPath, 'utf8');
      const staged = await controller.stageText(
        id,
        edited.workingRevision,
        'shaders/lab-invert.fs.sc',
        bridge.sourceRevision(Buffer.from(original)),
        'THIS IS NOT VALID SHADER CODE\n',
      );
      expect(staged.accepted, staged.error).toBe(true);
      const automatic = await controller.validate(id, staged.snapshot.workingRevision);
      expect(automatic.success).toBe(false);
      const invalid = await controller.validate(id, staged.snapshot.workingRevision, true);
      expect(invalid.success).toBe(false);
      expect(automatic.diagnostics).toEqual(invalid.diagnostics);
      expect(
        invalid.diagnostics.some((diagnostic) => diagnostic.code?.startsWith('native.shader.')),
      ).toBe(true);
      expect(invalid.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: expect.stringMatching(/^native\.shader\./u),
            sourcePath: 'shaders/lab-invert.fs.sc',
          }),
        ]),
      );
      expect(await readFile(shaderPath, 'utf8')).toBe(original);
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).not.toContain(
        'Unsaved working validation',
      );
      expect(controller.copyRecovery(id).checkpoint.batches.length).toBeGreaterThan(0);
      const savedText = await controller.saveText(
        id,
        staged.snapshot.workingRevision,
        'shaders/lab-invert.fs.sc',
        bridge.sourceRevision(Buffer.from(original)),
        'THIS IS NOT VALID SHADER CODE\n',
      );
      expect(savedText.accepted, savedText.error).toBe(true);
      expect(await readFile(shaderPath, 'utf8')).toBe('THIS IS NOT VALID SHADER CODE\n');
      await expect(readdir(path.join(root, '.noveltea/build'))).rejects.toMatchObject({
        code: 'ENOENT',
      });
      await expect(
        readFile(path.join(root, '.noveltea/cache/authoring/native-clean-current.json')),
      ).rejects.toMatchObject({ code: 'ENOENT' });
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('retries physical validation drift through native reconciliation without discarding dirty fields', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-validation-drift-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 0,
    });
    const working = new NativeAuthoringWorkingProject(bridge);
    const controller = new NativeEditorSessionController(sessions, bridge, working);
    try {
      const { id } = await admitNativeSession(sessions, controller, root);
      const manifest = path.join(root, 'project.yaml');
      const original = await readFile(manifest, 'utf8');
      const local = await controller.applyRevisionedPatches(id, 0, [
        { op: 'replace', path: '/project/name', value: 'Local name' },
      ]);
      expect(local.accepted).toBe(true);
      const disjoint = original.replace(/^  version: .+$/m, '  version: 0.2.0');
      let pending = 0;
      const result = await controller.validate(
        id,
        local.workingRevision,
        true,
        local.workingRevision,
        (reply) => {
          if (reply.validationStatus === 'pending' && reply.projectionId && ++pending === 1)
            writeFileSync(manifest, disjoint);
        },
      );
      expect(result.validationStatus, JSON.stringify(result.diagnostics)).toBe('complete');
      expect(pending).toBe(2);
      expect(result.workingRevision).toBeGreaterThan(local.workingRevision);
      expect(working.snapshot()?.source).toMatchObject({
        project: { name: 'Local name', version: '0.2.0' },
      });
      expect(working.dirtyCheckpoint().conflicts).toEqual({});
      expect(await readFile(manifest, 'utf8')).toBe(disjoint);

      const overlap = disjoint.replace(/^  name: .+$/m, '  name: External name');
      pending = 0;
      const conflicted = await controller.validate(
        id,
        result.workingRevision,
        true,
        result.workingRevision,
        (reply) => {
          if (reply.validationStatus === 'pending' && reply.projectionId && ++pending === 1)
            writeFileSync(manifest, overlap);
        },
      );
      expect(conflicted.validationStatus, JSON.stringify(conflicted.diagnostics)).toBe('complete');
      expect(pending).toBe(2);
      expect(working.snapshot()?.source).toMatchObject({ project: { name: 'Local name' } });
      expect(working.snapshot()?.baseline).toMatchObject({ project: { name: 'External name' } });
      expect(working.dirtyCheckpoint().conflicts.project).toContain('/project/name');
      expect(await readFile(manifest, 'utf8')).toBe(overlap);

      // A fresh physical write on both attempts cannot publish either mixed
      // generation, even though the retained working overlay masks the write.
      pending = 0;
      const repeated = await controller.validate(
        id,
        conflicted.workingRevision,
        true,
        conflicted.workingRevision,
        (reply) => {
          if (reply.validationStatus === 'pending' && reply.projectionId)
            writeFileSync(
              manifest,
              overlap.replace(/^  version: .+$/m, `  version: 0.3.${++pending}`),
            );
        },
      );
      expect(pending).toBe(2);
      expect(repeated.validationStatus).toBe('failed');
      expect(repeated.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({ code: 'editor.native-validation.source-conflict' }),
        ]),
      );
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('reconciles dirty shader drift on the renderer command lane and preserves the conflict', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-validation-text-drift-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 0,
    });
    const working = new NativeAuthoringWorkingProject(bridge);
    const controller = new NativeEditorSessionController(sessions, bridge, working, undefined, {
      reconcileThroughRenderer: true,
    });
    const source = 'shaders/lab-invert.fs.sc';
    let reconciliation: Promise<unknown> | undefined;
    const unsubscribe = bridge.subscribe((delta) => {
      if (delta.changedSourcePaths.includes(source)) {
        reconciliation = controller.reconcile(
          delta.sessionId,
          controller.currentRevision(delta.sessionId),
          `source:${source}`,
        );
      }
    });
    try {
      const { id } = await admitNativeSession(sessions, controller, root);
      const physical = path.join(root, source);
      const original = await readFile(physical, 'utf8');
      const oldRevision = bridge.sourceRevision(Buffer.from(original));
      const local = 'THIS IS NOT VALID SHADER CODE\n';
      const staged = await controller.stageText(id, 0, source, oldRevision, local);
      expect(staged.accepted).toBe(true);
      const external = original + '\n// external shader edit\n';
      const diskRevision = bridge.sourceRevision(Buffer.from(external));
      let wrote = false;
      const stale = await controller.validate(
        id,
        staged.snapshot.workingRevision,
        true,
        40,
        (reply) => {
          if (reply.validationStatus === 'pending' && reply.projectionId && !wrote) {
            wrote = true;
            writeFileSync(physical, external);
          }
        },
      );
      expect(wrote).toBe(true);
      expect(stale.validationStatus, JSON.stringify(stale.diagnostics)).toBe('superseded');
      expect(await reconciliation).toMatchObject({ accepted: true });
      const currentRevision = controller.currentRevision(id);
      expect(currentRevision).toBeGreaterThan(staged.snapshot.workingRevision);
      const current = await controller.validate(id, currentRevision, false, 41);
      expect(current).toMatchObject({
        validationStatus: 'complete',
        projectSessionId: id,
        workingRevision: currentRevision,
        projectionRevision: 41,
        success: false,
      });
      expect(current.diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: expect.stringMatching(/^native\.shader\./u),
            sourcePath: source,
          }),
        ]),
      );
      expect(working.dirtyCheckpoint().textSources[source]).toMatchObject({
        text: local,
        diskRevision,
        conflictBaseRevision: oldRevision,
      });
      const blocked = await controller.saveText(id, currentRevision, source, diskRevision, local);
      expect(blocked.accepted).toBe(false);
      expect(await readFile(physical, 'utf8')).toBe(external);
      const kept = await controller.saveText(
        id,
        controller.currentRevision(id),
        source,
        diskRevision,
        local,
        true,
      );
      expect(kept.accepted, kept.error).toBe(true);
      expect(await readFile(physical, 'utf8')).toBe(local);
    } finally {
      unsubscribe();
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('reopens invalid localized Room draft without treating saved project.yaml as a broken Project', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-invalid-localized-draft-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const rooms = ['director-completion-demo', 'properties-and-traits'];
    const sources = await Promise.all(
      rooms.map((room) => readFile(path.join(root, 'records/rooms', room + '.yaml'))),
    );
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    try {
      const { id, admitted } = await admitNativeSession(sessions, controller, root);
      const patched = await controller.applyRevisionedPatches(id, admitted.revision, [
        {
          op: 'replace',
          path: '/rooms/properties-and-traits/data/displayName',
          value: 'Properties & Traits 2',
        },
        {
          op: 'replace',
          path: '/rooms/properties-and-traits/data/description/source/kind',
          value: 'localized',
        },
        {
          op: 'remove',
          path: '/rooms/properties-and-traits/data/description/source/text',
        },
        {
          op: 'add',
          path: '/rooms/properties-and-traits/data/description/source/key',
          value: '',
        },
        {
          op: 'replace',
          path: '/rooms/director-completion-demo/data/description/source/kind',
          value: 'localized',
        },
        {
          op: 'remove',
          path: '/rooms/director-completion-demo/data/description/source/text',
        },
        {
          op: 'add',
          path: '/rooms/director-completion-demo/data/description/source/key',
          value: '',
        },
      ]);
      expect(patched.accepted, patched.error).toBe(true);
      expect(patched.affectedSnapshots['rooms/director-completion-demo']).toMatchObject({
        dirty: true,
        valid: false,
        normalized: null,
        source: { data: { description: { localized: '' } } },
        editableDraft: {
          data: {
            kind: 'room',
            description: { source: { kind: 'localized', key: '' }, markup: 'plain' },
          },
        },
      });
      const graphWhileInvalid = await controller.semanticGraph(id, patched.workingRevision);
      expect(graphWhileInvalid.incompleteOwners).toEqual([
        'rooms/director-completion-demo',
        'rooms/properties-and-traits',
      ]);
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      controller = makeController();

      const opened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(opened.success, opened.error).toBe(true);
      expect(opened.nativeRecoveredInvalidDrafts?.['rooms/director-completion-demo']).toMatchObject(
        {
          data: { description: { source: { kind: 'localized', key: '' } } },
        },
      );
      // Exercise the exact main Open payload consumed by WorkspacePage. An
      // invalid native Room must be visible in the edit view, not only retained
      // invisibly by the checkpoint and replaced with its saved projection.
      const editorView = adoptNativeRecoveredProject(
        reconstructEditorProject(
          toJsonValue(opened.savedContentProject),
          toJsonValue(opened.contentProject),
          opened.editorState!,
          [],
        ),
        toJsonValue(opened.nativeRecoveredContentProject),
        opened.nativeRecoveredConflicts,
        opened.nativeRecoveredInvalidDrafts,
      );
      const visibleRooms = (
        editorView.workingDocument as {
          rooms: Record<string, { data: { description: unknown; displayName: string } }>;
        }
      ).rooms;
      expect(visibleRooms['director-completion-demo']?.data.description).toMatchObject({
        source: { kind: 'localized', key: '' },
      });
      expect(visibleRooms['properties-and-traits']?.data.displayName).toBe('Properties & Traits 2');
      expect(visibleRooms['properties-and-traits']?.data.description).toMatchObject({
        source: { kind: 'localized', key: '' },
        markup: 'active-text',
      });
      expect(opened.nativeRecoveredInvalidDrafts?.['rooms/properties-and-traits']).toMatchObject({
        data: { description: { source: { kind: 'localized', key: '' }, markup: 'active-text' } },
      });
      expect(
        opened.diagnostics.some(
          (diagnostic) => diagnostic.sourcePath === 'records/rooms/director-completion-demo.yaml',
        ),
      ).toBe(true);
      const snapshot = controller.copyRecovery(opened.projectSessionId!).checkpoint;
      expect(snapshot.ownerEvidence?.['rooms/director-completion-demo']?.working).toMatchObject({
        data: { description: { localized: '' } },
      });
      expect(snapshot.ownerEvidence?.['rooms/properties-and-traits']?.working).toMatchObject({
        data: { description: { localized: '', markup: 'active-text' } },
      });
      expect(
        snapshot.batches.some((batch) =>
          batch.patches.some((patch) =>
            patch.path.startsWith('/rooms/director-completion-demo/data/description'),
          ),
        ),
      ).toBe(true);
      // A second close/reopen must not silently discard the same invalid draft
      // merely because the editor projection used a valid saved fallback.
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      controller = makeController();
      const reopened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(reopened.success, reopened.error).toBe(true);
      const twiceRecovered = adoptNativeRecoveredProject(
        reconstructEditorProject(
          toJsonValue(reopened.savedContentProject),
          toJsonValue(reopened.contentProject),
          reopened.editorState!,
          [],
        ),
        toJsonValue(reopened.nativeRecoveredContentProject),
        reopened.nativeRecoveredConflicts,
        reopened.nativeRecoveredInvalidDrafts,
      );
      expect(
        (
          twiceRecovered.workingDocument as {
            rooms: Record<string, { data: { description: unknown } }>;
          }
        ).rooms['director-completion-demo']?.data.description,
      ).toMatchObject({ source: { kind: 'localized', key: '' } });
      expect(
        (
          twiceRecovered.workingDocument as {
            rooms: Record<string, { data: { description: unknown } }>;
          }
        ).rooms['properties-and-traits']?.data.description,
      ).toMatchObject({ source: { kind: 'localized', key: '' }, markup: 'active-text' });
      // Repair must still be accepted by native and agree with the renderer
      // view after the invalid source was restored without normalization.
      const correction = [
        {
          op: 'replace' as const,
          path: '/rooms/properties-and-traits/data/description/source/key',
          value: 'feature-lab.description',
        },
      ];
      const fixed = await controller.applyRevisionedPatches(
        reopened.projectSessionId!,
        reopened.nativeWorkingRevision!,
        correction,
      );
      expect(fixed.accepted, fixed.error).toBe(true);
      assertNativeProjection(
        applyJsonPatch(toJsonValue(twiceRecovered.workingDocument), correction).document,
        correction,
        fixed,
      );
      for (let index = 0; index < rooms.length; index++)
        expect(await readFile(path.join(root, 'records/rooms', rooms[index]! + '.yaml'))).toEqual(
          sources[index],
        );
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true, maxRetries: 10, retryDelay: 100 });
    }
  }, 120_000);

  it('deletes an invalid Room and an unrelated Room through native structural Save without committing the invalid draft', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-invalid-room-delete-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id, admitted } = await admitNativeSession(sessions, controller, root);
      const dirty = await controller.applyRevisionedPatches(id, admitted.revision, [
        {
          op: 'replace',
          path: '/rooms/properties-and-traits/data/description/source/kind',
          value: 'localized',
        },
        { op: 'remove', path: '/rooms/properties-and-traits/data/description/source/text' },
        { op: 'add', path: '/rooms/properties-and-traits/data/description/source/key', value: '' },
      ]);
      expect(dirty.accepted, dirty.error).toBe(true);
      const graph = await controller.semanticGraph(id, dirty.workingRevision);
      expect(graph.incompleteOwners).toEqual(['rooms/properties-and-traits']);
      const unrelated = await controller.applyRevisionedPatches(id, dirty.workingRevision, [
        { op: 'remove', path: '/rooms/director-completion-demo' },
      ]);
      expect(unrelated.accepted, unrelated.error).toBe(true);
      const savedUnrelated = await controller.saveUnit(id, unrelated.workingRevision, [], {
        comments: 'remove',
        structuralPathsByOwner: { 'rooms/director-completion-demo': ['/'] },
      });
      expect(savedUnrelated.accepted, savedUnrelated.error).toBe(true);
      await expect(
        readFile(path.join(root, 'records/rooms/director-completion-demo.yaml')),
      ).rejects.toMatchObject({ code: 'ENOENT' });
      const remaining = await controller.semanticGraph(id, savedUnrelated.snapshot.workingRevision);
      expect(remaining.incompleteOwners).toEqual(['rooms/properties-and-traits']);
      const removedInvalid = await controller.applyRevisionedPatches(
        id,
        savedUnrelated.snapshot.workingRevision,
        [{ op: 'remove', path: '/rooms/properties-and-traits' }],
      );
      expect(removedInvalid.accepted, removedInvalid.error).toBe(true);
      const savedInvalid = await controller.saveUnit(id, removedInvalid.workingRevision, [], {
        comments: 'remove',
        structuralPathsByOwner: { 'rooms/properties-and-traits': ['/'] },
      });
      expect(savedInvalid.accepted, savedInvalid.error).toBe(true);
      await expect(
        readFile(path.join(root, 'records/rooms/properties-and-traits.yaml')),
      ).rejects.toMatchObject({ code: 'ENOENT' });
      const after = await controller.semanticGraph(id, savedInvalid.snapshot.workingRevision);
      expect(after.incompleteOwners).toEqual([]);
      // The renderer's persisted Undo restores this last saved Room value,
      // rather than committing the invalid draft discarded during deletion.
      const restored = await controller.applyRevisionedPatches(
        id,
        savedInvalid.snapshot.workingRevision,
        [
          {
            op: 'add',
            path: '/rooms/properties-and-traits',
            value: toJsonValue(admitted.savedProject.rooms['properties-and-traits']),
          },
        ],
      );
      expect(restored.accepted, restored.error).toBe(true);
      const savedRestored = await controller.saveUnit(id, restored.workingRevision, [], {
        structuralPathsByOwner: { 'rooms/properties-and-traits': ['/'] },
      });
      expect(savedRestored.accepted, savedRestored.error).toBe(true);
      const afterUndo = await controller.semanticGraph(id, savedRestored.snapshot.workingRevision);
      expect(afterUndo.incompleteOwners).toEqual([]);
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('keeps a semantically invalid Room editable and replays its unsaved edit on reopen', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-invalid-recovery-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    try {
      const { id } = await admitNativeSession(sessions, controller, root);
      const patched = await controller.applyRevisionedPatches(id, 0, [
        {
          op: 'replace',
          path: '/rooms/active-text/data/stages/0/inline/nodes/2/visual/image',
          value: 'missing-review-asset',
        },
      ]);
      expect(patched.accepted, patched.error).toBe(true);
      expect((await controller.currentWorkingProject(id)).rooms['active-text']?.data).toBeDefined();
      const invalid = await controller.validate(id, patched.workingRevision);
      expect(invalid.success).toBe(false);
      expect(invalid.validationStatus).toBe('skipped-stage1');
      const diagnostic = invalid.diagnostics.find(
        (entry) =>
          entry.severity === 'error' &&
          entry.path.startsWith('/rooms/active-text/data/stages/0/inline/nodes/2/visual/image'),
      );
      expect(diagnostic).toMatchObject({
        sourcePath: 'records/rooms/active-text.yaml',
        line: expect.any(Number),
        column: expect.any(Number),
      });
      const strict = await controller.prepareRuntime(id, patched.workingRevision, 'glsl-330');
      expect(strict.status).toBe('blocked');
      if (strict.status !== 'blocked') throw new Error('Invalid runtime unexpectedly prepared.');
      expect(
        strict.diagnostics.some((diagnostic) =>
          diagnostic.message.includes('missing-review-asset'),
        ),
      ).toBe(true);
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      controller = makeController();
      const { admitted } = await admitNativeSession(sessions, controller, root);
      expect(admitted.revision).toBeGreaterThan(0);
      expect(admitted.dirtyOwnerPaths).toEqual({
        'rooms/active-text': ['/rooms/active-text/data/stages'],
      });
      expect(controller.recoveredContentProject()?.rooms['active-text']?.data).toBeDefined();
      expect(
        await readFile(path.join(root, 'records/rooms/active-text.yaml'), 'utf8'),
      ).not.toContain('missing-review-asset');
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('opens an already-saved, semantically invalid Room for native repair', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-invalid-saved-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const roomPath = path.join(root, 'records/rooms/active-text.yaml');
    await writeFile(
      roomPath,
      (await readFile(roomPath, 'utf8')).replace(
        'image: pilot-room-backdrop',
        'image: missing-review-asset',
      ),
    );
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id, admitted } = await admitNativeSession(sessions, controller, root);
      expect(admitted.savedProject.rooms['active-text']).toBeDefined();
      const validation = await controller.validate(id, admitted.revision);
      expect(validation.success).toBe(false);
      expect(
        validation.diagnostics.some((diagnostic) =>
          diagnostic.message.includes('missing-review-asset'),
        ),
      ).toBe(true);
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('preserves a running native Project worker when a second native admission is invalid', async () => {
    const original = await mkdtemp(path.join(tmpdir(), 'noveltea-native-incumbent-'));
    const candidate = await mkdtemp(path.join(tmpdir(), 'noveltea-native-candidate-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), original, {
      recursive: true,
    });
    await writeFile(path.join(candidate, 'project.yaml'), 'invalid: [');
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    const incumbent = makeController();
    const pending = makeController();
    try {
      const { id: oldId } = await admitNativeSession(sessions, incumbent, original);
      const rejected = await openNativeEditorProject(
        candidate,
        sessions.beginProjectActivation(),
        sessions,
        pending,
      );
      expect(rejected.success).toBe(false);
      expect(sessions.currentSessionId()).toBe(oldId);
      expect(incumbent.isAdmitted(oldId)).toBe(true);
      expect((await incumbent.currentWorkingProject(oldId)).project.id).toBe('feature-lab');
    } finally {
      await Promise.all([pending.disposeAndWait(), incumbent.disposeAndWait()]);
      sessions.dispose();
      await Promise.all(
        [original, candidate].map((root) => rm(root, { recursive: true, force: true })),
      );
    }
  }, 120_000);

  it('opens native-only Editor Project with local state and physical Project revisions', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-native-editor-open-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    expect(bridge.sourceRevision(Buffer.from('abc'))).toBe(
      'xxh3-128:06b05ab6733a618578af5f94892f3950',
    );
    sessions.setNativeSourceRevisionFor(
      (bytes) => bridge.sourceRevision(bytes) as `xxh3-128:${string}`,
    );
    const working = new NativeAuthoringWorkingProject(bridge);
    const controller = new NativeEditorSessionController(sessions, bridge, working);
    try {
      const opened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(opened.success, opened.error).toBe(true);
      expect(opened.projectSessionId).toBe(sessions.currentSessionId());
      expect(opened.nativeWorkingRevision).toBeGreaterThanOrEqual(0);
      expect(sessions.currentProjectIdentity()).toEqual({ id: 'feature-lab', name: 'Feature Lab' });
      expect(opened.editorState).toBeDefined();
      expect(opened.recoveryFileRevisions?.['project.yaml']).toMatch(/^xxh3-128:[a-f0-9]{32}$/u);
      const listed = await sessions.listProjectSourceFiles({
        projectSessionId: opened.projectSessionId!,
      });
      const script = listed.files.find((file) => file.id === 'scripts/notice-board.lua');
      expect(script?.contentHash).toMatch(/^xxh3-128:[a-f0-9]{32}$/u);
      const physical = await readFile(path.join(root, script!.projectRelativePath));
      expect(script?.contentHash).toBe(bridge.sourceRevision(physical));
      const sourceRead = await sessions.read({
        projectSessionId: opened.projectSessionId!,
        entries: [
          {
            readKey: script!.id,
            projectRelativePath: script!.projectRelativePath,
            expectedContentHash: script!.contentHash as `xxh3-128:${string}`,
          },
        ],
      });
      expect(sourceRead.entries[0]).toMatchObject({
        status: 'ready',
        contentHash: script?.contentHash,
      });
      expect('requireActiveWorkspace' in sessions).toBe(false);
      const raw = await working.prepareCompleteWorking();
      const projected = projectFromNativeCompletePreparation(raw);
      // The production adapter does not normalize; this test-only comparison
      // proves native Feature Lab owners already materialize semantic defaults.
      expect(projected).toEqual(authoringProjectSchema.parse(projected));
      expect(projected.rooms).toBe((raw.completeProject as typeof projected).rooms);
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('opens Feature Lab and recovers native identity without instantiating a TypeScript Workspace', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'noveltea-native-only-open-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id: sessionId, admitted } = await admitNativeSession(sessions, controller, root);
      expect(admitted.savedProject.project).toMatchObject({
        id: 'feature-lab',
        name: 'Feature Lab',
      });
      expect(admitted.revision).toBeGreaterThanOrEqual(0);
      expect(controller.isAdmitted(sessionId)).toBe(true);
      expect(await controller.currentWorkingProject(sessionId)).toEqual(admitted.savedProject);
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('publishes Project Explorer files and Material shader copies through the native journal', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-source-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    await mkdir(path.join(root, 'support'), { recursive: true });
    await writeFile(path.join(root, 'support', 'issue-511-license.txt'), 'Native license\n');
    const assetRecord = path.join(root, 'records', 'assets', 'counter-template.yaml');
    await writeFile(
      assetRecord,
      (await readFile(assetRecord, 'utf8')) +
        '  attachments:\n    - path: support/issue-511-license.txt\n      purpose: reference\n',
    );
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 100,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id } = await admitNativeSession(sessions, controller, root);
      const created = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: { kind: 'create-file', path: 'scripts/issue-511.lua', fileKind: 'lua' },
      });
      expect(created.success, created.error).toBe(true);
      expect(created.nativeWorkingRevision).toBeDefined();
      expect(await readFile(path.join(root, 'scripts/issue-511.lua'), 'utf8')).toBe(
        '-- NovelTea Lua source\n',
      );
      const moved = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: {
          kind: 'move',
          fromPath: 'scripts/issue-511.lua',
          toPath: 'scripts/issue-511-moved.lua',
        },
      });
      expect(moved.success, moved.error).toBe(true);
      expect(await readFile(path.join(root, 'scripts/issue-511-moved.lua'), 'utf8')).toBe(
        '-- NovelTea Lua source\n',
      );
      await expect(
        controller.mutateProjectSources({
          projectSessionId: id,
          operation: { kind: 'delete', path: 'scripts/issue-511-moved.lua' },
          expectedRevisions: {
            'scripts/issue-511-moved.lua': `xxh3-128:${'0'.repeat(32)}`,
          },
        }),
      ).rejects.toThrow('WORKSPACE_REVISION_CONFLICT');
      const removed = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: { kind: 'delete', path: 'scripts/issue-511-moved.lua' },
      });
      expect(removed.success, removed.error).toBe(true);
      const folder = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: { kind: 'create-folder', path: 'scripts/issue-511-empty' },
      });
      expect(folder.success, folder.error).toBe(true);
      const nestedFile = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: {
          kind: 'create-file',
          path: 'scripts/issue-511-empty/helper.lua',
          fileKind: 'lua',
        },
      });
      expect(nestedFile.success, nestedFile.error).toBe(true);
      const folderMoved = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: {
          kind: 'move',
          fromPath: 'scripts/issue-511-empty',
          toPath: 'scripts/issue-511-relocated',
        },
      });
      expect(folderMoved.success, folderMoved.error).toBe(true);
      await expect(readdir(path.join(root, 'scripts', 'issue-511-empty'))).rejects.toMatchObject({
        code: 'ENOENT',
      });
      expect(
        await readFile(path.join(root, 'scripts', 'issue-511-relocated', 'helper.lua'), 'utf8'),
      ).toBe('-- NovelTea Lua source\n');
      const shader = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: {
          kind: 'material-shader-copy',
          materialId: 'lab-grade',
          stage: 'fragment',
          sourceIdentity: 'project:/shaders/lab-grade.fs.sc',
        },
      });
      expect(shader.success, shader.error).toBe(true);
      expect(shader.createdSourceIds).toEqual(['shaders/materials/lab-grade/fs.sc']);
      expect((await controller.currentWorkingProject(id)).materials['lab-grade']).toMatchObject({
        data: {
          shader: { fragment: { kind: 'project', path: 'shaders/materials/lab-grade/fs.sc' } },
        },
      });
      expect(await readFile(path.join(root, 'shaders/materials/lab-grade/fs.sc'), 'utf8')).toBe(
        await readFile(path.join(root, 'shaders/lab-grade.fs.sc'), 'utf8'),
      );
      expect(await controller.sourceUsages(id, 'shaders/materials/lab-grade/fs.sc')).toMatchObject({
        usages: [expect.objectContaining({ owner: 'materials/lab-grade' })],
      });
      const attachment = await controller.mutateProjectSources({
        projectSessionId: id,
        operation: {
          kind: 'move-attachment',
          fromPath: 'support/issue-511-license.txt',
          toPath: 'assets/issue-511-license.txt',
        },
      });
      expect(attachment.success, attachment.error).toBe(true);
      expect((await controller.currentWorkingProject(id)).assets['counter-template']).toMatchObject(
        {
          data: {
            attachments: [{ path: 'assets/issue-511-license.txt', purpose: 'reference' }],
          },
        },
      );
      expect(await readFile(path.join(root, 'assets', 'issue-511-license.txt'), 'utf8')).toBe(
        'Native license\n',
      );
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 180_000);

  it('admits the exact Feature Lab saved Project and revokes it on close', async () => {
    const fixture = await mkdtemp(path.join(tmpdir(), 'native-editor-lifecycle-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), fixture, {
      recursive: true,
    });
    const sessions = new ActiveProjectSessionService();
    const bridge = new NativeAuthoringSessionBridge(sessions, {
      addonPath: nativeAddon!,
      workerScript: path.resolve(
        process.cwd(),
        'dist-electron/authoring-worker/native-authoring-worker.cjs',
      ),
      pollIntervalMs: 200,
    });
    const controller = new NativeEditorSessionController(
      sessions,
      bridge,
      new NativeAuthoringWorkingProject(bridge),
    );
    try {
      const { id, admitted } = await admitNativeSession(sessions, controller, fixture);
      expect(controller.isAdmitted(id)).toBe(true);
      const before = await readFile(path.join(fixture, 'project.yaml'), 'utf8');
      const edited = await controller.applyRevisionedPatches(id, 0, [
        { op: 'replace', path: '/project/name', value: 'Unsaved Native Name' },
      ]);
      expect(edited.accepted, edited.error).toBe(true);
      expect(edited.workingRevision).toBe(1);
      expect(edited.affectedSnapshots.project?.source).toMatchObject({
        project: { name: 'Unsaved Native Name' },
      });
      const beforeCommand = createInitialCommandBusState(
        toJsonValue({
          ...admitted.savedProject,
          project: { ...admitted.savedProject.project, name: 'Unsaved Native Name' },
        }),
      );
      const proposal = executeCommand(beforeCommand, {
        type: 'project.replaceAtPath',
        payload: { path: '/project/name', value: 'Native Command Edition' },
        originSaveUnitId: 'project:settings',
        persistencePolicy: 'manual-save',
      });
      expect(proposal.ok).toBe(true);
      const confirmed = await confirmNativeCommand(
        beforeCommand,
        proposal,
        proposal.historyEntry!.patches,
        id,
        1,
        (session, revision, patches) =>
          controller.applyRevisionedPatches(session, revision, patches),
      );
      expect(confirmed.result.ok).toBe(true);
      expect(confirmed.workingRevision).toBe(2);
      expect(confirmed.result.state.document).toMatchObject({
        project: { name: 'Native Command Edition' },
      });
      await expect(
        controller.applyRevisionedPatches(id, 0, [
          { op: 'replace', path: '/project/name', value: 'Stale Edit' },
        ]),
      ).rejects.toThrow('Stale native Project mutation revision');
      expect(await readFile(path.join(fixture, 'project.yaml'), 'utf8')).toBe(before);
      controller.close();
      await controller.waitForPublicationDrain();
      expect(controller.isAdmitted(id)).toBe(false);
      await expect(controller.admitFromNative('stale-id')).rejects.toThrow('stale');
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(fixture, { recursive: true, force: true });
    }
  }, 120_000);

  it('restores real acknowledged native patches after main-controller and worker replacement', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-restart-'));
    const source = path.resolve(process.cwd(), '../tests/projects/feature-lab');
    await cp(source, root, { recursive: true });
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    try {
      const { id: first } = await admitNativeSession(sessions, controller, root);
      const patched = await controller.applyRevisionedPatches(first, 0, [
        { op: 'replace', path: '/project/name', value: 'Recovered across restart' },
      ]);
      expect(patched.accepted).toBe(true);
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).not.toContain(
        'Recovered across restart',
      );
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      controller = makeController();
      const { admitted } = await admitNativeSession(sessions, controller, root);
      expect(admitted.revision).toBeGreaterThan(0);
      expect(controller.recoveredContentProject()?.project.name).toBe('Recovered across restart');
      expect(controller.isAdmitted(first)).toBe(false);
      const failed = await controller
        .applyRevisionedPatches(first, 1, [
          { op: 'replace', path: '/project/name', value: 'Stale Project' },
        ])
        .catch((error: unknown) => error);
      expect(failed).toBeInstanceOf(Error);
      // No replay may persist dirty content without an explicit Save.
      expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).not.toContain(
        'Recovered across restart',
      );
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);

  it('opens a Project with a first-discovered offline Room conflict and publishes it to the renderer', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'native-editor-offline-conflict-'));
    await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
      recursive: true,
    });
    const room = 'active-text';
    const file = path.join(root, `records/rooms/${room}.yaml`);
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: nativeAddon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 100,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    try {
      const original = await readFile(file, 'utf8');
      const { id, admitted } = await admitNativeSession(sessions, controller, root);
      const patched = await controller.applyRevisionedPatches(id, admitted.revision, [
        { op: 'replace', path: `/rooms/${room}/label`, value: 'Local offline label' },
      ]);
      expect(patched.accepted, patched.error).toBe(true);
      await controller.disposeAndWait();
      sessions.closeActiveProject();
      await writeFile(file, original.replace('label: Active Text', 'label: Disk offline label'));
      controller = makeController();
      const opened = await openNativeEditorProject(
        root,
        sessions.beginProjectActivation(),
        sessions,
        controller,
      );
      expect(opened.success, opened.error).toBe(true);
      expect(opened.nativeRecoveredConflicts?.[`rooms/${room}`]?.paths).toEqual(['/label']);
      expect(controller.recoveredContentProject()?.rooms[room]?.label).toBe('Local offline label');
      expect(await readFile(file, 'utf8')).toContain('Disk offline label');
    } finally {
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
});
