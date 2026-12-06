import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { useEffect } from 'react';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { RoomEditor } from '@/editors/rooms/RoomEditor';
import { RoomNativeViewport } from '@/editors/rooms/RoomNativeViewport';
import {
  hasReleasedSpeculativeGestures,
  flushSpeculativeGestures,
} from '@/commands/speculative-gesture';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { clearWorkbenchTabStates } from '@/workbench/workbench-tab-state';
import { AuthoringWebGlGroupProvider } from '@/authoring-renderer/authoring-webgl-provider';
import { MaterialPreviewProjectProvider } from '@/material-preview/material-preview-provider';
import { dispatchStageViewportEvent } from '@/preview/stage-viewport-events';
import type { PreviewHostLease } from '@/preview/preview-host-pool';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import type { AppliedPreviewDocumentResult } from '../../shared/focused-preview-contracts';
import type { StageViewportEditConfig } from '../../shared/preview-protocol';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import { defaultInteractableData } from '../../shared/project-schema/authoring-interactables';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';

const host = vi.hoisted(() => ({
  configure: vi.fn<(configuration: StageViewportEditConfig | null) => Promise<void>>(),
  input: vi.fn(),
  finish: vi.fn().mockResolvedValue(undefined),
  clear: vi.fn().mockResolvedValue(undefined),
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'room-lease',
    committedFocusedResult: () => committed,
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({
        setStageViewportEdit: host.configure,
        sendStageInput: host.input,
        finishStageViewportDrag: host.finish,
        clearStageViewportOverlays: host.clear,
      }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      root,
      onLease,
      onFocusedDocumentApplied,
      prepareOverlayRetirement,
    }: {
      root: { recordId: string };
      onLease: (lease: PreviewHostLease | null) => void;
      onFocusedDocumentApplied: (result: AppliedPreviewDocumentResult) => void;
      prepareOverlayRetirement?: (
        revision: number,
      ) => { ids: readonly string[]; acknowledge(): void } | undefined;
    }) => {
      const project = useProjectStore((state) => state.projectInstanceId);
      const revision = useProjectStore((state) => state.projectRevision);
      useEffect(() => {
        onLease(lease);
        return () => onLease(null);
      }, [onLease]);
      useEffect(() => {
        if (!project) return;
        committed = {
          disposition: 'applied',
          kind: 'room-preview',
          recordId: root.recordId,
          projectInstanceId: project,
          revision: `sha256:${revision.toString(16).padStart(64, '0')}`,
          resourceStageGeneration: revision,
        };
        onFocusedDocumentApplied(committed);
        const working = useCommandStore.getState().nativeWorkingRevision;
        if (working !== null) prepareOverlayRetirement?.(working)?.acknowledge();
      }, [project, revision, root.recordId, onFocusedDocumentApplied, prepareOverlayRetirement]);
      return <div data-testid="native-room-preview" />;
    },
  };
});

const tab: WorkbenchTab = {
  id: 'tab:room-detail:rooms:hall',
  title: 'Hall',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:hall',
    collection: 'rooms',
    entityId: 'hall',
  },
};

beforeEach(() => {
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useWorkbenchStore.getState().resetWorkbench();
  clearWorkbenchTabStates();
  host.configure.mockReset().mockResolvedValue(undefined);
  host.input.mockReset();
  host.finish.mockClear();
  host.clear.mockClear();
});

function setup() {
  const project = createAuthoringProject();
  project.stages.shared = {
    id: 'shared',
    label: 'Shared',
    data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
  };
  project.compositions.panel = {
    id: 'panel',
    label: 'Panel',
    data: { kind: 'composition', nodes: [] },
  };
  const data = defaultRoomData('Hall');
  data.stages = ['back', 'front'].map((slotId) => ({
    slotId,
    stage: { $ref: { collection: 'stages', id: 'shared' } },
  }));
  project.rooms.hall = { id: 'hall', label: 'Hall', data };
  admitNativeRendererCommandFixture(project);
  render(
    <MaterialPreviewProjectProvider>
      <AuthoringWebGlGroupProvider>
        <RoomEditor tab={tab} />
      </AuthoringWebGlGroupProvider>
    </MaterialPreviewProjectProvider>,
  );
  return project;
}

describe('native Room explicit mount selection parity', () => {
  it('replays Inspector selection and Fit requested while native Edit configuration is pending', async () => {
    const project = createAuthoringProject();
    const data = defaultRoomData('Hall');
    data.anchors = [{ id: 'focus', bounds: { x: 0.2, y: 0.2, width: 0.2, height: 0.2 } }];
    project.rooms.hall = { id: 'hall', label: 'Hall', data };
    admitNativeRendererCommandFixture(project);
    let acknowledge!: () => void;
    host.configure.mockImplementationOnce(
      () =>
        new Promise<void>((resolve) => {
          acknowledge = resolve;
        }),
    );
    const onMount = vi.fn();
    const selection = [{ kind: 'anchor' as const, id: 'focus' }];
    const viewport = (selected: typeof selection, fitSignal: number, semanticEdit = true) => (
      <RoomNativeViewport
        tabId={tab.id}
        roomId="hall"
        enabled
        reveal
        selectMounts={false}
        semanticEdit={semanticEdit}
        selection={selected}
        fitSignal={fitSignal}
        onMount={onMount}
      />
    );
    const view = render(viewport([], 0));
    const config = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value).toMatchObject({ roomSemantics: true, roomSelection: [] });
      return value!;
    });
    view.rerender(viewport(selection, 1));
    expect(host.input).not.toHaveBeenCalled();
    await act(async () => acknowledge());
    const route = { configurationId: config.configurationId, routeId: config.routeId };
    expect(host.input).toHaveBeenCalledWith({ kind: 'room-select', ...route, selection });
    expect(host.input).toHaveBeenCalledWith({ kind: 'room-fit', ...route, fitSignal: 1 });
    view.rerender(viewport(selection, 1, false));
    expect(host.configure).toHaveBeenLastCalledWith(null);
  });
  it('queues rapid implicit Room releases and flushes them in order before Save/Undo', async () => {
    const project = createAuthoringProject();
    const data = defaultRoomData('Hall');
    data.placements = [
      {
        id: 'seat',
        bounds: { x: 0.25, y: 0.25, width: 0.25, height: 0.25 },
        presentation: { label: null, layout: null },
      },
    ];
    data.anchors = [{ id: 'focus', bounds: { x: 0.75, y: 0.25, width: 0.25, height: 0.25 } }];
    project.rooms.hall = { id: 'hall', label: 'Hall', data };
    admitNativeRendererCommandFixture(project);
    const selected = vi.fn();
    const noop = () => {};
    render(
      <RoomNativeViewport
        tabId={tab.id}
        roomId="hall"
        enabled
        reveal
        selectMounts={false}
        semanticEdit
        onApplied={noop}
        onMount={noop}
        onSemanticSelection={selected}
      />,
    );
    const config = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value).toMatchObject({ roomSemantics: true, roomSelection: [] });
      return value!;
    });
    const selection = [
      { kind: 'placement' as const, id: 'seat' },
      { kind: 'anchor' as const, id: 'focus' },
    ];
    const base = {
      version: 1 as const,
      type: 'room-viewport-semantic' as const,
      configurationId: config.configurationId,
      routeId: config.routeId,
      revision: config.revision,
    };
    const history = useCommandStore.getState().history.entries.length;
    const currentRoom = () => useProjectStore.getState().admittedProject?.rooms.hall?.data;
    act(() => {
      dispatchStageViewportEvent(config.routeId, { ...base, phase: 'selection', selection });
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'begin',
        gestureId: 'move-1',
        selection,
      });
    });
    expect(selected).toHaveBeenCalledWith(selection);
    expect(currentRoom()).toEqual(data);
    expect(useCommandStore.getState().history.entries).toHaveLength(history);
    const held = holdFirstNativeProjectPatch();
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'release',
        gestureId: 'move-1',
        intent: { kind: 'translate', delta: { x: 0.5, y: 0.25 } },
      });
    });
    await waitFor(() => expect(held.isHeld()).toBe(true));
    expect(hasReleasedSpeculativeGestures()).toBe(true);
    expect(currentRoom()).toEqual(data);
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'begin',
        gestureId: 'move-2',
        selection,
      });
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'release',
        gestureId: 'move-2',
        intent: { kind: 'translate', delta: { x: 0, y: 0.125 } },
      });
    });
    expect(host.finish).not.toHaveBeenCalled();
    const flushing = flushSpeculativeGestures();
    await act(async () => {
      await held.release();
      await flushing;
    });
    await waitFor(() =>
      expect(useCommandStore.getState().history.entries).toHaveLength(history + 2),
    );
    await waitFor(() => {
      expect(host.configure.mock.lastCall?.[0]?.configurationId).toBe(config.configurationId);
      expect(host.configure.mock.lastCall?.[0]?.revision).not.toBe(config.revision);
      expect(host.configure.mock.lastCall?.[0]?.roomSemantics).toBe(true);
    });
    expect(host.configure.mock.calls.some(([configuration]) => configuration === null)).toBe(false);
    expect(currentRoom()?.placements[0]?.bounds).toEqual({
      x: 0.25,
      y: 0.625,
      width: 0.25,
      height: 0.25,
    });
    expect(currentRoom()?.anchors[0]?.bounds).toEqual({
      x: 0.75,
      y: 0.625,
      width: 0.25,
      height: 0.25,
    });
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'release',
        gestureId: 'move-1',
        intent: { kind: 'translate', delta: { x: 0, y: -0.25 } },
      });
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(history + 2);
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(currentRoom()).toEqual(data);
  });
  it('selects the exact mount without mutation and rejects stale or Preview input', async () => {
    const project = setup();
    const configuration = await waitFor(() => {
      const config = host.configure.mock.lastCall?.[0];
      expect(config).toMatchObject({ ownerKind: 'room-preview', recordId: 'hall', nodePath: [] });
      return config!;
    });
    const history = useCommandStore.getState().history;
    const event = {
      version: 1 as const,
      type: 'room-viewport-selection' as const,
      configurationId: configuration.configurationId,
      routeId: configuration.routeId,
      revision: configuration.revision,
      mount: { slotId: 'front', stageId: 'shared' },
      open: false,
    };
    act(() => {
      dispatchStageViewportEvent(configuration.routeId, {
        ...event,
        revision: `sha256:${'f'.repeat(64)}`,
      });
    });
    expect(screen.getByRole('button', { name: 'Select front mount' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );
    act(() => {
      dispatchStageViewportEvent(configuration.routeId, event);
    });
    expect(screen.getByRole('button', { name: 'Select front mount' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(screen.getByRole('button', { name: 'Select back mount' })).toHaveAttribute(
      'aria-pressed',
      'false',
    );
    expect(useProjectStore.getState().admittedProject?.rooms.hall?.data).toEqual(
      project.rooms.hall.data,
    );
    expect(useCommandStore.getState().history).toEqual(history);
    act(() => {
      dispatchStageViewportEvent(configuration.routeId, { ...event, open: true });
    });
    expect(useWorkbenchStore.getState().tabsById['tab:stage-detail:stages:shared']).toBeDefined();
    fireEvent.click(screen.getByRole('button', { name: /^Preview$/ }));
    await waitFor(() => expect(host.configure.mock.lastCall?.[0]).toBeNull());
    act(() => {
      dispatchStageViewportEvent(configuration.routeId, {
        ...event,
        mount: { slotId: 'back', stageId: 'shared' },
      });
    });
    expect(screen.getByRole('button', { name: 'Select front mount' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
  });

  it('selects Room-owned Hotspots and Anchors ahead of mounted Stage slots without mutating Stages', async () => {
    const project = createAuthoringProject();
    project.stages.shared = {
      id: 'shared',
      label: 'Shared',
      data: { kind: 'stage', space: 'canvas-2d', nodes: [] },
    };
    const data = defaultRoomData('Hall');
    data.stages = [{ slotId: 'front', stage: { $ref: { collection: 'stages', id: 'shared' } } }];
    data.anchors = [{ id: 'hero-anchor', bounds: { x: 0.2, y: 0.2, width: 0.2, height: 0.2 } }];
    data.hotspots = [
      {
        id: 'door-hotspot',
        label: 'Door',
        condition: { kind: 'always' },
        inputOrder: 10,
        highlight: { kind: 'default' },
        target: { kind: 'none' },
        shape: { kind: 'rect', bounds: { x: 0.3, y: 0.3, width: 0.2, height: 0.2 } },
      },
    ];
    project.rooms.hall = { id: 'hall', label: 'Hall', data };
    admitNativeRendererCommandFixture(project);
    render(
      <MaterialPreviewProjectProvider>
        <AuthoringWebGlGroupProvider>
          <RoomEditor tab={tab} />
        </AuthoringWebGlGroupProvider>
      </MaterialPreviewProjectProvider>,
    );
    const config = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value).toMatchObject({ ownerKind: 'room-preview', recordId: 'hall' });
      expect(value?.roomSemantics).toBeUndefined();
      return value!;
    });
    const historyBefore = useCommandStore.getState().history.entries.length;
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        version: 1,
        type: 'room-viewport-selection',
        configurationId: config.configurationId,
        routeId: config.routeId,
        revision: config.revision,
        mount: null,
        open: false,
        target: { kind: 'hotspot', id: 'door-hotspot' },
      });
    });
    expect(screen.getByRole('heading', { name: 'Hotspots' })).toBeInTheDocument();
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        version: 1,
        type: 'room-viewport-selection',
        configurationId: config.configurationId,
        routeId: config.routeId,
        revision: config.revision,
        mount: null,
        open: false,
        target: { kind: 'anchor', id: 'hero-anchor' },
      });
    });
    expect(screen.getByRole('heading', { name: 'Camera' })).toBeInTheDocument();
    expect(useCommandStore.getState().history.entries).toHaveLength(historyBefore);
    expect(useProjectStore.getState().admittedProject?.stages.shared?.data).toEqual(
      project.stages.shared.data,
    );
  });

  it('runs implicit Canvas Edit on unified RoomNativeViewport with zoom/Fit, resize, drag-drop, cancel, and selection sync', async () => {
    const project = createAuthoringProject();
    project.assets.lamp = {
      id: 'lamp',
      label: 'Lamp',
      data: {
        kind: 'image',
        source: { type: 'project-file', path: 'assets/images/lamp.png' },
        aliases: [],
        imageMetadata: { width: 128, height: 128, hasAlpha: true, orientation: 1 },
      },
    };
    project.characters.hero = {
      id: 'hero',
      label: 'Hero',
      data: defaultCharacterData('Hero'),
    };
    project.interactables.lever = {
      id: 'lever',
      label: 'Lever',
      data: defaultInteractableData('Lever'),
    };
    const data = defaultRoomData('Hall');
    data.placements = [
      {
        id: 'desk',
        bounds: { x: 0.2, y: 0.2, width: 0.25, height: 0.25 },
        presentation: { label: null, layout: null },
      },
    ];
    data.anchors = [{ id: 'focus', bounds: { x: 0.6, y: 0.2, width: 0.2, height: 0.2 } }];
    project.rooms.hall = { id: 'hall', label: 'Hall', data };
    admitNativeRendererCommandFixture(project);
    render(
      <MaterialPreviewProjectProvider>
        <AuthoringWebGlGroupProvider>
          <RoomEditor tab={tab} />
        </AuthoringWebGlGroupProvider>
      </MaterialPreviewProjectProvider>,
    );
    expect(screen.queryByTestId('room-edit-surface')).not.toBeInTheDocument();
    const config = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value).toMatchObject({ roomSemantics: true, recordId: 'hall' });
      return value!;
    });
    const base = {
      version: 1 as const,
      type: 'room-viewport-semantic' as const,
      configurationId: config.configurationId,
      routeId: config.routeId,
      revision: config.revision,
    };

    // Camera zoom readout updates from native viewport and resets via Fit button.
    act(() => {
      dispatchStageViewportEvent(config.routeId, { ...base, phase: 'camera', zoom: 1.75 });
    });
    expect(screen.getByLabelText('Edit zoom')).toHaveTextContent('175%');
    fireEvent.click(screen.getByRole('button', { name: 'Fit' }));
    expect(screen.getByLabelText('Edit zoom')).toHaveTextContent('100%');
    await waitFor(() =>
      expect(host.input).toHaveBeenCalledWith(
        expect.objectContaining({
          kind: 'room-fit',
          configurationId: config.configurationId,
          routeId: config.routeId,
        }),
      ),
    );

    // Resize Room Anchor via native release + Undo/Redo.
    const anchorSel = [{ kind: 'anchor' as const, id: 'focus' }];
    act(() => {
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'selection',
        selection: anchorSel,
      });
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'begin',
        gestureId: 'resize-anchor',
        selection: anchorSel,
      });
      dispatchStageViewportEvent(config.routeId, {
        ...base,
        phase: 'release',
        gestureId: 'resize-anchor',
        intent: { kind: 'resize', bounds: { x: 0.5, y: 0.2, width: 0.3, height: 0.3 } },
      });
    });
    await waitFor(() =>
      expect(
        useProjectStore.getState().admittedProject?.rooms.hall?.data.anchors[0]?.bounds,
      ).toEqual({ x: 0.5, y: 0.2, width: 0.3, height: 0.3 }),
    );

    // Wait for reconfiguration on the new revision after resize.
    const nextConfig = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value?.configurationId).toBe(config.configurationId);
      expect(value?.revision).not.toBe(config.revision);
      expect(value?.roomSemantics).toBe(true);
      return value!;
    });

    await act(async () => {
      await Promise.resolve();
    });

    // Escape cancel aborts an active gesture without mutating history.
    const historyAfterResize = useCommandStore.getState().history.entries.length;
    act(() => {
      dispatchStageViewportEvent(nextConfig.routeId, {
        version: 1,
        type: 'room-viewport-semantic',
        configurationId: nextConfig.configurationId,
        routeId: nextConfig.routeId,
        revision: nextConfig.revision,
        phase: 'begin',
        gestureId: 'cancelled-move',
        selection: anchorSel,
      });
      dispatchStageViewportEvent(nextConfig.routeId, {
        version: 1,
        type: 'room-viewport-semantic',
        configurationId: nextConfig.configurationId,
        routeId: nextConfig.routeId,
        revision: nextConfig.revision,
        phase: 'cancel',
        gestureId: 'cancelled-move',
      });
    });
    expect(useCommandStore.getState().history.entries).toHaveLength(historyAfterResize);

    // Drag-and-drop an image asset places a Prop atomically via CommandBus.
    act(() => {
      dispatchStageViewportEvent(nextConfig.routeId, {
        version: 1,
        type: 'stage-viewport-drop',
        configurationId: nextConfig.configurationId,
        routeId: nextConfig.routeId,
        revision: nextConfig.revision,
        point: [0.4, 0.5],
        record: {
          projectInstanceId: useProjectStore.getState().projectInstanceId!,
          collection: 'assets',
          id: 'lamp',
        },
      });
    });
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject?.rooms.hall?.data.props).toHaveLength(1),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.rooms.hall?.data.props).toHaveLength(0);
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(useProjectStore.getState().admittedProject?.rooms.hall?.data.props).toHaveLength(1);

    // Composition pane Add-at-point uses native Room projection (room-project-point -> project-point).
    const afterDropConfig = await waitFor(() => {
      const value = host.configure.mock.lastCall?.[0];
      expect(value?.configurationId).toBe(nextConfig.configurationId);
      expect(value?.revision).not.toBe(nextConfig.revision);
      expect(value?.roomSemantics).toBe(true);
      return value!;
    });
    await act(async () => {
      await Promise.resolve();
    });
    fireEvent.click(screen.getByRole('button', { name: 'Composition' }));
    fireEvent.click(screen.getByRole('button', { name: 'Room Contents' }));
    fireEvent.click(screen.getByRole('button', { name: 'Placement' }));
    const overlay = screen.getByTestId('room-pending-add-overlay');
    Object.defineProperty(overlay, 'getBoundingClientRect', {
      configurable: true,
      value: () => ({
        x: 0,
        y: 0,
        left: 0,
        top: 0,
        right: 400,
        bottom: 200,
        width: 400,
        height: 200,
        toJSON: () => ({}),
      }),
    });
    fireEvent.pointerDown(overlay, { button: 0, clientX: 100, clientY: 150 });
    await waitFor(() =>
      expect(host.input).toHaveBeenCalledWith(
        expect.objectContaining({
          kind: 'room-project-point',
          configurationId: afterDropConfig.configurationId,
          routeId: afterDropConfig.routeId,
          point: [0.25, 0.75],
        }),
      ),
    );
    const placementsBefore =
      useProjectStore.getState().admittedProject?.rooms.hall?.data.placements.length ?? 0;
    act(() => {
      dispatchStageViewportEvent(afterDropConfig.routeId, {
        version: 1,
        type: 'room-viewport-semantic',
        configurationId: afterDropConfig.configurationId,
        routeId: afterDropConfig.routeId,
        revision: afterDropConfig.revision,
        phase: 'project-point',
        point: [0.25, 0.75],
      });
    });
    await waitFor(() =>
      expect(useProjectStore.getState().admittedProject?.rooms.hall?.data.placements).toHaveLength(
        placementsBefore + 1,
      ),
    );
    expect(screen.queryByTestId('room-pending-add-overlay')).toBeNull();
  });
});
