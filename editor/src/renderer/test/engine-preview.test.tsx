import { effectiveViewportShortcutBindings } from '../../shared/preview-protocol';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, renderHook, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { EnginePreview } from '@/components/engine-preview';
import { EnginePreviewHost } from '@/components/engine-preview-host';
import { useEnginePreviewHost, type EnginePreviewSource } from '@/hooks/use-engine-preview-host';
import { usePreviewTransport } from '@/hooks/use-preview-transport';
import type { StageViewportEditConfig, StageViewportInput } from '../../shared/preview-protocol';
import { PRIMARY_PREVIEW_SESSION_ID } from '@/preview/preview-manager';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useProjectStore } from '@/project/project-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { WorkbenchEditorLocationProvider } from '@/workbench/workbench-editor-location';
import { assetProfilerFullPayload } from './fixtures/asset-profiler';
import { devtoolsDebugReportFixture } from './fixtures/devtools-debug-report';

class FakePort {
  onmessage: ((event: MessageEvent) => void) | null = null;
  closed = false;
  sent: unknown[] = [];
  peer: FakePort | null = null;
  postMessage(message: unknown) {
    this.sent.push(message);
    this.peer?.onmessage?.({ data: message } as MessageEvent);
  }
  start() {}
  close() {
    this.closed = true;
  }
}

const ports: FakePort[] = [];

beforeEach(() => {
  ports.length = 0;
  vi.stubGlobal(
    'MessageChannel',
    class {
      port1 = new FakePort();
      port2 = new FakePort();
      constructor() {
        this.port1.peer = this.port2;
        this.port2.peer = this.port1;
        ports.push(this.port1, this.port2);
      }
    },
  );
  usePreviewManagerStore.getState().resetPreviewManager();
  useWorkbenchStore.getState().resetWorkbench();
  useWorkspaceStore.setState({
    previewConnectionState: 'disconnected',
    selectedRuntimeObjectId: null,
    runtimeEvents: [],
    runtimeConsoleLostRecordCount: null,
    runtimeTrace: [],
    runtimeTraceLostRecordCount: null,
    statusMessage: 'Preview disconnected',
  });
  usePreferencesStore.setState({ showPreviewFpsCounter: false });
  useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
  vi.mocked(window.noveltea.getEnginePreviewSession).mockClear();
  vi.mocked(window.noveltea.getBuiltinPreviewSession).mockClear();
  vi.mocked(window.noveltea.reloadEnginePreview).mockClear();
  vi.mocked(window.noveltea.getEnginePreviewSession).mockResolvedValue({
    url: 'http://127.0.0.1:5000/?sessionToken=test-token',
    origin: 'http://127.0.0.1:5000',
    sessionToken: 'test-token',
  });
  vi.mocked(window.noveltea.reloadEnginePreview).mockResolvedValue({
    url: 'http://127.0.0.1:5001/?sessionToken=test-token-2',
    origin: 'http://127.0.0.1:5001',
    sessionToken: 'test-token-2',
  });
});

afterEach(() => {
  vi.useRealTimers();
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

async function renderConnectedPreview() {
  render(<EnginePreview />);
  const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
  const { editorPort, previewPort } = await connectRenderedPreview(iframe);
  return { iframe, editorPort, previewPort };
}

describe('built-in preview host acquisition', () => {
  it('rejects a delayed acquisition from a replaced source', async () => {
    type Session = Awaited<ReturnType<typeof window.noveltea.getBuiltinPreviewSession>>;
    let complete!: (value: Session) => void;
    vi.mocked(window.noveltea.getBuiltinPreviewSession).mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          complete = resolve;
        }),
    );
    const { result, rerender } = renderHook(
      ({ source }: { source: EnginePreviewSource }) =>
        useEnginePreviewHost({ embedded: true, source }),
      {
        initialProps: {
          source: { kind: 'builtin', scene: 'viewport-demo' } as EnginePreviewSource,
        },
      },
    );
    const old = result.current.loadSession;
    const acquisition = old();
    const rejection = expect(acquisition).rejects.toThrow('superseded');
    rerender({ source: { kind: 'project' } });
    await act(async () => {
      await result.current.loadSession();
    });
    const project = result.current.session;
    complete({
      url: 'http://localhost:5000/?sessionToken=stale',
      origin: 'http://localhost:5000',
      sessionToken: 'stale',
    });
    await rejection;
    expect(result.current.session).toBe(project);
    await expect(old()).rejects.toThrow('superseded');
  });

  it('does not need or acquire a Project session, including across Project changes', async () => {
    useProjectStore.setState({ projectSessionId: null });
    const { result } = renderHook(() =>
      useEnginePreviewHost({
        embedded: true,
        source: { kind: 'builtin', scene: 'viewport-demo' },
      }),
    );
    await act(async () => {
      await result.current.loadSession();
    });
    const session = result.current.session;
    const iframeKey = result.current.iframeKey;
    expect(session).not.toBeNull();
    expect(window.noveltea.getBuiltinPreviewSession).toHaveBeenCalledWith('viewport-demo');
    expect(window.noveltea.getEnginePreviewSession).not.toHaveBeenCalled();
    act(() =>
      useProjectStore.setState({ projectSessionId: '22222222-2222-4222-8222-222222222222' }),
    );
    expect(result.current.session).toBe(session);
    expect(result.current.iframeKey).toBe(iframeKey);
    await act(async () => {
      await result.current.loadSession(true);
    });
    expect(window.noveltea.reloadEnginePreview).not.toHaveBeenCalled();
    expect(result.current.iframeKey).toBe(iframeKey + 1);
  });
});

async function connectRenderedPreview(iframe: HTMLIFrameElement, waitForWorkspaceReady = true) {
  await waitFor(() => {
    window.dispatchEvent(
      new MessageEvent('message', {
        source: iframe.contentWindow,
        origin: 'http://127.0.0.1:5000',
        data: { type: 'noveltea-preview-hello', version: 1, sessionToken: 'test-token' },
      }),
    );
    expect(ports.length).toBeGreaterThanOrEqual(2);
  });
  const editorPort = ports.at(-2)!;
  const previewPort = ports.at(-1)!;
  await act(async () => {
    previewPort.postMessage({
      version: 1,
      type: 'ready',
      capabilities: [],
      hostGeneration: 1,
      transportGeneration: 1,
      activeShaderVariant: 'glsl-330',
    });
  });
  if (waitForWorkspaceReady) {
    await waitFor(() => expect(useWorkspaceStore.getState().previewConnectionState).toBe('ready'));
  }
  return { editorPort, previewPort };
}

function latestRequest(editorPort: FakePort, type: string) {
  return [...editorPort.sent]
    .reverse()
    .find((message) => (message as { type?: string }).type === type) as
    | { requestId: string }
    | undefined;
}

async function resolveLatest(editorPort: FakePort, previewPort: FakePort, type: string) {
  const request = latestRequest(editorPort, type);
  expect(request).toBeDefined();
  await act(async () => {
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: request!.requestId,
      ok: true,
    });
  });
}

describe('preview player transport', () => {
  it('correlates generation-scoped results and discards pending replies on replacement', async () => {
    render(<iframe title="Player transport" />);
    const iframe = screen.getByTitle('Player transport') as HTMLIFrameElement;
    const session = {
      url: 'http://127.0.0.1:5000/?sessionToken=test-token',
      origin: 'http://127.0.0.1:5000',
      sessionToken: 'test-token',
    };
    const { result } = renderHook(() =>
      usePreviewTransport({
        iframeRef: { current: iframe },
        session,
        onMessage: vi.fn(),
        onReady: vi.fn(),
        onError: vi.fn(),
      }),
    );
    const { editorPort, previewPort } = await connectRenderedPreview(iframe, false);
    const pendingHandle = result.current.requestPreviewPlayerHandle();
    const handleRequest = editorPort.sent.at(-1) as {
      requestId: string;
      leaseId: string;
      transportGeneration: number;
    };
    const handle = {
      leaseId: handleRequest.leaseId,
      transportGeneration: handleRequest.transportGeneration,
      sessionGeneration: 2,
      backendGeneration: 3,
    };
    previewPort.postMessage({
      version: 1,
      type: 'preview-player-handle-result',
      requestId: handleRequest.requestId,
      handle,
    });
    expect(await pendingHandle).toEqual(handle);
    const rollback = {
      enabled: true,
      canRollback: false,
      canRollforward: false,
      rollbackDepth: 0,
      rollforwardDepth: 0,
      retainedBytes: 0,
      memoryBudgetBytes: 1024,
    };
    function reply(
      requestId: string,
      body: Record<string, unknown>,
      generations = { sessionGeneration: 2, backendGeneration: 3 },
    ) {
      previewPort.postMessage({
        version: 1,
        type: 'preview-player-result',
        requestId,
        requestHandle: handle,
        response: {
          schema: 'noveltea.editor.preview-player-response',
          version: 1,
          ...generations,
          ok: true,
          diagnostics: [],
          result: body,
        },
      });
    }
    const inspect = result.current.requestPreviewPlayer(handle, {
      type: 'preview.rollback.inspect',
    });
    reply(latestRequest(editorPort, 'preview-player-request')!.requestId, rollback);
    expect(await inspect).toEqual({ handle, rollback });
    const malformed = result.current.requestPreviewPlayer(handle, {
      type: 'preview.rollback.inspect',
    });
    const malformedCheck = expect(malformed).rejects.toThrow('invalid player result');
    reply(latestRequest(editorPort, 'preview-player-request')!.requestId, {
      ...rollback,
      retainedBytes: -1,
    });
    await malformedCheck;
    const stale = result.current.requestPreviewPlayer(handle, {
      type: 'preview.profile.seed',
      seen: [{ kind: 'scene-choice', recordId: 'scene', stepId: 'step', optionId: 'option' }],
    });
    const staleCheck = expect(stale).rejects.toMatchObject({
      code: 'preview.runtime.stale_handle',
    });
    reply(
      latestRequest(editorPort, 'preview-player-request')!.requestId,
      {},
      { sessionGeneration: 3, backendGeneration: 4 },
    );
    await staleCheck;
    const canceled = result.current.requestPreviewPlayer(handle, {
      type: 'preview.rollback.inspect',
    });
    const canceledId = latestRequest(editorPort, 'preview-player-request')!.requestId;
    const canceledCheck = expect(canceled).rejects.toMatchObject({
      code: 'preview.runtime.stale_handle',
    });
    const replacement = result.current.runtimeReset();
    await canceledCheck;
    reply(canceledId, rollback);
    await resolveLatest(editorPort, previewPort, 'runtime-reset');
    await replacement;
    const reset = result.current.requestPreviewPlayer(handle, { type: 'preview.profile.reset' });
    reply(
      latestRequest(editorPort, 'preview-player-request')!.requestId,
      {},
      { sessionGeneration: 3, backendGeneration: 4 },
    );
    expect(await reset).toEqual({
      handle: { ...handle, sessionGeneration: 3, backendGeneration: 4 },
    });
  });
});

describe('EnginePreview', () => {
  it('forwards Stage input immediately after releases and revokes a failed Edit configuration', async () => {
    render(<iframe title="Stage transport" />);
    const iframe = screen.getByTitle('Stage transport') as HTMLIFrameElement;
    const onMessage = vi.fn(() => false);
    const { result } = renderHook(() =>
      usePreviewTransport({
        iframeRef: { current: iframe },
        session: {
          url: 'http://127.0.0.1:5000/?sessionToken=test-token',
          origin: 'http://127.0.0.1:5000',
          sessionToken: 'test-token',
        },
        onMessage,
        onReady: vi.fn(),
        onError: vi.fn(),
      }),
    );
    const { editorPort, previewPort } = await connectRenderedPreview(iframe, false);
    const config: StageViewportEditConfig = {
      configurationId: 'stage-edit',
      routeId: 'stage-lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      revision: 'sha256:' + '1'.repeat(64),
      nodePath: ['sprite'],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
    };
    const configured = result.current.setStageViewportEdit(config);
    await resolveLatest(editorPort, previewPort, 'set-stage-viewport-edit');
    await configured;
    expect(result.current.stageInputConfiguration()).toMatchObject({ ...config, hostInput: true });
    const release = {
      version: 1,
      type: 'stage-viewport-drag',
      phase: 'release',
      configurationId: config.configurationId,
      routeId: config.routeId,
      dragId: 'first',
      position: [1, 0, 0],
    };
    const input: StageViewportInput = {
      kind: 'down',
      configurationId: config.configurationId,
      routeId: config.routeId,
      pointerId: 1,
      button: 0,
      buttons: 1,
      point: [0.5, 0.5],
      shiftKey: false,
    };
    previewPort.postMessage(release);
    result.current.sendStageInput(input);
    expect(editorPort.sent.at(-1)).toMatchObject({ type: 'stage-viewport-input', ...input });
    const hover: StageViewportInput = {
      kind: 'hover',
      configurationId: config.configurationId,
      routeId: config.routeId,
      point: [0.4, 0.6],
      hoverEpoch: 3,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      spaceKey: false,
    };
    const sameOwner = result.current.setStageViewportEdit({ ...config, tool: 'rotate' });
    const pendingCount = editorPort.sent.length;
    result.current.sendStageInput(hover);
    expect(editorPort.sent).toHaveLength(pendingCount);
    await resolveLatest(editorPort, previewPort, 'set-stage-viewport-edit');
    await sameOwner;
    const rejectedSameOwner = result.current.setStageViewportEdit({ ...config, tool: 'scale' });
    const sameOwnerFailure = expect(rejectedSameOwner).rejects.toThrow('stale');
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: latestRequest(editorPort, 'set-stage-viewport-edit')!.requestId,
      ok: false,
      error: 'stale',
    });
    await sameOwnerFailure;
    expect(result.current.stageInputConfiguration()).toMatchObject({
      ...config,
      tool: 'rotate',
      hostInput: true,
    });
    // The last admitted request may differ from the snapshot visible while
    // two same-owner replacements are outstanding.
    const firstReplacement = result.current.setStageViewportEdit({ ...config, tool: 'scale' });
    const firstRequest = latestRequest(editorPort, 'set-stage-viewport-edit')!.requestId;
    const secondReplacement = result.current.setStageViewportEdit({ ...config, tool: 'move' });
    const secondRequest = latestRequest(editorPort, 'set-stage-viewport-edit')!.requestId;
    const secondFailure = expect(secondReplacement).rejects.toThrow('stale');
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: firstRequest,
      ok: true,
    });
    await firstReplacement;
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: secondRequest,
      ok: false,
      error: 'stale',
    });
    await secondFailure;
    expect(result.current.stageInputConfiguration()).toMatchObject({
      ...config,
      tool: 'scale',
      hostInput: true,
    });
    result.current.sendStageInput(hover);
    expect(editorPort.sent.at(-1)).toEqual({ version: 1, type: 'stage-viewport-input', ...hover });
    const sweepStart = editorPort.sent.length;
    for (let i = 0; i < 120; i++) {
      const sample: StageViewportInput = {
        ...hover,
        hoverEpoch: 4 + i,
        point: [i / 120, 0.5],
      };
      result.current.sendStageInput(sample);
      expect(editorPort.sent.at(-1)).toEqual({
        version: 1,
        type: 'stage-viewport-input',
        ...sample,
      });
    }
    expect(editorPort.sent).toHaveLength(sweepStart + 120);
    expect(window.noveltea.getEnginePreviewSession).not.toHaveBeenCalled();
    expect(window.noveltea.reloadEnginePreview).not.toHaveBeenCalled();
    const cursor = {
      version: 1,
      type: 'stage-viewport-hover',
      configurationId: config.configurationId,
      routeId: config.routeId,
      hoverEpoch: 3,
      cursor: 'grab',
    };
    previewPort.postMessage(cursor);
    expect(onMessage).toHaveBeenLastCalledWith(cursor);
    onMessage.mockReturnValue(true);
    previewPort.postMessage({ ...release, dragId: 'accepted' });
    const sent = editorPort.sent.length;
    result.current.sendStageInput(input);
    expect(editorPort.sent).toHaveLength(sent + 1);
    expect(editorPort.sent.at(-1)).toMatchObject({ type: 'stage-viewport-input', ...input });
    const replacement = {
      ...config,
      configurationId: 'stage-edit-2',
      revision: 'sha256:' + '2'.repeat(64),
    };
    const changed = result.current.setStageViewportEdit(replacement);
    await resolveLatest(editorPort, previewPort, 'set-stage-viewport-edit');
    await changed;
    result.current.sendStageInput({ ...input, configurationId: replacement.configurationId });
    expect(editorPort.sent.at(-1)).toMatchObject({
      type: 'stage-viewport-input',
      ...input,
      configurationId: replacement.configurationId,
    });
    const failed = result.current.setStageViewportEdit({
      ...replacement,
      configurationId: 'failed',
    });
    const rejected = expect(failed).rejects.toThrow('stale');
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: latestRequest(editorPort, 'set-stage-viewport-edit')!.requestId,
      ok: false,
      error: 'stale',
    });
    await rejected;
    expect(result.current.stageInputConfiguration()).toBeNull();
  });

  it('revokes read-only Room mount authority on every full publication', async () => {
    render(<iframe title="Room rebase transport" />);
    const iframe = screen.getByTitle('Room rebase transport') as HTMLIFrameElement;
    const { result } = renderHook(() =>
      usePreviewTransport({
        iframeRef: { current: iframe },
        session: {
          url: 'http://127.0.0.1:5000/?sessionToken=test-token',
          origin: 'http://127.0.0.1:5000',
          sessionToken: 'test-token',
        },
        onMessage: vi.fn(() => false),
        onReady: vi.fn(),
        onError: vi.fn(),
      }),
    );
    const { editorPort, previewPort } = await connectRenderedPreview(iframe, false);
    const rev1 = 'sha256:' + '1'.repeat(64);
    const rev2 = 'sha256:' + '2'.repeat(64);
    const rev3 = 'sha256:' + '3'.repeat(64);
    const config: StageViewportEditConfig = {
      configurationId: 'room-edit',
      routeId: 'room-lease',
      projectInstanceId: 'project',
      recordId: 'hall',
      ownerKind: 'room-preview',
      revision: rev1,
      nodePath: [],
      viewportShortcuts: effectiveViewportShortcutBindings({}, 'linux'),
      tool: 'select',
    };
    const configured = result.current.setStageViewportEdit(config);
    await resolveLatest(editorPort, previewPort, 'set-stage-viewport-edit');
    await configured;

    const dummyDoc = {
      kind: 'room-preview' as const,
      recordId: 'hall',
      projectInstanceId: 'project',
      projectRevision: 1,
      inputRevision: 'input-1',
      revision: rev2,
      resourceRevision: 'sha256:' + '9'.repeat(64),
      resources: [],
      data: {},
    };
    const rebased = result.current.applyFocusedEditorDocument(dummyDoc as never, 2, ['room-1']);
    const rebaseRequestId = latestRequest(editorPort, 'apply-focused-editor-document')!.requestId;
    previewPort.postMessage({
      version: 1,
      type: 'focused-document-applied',
      requestId: rebaseRequestId,
      hostGeneration: 1,
      applySequence: 2,
      result: {
        disposition: 'applied',
        projectInstanceId: 'project',
        kind: 'room-preview',
        recordId: 'hall',
        revision: rev2,
        resourceStageGeneration: 1,
      },
      diagnostics: [],
    });
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: rebaseRequestId,
      ok: true,
    });
    await rebased;
    expect(result.current.stageInputConfiguration()).toBeNull();
    const reconfigured = result.current.setStageViewportEdit({ ...config, revision: rev2 });
    await resolveLatest(editorPort, previewPort, 'set-stage-viewport-edit');
    await reconfigured;
    const replaced = result.current.applyFocusedEditorDocument(
      { ...dummyDoc, revision: rev3 } as never,
      3,
    );
    const replaceRequestId = latestRequest(editorPort, 'apply-focused-editor-document')!.requestId;
    previewPort.postMessage({
      version: 1,
      type: 'focused-document-applied',
      requestId: replaceRequestId,
      hostGeneration: 1,
      applySequence: 3,
      result: {
        disposition: 'applied',
        projectInstanceId: 'project',
        kind: 'room-preview',
        recordId: 'hall',
        revision: rev3,
        resourceStageGeneration: 1,
      },
      diagnostics: [],
    });
    previewPort.postMessage({
      version: 1,
      type: 'command-result',
      requestId: replaceRequestId,
      ok: true,
    });
    await replaced;
    expect(result.current.stageInputConfiguration()).toBeNull();
  });

  it('marks embedded visual-only hosts so the native preview starts without audio', async () => {
    const { result } = renderHook(() =>
      useEnginePreviewHost({ embedded: true, audioEnabled: false }),
    );

    await act(async () => {
      await result.current.loadSession();
    });

    expect(result.current.iframeSrc).toContain('audio=0');
  });

  it('renders and activates the lower-level iframe host without group DOM ancestry', async () => {
    const iframeRef = { current: null };
    const onActivateContainingGroup = vi.fn();
    render(
      <EnginePreviewHost
        iframeRef={iframeRef}
        iframeKey={0}
        iframeSrc="http://localhost:4173/widget.html"
        embedded={true}
        connectionState="loading"
        className="absolute inset-0"
        iframeClassName="size-full border-0"
        showConnectionOverlay={false}
        onActivateContainingGroup={onActivateContainingGroup}
        onConnecting={() => undefined}
        onError={() => undefined}
      />,
    );

    expect(screen.getByTitle('NovelTea engine preview')).toHaveAttribute(
      'src',
      'http://localhost:4173/widget.html',
    );
    expect(screen.queryByText('loading')).not.toBeInTheDocument();
    expect(usePreviewManagerStore.getState().sessionsById).toEqual({});
    fireEvent.pointerDown(screen.getByTitle('NovelTea engine preview'));
    await waitFor(() => expect(onActivateContainingGroup).toHaveBeenCalledWith(undefined));
  });

  it('loads a preview session into an iframe src', async () => {
    render(<EnginePreview />);
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    expect(iframe.src).toBe('http://127.0.0.1:5000/?sessionToken=test-token&audio=0');
    expect(window.noveltea.getEnginePreviewSession).toHaveBeenCalledTimes(1);
  });

  it('activates the containing workbench group when the preview iframe receives click focus or child interaction', async () => {
    useWorkbenchStore.setState({
      layout: {
        kind: 'split',
        id: 'split',
        direction: 'horizontal',
        children: [
          { kind: 'group', groupId: 'left' },
          { kind: 'group', groupId: 'right' },
        ],
        sizesByChild: { 'group:left': 50, 'group:right': 50 },
      },
      groupsById: {
        left: { id: 'left', tabIds: ['tab:left'], activeTabId: 'tab:left' },
        right: { id: 'right', tabIds: ['tab:right'], activeTabId: 'tab:right' },
      },
      tabsById: {
        'tab:left': {
          id: 'tab:left',
          title: 'Left',
          editorType: 'raw-json',
          resource: { kind: 'raw', stableId: 'left' },
        },
        'tab:right': {
          id: 'tab:right',
          title: 'Right',
          editorType: 'engine-preview',
          resource: { kind: 'preview', stableId: 'preview:right' },
        },
      },
      activeGroupId: 'left',
      recentlyClosedTabs: [],
    });
    render(
      <div data-workbench-group-id="right">
        <EnginePreview />
      </div>,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    await act(() => iframe.dispatchEvent(new Event('pointerdown', { bubbles: true })));
    await waitFor(() => expect(useWorkbenchStore.getState().activeGroupId).toBe('right'));
    useWorkbenchStore.setState({ activeGroupId: 'left' });
    act(() => iframe.focus());
    await waitFor(() => expect(useWorkbenchStore.getState().activeGroupId).toBe('right'));
    useWorkbenchStore.setState({ activeGroupId: 'left' });
    await act(async () => {
      window.dispatchEvent(
        new MessageEvent('message', {
          source: iframe.contentWindow,
          origin: 'http://127.0.0.1:5000',
          data: { type: 'noveltea-preview-hello', version: 1, sessionToken: 'test-token' },
        }),
      );
      const previewPort = ports.at(-1);
      previewPort?.postMessage({
        version: 1,
        type: 'ready',
        capabilities: [],
        hostGeneration: 1,
        transportGeneration: 1,
        activeShaderVariant: 'glsl-330',
      });
      previewPort?.postMessage({
        version: 1,
        type: 'preview-interacted',
        interaction: 'pointer',
      });
    });
    await waitFor(() => expect(useWorkbenchStore.getState().activeGroupId).toBe('right'));
  });

  it('prefers explicit editor location when preview interaction DOM ancestry is stale', async () => {
    useWorkbenchStore.setState({
      layout: {
        kind: 'split',
        id: 'split',
        direction: 'horizontal',
        children: [
          { kind: 'group', groupId: 'left' },
          { kind: 'group', groupId: 'right' },
        ],
        sizesByChild: { 'group:left': 50, 'group:right': 50 },
      },
      groupsById: {
        left: { id: 'left', tabIds: ['tab:left'], activeTabId: 'tab:left' },
        right: { id: 'right', tabIds: ['tab:right'], activeTabId: 'tab:right' },
      },
      tabsById: {
        'tab:left': {
          id: 'tab:left',
          title: 'Left',
          editorType: 'raw-json',
          resource: { kind: 'raw', stableId: 'left' },
        },
        'tab:right': {
          id: 'tab:right',
          title: 'Right',
          editorType: 'engine-preview',
          resource: { kind: 'preview', stableId: 'preview:right' },
        },
      },
      activeGroupId: 'left',
      recentlyClosedTabs: [],
    });
    render(
      <div data-workbench-group-id="left">
        <WorkbenchEditorLocationProvider
          location={{
            tabId: 'tab:right',
            groupId: 'right',
            isActiveInGroup: true,
            isVisible: true,
          }}
        >
          <EnginePreview />
        </WorkbenchEditorLocationProvider>
      </div>,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { previewPort } = await connectRenderedPreview(iframe);
    await act(async () => {
      previewPort?.postMessage({
        version: 1,
        type: 'preview-interacted',
        interaction: 'pointer',
      });
    });
    await waitFor(() => expect(useWorkbenchStore.getState().activeGroupId).toBe('right'));
  });

  it('starts the primary editor preview when ready', async () => {
    const { editorPort } = await renderConnectedPreview();
    expect(editorPort.sent).toContainEqual({
      version: 1,
      type: 'play',
      requestId: expect.any(String),
    });
    expect(
      usePreviewManagerStore.getState().sessionsById[PRIMARY_PREVIEW_SESSION_ID],
    ).toMatchObject({
      kind: 'primary-runtime',
      status: 'ready',
    });
  });

  it('loads authored Layout previews with one typed display and scale environment', async () => {
    const document = {
      kind: 'layout-preview' as const,
      recordId: 'layout-a',
      revision: 'rev-1',
      data: { scalePolicy: { ui: 'ignore', text: 'inherit' } },
    };
    render(<EnginePreview previewMode="layout" previewDocument={document} />);
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await resolveLatest(editorPort, previewPort, 'set-preview-mode');
    await waitFor(() => expect(latestRequest(editorPort, 'load-preview-document')).toBeDefined());
    expect(editorPort.sent).toContainEqual({
      version: 1,
      type: 'load-preview-document',
      requestId: expect.any(String),
      document,
      environment: {
        profile: {
          name: 'project',
          nativeResolution: { width: 1920, height: 1080 },
          scalePolicy: { ui: 'ignore', text: 'inherit' },
        },
        project: {
          referenceResolution: { width: 1920, height: 1080 },
          worldRasterPolicy: 'capped',
          barColor: '#000000',
          accessibility: {
            uiScale: { enabled: true, minimum: 1, maximum: 2 },
            textScale: { enabled: true, minimum: 1, maximum: 2 },
          },
        },
      },
    });
    expect(
      editorPort.sent.some(
        (message) => (message as { type?: string }).type === 'set-preview-display-profile',
      ),
    ).toBe(false);
  });

  it('updates capabilities from ready and capabilities messages', async () => {
    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'capabilities',
        capabilities: ['runtime-debug', 'snapshots'],
      });
    });
    expect(
      usePreviewManagerStore.getState().sessionsById[PRIMARY_PREVIEW_SESSION_ID],
    ).toMatchObject({
      status: 'ready',
      capabilities: ['runtime-debug', 'snapshots'],
    });
  });

  it('resolves command request and response messages for controls', async () => {
    const user = userEvent.setup();
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() =>
              void controller
                .requestPreviewState()
                .then(() => useWorkspaceStore.getState().setStatusMessage('request resolved'))
            }
          >
            Request state
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request state'));
    const request = editorPort.sent.find(
      (message) => (message as { type?: string }).type === 'request-preview-state',
    ) as { requestId: string } | undefined;
    expect(request).toBeDefined();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: request!.requestId,
        ok: true,
      });
    });
    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe('request resolved'),
    );
  });

  it('resolves an asset profiler request only after a matching payload and success acknowledgement', async () => {
    const user = userEvent.setup();
    let profilerRequest: Promise<unknown> | null = null;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              profilerRequest = controller.requestAssetProfiler();
            }}
          >
            Request profiler
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request profiler'));
    const request = latestRequest(editorPort, 'runtime-request-asset-profiler');
    expect(request).toBeDefined();

    let settled = false;
    void profilerRequest!.then(
      () => {
        settled = true;
      },
      () => {
        settled = true;
      },
    );
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-asset-profiler',
        requestId: request!.requestId,
        payload: assetProfilerFullPayload(),
      });
    });
    expect(settled).toBe(false);

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: request!.requestId,
        ok: true,
      });
    });
    await expect(profilerRequest).resolves.toMatchObject({ kind: 'full', sessionId: '1' });
  });

  it('resolves a debug-report request only after the typed report and success acknowledgement', async () => {
    const user = userEvent.setup();
    let debugReportRequest: Promise<unknown> | null = null;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              debugReportRequest = controller.requestDevtoolsDebugReport();
            }}
          >
            Request debug report
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request debug report'));
    const request = latestRequest(editorPort, 'devtools-request-debug-report');
    expect(request).toBeDefined();

    let settled = false;
    void debugReportRequest!.then(
      () => {
        settled = true;
      },
      () => {
        settled = true;
      },
    );
    const report = devtoolsDebugReportFixture();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'devtools-debug-report',
        requestId: request!.requestId,
        report,
      });
    });
    expect(settled).toBe(false);

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: request!.requestId,
        ok: true,
      });
    });
    await expect(debugReportRequest).resolves.toEqual(report);
  });

  it('rejects asset profiler payloads carrying retired version fields immediately', async () => {
    const user = userEvent.setup();
    let profilerRequest: Promise<unknown> | null = null;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              profilerRequest = controller.requestAssetProfiler();
            }}
          >
            Request profiler
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request profiler'));
    const request = latestRequest(editorPort, 'runtime-request-asset-profiler');
    expect(request).toBeDefined();
    const rejection = profilerRequest!.then(
      () => null,
      (error: unknown) => error,
    );

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-asset-profiler',
        requestId: request!.requestId,
        payload: { ...assetProfilerFullPayload(), schemaVersion: 4 },
      });
    });
    await expect(rejection).resolves.toMatchObject({
      code: 'asset-profiler.invalid-payload',
    });
    expect(useWorkspaceStore.getState().previewConnectionState).toBe('ready');
  });

  it('rejects missing or mismatched asset profiler payloads instead of accepting an acknowledgement', async () => {
    const user = userEvent.setup();
    let profilerRequest: Promise<unknown> | null = null;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              profilerRequest = controller.requestAssetProfiler();
            }}
          >
            Request profiler
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request profiler'));
    const request = latestRequest(editorPort, 'runtime-request-asset-profiler');
    expect(request).toBeDefined();
    const rejection = profilerRequest!.then(
      () => null,
      (error: unknown) => error,
    );

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-asset-profiler',
        requestId: `${request!.requestId}-other`,
        payload: assetProfilerFullPayload(),
      });
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: request!.requestId,
        ok: true,
      });
    });
    await expect(rejection).resolves.toMatchObject({
      code: 'asset-profiler.missing-payload',
    });
  });

  it('preserves runtime error codes on failed asset profiler commands', async () => {
    const user = userEvent.setup();
    let profilerRequest: Promise<unknown> | null = null;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              profilerRequest = controller.requestAssetProfiler();
            }}
          >
            Request profiler
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort, previewPort } = await connectRenderedPreview(iframe);
    await user.click(screen.getByText('Request profiler'));
    const request = latestRequest(editorPort, 'runtime-request-asset-profiler');
    expect(request).toBeDefined();
    const rejection = profilerRequest!.then(
      () => null,
      (error: unknown) => error,
    );

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: request!.requestId,
        ok: false,
        error: 'Profiler session changed.',
        errorCode: 'assets.editor_profiler_session_mismatch',
      });
    });
    await expect(rejection).resolves.toMatchObject({
      message: 'Profiler session changed.',
      code: 'assets.editor_profiler_session_mismatch',
    });
  });

  it('records timed out command requests as transport errors', async () => {
    render(
      <EnginePreview
        renderControls={({ controller, sendRuntimeCommand }) => (
          <button
            type="button"
            onClick={() => sendRuntimeCommand(controller.requestPreviewState(), 'Requested state')}
          >
            Request state
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    await connectRenderedPreview(iframe);
    vi.useFakeTimers();
    fireEvent.click(screen.getByText('Request state'));
    await act(async () => {
      vi.advanceTimersByTime(5000);
    });
    vi.useRealTimers();
    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe(
        'Preview command timed out: request-preview-state',
      ),
    );
  });

  it('allows focused native publication to exceed the generic command timeout', async () => {
    let focusedRequest: ReturnType<
      import('@/hooks/use-engine-preview').EnginePreviewController['applyFocusedEditorDocument']
    > | null = null;
    const revision = `sha256:${'0'.repeat(64)}` as const;
    render(
      <EnginePreview
        renderControls={({ controller }) => (
          <button
            type="button"
            onClick={() => {
              focusedRequest = controller.applyFocusedEditorDocument(
                {
                  kind: 'room-preview',
                  recordId: 'room-a',
                  revision,
                  projectInstanceId: 'project-one',
                  projectRevision: 1,
                  inputRevision: revision,
                  resourceRevision: revision,
                  resources: [],
                  data: {},
                },
                1,
              );
            }}
          >
            Apply focused preview
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    await connectRenderedPreview(iframe);
    vi.useFakeTimers();
    fireEvent.click(screen.getByText('Apply focused preview'));
    const rejection = focusedRequest!.then(
      () => null,
      (error: unknown) => error,
    );
    let settled = false;
    void rejection.then(() => {
      settled = true;
    });

    await act(async () => {
      vi.advanceTimersByTime(5000);
      await Promise.resolve();
    });
    expect(settled).toBe(false);

    await act(async () => {
      vi.advanceTimersByTime(25_000);
    });
    vi.useRealTimers();
    await expect(rejection).resolves.toMatchObject({
      message: 'Preview command timed out: apply-focused-editor-document',
    });
  });

  it('remounts one iframe against the stable shared server session and closes its old port', async () => {
    const user = userEvent.setup();
    vi.mocked(window.noveltea.reloadEnginePreview).mockResolvedValue({
      url: 'http://127.0.0.1:5000/?sessionToken=test-token',
      origin: 'http://127.0.0.1:5000',
      sessionToken: 'test-token',
    });
    render(
      <EnginePreview
        renderControls={({ reload }) => (
          <button type="button" onClick={reload}>
            Reload preview
          </button>
        )}
      />,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    const { editorPort } = await connectRenderedPreview(iframe);
    act(() => {
      useWorkspaceStore.getState().addDevtoolsConsoleRecords([
        {
          sequence: '1',
          globalSequence: '1',
          hostGeneration: '1',
          runtimeGeneration: '1',
          frame: '1',
          severity: 'info',
          category: 'runtime',
          message: 'old host console',
          source: null,
          generationMarker: false,
        },
      ]);
      useWorkspaceStore.getState().addDevtoolsTraceRecords([
        {
          sequence: '1',
          firstSequence: '1',
          globalSequence: '2',
          firstGlobalSequence: '2',
          hostGeneration: '1',
          runtimeGeneration: '1',
          kind: 'generation',
          category: 'lifecycle',
          repeatCount: 1,
          firstFrame: '1',
          lastFrame: '1',
          input: null,
          debuggerMutation: null,
          detail: 'old host trace',
          generationMarker: true,
        },
      ]);
    });
    await user.click(await screen.findByText('Reload preview'));
    await waitFor(() => expect(window.noveltea.reloadEnginePreview).toHaveBeenCalled());
    expect(editorPort.closed).toBe(true);
    await waitFor(() => expect(screen.getByTitle('NovelTea engine preview')).not.toBe(iframe));
    expect((screen.getByTitle('NovelTea engine preview') as HTMLIFrameElement).src).toBe(
      'http://127.0.0.1:5000/?sessionToken=test-token&audio=0',
    );
    expect(useWorkspaceStore.getState().runtimeEvents).toEqual([]);
    expect(useWorkspaceStore.getState().runtimeTrace).toEqual([]);
  });

  it('minimal embedded previews load preview documents with embedded iframe params', async () => {
    const previewDocument = {
      kind: 'room-preview' as const,
      recordId: 'foyer',
      revision: 'rev-1',
      data: { label: 'Foyer' },
    };
    render(<EnginePreview chrome="minimal" previewMode="room" previewDocument={previewDocument} />);
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    expect(iframe.src).toContain('sessionToken=test-token');
    expect(iframe.src).toContain('demo=none');
    expect(iframe.src).toContain('noImgui=1');
    expect(iframe.src).not.toContain('maxDpr=');
    expect(iframe).toHaveClass('h-full', 'w-full');
    expect(iframe.style.position).toBe('');
    expect(iframe.style.transform).toBe('');
    const { editorPort, previewPort } = await connectRenderedPreview(iframe, false);
    await waitFor(() =>
      expect(editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-mode',
        requestId: expect.any(String),
        mode: 'room',
      }),
    );
    const modeRequest = editorPort.sent.find(
      (message) => (message as { type?: string }).type === 'set-preview-mode',
    ) as { requestId: string };
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: modeRequest.requestId,
        ok: true,
      });
    });
    expect(editorPort.sent).toContainEqual({
      version: 1,
      type: 'load-preview-document',
      requestId: expect.any(String),
      document: previewDocument,
    });
  });

  it('keeps ad-hoc runtime controls out of the generic preview chrome', async () => {
    await renderConnectedPreview();
    expect(screen.queryByLabelText('Start runtime')).not.toBeInTheDocument();
    expect(screen.queryByText('Continue')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Cap')).not.toBeInTheDocument();
  });

  it('does not report startup transport errors from a stale ready state before handshake', async () => {
    useWorkspaceStore.setState({ previewConnectionState: 'ready' });

    render(<EnginePreview />);
    await screen.findByTitle('NovelTea engine preview');
    await waitFor(() =>
      expect(useWorkspaceStore.getState().previewConnectionState).toBe('loading'),
    );

    expect(usePreviewManagerStore.getState().diagnosticOrder).toEqual([]);
  });

  it('sends engine rendering settings from editor preferences', async () => {
    usePreferencesStore.setState({
      showPreviewFpsCounter: true,
      previewRmlUiRasterSnap: 'text',
    });
    const { editorPort } = await renderConnectedPreview();
    expect(editorPort.sent).toContainEqual({
      version: 1,
      type: 'set-engine-settings',
      requestId: expect.any(String),
      settings: { showFpsCounter: true, fpsCap: 0, rmluiRasterSnap: 'text' },
    });
  });

  it('sends preview activity and requests a safe refresh when a dedicated preview becomes visible', async () => {
    const view = render(
      <div data-workbench-editor-pane="tab:preview" data-hidden="true" aria-hidden="true">
        <EnginePreview previewActivityRefreshOnVisible="preview-state" />
      </div>,
    );
    const iframe = (await screen.findByTitle('NovelTea engine preview')) as HTMLIFrameElement;
    await waitFor(() => {
      window.dispatchEvent(
        new MessageEvent('message', {
          source: iframe.contentWindow,
          origin: 'http://127.0.0.1:5000',
          data: { type: 'noveltea-preview-hello', version: 1, sessionToken: 'test-token' },
        }),
      );
      expect(ports.length).toBeGreaterThanOrEqual(2);
    });
    const editorPort = ports.at(-2)!;
    const previewPort = ports.at(-1)!;
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'ready',
        capabilities: [],
        hostGeneration: 1,
        transportGeneration: 1,
        activeShaderVariant: 'glsl-330',
      });
    });
    await waitFor(() =>
      expect(editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: false,
        visible: false,
      }),
    );
    expect(latestRequest(editorPort, 'request-preview-state')).toBeUndefined();

    view.rerender(
      <div data-workbench-editor-pane="tab:preview">
        <EnginePreview previewActivityRefreshOnVisible="preview-state" />
      </div>,
    );

    await waitFor(() =>
      expect(editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: true,
        visible: true,
      }),
    );
    await resolveLatest(editorPort, previewPort, 'set-preview-activity');
    await waitFor(() => expect(latestRequest(editorPort, 'request-preview-state')).toBeDefined());
    expect(
      editorPort.sent.filter((message) =>
        ['runtime-stop', 'runtime-reset', 'stop'].includes(
          String((message as { type?: string }).type),
        ),
      ),
    ).toEqual([]);
  });

  it('object-clicked updates selected runtime object and status', async () => {
    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'object-clicked',
        objectId: 'demo-triangle',
        position: { x: 0.5, y: 0.5 },
        pointerPosition: { x: 0.4, y: 0.6 },
      });
    });
    expect(useWorkspaceStore.getState().selectedRuntimeObjectId).toBe('demo-triangle');
    expect(useWorkspaceStore.getState().statusMessage).toBe(
      'Selected demo-triangle from engine preview',
    );
  });

  it('uses the engine Console stream instead of runtime mutation messages as Console history', async () => {
    const { previewPort } = await renderConnectedPreview();
    const before = useWorkspaceStore.getState().runtimeEvents.length;

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'fps-counter',
        fps: 60,
        frameTimeMs: 16.7,
        fpsCap: 60,
      });
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: 'poll-result',
        ok: true,
      });
    });

    expect(useWorkspaceStore.getState().runtimeEvents).toHaveLength(before);

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-event',
        event: {
          kind: 'variable-set',
          debugOnly: true,
          label: 'Set trust',
          oldValue: 2,
          newValue: 3,
        },
      });
    });

    expect(useWorkspaceStore.getState().runtimeEvents).toHaveLength(before);

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'devtools-console-delta',
        delta: {
          afterSequence: '0',
          earliestRetainedSequence: '1',
          latestSequence: '1',
          lostRecordCount: '0',
          historyGap: false,
          records: [
            {
              sequence: '1',
              globalSequence: '2',
              hostGeneration: '1',
              runtimeGeneration: '3',
              frame: '9',
              severity: 'info',
              category: 'debugger',
              message: 'set variable trust',
              source: null,
              generationMarker: false,
            },
          ],
        },
      });
    });

    expect(useWorkspaceStore.getState().runtimeEvents[0]).toMatchObject({
      label: 'set variable trust',
      severity: 'info',
      category: 'debugger',
    });
  });

  it('runtime errors are recorded as preview diagnostics', async () => {
    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({ version: 1, type: 'runtime-error', message: 'preview failed' });
    });
    const diagnostics = usePreviewManagerStore
      .getState()
      .diagnosticOrder.map((id) => usePreviewManagerStore.getState().diagnosticsById[id]);
    expect(diagnostics[0]).toMatchObject({
      severity: 'error',
      source: 'runtime',
      message: 'preview failed',
    });
  });

  it('preview diagnostics are recorded from preview messages', async () => {
    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'preview-diagnostic',
        diagnostic: { severity: 'warning', message: 'layout fallback used', path: 'rooms.foyer' },
      });
    });
    const diagnostics = usePreviewManagerStore
      .getState()
      .diagnosticOrder.map((id) => usePreviewManagerStore.getState().diagnosticsById[id]);
    expect(diagnostics[0]).toMatchObject({
      severity: 'warning',
      source: 'runtime',
      message: 'layout fallback used',
      path: 'rooms.foyer',
    });
  });

  it('missing preview build displays the build instruction', async () => {
    vi.mocked(window.noveltea.getEnginePreviewSession).mockRejectedValueOnce(new Error('missing'));
    render(<EnginePreview />);
    expect(await screen.findByText('Engine preview build not found')).toBeInTheDocument();
    expect(screen.getByText('pnpm engine:preview:build')).toBeInTheDocument();
  });
});
