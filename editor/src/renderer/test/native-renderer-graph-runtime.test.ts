import { afterEach, describe, expect, it, vi } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { toJsonValue } from '../project/json-value';
import { useProjectStore } from '../project/project-store';
import { useCommandStore } from '../commands/command-store';
import { startAuthoringDependencyGraphService } from '../project/authoring-dependency-graph-runtime';
import { nativeRendererGraphService } from '../project/native-authoring-graph-runtime';
import type {
  NativeSemanticGraph,
  NativeSemanticGraphDelta,
} from '../../main/services/native-authoring-worker-contract';

const session = 'bb974e72-e2dd-43c4-b0ee-3c3b616d7418';
function nativeGraph(revision: number): NativeSemanticGraph {
  return {
    projectSessionId: session,
    generation: 2,
    workingRevision: revision,
    complete: true,
    incompleteOwners: [] as string[],
    sourceRevisions: { 'project.yaml': 'sha256:' + 'a'.repeat(64) },
    mode: 'full' as const,
    graphGeneration: 1,
    textSourceRevisions: {},
    sourceOwners: {},
    nodes: [],
    edges: [],
    occurrences: [],
    diagnostics: [],
  };
}

function openNative() {
  const project = toJsonValue(
    createAuthoringProject({ id: 'native-graph-test', name: 'Native graph' }),
  );
  expect(
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/tmp/native-graph-test',
      projectFilePath: '/tmp/native-graph-test/project.yaml',
      projectSessionId: session,
      scriptSourcePaths: {},
    }),
  ).toBe(true);
  useCommandStore.getState().resetCommandHistory();
  useCommandStore.getState().enableNativeCommandMode(0);
}

afterEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  vi.restoreAllMocks();
});

describe('admitted native renderer graph lifecycle', () => {
  it('advances an acknowledged unchanged graph synchronously without IPC or replacing its indexes', async () => {
    openNative();
    const read = vi.fn(async () => nativeGraph(0));
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: read,
    });
    const stop = startAuthoringDependencyGraphService();
    try {
      await nativeRendererGraphService.refresh();
      const prior = nativeRendererGraphService.currentSnapshot()!;
      read.mockClear();
      useCommandStore.setState({ nativeMutationPending: true });
      useProjectStore.setState({ projectRevision: prior.projectRevision + 1 });
      useCommandStore.setState({
        nativeMutationPending: false,
        nativeWorkingRevision: 1,
        nativeProjectionRevision: prior.projectRevision + 1,
        nativeGraphPatchProof: {
          sessionId: session,
          instanceId: prior.projectInstanceId,
          projectRevision: prior.projectRevision + 1,
          baseWorkingRevision: 0,
          workingRevision: 1,
          proof: { graphGeneration: 1, graphComplete: true, incompleteOwners: [] },
        },
      });
      const current = nativeRendererGraphService.currentSnapshot()!;
      expect(current?.projectRevision).toBe(prior.projectRevision + 1);
      expect(current?.nativeGraph.workingRevision).toBe(1);
      expect(current?.graph).toBe(prior.graph);
      expect(nativeRendererGraphService.previewSnapshot()).toBe(current);
      expect(nativeRendererGraphService.deletionSnapshot('rooms', 'foyer')).toBe(current);
      await Promise.resolve();
      expect(read).not.toHaveBeenCalled();
    } finally {
      stop();
    }
  });
  it('uses the last admitted generation for delta and unchanged replies', async () => {
    openNative();
    const node = {
      key: { kind: 'record' as const, collection: 'rooms', id: 'foyer' },
      keyText: '{"kind":"record","collection":"rooms","id":"foyer"}',
      owningPath: '/rooms/foyer',
      label: 'Foyer',
    };
    const renamed = { ...node, label: 'Renamed' };
    const delta: NativeSemanticGraphDelta = {
      mode: 'delta',
      projectSessionId: session,
      generation: 2,
      workingRevision: 1,
      graphGeneration: 2,
      baseGraphGeneration: 1,
      complete: true,
      incompleteOwners: [],
      nodes: { removed: [node], added: [renamed] },
      edges: { removed: [], added: [] },
      occurrences: { removed: [], added: [] },
      diagnostics: { removed: [], added: [] },
      sourceRevisions: { removed: [], upserted: {} },
      textSourceRevisions: { removed: [], upserted: {} },
      sourceOwners: { removed: [], upserted: {} },
    };
    const read = vi.fn(async (_session: string, revision: number, known?: number) =>
      known === 2
        ? {
            mode: 'unchanged' as const,
            projectSessionId: session,
            generation: 2,
            workingRevision: revision,
            graphGeneration: 2,
          }
        : known === 1 && revision === 1
          ? delta
          : { ...nativeGraph(revision), nodes: [node] },
    );
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: read,
    });
    const stop = startAuthoringDependencyGraphService();
    try {
      await nativeRendererGraphService.refresh();
      useCommandStore.setState({ nativeWorkingRevision: 1 });
      await nativeRendererGraphService.refresh();
      expect(read).toHaveBeenCalledWith(session, 1, 1);
      const current = nativeRendererGraphService.currentSnapshot()!;
      expect([...current.graph.nodesByKey.values()]).toMatchObject([{ label: 'Renamed' }]);
      expect(current.nativeGraph.nodes).toEqual([renamed]);
      await nativeRendererGraphService.refresh();
      expect(read).toHaveBeenCalledWith(session, 1, 2);
      expect(nativeRendererGraphService.currentSnapshot()?.graph).toBe(current.graph);
      expect(nativeRendererGraphService.currentSnapshot()?.graphRevision).toBeGreaterThan(
        current.graphRevision,
      );
    } finally {
      stop();
    }
  });
  it('revokes the zero-IPC proof when a watcher refresh arrives during a mutation', async () => {
    openNative();
    const read = vi.fn(async (_session: string, revision: number, known?: number) =>
      known === 1
        ? {
            mode: 'unchanged' as const,
            projectSessionId: session,
            generation: 2,
            workingRevision: revision,
            graphGeneration: 1,
          }
        : nativeGraph(revision),
    );
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: read,
    });
    const stop = startAuthoringDependencyGraphService();
    try {
      await nativeRendererGraphService.refresh();
      const prior = nativeRendererGraphService.currentSnapshot()!;
      read.mockClear();
      useCommandStore.setState({ nativeMutationPending: true });
      await nativeRendererGraphService.refresh();
      useProjectStore.setState({ projectRevision: prior.projectRevision + 1 });
      useCommandStore.setState({
        nativeMutationPending: false,
        nativeWorkingRevision: 1,
        nativeProjectionRevision: prior.projectRevision + 1,
        nativeGraphPatchProof: {
          sessionId: session,
          instanceId: prior.projectInstanceId,
          projectRevision: prior.projectRevision + 1,
          baseWorkingRevision: 0,
          workingRevision: 1,
          proof: { graphGeneration: 1, graphComplete: true, incompleteOwners: [] },
        },
      });
      expect(nativeRendererGraphService.currentSnapshot()).toBeNull();
      expect(nativeRendererGraphService.displayedSnapshot()).toBe(prior);
      await vi.waitFor(() =>
        expect(nativeRendererGraphService.currentSnapshot()?.nativeGraph.workingRevision).toBe(1),
      );
      expect(read).toHaveBeenCalledExactlyOnceWith(session, 1, 1);
      expect(nativeRendererGraphService.currentSnapshot()?.graph).toBe(prior.graph);
      expect(nativeRendererGraphService.currentSnapshot()?.graphRevision).toBeGreaterThan(
        prior.graphRevision,
      );
    } finally {
      stop();
    }
  });
  it('retains presentation evidence across pending mutations without exposing it for commands or other projects', async () => {
    openNative();
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: vi.fn(async () => nativeGraph(0)),
    });
    const stop = startAuthoringDependencyGraphService();
    try {
      await nativeRendererGraphService.refresh();
      const shown = nativeRendererGraphService.displayedSnapshot();
      expect(shown).not.toBeNull();
      expect(nativeRendererGraphService.currentSnapshot()).toBe(shown);

      useCommandStore.setState({ nativeMutationPending: true });
      expect(nativeRendererGraphService.currentSnapshot()).toBeNull();
      expect(nativeRendererGraphService.displayedSnapshot()).toBe(shown);

      useProjectStore.getState().clearProject();
      expect(nativeRendererGraphService.displayedSnapshot()).toBeNull();
    } finally {
      stop();
    }
  });
  it('never builds the TypeScript semantic graph and accepts only the latest working revision', async () => {
    openNative();
    let resolveOlder!: (value: ReturnType<typeof nativeGraph>) => void;
    const older = new Promise<ReturnType<typeof nativeGraph>>((resolve) => {
      resolveOlder = resolve;
    });
    const read = vi.fn((_id: string, revision: number) =>
      revision === 0 ? older : Promise.resolve(nativeGraph(revision)),
    );
    Object.defineProperty(window.noveltea, 'nativeProjectSemanticGraph', {
      configurable: true,
      value: read,
    });
    const stop = startAuthoringDependencyGraphService();
    try {
      const oldQuery = nativeRendererGraphService.refresh();
      // The reply for working revision 0 must not overwrite the current one.
      useCommandStore.setState({ nativeWorkingRevision: 1 });
      const currentQuery = nativeRendererGraphService.refresh();
      await currentQuery;
      resolveOlder(nativeGraph(0));
      await oldQuery;
      expect(nativeRendererGraphService.currentSnapshot()?.nativeGraph.workingRevision).toBe(1);
      expect(read).toHaveBeenCalledWith(session, 1);
      // A refresh that is incomplete must remove the previously usable graph.
      read.mockImplementation(() =>
        Promise.resolve({
          ...nativeGraph(1),
          complete: false,
          incompleteOwners: ['rooms/missing'],
        }),
      );
      await nativeRendererGraphService.refresh();
      expect(nativeRendererGraphService.currentSnapshot()).toBeNull();
      expect(nativeRendererGraphService.previewSnapshot()?.nativeGraph.incompleteOwners).toEqual([
        'rooms/missing',
      ]);
      expect(nativeRendererGraphService.error()).toContain('incomplete');
      // Incomplete physical/localization or Project-global evidence must not
      // enable even a read-only preview of unrelated records.
      read.mockImplementation(() =>
        Promise.resolve({
          ...nativeGraph(1),
          complete: false,
          incompleteOwners: ['i18n/messages.yaml'],
        }),
      );
      await nativeRendererGraphService.refresh();
      expect(nativeRendererGraphService.currentSnapshot()).toBeNull();
      expect(nativeRendererGraphService.previewSnapshot()).toBeNull();
    } finally {
      stop();
    }
  });
});
