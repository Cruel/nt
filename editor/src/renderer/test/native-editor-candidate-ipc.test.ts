import { cp, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import path from 'node:path';
import { describe, expect, it, vi } from 'vite-plus/test';
import { IPC_CHANNELS } from '../../shared/ipc-channels';
import { guardNativeEditorProjectAuthority } from '../../shared/project-workspace/legacy-project-authority-guard';
import {
  createEditorDocumentPolicy,
  createGuardedIpcRegistrar,
  nativeProjectPatchArgumentsSchema,
  nativeProjectPrepareRuntimeArgumentsSchema,
  nativeProjectReleaseRuntimeArgumentsSchema,
  nativeProjectRunTestArgumentsSchema,
  nativeProjectSaveUnitArgumentsSchema,
  nativeProjectFullValidateArgumentsSchema,
  nativeProjectSemanticGraphArgumentsSchema,
  noArgumentsSchema,
  openProjectArgumentsSchema,
  type EditorIpcEvent,
  type EditorIpcMain,
  type EditorWebContents,
  type EditorWindow,
} from '../../main/editor-ipc-trust-boundary';
import { ActiveProjectSessionService } from '../../main/services/active-project-session-service';
import { EnginePreviewServer } from '../../main/engine-preview-server';
import { publishNativeRuntimePreview } from '../../main/services/native-runtime-preview-publication';
import { NativeAuthoringSessionBridge } from '../../main/services/native-authoring-session-bridge';
import { NativeAuthoringWorkingProject } from '../../main/services/native-authoring-working-project';
import { NativeEditorSessionController } from '../../main/services/native-editor-session-controller';
import { NativeEditorProjectHandoff } from '../../main/services/native-editor-project-handoff';
import { nativeSemanticGraphSchema } from '../../main/services/native-authoring-worker-contract';
import { projectNativeGraphForRenderer } from '../project/native-authoring-graph-projection';
import {
  preflightGraphCommand,
  semanticUsagesForTarget,
} from '../project/authoring-graph-consumers';
import { generateAuthoringRepairPlan, recordTarget } from '../project/authoring-repair';

vi.mock('electron', () => ({
  app: { isPackaged: false, getAppPath: () => process.cwd() },
}));

class InProcessIpc implements EditorIpcMain {
  readonly handlers = new Map<string, (event: EditorIpcEvent, ...args: unknown[]) => unknown>();
  handle(channel: string, handler: (event: EditorIpcEvent, ...args: unknown[]) => unknown) {
    this.handlers.set(channel, handler);
  }
  invoke(channel: string, event: EditorIpcEvent, ...args: unknown[]) {
    const handler = this.handlers.get(channel);
    if (!handler) throw new Error(`Missing renderer-to-main IPC route: ${channel}`);
    return handler(event, ...args);
  }
}

describe.skipIf(!process.env.NOVELTEA_AUTHORING_NODE_ADDON)(
  'real native Editor candidate through authenticated renderer/main IPC',
  () => {
    it('publishes and revokes only a scoped Play handle for the admitted generation', async () => {
      const root = await mkdtemp(path.join(tmpdir(), 'native-editor-play-ipc-'));
      await cp(
        path.resolve(
          process.cwd(),
          'src/renderer/test/fixtures/project-compiler-cli/minimal-project',
        ),
        root,
        {
          recursive: true,
          filter: (source) => !source.split(path.sep).includes('.noveltea'),
        },
      );
      const sessions = new ActiveProjectSessionService();
      const server = new EnginePreviewServer();
      const handoff = new NativeEditorProjectHandoff(sessions, () => {
        const bridge = new NativeAuthoringSessionBridge(sessions, {
          addonPath: process.env.NOVELTEA_AUTHORING_NODE_ADDON!,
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
      });
      const guard = guardNativeEditorProjectAuthority();
      try {
        const opened = await handoff.open(root);
        expect(opened.success, JSON.stringify(opened)).toBe(true);
        const id = opened.projectSessionId!;
        const mainFrame = { detached: false, url: 'noveltea-editor://app/index.html' };
        const webContents: EditorWebContents = { mainFrame, isDestroyed: () => false };
        const owner: EditorWindow = { webContents, isDestroyed: () => false };
        const trusted = { sender: webContents, senderFrame: mainFrame };
        const untrusted = { sender: { ...webContents }, senderFrame: mainFrame };
        const ipc = new InProcessIpc();
        const registrar = createGuardedIpcRegistrar({
          ipcMain: ipc,
          getOwner: () => owner,
          documentPolicy: createEditorDocumentPolicy(),
        });
        registrar.handle(
          IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
          (args) => nativeProjectPrepareRuntimeArgumentsSchema.parse(args),
          (session, revision, variant, locale) =>
            publishNativeRuntimePreview(
              handoff.current()!,
              server,
              sessions.requireActiveProjectRoot(session),
              session,
              revision,
              variant,
              locale,
            ),
        );
        registrar.handle(
          IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
          (args) => nativeProjectReleaseRuntimeArgumentsSchema.parse(args),
          (session, handle) => server.releaseRuntimeArtifact(handle, session),
        );
        const prepare = (event: EditorIpcEvent, revision: number) =>
          ipc.invoke(
            IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
            event,
            id,
            revision,
            'essl-300',
            null,
          );
        const release = (event: EditorIpcEvent, handle: string) =>
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME, event, id, handle);
        await expect(prepare(untrusted, opened.nativeWorkingRevision!)).rejects.toThrow();
        const saved = await prepare(trusted, opened.nativeWorkingRevision!);
        expect(saved, JSON.stringify(saved)).toMatchObject({
          status: 'prepared',
          artifactHandle: expect.stringMatching(/^[0-9a-f]{32}$/),
        });
        expect(Object.keys(saved as object).sort()).toEqual([
          'artifactHandle',
          'diagnostics',
          'sourceFingerprint',
          'status',
        ]);
        const patched = await handoff
          .current()!
          .applyRevisionedPatches(id, opened.nativeWorkingRevision!, [
            { op: 'replace', path: '/project/name', value: 'Unsaved IPC Play' },
          ]);
        expect(patched.accepted, patched.error).toBe(true);
        await expect(prepare(trusted, opened.nativeWorkingRevision!)).rejects.toThrow();
        const dirty = await prepare(trusted, patched.workingRevision);
        expect(dirty).toMatchObject({
          status: 'prepared',
          artifactHandle: expect.stringMatching(/^[0-9a-f]{32}$/),
        });
        const a = (saved as { artifactHandle: string }).artifactHandle;
        const b = (dirty as { artifactHandle: string }).artifactHandle;
        expect(b).not.toBe(a);
        await expect(release(untrusted, a)).rejects.toThrow();
        expect(await release(trusted, a)).toBe(true);
        expect(await release(trusted, a)).toBe(false);
        expect(await release(trusted, b)).toBe(true);
        expect(await readFile(path.join(root, 'project.yaml'), 'utf8')).not.toContain(
          'Unsaved IPC Play',
        );
      } finally {
        await server.stop();
        await handoff.close();
        sessions.dispose();
        guard();
        await rm(root, { recursive: true, force: true });
      }
    }, 30_000);

    it('authenticates Open, revisions, Save, validation, same-root reopen and Close', async () => {
      const releaseNativeAuthorityGuard = guardNativeEditorProjectAuthority();
      const root = await mkdtemp(path.join(tmpdir(), 'native-editor-ipc-'));
      await cp(path.resolve(process.cwd(), '../tests/projects/feature-lab'), root, {
        recursive: true,
        filter: (source) => !source.split(path.sep).includes('.noveltea'),
      });
      const manifest = path.join(root, 'project.yaml');
      await writeFile(
        manifest,
        (await readFile(manifest, 'utf8')).replace(
          /entrypoint:\n(?:  [^\n]*\n)+/u,
          'entrypoint:\n  kind: room\n  id: feature-lab-home\n',
        ),
      );
      const sessions = new ActiveProjectSessionService();
      const previewServer = new EnginePreviewServer();
      const handoff = new NativeEditorProjectHandoff(sessions, () => {
        const bridge = new NativeAuthoringSessionBridge(sessions, {
          addonPath: process.env.NOVELTEA_AUTHORING_NODE_ADDON!,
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
      });
      const url = 'noveltea-editor://app/index.html';
      const mainFrame = { detached: false, url };
      const webContents: EditorWebContents = {
        mainFrame,
        isDestroyed: () => false,
      };
      const owner: EditorWindow = { webContents, isDestroyed: () => false };
      const trusted: EditorIpcEvent = { sender: webContents, senderFrame: mainFrame };
      const untrusted: EditorIpcEvent = {
        sender: { ...webContents },
        senderFrame: mainFrame,
      };
      const ipc = new InProcessIpc();
      const registrar = createGuardedIpcRegistrar({
        ipcMain: ipc,
        getOwner: () => owner,
        documentPolicy: createEditorDocumentPolicy(),
      });
      registrar.handle(
        IPC_CHANNELS.OPEN_PROJECT,
        (args) => openProjectArgumentsSchema.parse(args),
        (directory) =>
          handoff.open(typeof directory === 'string' ? directory : directory.repairCandidateId),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_PATCH,
        (args) => nativeProjectPatchArgumentsSchema.parse(args),
        (id, revision, patches, copies?: Record<string, string>) =>
          handoff.current()!.applyRevisionedPatches(id, revision, patches, copies),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_SAVE_UNIT,
        (args) => nativeProjectSaveUnitArgumentsSchema.parse(args),
        (id, revision, saveUnitIds, options) =>
          handoff.current()!.saveUnit(id, revision, saveUnitIds, options),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_VALIDATE,
        (args) => nativeProjectFullValidateArgumentsSchema.parse(args),
        async (
          id,
          revision,
          fullStages,
          projectionRevision?: number,
          knownDiagnosticsId?: string,
          includePrediction?: boolean,
        ) => {
          const result = await handoff
            .current()!
            .validate(id, revision, fullStages, projectionRevision, undefined, includePrediction);
          return result.validationStatus === 'complete' &&
            knownDiagnosticsId &&
            result.diagnosticsId === knownDiagnosticsId
            ? { ...result, diagnostics: [], diagnosticsUnchanged: true as const }
            : result;
        },
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH,
        (args) => nativeProjectSemanticGraphArgumentsSchema.parse(args),
        (id, revision, known) => handoff.current()!.semanticGraph(id, revision, known),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
        (args) => nativeProjectPrepareRuntimeArgumentsSchema.parse(args),
        (id, revision, shaderVariant, previewLocale) =>
          publishNativeRuntimePreview(
            handoff.current()!,
            previewServer,
            sessions.requireActiveProjectRoot(id),
            id,
            revision,
            shaderVariant,
            previewLocale,
          ),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
        (args) => nativeProjectReleaseRuntimeArgumentsSchema.parse(args),
        (id, artifactHandle) => previewServer.releaseRuntimeArtifact(artifactHandle, id),
      );
      registrar.handle(
        IPC_CHANNELS.NATIVE_PROJECT_RUN_TEST,
        (args) => nativeProjectRunTestArgumentsSchema.parse(args),
        (id, revision, testId) => handoff.current()!.runTest(id, revision, testId),
      );
      registrar.handle(
        IPC_CHANNELS.CLOSE_ACTIVE_PROJECT,
        (args) => noArgumentsSchema.parse(args),
        () => handoff.close(),
      );
      try {
        await expect(ipc.invoke(IPC_CHANNELS.OPEN_PROJECT, untrusted, root)).rejects.toThrow();
        expect(sessions.currentSessionId()).toBeNull();
        await expect(ipc.invoke(IPC_CHANNELS.OPEN_PROJECT, trusted, root, root)).rejects.toThrow();
        expect(sessions.currentSessionId()).toBeNull();
        const first = await ipc.invoke(IPC_CHANNELS.OPEN_PROJECT, trusted, root);
        expect(first).toMatchObject({ success: true, nativeWorkingRevision: 0 });
        const id = (first as { projectSessionId: string }).projectSessionId;
        expect('requireActiveWorkspace' in sessions).toBe(false);
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_PATCH, trusted, id, 99, [
            { op: 'replace', path: '/project/name', value: 'Never admitted' },
          ]),
        ).rejects.toThrow();
        const patched = await ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_PATCH, trusted, id, 0, [
          { op: 'replace', path: '/project/name', value: 'IPC native edit' },
        ]);
        expect(patched).toMatchObject({
          accepted: true,
          baseWorkingRevision: 0,
          workingRevision: 1,
          graphProof: {
            graphGeneration: expect.any(Number),
            graphComplete: true,
            incompleteOwners: [],
          },
        });
        expect(patched).not.toHaveProperty('snapshot');
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_VALIDATE, trusted, id, 1),
        ).rejects.toThrow();
        const validated = await ipc.invoke(
          IPC_CHANNELS.NATIVE_PROJECT_VALIDATE,
          trusted,
          id,
          1,
          false,
        );
        expect(validated).toBeDefined();
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH, untrusted, id, 1),
        ).rejects.toThrow();
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH, trusted, id, 0),
        ).rejects.toThrow();
        const graph = await ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH, trusted, id, 1);
        expect(graph).toMatchObject({
          projectSessionId: id,
          workingRevision: 1,
          graphGeneration: (patched as { graphProof: { graphGeneration: number } }).graphProof
            .graphGeneration,
          nodes: expect.any(Array),
          edges: expect.any(Array),
          occurrences: expect.any(Array),
        });
        // Exercise the actual renderer consumer seam using native addon bytes,
        // not a separately hand-authored TypeScript graph fixture.
        const nativeGraph = nativeSemanticGraphSchema.parse(graph);
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH, trusted, id, 1, -1),
        ).rejects.toThrow();
        await expect(
          ipc.invoke(
            IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH,
            trusted,
            id,
            1,
            nativeGraph.graphGeneration,
          ),
        ).resolves.toMatchObject({
          mode: 'unchanged',
          workingRevision: 1,
          graphGeneration: nativeGraph.graphGeneration,
        });
        const roomBackground = nativeGraph.edges.find(
          (edge) =>
            edge.role === 'stage-visual' &&
            edge.sourcePath.startsWith('/rooms/') &&
            edge.target.kind === 'record' &&
            edge.target.collection === 'assets',
        );
        expect(roomBackground).toBeDefined();
        expect(roomBackground!.target.kind).toBe('record');
        const referencedAsset = recordTarget(
          'assets',
          roomBackground!.target.kind === 'record' ? roomBackground!.target.id : '',
        );
        expect(roomBackground?.repair).toMatchObject({ kind: 'blocked' });
        const projected = projectNativeGraphForRenderer(nativeGraph, 'native-ipc-consumer', 1);
        expect(semanticUsagesForTarget(projected, referencedAsset)).toEqual(
          expect.arrayContaining([expect.objectContaining({ edgeId: roomBackground!.id })]),
        );
        expect(
          preflightGraphCommand({
            snapshot: projected,
            projectInstanceId: 'native-ipc-consumer',
            projectRevision: 1,
            target: referencedAsset,
            operation: 'delete',
          }),
        ).toMatchObject({ kind: 'blocked' });
        const isolated = projectNativeGraphForRenderer(
          {
            ...nativeGraph,
            edges: [roomBackground!],
            occurrences: [],
          },
          'native-ipc-consumer',
          1,
        );
        expect(
          generateAuthoringRepairPlan({
            snapshot: isolated,
            projectInstanceId: 'native-ipc-consumer',
            projectRevision: 1,
            target: referencedAsset,
            deletePath: roomBackground!.targetPath,
          }),
        ).toMatchObject({ status: 'blocked' });
        const reopened = await ipc.invoke(IPC_CHANNELS.OPEN_PROJECT, trusted, root);
        expect(reopened).toMatchObject({
          success: true,
          nativeRecoveredContentProject: { project: { name: 'IPC native edit' } },
        });
        const reopenedId = (reopened as { projectSessionId: string }).projectSessionId;
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SEMANTIC_GRAPH, trusted, id, 1),
        ).rejects.toThrow();
        await expect(
          ipc.invoke(IPC_CHANNELS.NATIVE_PROJECT_SAVE_UNIT, trusted, id, 1, [], {
            structuralPathsByOwner: { project: ['/project/name'] },
          }),
        ).rejects.toThrow();
        const saved = await ipc.invoke(
          IPC_CHANNELS.NATIVE_PROJECT_SAVE_UNIT,
          trusted,
          reopenedId,
          (reopened as { nativeWorkingRevision: number }).nativeWorkingRevision,
          [],
          { structuralPathsByOwner: { project: ['/project/name'] }, comments: 'keep' },
        );
        expect(saved).toMatchObject({ accepted: true });
        const savedRevision = (saved as { snapshot: { workingRevision: number } }).snapshot
          .workingRevision;
        const nativePreview = await ipc.invoke(
          IPC_CHANNELS.NATIVE_PROJECT_PREPARE_RUNTIME,
          trusted,
          reopenedId,
          savedRevision,
          'glsl-330',
          null,
        );
        expect(nativePreview, JSON.stringify(nativePreview)).toMatchObject({ status: 'prepared' });
        expect(nativePreview).toMatchObject({
          artifactHandle: expect.stringMatching(/^[0-9a-f]{32}$/),
          sourceFingerprint: expect.any(String),
          diagnostics: expect.any(Array),
        });
        expect(Object.keys(nativePreview as object).sort()).toEqual([
          'artifactHandle',
          'diagnostics',
          'sourceFingerprint',
          'status',
        ]);
        const { artifactHandle } = nativePreview as { artifactHandle: string };
        await expect(
          ipc.invoke(
            IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
            untrusted,
            reopenedId,
            artifactHandle,
          ),
        ).rejects.toThrow();
        expect(
          await ipc.invoke(
            IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
            trusted,
            reopenedId,
            artifactHandle,
          ),
        ).toBe(true);
        expect(
          await ipc.invoke(
            IPC_CHANNELS.NATIVE_PROJECT_RELEASE_RUNTIME,
            trusted,
            reopenedId,
            artifactHandle,
          ),
        ).toBe(false);
        const testReport = await ipc.invoke(
          IPC_CHANNELS.NATIVE_PROJECT_RUN_TEST,
          trusted,
          reopenedId,
          savedRevision,
          'active-text-flow',
        );
        // Feature Lab intentionally includes experimental video/material
        // references unsupported by the current runnable-player package.
        // A native runtime-admission diagnostic is a valid negative outcome;
        // silently succeeding through the old TypeScript Test route is not.
        if ((testReport as { ok: boolean }).ok === false) {
          expect(testReport).toMatchObject({
            compiledProjectAdmissionRejected: true,
            diagnostics: expect.arrayContaining([
              expect.objectContaining({ code: 'runtime_package.missing_prepared_video_motion' }),
            ]),
          });
        } else {
          expect(testReport).toMatchObject({ ok: true, report: { passed: true } });
        }
        expect((await handoff.current()!.prepareCleanExport(reopenedId)).project.name).toBe(
          'IPC native edit',
        );
        await expect(ipc.invoke(IPC_CHANNELS.CLOSE_ACTIVE_PROJECT, untrusted)).rejects.toThrow();
        await ipc.invoke(IPC_CHANNELS.CLOSE_ACTIVE_PROJECT, trusted);
        expect(sessions.currentSessionId()).toBeNull();
      } finally {
        await previewServer.stop();
        await handoff.close();
        sessions.dispose();
        releaseNativeAuthorityGuard();
        await rm(root, { recursive: true, force: true });
      }
    }, 120_000);
  },
);
