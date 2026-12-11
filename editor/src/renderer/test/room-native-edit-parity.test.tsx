import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import { useEffect } from 'react';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { RoomEditor } from '@/editors/rooms/RoomEditor';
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
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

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
