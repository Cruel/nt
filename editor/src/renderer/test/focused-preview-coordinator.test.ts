import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import type {
  AppliedPreviewDocumentResult,
  FocusedRecordPreviewDocument,
  StageTransformDelta,
} from '../../shared/focused-preview-contracts';
import type { EnginePreviewController } from '@/hooks/use-engine-preview';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import { FocusedPreviewFreshnessCoordinator } from '@/preview/focused-preview-coordinator';
import { projectNativeGraphForRenderer } from '../project/native-authoring-graph-projection';
import { nativeSemanticGraphSchema } from '../../main/services/native-authoring-worker-contract';

const revision = `sha256:${'0'.repeat(64)}` as const;
const adapterBuild = vi.hoisted(() => vi.fn());

const focusedDocument: FocusedRecordPreviewDocument = {
  kind: 'room-preview',
  recordId: 'room-a',
  revision,
  projectInstanceId: 'project-one',
  projectRevision: 1,
  inputRevision: revision,
  resourceRevision: revision,
  resources: [],
  data: {},
};
const appliedResult: AppliedPreviewDocumentResult = {
  disposition: 'applied',
  projectInstanceId: 'project-one',
  kind: 'room-preview',
  recordId: 'room-a',
  revision,
  resourceStageGeneration: 0,
};

vi.mock('@/preview/focused-preview-adapters', async (importOriginal) => {
  const original = await importOriginal<typeof import('@/preview/focused-preview-adapters')>();
  return {
    canonicalFocusedPreviewInputRevision: () => revision,
    validateFocusedPreviewInputs: (_kind: string, inputs: unknown) => inputs,
    focusedPreviewAdapterFor: (kind: string) => ({
      topologyDependent: false,
      owningPath: () => (kind === 'stage-preview' ? '/stages/hall' : '/rooms/room-a'),
      build: (input: import('@/preview/focused-preview-adapters').FocusedPreviewBuildContext) => {
        if (input.nativeWorkingRevision !== undefined)
          return original.focusedPreviewAdapterFor(input.root.kind).build(input);
        const override = adapterBuild(input);
        if (override instanceof Promise) return override;
        return {
          ...focusedDocument,
          projectInstanceId: input.projectInstanceId,
          projectRevision: input.projectRevision,
        };
      },
    }),
  };
});

let frames: FrameRequestCallback[];

async function runNextFrame() {
  const frame = frames.shift();
  if (!frame) throw new Error('Expected a scheduled animation frame.');
  frame(0);
  await new Promise((resolve) => setTimeout(resolve, 0));
}

function createLease(
  applyFocusedEditorDocument: ReturnType<typeof vi.fn>,
  initialCommittedContentKey: string | null = null,
  initialFocusedResult: AppliedPreviewDocumentResult | null = null,
  applyStageTransformDelta = vi.fn(),
) {
  let applySequence = 0;
  let committedContentKey = initialCommittedContentKey;
  let committedFocusedResult = initialFocusedResult;
  const controller = {
    applyFocusedEditorDocument,
    applyStageTransformDelta,
  } as unknown as EnginePreviewController;
  return {
    leaseId: 'lease-one',
    hostId: 'host-one',
    ownerTabId: 'tab:room:a',
    paneId: 'main',
    mode: 'room',
    wheelPolicy: 'editor-scroll',
    hostGeneration: 1,
    nativeHostGeneration: () => 1,
    transportGeneration: () => 1,
    activeShaderVariant: () => 'glsl-330',
    committedContentKey: () => committedContentKey,
    committedFocusedResult: () => committedFocusedResult,
    commitContent: (key: string | null) => {
      committedContentKey = key;
    },
    commitFocusedResult: (result: AppliedPreviewDocumentResult | null) => {
      committedFocusedResult = result;
    },
    nextFocusedApplySequence: () => ++applySequence,
    subscribeReady: () => () => undefined,
    reveal: vi.fn(),
    conceal: vi.fn(),
    send: <TResult>(command: (value: EnginePreviewController) => Promise<TResult>) =>
      command(controller),
  } satisfies PreviewHostLease;
}

beforeEach(() => {
  frames = [];
  adapterBuild.mockClear();
  vi.stubGlobal('requestAnimationFrame', (callback: FrameRequestCallback) => {
    frames.push(callback);
    return frames.length;
  });
  vi.stubGlobal('cancelAnimationFrame', vi.fn());
});

afterEach(() => {
  vi.unstubAllGlobals();
});

describe('FocusedPreviewFreshnessCoordinator', () => {
  it('retains acknowledged Stage content while a subsequent property edit is applying', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
    };
    const first = { ...appliedResult, kind: 'stage-preview' as const, recordId: 'hall' };
    let completeSecond!: (value: AppliedPreviewDocumentResult) => void;
    const second = new Promise<AppliedPreviewDocumentResult>((resolve) => {
      completeSecond = resolve;
    });
    const apply = vi.fn().mockReturnValue(second);
    const lease = createLease(apply, 'previous-stage-content', first);
    const onLoadingChange = vi.fn();
    const next = { ...first, revision: `sha256:${'1'.repeat(64)}` };
    adapterBuild.mockResolvedValueOnce({
      ...focusedDocument,
      kind: next.kind,
      recordId: next.recordId,
      projectRevision: 2,
      revision: next.revision,
    });
    const submit = (projectRevision: number) =>
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision,
        affectedPaths: ['/'],
        graph: nativeRoomGraph(projectRevision, 'old', projectRevision, {}, 7),
        root: { kind: 'stage-preview', recordId: 'hall' },
        inputs: {},
        lease,
        onLoadingChange,
      });
    try {
      const previousKey = lease.committedContentKey();
      submit(2);
      await runNextFrame();
      await vi.waitFor(() => expect(apply).toHaveBeenCalledTimes(1));
      expect(lease.committedFocusedResult()).toEqual(first);
      expect(lease.committedContentKey()).toBe(previousKey);
      expect(onLoadingChange).toHaveBeenLastCalledWith(true);
      completeSecond(next);
      await vi.waitFor(() => expect(lease.committedFocusedResult()).toEqual(next));
      expect(onLoadingChange).toHaveBeenLastCalledWith(false);
      adapterBuild.mockResolvedValueOnce(null);
      submit(3);
      await runNextFrame();
      expect(onLoadingChange).toHaveBeenLastCalledWith(false);
      expect(lease.committedFocusedResult()).toEqual(next);
    } finally {
      coordinator.dispose();
    }
  });
  function nativeRoomGraph(
    projectRevision: number,
    assetId: string,
    generation = 1,
    sourceRevisions: Record<string, string> = {},
    graphGeneration: number | null = 1,
  ) {
    const room = { kind: 'record' as const, collection: 'rooms', id: 'room-a' };
    const asset = { kind: 'record' as const, collection: 'assets', id: assetId };
    const graph = nativeSemanticGraphSchema.parse({
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      generation,
      workingRevision: projectRevision,
      complete: graphGeneration !== null,
      incompleteOwners: graphGeneration === null ? ['rooms/unrelated'] : [],
      sourceRevisions: { 'project.yaml': `sha256:${'a'.repeat(64)}`, ...sourceRevisions },
      mode: 'full',
      graphGeneration: graphGeneration ?? 1,
      textSourceRevisions: {},
      sourceOwners: Object.fromEntries(
        Object.keys(sourceRevisions).map((path) => [path, [`/assets/${path.split('/').pop()}`]]),
      ),
      nodes: [
        { key: room, keyText: JSON.stringify(room), owningPath: '/rooms/room-a', label: 'Room A' },
        {
          key: asset,
          keyText: JSON.stringify(asset),
          owningPath: `/assets/${assetId}`,
          label: assetId,
        },
      ],
      edges: [
        {
          id: `room:${assetId}`,
          source: room,
          target: asset,
          sourcePath: '/rooms/room-a/data/background/asset/$ref',
          targetPath: `/assets/${assetId}`,
          role: 'room-background',
          facets: ['reference-integrity', 'preview-visual'],
          targetImpactPaths: [`/assets/${assetId}/data/source/path`],
          repair: { kind: 'set-null', path: '/rooms/room-a/data/background/asset' },
        },
      ],
      occurrences: [],
      diagnostics: [],
    });
    return projectNativeGraphForRenderer(graph, 'project-one', projectRevision, {
      readOnlyScopedPreview: graphGeneration === null,
    });
  }

  it.each([
    {
      name: 'certified direct edit',
      graphGeneration: 7,
      paths: ['/stages/hall/data/nodes/0/transform/position/0'],
      reject: false,
      delta: true,
    },
    {
      name: 'missing certificate',
      graphGeneration: null,
      paths: ['/stages/hall/data/nodes/0/transform'],
      reject: false,
      delta: false,
    },
    {
      name: 'advanced graph',
      graphGeneration: 8,
      paths: ['/stages/hall/data/nodes/0/transform'],
      reject: false,
      delta: false,
    },
    {
      name: 'structural edit',
      graphGeneration: 7,
      paths: ['/stages/hall/data/nodes/0'],
      reject: false,
      delta: false,
    },
    {
      name: 'native rejection',
      graphGeneration: 7,
      paths: ['/stages/hall/data/nodes/0/transform'],
      reject: true,
      delta: true,
    },
    {
      name: 'superseded acknowledgment followed by undo to retained content',
      graphGeneration: 7,
      paths: ['/stages/hall/data/nodes/0/transform'],
      reject: false,
      delta: true,
      supersede: true,
    },
  ])(
    'uses the correct preview path for $name',
    async ({ graphGeneration, paths, reject, delta, supersede }) => {
      const coordinator = new FocusedPreviewFreshnessCoordinator();
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space: 'canvas-2d',
          nodes: [{ id: 'sprite', transform: { position: [0, 0, 0] } }],
        },
      };
      const stageResult: AppliedPreviewDocumentResult = {
        disposition: 'applied',
        projectInstanceId: 'project-one',
        kind: 'stage-preview',
        recordId: 'hall',
        revision,
        resourceStageGeneration: 1,
      };
      const applyFull = vi.fn(async (document: FocusedRecordPreviewDocument) => ({
        ...stageResult,
        revision: document.revision,
      }));
      const applyDelta = vi.fn(async (update: StageTransformDelta) => {
        if (reject) throw new Error('stale base');
        if (supersede && update.baseRevision === revision) {
          project.stages.hall!.data.nodes[0]!.transform = { position: [0, 0, 0] };
          submit(3, paths, graphGeneration);
        }
        return { ...stageResult, revision: update.nextRevision };
      });
      const lease = createLease(applyFull, null, null, applyDelta);
      adapterBuild.mockImplementationOnce(async () => ({
        ...focusedDocument,
        kind: 'stage-preview',
        recordId: 'hall',
      }));
      adapterBuild.mockImplementationOnce(async () => ({
        ...focusedDocument,
        kind: 'stage-preview',
        recordId: 'hall',
        revision: supersede ? revision : `sha256:${'1'.repeat(64)}`,
        projectRevision: supersede ? 3 : 2,
      }));
      const submit = (
        projectRevision: number,
        affectedPaths: string[],
        certificate?: number | null,
      ) =>
        coordinator.submit({
          project,
          projectSessionId: '11111111-1111-4111-8111-111111111111',
          projectInstanceId: 'project-one',
          projectRevision,
          affectedPaths,
          graph: nativeRoomGraph(projectRevision, 'old', projectRevision, {}, certificate),
          root: { kind: 'stage-preview', recordId: 'hall' },
          inputs: {},
          lease,
          prepareOverlayRetirement: () => ({
            ids: projectRevision === 2 ? ['drag-1'] : [],
            acknowledge: () => undefined,
          }),
        });
      submit(1, ['/'], 7);
      await runNextFrame();
      expect(applyFull).toHaveBeenCalledTimes(1);
      project.stages.hall!.data.nodes[0]!.transform = { position: [15, 20, 0] };
      submit(2, paths, graphGeneration);
      await runNextFrame();
      if (supersede) {
        await vi.waitFor(() => expect(applyDelta).toHaveBeenCalledTimes(1));
        await runNextFrame();
      }
      await vi.waitFor(() => {
        expect(applyDelta).toHaveBeenCalledTimes(supersede ? 2 : delta ? 1 : 0);
        expect(applyFull).toHaveBeenCalledTimes(delta && !reject ? 1 : 2);
      });
      if (delta)
        expect(applyDelta.mock.calls[0]?.[0]).toMatchObject({
          baseRevision: revision,
          retiredOverlayIds: ['drag-1'],
          transforms: [
            {
              nodeAddress: { compositionInstances: [], terminal: ['sprite'] },
              transform: { position: [15, 20, 0] },
            },
          ],
        });
      coordinator.dispose();
      adapterBuild.mockReset();
    },
  );

  it.each(['ready', 'removed'])(
    'retains Stage transform deltas while a pending video becomes %s',
    async (outcome) => {
      const coordinator = new FocusedPreviewFreshnessCoordinator();
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space: 'canvas-2d',
          nodes: [{ id: 'sprite', transform: { position: [0, 0, 0] } }],
        },
      };
      const result: AppliedPreviewDocumentResult = {
        disposition: 'applied',
        projectInstanceId: 'project-one',
        kind: 'stage-preview',
        recordId: 'hall',
        revision,
        resourceStageGeneration: 1,
      };
      let finish!: (status: { state: string }) => void;
      const videoPreparationStatus = vi.fn(
        () =>
          new Promise<{ state: string }>((resolve) => {
            finish = resolve;
          }),
      );
      let ready = false;
      const picture = `sha256:${'a'.repeat(64)}`;
      const prepare = vi.fn(async (_session: string, workingRevision: number) => ({
        status: 'prepared',
        pendingVideos: ready ? [] : ['clip'],
        failedVideos: [],
        workingRevision,
        resourceRevision: revision,
        fetchPaths: {},
        diagnostics: [],
        document: {
          protocol: 'noveltea.focused-editor-document',
          protocolVersion: 1,
          requestId: 'host',
          applySequence: 1,
          projectInstanceId: 'host-source-proof',
          resourceStageGeneration: 1,
          kind: 'stage-preview',
          recordId: 'hall',
          revision: ready ? picture : revision,
          resourceRevision: revision,
          resources: [],
          data: {},
        },
      }));
      vi.stubGlobal('window', {
        noveltea: { nativeProjectPrepareFocusedWorking: prepare, videoPreparationStatus },
      });
      const applyFull = vi.fn(async () => (ready ? { ...result, revision: picture } : result));
      const applyDelta = vi.fn(async (update: StageTransformDelta) => ({
        ...result,
        revision: update.nextRevision,
      }));
      const lease = createLease(applyFull, null, null, applyDelta);
      const submit = (n: number, affectedPaths: string[]) =>
        coordinator.submit({
          project,
          projectSessionId: '11111111-1111-4111-8111-111111111111',
          projectInstanceId: 'project-one',
          projectRevision: n,
          nativeWorkingRevision: n,
          affectedPaths,
          graph: nativeRoomGraph(n, 'old', n, {}, 7),
          root: { kind: 'stage-preview', recordId: 'hall' },
          inputs: { displayPreference: { mode: 'project' }, sampleTimeMs: null },
          lease,
        });
      try {
        submit(1, ['/']);
        await runNextFrame();
        expect(prepare).toHaveBeenCalledWith(
          '11111111-1111-4111-8111-111111111111',
          1,
          {
            subject: 'stage',
            recordId: 'hall',
            locale: 'en',
            displayPreference: { mode: 'project' },
            previewInputs: { sampleTimeMs: null },
          },
          'glsl-330',
        );
        expect(applyFull).toHaveBeenCalledTimes(1);
        expect(adapterBuild).not.toHaveBeenCalled();
        project.stages.hall!.data.nodes[0]!.transform = { position: [15, 20, 0] };
        submit(2, ['/stages/hall/data/nodes/0/transform/position/0']);
        await runNextFrame();
        await vi.waitFor(() => expect(applyDelta).toHaveBeenCalledTimes(1));
        expect(prepare).toHaveBeenCalledTimes(1);
        expect(applyFull).toHaveBeenCalledTimes(1);
        expect(applyDelta.mock.calls[0]?.[0].baseRevision).toBe(revision);
        expect(videoPreparationStatus).toHaveBeenCalledTimes(1);
        ready = true;
        if (outcome === 'removed') {
          project.stages.hall!.data.nodes = [];
          submit(3, ['/stages/hall/data/nodes']);
          await runNextFrame();
          expect(prepare.mock.calls.at(-1)?.[1]).toBe(3);
          finish({ state: 'ready' });
          await new Promise((resolve) => setTimeout(resolve, 0));
          expect(frames).toHaveLength(0);
          expect(applyFull).toHaveBeenCalledTimes(2);
          return;
        }
        finish({ state: 'ready' });
        await vi.waitFor(() => expect(frames).toHaveLength(1));
        await runNextFrame();
        expect(prepare.mock.calls.at(-1)?.[1]).toBe(2);
        expect(lease.committedFocusedResult()?.revision).toBe(picture);
        expect(applyDelta).toHaveBeenCalledTimes(1);
        expect(project.stages.hall!.data.nodes[0]!.transform?.position).toEqual([15, 20, 0]);
      } finally {
        coordinator.dispose();
      }
    },
  );

  it.each(['delta', 'full'] as const)(
    'retires only the dispatched overlay prefix when a newer revision supersedes an in-flight %s',
    async (firstPath) => {
      const coordinator = new FocusedPreviewFreshnessCoordinator();
      const project = createAuthoringProject();
      project.stages.hall = {
        id: 'hall',
        label: 'Hall',
        data: {
          kind: 'stage',
          space: 'canvas-2d',
          nodes: [{ id: 'sprite', transform: { position: [0, 0, 0] } }],
        },
      };
      const result = {
        disposition: 'applied' as const,
        projectInstanceId: 'project-one',
        kind: 'stage-preview' as const,
        recordId: 'hall',
        revision,
        resourceStageGeneration: 1,
      };
      const onApplied = vi.fn();
      let overlays = ['drag-1', 'drag-2'];
      let finishFirst!: () => void;
      const gate = new Promise<void>((resolve) => {
        finishFirst = resolve;
      });
      const nextRevision = `sha256:${'1'.repeat(64)}` as const;
      const applyFull = vi.fn(async (document: FocusedRecordPreviewDocument) => {
        if (document.projectRevision === 2) await gate;
        return { ...result, revision: document.revision };
      });
      const applyDelta = vi.fn(async (delta: StageTransformDelta) => {
        if (delta.baseRevision === revision) await gate;
        // Model the native prefix check; a double-retired ID is not valid.
        expect(delta.retiredOverlayIds).toEqual(overlays.slice(0, delta.retiredOverlayIds.length));
        return { ...result, revision: delta.nextRevision };
      });
      const lease = createLease(applyFull, null, null, applyDelta);
      adapterBuild.mockImplementation(async (input: { projectRevision: number }) => ({
        ...focusedDocument,
        kind: 'stage-preview',
        recordId: 'hall',
        projectRevision: input.projectRevision,
        revision: input.projectRevision === 1 ? revision : nextRevision,
      }));
      const submit = (n: number, paths: string[]) => {
        project.stages.hall!.data.nodes[0]!.transform = { position: [n * 10, 0, 0] };
        coordinator.submit({
          project,
          projectSessionId: '11111111-1111-4111-8111-111111111111',
          projectInstanceId: 'project-one',
          projectRevision: n,
          affectedPaths: paths,
          graph: nativeRoomGraph(n, 'old', n, {}, 7),
          root: { kind: 'stage-preview', recordId: 'hall' },
          inputs: {},
          lease,
          onApplied,
          prepareOverlayRetirement: (workingRevision) => {
            const ids = overlays.filter((id) =>
              id === 'drag-1' ? workingRevision >= 2 : workingRevision >= 3,
            );
            return {
              ids,
              acknowledge: () => {
                overlays = overlays.filter((id) => !ids.includes(id));
              },
            };
          },
        });
      };
      const transformPath = '/stages/hall/data/nodes/0/transform';
      try {
        submit(1, ['/']);
        await runNextFrame();
        submit(2, [firstPath === 'delta' ? transformPath : '/stages/hall/data/nodes/0']);
        await runNextFrame();
        await vi.waitFor(() => {
          expect(firstPath === 'delta' ? applyDelta : applyFull).toHaveBeenCalledTimes(
            firstPath === 'delta' ? 1 : 2,
          );
        });
        submit(3, [transformPath]);
        finishFirst();
        await vi.waitFor(() => expect(overlays).toEqual(['drag-2']));
        expect(onApplied).toHaveBeenCalledTimes(1);
        await runNextFrame();
        await vi.waitFor(() => expect(overlays).toEqual([]));
        expect(applyFull).toHaveBeenCalledTimes(firstPath === 'delta' ? 1 : 2);
        expect(applyDelta.mock.calls.at(-1)?.[0].retiredOverlayIds).toEqual(['drag-2']);
        expect(onApplied).toHaveBeenCalledTimes(2);
      } finally {
        coordinator.dispose();
        adapterBuild.mockReset();
      }
    },
  );

  it('retires coalesced gestures even when their net transform equals the resident document', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const project = createAuthoringProject();
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'sprite', transform: { position: [0, 0, 0] } }],
      },
    };
    const result = {
      disposition: 'unchanged' as const,
      projectInstanceId: 'project-one',
      kind: 'stage-preview' as const,
      recordId: 'hall',
      revision,
      resourceStageGeneration: 1,
    };
    const full = vi.fn(async () => result);
    const lease = createLease(full);
    const acknowledge = vi.fn();
    adapterBuild.mockImplementation(async (input: { projectRevision: number }) => ({
      ...focusedDocument,
      kind: 'stage-preview',
      recordId: 'hall',
      projectRevision: input.projectRevision,
    }));
    const submit = (n: number) =>
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: n,
        affectedPaths: ['/stages/hall/data/nodes/0/transform'],
        graph: nativeRoomGraph(n, 'old', n, {}, 7),
        root: { kind: 'stage-preview', recordId: 'hall' },
        inputs: {},
        lease,
        prepareOverlayRetirement: () =>
          n === 3 ? { ids: ['one', 'two'], acknowledge } : undefined,
      });
    try {
      submit(1);
      await runNextFrame();
      submit(3);
      await runNextFrame();
      await vi.waitFor(() => expect(acknowledge).toHaveBeenCalledTimes(1));
      expect(full).toHaveBeenCalledTimes(2);
      expect(full).toHaveBeenLastCalledWith(expect.objectContaining({ revision }), 2, [
        'one',
        'two',
      ]);
    } finally {
      coordinator.dispose();
      adapterBuild.mockReset();
    }
  });

  it('invalidates native Room closure using both prior and new edges, but not unrelated Assets', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const project = createAuthoringProject();
    const original = nativeRoomGraph(1, 'old');
    const rewired = nativeRoomGraph(2, 'new');
    const submit = (
      projectRevision: number,
      graph: ReturnType<typeof nativeRoomGraph>,
      previousGraph: ReturnType<typeof nativeRoomGraph> | null,
      affectedPaths: string[],
    ) => {
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision,
        affectedPaths,
        graph,
        previousGraph,
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });
    };
    submit(1, original, null, ['/']);
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(1);
    submit(2, rewired, original, ['/assets/other/data/source/path']);
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(1);
    submit(2, rewired, original, ['/assets/old/data/source/path']);
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(2);
    coordinator.dispose();
  });

  it('rebuilds the focused native Room on physical source generation changes without Project edits', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const project = createAuthoringProject();
    const submit = (graph: ReturnType<typeof nativeRoomGraph>) =>
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        affectedPaths: [],
        graph,
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });
    submit(nativeRoomGraph(1, 'old', 1));
    await runNextFrame();
    submit(nativeRoomGraph(1, 'old', 2));
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(2);
    coordinator.dispose();
  });

  it('ignores unrelated physical source generations but rebuilds on linked source edits', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const project = createAuthoringProject();
    const submit = (generation: number, revisions: Record<string, string>) =>
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        affectedPaths: ['/'], // Stale mutation publication, not a source change set.
        graph: nativeRoomGraph(1, 'old', generation, revisions),
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });
    submit(1, { old: 'v1', other: 'v1' });
    await runNextFrame();
    submit(2, { old: 'v1', other: 'v2' });
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(1);
    // Compare against the last applied generation (1), not skipped generation 2.
    submit(3, { old: 'v2', other: 'v2' });
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(2);
    coordinator.dispose();
  });

  it('rebuilds conservatively when a changed physical source lacks native ownership evidence', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const project = createAuthoringProject();
    for (const [generation, revision] of [
      [1, 'v1'],
      [2, 'v2'],
    ] as const) {
      const original = nativeRoomGraph(1, 'old', generation, { unknown: revision });
      const withoutOwnership = projectNativeGraphForRenderer(
        nativeSemanticGraphSchema.parse({ ...original.nativeGraph, sourceOwners: {} }),
        'project-one',
        1,
      );
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        affectedPaths: [],
        graph: withoutOwnership,
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });
      await runNextFrame();
    }
    expect(adapterBuild).toHaveBeenCalledTimes(2);
    coordinator.dispose();
  });

  it('invalidates a focused Room through a transitive Layout stylesheet resource', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const project = createAuthoringProject();
    const layout = { kind: 'record' as const, collection: 'layouts', id: 'menu' };
    const submit = (generation: number, revision: string) => {
      const base = nativeRoomGraph(1, 'style', generation, { style: revision });
      const asset = { kind: 'record' as const, collection: 'assets', id: 'style' };
      const graph = projectNativeGraphForRenderer(
        nativeSemanticGraphSchema.parse({
          ...base.nativeGraph,
          nodes: [
            ...base.nativeGraph.nodes,
            {
              key: layout,
              keyText: JSON.stringify(layout),
              owningPath: '/layouts/menu',
              label: 'Menu',
            },
          ],
          edges: [
            {
              ...base.nativeGraph.edges[0],
              id: 'room-to-layout',
              target: layout,
              targetPath: '/layouts/menu',
              targetImpactPaths: ['/layouts/menu/data/rml'],
              facets: ['preview-ui'],
            },
            {
              ...base.nativeGraph.edges[0],
              id: 'layout-to-style',
              source: layout,
              target: asset,
              targetPath: '/assets/style',
              facets: ['resource', 'preview-ui'],
              targetImpactPaths: ['/assets/style/data/source/path'],
            },
          ],
          sourceOwners: { style: ['/assets/style'] },
        }),
        'project-one',
        1,
      );
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        affectedPaths: [],
        graph,
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });
    };
    submit(1, 'v1');
    await runNextFrame();
    submit(2, 'v2');
    await runNextFrame();
    expect(adapterBuild).toHaveBeenCalledTimes(2);
    coordinator.dispose();
  });
  it('reuses retained committed content and its native resolution after a coordinator remount', async () => {
    const applyFocusedEditorDocument = vi.fn().mockResolvedValue(appliedResult);
    const lease = createLease(
      applyFocusedEditorDocument,
      `focused:project-one:room-preview:room-a:${revision}:glsl-330`,
      appliedResult,
    );
    const coordinator = new FocusedPreviewFreshnessCoordinator();

    coordinator.submit({
      project: createAuthoringProject(),
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-one',
      projectRevision: 1,
      affectedPaths: ['/'],
      graph: null,
      root: { kind: 'room-preview', recordId: 'room-a' },
      inputs: { displayPreference: { mode: 'project' } },
      lease,
    });

    await runNextFrame();

    expect(applyFocusedEditorDocument).not.toHaveBeenCalled();
    expect(lease.reveal).toHaveBeenCalledTimes(1);
  });

  it('rejects an equivalent resubmission before rebuilding focused preview content', async () => {
    const applyFocusedEditorDocument = vi.fn().mockResolvedValue(appliedResult);
    const lease = createLease(applyFocusedEditorDocument);
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const project = createAuthoringProject();
    const submit = () =>
      coordinator.submit({
        project,
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        affectedPaths: ['/'],
        graph: null,
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease,
      });

    submit();
    await runNextFrame();
    submit();
    await runNextFrame();

    expect(adapterBuild).toHaveBeenCalledTimes(1);
    expect(applyFocusedEditorDocument).toHaveBeenCalledTimes(1);
  });

  it('does not reuse committed content from another project instance', async () => {
    const applyFocusedEditorDocument = vi.fn().mockResolvedValue({
      ...appliedResult,
      projectInstanceId: 'project-two',
    });
    const lease = createLease(
      applyFocusedEditorDocument,
      `focused:project-one:room-preview:room-a:${revision}:glsl-330`,
    );
    const coordinator = new FocusedPreviewFreshnessCoordinator();

    coordinator.submit({
      project: createAuthoringProject(),
      projectSessionId: '22222222-2222-4222-8222-222222222222',
      projectInstanceId: 'project-two',
      projectRevision: 1,
      affectedPaths: ['/'],
      graph: null,
      root: { kind: 'room-preview', recordId: 'room-a' },
      inputs: { displayPreference: { mode: 'project' } },
      lease,
    });

    await runNextFrame();

    expect(applyFocusedEditorDocument).toHaveBeenCalledTimes(1);
    expect(lease.reveal).toHaveBeenCalledTimes(1);
  });

  it('routes an acknowledged Room through native preparation without the legacy builder', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const prepare = vi.fn(async (_session: string, workingRevision: number) => ({
      status: 'prepared',
      pendingVideos: [],
      failedVideos: [],
      workingRevision,
      resourceRevision: revision,
      fetchPaths: {},
      diagnostics: [],
      document: {
        protocol: 'noveltea.focused-editor-document',
        protocolVersion: 1,
        requestId: 'host',
        applySequence: 1,
        projectInstanceId: 'host-source-proof',
        resourceStageGeneration: 1,
        kind: 'room-preview',
        recordId: 'room-a',
        revision,
        resourceRevision: revision,
        resources: [],
        data: {},
      },
    }));
    vi.stubGlobal('window', { noveltea: { nativeProjectPrepareFocusedWorking: prepare } });
    const applyFull = vi.fn().mockResolvedValue(appliedResult);
    try {
      coordinator.submit({
        project: createAuthoringProject(),
        projectSessionId: '11111111-1111-4111-8111-111111111111',
        projectInstanceId: 'project-one',
        projectRevision: 1,
        nativeWorkingRevision: 1,
        affectedPaths: ['/'],
        graph: nativeRoomGraph(1, 'old', 1, {}, 7),
        root: { kind: 'room-preview', recordId: 'room-a' },
        inputs: { displayPreference: { mode: 'project' } },
        lease: createLease(applyFull),
      });
      await runNextFrame();
      expect(prepare).toHaveBeenCalledWith(
        '11111111-1111-4111-8111-111111111111',
        1,
        {
          subject: 'room',
          recordId: 'room-a',
          locale: 'en',
          displayPreference: { mode: 'project' },
          previewInputs: {},
        },
        'glsl-330',
      );
      expect(applyFull).toHaveBeenCalledTimes(1);
      expect(adapterBuild).not.toHaveBeenCalled();
    } finally {
      coordinator.dispose();
    }
  });

  it('returns the native Room resolution while keeping a semantic-only focused host concealed', async () => {
    const applyFocusedEditorDocument = vi.fn().mockResolvedValue(appliedResult);
    const lease = createLease(applyFocusedEditorDocument);
    const onApplied = vi.fn();
    const coordinator = new FocusedPreviewFreshnessCoordinator();

    coordinator.submit({
      project: createAuthoringProject(),
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-one',
      projectRevision: 1,
      affectedPaths: ['/'],
      graph: null,
      root: { kind: 'room-preview', recordId: 'room-a' },
      inputs: { displayPreference: { mode: 'project' } },
      lease,
      onApplied,
      revealOnApplied: false,
    });

    await runNextFrame();

    expect(onApplied).toHaveBeenCalledWith(appliedResult);
    expect(lease.conceal).toHaveBeenCalledTimes(1);
    expect(lease.reveal).not.toHaveBeenCalled();
  });

  it('does not report a failed build after its preview request was superseded', async () => {
    const coordinator = new FocusedPreviewFreshnessCoordinator();
    const lease = createLease(vi.fn().mockResolvedValue(appliedResult));
    const failed = vi.fn();
    let rejectOld!: (reason: Error) => void;
    adapterBuild.mockImplementationOnce(
      () =>
        new Promise((_, reject) => {
          rejectOld = reject;
        }),
    );
    const base = {
      project: createAuthoringProject(),
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-one',
      projectRevision: 1,
      affectedPaths: ['/'],
      graph: null,
      root: { kind: 'room-preview' as const, recordId: 'room-a' },
      inputs: {},
      lease,
      reportBuildFailure: failed,
    };
    coordinator.submit(base);
    await runNextFrame();
    coordinator.submit({ ...base, projectRevision: 2 });
    rejectOld(new Error('stale native Project session'));
    await new Promise((resolve) => setTimeout(resolve, 0));
    expect(failed).not.toHaveBeenCalled();
    await runNextFrame();
    expect(failed).not.toHaveBeenCalled();
    coordinator.dispose();
  });

  it('reports a current apply failure without retrying the same document every frame', async () => {
    const applyFocusedEditorDocument = vi.fn().mockRejectedValue(new Error('native apply failed'));
    const reportBuildFailure = vi.fn();
    const coordinator = new FocusedPreviewFreshnessCoordinator();

    coordinator.submit({
      project: createAuthoringProject(),
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-one',
      projectRevision: 1,
      affectedPaths: ['/'],
      graph: null,
      root: { kind: 'room-preview', recordId: 'room-a' },
      inputs: { displayPreference: { mode: 'project' } },
      lease: createLease(applyFocusedEditorDocument),
      reportBuildFailure,
    });

    await runNextFrame();

    expect(applyFocusedEditorDocument).toHaveBeenCalledTimes(1);
    expect(reportBuildFailure).toHaveBeenCalledWith('native apply failed');
    expect(frames).toHaveLength(0);
  });
});
