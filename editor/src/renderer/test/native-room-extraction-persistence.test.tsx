import { describe, expect, it, vi } from 'vite-plus/test';
import { cp, mkdtemp, readFile, rm } from 'node:fs/promises';
import path from 'node:path';
import { tmpdir } from 'node:os';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';
import { openNativeEditorProject } from '../../main/services/native-editor-project-open';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { roomStageSlotId } from '../../shared/project-schema/authoring-spatial';
import { isAuthoringProjectView } from '../../shared/project-schema/authoring-project-view';

const addon = process.env.NOVELTEA_AUTHORING_NODE_ADDON;

describe.skipIf(!addon)('native Room extraction persistence', () => {
  it('commits, undoes, redoes and reopens two physical owners through the actual command store', async () => {
    const root = await mkdtemp(path.join(tmpdir(), 'nt-inline-extraction-'));
    const fixture = path.resolve(process.cwd(), '../tests/projects/feature-lab');
    const roomId = 'properties-and-traits';
    const stageId = 'properties-extracted';
    const roomPath = path.join(root, 'records/rooms', roomId + '.yaml');
    const stagePath = path.join(root, 'records/stages', stageId + '.yaml');
    const sessions = new ActiveProjectSessionService();
    const makeController = () => {
      const bridge = new NativeAuthoringSessionBridge(sessions, {
        addonPath: addon!,
        workerScript: path.resolve(
          process.cwd(),
          'dist-electron/authoring-worker/native-authoring-worker.cjs',
        ),
        pollIntervalMs: 200,
      });
      return new NativeEditorSessionController(
        sessions,
        bridge,
        new NativeAuthoringWorkingProject(bridge),
      );
    };
    let controller = makeController();
    const originalPatch = window.noveltea.nativeProjectPatch;
    const originalSave = window.noveltea.nativeProjectSaveUnit;
    try {
      await cp(fixture, root, {
        recursive: true,
        filter: (source) => !source.split(path.sep).includes('.noveltea'),
      });
      const open = () =>
        openNativeEditorProject(root, sessions.beginProjectActivation(), sessions, controller);
      const opened = await open();
      expect(opened.success, opened.error).toBe(true);
      const project = opened.savedContentProject;
      if (!isAuthoringProjectView(project)) throw new Error('Native Project was not admitted.');
      const mount = project.rooms[roomId]!.data.stages![0]!;
      expect('inline' in mount).toBe(true);
      const slotId = roomStageSlotId(mount);
      const originalRoom = await readFile(roomPath, 'utf8');
      const roomBefore = structuredClone(project.rooms[roomId]!.data);
      const session = opened.projectSessionId!;
      const claimKey = {
        kind: 'nested',
        ownerCollection: 'rooms',
        ownerId: roomId,
        family: 'room-placement',
        id: 'state-witness',
      };
      const originalGraph = await controller.semanticGraph(session, opened.nativeWorkingRevision!);
      expect(originalGraph.nodes).toContainEqual(
        expect.objectContaining({
          key: claimKey,
          owningPath: '/rooms/' + roomId + '/data/stages/0/slotClaims/0',
        }),
      );
      expect(
        useProjectStore.getState().loadProjectDocument({
          document: project,
          savedDocument: project,
          nativeSession: true,
          nativeDirtyOwnerPaths: opened.nativeDirtyOwnerPaths ?? {},
          projectPath: root,
          projectFilePath: path.join(root, 'project.yaml'),
          projectSessionId: session,
        }),
      ).toBe(true);
      useCommandStore.getState().resetCommandHistory();
      useCommandStore.getState().enableNativeCommandMode(opened.nativeWorkingRevision!);
      const patch = vi.fn<typeof originalPatch>((...args) =>
        controller.applyRevisionedPatches(...args),
      );
      const save = vi.fn<typeof originalSave>((...args) => controller.saveUnit(...args));
      Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
        configurable: true,
        value: patch,
      });
      Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
        configurable: true,
        value: save,
      });
      const execute = useCommandStore.getState().executeCommandAsync;
      const extract = () =>
        execute({
          type: 'room.extractInlineStage',
          payload: { roomId, slotId, stageId },
          originSaveUnitId: 'structure:rooms',
          persistencePolicy: 'auto-commit',
        });
      const rename = (id: string, value: string) =>
        execute({
          type: 'project.replaceAtPath',
          payload: { path: '/rooms/' + id + '/data/displayName', value },
          originSaveUnitId: 'record:rooms:' + id,
          persistencePolicy: 'manual-save',
        });
      expect((await rename(roomId, 'Unsaved Room name')).ok).toBe(true);
      const dirtyRejected = await extract();
      expect(dirtyRejected.ok).toBe(false);
      expect(save).not.toHaveBeenCalled();
      expect(await readFile(roomPath, 'utf8')).toBe(originalRoom);
      await expect(readFile(stagePath)).rejects.toMatchObject({ code: 'ENOENT' });
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      const unrelated = 'director-completion-demo';
      const unrelatedPath = path.join(root, 'records/rooms', unrelated + '.yaml');
      const unrelatedBefore = await readFile(unrelatedPath, 'utf8');
      expect((await rename(unrelated, 'Unrelated unsaved name')).ok).toBe(true);
      const extracted = await extract();
      expect(extracted.ok, JSON.stringify(extracted.diagnostics)).toBe(true);
      expect(save.mock.calls.at(-1)?.[3]?.structuralPathsByOwner).toMatchObject({
        ['rooms/' + roomId]: ['/data/stages'],
        ['stages/' + stageId]: ['/'],
      });
      expect(await readFile(roomPath, 'utf8')).toMatch(/stage: "?properties-extracted"?/);
      expect(await readFile(stagePath, 'utf8')).toMatch(/"?id"?:\s*"?properties-extracted"?/);
      expect(await readFile(unrelatedPath, 'utf8')).toBe(unrelatedBefore);
      const current = () => useProjectStore.getState().admittedProject!;
      expect(current().rooms[unrelated]!.data.displayName).toBe('Unrelated unsaved name');
      expect(current().rooms[roomId]!.data.stages![0]).toMatchObject({
        slotId,
        stage: { $ref: { collection: 'stages', id: stageId } },
      });
      expect(current().rooms[roomId]!.data.dropSurfaces).toEqual(roomBefore.dropSurfaces);
      expect(current().rooms[roomId]!.data.regionBindings).toEqual(roomBefore.regionBindings);
      const extractedGraph = await controller.semanticGraph(
        session,
        useCommandStore.getState().nativeWorkingRevision!,
      );
      expect(extractedGraph.nodes).toContainEqual(
        expect.objectContaining({
          key: claimKey,
          owningPath: '/rooms/' + roomId + '/data/stages/0/slotClaims/0',
        }),
      );
      expect((await extract()).ok).toBe(false);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      await expect(readFile(stagePath)).rejects.toMatchObject({ code: 'ENOENT' });
      expect(current().rooms[roomId]!.data).toEqual(roomBefore);
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
      expect(await readFile(stagePath, 'utf8')).toMatch(/"?id"?:\s*"?properties-extracted"?/);
      const persisted = structuredClone(current().rooms[roomId]!.data);
      const persistedStage = structuredClone(current().stages[stageId]);
      await controller.disposeAndWait();
      controller = makeController();
      const reopened = await open();
      expect(reopened.success, reopened.error).toBe(true);
      if (!isAuthoringProjectView(reopened.savedContentProject))
        throw new Error('Reopened Project was not admitted.');
      expect(reopened.savedContentProject.rooms[roomId]!.data).toEqual(persisted);
      expect(reopened.savedContentProject.stages[stageId]).toEqual(persistedStage);
      expect(await readFile(unrelatedPath, 'utf8')).toBe(unrelatedBefore);
    } finally {
      Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
        configurable: true,
        value: originalPatch,
      });
      Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
        configurable: true,
        value: originalSave,
      });
      useCommandStore.getState().resetCommandHistory();
      useProjectStore.getState().clearProject();
      await controller.disposeAndWait();
      sessions.dispose();
      await rm(root, { recursive: true, force: true });
    }
  }, 120_000);
});
