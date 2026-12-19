import { EditorHotkeysProvider } from '@/hotkeys/EditorHotkeysProvider';
import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { WorkspacePage } from '@/routes/workspace';
import { installNativeValidationFixture } from '../test-support/native-validation-fixture';
import { useCommandStore } from '@/commands/command-store';
import * as nativeFieldDrafts from '@/commands/native-field-drafts';
import * as projectSources from '@/project/project-source-store';
import { useComfyUiStore } from '@/comfyui/comfyui-store';
import { useComfyUiQueueStore } from '@/comfyui/comfyui-queue-store';
import { useProjectStore } from '@/project/project-store';
import { refreshNativeProjectDiagnostics } from '@/project/native-project-diagnostics';
import { saveActiveSaveUnit } from '@/project/project-save-coordinator';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { useCandidateRepairStore } from '@/project/candidate-repair-store';
import { RepairPromptDialog } from '@/project/RepairPromptDialog';
import { useRepairPromptStore } from '@/project/repair-prompt-store';
import { useRepairToolCatalogStore } from '@/project/repair-tool-catalog-store';
import { defaultComfyUiConfig } from '../../shared/comfyui';
import type { ProjectWorkspaceWatchEvent } from '../../shared/project-watch-events';
import {
  authoringProjectSchema,
  createAuthoringProject,
  isAuthoringProject,
} from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  emptyEditorProjectState,
  stripEditorProjectState,
} from '../../shared/project-schema/editor-project-state';
import { usePreferencesStore } from '@/stores/preferences-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import {
  editorProjectStateFromProject,
  mergeEditorProjectState,
  setLoadedEditorProjectState,
} from '@/workbench/project-editor-state';
import { toJsonValue } from '@/project/json-value';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useLocalEditorSessionStore } from '@/workbench/local-editor-session-store';
import {
  buildCandidateRepairTab,
  buildProjectSettingsTab,
  buildRoomDetailTabForRecord,
} from '@/workbench/editor-registry';
import { useRecentProjectsStore } from '@/workspace/recent-projects-store';
import { WORKSPACE_TOOLBAR_COMMAND_EVENT } from '@/workspace/workspace-toolbar-events';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

const bottomPanelRef = vi.hoisted(() => ({
  current: {
    collapse: vi.fn(),
    expand: vi.fn(),
    getSize: vi.fn(() => ({ asPercentage: 30, inPixels: 300 })),
    isCollapsed: vi.fn(() => false),
    resize: vi.fn(),
  },
}));

vi.mock('@/workbench/Workbench', () => ({
  Workbench: () => <div data-testid="workbench" />,
}));

vi.mock('@/workbench/BottomPanel', () => ({
  BottomPanel: () => <div data-testid="bottom-panel" />,
}));

vi.mock('react-resizable-panels', () => ({
  Group: ({ children }: { children: React.ReactNode }) => <div>{children}</div>,
  Panel: ({ children }: { children: React.ReactNode }) => <div>{children}</div>,
  Separator: ({ children }: { children: React.ReactNode }) => <div>{children}</div>,
  usePanelRef: () => bottomPanelRef,
}));

function dispatchNewProject() {
  act(() => {
    window.dispatchEvent(
      new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'new-project' }),
    );
  });
}

function dispatchOpenProject(projectPath: string) {
  act(() => {
    window.dispatchEvent(
      new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, {
        detail: { command: 'open-project', projectPath },
      }),
    );
  });
}

beforeEach(() => {
  vi.clearAllMocks();
  vi.mocked(window.noveltea.saveProjectEditorMetadata).mockResolvedValue({
    ok: true,
    success: true,
    diagnostics: [],
  });
  localStorage.clear();
  useProjectStore.getState().clearProject();
  useCandidateRepairStore.setState({ entries: {} });
  useRepairPromptStore.setState({ draft: null, visible: false });
  useWorkbenchStore.getState().resetWorkbench();
  useDraftDirtyStore.getState().resetDraftDirty();
  useBottomPanelStore.getState().hydrate({
    visible: true,
    activePanelId: 'problems',
    sizePercent: 30,
  });
  useWorkspaceStore.setState({
    projectPath: null,
    projectFilePath: null,
    project: null,
    diagnostics: [],
    timeline: [],
    statusMessage: 'Preview disconnected',
  });
  useCommandStore.getState().resetCommandHistory();
  useComfyUiQueueStore.setState({ jobsByPromptId: {}, localJobsByPromptId: {}, order: [] });
  useRecentProjectsStore.setState({ recentProjects: [] });
  setLoadedEditorProjectState(emptyEditorProjectState());
  useComfyUiStore.setState({
    config: {
      enabled: false,
      serverUrl: 'http://127.0.0.1:8000',
      defaultWorkflows: {
        'image.generate': 'flux2-klein-text-to-image',
        'image.edit': 'flux2-klein-image-edit',
      },
      requestTimeoutMs: 15000,
      connectionCheckIntervalMs: 10000,
    },
    status: {
      state: 'disabled',
      serverUrl: 'http://127.0.0.1:8000',
      checkedAt: null,
      message: 'ComfyUI disabled',
      queueRemaining: null,
    },
    progress: {
      promptId: null,
      workflowId: null,
      state: 'idle',
      queueRemaining: null,
      currentNode: null,
      progressValue: null,
      progressMax: null,
      message: null,
    },
  });
  usePreferencesStore.setState({
    theme: 'system',
    language: 'system',
    codeEditorTheme: 'noveltea',
    restoreLastProjectOnStart: false,
    showPreviewFpsCounter: false,
    lastProjectPath: null,
    defaultProjectDirectory: null,
    comfyUiConfig: defaultComfyUiConfig(),
  });
  vi.mocked(window.noveltea.getDefaultProjectDirectory).mockResolvedValue(
    '/home/test/Documents/NovelTea',
  );
  vi.mocked(window.noveltea.selectDirectory).mockResolvedValue(
    '/home/test/Documents/NovelTea/custom-project',
  );
  vi.mocked(window.noveltea.createProject).mockResolvedValue({
    ok: true,
    success: true,
    projectPath: '/home/test/Documents/NovelTea/my-story',
    projectFilePath: '/home/test/Documents/NovelTea/my-story/project.yaml',
    projectSessionId: 'created-project-session',
  });
  vi.mocked(window.noveltea.takePendingProjectImport).mockResolvedValue(null);
  vi.mocked(window.noveltea.completeProjectImport).mockResolvedValue({
    success: true,
    projectPath: '/home/test/Documents/NovelTea/verbs-example',
    projectFilePath: '/home/test/Documents/NovelTea/verbs-example/project.yaml',
  });
  vi.mocked(window.noveltea.openProject).mockResolvedValue({
    ok: true,
    success: true,
    projectPath: '/home/test/Documents/NovelTea/my-story',
    projectFilePath: '/home/test/Documents/NovelTea/my-story/project.yaml',
    projectSessionId: 'opened-project-session',
    contentProject: stripEditorProjectState(
      createAuthoringProject({ id: 'my-story', name: 'My Story' }),
    ),
    savedContentProject: stripEditorProjectState(
      createAuthoringProject({ id: 'my-story', name: 'My Story' }),
    ),
    editorState: emptyEditorProjectState(),
    repairs: [],
    diagnostics: [],
  });
  vi.mocked(window.noveltea.purgeProjectTrash).mockResolvedValue({
    ok: true,
    success: true,
    diagnostics: [],
  });
  vi.mocked(window.noveltea.stopProjectWorkspaceWatcher).mockResolvedValue({
    ok: true,
    success: true,
    diagnostics: [],
  });
});

// Workspace operations can still be awaiting a native mock after their first
// visible state change. Unmount before resetting shared stores/mocks for the
// next case, then let queued promise continuations settle against the same
// test's Project identity.
afterEach(async () => {
  cleanup();
  await act(async () => {
    await new Promise<void>((resolve) => window.setTimeout(resolve, 0));
  });
});

describe('WorkspacePage new project modal', () => {
  it('continues editing with a conflict intact, then reopens the decision on the next Save', async () => {
    const disk = createAuthoringProject({ id: 'deferred-conflict', name: 'External name' });
    const local = createAuthoringProject({ id: 'deferred-conflict', name: 'Updated local name' });
    const editorState = emptyEditorProjectState();
    editorState.recovery.saveUnitsById['project:settings'] = {
      sequence: 1,
      patches: [{ op: 'replace', path: '/project/name', value: 'Updated local name' }],
      affectedPaths: ['/project/name'],
      pendingRawInputByPath: {},
      atomicTransactionGroupIds: [],
      externalConflict: {
        baseValueByPath: { '/project/name': { exists: true, value: 'Original name' } },
        localValueByPath: { '/project/name': { exists: true, value: 'Updated local name' } },
        externalValueByPath: { '/project/name': { exists: true, value: 'External name' } },
        conflictingPaths: ['/project/name'],
        externalFileRevisions: { 'project.yaml': `xxh3-128:${'a'.repeat(32)}` },
      },
    };
    const saved = mergeEditorProjectState(toJsonValue(disk), editorState);
    const working = mergeEditorProjectState(toJsonValue(local), editorState);
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: working,
        savedDocument: saved,
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        projectSessionId: 'opened-project-session',
      }),
    ).toBe(true);
    setLoadedEditorProjectState(editorState);
    useWorkspaceStore.setState({
      project: working as typeof disk,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useWorkbenchStore.getState().openTab(buildProjectSettingsTab());

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const decision = () =>
      screen.getByRole('dialog', { name: 'External changes conflict with unsaved edits' });
    expect(decision()).toBeInTheDocument();
    fireEvent.click(within(decision()).getByRole('button', { name: 'Continue Editing' }));
    expect(
      screen.queryByRole('dialog', { name: 'External changes conflict with unsaved edits' }),
    ).toBeNull();
    const conflictProblems = () =>
      useWorkspaceStore
        .getState()
        .diagnostics.filter((entry) => entry.code === 'editor.external-change.conflict');
    expect(conflictProblems()).toHaveLength(1);
    expect(useProjectStore.getState().document).toMatchObject({
      project: { name: 'Updated local name' },
    });
    expect(useProjectStore.getState().savedDocument).toMatchObject({
      project: { name: 'External name' },
    });
    // Dismissing the review does not freeze the conflicted field. A subsequent
    // ordinary Save must still request a decision on the revised local value.
    const revised = mergeEditorProjectState(
      toJsonValue(
        createAuthoringProject({ id: 'deferred-conflict', name: 'Revised after continuing' }),
      ),
      editorState,
    );
    act(() => {
      expect(
        useProjectStore
          .getState()
          .replaceDocumentFromCommand(revised, useProjectStore.getState().projectRevision),
      ).toBe(true);
    });
    expect(useProjectStore.getState().document).toMatchObject({
      project: { name: 'Revised after continuing' },
    });
    expect(conflictProblems()).toHaveLength(1);
    fireEvent.keyDown(document.body, { key: 's', ctrlKey: true });
    expect(
      await screen.findByRole('dialog', { name: 'External changes conflict with unsaved edits' }),
    ).toBeInTheDocument();
    expect(useProjectStore.getState().document).toMatchObject({
      project: { name: 'Revised after continuing' },
    });
  });

  it('routes undo and redo from non-text controls but preserves text editing', async () => {
    const project = createAuthoringProject({ id: 'shortcut-undo', name: 'Shortcut Undo' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    admitNativeRendererCommandFixture(project, 'shortcut-undo');
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await act(async () => {
      expect(
        (
          await useCommandStore.getState().executeCommandAsync({
            type: 'entity.duplicateRecord',
            label: 'Duplicate Room',
            payload: { collection: 'rooms', sourceId: 'hall', targetId: 'hall-copy' },
            originSaveUnitId: 'structure:rooms',
            persistencePolicy: 'auto-commit',
          })
        ).ok,
      ).toBe(true);
    });
    const exists = () =>
      !!(useProjectStore.getState().document as typeof project).rooms['hall-copy'];
    const input = document.createElement('input');
    document.body.appendChild(input);
    try {
      input.type = 'text';
      input.focus();
      expect(fireEvent.keyDown(input, { key: 'z', ctrlKey: true })).toBe(true);
      fireEvent.keyUp(input, { key: 'z', ctrlKey: true });
      expect(exists()).toBe(true);
      for (const type of ['range', 'checkbox']) {
        input.type = type;
        input.focus();
        expect(fireEvent.keyDown(input, { key: 'z', ctrlKey: true })).toBe(false);
        fireEvent.keyUp(input, { key: 'z', ctrlKey: true });
        await waitFor(() => expect(exists()).toBe(false));
        expect(fireEvent.keyDown(input, { key: 'z', ctrlKey: true, shiftKey: true })).toBe(false);
        fireEvent.keyUp(input, { key: 'z', ctrlKey: true, shiftKey: true });
        await waitFor(() => expect(exists()).toBe(true));
      }
    } finally {
      input.remove();
    }
  });

  it('closes orphaned Room tabs when Undo removes a duplicated Room', async () => {
    const project = createAuthoringProject({ id: 'tab-undo', name: 'Tab Undo' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    admitNativeRendererCommandFixture(project, 'duplicate-undo-tabs');
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await act(async () => {
      const duplicate = await useCommandStore.getState().executeCommandAsync({
        type: 'entity.duplicateRecord',
        label: 'Duplicate Room',
        payload: { collection: 'rooms', sourceId: 'hall', targetId: 'hall-copy' },
        originSaveUnitId: 'structure:rooms',
        persistencePolicy: 'auto-commit',
      });
      expect(duplicate.ok).toBe(true);
    });
    expect(
      (useProjectStore.getState().document as typeof project).rooms['hall-copy'],
    ).toBeDefined();
    act(() => {
      useWorkbenchStore.getState().openTab(buildRoomDetailTabForRecord('hall', 'Original Room'));
      useWorkbenchStore.getState().openTab(buildRoomDetailTabForRecord('hall-copy', 'Room Copy'));
    });
    expect(
      Object.values(useWorkbenchStore.getState().tabsById).filter(
        (tab) => tab.resource?.collection === 'rooms' && tab.resource.entityId === 'hall-copy',
      ),
    ).toHaveLength(1);
    await act(async () => {
      const undone = await useCommandStore.getState().undoAsync();
      expect(undone.ok).toBe(true);
    });
    await waitFor(() => {
      expect(
        (useProjectStore.getState().document as typeof project).rooms['hall-copy'],
      ).toBeUndefined();
      expect(
        Object.values(useWorkbenchStore.getState().tabsById).filter(
          (tab) => tab.resource?.collection === 'rooms' && tab.resource.entityId === 'hall-copy',
        ),
      ).toHaveLength(0);
    });
    expect(
      Object.values(useWorkbenchStore.getState().tabsById).some(
        (tab) => tab.resource?.collection === 'rooms' && tab.resource.entityId === 'hall',
      ),
    ).toBe(true);
    expect(
      useWorkbenchStore
        .getState()
        .recentlyClosedTabs.some((entry) => entry.tab.resource?.entityId === 'hall-copy'),
    ).toBe(false);
  });

  it('offers one dismissible media batch, preserves manual discovery, and notifies on new revisions', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    const projectFilePath = '/mock/project/project.yaml';
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath,
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({ project, projectPath: '/mock/project', projectFilePath });

    const mediaFile = {
      projectRelativePath: 'assets/images/new.png',
      absolutePath: '/mock/project/assets/images/new.png',
      extension: '.png',
      kind: 'image' as const,
      byteSize: 100,
      modifiedAt: '2026-10-08T12:00:00Z',
      revision: '100:1',
      importable: true,
    };
    const otherFile = {
      ...mediaFile,
      projectRelativePath: 'assets/README.md',
      extension: '.md',
      kind: 'text' as const,
      importable: false,
      suggestedMove: 'support' as const,
    };
    vi.mocked(window.noveltea.auditProjectAssets).mockResolvedValue({
      ok: true,
      success: true,
      untrackedFiles: [mediaFile, otherFile],
      skippedUnstableFiles: [],
      diagnostics: [],
    });

    const first = render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    expect(await screen.findByText('1 new importable media file')).toBeInTheDocument();
    expect(
      screen.queryByRole('dialog', { name: 'Unregistered Project files' }),
    ).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Dismiss' }));
    expect(screen.queryByText('1 new importable media file')).not.toBeInTheDocument();
    first.unmount();

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() => expect(window.noveltea.auditProjectAssets).toHaveBeenCalledTimes(2));
    expect(screen.queryByText('1 new importable media file')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: /Unregistered files \(2\)/ }));
    expect(
      await screen.findByRole('dialog', { name: 'Unregistered Project files' }),
    ).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Other Files (1)' }));
    expect(screen.getByText('assets/README.md')).toBeInTheDocument();
    fireEvent.click(
      within(screen.getByRole('dialog', { name: 'Unregistered Project files' }))
        .getAllByRole('button', { name: 'Close' })
        .at(-1)!,
    );

    vi.mocked(window.noveltea.auditProjectAssets).mockResolvedValue({
      ok: true,
      success: true,
      untrackedFiles: [{ ...mediaFile, revision: '100:2' }, otherFile],
      skippedUnstableFiles: [],
      diagnostics: [],
    });
    fireEvent.click(screen.getByRole('button', { name: /Unregistered files \(2\)/ }));
    fireEvent.click(
      within(screen.getByRole('dialog', { name: 'Unregistered Project files' }))
        .getAllByRole('button', { name: 'Close' })
        .at(-1)!,
    );
    expect(await screen.findByText('1 new importable media file')).toBeInTheDocument();
  });

  it('keeps the bottom-panel host available and toggleable without a Project', () => {
    useBottomPanelStore.getState().setVisible(false);

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );

    expect(screen.getByTestId('bottom-panel')).toBeInTheDocument();
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'toggle-bottom-panel' }),
      );
    });
    expect(useBottomPanelStore.getState().visible).toBe(true);
  });

  it('shows/focuses Terminal with its dedicated shortcut and hides it when already active', () => {
    let shortcut: ((command: import('../../shared/editor-hotkeys').EditorHotkeyId) => void) | null =
      null;
    vi.mocked(window.noveltea.onEditorShortcut).mockImplementation((callback) => {
      shortcut = callback;
      return () => undefined;
    });
    useBottomPanelStore.getState().setVisible(false);
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );

    act(() => shortcut?.('view.toggleTerminal'));
    expect(useBottomPanelStore.getState()).toMatchObject({
      visible: true,
      activePanelId: 'terminal',
    });
    act(() => shortcut?.('view.toggleTerminal'));
    expect(useBottomPanelStore.getState().visible).toBe(false);
  });

  it('does not intercept ordinary editor shortcuts while focus is inside Terminal', () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const terminal = document.createElement('div');
    terminal.dataset.terminalPanel = '';
    const textarea = document.createElement('textarea');
    terminal.appendChild(textarea);
    document.body.appendChild(terminal);

    fireEvent.keyDown(textarea, { key: 'p', ctrlKey: true });
    expect(screen.queryByRole('dialog', { name: /command/i })).not.toBeInTheDocument();

    useBottomPanelStore.getState().setVisible(true);
    textarea.addEventListener('keydown', (event) => event.stopPropagation());
    fireEvent.keyDown(textarea, { key: 'j', ctrlKey: true });
    expect(useBottomPanelStore.getState().visible).toBe(false);
    terminal.remove();
  });

  it('requires confirmation for a startup Project handoff and opens the imported Project after confirmation', async () => {
    vi.mocked(window.noveltea.takePendingProjectImport)
      .mockResolvedValueOnce({
        source: {
          kind: 'remote',
          url: 'https://assets.noveltea.dev/examples/verbs.ntproject',
          sha256: 'a'.repeat(64),
        },
        suggestedName: 'Verbs Example',
      })
      .mockResolvedValue(null);
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: true,
      projectPath: '/home/test/Documents/NovelTea/verbs-example',
      projectFilePath: '/home/test/Documents/NovelTea/verbs-example/project.yaml',
      projectSessionId: 'imported-project-session',
      contentProject: stripEditorProjectState(
        createAuthoringProject({ id: 'verbs-example', name: 'Verbs Example' }),
      ),
      savedContentProject: stripEditorProjectState(
        createAuthoringProject({ id: 'verbs-example', name: 'Verbs Example' }),
      ),
      editorState: emptyEditorProjectState(),
      repairs: [],
      diagnostics: [],
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );

    expect(
      await screen.findByRole('heading', { name: 'Import NovelTea Project' }),
    ).toBeInTheDocument();
    expect(screen.getByLabelText('Project name')).toHaveValue('Verbs Example');
    expect(window.noveltea.completeProjectImport).not.toHaveBeenCalled();

    fireEvent.click(screen.getByRole('button', { name: 'Import Project' }));

    await waitFor(() =>
      expect(window.noveltea.completeProjectImport).toHaveBeenCalledWith({
        request: {
          source: {
            kind: 'remote',
            url: 'https://assets.noveltea.dev/examples/verbs.ntproject',
            sha256: 'a'.repeat(64),
          },
          suggestedName: 'Verbs Example',
        },
        projectName: 'Verbs Example',
        destination: '/home/test/Documents/NovelTea/verbs-example',
      }),
    );
    await waitFor(() =>
      expect(window.noveltea.openProject).toHaveBeenCalledWith(
        '/home/test/Documents/NovelTea/verbs-example',
      ),
    );
  });

  it('routes asset-only watcher events to asset audit without republishing authoring state', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    const assetRevision = `xxh3-128:${'b'.repeat(32)}` as `xxh3-128:${string}`;
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() =>
      expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalledWith(
        'opened-project-session',
      ),
    );
    vi.mocked(window.noveltea.auditProjectAssets).mockClear();
    const beforeDocument = useProjectStore.getState().document;
    const beforeSavedDocument = useProjectStore.getState().savedDocument;
    const beforeProjectRevision = useProjectStore.getState().projectRevision;
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    expect(callback).toBeDefined();

    act(() => {
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: ['assets/images/logo.png'],
        authoringChangedPaths: [],
        assetChangedPaths: ['assets/images/logo.png'],
        assetFileRevisions: { 'assets/images/logo.png': assetRevision },
      });
    });

    await waitFor(() => expect(window.noveltea.auditProjectAssets).toHaveBeenCalledTimes(1));
    expect(useProjectStore.getState().document).toBe(beforeDocument);
    expect(useProjectStore.getState().savedDocument).toBe(beforeSavedDocument);
    expect(useProjectStore.getState().projectRevision).toBe(beforeProjectRevision);
    expect(useWorkspaceStore.getState().statusMessage).not.toBe(
      'Reloaded external project changes',
    );
  });

  it('surfaces a missing tracked asset without republishing or clearing the authoring project', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() =>
      expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalledWith(
        'opened-project-session',
      ),
    );
    const beforeDocument = useProjectStore.getState().document;
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    expect(callback).toBeDefined();

    act(() => {
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: ['assets/images/missing.png'],
        authoringChangedPaths: [],
        assetChangedPaths: ['assets/images/missing.png'],
        assetFileRevisions: { 'assets/images/missing.png': 'absent' },
        assetDiagnostics: [
          {
            code: 'workspace.asset-source.missing',
            severity: 'error',
            category: 'Asset source',
            path: '/assets/images/missing.png',
            message: "Referenced asset source 'assets/images/missing.png' is missing.",
            boundaries: ['authoring'],
            ownerPaths: ['/assets/images/missing.png'],
          },
        ],
      });
    });

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe(
        'Asset source changes require attention',
      ),
    );
    expect(useProjectStore.getState().document).toBe(beforeDocument);
    expect(isAuthoringProject(useProjectStore.getState().document)).toBe(true);
    expect(useBottomPanelStore.getState()).toMatchObject({
      visible: true,
      activePanelId: 'problems',
    });
    expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
      expect.objectContaining({ category: 'Asset source', severity: 'error' }),
    );
  });

  it('clears a latched external-source error when the repaired source returns to the current revision', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    const revision = `xxh3-128:${'a'.repeat(32)}` as `xxh3-128:${string}`;
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() =>
      expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalledWith(
        'opened-project-session',
      ),
    );
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    expect(callback).toBeDefined();

    act(() => {
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: ['records/rooms/hall.yaml'],
        authoringChangedPaths: ['records/rooms/hall.yaml'],
        assetChangedPaths: [],
        authoring: {
          success: false,
          diagnostics: [
            {
              code: 'authoring.workspace.invalid',
              severity: 'error',
              category: 'Project workspace',
              path: '/rooms/hall/data',
              message: 'Required Room field is missing.',
              boundaries: ['authoring'],
              ownerPaths: ['/rooms/hall/data'],
            },
          ],
        },
      });
    });

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe(
        'External project changes contain unreadable source files',
      ),
    );
    expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
      expect.objectContaining({ category: 'External project source', severity: 'error' }),
    );

    act(() => {
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: ['records/rooms/hall.yaml'],
        authoringChangedPaths: ['records/rooms/hall.yaml'],
        assetChangedPaths: [],
        authoring: {
          success: true,
          diagnostics: [],
          affectedPaths: [],
          externalValueByPath: {},
          fileRevisions: { 'records/rooms/hall.yaml': revision },
          scriptSourcePaths: {},
        },
      });
    });

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe(
        'External project source is valid again',
      ),
    );
    expect(useWorkspaceStore.getState().diagnostics).not.toContainEqual(
      expect.objectContaining({ category: 'External project source' }),
    );
    expect(isAuthoringProject(useProjectStore.getState().document)).toBe(true);
  });

  it('publishes an external Room source edit without invalidating the live authoring project', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    const externalProject = structuredClone(project);
    externalProject.rooms.hall!.description = 'Changed outside NovelTea';
    const roomRevision = `xxh3-128:${'c'.repeat(32)}` as `xxh3-128:${string}`;
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() =>
      expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalledWith(
        'opened-project-session',
      ),
    );
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    expect(callback).toBeDefined();

    act(() => {
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: ['records/rooms/hall.yaml'],
        authoringChangedPaths: ['records/rooms/hall.yaml'],
        assetChangedPaths: [],
        authoring: {
          success: true,
          diagnostics: [],
          affectedPaths: ['/rooms/hall/description'],
          externalValueByPath: {
            '/rooms/hall/description': {
              exists: true,
              value: 'Changed outside NovelTea',
            },
          },
          fileRevisions: { 'records/rooms/hall.yaml': roomRevision },
          scriptSourcePaths: {},
        },
      });
    });

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe('Reloaded external project changes'),
    );
    const live = useProjectStore.getState().document;
    expect(authoringProjectSchema.safeParse(live).success).toBe(true);
    expect(isAuthoringProject(live)).toBe(true);
    if (isAuthoringProject(live)) {
      expect(live.rooms.hall?.description).toBe('Changed outside NovelTea');
    }
    expect(isAuthoringProject(useWorkspaceStore.getState().project)).toBe(true);
  });

  it.each([false, true])(
    'reconciles watcher changes through native source (second drift: %s)',
    async (secondDrift) => {
      const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
      project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
      useProjectStore.getState().loadProjectDocument({
        document: project,
        savedDocument: project,
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        projectSessionId: 'opened-project-session',
      });
      useWorkspaceStore.setState({
        project,
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
      });
      useCommandStore.getState().enableNativeCommandMode(0);
      window.noveltea.nativeProjectReconcile = vi
        .fn()
        .mockImplementation(async (_session, revision: number) => ({
          accepted: true,
          error: '',
          affectedRecords: ['rooms/hall'],
          diagnosticsAdded: [],
          diagnosticsRemoved: [],
          snapshot: {
            workingRevision: revision + 1,
            source: {},
            baseline: {},
            diskSourceRevision: `xxh3-128:${'a'.repeat(32)}`,
            normalized: null,
            dirtyPatches: [],
            dirty: false,
            valid: true,
            diagnostics: [],
            recordSnapshots: {
              'rooms/hall': {
                workingRevision: revision + 1,
                diskSourceRevision: `xxh3-128:${'d'.repeat(32)}`,
                source: { ...project.rooms.hall!, description: 'Authoritative native source' },
                baseline: { ...project.rooms.hall!, description: 'Authoritative native source' },
                normalized: { ...project.rooms.hall!, description: 'Authoritative native source' },
                normalizedBaseline: {
                  ...project.rooms.hall!,
                  description: 'Authoritative native source',
                },
                dirtyPatches: [],
                dirty: false,
                valid: true,
                diagnostics: [],
                conflictingPaths: [],
              },
            },
          },
        }));
      let supersede!: (value: { validationStatus: 'superseded'; diagnostics: [] }) => void;
      const nativeValidate = vi.fn((_session, revision, explicit) =>
        explicit && (revision === 0 || (secondDrift && revision === 1))
          ? new Promise<{ validationStatus: 'superseded'; diagnostics: [] }>((resolve) => {
              supersede = resolve;
            })
          : Promise.resolve({ diagnostics: [] }),
      );
      installNativeValidationFixture(nativeValidate);
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );
      await waitFor(() => expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalled());
      act(() => {
        window.dispatchEvent(
          new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'validate' }),
        );
      });
      await waitFor(() => expect(supersede).toBeDefined());
      const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
      const documentBefore = useProjectStore.getState().document;
      const revisionBefore = useProjectStore.getState().projectRevision;
      const event: ProjectWorkspaceWatchEvent = {
        projectSessionId: 'opened-project-session',
        changedPaths: ['records/rooms/hall.yaml'],
        authoringChangedPaths: ['records/rooms/hall.yaml'],
        assetChangedPaths: [],
        authoring: {
          success: true,
          diagnostics: [],
          affectedPaths: ['/rooms/hall/description'],
          externalValueByPath: {
            '/rooms/hall/description': { exists: true, value: 'Changed on disk' },
          },
          fileRevisions: { 'records/rooms/hall.yaml': `xxh3-128:${'c'.repeat(32)}` },
          scriptSourcePaths: {},
        },
      };
      act(() => {
        callback?.(event);
      });
      expect(useProjectStore.getState().document).toBe(documentBefore);
      expect(useProjectStore.getState().projectRevision).toBe(revisionBefore);
      await waitFor(() => expect(useCommandStore.getState().nativeWorkingRevision).toBe(1));
      expect(window.noveltea.nativeProjectReconcile).toHaveBeenCalledWith(
        'opened-project-session',
        0,
        'rooms/hall',
      );
      expect((useProjectStore.getState().document as typeof project).rooms.hall?.description).toBe(
        'Authoritative native source',
      );
      expect(
        (useProjectStore.getState().savedDocument as typeof project).rooms.hall?.description,
      ).toBe('Authoritative native source');
      expect(useCommandStore.getState().nativeProjectionRevision).toBe(
        useProjectStore.getState().projectRevision,
      );
      await act(async () => supersede({ validationStatus: 'superseded', diagnostics: [] }));
      if (secondDrift) {
        await waitFor(() =>
          expect(nativeValidate).toHaveBeenCalledWith(
            'opened-project-session',
            1,
            true,
            expect.any(Number),
          ),
        );
        act(() => callback?.(event));
        await waitFor(() => expect(useCommandStore.getState().nativeWorkingRevision).toBe(2));
        await act(async () => supersede({ validationStatus: 'superseded', diagnostics: [] }));
      }
      await waitFor(() =>
        expect(
          useWorkspaceStore.getState().timeline.find((entry) => entry.source === 'validation'),
        ).toMatchObject({
          detail: { validationStatus: secondDrift ? 'failed' : 'complete' },
        }),
      );
      expect(
        nativeValidate.mock.calls.filter((args) => args[2] === true).map((args) => args[1]),
      ).toEqual([0, 1]);
      if (secondDrift) {
        expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
          expect.objectContaining({
            code: 'editor.native-validation.source-conflict',
            severity: 'error',
          }),
        );
      }
      Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
    },
  );

  it('attributes invalid external YAML to its owner and clears the error when corrected', async () => {
    const project = createAuthoringProject({ id: 'native-invalid', name: 'Native Invalid' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    installNativeValidationFixture(vi.fn().mockResolvedValue({ diagnostics: [] }));
    window.noveltea.nativeProjectReconcile = vi
      .fn()
      .mockResolvedValueOnce({
        accepted: false,
        error: 'Invalid external YAML source: malformed',
        affectedRecords: [],
        snapshot: { workingRevision: 0 },
      })
      .mockResolvedValueOnce({
        accepted: true,
        error: '',
        affectedRecords: [],
        snapshot: { workingRevision: 0 },
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
      });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    const event = {
      projectSessionId: 'opened-project-session',
      changedPaths: ['records/rooms/hall.yaml'],
      authoringChangedPaths: ['records/rooms/hall.yaml'],
      assetChangedPaths: [],
    };
    act(() => callback?.(event));
    await waitFor(() =>
      expect(useWorkspaceStore.getState().diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'editor.native-external.reconciliation-failed',
            path: '/rooms/hall',
          }),
        ]),
      ),
    );
    await act(async () => {
      await refreshNativeProjectDiagnostics(true);
    });
    expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
      expect.objectContaining({
        code: 'editor.native-external.reconciliation-failed',
        path: '/rooms/hall',
      }),
    );
    act(() => callback?.(event));
    await waitFor(() => expect(window.noveltea.nativeProjectReconcile).toHaveBeenCalledTimes(2));
    await waitFor(() =>
      expect(
        useWorkspaceStore
          .getState()
          .diagnostics.some(
            (diagnostic) => diagnostic.code === 'editor.native-external.reconciliation-failed',
          ),
      ).toBe(false),
    );
    Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
  });

  it('projects a live native working-file repair through the serialized command queue', async () => {
    const project = createAuthoringProject({ id: 'native-working-watch', name: 'Live Repair' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    const repaired = { ...project.rooms.hall!, label: 'Agent live repair' };
    const importWorking = vi.fn().mockResolvedValue({
      result: {
        accepted: true,
        error: '',
        affectedRecords: ['rooms/hall'],
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
        snapshot: {
          workingRevision: 1,
          source: {},
          baseline: {},
          diskSourceRevision: `xxh3-128:${'a'.repeat(32)}`,
          normalized: null,
          dirtyPatches: [],
          dirty: false,
          valid: true,
          diagnostics: [],
          recordSnapshots: {
            'rooms/hall': {
              workingRevision: 1,
              diskSourceRevision: `xxh3-128:${'d'.repeat(32)}`,
              source: repaired,
              baseline: project.rooms.hall,
              normalized: repaired,
              normalizedBaseline: project.rooms.hall,
              dirtyPatches: [{ operation: 'replace', path: '/label', value: 'Agent live repair' }],
              dirty: true,
              valid: true,
              diagnostics: [],
              conflictingPaths: [],
            },
          },
        },
      },
      warnings: [],
      textSources: {},
    });
    window.noveltea.nativeProjectImportWorkingSources = importWorking;
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await waitFor(() => expect(window.noveltea.startProjectWorkspaceWatcher).toHaveBeenCalled());
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    act(() =>
      callback?.({
        projectSessionId: 'opened-project-session',
        changedPaths: [],
        authoringChangedPaths: [],
        assetChangedPaths: [],
        workingSourceChanged: true,
      }),
    );
    await waitFor(() => expect(importWorking).toHaveBeenCalledWith('opened-project-session', 0));
    await waitFor(() => expect(useCommandStore.getState().nativeWorkingRevision).toBe(1));
    expect((useProjectStore.getState().document as typeof project).rooms.hall?.label).toBe(
      'Agent live repair',
    );
    expect((useProjectStore.getState().savedDocument as typeof project).rooms.hall?.label).toBe(
      'Hall',
    );
    expect(useCommandStore.getState().nativeProjectionRevision).toBe(
      useProjectStore.getState().projectRevision,
    );
    expect(useWorkspaceStore.getState().statusMessage).toBe(
      'Imported external working-source changes',
    );
  });

  it('reports damaged external working files and clears their Problems warning after repair', async () => {
    const project = createAuthoringProject({
      id: 'native-working-invalid',
      name: 'Unfinished Repair',
    });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useCommandStore.getState().enableNativeCommandMode(0);
    const result = {
      accepted: true,
      error: '',
      snapshot: { workingRevision: 0 },
      affectedRecords: [],
      diagnosticsAdded: [],
      diagnosticsRemoved: [],
    };
    const importWorking = vi
      .fn()
      .mockResolvedValueOnce({
        result,
        warnings: [
          {
            sourcePath: 'records/rooms/broken.yaml',
            message: 'Agent working YAML is incomplete.',
          },
        ],
        textSources: {},
      })
      .mockResolvedValue({ result, warnings: [], textSources: {} });
    window.noveltea.nativeProjectImportWorkingSources = importWorking;
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const callback = vi.mocked(window.noveltea.onProjectWorkspaceChanged).mock.calls.at(-1)?.[0];
    const workingEvent = {
      projectSessionId: 'opened-project-session',
      changedPaths: [],
      authoringChangedPaths: [],
      assetChangedPaths: [],
      workingSourceChanged: true,
    };
    act(() => callback?.(workingEvent));
    await waitFor(() =>
      expect(useWorkspaceStore.getState().diagnostics).toEqual(
        expect.arrayContaining([
          expect.objectContaining({
            code: 'editor.working-source.reconciliation-required',
            message: 'Agent working YAML is incomplete.',
          }),
        ]),
      ),
    );
    act(() => callback?.(workingEvent));
    await waitFor(() => expect(importWorking).toHaveBeenCalledTimes(2));
    await waitFor(() =>
      expect(
        useWorkspaceStore
          .getState()
          .diagnostics.some(
            (diagnostic) => diagnostic.code === 'editor.working-source.reconciliation-required',
          ),
      ).toBe(false),
    );
  });

  it('shows Loading immediately for a recent Project until its Open completes', async () => {
    const project = stripEditorProjectState(
      createAuthoringProject({ id: 'large-story', name: 'Large Story' }),
    );
    let finishOpen!: (value: Awaited<ReturnType<typeof window.noveltea.openProject>>) => void;
    vi.mocked(window.noveltea.openProject).mockImplementationOnce(
      () => new Promise((resolve) => (finishOpen = resolve)),
    );

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const overlay = screen.getByTestId('project-opening-overlay');
    expect(overlay).toHaveClass('opacity-0', 'pointer-events-none', 'transition-none');
    expect(overlay).toHaveAttribute('aria-hidden', 'true');
    dispatchOpenProject('/mock/large-story');

    const loading = screen.getByRole('status', { name: 'Loading project' });
    expect(loading).toBe(overlay);
    expect(loading).toHaveTextContent('Loading...');
    expect(loading).toHaveClass('fixed', 'inset-0', 'z-[60]');
    expect(loading).toHaveClass('bg-black/45');
    expect(loading).toHaveClass('transition-opacity', 'duration-200', 'delay-100', 'opacity-100');
    expect(loading).toHaveAttribute('aria-hidden', 'false');
    expect(loading.querySelector('.animate-spin')).not.toBeNull();
    await waitFor(() =>
      expect(window.noveltea.openProject).toHaveBeenCalledWith('/mock/large-story'),
    );
    expect(screen.getByRole('status', { name: 'Loading project' })).toBeInTheDocument();

    await act(async () => {
      finishOpen({
        ok: true,
        success: true,
        projectPath: '/mock/large-story',
        projectFilePath: '/mock/large-story/project.yaml',
        projectSessionId: 'large-story-session',
        contentProject: project,
        savedContentProject: project,
        editorState: emptyEditorProjectState(),
        diagnostics: [],
      });
    });

    await waitFor(() =>
      expect(screen.queryByRole('status', { name: 'Loading project' })).not.toBeInTheDocument(),
    );
    expect(overlay).toHaveClass('opacity-0', 'transition-none', 'pointer-events-none');
    expect(overlay).toHaveAttribute('aria-hidden', 'true');
    expect(useProjectStore.getState().document).toMatchObject({
      project: { id: 'large-story' },
    });
  });

  it('shows Loading after choosing a Project directory and clears it on failure', async () => {
    vi.mocked(window.noveltea.selectProjectDirectory).mockResolvedValueOnce('/mock/broken');
    let failOpen!: (error: Error) => void;
    vi.mocked(window.noveltea.openProject).mockImplementationOnce(
      () => new Promise((_, reject) => (failOpen = reject)),
    );

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'open-project' }),
      );
    });
    await waitFor(() => expect(window.noveltea.openProject).toHaveBeenCalledWith('/mock/broken'));
    expect(screen.getByRole('status', { name: 'Loading project' })).toHaveTextContent('Loading...');

    await act(async () => failOpen(new Error('Could not open Project')));
    await waitFor(() =>
      expect(screen.queryByRole('status', { name: 'Loading project' })).not.toBeInTheDocument(),
    );
    expect(screen.getByTestId('project-opening-overlay')).toHaveClass(
      'opacity-0',
      'transition-none',
    );
    expect(useWorkspaceStore.getState().statusMessage).toBe('Could not open Project');
  });

  it('Save As makes the copied Project active and restores native dirty recovery', async () => {
    const saved = createAuthoringProject({ id: 'save-as-story', name: 'Original' });
    saved.rooms.hall = { id: 'hall', label: 'Original Room', data: defaultRoomData('Hall') };
    const working = structuredClone(saved);
    working.rooms.hall!.label = 'Unsaved Room';
    const editorState = emptyEditorProjectState();
    editorState.recovery.saveUnitsById['record:rooms:hall'] = {
      sequence: 1,
      patches: [{ op: 'replace', path: '/rooms/hall/label', value: 'Unsaved Room' }],
      affectedPaths: ['/rooms/hall/label'],
      pendingRawInputByPath: {
        '/rooms/hall/data/stages/0/inline/nodes/0/camera/referenceSize/0': { value: '-' },
      },
      atomicTransactionGroupIds: [],
    };
    const baseline = mergeEditorProjectState(toJsonValue(saved), editorState);
    const dirty = mergeEditorProjectState(toJsonValue(working), editorState);
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: dirty,
        savedDocument: baseline,
        projectPath: '/mock/original',
        projectFilePath: '/mock/original/project.yaml',
        projectSessionId: 'source-session',
        nativeSession: true,
      }),
    ).toBe(true);
    setLoadedEditorProjectState(editorState);
    useCommandStore.getState().enableNativeCommandMode(2);
    vi.mocked(window.noveltea.saveProjectCopyAs).mockResolvedValueOnce({
      ok: true,
      success: true,
      projectPath: '/mock/copied-story',
      projectFilePath: '/mock/copied-story/project.yaml',
      diagnostics: [],
    });
    vi.mocked(window.noveltea.openProject).mockImplementationOnce(async (path) => {
      expect(path).toBe('/mock/copied-story');
      const [sourceId, copied] = vi.mocked(window.noveltea.saveProjectCopyAs).mock.calls[0]!;
      expect(sourceId).toBe('source-session');
      expect(copied).toMatchObject({
        rooms: { hall: { label: 'Original Room' } },
        editor: { recovery: { saveUnitsById: { 'record:rooms:hall': expect.any(Object) } } },
      });
      return {
        ok: true,
        success: true,
        projectPath: '/mock/copied-story',
        projectFilePath: '/mock/copied-story/project.yaml',
        projectSessionId: 'copied-session',
        contentProject: stripEditorProjectState(saved),
        savedContentProject: stripEditorProjectState(saved),
        nativeRecoveredContentProject: stripEditorProjectState(working),
        nativeWorkingRevision: 3,
        editorState: editorProjectStateFromProject(copied),
        diagnostics: [],
      };
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await act(async () => {
      window.dispatchEvent(new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'save-as' }));
    });
    await waitFor(() => {
      expect(useProjectStore.getState().projectSessionId).toBe('copied-session');
    });
    expect(useProjectStore.getState().projectFilePath).toBe('/mock/copied-story/project.yaml');
    expect(useProjectStore.getState().savedDocument).toMatchObject({
      rooms: { hall: { label: 'Original Room' } },
    });
    expect(useProjectStore.getState().document).toMatchObject({
      rooms: { hall: { label: 'Unsaved Room' } },
    });
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(3);
    expect(useCommandStore.getState().nativeProjectSessionId).toBe('copied-session');
    expect(useProjectStore.getState().document).toMatchObject({
      editor: {
        recovery: {
          saveUnitsById: {
            'record:rooms:hall': {
              pendingRawInputByPath: {
                '/rooms/hall/data/stages/0/inline/nodes/0/camera/referenceSize/0': { value: '-' },
              },
            },
          },
        },
      },
    });
    expect(window.noveltea.openProject).toHaveBeenCalledTimes(1);
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
    // A subsequent ordinary Save must go to the newly admitted native
    // session, never to the original Project directory.
    act(() =>
      usePendingInputStore
        .getState()
        .clearPendingInput(
          'record:rooms:hall',
          '/rooms/hall/data/stages/0/inline/nodes/0/camera/referenceSize/0',
        ),
    );
    const nativeSave = vi.fn().mockResolvedValue({
      accepted: true,
      error: '',
      snapshot: { workingRevision: 3 },
      affectedRecords: [],
      diagnosticsAdded: [],
      diagnosticsRemoved: [],
    });
    Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
      configurable: true,
      value: nativeSave,
    });
    try {
      const savedResult = await saveActiveSaveUnit('record:rooms:hall');
      expect(savedResult.success, JSON.stringify(savedResult.diagnostics)).toBe(true);
      expect(nativeSave).toHaveBeenCalledWith(
        'copied-session',
        3,
        'record:rooms:hall',
        expect.any(Object),
      );
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectSaveUnit');
    }
  });

  it('Save As keeps the original native session if the copied Project cannot open', async () => {
    const original = createAuthoringProject({ id: 'source', name: 'Source Project' });
    expect(
      useProjectStore.getState().loadProjectDocument({
        document: original,
        savedDocument: original,
        projectPath: '/mock/original',
        projectFilePath: '/mock/original/project.yaml',
        projectSessionId: 'source-session',
        nativeSession: true,
      }),
    ).toBe(true);
    useCommandStore.getState().enableNativeCommandMode(2);
    useWorkbenchStore.getState().openTab(buildProjectSettingsTab());
    const tabIds = Object.keys(useWorkbenchStore.getState().tabsById);
    vi.mocked(window.noveltea.saveProjectCopyAs).mockResolvedValueOnce({
      ok: true,
      success: true,
      projectPath: '/mock/copied-story',
      projectFilePath: '/mock/copied-story/project.yaml',
      diagnostics: [],
    });
    vi.mocked(window.noveltea.openProject).mockResolvedValueOnce({
      ok: false,
      success: false,
      projectPath: '/mock/copied-story',
      projectFilePath: '/mock/copied-story/project.yaml',
      diagnostics: [{ severity: 'error', path: '/', message: 'Copied admission rejected' }],
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await act(async () => {
      window.dispatchEvent(new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'save-as' }));
    });
    await waitFor(() => expect(window.noveltea.openProject).toHaveBeenCalledTimes(1));
    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe('Copied admission rejected'),
    );
    expect(useProjectStore.getState().projectSessionId).toBe('source-session');
    expect(useProjectStore.getState().projectPath).toBe('/mock/original');
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(2);
    expect(Object.keys(useWorkbenchStore.getState().tabsById)).toEqual(tabIds);
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
  });

  it('retains the incumbent workbench and native session after rejected Open, then switches on success', async () => {
    const incumbent = createAuthoringProject({ id: 'incumbent', name: 'Existing Project' });
    useProjectStore.getState().loadProjectDocument({
      document: incumbent,
      savedDocument: incumbent,
      projectPath: '/mock/incumbent',
      projectFilePath: '/mock/incumbent/project.yaml',
      projectSessionId: 'incumbent-session',
    });
    useWorkspaceStore.setState({
      project: incumbent,
      projectPath: '/mock/incumbent',
      projectFilePath: '/mock/incumbent/project.yaml',
    });
    useCommandStore.getState().enableNativeCommandMode(4);
    useWorkbenchStore.getState().openTab(buildProjectSettingsTab());
    const tabsBefore = Object.keys(useWorkbenchStore.getState().tabsById);
    vi.mocked(window.noveltea.openProject).mockResolvedValueOnce({
      ok: false,
      success: false,
      projectPath: '/mock/invalid',
      projectFilePath: '/mock/invalid/project.yaml',
      diagnostics: [{ severity: 'error', path: '/', message: 'Candidate invalid' }],
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/invalid');
    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe('Candidate invalid'),
    );
    expect(useProjectStore.getState().document).toMatchObject({ project: { id: 'incumbent' } });
    expect(useProjectStore.getState().projectSessionId).toBe('incumbent-session');
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(4);
    expect(Object.keys(useWorkbenchStore.getState().tabsById)).toEqual(tabsBefore);
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();

    const next = createAuthoringProject({ id: 'next', name: 'Next Project' });
    vi.mocked(window.noveltea.openProject).mockResolvedValueOnce({
      ok: true,
      success: true,
      projectPath: '/mock/next',
      projectFilePath: '/mock/next/project.yaml',
      projectSessionId: 'next-session',
      contentProject: stripEditorProjectState(next),
      savedContentProject: stripEditorProjectState(next),
      nativeWorkingRevision: 0,
      editorState: emptyEditorProjectState(),
      diagnostics: [],
    });
    dispatchOpenProject('/mock/next');
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        project: { id: 'next' },
      }),
    );
    expect(useProjectStore.getState().projectSessionId).toBe('next-session');
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(0);
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
  });

  it('keeps the saved Project open and reports archived recovery instead of replaying an orphaned renderer patch', async () => {
    const clean = createAuthoringProject({ id: 'orphaned-recovery', name: 'Saved title' });
    const editorState = emptyEditorProjectState();
    editorState.recovery.saveUnitsById['project:settings'] = {
      sequence: 1,
      patches: [{ op: 'replace', path: '/project/name', value: 'Unreplayed title' }],
      affectedPaths: ['/project/name'],
      pendingRawInputByPath: {},
      atomicTransactionGroupIds: [],
    };
    const message = 'Original unsaved recovery preserved at /mock/state.json.quarantine-test.';
    vi.mocked(window.noveltea.openProject).mockResolvedValueOnce({
      ok: true,
      success: true,
      projectPath: '/mock/orphaned',
      projectFilePath: '/mock/orphaned/project.yaml',
      projectSessionId: 'orphaned-native-session',
      contentProject: stripEditorProjectState(clean),
      savedContentProject: stripEditorProjectState(clean),
      nativeWorkingRevision: 3,
      editorState,
      repairs: [],
      diagnostics: [
        {
          code: 'editor.recovery.local-quarantined',
          severity: 'warning',
          path: '/editor/recovery',
          category: 'Project recovery',
          message,
        },
      ],
    });
    installNativeValidationFixture(
      vi.fn().mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    );
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/orphaned');
    expect(
      await screen.findByRole('heading', { name: 'Project recovery requires attention' }),
    ).toBeInTheDocument();
    expect(screen.getAllByText(message).length).toBeGreaterThan(0);
    expect(useProjectStore.getState().document).toMatchObject({ project: { name: 'Saved title' } });
    expect(useProjectStore.getState().savedDocument).toMatchObject({
      project: { name: 'Saved title' },
    });
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(3);
    Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
  });

  it('opens and closes a native recovered Project without legacy semantic admission', async () => {
    const clean = createAuthoringProject({ id: 'native-recovery', name: 'Saved title' });
    const dirty = structuredClone(clean);
    dirty.project.name = 'Recovered title';
    vi.mocked(window.noveltea.openProject).mockResolvedValueOnce({
      ok: true,
      success: true,
      projectPath: '/mock/native',
      projectFilePath: '/mock/native/project.yaml',
      projectSessionId: 'recovered-native-session',
      contentProject: stripEditorProjectState(clean),
      savedContentProject: stripEditorProjectState(clean),
      nativeRecoveredContentProject: stripEditorProjectState(dirty),
      nativeWorkingRevision: 3,
      editorState: emptyEditorProjectState(),
      repairs: [],
      diagnostics: [],
    });
    installNativeValidationFixture(
      vi.fn().mockResolvedValue({ ok: true, success: true, diagnostics: [] }),
    );
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/native');
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        project: { name: 'Recovered title' },
      }),
    );
    expect(useProjectStore.getState().savedDocument).toMatchObject({
      project: { name: 'Saved title' },
    });
    expect(useCommandStore.getState().nativeWorkingRevision).toBe(3);
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });
    await waitFor(() => expect(useProjectStore.getState().document).toBeNull());
    expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalled();
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
  });

  it('keeps Problems unchanged while an invalid record Save is rejected', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    const session = 'invalid-record-save-session';
    admitNativeRendererCommandFixture(project, session);

    await act(async () => {
      await useCommandStore.getState().executeCommandAsync({
        type: 'project.applyPatch',
        label: 'Edit invalid Room',
        payload: [{ op: 'replace', path: '/rooms/hall/label', value: 'Invalid Hall' }],
        originSaveUnitId: 'record:rooms:hall',
        persistencePolicy: 'manual-save',
      });
    });
    const diagnostic = {
      code: 'room.invalid',
      severity: 'error' as const,
      path: '/rooms/hall/data/description',
      message: 'Invalid Room data.',
    };
    const nativeValidate = vi.fn().mockResolvedValue({ diagnostics: [diagnostic] });
    const nativeSave = vi.fn().mockResolvedValue({
      accepted: false,
      error: 'Invalid Room data.',
      diagnosticsAdded: [diagnostic],
      snapshot: { workingRevision: 1 },
    });
    installNativeValidationFixture(nativeValidate);
    Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
      configurable: true,
      value: nativeSave,
    });
    try {
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );
      await waitFor(() =>
        expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
          expect.objectContaining({ code: 'room.invalid' }),
        ),
      );
      act(() => useWorkbenchStore.getState().openTab(buildRoomDetailTabForRecord('hall')));
      const before = useWorkspaceStore.getState().diagnostics;
      const changed: (typeof before)[] = [];
      const unsubscribe = useWorkspaceStore.subscribe((next, previous) => {
        if (next.diagnostics !== previous.diagnostics) changed.push(next.diagnostics);
      });
      try {
        await act(async () => {
          window.dispatchEvent(
            new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'save' }),
          );
        });
        await waitFor(() => expect(nativeSave).toHaveBeenCalledTimes(1));
        await waitFor(() =>
          expect(useWorkspaceStore.getState().statusMessage).toContain('Invalid Room data.'),
        );
        // The failed Save may report its error in the status/timeline, but must
        // not temporarily replace the unchanged native validation findings.
        expect(changed).toEqual([]);
        expect(useWorkspaceStore.getState().diagnostics).toBe(before);

        // A genuine new native validation result must still update Problems.
        nativeValidate.mockResolvedValue({
          diagnostics: [{ ...diagnostic, message: 'A newly detected Room error.' }],
        });
        await act(async () => refreshNativeProjectDiagnostics(true));
        await waitFor(() =>
          expect(useWorkspaceStore.getState().diagnostics[0]?.message).toBe(
            'A newly detected Room error.',
          ),
        );
        expect(changed).toHaveLength(1);
      } finally {
        unsubscribe();
      }
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
      Reflect.deleteProperty(window.noveltea, 'nativeProjectSaveUnit');
    }
  });

  it('does not flash rejected Save All diagnostics over unchanged native Problems', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    project.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    project.rooms.kitchen = { id: 'kitchen', label: 'Kitchen', data: defaultRoomData('Kitchen') };
    const native = admitNativeRendererCommandFixture(project, 'partial-save-diagnostics');
    for (const [id, label] of [
      ['hall', 'Invalid Hall'],
      ['kitchen', 'Valid Kitchen'],
    ]) {
      const command = await useCommandStore.getState().executeCommandAsync({
        type: 'project.applyPatch',
        label: `Edit ${id}`,
        payload: [{ op: 'replace', path: `/rooms/${id}/label`, value: label }],
        originSaveUnitId: `record:rooms:${id}`,
        persistencePolicy: 'manual-save',
      });
      expect(command.ok).toBe(true);
    }
    const diagnostic = {
      code: 'room.description.key.invalid',
      severity: 'error' as const,
      path: '/rooms/hall/data/description/source/key',
      message: 'String does not match pattern.',
    };
    const nativeValidate = vi.fn().mockResolvedValue({ diagnostics: [diagnostic] });
    const actualSave = window.noveltea.nativeProjectSaveUnit;
    const nativeSave = vi.fn((...args: Parameters<typeof actualSave>) =>
      args[2] === 'record:rooms:kitchen'
        ? actualSave(...args)
        : Promise.resolve({
            accepted: false,
            error:
              'Cannot save invalid dependent Project record: /rooms/hall/data/description/source/key',
            diagnosticsAdded: [diagnostic],
            snapshot: { workingRevision: native.workingRevision(), diagnostics: [diagnostic] },
          }),
    );
    installNativeValidationFixture(nativeValidate);
    Object.defineProperty(window.noveltea, 'nativeProjectSaveUnit', {
      configurable: true,
      value: nativeSave,
    });
    try {
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );
      await waitFor(() =>
        expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
          expect.objectContaining({ code: diagnostic.code }),
        ),
      );
      const before = useWorkspaceStore.getState().diagnostics;
      const changed: (typeof before)[] = [];
      const unsubscribe = useWorkspaceStore.subscribe((next, previous) => {
        if (next.diagnostics !== previous.diagnostics) changed.push(next.diagnostics);
      });
      try {
        await act(async () => {
          window.dispatchEvent(
            new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'save-all' }),
          );
        });
        await waitFor(() => expect(nativeSave).toHaveBeenCalledTimes(3));
        await waitFor(() =>
          expect(useWorkspaceStore.getState().statusMessage).toContain('1 blocked or unsaved item'),
        );
        expect(
          changed.every((diagnostics) =>
            diagnostics.every(
              (entry) =>
                !entry.message.includes('Cannot save invalid dependent Project record') &&
                !entry.message.includes('Owner has unsaved edits'),
            ),
          ),
        ).toBe(true);
        expect(useWorkspaceStore.getState().diagnostics).toEqual(before);
        expect(
          (useProjectStore.getState().savedDocument as typeof project).rooms.kitchen.label,
        ).toBe('Valid Kitchen');
        expect((useProjectStore.getState().savedDocument as typeof project).rooms.hall.label).toBe(
          'Hall',
        );
      } finally {
        unsubscribe();
      }
    } finally {
      Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
      Reflect.deleteProperty(window.noveltea, 'nativeProjectSaveUnit');
    }
  });

  it('routes Validate through the native revision and does not use legacy Project validation', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      savedDocument: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useCommandStore.getState().enableNativeCommandMode(4);
    const nativeValidate = vi.fn().mockResolvedValue({
      ok: true,
      success: false,
      diagnostics: [
        {
          code: 'native.room.invalid',
          severity: 'error',
          category: 'Native authoring validation',
          path: '/rooms/start',
          message: 'Native Room validation issue',
        },
      ],
    });
    installNativeValidationFixture(nativeValidate);
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'validate' }),
      );
    });
    await waitFor(() =>
      expect(nativeValidate).toHaveBeenCalledWith(
        'opened-project-session',
        4,
        true,
        expect.any(Number),
      ),
    );
    await waitFor(() =>
      expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
        expect.objectContaining({ code: 'native.room.invalid', severity: 'error' }),
      ),
    );
    let release!: (value: {
      diagnostics: Array<{ code: string; severity: 'error'; path: string; message: string }>;
    }) => void;
    nativeValidate.mockImplementationOnce(
      () =>
        new Promise((resolve) => {
          release = resolve;
        }),
    );
    act(() => useCommandStore.setState({ nativeWorkingRevision: 5 }));
    await waitFor(() =>
      expect(nativeValidate).toHaveBeenLastCalledWith(
        'opened-project-session',
        5,
        false,
        expect.any(Number),
      ),
    );
    nativeValidate.mockResolvedValue({ ok: true, success: true, diagnostics: [] });
    act(() => useCommandStore.setState({ nativeWorkingRevision: 6 }));
    await waitFor(() =>
      expect(nativeValidate).toHaveBeenLastCalledWith(
        'opened-project-session',
        6,
        false,
        expect.any(Number),
      ),
    );
    await act(async () =>
      release({
        diagnostics: [{ code: 'stale', severity: 'error', path: '/', message: 'Old revision' }],
      }),
    );
    expect(useWorkspaceStore.getState().diagnostics).toEqual([]);
    nativeValidate.mockRejectedValueOnce(new Error('Native session revoked'));
    act(() => useCommandStore.setState({ nativeWorkingRevision: 7 }));
    await waitFor(() =>
      expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
        expect.objectContaining({
          code: 'editor.native-validation.failed',
          message: 'Native session revoked',
        }),
      ),
    );
    expect(window.noveltea.validateProject).not.toHaveBeenCalled();
    Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
  });

  describe('explicit Validate lifecycle', () => {
    function setupValidation() {
      const project = createAuthoringProject({ id: 'validation-test', name: 'Validation Test' });
      useProjectStore.getState().loadProjectDocument({
        document: project,
        savedDocument: project,
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        projectSessionId: 'opened-project-session',
      });
      useCommandStore.getState().enableNativeCommandMode(4);
      const nativeValidate = vi.fn().mockResolvedValue({ diagnostics: [] });
      installNativeValidationFixture(nativeValidate);
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );
      return nativeValidate;
    }

    function validate() {
      act(() => {
        window.dispatchEvent(
          new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'validate' }),
        );
      });
    }

    function explicitTimeline() {
      return useWorkspaceStore.getState().timeline.find((entry) => entry.source === 'validation');
    }

    it.each(['fields', 'sources'] as const)(
      'records failed %s flushing without starting explicit validation',
      async (failure) => {
        const nativeValidate = setupValidation();
        const fields = vi
          .spyOn(nativeFieldDrafts, 'flushNativeFields')
          .mockResolvedValue(failure !== 'fields');
        const sources = vi
          .spyOn(projectSources, 'flushNativeProjectSources')
          .mockImplementation(async () => {
            if (failure === 'sources') throw new Error('Text staging failed');
          });
        try {
          validate();
          const message =
            failure === 'fields'
              ? 'Validation could not flush pending form edits.'
              : 'Text staging failed';
          await waitFor(() =>
            expect(explicitTimeline()).toMatchObject({
              message: 'Validation failed',
              detail: {
                validationStatus: 'failed',
                diagnostics: expect.arrayContaining([expect.objectContaining({ message })]),
              },
            }),
          );
          expect(useWorkspaceStore.getState().diagnostics).toContainEqual(
            expect.objectContaining({ message }),
          );
          expect(nativeValidate.mock.calls.some((args) => args[2] === true)).toBe(false);
          if (failure === 'fields') expect(sources).not.toHaveBeenCalled();
        } finally {
          fields.mockRestore();
          sources.mockRestore();
          Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
        }
      },
    );

    it('captures the revision only after both flushes have acknowledged', async () => {
      const nativeValidate = setupValidation();
      const fields = vi
        .spyOn(nativeFieldDrafts, 'flushNativeFields')
        .mockImplementation(async () => {
          useCommandStore.setState({ nativeWorkingRevision: 5 });
          return true;
        });
      const sources = vi
        .spyOn(projectSources, 'flushNativeProjectSources')
        .mockImplementation(async () => {
          expect(useCommandStore.getState().nativeWorkingRevision).toBe(5);
          useCommandStore.setState({ nativeWorkingRevision: 6 });
        });
      try {
        validate();
        await waitFor(() =>
          expect(explicitTimeline()).toMatchObject({
            message: 'Validation passed',
            detail: { validationStatus: 'complete' },
          }),
        );
        expect(nativeValidate.mock.calls.filter((args) => args[2] === true)).toEqual([
          ['opened-project-session', 6, true, useProjectStore.getState().projectRevision],
        ]);
      } finally {
        fields.mockRestore();
        sources.mockRestore();
        Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
      }
    });

    it.each(['superseded', 'skipped-stage1', 'failed', 'closed'] as const)(
      'records %s without claiming validation passed',
      async (outcome) => {
        const nativeValidate = setupValidation();
        let release!: (response: {
          validationStatus: 'superseded' | 'skipped-stage1' | 'failed' | 'complete';
          diagnostics: [];
        }) => void;
        nativeValidate.mockImplementation((_session, _revision, explicit) =>
          explicit
            ? new Promise((resolve) => {
                release = resolve;
              })
            : Promise.resolve({ diagnostics: [] }),
        );
        try {
          validate();
          await waitFor(() => expect(release).toBeDefined());
          if (outcome === 'closed') {
            act(() => useProjectStore.getState().clearProject());
          } else {
            await act(async () => release({ validationStatus: outcome, diagnostics: [] }));
          }
          await waitFor(() =>
            expect(explicitTimeline()).toMatchObject({ detail: { validationStatus: outcome } }),
          );
          expect(explicitTimeline()?.message).not.toBe('Validation passed');
          if (outcome === 'closed')
            await act(async () => release({ validationStatus: 'complete', diagnostics: [] }));
        } finally {
          Reflect.deleteProperty(window.noveltea, 'nativeProjectValidate');
        }
      },
    );
  });

  it('keeps the workbench mounted when the bottom panel is toggled', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const mountedWorkbench = screen.getByTestId('workbench');

    await act(async () => useBottomPanelStore.getState().setVisible(false));
    expect(screen.getByTestId('workbench')).toBe(mountedWorkbench);

    await act(async () => useBottomPanelStore.getState().setVisible(true));
    expect(screen.getByTestId('workbench')).toBe(mountedWorkbench);
  });

  it('does not restore project tabs from an unsupported legacy project', async () => {
    useWorkbenchStore.getState().openTab({
      id: 'tab:legacy-room',
      title: 'Bedroom',
      editorType: 'room',
      resource: {
        kind: 'record',
        stableId: 'room:bedroom',
        collection: 'room',
        entityId: 'bedroom',
      },
    });
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: '/home/test/legacy-project',
      projectFilePath: '/home/test/legacy-project/project.yaml',
      diagnostics: [
        {
          severity: 'error',
          path: '/schema',
          message: 'Unsupported project schema.',
          category: 'Project schema',
        },
      ],
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/home/test/legacy-project/project.yaml');

    await waitFor(() =>
      expect(useWorkspaceStore.getState().statusMessage).toBe('Unsupported project schema'),
    );
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
    expect(useProjectStore.getState().document).toBeNull();
    expect(useWorkspaceStore.getState().project).toBeNull();
    expect(useWorkbenchStore.getState().tabsById).toEqual({});
    expect(
      await screen.findByRole('heading', { name: 'Project format is not supported' }),
    ).toBeInTheDocument();
    expect(
      screen.getByText(
        'This project was created with an older or unsupported NovelTea format and cannot be opened by this version of the editor.',
      ),
    ).toBeInTheDocument();
  });

  it('shows malformed Project YAML once, with its source location and Fix it action', async () => {
    const syntaxMessage =
      'Flow sequence in block collection must be sufficiently indented and end with a ] at line 2268, column 5:\nlocalProperties: [ materialApplication: ^';
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: '/mock/invalid-project',
      projectFilePath: '/mock/invalid-project/project.yaml',
      repairCandidateId: 'invalid-project-candidate',
      repairCandidateRecognition: 'strong',
      diagnostics: [
        {
          severity: 'error',
          category: 'Project source syntax',
          path: '/project.yaml',
          sourcePath: 'project.yaml',
          line: 2268,
          column: 5,
          message: syntaxMessage,
        },
        {
          severity: 'error',
          path: '/project.yaml',
          message:
            'Error: Native Project open failed: Invalid Project manifest YAML: Invalid YAML document.\nproject.yaml',
        },
      ],
    });
    vi.mocked(window.noveltea.observeRepairCandidate).mockResolvedValue(null);

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/invalid-project');

    const dialog = await screen.findByRole('dialog');
    expect(
      within(dialog).getByRole('heading', { name: 'Unable to open Project' }),
    ).toBeInTheDocument();
    expect(
      within(dialog).getByText(
        'Flow sequence in block collection must be sufficiently indented and end with a ]',
      ),
    ).toBeInTheDocument();
    expect(within(dialog).getAllByText('project.yaml:2268:5')).toHaveLength(1);
    expect(within(dialog).queryByText(/Native Project open failed/iu)).not.toBeInTheDocument();
    expect(within(dialog).queryByText(/localProperties:/iu)).not.toBeInTheDocument();
    expect(within(dialog).getByRole('button', { name: 'Manual Edit' })).toBeEnabled();
    const fix = within(dialog).getByRole('button', { name: 'Fix' });
    expect(fix).toBeEnabled();
    expect(fix.querySelector('svg.lucide-sparkles')).toBeInTheDocument();
  });

  it('keeps the failed-Open actions outside a scrollable overflow of YAML diagnostics', async () => {
    const diagnostics = Array.from({ length: 180 }, (_, index) => ({
      severity: 'error' as const,
      category: 'Project source syntax',
      path: '/project.yaml',
      sourcePath: 'project.yaml',
      line: 2278 + index,
      column: 11,
      message: `Unexpected scalar token in YAML stream: "room-${index}"`,
    }));
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: '/mock/many-errors',
      projectFilePath: '/mock/many-errors/project.yaml',
      repairCandidateId: 'many-errors-candidate',
      repairCandidateRecognition: 'strong',
      diagnostics,
    });
    vi.mocked(window.noveltea.observeRepairCandidate).mockResolvedValue(null);
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/many-errors');

    const dialog = await screen.findByRole('dialog');
    const scroll = screen.getByTestId('workspace-alert-scroll');
    expect(dialog).toHaveClass('flex', 'max-h-[calc(100dvh-2rem)]', 'overflow-hidden');
    expect(scroll).toHaveClass('min-h-0', 'flex-1', 'overflow-y-auto');
    expect(within(scroll).getByText('project.yaml:2278:11')).toBeInTheDocument();
    expect(within(scroll).getByText('project.yaml:2457:11')).toBeInTheDocument();

    const manual = within(dialog).getByRole('button', { name: 'Manual Edit' });
    const fix = within(dialog).getByRole('button', { name: 'Fix' });
    expect(scroll.contains(manual)).toBe(false);
    expect(scroll.contains(fix)).toBe(false);
    expect(manual).toBeEnabled();
    expect(fix).toBeEnabled();
    fireEvent.click(manual);
    expect(
      screen.queryByRole('heading', { name: 'Unable to open Project' }),
    ).not.toBeInTheDocument();
  });

  it('offers Manual Edit and Fix with a Sparkles icon from failed Open, and routes AI repair to the candidate prompt', async () => {
    const root = '/mock/invalid-project';
    const source = {
      root,
      sourcePath: 'project.yaml' as const,
      text: 'schema: noveltea.project.workspace\nschemaVersion: 1\nbroken: [',
      revision: `sha256:${'a'.repeat(64)}`,
      recognition: 'strong' as const,
    };
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: root,
      projectFilePath: `${root}/project.yaml`,
      repairCandidateId: 'invalid-project-candidate',
      repairCandidateRecognition: 'strong',
      diagnostics: [
        {
          severity: 'error',
          path: '/project.yaml',
          sourcePath: 'project.yaml',
          category: 'Project source syntax',
          line: 3,
          column: 9,
          message: 'Unclosed flow sequence at line 3, column 9:\nbroken: [',
        },
      ],
    });
    vi.mocked(window.noveltea.observeRepairCandidate).mockResolvedValue(null);
    Object.assign(window.noveltea, { readRepairCandidate: vi.fn().mockResolvedValue(source) });
    vi.mocked(window.noveltea.probeRepairHarnesses).mockResolvedValue(['codex']);
    vi.mocked(window.noveltea.repairModelCatalog).mockResolvedValue({
      harness: 'codex',
      status: 'available',
      models: ['gpt-6-luna'],
    });
    useRepairToolCatalogStore.setState({
      probed: true,
      harnesses: ['codex'],
      catalogs: { codex: { harness: 'codex', status: 'available', models: ['gpt-6-luna'] } },
    });

    render(
      <>
        <WorkspacePage />
        <RepairPromptDialog />
      </>,
    );
    dispatchOpenProject(root);

    const openDialog = await screen.findByRole('dialog');
    expect(within(openDialog).getByRole('button', { name: 'Manual Edit' })).toBeEnabled();
    expect(within(openDialog).getByRole('button', { name: 'Fix' })).toBeEnabled();
    expect(within(openDialog).queryByRole('button', { name: 'Fix it' })).not.toBeInTheDocument();
    expect(within(openDialog).queryByRole('button', { name: 'OK' })).not.toBeInTheDocument();

    fireEvent.click(within(openDialog).getByRole('button', { name: 'Fix' }));
    expect(await screen.findByRole('heading', { name: 'Repair' })).toBeInTheDocument();
    expect(
      screen.queryByRole('heading', { name: 'Unable to open Project' }),
    ).not.toBeInTheDocument();
    expect(
      (screen.getByRole('textbox', { name: 'Prompt' }) as HTMLTextAreaElement).value,
    ).toContain('Saved source: project.yaml');
    expect(screen.getByRole('button', { name: 'Copy prompt' })).toBeEnabled();
    expect(screen.getByRole('button', { name: 'Run' })).toBeEnabled();
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      kind: 'candidate',
      id: 'invalid-project-candidate',
      candidateRevision: source.revision,
      formatRisk: 'current',
    });
    expect(window.noveltea.readRepairCandidate).toHaveBeenCalledWith('invalid-project-candidate');
    expect(
      useCandidateRepairStore.getState().entries['invalid-project-candidate']?.aiRepairRequested,
    ).toBe(true);

    // The agent edits the physical candidate while the terminal runs.
    // Readiness prompts for explicit admission; it must not open automatically.
    act(() => useRepairPromptStore.getState().close());
    vi.mocked(window.noveltea.readRepairCandidate).mockResolvedValue({
      ...source,
      text: 'schema: noveltea.project.workspace\nschemaVersion: 1\n',
      revision: `sha256:${'b'.repeat(64)}`,
    });
    act(() =>
      useCandidateRepairStore.getState().applyStatus({
        id: 'invalid-project-candidate',
        generation: 5,
        ready: true,
        revision: `sha256:${'c'.repeat(64)}`,
        diagnostics: [],
      }),
    );
    const readyDialog = await screen.findByRole('dialog');
    expect(within(readyDialog).getByText('Project ready to open')).toBeInTheDocument();
    expect(window.noveltea.openProject).toHaveBeenCalledTimes(1);
    fireEvent.click(within(readyDialog).getByRole('button', { name: 'Open Project' }));
    await waitFor(() =>
      expect(window.noveltea.openProject).toHaveBeenCalledWith({
        repairCandidateId: 'invalid-project-candidate',
        readyRevision: `sha256:${'c'.repeat(64)}`,
      }),
    );
  });

  it('routes a validated candidate auto-open through the revision-bound native admission path', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, {
          detail: {
            command: 'open-project',
            projectPath: '/mock/repaired-project',
            repairCandidateId: 'repaired-candidate',
            readyRevision: 'sha256:verified-source-tree',
          },
        }),
      );
    });
    await waitFor(() =>
      expect(window.noveltea.openProject).toHaveBeenCalledWith({
        repairCandidateId: 'repaired-candidate',
        readyRevision: 'sha256:verified-source-tree',
      }),
    );
    expect(window.noveltea.openProject).not.toHaveBeenCalledWith('/mock/repaired-project');
  });

  it.each(['keyboard', 'toolbar'] as const)(
    'saves and automatically opens a repaired candidate using %s Save, removing its temporary UI',
    async (saveMode) => {
      const root = '/home/test/Documents/NovelTea/my-story';
      const id = 'repair-to-admit';
      const source = {
        root,
        sourcePath: 'project.yaml' as const,
        recognition: 'strong' as const,
        revision: `sha256:${'a'.repeat(64)}`,
        text: 'schema: noveltea.project.workspace\\nbroken: [\\n',
      };
      const repaired = 'schema: noveltea.project.workspace\\nbroken: []\\n';
      const saved = { ...source, text: repaired, revision: `sha256:${'b'.repeat(64)}` };
      const token = `sha256:${'c'.repeat(64)}`;
      useCandidateRepairStore.setState({
        entries: {
          [id]: {
            id,
            root,
            recognition: 'strong',
            diagnostics: [{ severity: 'error', path: '/project.yaml', message: 'Bad YAML' }],
            source,
            buffer: repaired,
          },
          unrelated: {
            id: 'unrelated',
            root: '/other/recovery',
            recognition: 'strong',
            diagnostics: [{ severity: 'error', path: '/project.yaml', message: 'Still broken' }],
          },
        },
      });
      vi.stubGlobal('noveltea', {
        ...window.noveltea,
        saveRepairCandidate: vi.fn().mockResolvedValue(saved),
        observeRepairCandidate: vi.fn().mockResolvedValue({
          id,
          generation: 2,
          ready: true,
          revision: token,
          diagnostics: [],
        }),
        readRepairCandidate: vi.fn().mockResolvedValue(saved),
      });

      // Force the normal no-project startup restoration branch, independent
      // of shell snapshots left by other tests in the same suite.
      const priorShell = useLocalEditorSessionStore.getState().shellSession;
      useLocalEditorSessionStore.getState().saveShellWorkbench(null, useWorkbenchStore.getState());
      const restoreShell = vi.spyOn(useWorkbenchStore.getState(), 'restoreShellWorkbench');
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );
      // Startup restores the no-project shell after an async import check.
      // Insert the repair tab only after that restoration has completed.
      await waitFor(() => expect(restoreShell).toHaveBeenCalled());
      restoreShell.mockRestore();
      act(() => {
        useWorkbenchStore
          .getState()
          .openTab(buildCandidateRepairTab('unrelated', '/other/recovery'));
        useWorkbenchStore.getState().openTab(buildCandidateRepairTab(id, root));
      });
      if (saveMode === 'keyboard') {
        fireEvent.keyDown(window, { key: 's', ctrlKey: true });
      } else {
        await act(async () => {
          window.dispatchEvent(
            new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'save' }),
          );
        });
      }
      await waitFor(() => expect(window.noveltea.saveRepairCandidate).toHaveBeenCalled());
      expect(window.noveltea.observeRepairCandidate).toHaveBeenCalledWith(id);
      await waitFor(() =>
        expect(window.noveltea.openProject).toHaveBeenCalledWith({
          repairCandidateId: id,
          readyRevision: token,
        }),
      );
      expect(window.noveltea.saveRepairCandidate).toHaveBeenCalledWith(
        id,
        source.revision,
        repaired,
      );
      await waitFor(() => expect(useCandidateRepairStore.getState().entries[id]).toBeUndefined());
      await waitFor(() =>
        expect(useWorkspaceStore.getState().statusMessage).toBe('Project loaded'),
      );
      expect(useCandidateRepairStore.getState().entries.unrelated).toBeDefined();
      expect(Object.values(useWorkbenchStore.getState().tabsById)).not.toContainEqual(
        expect.objectContaining({ resource: expect.objectContaining({ sourceId: id }) }),
      );
      expect(useWorkspaceStore.getState().diagnostics).toEqual([]);
      expect(useWorkbenchStore.getState().recentlyClosedTabs).not.toContainEqual(
        expect.objectContaining({
          tab: expect.objectContaining({ resource: expect.objectContaining({ sourceId: id }) }),
        }),
      );
      vi.unstubAllGlobals();
      useLocalEditorSessionStore.setState({ shellSession: priorShell });
    },
  );

  it('opens the raw manifest editor when Manual Edit is selected', async () => {
    const root = '/mock/manual-project';
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: root,
      projectFilePath: `${root}/project.yaml`,
      repairCandidateId: 'manual-candidate',
      repairCandidateRecognition: 'strong',
      diagnostics: [
        {
          severity: 'error',
          path: '/project.yaml',
          sourcePath: 'project.yaml',
          line: 5,
          column: 4,
          message: 'Malformed manifest',
        },
      ],
    });
    vi.mocked(window.noveltea.observeRepairCandidate).mockResolvedValue(null);
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject(root);
    const dialog = await screen.findByRole('dialog');
    fireEvent.click(within(dialog).getByRole('button', { name: 'Manual Edit' }));
    expect(
      screen.queryByRole('heading', { name: 'Unable to open Project' }),
    ).not.toBeInTheDocument();
    expect(Object.values(useWorkbenchStore.getState().tabsById)).toEqual(
      expect.arrayContaining([expect.objectContaining({ editorType: 'candidate-repair' })]),
    );
    expect(useRepairPromptStore.getState().visible).toBe(false);
  });

  it('retains additional distinct candidate errors without repeating the primary error', async () => {
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: '/mock/invalid-project',
      projectFilePath: '/mock/invalid-project/project.yaml',
      repairCandidateId: 'invalid-project-candidate',
      repairCandidateRecognition: 'strong',
      diagnostics: [
        {
          severity: 'error',
          category: 'Project source syntax',
          path: '/project.yaml',
          sourcePath: 'project.yaml',
          line: 15,
          column: 3,
          message: 'Unclosed YAML flow sequence at line 15, column 3:\nbroken: [',
        },
        {
          severity: 'error',
          path: '/other',
          message: 'An independent Project problem needs attention.',
        },
      ],
    });
    vi.mocked(window.noveltea.observeRepairCandidate).mockResolvedValue(null);

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/invalid-project');

    const dialog = await screen.findByRole('dialog');
    expect(within(dialog).getAllByText('Unclosed YAML flow sequence')).toHaveLength(1);
    expect(within(dialog).getByText('project.yaml:15:3')).toBeInTheDocument();
    expect(
      within(dialog).getByText('An independent Project problem needs attention.'),
    ).toBeInTheDocument();
  });

  it('reports native recovery failures without falsely labeling the Project format unsupported', async () => {
    vi.mocked(window.noveltea.openProject).mockResolvedValue({
      ok: true,
      success: false,
      projectPath: '/mock/recovery-project',
      projectFilePath: '/mock/recovery-project/project.yaml',
      diagnostics: [
        {
          severity: 'error',
          path: '/',
          message: 'Native Project replay conflict: cannot replay unsaved Room metadata.',
          category: 'Native recovery',
        },
      ],
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/mock/recovery-project/project.yaml');
    expect(
      await screen.findByRole('heading', { name: 'Unable to open Project' }),
    ).toBeInTheDocument();
    expect(
      screen.getAllByText(
        'Native Project replay conflict: cannot replay unsaved Room metadata.',
      )[0],
    ).toBeInTheDocument();
  });

  it('keeps a missing recent Project available for explicit retry or removal', async () => {
    useRecentProjectsStore.setState({
      recentProjects: [
        {
          projectPath: '/home/test/missing-project',
          label: 'Missing Project',
          openedAt: 1,
        },
      ],
    });
    vi.mocked(window.noveltea.openProject).mockRejectedValueOnce(
      new Error(
        "ENOENT: no such file or directory, open '/home/test/missing-project/project.yaml'",
      ),
    );

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/home/test/missing-project');

    expect(
      await screen.findByRole('heading', { name: 'Unable to open project' }),
    ).toBeInTheDocument();
    expect(
      screen.getByText(/The Project could not be opened\. It remains in Recent Projects\./),
    ).toBeInTheDocument();
    expect(useRecentProjectsStore.getState().recentProjects).toEqual([
      expect.objectContaining({ projectPath: '/home/test/missing-project' }),
    ]);
  });

  it('keeps a recent Project when rendering restored recovery fails unexpectedly', async () => {
    useRecentProjectsStore.setState({
      recentProjects: [
        { projectPath: '/home/test/valid-project', label: 'Valid Project', openedAt: 1 },
      ],
    });
    vi.mocked(window.noveltea.openProject).mockRejectedValueOnce(
      new Error(
        'Object key already exists for add operation: /rooms/example/data/description/markup',
      ),
    );
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchOpenProject('/home/test/valid-project');
    expect(
      await screen.findByRole('heading', { name: 'Unable to open project' }),
    ).toBeInTheDocument();
    expect(screen.getByRole('dialog')).toHaveTextContent(
      /Object key already exists for add operation:/,
    );
    expect(useRecentProjectsStore.getState().recentProjects).toEqual([
      expect.objectContaining({ projectPath: '/home/test/valid-project' }),
    ]);
  });

  it('handles an editor shortcut forwarded from a focused preview iframe', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const shortcutHandler = vi.mocked(window.noveltea.onEditorShortcut).mock.calls.at(-1)?.[0];

    act(() => shortcutHandler?.('file.new'));

    expect(await screen.findByRole('dialog')).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'Create NovelTea Project' })).toBeInTheDocument();
  });

  it('does not save project content when a preview forwards Ctrl+S without a savable active tab', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const shortcutHandler = vi.mocked(window.noveltea.onEditorShortcut).mock.calls.at(-1)?.[0];

    act(() => shortcutHandler?.('file.save'));

    await waitFor(() => expect(useWorkspaceStore.getState().statusMessage).toBe('Nothing to save'));
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
  });

  it('cancels a scheduled recovery debounce before an immediate content save', async () => {
    vi.useFakeTimers();
    try {
      const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
      const native = admitNativeRendererCommandFixture(project, 'opened-project-session');
      useWorkspaceStore.setState({
        project,
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
      });
      const settingsTab = buildProjectSettingsTab();
      useWorkbenchStore.getState().openTab(settingsTab);
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );

      await act(async () => {
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.replaceAtPath',
          label: 'Rename project',
          payload: { path: '/project/name', value: 'Saved immediately' },
          originSaveUnitId: 'project:settings',
          persistencePolicy: 'manual-save',
        });
      });
      const shortcutHandler = vi.mocked(window.noveltea.onEditorShortcut).mock.calls.at(-1)?.[0];
      act(() => shortcutHandler?.('file.save'));
      await act(async () => {
        await vi.advanceTimersByTimeAsync(0);
      });

      expect(native.save).toHaveBeenCalledOnce();
      expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
      expect(window.noveltea.saveProjectEditorMetadata).not.toHaveBeenCalled();

      await act(async () => {
        await vi.advanceTimersByTimeAsync(500);
      });
      expect(window.noveltea.saveProjectEditorMetadata).not.toHaveBeenCalled();
    } finally {
      vi.useRealTimers();
    }
  });

  it('applies an active serializable draft before saving the project snapshot', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    const native = admitNativeRendererCommandFixture(project, 'opened-project-session');
    useWorkspaceStore.setState({
      project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    const settingsTab = buildProjectSettingsTab();
    useWorkbenchStore.getState().openTab(settingsTab);
    const apply = vi.fn(async () => {
      const result = await useCommandStore.getState().executeCommandAsync({
        type: 'project.replaceAtPath',
        label: 'Apply settings draft',
        payload: { path: '/project/name', value: 'Saved Draft Title' },
        originSaveUnitId: 'project:settings',
        persistencePolicy: 'manual-save',
      });
      return result.ok;
    });
    useDraftDirtyStore.getState().setDraftDirty('tab:settings:draft', {
      tabId: settingsTab.id,
      dirty: true,
      schema: 'noveltea.editor.draft.test',
      payload: { name: 'Saved Draft Title' },
      apply,
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const shortcutHandler = vi.mocked(window.noveltea.onEditorShortcut).mock.calls.at(-1)?.[0];
    act(() => shortcutHandler?.('file.save'));

    await waitFor(() => expect(native.save).toHaveBeenCalledOnce());
    expect(apply).toHaveBeenCalledOnce();
    expect(native.save).toHaveBeenCalledWith('opened-project-session', 1, 'project:settings', {
      comments: 'keep',
      saveMode: 'explicit-single-file',
    });
    expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
    expect(useDraftDirtyStore.getState().entriesByKey).not.toHaveProperty('tab:settings:draft');
  });

  it('checks editor-wide ComfyUI connection even when no project is loaded', async () => {
    usePreferencesStore.getState().setComfyUiConfig({ enabled: true });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );

    await waitFor(() =>
      expect(window.noveltea.checkComfyUiConnection).toHaveBeenCalledWith(
        expect.objectContaining({
          enabled: true,
          serverUrl: 'http://127.0.0.1:8000',
        }),
      ),
    );
    await waitFor(() =>
      expect(useComfyUiStore.getState().status).toMatchObject({
        state: 'ready',
        message: 'ComfyUI ready',
      }),
    );
  });

  it('opens a modal instead of creating an unsaved project immediately', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );

    dispatchNewProject();

    expect(await screen.findByRole('dialog')).toBeInTheDocument();
    expect(screen.getByRole('heading', { name: 'Create NovelTea Project' })).toBeInTheDocument();
    expect(screen.getByLabelText('Project name')).toHaveValue('New Project');
    await waitFor(() =>
      expect(screen.getByLabelText('Project directory')).toHaveValue(
        '/home/test/Documents/NovelTea/new-project',
      ),
    );
    expect(useProjectStore.getState().document).toBeNull();
    expect(window.noveltea.createProject).not.toHaveBeenCalled();
  });

  it('does not reset editor-wide ComfyUI status when closing a project', async () => {
    useProjectStore.getState().loadProjectDocument({
      document: createAuthoringProject({ id: 'my-story', name: 'My Story' }),
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project: createAuthoringProject({ id: 'my-story', name: 'My Story' }),
    });
    useComfyUiStore.setState((state) => ({
      config: { ...state.config, enabled: true },
      status: {
        state: 'ready',
        serverUrl: 'http://127.0.0.1:8000',
        checkedAt: 'now',
        message: 'ComfyUI ready',
        queueRemaining: 0,
      },
    }));

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });

    await waitFor(() => expect(useProjectStore.getState().document).toBeNull());
    expect(window.noveltea.closeActiveProject).toHaveBeenCalledOnce();
    expect(useComfyUiStore.getState().status).toMatchObject({
      state: 'ready',
      message: 'ComfyUI ready',
    });
  });

  it('cancels running ComfyUI work before revoking the Project session on close', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() =>
      useComfyUiQueueStore.getState().updateProgress({
        promptId: 'running-job',
        workflowId: 'workflow',
        state: 'running',
        queueRemaining: 0,
        currentNode: null,
        progressValue: null,
        progressMax: null,
        message: 'Running',
        projectFilePath: '/mock/project/project.yaml',
      }),
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });

    await waitFor(() => expect(window.noveltea.closeActiveProject).toHaveBeenCalledOnce());
    expect(window.noveltea.cancelComfyUiJob).toHaveBeenCalledWith(
      'opened-project-session',
      expect.any(Object),
    );
    expect(vi.mocked(window.noveltea.cancelComfyUiJob).mock.invocationCallOrder[0]).toBeLessThan(
      vi.mocked(window.noveltea.closeActiveProject).mock.invocationCallOrder[0]!,
    );
  });

  it('cancels running ComfyUI work after successful candidate admission on switch', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() =>
      useComfyUiQueueStore.getState().updateProgress({
        promptId: 'running-job',
        workflowId: 'workflow',
        state: 'running',
        queueRemaining: 0,
        currentNode: null,
        progressValue: null,
        progressMax: null,
        message: 'Running',
        projectFilePath: '/mock/project/project.yaml',
      }),
    );
    dispatchOpenProject('/mock/next-project');

    await waitFor(() =>
      expect(window.noveltea.openProject).toHaveBeenCalledWith('/mock/next-project'),
    );
    expect(window.noveltea.cancelComfyUiJob).toHaveBeenCalledWith(
      'opened-project-session',
      expect.any(Object),
    );
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
    expect(vi.mocked(window.noveltea.cancelComfyUiJob).mock.invocationCallOrder[0]).toBeGreaterThan(
      vi.mocked(window.noveltea.openProject).mock.invocationCallOrder[0]!,
    );
  });

  it('persists dirty recovery metadata on close without saving dirty content', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    admitNativeRendererCommandFixture(project, 'opened-project-session');
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    await useCommandStore.getState().executeCommandAsync({
      type: 'project.applyPatch',
      label: 'Rename project',
      payload: [{ op: 'replace', path: '/project/name', value: 'Dirty Name' }],
      originSaveUnitId: 'project:settings',
      persistencePolicy: 'manual-save',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });

    await waitFor(() => expect(useProjectStore.getState().document).toBeNull());
    expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledWith(
      'opened-project-session',
      expect.objectContaining({
        recovery: expect.objectContaining({
          saveUnitsById: expect.objectContaining({
            'project:settings': expect.objectContaining({
              patches: expect.arrayContaining([
                { op: 'replace', path: '/project/name', value: 'Dirty Name' },
              ]),
            }),
          }),
        }),
      }),
      {},
    );
  });

  it('refreshes the recent project label from the current name when closing', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'Old Name' });
    admitNativeRendererCommandFixture(project, 'opened-project-session');
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    useRecentProjectsStore.setState({
      recentProjects: [
        {
          projectPath: '/mock/project',
          projectFilePath: '/mock/project/project.yaml',
          label: 'Old Name',
          openedAt: 1,
        },
      ],
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    await act(async () => {
      await useCommandStore.getState().executeCommandAsync({
        type: 'project.applyPatch',
        label: 'Rename project',
        payload: [{ op: 'replace', path: '/project/name', value: 'New Name' }],
        originSaveUnitId: 'project:settings',
        persistencePolicy: 'manual-save',
      });
    });
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });

    await waitFor(() => expect(useProjectStore.getState().document).toBeNull());
    expect(useRecentProjectsStore.getState().recentProjects).toEqual([
      expect.objectContaining({
        projectPath: '/mock/project',
        label: 'New Name',
      }),
    ]);
  });

  it('blocks project close when recovery metadata cannot be flushed', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    vi.mocked(window.noveltea.saveProjectEditorMetadata).mockResolvedValue({
      ok: false,
      success: false,
      diagnostics: [
        {
          severity: 'error',
          category: 'Project recovery',
          path: '/editor',
          message: 'External project content changed.',
        },
      ],
      error: 'External project content changed.',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => {
      window.dispatchEvent(
        new CustomEvent(WORKSPACE_TOOLBAR_COMMAND_EVENT, { detail: 'close-project' }),
      );
    });

    await waitFor(() => expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalled());
    expect(useProjectStore.getState().document).not.toBeNull();
    expect(window.noveltea.closeActiveProject).not.toHaveBeenCalled();
    expect(window.noveltea.stopProjectWorkspaceWatcher).not.toHaveBeenCalled();
    expect(useWorkspaceStore.getState().statusMessage).toBe('External project content changed.');
    expect(useBottomPanelStore.getState()).toMatchObject({
      visible: true,
      activePanelId: 'problems',
    });
  });

  it('does not complete window exit when recovery metadata flush fails', async () => {
    const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      projectSessionId: 'opened-project-session',
    });
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project,
    });
    let beforeClose: ((request: { terminalRiskCount: number }) => void) | null = null;
    vi.mocked(window.noveltea.onAppWindowBeforeClose).mockImplementation((callback) => {
      beforeClose = callback;
      return () => undefined;
    });
    vi.mocked(window.noveltea.saveProjectEditorMetadata).mockResolvedValue({
      ok: false,
      success: false,
      diagnostics: [],
      error: 'Metadata conflict.',
    });

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => beforeClose?.({ terminalRiskCount: 0 }));

    await waitFor(() => expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalled());
    expect(window.noveltea.completeAppWindowExit).not.toHaveBeenCalled();
    expect(useProjectStore.getState().document).not.toBeNull();
  });

  it('uses one aggregated confirmation before completing exit with risky terminal sessions', async () => {
    let beforeClose: ((request: { terminalRiskCount: number }) => void) | null = null;
    vi.mocked(window.noveltea.onAppWindowBeforeClose).mockImplementation((callback) => {
      beforeClose = callback;
      return () => undefined;
    });
    const confirm = vi
      .spyOn(window, 'confirm')
      .mockReturnValueOnce(false)
      .mockReturnValueOnce(true);

    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    act(() => beforeClose?.({ terminalRiskCount: 2 }));
    expect(confirm).toHaveBeenCalledTimes(1);
    expect(window.noveltea.completeAppWindowExit).not.toHaveBeenCalled();

    act(() => beforeClose?.({ terminalRiskCount: 2 }));
    await waitFor(() => expect(window.noveltea.completeAppWindowExit).toHaveBeenCalledOnce());
    expect(confirm).toHaveBeenCalledTimes(2);
    expect(confirm).toHaveBeenLastCalledWith(
      '2 terminals may have running commands. Exit NovelTea and terminate them?',
    );
    confirm.mockRestore();
  });

  it('debounces automatic recovery metadata writes after content becomes dirty', async () => {
    vi.useFakeTimers();
    try {
      const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
      admitNativeRendererCommandFixture(project, 'opened-project-session');
      useWorkspaceStore.setState({
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        project,
      });
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );

      await act(async () => {
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.applyPatch',
          label: 'Rename project',
          payload: [{ op: 'replace', path: '/project/name', value: 'Changed' }],
          originSaveUnitId: 'project:settings',
          persistencePolicy: 'manual-save',
        });
      });
      await act(async () => {
        vi.advanceTimersByTime(499);
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).not.toHaveBeenCalled();

      await act(async () => {
        vi.advanceTimersByTime(1);
        await Promise.resolve();
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledTimes(1);
      const afterMetadataFlush = useProjectStore.getState();
      expect(isAuthoringProject(afterMetadataFlush.document)).toBe(true);
      expect(isAuthoringProject(afterMetadataFlush.savedDocument)).toBe(true);
      if (
        isAuthoringProject(afterMetadataFlush.document) &&
        isAuthoringProject(afterMetadataFlush.savedDocument)
      ) {
        expect(afterMetadataFlush.document.project.name).toBe('Changed');
        expect(afterMetadataFlush.savedDocument.project.name).toBe('My Story');
      }
      expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledWith(
        'opened-project-session',
        expect.objectContaining({
          recovery: expect.objectContaining({
            saveUnitsById: expect.objectContaining({
              'project:settings': expect.objectContaining({
                affectedPaths: ['/project/name'],
              }),
            }),
          }),
        }),
        {},
      );
      await act(async () => {
        vi.advanceTimersByTime(500);
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledTimes(1);
    } finally {
      vi.useRealTimers();
    }
  });

  it('extends the recovery debounce when a draft changes after a content edit', async () => {
    vi.useFakeTimers();
    try {
      const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
      admitNativeRendererCommandFixture(project, 'opened-project-session');
      useWorkspaceStore.setState({
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        project,
      });
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );

      await act(async () => {
        await useCommandStore.getState().executeCommandAsync({
          type: 'project.applyPatch',
          label: 'Rename project',
          payload: [{ op: 'replace', path: '/project/name', value: 'Changed' }],
          originSaveUnitId: 'project:settings',
          persistencePolicy: 'manual-save',
        });
      });
      expect(window.noveltea.saveProjectEditorMetadata).not.toHaveBeenCalled();
      await act(async () => {
        vi.advanceTimersByTime(250);
        useDraftDirtyStore.getState().setDraftDirty('test-draft', {
          tabId: 'room:test',
          dirty: true,
          label: 'Unsaved draft',
          payload: 'Draft changed',
        });
        await Promise.resolve();
      });
      await act(async () => {
        vi.advanceTimersByTime(249);
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).not.toHaveBeenCalled();
      await act(async () => {
        vi.advanceTimersByTime(251);
        await Promise.resolve();
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledTimes(1);
    } finally {
      vi.useRealTimers();
    }
  });

  it('shows status-bar dirty only for manual Save work, not Project Settings autosave', () => {
    const saved = createAuthoringProject({ id: 'status-autosave', name: 'Initial' });
    admitNativeRendererCommandFixture(saved, 'opened-project-session');
    useWorkspaceStore.setState({
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
      project: saved,
    });
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    const status = () => screen.getByText(/^\d+ records(?: • dirty)?(?: • saving)?$/);
    expect(status()).not.toHaveTextContent('dirty');

    const working = structuredClone(saved);
    working.project.name = 'New title';
    act(() => {
      useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 1);
    });
    expect(status()).not.toHaveTextContent('dirty');

    working.rooms.hall = { id: 'hall', label: 'Hall', data: defaultRoomData('Hall') };
    act(() => {
      useProjectStore.getState().replaceDocumentFromCommand(toJsonValue(working), 2);
    });
    expect(status()).toHaveTextContent('dirty');
  });

  it('persists an editor-only Preview locale without a native patch or dirty content Save', async () => {
    vi.useFakeTimers();
    try {
      const project = createAuthoringProject({ id: 'my-story', name: 'My Story' });
      admitNativeRendererCommandFixture(project, 'opened-project-session');
      useWorkspaceStore.setState({
        projectPath: '/mock/project',
        projectFilePath: '/mock/project/project.yaml',
        project,
      });
      render(
        <EditorHotkeysProvider>
          <WorkspacePage />
        </EditorHotkeysProvider>,
      );

      await act(async () => {
        useProjectStore.getState().markEditorMetadataPersisted({
          ...emptyEditorProjectState(),
          previewLocale: 'fr',
        });
      });
      expect(useProjectStore.getState().document).toMatchObject({
        editor: { previewLocale: 'fr' },
      });
      expect(window.noveltea.nativeProjectPatch).not.toHaveBeenCalled();
      expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
      // Metadata-only saves are allowed to settle during React's async act;
      // their timing is not a content-Save boundary.
      await act(async () => {
        vi.advanceTimersByTime(500);
        await Promise.resolve();
        await Promise.resolve();
      });
      expect(window.noveltea.saveProjectEditorMetadata).toHaveBeenCalledWith(
        'opened-project-session',
        expect.objectContaining({ previewLocale: 'fr' }),
        {},
      );
      expect(window.noveltea.saveProjectContent).not.toHaveBeenCalled();
      expect(useCommandStore.getState().history.entries).toHaveLength(0);
    } finally {
      vi.useRealTimers();
    }
  });

  it('updates the proposed directory from the project name until manually edited', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchNewProject();
    const name = await screen.findByLabelText('Project name');
    const directory = screen.getByLabelText('Project directory');

    fireEvent.change(name, { target: { value: 'My Story' } });
    await waitFor(() => expect(directory).toHaveValue('/home/test/Documents/NovelTea/my-story'));

    fireEvent.change(directory, { target: { value: '/tmp/custom-project' } });
    fireEvent.change(name, { target: { value: 'Other Story' } });
    expect(directory).toHaveValue('/tmp/custom-project');
  });

  it('uses the selected directory as the parent of a new project folder', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchNewProject();

    fireEvent.change(await screen.findByLabelText('Project name'), {
      target: { value: 'My Story' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Browse…' }));

    await waitFor(() =>
      expect(screen.getByLabelText('Project directory')).toHaveValue(
        '/home/test/Documents/NovelTea/custom-project/my-story',
      ),
    );
  });

  it('creates and loads a saved project', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchNewProject();

    fireEvent.change(await screen.findByLabelText('Project name'), {
      target: { value: 'My Story' },
    });
    fireEvent.click(screen.getByRole('button', { name: 'Create Project' }));

    await waitFor(() =>
      expect(window.noveltea.createProject).toHaveBeenCalledWith({
        projectName: 'My Story',
        projectDirectory: '/home/test/Documents/NovelTea/my-story',
      }),
    );
    await waitFor(() =>
      expect(useProjectStore.getState().projectFilePath).toBe(
        '/home/test/Documents/NovelTea/my-story/project.yaml',
      ),
    );
    expect(useProjectStore.getState().projectSessionId).toBe('opened-project-session');
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('allows custom project directories containing spaces', async () => {
    render(
      <EditorHotkeysProvider>
        <WorkspacePage />
      </EditorHotkeysProvider>,
    );
    dispatchNewProject();

    fireEvent.change(await screen.findByLabelText('Project directory'), {
      target: { value: '/tmp/my project' },
    });

    expect(screen.getByRole('button', { name: 'Create Project' })).toBeEnabled();
  });
});
