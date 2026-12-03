import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { useEffect } from 'react';
import { StageEditor } from '@/editors/stages/StageEditor';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import { applyJsonPatch } from '@/project/json-patch';
import { getJsonAtPointer } from '@/project/json-pointer';
import { toJsonValue } from '@/project/json-value';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import type {
  StageViewportEditConfig,
  StageViewportDragEvent,
  ViewportTransform,
} from '../../shared/preview-protocol';
import type { AppliedPreviewDocumentResult } from '../../shared/focused-preview-contracts';
import type { PreviewHostLease } from '@/preview/preview-host-pool';

const host = vi.hoisted(() => ({
  configure: vi
    .fn<(config: StageViewportEditConfig | null) => Promise<void>>()
    .mockResolvedValue(undefined),
  finish: vi.fn().mockResolvedValue(undefined),
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  const lease = {
    leaseId: 'stage-lease',
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setStageViewportEdit: host.configure,
        finishStageViewportDrag: host.finish,
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      onLease,
      onFocusedDocumentApplied,
    }: {
      onLease: (lease: PreviewHostLease) => void;
      onFocusedDocumentApplied: (result: AppliedPreviewDocumentResult) => void;
    }) => {
      const project = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease(lease);
      }, [onLease]);
      useEffect(() => {
        onFocusedDocumentApplied({
          disposition: 'applied',
          kind: 'stage-preview',
          recordId: 'hall',
          projectInstanceId: project!,
          revision: `sha256:${revision.toString(16).padStart(64, '0')}`,
          resourceStageGeneration: revision,
        });
      }, [onFocusedDocumentApplied, project, revision]);
      return <div>Native preview</div>;
    },
  };
});

const session = '5b33af83-d804-444c-b0dc-e8f10e4d03a0';
const pointer = '/stages/hall/data/nodes/0/transform/position';
const tab = {
  id: 'tab:stage-detail:stages:hall',
  title: 'Hall',
  editorType: 'stage-detail',
  resource: {
    kind: 'record' as const,
    stableId: 'record:stages:hall',
    collection: 'stages',
    entityId: 'hall',
  },
};

describe('Stage editor viewport command boundary', () => {
  beforeEach(() => {
    host.configure.mockClear();
    host.finish.mockClear();
    const project = createAuthoringProject({ id: 'native-command', name: 'Stage fixture' });
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'sprite', transform: { position: [0, 0, 0] } }],
      },
    };
    let nativeDocument = toJsonValue(project);
    useProjectStore.getState().clearProject();
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: nativeDocument,
        savedDocument: nativeDocument,
        projectPath: '/fixture/native-command',
        projectFilePath: '/fixture/native-command/project.yaml',
        projectSessionId: session,
        scriptSourcePaths: {},
      }),
    ).toBe(true);
    useCommandStore.getState().resetCommandHistory();
    useCommandStore.getState().enableNativeCommandMode(0);
    Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
      configurable: true,
      writable: true,
      value: vi.fn(async (_session, revision, patches) => {
        nativeDocument = applyJsonPatch(nativeDocument, patches).document;
        const record = getJsonAtPointer(nativeDocument, '/stages/hall');
        const snapshot = {
          workingRevision: revision + 1,
          diskSourceRevision: 'sha256:' + '0'.repeat(64),
          source: record,
          normalized: record,
          dirtyPatches: [],
          dirty: true,
          valid: true,
          diagnostics: [],
        };
        return {
          accepted: true,
          error: '',
          affectedRecords: ['stages/hall'],
          snapshot: { ...snapshot, recordSnapshots: { 'stages/hall': snapshot } },
          diagnosticsAdded: [],
          diagnosticsRemoved: [],
        };
      }),
    });
  });

  afterEach(() => {
    cleanup();
    Reflect.deleteProperty(window.noveltea, 'nativeProjectPatch');
    useProjectStore.getState().clearProject();
    useCommandStore.getState().resetCommandHistory();
  });

  async function editConfiguration() {
    await waitFor(() =>
      expect(host.configure.mock.calls.at(-1)?.[0]?.nodePath).toEqual(['sprite']),
    );
    return host.configure.mock.calls.at(-1)![0]!;
  }

  function emit(
    config: StageViewportEditConfig,
    dragId: string,
    event:
      | Pick<Extract<StageViewportDragEvent, { phase: 'begin' | 'cancel' }>, 'phase'>
      | { phase: 'update' | 'release'; position: [number, number, number] }
      | { phase: 'update' | 'release'; transform: ViewportTransform },
  ) {
    dispatchStageViewportEvent(config.routeId, {
      version: 1,
      type: 'stage-viewport-drag',
      configurationId: config.configurationId,
      routeId: config.routeId,
      dragId,
      ...event,
    });
  }

  it('streams Inspector readouts, commits release once and cancels before history Undo', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Edit' }));
    const config = await editConfiguration();
    act(() => {
      emit(config, 'one', { phase: 'begin' });
      emit(config, 'one', { phase: 'update', position: [30, 40, 0] });
    });
    expect(screen.getByText('30, 40, 0')).toBeTruthy();
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    await act(async () => emit(config, 'one', { phase: 'release', position: [30, 40, 0] }));
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([30, 40, 0]),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
    const current = await editConfiguration();
    expect(current.configurationId).not.toBe(config.configurationId);
    act(() => emit(current, 'two', { phase: 'begin' }));
    act(() => emit(current, 'two', { phase: 'update', position: [99, 99, 0] }));
    await act(async () => {
      const undo = useCommandStore.getState().undoAsync();
      emit(current, 'two', { phase: 'release', position: [99, 99, 0] });
      expect((await undo).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).toHaveBeenCalledTimes(2);
    expect(useCommandStore.getState().history.entries).toHaveLength(1);
  });

  it('rejects a release when the native working revision changes during the gesture', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Edit' }));
    const config = await editConfiguration();
    act(() => emit(config, 'stale', { phase: 'begin' }));
    // Simulate native reconciliation advancing its working revision before
    // the old gesture's pointer release reaches the renderer.
    act(() => {
      useCommandStore.setState({ nativeWorkingRevision: 1 });
      emit(config, 'stale', { phase: 'release', position: [99, 99, 0] });
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, pointer)).toEqual([0, 0, 0]);
    expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
    expect(useCommandStore.getState().history.entries).toHaveLength(0);
  });

  it('creates root and child nodes, removes only the authored subtree, and undoes removal', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'Edit' }));
    const nodes = () =>
      getJsonAtPointer(useProjectStore.getState().document, '/stages/hall/data/nodes');
    fireEvent.click(screen.getByRole('button', { name: 'Add root' }));
    await waitFor(() => expect(nodes()).toMatchObject([{ id: 'sprite' }, { id: 'group' }]));
    await waitFor(() =>
      expect(screen.getByRole('button', { name: 'group' })).toHaveAttribute('aria-pressed', 'true'),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Add child' }));
    await waitFor(() =>
      expect(nodes()).toMatchObject([
        { id: 'sprite' },
        { id: 'group', children: [{ id: 'group' }] },
      ]),
    );
    fireEvent.click(screen.getAllByRole('button', { name: 'group' })[0]!);
    fireEvent.click(screen.getByRole('button', { name: 'Remove node' }));
    await waitFor(() => expect(nodes()).toMatchObject([{ id: 'sprite' }]));
    await act(async () => {
      await useCommandStore.getState().undoAsync();
    });
    expect(nodes()).toMatchObject([{ id: 'sprite' }, { id: 'group', children: [{ id: 'group' }] }]);
  });

  it('commits rotation and scale as independent undoable local transform changes', async () => {
    render(<StageEditor tab={tab} />);
    fireEvent.click(screen.getByRole('button', { name: 'sprite' }));
    fireEvent.click(screen.getByRole('button', { name: 'Edit' }));
    fireEvent.click(screen.getByRole('button', { name: 'rotate' }));
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.tool).toBe('rotate'));
    const rotation = await editConfiguration();
    act(() => emit(rotation, 'rotate', { phase: 'begin' }));
    await act(async () =>
      emit(rotation, 'rotate', { phase: 'release', transform: { rotationDeg: [0, 0, 45] } }),
    );
    const transform = '/stages/hall/data/nodes/0/transform';
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
        position: [0, 0, 0],
        rotationDeg: [0, 0, 45],
      }),
    );
    fireEvent.click(screen.getByRole('button', { name: 'scale' }));
    await waitFor(() => expect(host.configure.mock.calls.at(-1)?.[0]?.tool).toBe('scale'));
    const scale = await editConfiguration();
    act(() => emit(scale, 'scale', { phase: 'begin' }));
    await act(async () =>
      emit(scale, 'scale', { phase: 'release', transform: { scale: [2, 3, 1] } }),
    );
    await waitFor(() =>
      expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
        position: [0, 0, 0],
        rotationDeg: [0, 0, 45],
        scale: [2, 3, 1],
      }),
    );
    expect(useCommandStore.getState().history.entries).toHaveLength(2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(getJsonAtPointer(useProjectStore.getState().document, transform)).toEqual({
      position: [0, 0, 0],
      rotationDeg: [0, 0, 45],
    });
  });
});
