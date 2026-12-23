import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { createHash, randomBytes } from 'node:crypto';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { FullGamePreviewEditor } from '@/editors/preview/FullGamePreviewEditor';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { useProjectStore } from '@/project/project-store';
import { useCommandStore } from '@/commands/command-store';
import { useAssetProfilerStore } from '@/asset-profiler/asset-profiler-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultInteractableData } from '../../shared/project-schema/authoring-interactables';
import { defaultHotspotBehavior } from '../../shared/project-schema/authoring-hotspots';
import { defaultVerbData } from '../../shared/project-schema/authoring-verbs';
import type { DevtoolsSnapshot, PreviewClickableTarget } from '../../shared/preview-protocol';

vi.mock('react-resizable-panels', () => ({
  Group: ({ children }: { children: React.ReactNode }) => <div>{children}</div>,
  Panel: ({ children }: { children: React.ReactNode }) => <div>{children}</div>,
  Separator: ({ children, ...props }: React.HTMLAttributes<HTMLDivElement>) => (
    <div {...props}>{children}</div>
  ),
}));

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
    statusMessage: 'Preview disconnected',
  });
  usePreferencesStore.setState({ showPreviewFpsCounter: false });
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
  usePendingInputStore.getState().resetPendingInputs();
  useAssetProfilerStore.getState().resetForEditorReload();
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
  // The renderer consumes a main-owned native runtime artifact. Play/Devtools
  // tests exercise host transport and stale fingerprint behavior; C++ and
  // installed CLI tests independently certify the compiled artifact bytes.
  Object.defineProperty(window.noveltea, 'nativeProjectPrepareRuntime', {
    configurable: true,
    value: vi.fn(async () => {
      const document = useProjectStore.getState().document as Record<string, unknown> | null;
      const content = document
        ? Object.fromEntries(Object.entries(document).filter(([key]) => key !== 'editor'))
        : {};
      const fingerprint = `sha256:${createHash('sha256').update(JSON.stringify(content)).digest('hex')}`;
      if (document && !document.entrypoint) {
        return {
          status: 'blocked' as const,
          diagnostics: [
            {
              code: 'runtime.entrypoint.missing',
              severity: 'error',
              path: '/entrypoint',
              message: 'Choose a gameplay entrypoint before running or packaging the project.',
              boundaries: ['runtime-package'],
              ownerPaths: ['/entrypoint'],
            },
          ],
        };
      }
      const interactables =
        (document?.interactables as
          | Record<
              string,
              {
                data?: {
                  presentation?: {
                    inputRegions?: { sampleVisualAlpha?: boolean }[];
                    visual?: unknown;
                    mesh?: unknown;
                  };
                };
              }
            >
          | undefined) ?? {};
      if (
        Object.values(interactables).some(
          (record) =>
            record?.data?.presentation?.inputRegions?.some((region) => region.sampleVisualAlpha) &&
            !record.data.presentation.visual &&
            !record.data.presentation.mesh,
        )
      ) {
        return {
          status: 'blocked' as const,
          diagnostics: [
            {
              code: 'runtime.hotspot.visual-missing',
              severity: 'error',
              path: '/interactables/new-interactable',
              message: 'Alpha hotspot mode requires a Visual. Add a Visual or switch hotspot mode.',
              boundaries: ['runtime-package'],
              ownerPaths: ['/interactables/new-interactable'],
            },
          ],
        };
      }
      return {
        status: 'prepared' as const,
        artifactHandle: randomBytes(16).toString('hex'),
        sourceFingerprint: fingerprint,
        diagnostics: [],
      };
    }),
  });
});

afterEach(() => {
  vi.unstubAllGlobals();
  vi.restoreAllMocks();
});

async function renderConnectedPreview(capabilities: string[] = []) {
  useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
  render(<FullGamePreviewEditor />);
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
      capabilities,
      hostGeneration: 1,
      transportGeneration: 1,
      activeShaderVariant: 'glsl-330',
    });
  });
  await waitFor(() => expect(useWorkspaceStore.getState().previewConnectionState).toBe('ready'));
  return { iframe, editorPort, previewPort };
}

async function renderConnectedPreviewInPane(hidden = false) {
  useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
  const view = render(
    <div
      data-workbench-editor-pane="tab:full-game-preview"
      data-hidden={hidden ? true : undefined}
      aria-hidden={hidden ? true : undefined}
    >
      <FullGamePreviewEditor />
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
  await waitFor(() => expect(useWorkspaceStore.getState().previewConnectionState).toBe('ready'));
  return { ...view, iframe, editorPort, previewPort };
}

function latestRequest(editorPort: FakePort, type: string) {
  return [...editorPort.sent]
    .reverse()
    .find((message) => (message as { type?: string }).type === type) as
    | { requestId: string }
    | undefined;
}

function requests(editorPort: FakePort, type: string) {
  return editorPort.sent.filter((message) => (message as { type?: string }).type === type);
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

function projectWithEntrypoint() {
  const project = createAuthoringProject();
  project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
  project.entrypoint = { kind: 'room', id: 'foyer' };
  return project;
}

function cloneProject<T>(project: T): T {
  return JSON.parse(JSON.stringify(project)) as T;
}

function devtoolsSnapshotFixture(): DevtoolsSnapshot {
  return {
    host: {
      platform: 'SDL3',
      renderer: 'WebGL',
      gpu: { vendor: '', device: '', acceleration: 'unknown' },
      videoHardware: {
        backend: 'browser-media',
        status: 'browser-managed',
        reason: 'Browser-managed decoding',
      },
      videoOccurrences: [],
      hostGeneration: 2,
      surface: {
        logicalWidth: 1280,
        logicalHeight: 720,
        framebufferWidth: 1280,
        framebufferHeight: 720,
        framebufferScaleX: 1,
        framebufferScaleY: 1,
      },
    },
    input: {
      referenceX: 640,
      referenceY: 360,
      pointerValid: true,
      lastEvent: 'mouse-motion',
      debugProcessed: true,
      debugConsumed: false,
      runtimeUiProcessed: true,
      runtimeUiConsumed: true,
      runtimeUiWantsPointer: true,
      gameplayEvent: true,
      gameplayAdmitted: false,
      gameplayBlockReason: 'runtime-ui',
      governingLayout: '17',
      governingLayoutMode: 'block-gameplay',
    },
    rmlui: [
      {
        name: 'game-ui',
        label: 'Game UI — dialogue-hud',
        lifecycleIdentity: 'game-ui:0:0:gameplay:block-gameplay:gameplay:ui-inherit-text-inherit',
        plane: 'game-ui',
        clock: 'gameplay',
        inputMode: 'block-gameplay',
        owner: 'gameplay',
        scaleDomain: 'ui-inherit-text-inherit',
        compositionGroup: 0,
        compatibilityGroup: 0,
        width: 1280,
        height: 720,
        mediaQueryWidth: 1280,
        mediaQueryHeight: 720,
        requestedUiScale: 1,
        textScaleFactor: 1,
        referenceToContextScaleX: 1,
        referenceToContextScaleY: 1,
        uiRasterScaleX: 1,
        uiRasterScaleY: 1,
        fontRasterScale: 1,
        hasInspectableDocuments: true,
        mouseInteracting: true,
        recentEventProcessed: true,
        recentEventConsumed: true,
        hover: {
          documentId: 'hud',
          tag: 'button',
          id: 'feature-lab-panel',
          classes: 'overlay',
          pointerEvents: 'auto',
        },
        focus: null,
      },
    ],
    rmluiDebugger: { available: true, visible: false, context: 'game-ui' },
    stage: {
      controllerMode: null,
      nodes: [],
      outputs: [],
      hit: null,
      referenceX: 640,
      referenceY: 360,
      pointerValid: true,
      captureActive: false,
      underPointer: 'room/foyer/hotspot/door',
      hovered: 'room/foyer/hotspot/door',
      pressed: null,
      hotspots: [
        {
          identity: 'room/foyer/hotspot/door',
          label: 'Door',
          conditionEligible: true,
          targetAvailable: true,
          target: 'room/foyer/exit/hall',
          highlight: 'default',
          cursor: 'system:pointer',
          preparedHitTarget: true,
          hitTestOrder: 0,
          inputOrder: 10,
          hitShape: 'rect',
          hitShapeX: 0.1,
          hitShapeY: 0.2,
          hitShapeWidth: 0.3,
          hitShapeHeight: 0.4,
          hitBoundsX: 10,
          hitBoundsY: 20,
          hitBoundsWidth: 100,
          hitBoundsHeight: 80,
          underPointer: true,
          hovered: true,
          pressed: false,
        },
      ],
    },
    tooling: {
      previewRunning: true,
      renderPerfLogging: false,
      nativeDebugUiAvailable: false,
      nativeDebugUiEnabled: false,
    },
    runtime: null,
  };
}

async function postInputSnapshot(
  previewPort: FakePort,
  options: {
    continue?: boolean;
    navigation?: Array<{
      exitId: string;
      direction: number;
      label: string;
      enabled: boolean;
    }>;
    choices?: Array<{
      kind: 'dialogue' | 'scene';
      id: string;
      label: string;
      enabled: boolean;
    }>;
    clickableTargets?: PreviewClickableTarget[];
  } = {},
) {
  const waitingKind = options.choices?.length
    ? 'choice'
    : options.navigation?.length
      ? 'navigation'
      : options.continue
        ? 'continue'
        : 'none';
  await act(async () => {
    previewPort.postMessage({
      version: 1,
      type: 'runtime-debug-snapshot',
      snapshot: {
        loaded: true,
        running: true,
        shellMode: 'gameplay',
        runtimeMode: 'room',
        waiting: {
          kind: waitingKind,
          canContinue: options.continue ?? false,
          reason: 'test input available',
        },
        availableInputs: {
          continue: options.continue ?? false,
          choices: options.choices ?? [],
          navigation: options.navigation ?? [],
          actions: [],
          verbOffers: [],
          verbMenuOpen: false,
          selectedSubjects: [],
          clickableTargets: options.clickableTargets ?? [],
        },
        variables: [],
        inventory: [],
        selectedSubjects: [],
        diagnostics: [],
        dialoguePresentation: { stageSlots: [], mediaSlots: [] },
        saveSnapshot: {},
        publication: {
          revision: 1,
          presentationRevision: 1,
          observationCount: 0,
          actorCount: 0,
          interactableCount: 0,
          propCount: 0,
          environmentCount: 0,
          layoutCount: 0,
          desiredAudioCount: 0,
          gameplayInstances: [],
        },
      },
    });
  });
}

describe('FullGamePreviewEditor', () => {
  it('prepares Play through the exact-revision native Project without invoking legacy preparation', async () => {
    const project = projectWithEntrypoint();
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: '11111111-1111-4111-8111-111111111111',
    });
    useCommandStore.getState().resetCommandHistory();
    useCommandStore.getState().enableNativeCommandMode(8);
    const nativePrepare = vi.fn().mockResolvedValue({
      status: 'blocked',
      diagnostics: [
        {
          code: 'native.runtime.prepare',
          severity: 'error',
          category: 'Native runtime preparation',
          path: '/rooms/start',
          message: 'Native working Room invalid',
          boundaries: ['runtime-package'],
          ownerPaths: ['/rooms/start'],
        },
      ],
      buildContext: { kind: 'canonical', shaderVariant: 'glsl-330' },
      cache: { scope: 'session-local', status: 'prepared' },
    });
    Object.defineProperty(window.noveltea, 'nativeProjectPrepareRuntime', {
      configurable: true,
      writable: true,
      value: nativePrepare,
    });
    try {
      await renderConnectedPreview();
      await waitFor(() =>
        expect(nativePrepare).toHaveBeenCalledWith(
          '11111111-1111-4111-8111-111111111111',
          8,
          'glsl-330',
          null,
        ),
      );
      expect('prepareEditorRuntime' in window.noveltea).toBe(false);
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectPrepareRuntime');
    }
  });
  it('connects the asset profiler when the open Play host advertises profiler support', async () => {
    await renderConnectedPreview(['asset-profiler-v1']);

    await waitFor(() => expect(useAssetProfilerStore.getState().status).not.toBe('disconnected'));
  });

  it('keeps Play connected when a stale preview rejects live asset-memory settings', async () => {
    const { editorPort, previewPort } = await renderConnectedPreview(['asset-profiler-v1']);

    let assetMemorySettingsRequest: { requestId: string } | undefined;
    await waitFor(() => {
      assetMemorySettingsRequest = editorPort.sent.find((message) => {
        const candidate = message as {
          type?: string;
          requestId?: string;
          settings?: { assetMemoryPolicy?: unknown };
        };
        return candidate.type === 'set-engine-settings' && !!candidate.settings?.assetMemoryPolicy;
      }) as { requestId: string } | undefined;
      expect(assetMemorySettingsRequest).toBeDefined();
    });

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: assetMemorySettingsRequest!.requestId,
        ok: false,
        error: 'Preview widget build does not export asset-memory policy reconfiguration.',
      });
    });

    await waitFor(() => expect(useWorkspaceStore.getState().previewConnectionState).toBe('ready'));
    expect(useAssetProfilerStore.getState().status).not.toBe('disconnected');
  });

  it('visually and semantically marks the selected inspector mode', async () => {
    const view = render(<FullGamePreviewEditor />);
    const user = userEvent.setup();

    const debug = await screen.findByRole('button', { name: 'Debug' });
    const recording = screen.getByRole('button', { name: 'Recording' });
    expect(debug).toHaveAttribute('aria-pressed', 'true');
    expect(recording).toHaveAttribute('aria-pressed', 'false');

    await user.click(recording);

    expect(debug).toHaveAttribute('aria-pressed', 'false');
    expect(recording).toHaveAttribute('aria-pressed', 'true');
    view.unmount();
  });

  it('requests and renders the shared Devtools Snapshot in the Play inspector', async () => {
    const user = userEvent.setup();
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const view = await renderConnectedPreview(['devtools-snapshot-v1', 'rmlui-debugger-v1']);
    await waitFor(() =>
      expect(latestRequest(view.editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(view.editorPort, view.previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(latestRequest(view.editorPort, 'devtools-request-snapshot')).toBeDefined(),
    );

    await act(async () => {
      view.previewPort.postMessage({
        version: 1,
        type: 'devtools-snapshot',
        requestId: latestRequest(view.editorPort, 'devtools-request-snapshot')!.requestId,
        snapshot: devtoolsSnapshotFixture(),
      });
    });

    expect(await screen.findByRole('button', { name: /Input routing/ })).toBeInTheDocument();
    expect(screen.getByText('blocked: runtime-ui')).toBeInTheDocument();
    expect(screen.getByText('Door')).toBeInTheDocument();
    expect(screen.getAllByText('Under pointer').length).toBeGreaterThan(0);

    await user.click(screen.getByRole('button', { name: /RmlUi state/ }));
    expect(screen.getByText('consumed last event')).toBeInTheDocument();
    expect(screen.getByText(/hud · button#feature-lab-panel/)).toBeInTheDocument();
    expect(screen.getByText(/media 1280×720/)).toBeInTheDocument();
  });

  it('presentation-pauses hidden Play without semantically stopping or resetting the runtime', async () => {
    const view = await renderConnectedPreviewInPane(false);
    await waitFor(() =>
      expect(latestRequest(view.editorPort, 'set-preview-activity')).toBeDefined(),
    );
    const initialRuntimeStopCount = requests(view.editorPort, 'runtime-stop').length;
    const initialRuntimeResetCount = requests(view.editorPort, 'runtime-reset').length;
    const initialStopCount = requests(view.editorPort, 'stop').length;
    const initialLoadCount = requests(view.editorPort, 'runtime-load-compiled-project').length;

    view.rerender(
      <div data-workbench-editor-pane="tab:full-game-preview" data-hidden="true" aria-hidden="true">
        <FullGamePreviewEditor />
      </div>,
    );

    await waitFor(() =>
      expect(view.editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: false,
        visible: false,
      }),
    );
    expect(requests(view.editorPort, 'runtime-stop')).toHaveLength(initialRuntimeStopCount);
    expect(requests(view.editorPort, 'runtime-reset')).toHaveLength(initialRuntimeResetCount);
    expect(requests(view.editorPort, 'stop')).toHaveLength(initialStopCount);
    expect(requests(view.editorPort, 'runtime-load-compiled-project')).toHaveLength(
      initialLoadCount,
    );
  });

  it('reactivates visible Play and requests a runtime debug snapshot refresh', async () => {
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const view = await renderConnectedPreviewInPane(true);
    await waitFor(() =>
      expect(latestRequest(view.editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(view.editorPort, view.previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(latestRequest(view.editorPort, 'runtime-request-debug-snapshot')).toBeDefined(),
    );
    const initialSnapshotRequestCount = requests(
      view.editorPort,
      'runtime-request-debug-snapshot',
    ).length;
    await waitFor(() =>
      expect(view.editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: false,
        visible: false,
      }),
    );

    view.rerender(
      <div data-workbench-editor-pane="tab:full-game-preview">
        <FullGamePreviewEditor />
      </div>,
    );

    await waitFor(() =>
      expect(view.editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: true,
        visible: true,
      }),
    );
    await resolveLatest(view.editorPort, view.previewPort, 'set-preview-activity');
    await waitFor(() => {
      expect(requests(view.editorPort, 'runtime-request-debug-snapshot').length).toBeGreaterThan(
        initialSnapshotRequestCount,
      );
    });
  });

  it('loads the active authoring project into the runtime preview before debugging', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareRuntime).toHaveBeenCalledWith(
        '11111111-1111-4111-8111-111111111111',
        0,
        'glsl-330',
        null,
      ),
    );
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    const request = latestRequest(editorPort, 'runtime-load-compiled-project');
    expect(request).toEqual({
      version: 1,
      type: 'runtime-load-compiled-project',
      requestId: expect.any(String),
      artifactHandle: expect.stringMatching(/^[a-f0-9]{32}$/u),
    });
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-request-debug-snapshot')).toBeDefined(),
    );
  });

  it('marks the Play session stale on runtime project edits without automatically reloading', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    const initialLoadCount = requests(editorPort, 'runtime-load-compiled-project').length;

    const edited = cloneProject(project);
    edited.project = { ...edited.project, name: 'Changed Project' };
    await act(async () => {
      admitNativeRendererCommandFixture(edited);
    });

    expect(
      await screen.findByText('Project changed since this Play session was loaded.'),
    ).toBeInTheDocument();
    expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(initialLoadCount);
  });

  it('does not mark stale for authoring edits that do not change the runtime export', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    const initialLoadCount = requests(editorPort, 'runtime-load-compiled-project').length;

    const edited = cloneProject(project);
    edited.editor = {
      ...edited.editor,
      explorer: { ...edited.editor.explorer, searchQuery: 'editor-only' },
    };
    await act(async () => {
      admitNativeRendererCommandFixture(edited);
    });

    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(initialLoadCount),
    );
    expect(
      screen.queryByText('Project changed since this Play session was loaded.'),
    ).not.toBeInTheDocument();
  });

  it('does not revoke a superseded artifact until its in-flight widget load settles', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    const first = latestRequest(editorPort, 'runtime-load-compiled-project') as {
      requestId: string;
      artifactHandle: string;
    };
    const edited = cloneProject(project);
    edited.project = { ...edited.project, name: 'Edit during transfer' };
    await act(async () => {
      admitNativeRendererCommandFixture(edited);
      useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    });
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareRuntime).toHaveBeenCalledTimes(2),
    );
    expect(window.noveltea.nativeProjectReleaseRuntime).not.toHaveBeenCalledWith(
      '11111111-1111-4111-8111-111111111111',
      first.artifactHandle,
    );
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: first.requestId,
        ok: true,
      });
    });
    await waitFor(() =>
      expect(window.noveltea.nativeProjectReleaseRuntime).toHaveBeenCalledWith(
        '11111111-1111-4111-8111-111111111111',
        first.artifactHandle,
      ),
    );
  });

  it('explicitly reloads the latest runtime project and clears stale state', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    const initialLoadCount = requests(editorPort, 'runtime-load-compiled-project').length;

    const edited = cloneProject(project);
    edited.project = { ...edited.project, name: 'Changed Project' };
    await act(async () => {
      admitNativeRendererCommandFixture(edited);
      useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    });
    expect(
      await screen.findByText('Project changed since this Play session was loaded.'),
    ).toBeInTheDocument();

    await user.click(screen.getByLabelText('Restart with latest project'));
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(
        initialLoadCount + 1,
      ),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    await waitFor(() =>
      expect(
        screen.queryByText('Project changed since this Play session was loaded.'),
      ).not.toBeInTheDocument(),
    );
    expect(latestRequest(editorPort, 'runtime-request-debug-snapshot')).toBeDefined();
  });

  it('retains the last runtime while blocked and reloads after correction without reopening', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    const initialLoadCount = requests(editorPort, 'runtime-load-compiled-project').length;

    const blocked = cloneProject(project);
    blocked.entrypoint = null;
    await act(async () => {
      admitNativeRendererCommandFixture(blocked);
      useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    });

    expect(await screen.findByLabelText('Play blockers')).toBeInTheDocument();
    const blocker = screen.getByRole('button', {
      name: /Play blocker \d+: Choose a gameplay entrypoint before running or packaging the project\./,
    });
    await user.hover(blocker);
    expect(
      await screen.findByText(
        'Choose a gameplay entrypoint before running or packaging the project.',
      ),
    ).toBeInTheDocument();
    expect(screen.getByLabelText('Reload engine preview')).toBeDisabled();
    expect(screen.getByLabelText('Reset game runtime')).toBeDisabled();
    expect(screen.queryByLabelText('Restart with latest project')).not.toBeInTheDocument();
    expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(initialLoadCount);

    const corrected = cloneProject(project);
    corrected.project = { ...corrected.project, name: 'Corrected Project' };
    await act(async () => {
      admitNativeRendererCommandFixture(corrected);
      useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    });
    await waitFor(() =>
      expect(
        screen.queryByRole('button', {
          name: /Play blocker \d+: Choose a gameplay entrypoint before running or packaging the project\./,
        }),
      ).not.toBeInTheDocument(),
    );
    expect(await screen.findByLabelText('Restart with latest project')).toBeEnabled();

    await user.click(screen.getByLabelText('Restart with latest project'));
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(
        initialLoadCount + 1,
      ),
    );
  });

  it('shows native preparation failures immediately, reports them as preview diagnostics, and retries without a click-triggered snapshot error', async () => {
    const user = userEvent.setup();
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    vi.mocked(window.noveltea.nativeProjectPrepareRuntime).mockRejectedValueOnce(
      new Error('Native Project is not admitted for this editor session.'),
    );
    const { editorPort, previewPort } = await renderConnectedPreview();
    const failure = await screen.findByRole('alert', { name: 'Play startup failed' });
    expect(failure).toHaveTextContent('Native Project is not admitted');
    expect(failure).toHaveClass('max-w-lg', 'text-center', 'overflow-y-auto');
    expect(failure.parentElement).toHaveClass('items-center', 'justify-center');
    expect(usePreviewManagerStore.getState().diagnosticOrder).toHaveLength(1);
    expect(
      usePreviewManagerStore.getState().diagnosticsById[
        usePreviewManagerStore.getState().diagnosticOrder[0]!
      ],
    ).toMatchObject({
      source: 'manager',
      severity: 'error',
      message:
        'Runtime preparation failed: Native Project is not admitted for this editor session.',
    });
    expect(requests(editorPort, 'runtime-request-debug-snapshot')).toHaveLength(0);
    expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(0);

    await user.click(screen.getByRole('button', { name: 'Retry Play preparation' }));
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareRuntime).toHaveBeenCalledTimes(2),
    );
    expect(
      await vi.mocked(window.noveltea.nativeProjectPrepareRuntime).mock.results[1]!.value,
    ).toMatchObject({ status: 'prepared' });
    await waitFor(() =>
      expect(screen.queryByRole('alert', { name: 'Play startup failed' })).toBeNull(),
    );
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(1),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-request-debug-snapshot')).toHaveLength(1),
    );
    expect(screen.queryByRole('alert', { name: 'Play startup failed' })).toBeNull();
    expect(usePreviewManagerStore.getState().diagnosticOrder).toHaveLength(0);
  });

  it('does not request a runtime snapshot from an unloaded preview when clicked', async () => {
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    vi.mocked(window.noveltea.nativeProjectPrepareRuntime).mockRejectedValueOnce(
      new Error('Native runtime preparation unavailable.'),
    );
    const { editorPort, previewPort } = await renderConnectedPreview();
    await screen.findByRole('alert', { name: 'Play startup failed' });
    await act(async () => {
      previewPort.postMessage({ version: 1, type: 'preview-interacted' });
    });
    expect(requests(editorPort, 'runtime-request-debug-snapshot')).toHaveLength(0);
  });

  it('reports missing initial runtime snapshots immediately and clears the warning after recovery', async () => {
    const user = userEvent.setup();
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(1),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-request-debug-snapshot').length).toBeGreaterThan(0),
    );
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: latestRequest(editorPort, 'runtime-request-debug-snapshot')!.requestId,
        ok: false,
        error: 'Runtime debug snapshot is unavailable for the current preview session.',
      });
    });
    expect(await screen.findByRole('alert', { name: 'Play startup failed' })).toHaveTextContent(
      'Runtime debug snapshot is unavailable',
    );
    expect(usePreviewManagerStore.getState().diagnosticOrder.length).toBeGreaterThan(0);
    await user.click(screen.getByRole('button', { name: 'Retry Play preparation' }));
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(2),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await postInputSnapshot(previewPort);
    await waitFor(() =>
      expect(screen.queryByRole('alert', { name: 'Play startup failed' })).toBeNull(),
    );
    expect(usePreviewManagerStore.getState().diagnosticOrder).toHaveLength(0);
  });

  it('shows runtime load failures without waiting for an interaction and retries the load', async () => {
    const user = userEvent.setup();
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(1),
    );
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: latestRequest(editorPort, 'runtime-load-compiled-project')!.requestId,
        ok: false,
        error: 'Compiled project failed to load its entrypoint.',
      });
    });
    expect(await screen.findByRole('alert', { name: 'Play startup failed' })).toHaveTextContent(
      'Compiled project failed to load its entrypoint.',
    );
    expect(usePreviewManagerStore.getState().diagnosticOrder).toHaveLength(1);
    await user.click(screen.getByRole('button', { name: 'Retry Play preparation' }));
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(2),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(requests(editorPort, 'runtime-request-debug-snapshot').length).toBeGreaterThan(0),
    );
    expect(screen.queryByRole('alert', { name: 'Play startup failed' })).toBeNull();
    expect(usePreviewManagerStore.getState().diagnosticOrder).toHaveLength(0);
  });

  it('automatically loads after initial blockers are fixed without showing a ready-to-load state', async () => {
    const blocked = projectWithEntrypoint();
    blocked.entrypoint = null;
    admitNativeRendererCommandFixture(blocked);

    const view = await renderConnectedPreviewInPane(false);
    expect(await screen.findByLabelText('Play blockers')).toBeInTheDocument();
    expect(requests(view.editorPort, 'runtime-load-compiled-project')).toHaveLength(0);
    expect(screen.queryByLabelText('Load latest project')).not.toBeInTheDocument();

    view.rerender(
      <div data-workbench-editor-pane="tab:full-game-preview" data-hidden="true" aria-hidden="true">
        <FullGamePreviewEditor />
      </div>,
    );
    await waitFor(() =>
      expect(view.editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: false,
        visible: false,
      }),
    );
    await resolveLatest(view.editorPort, view.previewPort, 'set-preview-activity');

    await act(async () => {
      admitNativeRendererCommandFixture(projectWithEntrypoint());
      useProjectStore.setState({ projectSessionId: '11111111-1111-4111-8111-111111111111' });
    });
    await waitFor(() =>
      expect(requests(view.editorPort, 'runtime-load-compiled-project')).toHaveLength(1),
    );
    expect(screen.queryByText('Project is ready to load for Play.')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Load latest project')).not.toBeInTheDocument();
    await resolveLatest(view.editorPort, view.previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(requests(view.editorPort, 'runtime-request-debug-snapshot').length).toBeGreaterThan(0),
    );
    const snapshotCountBeforeReturn = requests(
      view.editorPort,
      'runtime-request-debug-snapshot',
    ).length;

    view.rerender(
      <div data-workbench-editor-pane="tab:full-game-preview">
        <FullGamePreviewEditor />
      </div>,
    );
    await waitFor(() =>
      expect(view.editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-preview-activity',
        requestId: expect.any(String),
        active: true,
        visible: true,
      }),
    );
    await resolveLatest(view.editorPort, view.previewPort, 'set-preview-activity');
    expect(
      requests(view.editorPort, 'runtime-request-debug-snapshot').length,
    ).toBeGreaterThanOrEqual(snapshotCountBeforeReturn);
    expect(screen.queryByText('Project is ready to load for Play.')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Load latest project')).not.toBeInTheDocument();
  });

  it('collapses duplicate Alpha hotspot blockers into one compact actionable icon', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    const blocked = cloneProject(project);
    const interactable = defaultInteractableData('New Interactable');
    interactable.presentation.inputRegions = [
      {
        ...defaultHotspotBehavior('New Interactable'),
        shape: { kind: 'rect', bounds: { x: 0, y: 0, width: 1, height: 1 } },
        sampleVisualAlpha: true,
      },
    ];
    blocked.interactables['new-interactable'] = {
      id: 'new-interactable',
      label: 'New Interactable',
      data: interactable,
    };
    await act(async () => {
      admitNativeRendererCommandFixture(blocked);
    });

    expect(await screen.findByLabelText('Play blockers')).toBeInTheDocument();
    const alphaBlockers = screen.getAllByRole('button', {
      name: /Play blocker \d+: Alpha hotspot mode requires a Visual\./,
    });
    expect(alphaBlockers).toHaveLength(1);
    expect(alphaBlockers[0]).toHaveAttribute(
      'aria-label',
      expect.stringContaining('Add a Visual or switch hotspot mode.'),
    );
  });

  it('uses recovery input changes in the Play freshness fingerprint', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    await act(async () => {
      usePendingInputStore
        .getState()
        .setPendingInput('project:settings', '/settings/accessibility/uiScale/minimum', {
          value: '-',
          diagnosticCode: 'editor.pending-input.number',
        });
    });
    expect(
      await screen.findByText('Project changed since this Play session was loaded.'),
    ).toBeInTheDocument();

    await act(async () => {
      usePendingInputStore
        .getState()
        .clearPendingInput('project:settings', '/settings/accessibility/uiScale/minimum');
    });
    await waitFor(() =>
      expect(
        screen.queryByText('Project changed since this Play session was loaded.'),
      ).not.toBeInTheDocument(),
    );
  });

  it('warns when recording against a stale runtime snapshot', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    const edited = cloneProject(project);
    edited.project = { ...edited.project, name: 'Changed Project' };
    await act(async () => {
      admitNativeRendererCommandFixture(edited);
    });
    expect(
      await screen.findByText('Project changed since this Play session was loaded.'),
    ).toBeInTheDocument();

    await user.click(screen.getByText('Recording'));
    await user.click(screen.getByText('Start Recording'));

    expect(
      await screen.findByText(/Recording is using an older runtime snapshot/),
    ).toBeInTheDocument();
    expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(1);
  });

  it('keeps only the supported runtime transport controls in the toolbar', async () => {
    const user = userEvent.setup();
    const { editorPort } = await renderConnectedPreview();

    expect(screen.getByLabelText('Reload engine preview')).toBeInTheDocument();
    expect(screen.getByLabelText('Reload engine preview')).toHaveAttribute(
      'title',
      'Reload engine preview',
    );
    expect(screen.queryByLabelText('Restart with latest project')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Load latest project')).not.toBeInTheDocument();
    expect(screen.getByLabelText('Reset game runtime')).toBeInTheDocument();
    expect(screen.getByLabelText('Reset game runtime')).toHaveAttribute(
      'title',
      'Reset game runtime',
    );
    expect(screen.queryByLabelText('Start runtime')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Stop runtime')).not.toBeInTheDocument();
    expect(screen.queryByLabelText('Step runtime')).not.toBeInTheDocument();
    expect(screen.queryByText('Nav 0')).not.toBeInTheDocument();
    expect(screen.queryByText('Choice 0')).not.toBeInTheDocument();
    expect(screen.queryByText('Action')).not.toBeInTheDocument();

    await user.click(screen.getByText('Fast-forward'));
    expect(editorPort.sent).toContainEqual({
      version: 1,
      type: 'runtime-fast-forward-to-input',
      requestId: expect.any(String),
    });
  });

  it('sends engine FPS settings from the full-game preview cap input', async () => {
    const user = userEvent.setup();
    usePreferencesStore.setState({
      showPreviewFpsCounter: true,
      previewRmlUiRasterSnap: 'geometry',
    });
    const { editorPort } = await renderConnectedPreview();
    const capInput = screen.getByLabelText('Cap') as HTMLInputElement;
    await user.clear(capInput);
    await user.type(capInput, '30');
    await waitFor(() =>
      expect(editorPort.sent).toContainEqual({
        version: 1,
        type: 'set-engine-settings',
        requestId: expect.any(String),
        settings: { showFpsCounter: true, fpsCap: 30, rmluiRasterSnap: 'geometry' },
      }),
    );
  });

  it('applies target-resolved named asset-memory policies live without reloading Play', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.export.assetMemoryPolicies = [
      {
        id: 'web-constrained',
        label: 'Web constrained',
        basePreset: 'balanced',
        overrides: {
          gpuBytes: 96 * 1024 * 1024,
          warmPreparedCpuBytes: 0,
          warmGpuBytes: 0,
          warmAudioBytes: 0,
        },
      },
    ];
    admitNativeRendererCommandFixture(project);
    const { editorPort } = await renderConnectedPreview();

    await user.selectOptions(screen.getByLabelText('Target'), 'web');
    await user.selectOptions(screen.getByLabelText('Memory'), 'policy:web-constrained');

    await waitFor(() =>
      expect(
        editorPort.sent.some((message) => {
          const candidate = message as {
            type?: string;
            settings?: { assetMemoryPolicy?: Record<string, unknown> };
          };
          return (
            candidate.type === 'set-engine-settings' &&
            candidate.settings?.assetMemoryPolicy?.target === 'web' &&
            candidate.settings.assetMemoryPolicy.preset === 'custom' &&
            candidate.settings.assetMemoryPolicy.preparedCpuBytes === 64 * 1024 * 1024 &&
            candidate.settings.assetMemoryPolicy.gpuBytes === 96 * 1024 * 1024 &&
            candidate.settings.assetMemoryPolicy.audioBytes === 32 * 1024 * 1024 &&
            candidate.settings.assetMemoryPolicy.temporaryBytes === 32 * 1024 * 1024 &&
            candidate.settings.assetMemoryPolicy.warmPreparedCpuBytes === 0 &&
            candidate.settings.assetMemoryPolicy.warmGpuBytes === 0 &&
            candidate.settings.assetMemoryPolicy.warmAudioBytes === 0 &&
            !('prefetchAllowancePercent' in candidate.settings.assetMemoryPolicy)
          );
        }),
      ).toBe(true),
    );
    expect(requests(editorPort, 'runtime-load-compiled-project')).toHaveLength(0);
  });

  it('reload cleanup closes the previous MessagePort', async () => {
    const user = userEvent.setup();
    const { editorPort } = await renderConnectedPreview();
    await user.click(screen.getByLabelText('Reload engine preview'));
    expect(editorPort.closed).toBe(true);
  });

  it('requests a runtime debug snapshot after ready and completed runtime commands', async () => {
    const user = userEvent.setup();
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(editorPort.sent).toContainEqual({
        version: 1,
        type: 'runtime-request-debug-snapshot',
        requestId: expect.any(String),
      }),
    );

    const initialSnapshotRequests = editorPort.sent.filter(
      (message) => (message as { type?: string }).type === 'runtime-request-debug-snapshot',
    ).length;
    await postInputSnapshot(previewPort, {
      choices: [{ kind: 'dialogue', id: 'continue-test', label: 'Continue test', enabled: true }],
    });
    await user.click(screen.getByText('Dialogue choice continue-test: Continue test'));
    const continueRequest = editorPort.sent.find(
      (message) => (message as { type?: string }).type === 'runtime-dialogue-choice',
    ) as { requestId: string };
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: continueRequest.requestId,
        ok: true,
      });
    });

    await waitFor(() => {
      const snapshotRequests = editorPort.sent.filter(
        (message) => (message as { type?: string }).type === 'runtime-request-debug-snapshot',
      );
      expect(snapshotRequests.length).toBeGreaterThan(initialSnapshotRequests);
    });
  });

  it('logs fast-forward stop diagnostics and uses the final snapshot', async () => {
    admitNativeRendererCommandFixture(projectWithEntrypoint());
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-request-debug-snapshot')).toBeDefined(),
    );
    const request = editorPort.sent.find(
      (message) => (message as { type?: string }).type === 'runtime-request-debug-snapshot',
    ) as { requestId: string } | undefined;
    expect(request).toBeDefined();

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-fast-forward-result',
        requestId: 'ff-1',
        result: {
          reason: 'budget-exhausted',
          stepsApplied: 500,
          ticksApplied: 300,
          lastInput: 'tick',
          semanticInputBudget: 500,
          simulatedTickBudget: 300,
          stabilizationTickBudget: 20,
          diagnostic:
            'Fast-forward stopped after reaching the semantic input or simulated tick budget.',
          finalSnapshot: {
            loaded: true,
            running: true,
            shellMode: 'game',
            runtimeMode: 'dialogue',
            waiting: {
              kind: 'continue',
              canContinue: true,
              reason: 'runtime is waiting for continue',
            },
            availableInputs: {
              continue: true,
              choices: [],
              navigation: [],
              actions: [],
              verbOffers: [],
              verbMenuOpen: false,
              selectedSubjects: [],
              clickableTargets: [],
            },
            variables: [],
            inventory: [],
            selectedSubjects: [],
            diagnostics: [],
            dialoguePresentation: { stageSlots: [], mediaSlots: [] },
            saveSnapshot: {},
            publication: {
              revision: 2,
              presentationRevision: 2,
              observationCount: 0,
              actorCount: 0,
              interactableCount: 0,
              propCount: 0,
              environmentCount: 0,
              layoutCount: 0,
              desiredAudioCount: 0,
              gameplayInstances: [],
            },
          },
        },
      });
    });

    expect(useWorkspaceStore.getState().runtimeEvents).toEqual([]);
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
              globalSequence: '1',
              hostGeneration: '1',
              runtimeGeneration: '1',
              frame: '1',
              severity: 'warning',
              category: 'debugger',
              message: 'Fast-forward stopped: reason=budget-exhausted steps=500',
              source: null,
              generationMarker: false,
            },
          ],
        },
      });
    });
    expect(useWorkspaceStore.getState().runtimeEvents[0]).toMatchObject({
      label: 'Fast-forward stopped: reason=budget-exhausted steps=500',
      severity: 'warning',
      category: 'debugger',
    });
  });

  it('renders runtime debug snapshots with authoring metadata labels', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.variables.flag = {
      id: 'flag',
      label: 'Has Key',
      data: { kind: 'variable', type: 'boolean', nullable: false, value: false, scope: 'global' },
    };
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Grand Foyer',
      data: defaultRoomData('Grand Foyer'),
    };
    project.interactables.key = {
      id: 'key',
      label: 'Brass Key',
      traits: [],
      data: defaultInteractableData('Brass Key'),
    };
    project.verbs.look = {
      id: 'look',
      label: 'Inspect',
      data: defaultVerbData('Inspect'),
    };
    admitNativeRendererCommandFixture(project);

    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          shellMode: 'gameplay',
          runtimeMode: 'room',
          currentRoomId: 'foyer',
          waiting: { kind: 'action', canContinue: false, reason: 'object action available' },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [
              {
                verbId: 'look',
                label: 'look',
                bindingOrder: ['target'],
                selectedCount: 1,
                rank: 0,
                primary: true,
                enabled: true,
              },
            ],
            verbOffers: [
              {
                verbId: 'look',
                slotId: 'target',
                label: 'look',
                bindingOrder: ['target'],
                rank: 0,
                primary: true,
              },
            ],
            verbMenuOpen: true,
            selectedSubjects: [{ kind: 'interactable', id: 'key' }],
            clickableTargets: [],
          },
          variables: [
            {
              id: 'flag',
              label: 'flag',
              type: 'boolean',
              value: true,
              defaultValue: false,
              dirty: true,
            },
          ],
          inventory: [{ id: 'key', label: 'key', selected: true }],
          selectedSubjects: [{ kind: 'interactable', id: 'key' }],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {
            readinessRevision: 4,
            canCapture: false,
            issues: [
              {
                reason: 5,
                code: 'checkpoint.presentation_barrier_active',
                message: 'A causal presentation operation is active.',
                hasBarrier: true,
              },
            ],
            presentationStatusRevision: 7,
            activeBarrierCount: 1,
            reconstructibleActivity: null,
            retained: {
              revision: 3,
              saveFileFormatVersion: 1,
              project: 'preview-test',
              projectVersion: '1',
              saveContract: 'test',
              playTimeMs: 1000,
            },
            replayDistance: {
              structuralGenerations: 0,
              timeGenerations: 2,
              playTimeMs: 3400,
            },
            thumbnailAvailable: false,
            thumbnailCapturePending: false,
          },
          publication: {
            revision: 3,
            presentationRevision: 3,
            observationCount: 1,
            actorCount: 0,
            interactableCount: 1,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
        },
      });
    });

    await waitFor(() => expect(screen.getAllByText('Grand Foyer').length).toBeGreaterThan(0));
    const checkpointIndicator = screen.getByTestId('checkpoint-status-indicator');
    expect(checkpointIndicator).toHaveAttribute('data-state', 'blocked');
    expect(screen.getByLabelText('Cap').closest('label')?.nextElementSibling).toBe(
      checkpointIndicator,
    );
    await user.hover(checkpointIndicator);
    expect(await screen.findByText('Last safe checkpoint: 3s ago')).toBeInTheDocument();
    expect(screen.getByText('A causal presentation operation is active.')).toBeInTheDocument();
    await user.click(screen.getByText('Variables'));
    await user.click(screen.getByText('Inventory'));
    expect(screen.getByText('Has Key')).toBeInTheDocument();
    expect(screen.getAllByText('Brass Key').length).toBeGreaterThan(0);
    expect(screen.getByText('Inspect (1/1)')).toBeInTheDocument();
  });

  it('shows and filters the variable search when more than three variables exist', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.variables.alpha = {
      id: 'alpha',
      label: 'Alpha Flag',
      data: { kind: 'variable', type: 'boolean', nullable: false, value: false, scope: 'global' },
    };
    project.variables.beta = {
      id: 'beta',
      label: 'Beta Count',
      data: { kind: 'variable', type: 'integer', nullable: false, value: 0, scope: 'global' },
    };
    project.variables.gamma = {
      id: 'gamma',
      label: 'Gamma Name',
      data: { kind: 'variable', type: 'string', nullable: false, value: '', scope: 'global' },
    };
    project.variables.delta = {
      id: 'delta',
      label: 'Delta Value',
      data: { kind: 'variable', type: 'number', nullable: false, value: 0, scope: 'global' },
    };
    admitNativeRendererCommandFixture(project);

    const { previewPort } = await renderConnectedPreview();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          shellMode: 'gameplay',
          runtimeMode: 'room',
          waiting: { kind: 'none', canContinue: false },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [
            { id: 'alpha', label: 'alpha', type: 'boolean', value: false, defaultValue: false },
            { id: 'beta', label: 'beta', type: 'integer', value: 2, defaultValue: 0 },
            { id: 'gamma', label: 'gamma', type: 'string', value: 'hello', defaultValue: '' },
            { id: 'delta', label: 'delta', type: 'number', value: 3.5, defaultValue: 0 },
          ],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 4,
            presentationRevision: 4,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
        },
      });
    });

    await user.click(screen.getByText('Variables'));
    const search = screen.getByRole('textbox', { name: 'Search variables' });
    expect(search).toBeInTheDocument();

    await user.type(search, 'gamma');
    expect(screen.getByText('Gamma Name')).toBeInTheDocument();
    expect(screen.queryByText('Alpha Flag')).not.toBeInTheDocument();
    expect(screen.queryByText('Beta Count')).not.toBeInTheDocument();
    expect(screen.queryByText('Delta Value')).not.toBeInTheDocument();
  });

  it('uses runtime-eligible semantic targets and records only accepted subject selections', async () => {
    const user = userEvent.setup();
    const project = createAuthoringProject();
    project.interactables.hidden = {
      id: 'hidden',
      label: 'Hidden object',
      data: defaultInteractableData('Hidden object'),
    };
    admitNativeRendererCommandFixture(project);
    const { editorPort, previewPort } = await renderConnectedPreview();

    await postInputSnapshot(previewPort);
    expect(screen.queryByText('Activate Hidden object')).not.toBeInTheDocument();

    await postInputSnapshot(previewPort, {
      clickableTargets: [
        {
          kind: 'subject',
          subject: { kind: 'feature', ownerKind: 'room', ownerId: 'foyer', featureId: 'door' },
          label: 'Door',
        },
      ],
    });
    const selection = screen.getByText('Activate Door');
    await user.click(screen.getByText('Recording'));
    await user.click(screen.getByText('Start Recording'));
    await user.click(selection);
    expect(
      screen.queryByText('1. Primary Activate feature:room:foyer:door'),
    ).not.toBeInTheDocument();

    const rejected = latestRequest(editorPort, 'runtime-primary-activate');
    expect(rejected).toBeDefined();
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: rejected!.requestId,
        ok: false,
        error: 'Subject is not currently eligible.',
      });
    });
    expect(
      screen.queryByText('1. Primary Activate feature:room:foyer:door'),
    ).not.toBeInTheDocument();

    await user.click(selection);
    await resolveLatest(editorPort, previewPort, 'runtime-primary-activate');
    await waitFor(() =>
      expect(screen.getByText('1. Primary Activate feature:room:foyer:door')).toBeInTheDocument(),
    );
  });

  it('records semantic runtime inputs and keeps trace events separate', async () => {
    const user = userEvent.setup();
    const { editorPort, previewPort } = await renderConnectedPreview();

    await postInputSnapshot(previewPort, {
      choices: [{ kind: 'dialogue', id: 'accept-edge', label: 'Accept', enabled: true }],
    });

    await user.click(screen.getByText('Recording'));
    await user.click(screen.getByText('Start Recording'));
    await user.click(screen.getByText('Dialogue choice accept-edge: Accept'));
    expect(screen.queryByText('1. Dialogue choice accept-edge')).not.toBeInTheDocument();

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'command-result',
        requestId: latestRequest(editorPort, 'runtime-dialogue-choice')!.requestId,
        ok: true,
      });
    });

    await waitFor(() =>
      expect(screen.getByText('1. Dialogue choice accept-edge')).toBeInTheDocument(),
    );
    expect(screen.getAllByText(/"type": "dialogue-choice"/).length).toBeGreaterThan(0);
    expect(screen.getByText('Recorded Dialogue choice accept-edge')).toBeInTheDocument();

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'preview-diagnostic',
        diagnostic: { severity: 'warning', message: 'trace-only warning' },
      });
    });

    await waitFor(() =>
      expect(screen.getAllByText('trace-only warning').length).toBeGreaterThan(0),
    );
    expect(screen.queryByText(/ui-click/i)).not.toBeInTheDocument();
  });

  it('undoes the last recorded action by reset and replaying the remaining actions', async () => {
    const user = userEvent.setup();
    const { editorPort, previewPort } = await renderConnectedPreview();

    await postInputSnapshot(previewPort, {
      navigation: [
        { exitId: 'north-exit', direction: 0, label: 'North', enabled: true },
        { exitId: 'south-exit', direction: 1, label: 'South', enabled: true },
      ],
    });

    await user.click(screen.getByText('Recording'));
    await user.click(screen.getByText('Start Recording'));
    await user.click(screen.getByText('Navigate North'));
    expect(latestRequest(editorPort, 'runtime-navigate')).toMatchObject({
      exitId: 'north-exit',
    });
    await resolveLatest(editorPort, previewPort, 'runtime-navigate');
    await user.click(screen.getByText('Navigate South'));
    expect(latestRequest(editorPort, 'runtime-navigate')).toMatchObject({
      exitId: 'south-exit',
    });
    await resolveLatest(editorPort, previewPort, 'runtime-navigate');
    await waitFor(() => expect(screen.getByText('2. Navigate south-exit')).toBeInTheDocument());

    await user.click(screen.getByText('Undo Last'));
    await waitFor(() => expect(latestRequest(editorPort, 'runtime-reset')).toBeDefined());
    await resolveLatest(editorPort, previewPort, 'runtime-reset');
    await waitFor(() => expect(latestRequest(editorPort, 'runtime-navigate')).toBeDefined());
    await resolveLatest(editorPort, previewPort, 'runtime-navigate');
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-request-debug-snapshot')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-request-debug-snapshot');

    await waitFor(() =>
      expect(screen.queryByText('2. Navigate south-exit')).not.toBeInTheDocument(),
    );
    expect(screen.getByText('1. Navigate north-exit')).toBeInTheDocument();
    expect(screen.getByText('Undo last recorded action')).toBeInTheDocument();
    const resetCount = editorPort.sent.filter(
      (message) => (message as { type?: string }).type === 'runtime-reset',
    ).length;
    expect(resetCount).toBeGreaterThan(0);
  });

  it('replays the current draft without persisting authoring tests', async () => {
    const user = userEvent.setup();
    const { editorPort, previewPort } = await renderConnectedPreview();

    await postInputSnapshot(previewPort, {
      choices: [{ kind: 'dialogue', id: 'accept-edge', label: 'Accept', enabled: true }],
    });

    await user.click(screen.getByText('Recording'));
    await user.click(screen.getByText('Start Recording'));
    await user.click(screen.getByText('Dialogue choice accept-edge: Accept'));
    await resolveLatest(editorPort, previewPort, 'runtime-dialogue-choice');
    await waitFor(() =>
      expect(screen.getByText('1. Dialogue choice accept-edge')).toBeInTheDocument(),
    );
    await user.click(screen.getByText('Stop'));

    expect(screen.getByText('Save as New Test')).toBeEnabled();
    expect(screen.getByText('Apply to Existing Test')).toBeDisabled();

    await user.click(screen.getByText('Replay'));
    await waitFor(() => expect(latestRequest(editorPort, 'runtime-reset')).toBeDefined());
    await resolveLatest(editorPort, previewPort, 'runtime-reset');
    await waitFor(() => expect(latestRequest(editorPort, 'runtime-dialogue-choice')).toBeDefined());
    await resolveLatest(editorPort, previewPort, 'runtime-dialogue-choice');
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-request-debug-snapshot')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-request-debug-snapshot');
  });

  it('starts Play with Wait when needed default, waits visibly on demanded video, and hot-installs once ready', async () => {
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);
    const stageMock = vi.mocked(window.noveltea.nativeProjectStageRuntimeVideo);
    let readyHandle: string | null = null;
    stageMock.mockImplementation(async () =>
      readyHandle ? { status: 'ready', videoHandle: readyHandle } : { status: 'pending' },
    );

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(window.noveltea.nativeProjectPrepareRuntime).toHaveBeenCalledWith(
        expect.any(String),
        expect.any(Number),
        expect.any(String),
        null,
      ),
    );
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          waiting: { kind: 'none', canContinue: false },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 2,
            presentationRevision: 2,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
          deferredVideoWait: {
            sessionGeneration: '3',
            waitGeneration: '7',
            assetIds: ['late-clip'],
          },
        },
      });
    });

    const overlay = await screen.findByTestId('play-video-demand-wait');
    expect(overlay).toHaveAttribute('data-state', 'waiting');
    await waitFor(() =>
      expect(stageMock).toHaveBeenCalledWith(expect.any(String), 'late-clip', false),
    );

    readyHandle = 'b'.repeat(32);
    await waitFor(
      () =>
        expect(latestRequest(editorPort, 'runtime-install-prepared-video')).toMatchObject({
          type: 'runtime-install-prepared-video',
          videoHandle: 'b'.repeat(32),
          sessionGeneration: '3',
          waitGeneration: '7',
        }),
      { timeout: 2000 },
    );
    await resolveLatest(editorPort, previewPort, 'runtime-install-prepared-video');

    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          waiting: { kind: 'continue', canContinue: true },
          availableInputs: {
            continue: true,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 3,
            presentationRevision: 3,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
        },
      });
    });

    await waitFor(() =>
      expect(screen.queryByTestId('play-video-demand-wait')).not.toBeInTheDocument(),
    );
  });

  it('offers actionable recovery when a demanded Play video is cancelled or failed', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    admitNativeRendererCommandFixture(project);
    const stageMock = vi.mocked(window.noveltea.nativeProjectStageRuntimeVideo);
    const resumeMock = vi.mocked(window.noveltea.resumeVideoPreparation);
    const retryMock = vi.mocked(window.noveltea.retryVideoPreparation);

    stageMock.mockResolvedValue({ status: 'cancelled', message: 'Cancelled by author' });
    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    const postDeferredWait = async (waitGeneration: string) => {
      await act(async () => {
        previewPort.postMessage({
          version: 1,
          type: 'runtime-debug-snapshot',
          snapshot: {
            loaded: true,
            running: true,
            waiting: { kind: 'none', canContinue: false },
            availableInputs: {
              continue: false,
              choices: [],
              navigation: [],
              actions: [],
              verbOffers: [],
              verbMenuOpen: false,
              selectedSubjects: [],
              clickableTargets: [],
            },
            variables: [],
            inventory: [],
            selectedSubjects: [],
            diagnostics: [],
            dialoguePresentation: { stageSlots: [], mediaSlots: [] },
            saveSnapshot: {},
            publication: {
              revision: 2,
              presentationRevision: 2,
              observationCount: 0,
              actorCount: 0,
              interactableCount: 0,
              propCount: 0,
              environmentCount: 0,
              layoutCount: 0,
              desiredAudioCount: 0,
              gameplayInstances: [],
            },
            deferredVideoWait: {
              sessionGeneration: '4',
              waitGeneration,
              assetIds: ['late-clip'],
            },
          },
        });
      });
    };

    let finishStale!: (result: { status: 'ready'; videoHandle: string }) => void;
    stageMock.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          finishStale = resolve;
        }),
    );
    await postDeferredWait('1');
    await waitFor(() => expect(finishStale).toBeDefined());
    await postDeferredWait('2');
    const cancelledOverlay = await screen.findByTestId('play-video-demand-wait');
    await waitFor(() => expect(cancelledOverlay).toHaveAttribute('data-state', 'cancelled'));

    await act(async () => finishStale({ status: 'ready', videoHandle: 'a'.repeat(32) }));
    expect(latestRequest(editorPort, 'runtime-install-prepared-video')).toBeUndefined();
    stageMock.mockResolvedValue({ status: 'failed', message: 'FFmpeg failed' });
    await user.click(screen.getByRole('button', { name: 'Resume preparation' }));
    expect(resumeMock).toHaveBeenCalledWith(expect.any(String), 'late-clip');

    await waitFor(() => expect(cancelledOverlay).toHaveAttribute('data-state', 'failed'));
    await user.click(screen.getByRole('button', { name: 'Retry preparation' }));
    expect(retryMock).toHaveBeenCalledWith(expect.any(String), 'late-clip');
  });

  it('defaults to Wait when needed and simulates only unavailable videos when Use placeholders is selected', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    project.assets['late-clip'] = {
      id: 'late-clip',
      label: 'Late Clip',
      schemaVersion: 1,
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/late.mp4' },
        aliases: [],
        imageMetadata: null,
      },
    } as never;
    admitNativeRendererCommandFixture(project);

    const stageMock = vi.mocked(window.noveltea.nativeProjectStageRuntimeVideo);
    const probeMock = vi.mocked(window.noveltea.probeVideoTimeline);
    stageMock.mockResolvedValue({ status: 'pending' });
    probeMock.mockResolvedValue({
      sampleTimesMs: [0, 100, 250],
      endpointMs: 400,
      width: 640,
      height: 360,
    });

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    const readinessSelect = screen.getByLabelText('Play pending videos');
    expect(readinessSelect).toHaveValue('wait');
    expect(screen.getByLabelText('Play video quality')).toHaveValue('editor');

    // Independence check: changing video quality does not change readiness mode.
    await user.selectOptions(screen.getByLabelText('Play video quality'), 'export');
    expect(readinessSelect).toHaveValue('wait');

    // Switching to Use placeholders sends verified timing for pending media.
    await user.selectOptions(readinessSelect, 'placeholder');
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          waiting: { kind: 'none', canContinue: false },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 2,
            presentationRevision: 2,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
          deferredVideoWait: {
            sessionGeneration: '5',
            waitGeneration: '2',
            assetIds: ['late-clip'],
          },
        },
      });
    });

    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-install-placeholder-video')).toMatchObject({
        type: 'runtime-install-placeholder-video',
        sessionGeneration: '5',
        waitGeneration: '2',
        placeholderVideo: {
          assetId: 'late-clip',
          durationMs: 400,
          width: 640,
          height: 360,
          samples: [{ durationMs: 100 }, { durationMs: 150 }, { durationMs: 150 }],
        },
      }),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-install-placeholder-video');

    // Active simulation indicator is shown while real media finishes preparing.
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          waiting: { kind: 'none', canContinue: false },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 3,
            presentationRevision: 3,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
          simulatedVideos: ['late-clip'],
        },
      });
    });
    expect(await screen.findByTestId('play-video-placeholder-indicator')).toHaveTextContent(
      'Late Clip',
    );

    // Mid-simulation readiness transition upgrades simulated clip to real media.
    stageMock.mockResolvedValue({ status: 'ready', videoHandle: 'c'.repeat(32) });
    await waitFor(
      () =>
        expect(latestRequest(editorPort, 'runtime-install-prepared-video')).toMatchObject({
          type: 'runtime-install-prepared-video',
          videoHandle: 'c'.repeat(32),
          sessionGeneration: '5',
        }),
      { timeout: 2000 },
    );
  });

  it('reports missing verified timing metadata instead of inventing a placeholder duration', async () => {
    const user = userEvent.setup();
    const project = projectWithEntrypoint();
    project.assets['late-clip'] = {
      id: 'late-clip',
      label: 'Late Clip',
      schemaVersion: 1,
      data: {
        kind: 'video',
        source: { type: 'project-file', path: 'assets/video/late.mp4' },
        aliases: [],
        imageMetadata: null,
      },
    } as never;
    admitNativeRendererCommandFixture(project);

    vi.mocked(window.noveltea.nativeProjectStageRuntimeVideo).mockResolvedValue({
      status: 'pending',
    });
    vi.mocked(window.noveltea.probeVideoTimeline).mockRejectedValue(new Error('No probe metadata'));

    const { editorPort, previewPort } = await renderConnectedPreview();
    await waitFor(() =>
      expect(latestRequest(editorPort, 'runtime-load-compiled-project')).toBeDefined(),
    );
    await resolveLatest(editorPort, previewPort, 'runtime-load-compiled-project');

    await user.selectOptions(screen.getByLabelText('Play pending videos'), 'placeholder');
    await act(async () => {
      previewPort.postMessage({
        version: 1,
        type: 'runtime-debug-snapshot',
        snapshot: {
          loaded: true,
          running: true,
          waiting: { kind: 'none', canContinue: false },
          availableInputs: {
            continue: false,
            choices: [],
            navigation: [],
            actions: [],
            verbOffers: [],
            verbMenuOpen: false,
            selectedSubjects: [],
            clickableTargets: [],
          },
          variables: [],
          inventory: [],
          selectedSubjects: [],
          diagnostics: [],
          dialoguePresentation: { stageSlots: [], mediaSlots: [] },
          saveSnapshot: {},
          publication: {
            revision: 2,
            presentationRevision: 2,
            observationCount: 0,
            actorCount: 0,
            interactableCount: 0,
            propCount: 0,
            environmentCount: 0,
            layoutCount: 0,
            desiredAudioCount: 0,
            gameplayInstances: [],
          },
          deferredVideoWait: {
            sessionGeneration: '6',
            waitGeneration: '1',
            assetIds: ['late-clip'],
          },
        },
      });
    });

    const overlay = await screen.findByTestId('play-video-demand-wait');
    await waitFor(() => expect(overlay).toHaveAttribute('data-state', 'simulation-unavailable'));
    expect(latestRequest(editorPort, 'runtime-install-placeholder-video')).toBeUndefined();
  });
});
