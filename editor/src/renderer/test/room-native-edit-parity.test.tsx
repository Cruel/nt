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
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';

const host = vi.hoisted(() => ({
  configure: vi.fn<(configuration: StageViewportEditConfig | null) => Promise<void>>(),
  input: vi.fn(),
}));

vi.mock('@/preview/DerivedPreviewPane', () => {
  let committed: AppliedPreviewDocumentResult | null = null;
  const lease = {
    leaseId: 'room-lease',
    committedFocusedResult: () => committed,
    send: (command: (controller: unknown) => Promise<unknown>) =>
      command({ setStageViewportEdit: host.configure, sendStageInput: host.input }),
  } as unknown as PreviewHostLease;
  return {
    DerivedPreviewPane: ({
      root,
      onLease,
      onFocusedDocumentApplied,
    }: {
      root: { recordId: string };
      onLease: (lease: PreviewHostLease | null) => void;
      onFocusedDocumentApplied: (result: AppliedPreviewDocumentResult) => void;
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
      }, [project, revision, root.recordId, onFocusedDocumentApplied]);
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
  it('admits an implicit Room semantic release only once and flushes it before Save/Undo', async () => {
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
    const flushing = flushSpeculativeGestures();
    await act(async () => {
      await held.release();
      await flushing;
    });
    await waitFor(() =>
      expect(useCommandStore.getState().history.entries).toHaveLength(history + 1),
    );
    expect(currentRoom()?.placements[0]?.bounds).toEqual({
      x: 0.25,
      y: 0.5,
      width: 0.25,
      height: 0.25,
    });
    expect(currentRoom()?.anchors[0]?.bounds).toEqual({
      x: 0.75,
      y: 0.5,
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
    expect(useCommandStore.getState().history.entries).toHaveLength(history + 1);
    await act(async () => {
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
});
