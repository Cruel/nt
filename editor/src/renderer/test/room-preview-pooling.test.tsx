import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { StageEditor } from '@/editors/stages/StageEditor';
import { PreviewHostPoolProvider } from '@/preview/preview-host-pool';
import { WorkbenchGroup } from '@/workbench/WorkbenchGroup';
import { WorkbenchTabDndContext } from '@/workbench/WorkbenchTabDndContext';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { publishNativeViewGraphFixture } from '../test-support/native-renderer-graph-fixture';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import {
  clearWorkbenchTabStates,
  useWorkbenchTabStateStore,
} from '@/workbench/workbench-tab-state';
import type {
  WorkbenchGroup as WorkbenchGroupModel,
  WorkbenchTab,
} from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import type { PreviewToEditorMessage } from '../../shared/preview-protocol';

const previewControllers = vi.hoisted(() => ({
  created: 0,
  setPreviewModeCalls: [] as string[],
  loadPreviewDocumentCalls: [] as Array<{
    kind: string;
    recordId: string;
    revision: string;
    data: Record<string, unknown>;
  }>,
  applyFocusedDocumentCalls: [] as Array<{
    kind: string;
    recordId: string;
    revision: string;
    data: Record<string, unknown>;
  }>,
  nextApplyFocusedPromise: null as Promise<void> | null,
}));

vi.mock('@/hooks/use-engine-preview', () => ({
  useEnginePreview: (
    options: {
      onReady?: () => void;
      onMessage?: (message: PreviewToEditorMessage) => void;
    } = {},
  ) => {
    previewControllers.created += 1;
    queueMicrotask(() => {
      options.onReady?.();
      options.onMessage?.({
        version: 1,
        type: 'ready',
        capabilities: [],
        hostGeneration: 1,
        transportGeneration: 1,
        activeShaderVariant: 'glsl-330',
      });
    });
    return {
      iframeRef: { current: null },
      iframeKey: previewControllers.created,
      iframeSrc: `http://127.0.0.1:5000/?sessionToken=test-token-${previewControllers.created}`,
      session: null,
      loadSession: vi.fn().mockResolvedValue({
        url: `http://127.0.0.1:5000/?sessionToken=test-token-${previewControllers.created}`,
        origin: 'http://127.0.0.1:5000',
        sessionToken: `test-token-${previewControllers.created}`,
      }),
      setPreviewWheelRouting: vi.fn().mockResolvedValue(undefined),
      setEngineSettings: vi.fn().mockResolvedValue(undefined),
      stageInputConfiguration: () => null,
      subscribeStageInputConfiguration: () => () => {},
      setPreviewMode: vi.fn((mode: string) => {
        previewControllers.setPreviewModeCalls.push(mode);
        return Promise.resolve();
      }),
      loadPreviewDocument: vi.fn(
        (document: {
          kind: string;
          recordId: string;
          revision: string;
          projectInstanceId: string;
          data: Record<string, unknown>;
        }) => {
          previewControllers.loadPreviewDocumentCalls.push(document);
          return Promise.resolve();
        },
      ),
      applyFocusedEditorDocument: vi.fn(
        (document: {
          kind: string;
          recordId: string;
          revision: string;
          projectInstanceId: string;
          data: Record<string, unknown>;
        }) => {
          previewControllers.applyFocusedDocumentCalls.push(document);
          const pending = previewControllers.nextApplyFocusedPromise;
          previewControllers.nextApplyFocusedPromise = null;
          const result = {
            disposition: 'applied' as const,
            projectInstanceId: document.projectInstanceId,
            kind: document.kind as 'room-preview',
            recordId: document.recordId,
            revision: document.revision,
            resourceStageGeneration: 0,
          };
          return pending ? pending.then(() => result) : Promise.resolve(result);
        },
      ),
    };
  },
}));

vi.mock('@/components/engine-preview-host', () => ({
  EnginePreviewHost: ({ iframeSrc }: { iframeSrc: string | null }) => (
    <iframe title="NovelTea engine preview" src={iframeSrc ?? undefined} />
  ),
}));

vi.mock('@/components/source/SourceEditor', () => ({
  SourceEditor: ({
    value,
    onChange,
    className,
  }: {
    value: string;
    onChange?: (value: string) => void;
    className?: string;
  }) => (
    <textarea
      className={className}
      value={value}
      onChange={(event) => onChange?.(event.currentTarget.value)}
    />
  ),
}));

const roomATab: WorkbenchTab = {
  id: 'tab:room:a',
  title: 'Room A',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:room-a',
    collection: 'rooms',
    entityId: 'room-a',
  },
};

const roomBTab: WorkbenchTab = {
  id: 'tab:room:b',
  title: 'Room B',
  editorType: 'room-detail',
  resource: {
    kind: 'record',
    stableId: 'record:rooms:room-b',
    collection: 'rooms',
    entityId: 'room-b',
  },
};

const nonPreviewTab: WorkbenchTab = {
  id: 'tab:assets',
  title: 'Assets',
  editorType: 'asset-library',
  resource: { kind: 'tool', stableId: 'tool:assets' },
};

function group(
  activeTabId: string | null,
  tabIds: string[] = [roomATab.id, roomBTab.id, nonPreviewTab.id],
): WorkbenchGroupModel {
  return { id: 'root', activeTabId, tabIds };
}

function renderGroup(
  model: WorkbenchGroupModel,
  tabs: WorkbenchTab[] = [roomATab, roomBTab, nonPreviewTab],
) {
  return render(
    <WorkbenchTabDndContext>
      <WorkbenchGroup group={model} tabs={tabs} />
    </WorkbenchTabDndContext>,
  );
}

function hostElements(container: HTMLElement) {
  return [...container.querySelectorAll<HTMLElement>('[data-preview-host-id]')];
}

function resetPreviewControllerState() {
  previewControllers.created = 0;
  previewControllers.setPreviewModeCalls = [];
  previewControllers.loadPreviewDocumentCalls = [];
  previewControllers.applyFocusedDocumentCalls = [];
  previewControllers.nextApplyFocusedPromise = null;
}

beforeEach(async () => {
  resetPreviewControllerState();
  useCommandStore.getState().resetCommandHistory();
  useWorkbenchStore.getState().resetWorkbench();
  clearWorkbenchTabStates();
  for (const tab of [roomATab, roomBTab]) {
    useWorkbenchTabStateStore.getState().setTabState(tab.id, {
      schema: 'noveltea.editor.tab-state.room',
      payload: {
        activeCategory: 'general',
        presentationMode: 'preview',
        selection: [],
        expandedSelectionKeys: [],
        previewCollapsed: false,
        hotspotView: {
          schema: 'noveltea.editor.hotspot-view',
          tool: 'select',
          selectedHotspotId: null,
          zoom: 1,
          panX: 0,
          panY: 0,
        },
      },
    });
  }
  useProjectStore.getState().clearProject();
  const project = createAuthoringProject();
  project.rooms['room-a'] = { id: 'room-a', label: 'Room A', data: defaultRoomData('Room A') };
  project.rooms['room-b'] = { id: 'room-b', label: 'Room B', data: defaultRoomData('Room B') };
  useProjectStore.getState().loadProjectDocument({
    document: project,
    projectPath: '/mock',
    projectFilePath: '/mock/project.yaml',
    projectSessionId: '11111111-1111-4111-8111-111111111111',
  });
  await publishNativeViewGraphFixture();
  const revision = `sha256:${'a'.repeat(64)}` as const;
  // Pooling owns transport lifetime only. Native Room semantics have their
  // own end-to-end focused preparation witnesses.
  Object.defineProperty(window.noveltea, 'nativeProjectPrepareFocusedWorking', {
    configurable: true,
    value: vi.fn(
      async (_session: string, workingRevision: number, request: { recordId: string }) => ({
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
          requestId: 'pooling-fixture',
          applySequence: 1,
          projectInstanceId: 'native-pooling-fixture',
          resourceStageGeneration: 1,
          kind: 'room-preview',
          recordId: request.recordId,
          revision,
          resourceRevision: revision,
          resources: [],
          data: { schema: 'noveltea.room-preview' },
        },
      }),
    ),
  });
});

it('keeps the Scene Tree usable and reports a slow inline Stage video preview until preparation fails', async () => {
  const project = structuredClone(useProjectStore.getState().admittedProject!);
  project.assets.clip = {
    id: 'clip',
    label: 'Clip',
    data: {
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/clip.mp4' },
      extension: '.mp4',
      imageMetadata: null,
      aliases: [],
    },
  };
  project.animations.intro = {
    id: 'intro',
    label: 'Intro',
    data: {
      kind: 'animation',
      canvas: { width: 1920, height: 1080 },
      defaultMotionId: 'start',
      motions: [
        {
          id: 'start',
          kind: 'video',
          video: { $ref: { collection: 'assets', id: 'clip' } },
          markers: [],
        },
      ],
    },
  };
  project.rooms['room-a']!.data.stages = [
    {
      inline: {
        id: 'hall',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'screen',
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
            visual: {
              kind: 'animation',
              animation: { $ref: { collection: 'animations', id: 'intro' } },
              motionId: null,
              playback: null,
            },
          },
        ],
      },
    },
  ];
  useProjectStore.getState().loadProjectDocument({
    document: project,
    projectPath: '/mock',
    projectFilePath: '/mock/project.yaml',
    projectSessionId: '11111111-1111-4111-8111-111111111111',
  });
  await publishNativeViewGraphFixture();
  let fail!: (error: Error) => void;
  const prepare = vi.mocked(window.noveltea.nativeProjectPrepareFocusedWorking);
  const pending = new Promise<never>((_, reject) => {
    fail = reject;
  });
  prepare.mockReturnValue(pending);
  render(
    <PreviewHostPoolProvider groupId="root" activeTabId={roomATab.id}>
      <StageEditor tab={roomATab} inlineStageId="room:room-a:hall" />
    </PreviewHostPoolProvider>,
  );
  expect(screen.queryByText('Preparing preview…')).not.toBeInTheDocument();
  await waitFor(() => expect(prepare).toHaveBeenCalled());
  expect(await screen.findByText('Preparing preview…')).toBeVisible();
  expect(screen.getByText(/Videos can take/)).toBeVisible();
  fireEvent.click(screen.getByRole('button', { name: 'screen' }));
  expect(screen.getByRole('button', { name: 'Add Attachment' })).toBeEnabled();
  expect(await screen.findByText(/^0:0[1-9]$/)).toBeVisible();
  fail(new Error('Video preparation failed'));
  expect(await screen.findByText('Video preparation failed')).toBeVisible();
  expect(screen.queryByText('Preparing preview…')).not.toBeInTheDocument();
});

it('omits the video preparation hint when the video layer is hidden and keeps post-load refresh status out of the viewport', async () => {
  const project = structuredClone(useProjectStore.getState().admittedProject!);
  project.assets.clip = {
    id: 'clip',
    label: 'Clip',
    data: {
      kind: 'video',
      source: { type: 'project-file', path: 'assets/video/clip.mp4' },
      extension: '.mp4',
      imageMetadata: null,
      aliases: [],
    },
  };
  project.rooms['room-a']!.data.stages = [
    {
      inline: {
        id: 'hall',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'screen',
            visible: false,
            bounds: { x: 0, y: 0, width: 1920, height: 1080 },
            visual: {
              kind: 'video',
              video: { $ref: { collection: 'assets', id: 'clip' } },
              startMs: 0,
              endMs: null,
              autoplay: true,
              speed: 1,
              loop: false,
            },
          },
        ],
      },
    },
  ];
  useProjectStore.getState().loadProjectDocument({
    document: project,
    projectPath: '/mock',
    projectFilePath: '/mock/project.yaml',
    projectSessionId: '11111111-1111-4111-8111-111111111111',
  });
  await publishNativeViewGraphFixture();
  const prepare = vi.mocked(window.noveltea.nativeProjectPrepareFocusedWorking);
  let rejectSecond!: (error: Error) => void;
  prepare.mockImplementationOnce(async () => ({
    status: 'prepared',
    workingRevision: 0,
    pendingVideos: [],
    failedVideos: [],
    resourceRevision: `sha256:${'a'.repeat(64)}`,
    fetchPaths: {},
    diagnostics: [],
    document: {
      protocol: 'noveltea.focused-editor-document',
      protocolVersion: 1,
      requestId: 'stage-initial',
      applySequence: 1,
      projectInstanceId: 'native-pooling-fixture',
      resourceStageGeneration: 1,
      kind: 'stage-preview',
      recordId: 'room:room-a:hall',
      revision: `sha256:${'a'.repeat(64)}`,
      resourceRevision: `sha256:${'a'.repeat(64)}`,
      resources: [],
      data: { schema: 'noveltea.stage-preview' },
    },
  }));
  prepare.mockImplementationOnce(
    () =>
      new Promise<never>((_, reject) => {
        rejectSecond = reject;
      }),
  );
  const view = render(
    <PreviewHostPoolProvider groupId="root" activeTabId={roomATab.id}>
      <StageEditor tab={roomATab} inlineStageId="room:room-a:hall" />
    </PreviewHostPoolProvider>,
  );
  await waitFor(() => expect(prepare).toHaveBeenCalledTimes(1));
  await waitFor(() =>
    expect(previewControllers.applyFocusedDocumentCalls.at(-1)?.recordId).toBe('room:room-a:hall'),
  );
  // Trigger a refresh after the initial preview proof is already resident.
  const updated = structuredClone(project);
  const stageEntry = updated.rooms['room-a']!.data.stages![0]!;
  if ('inline' in stageEntry) {
    stageEntry.inline.nodes[0]!.bounds = {
      x: 10,
      y: 0,
      width: 1920,
      height: 1080,
    };
  }
  useProjectStore.getState().loadProjectDocument({
    document: updated,
    projectPath: '/mock',
    projectFilePath: '/mock/project.yaml',
    projectSessionId: '11111111-1111-4111-8111-111111111111',
  });
  await publishNativeViewGraphFixture();
  await waitFor(() => expect(prepare).toHaveBeenCalledTimes(2));
  const status = await screen.findByRole('status');
  expect(status).toHaveTextContent('Preparing preview…');
  expect(screen.queryByText(/Videos can take/)).not.toBeInTheDocument();
  const pane = view.container.querySelector('[data-preview-pane-id="main"]');
  expect(pane?.parentElement?.querySelector('[role="status"]')).toBeNull();
  rejectSecond(
    new Error(
      'Prepared video Animation frame is not resident: project:/clip.webm (scope=focused-preview focused-published=[a,b,c])',
    ),
  );
  await waitFor(() => expect(screen.queryByText('Preparing preview…')).not.toBeInTheDocument());
  const alert = await screen.findByRole('alert');
  expect(alert).toHaveTextContent(
    'Prepared video Animation frame is not resident: project:/clip.webm',
  );
  expect(alert.querySelector('details')).not.toBeNull();
  fireEvent.click(screen.getByRole('button', { name: 'Dismiss error' }));
  expect(screen.queryByRole('alert')).not.toBeInTheDocument();
});

describe('RoomEditor persistent room preview', () => {
  it('keeps one iframe per open Room tab while the editor subtree remounts', async () => {
    const view = renderGroup(group(roomATab.id));

    await waitFor(() => expect(hostElements(view.container)).toHaveLength(1));
    await waitFor(() =>
      expect(previewControllers.applyFocusedDocumentCalls.at(-1)?.recordId).toBe('room-a'),
    );
    const roomAHost = hostElements(view.container)[0]!;
    const roomAHostId = roomAHost.dataset.previewHostId;
    const roomAIframe = roomAHost.querySelector('iframe');

    view.rerender(
      <WorkbenchTabDndContext>
        <WorkbenchGroup group={group(roomBTab.id)} tabs={[roomATab, roomBTab, nonPreviewTab]} />
      </WorkbenchTabDndContext>,
    );

    await waitFor(() =>
      expect(previewControllers.applyFocusedDocumentCalls.at(-1)?.recordId).toBe('room-b'),
    );
    expect(hostElements(view.container)).toHaveLength(2);
    expect(roomAHost).not.toHaveAttribute('data-preview-host-claimed');
    expect(roomAHost).toHaveAttribute('aria-hidden', 'true');
    const roomBHost = hostElements(view.container).find(
      (host) => host.dataset.previewHostOwnerTabId === roomBTab.id,
    );
    expect(roomBHost).toHaveAttribute('data-preview-host-claimed', 'true');

    view.rerender(
      <WorkbenchTabDndContext>
        <WorkbenchGroup group={group(roomATab.id)} tabs={[roomATab, roomBTab, nonPreviewTab]} />
      </WorkbenchTabDndContext>,
    );

    await waitFor(() => expect(roomAHost).toHaveAttribute('data-preview-host-claimed', 'true'));
    expect(hostElements(view.container)).toHaveLength(2);
    expect(roomAHost.dataset.previewHostId).toBe(roomAHostId);
    expect(roomAHost.querySelector('iframe')).toBe(roomAIframe);
    expect(roomAHost).toHaveAttribute('data-preview-host-visible', 'true');
    await new Promise((resolve) => window.setTimeout(resolve, 50));
    expect(previewControllers.applyFocusedDocumentCalls.map((call) => call.recordId)).toEqual([
      'room-a',
      'room-b',
    ]);
  });

  it('shows a loading indicator until the focused Room preview finishes applying', async () => {
    const releaseApplyRef: { current: (() => void) | null } = { current: null };
    previewControllers.nextApplyFocusedPromise = new Promise<void>((resolve) => {
      releaseApplyRef.current = resolve;
    });

    renderGroup(group(roomATab.id));

    expect(screen.getByRole('status', { name: 'Loading room preview' })).toBeInTheDocument();
    await waitFor(() => expect(previewControllers.applyFocusedDocumentCalls).toHaveLength(1));
    expect(screen.getByRole('status', { name: 'Loading room preview' })).toBeInTheDocument();

    releaseApplyRef.current?.();

    await waitFor(() =>
      expect(
        screen.queryByRole('status', { name: 'Loading room preview' }),
      ).not.toBeInTheDocument(),
    );
  });

  it('sends a complete room preview payload to Room B on claim', async () => {
    const view = renderGroup(group(roomBTab.id));

    await waitFor(() =>
      expect(previewControllers.applyFocusedDocumentCalls.at(-1)?.recordId).toBe('room-b'),
    );

    const payload = previewControllers.applyFocusedDocumentCalls.at(-1);
    expect(payload).toMatchObject({
      kind: 'room-preview',
      recordId: 'room-b',
      data: expect.objectContaining({ schema: 'noveltea.room-preview' }),
    });
    expect(payload?.revision).toEqual(expect.any(String));
    expect(payload?.revision.length).toBeGreaterThan(0);
    expect(hostElements(view.container)[0]).toHaveAttribute('data-preview-host-pane-id', 'main');
  });

  it('ignores stale Room A sends after Room A releases its lease', async () => {
    const releaseRoomAApplyRef: { current: (() => void) | null } = { current: null };
    previewControllers.nextApplyFocusedPromise = new Promise<void>((resolve) => {
      releaseRoomAApplyRef.current = resolve;
    });
    const view = renderGroup(group(roomATab.id));

    await waitFor(() => expect(previewControllers.applyFocusedDocumentCalls).toHaveLength(1));

    view.rerender(
      <WorkbenchTabDndContext>
        <WorkbenchGroup group={group(roomBTab.id)} tabs={[roomATab, roomBTab, nonPreviewTab]} />
      </WorkbenchTabDndContext>,
    );

    await waitFor(() =>
      expect(previewControllers.applyFocusedDocumentCalls.at(-1)?.recordId).toBe('room-b'),
    );
    releaseRoomAApplyRef.current?.();

    await Promise.resolve();
    expect(previewControllers.applyFocusedDocumentCalls.map((call) => call.recordId)).toEqual([
      'room-a',
      'room-b',
    ]);
  });

  it('keeps the unified native Room preview claimed and visible across Edit and Preview', async () => {
    const view = renderGroup(group(roomATab.id));
    await waitFor(() => expect(hostElements(view.container)).toHaveLength(1));
    const roomAHost = hostElements(view.container)[0]!;
    await waitFor(() => expect(previewControllers.applyFocusedDocumentCalls).toHaveLength(1));
    await waitFor(() => expect(roomAHost).toHaveAttribute('data-preview-host-visible', 'true'));
    const modes = screen.getByRole('group', { name: 'Room presentation mode' });

    fireEvent.click(within(modes).getByRole('button', { name: 'Edit' }));

    await waitFor(() => expect(roomAHost).toHaveAttribute('data-preview-host-claimed', 'true'));
    await waitFor(() => expect(roomAHost).toHaveAttribute('data-preview-host-visible', 'true'));
    expect(roomAHost).not.toHaveAttribute('aria-hidden');
    expect(screen.getByTestId('room-native-viewport')).toBeInTheDocument();
    expect(screen.queryByTestId('room-edit-viewport')).not.toBeInTheDocument();

    const previewButton = within(modes).getByRole('button', { name: 'Preview' });
    expect(previewButton).not.toBeDisabled();
    fireEvent.click(previewButton);

    await waitFor(() => expect(previewButton).toHaveAttribute('aria-pressed', 'true'), {
      timeout: 3500,
    });
    await waitFor(() => expect(roomAHost).toHaveAttribute('data-preview-host-visible', 'true'), {
      timeout: 3500,
    });
    expect(roomAHost).not.toHaveAttribute('aria-hidden');
  });

  it('hides and releases the room preview host on a non-preview tab without destroying it', async () => {
    const view = renderGroup(group(roomATab.id));
    await waitFor(() => expect(hostElements(view.container)).toHaveLength(1));
    const firstHostId = hostElements(view.container)[0]?.dataset.previewHostId;

    view.rerender(
      <WorkbenchTabDndContext>
        <WorkbenchGroup
          group={group(nonPreviewTab.id)}
          tabs={[roomATab, roomBTab, nonPreviewTab]}
        />
      </WorkbenchTabDndContext>,
    );

    await waitFor(() =>
      expect(hostElements(view.container)[0]).not.toHaveAttribute('data-preview-host-claimed'),
    );
    expect(hostElements(view.container)).toHaveLength(1);
    expect(hostElements(view.container)[0]?.dataset.previewHostId).toBe(firstHostId);
    expect(hostElements(view.container)[0]).toHaveAttribute('aria-hidden', 'true');
  });

  it('destroys the persistent host when the workbench group closes', async () => {
    const view = renderGroup(group(roomATab.id));
    await waitFor(() => expect(hostElements(view.container)).toHaveLength(1));

    view.unmount();

    expect(hostElements(view.container)).toHaveLength(0);
  });
});
