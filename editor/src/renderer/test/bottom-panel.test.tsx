import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen } from '@testing-library/react';
import { BottomPanel } from '@/workbench/BottomPanel';
import { useBottomPanelStore } from '@/workbench/bottom-panel-store';
import {
  buildCharacterDetailTabForRecord,
  buildFullGamePreviewTab,
  buildRoomDetailTabForRecord,
} from '@/workbench/editor-registry';
import { consumeWorkbenchRevealTarget } from '@/workbench/workbench-navigation';
import { useWorkbenchStore } from '@/workbench/workbench-store';
import { useToolingActivityStore } from '@/workbench/tooling-activity-store';
import { useProjectStore } from '@/project/project-store';
import { beginExplicitNativeValidation } from '@/project/native-project-diagnostics';
import type { JsonValue } from '@/project/json-value';
import { useProjectSourceStore } from '@/project/project-source-store';
import { useCandidateRepairStore } from '@/project/candidate-repair-store';
import { useRepairPromptStore } from '@/project/repair-prompt-store';
import { repairDiagnosticKey } from '@/project/repair-prompt';
import { useWorkspaceStore } from '@/stores/workspace-store';
import { DEFAULT_PROBLEMS_SEVERITY_FILTERS, usePreferencesStore } from '@/stores/preferences-store';
import { WORKSPACE_TOOLBAR_COMMAND_EVENT } from '@/workspace/workspace-toolbar-events';
import { usePreviewManagerStore } from '@/preview/preview-manager-store';
import { useEntityUsagesStore } from '@/project/entity-usages-store';
import { emptyPackageExportResult, usePackageExportStore } from '@/export/package-export-store';
import { editorI18n } from '@/i18n';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultCharacterData } from '../../shared/project-schema/authoring-characters';
import {
  defaultInteractableData,
  defaultInteractableInstanceData,
} from '../../shared/project-schema/authoring-interactables';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';

beforeEach(() => {
  const project = createAuthoringProject();
  project.characters.dfs = { id: 'dfs', label: 'DFS', data: defaultCharacterData('DFS') };
  useProjectStore.getState().clearProject();
  useProjectStore.getState().loadProjectDocument({
    document: project,
    projectPath: '/mock/project',
    projectFilePath: '/mock/project/game.json',
  });
  useWorkspaceStore.getState().setDiagnostics([]);
  useCandidateRepairStore.setState({ entries: {} });
  useRepairPromptStore.setState({ draft: null, visible: false });
  useWorkspaceStore.getState().clearRuntimeEvents();
  useWorkspaceStore.getState().clearRuntimeTrace();
  useWorkspaceStore.getState().setRuntimeConsoleClearHandler(null);
  useWorkspaceStore.getState().setRuntimeTraceClearHandler(null);
  useWorkspaceStore.getState().setLastPlaybackReport(null);
  useWorkspaceStore.getState().setLastExportResult(null);
  useEntityUsagesStore.getState().clearUsages();
  usePackageExportStore.getState().clear();
  usePreviewManagerStore.getState().resetPreviewManager();
  usePreferencesStore.setState({
    developerMode: false,
    problemsSeverityFilters: { ...DEFAULT_PROBLEMS_SEVERITY_FILTERS },
  });
  useBottomPanelStore.getState().hydrate({ visible: true, activePanelId: 'problems' });
  useWorkbenchStore.getState().resetWorkbench();
  useToolingActivityStore.getState().clear();
});

describe('BottomPanel', () => {
  it('keeps the Problems toolbar and explicit checking visible even without matching findings', () => {
    render(<BottomPanel />);
    expect(screen.getByRole('button', { name: 'Errors' })).toBeInTheDocument();
    expect(screen.queryByText('Checking…')).not.toBeInTheDocument();
    let finish!: () => void;
    act(() => {
      finish = beginExplicitNativeValidation();
    });
    try {
      expect(screen.getByText('Checking…')).toBeInTheDocument();
      act(() =>
        useWorkspaceStore
          .getState()
          .setDiagnostics([{ severity: 'info', message: 'Hidden information', path: '/' }]),
      );
      expect(screen.getByText('No validation diagnostics match the filters.')).toBeInTheDocument();
      expect(screen.getByText('Checking…')).toBeInTheDocument();
      expect(screen.getByRole('button', { name: 'Problems' })).toBeInTheDocument();
    } finally {
      act(() => finish());
    }
    expect(screen.queryByText('Checking…')).not.toBeInTheDocument();
  });
  it('shows only globally available panels without a Project and falls back deterministically', () => {
    useProjectStore.getState().clearProject();
    useBottomPanelStore.getState().hydrate({ visible: true, activePanelId: 'problems' });

    render(<BottomPanel />);

    expect(screen.getByRole('button', { name: 'Activity' })).toHaveClass(
      'bg-accent',
      'text-accent-foreground',
    );
    expect(screen.getByText('No activity entries yet.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /Problems/ })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Console' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Trace' })).not.toBeInTheDocument();
    expect(useBottomPanelStore.getState().serialize()).toEqual({
      visible: true,
      activePanelId: 'problems',
      sizePercent: 30,
    });
  });

  it('keeps Project panels available but hides preview-only panels without a Play tab', () => {
    render(<BottomPanel />);

    expect(screen.getByRole('button', { name: /Problems/ })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Activity' })).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Console' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Trace' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Asset Performance' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /Preview Diagnostics/ })).not.toBeInTheDocument();
  });

  it('shows result-driven panels only when they have retained results', () => {
    render(<BottomPanel />);

    expect(screen.queryByRole('button', { name: 'Package Export' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Test Playback' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'References' })).not.toBeInTheDocument();

    act(() => {
      const exportResult = emptyPackageExportResult('complete');
      usePackageExportStore.getState().finish(exportResult);
      useWorkspaceStore.getState().setLastExportResult(exportResult);
      useWorkspaceStore.getState().setLastPlaybackReport({ passed: true, id: 'smoke' });
      useEntityUsagesStore.getState().setUsages({ collection: 'characters', id: 'dfs' }, []);
    });

    expect(screen.getByRole('button', { name: 'Package Export' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Test Playback' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'References' })).toBeInTheDocument();

    act(() => {
      usePackageExportStore.getState().clear();
      useWorkspaceStore.getState().setLastExportResult(null);
      useWorkspaceStore.getState().setLastPlaybackReport(null);
      useEntityUsagesStore.getState().clearUsages();
    });

    expect(screen.queryByRole('button', { name: 'Package Export' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Test Playback' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'References' })).not.toBeInTheDocument();
  });

  it('shows export while an export workflow is running', () => {
    render(<BottomPanel />);

    act(() => usePackageExportStore.getState().start());

    expect(screen.getByRole('button', { name: 'Package Export' })).toBeInTheDocument();
  });

  it('keeps developer tooling out of the normal authoring strip', () => {
    render(<BottomPanel />);

    expect(screen.queryByRole('button', { name: 'Shader Compile' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Command History' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Tooling' })).not.toBeInTheDocument();

    act(() => {
      usePreferencesStore.setState({ developerMode: true });
    });

    expect(screen.getByRole('button', { name: 'Shader Compile' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Command History' })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Tooling' })).toBeInTheDocument();
  });

  it('keeps Tooling available in developer mode without a Project', () => {
    useProjectStore.getState().clearProject();
    act(() => {
      usePreferencesStore.setState({ developerMode: true });
      useToolingActivityStore.getState().add({
        id: 'native-1',
        layer: 'native',
        operation: 'compile-shaders',
        status: 'success',
        startedAt: 1,
        durationMs: 12,
        detail: 'programs=1 variants=1',
      });
      useBottomPanelStore.getState().setActivePanelId('tooling');
    });

    render(<BottomPanel />);

    expect(screen.getByRole('button', { name: 'Tooling' })).toHaveClass('bg-accent');
    expect(screen.getByText('compile-shaders')).toBeInTheDocument();
    expect(screen.getByText('programs=1 variants=1')).toBeInTheDocument();
  });

  it('falls back when a result-driven active panel is cleared', () => {
    act(() => {
      useEntityUsagesStore.getState().setUsages({ collection: 'characters', id: 'dfs' }, []);
      useBottomPanelStore.getState().setActivePanelId('references');
    });
    render(<BottomPanel />);

    expect(screen.getByRole('button', { name: 'References' })).toHaveClass('bg-accent');

    act(() => useEntityUsagesStore.getState().clearUsages());

    expect(screen.queryByRole('button', { name: 'References' })).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: /Problems/ })).toHaveClass('bg-accent');
  });

  it('groups and highlights preview-linked panels while a Play tab is active', () => {
    act(() => useWorkbenchStore.getState().openTab(buildFullGamePreviewTab()));

    render(<BottomPanel />);

    const runtimeEvents = screen.getByRole('button', { name: 'Console' });
    const trace = screen.getByRole('button', { name: 'Trace' });
    const assetPerformance = screen.getByRole('button', { name: 'Asset Performance' });
    const previewDiagnostics = screen.getByRole('button', { name: /Preview Diagnostics/ });
    const previewGroup = runtimeEvents.closest('[data-bottom-panel-group="preview"]');

    expect(previewGroup).not.toBeNull();
    expect(previewGroup).toContainElement(assetPerformance);
    expect(previewGroup).toContainElement(trace);
    expect(previewGroup).toContainElement(previewDiagnostics);
    expect(runtimeEvents).toHaveAttribute('data-relevant', 'true');
    expect(trace).toHaveAttribute('data-relevant', 'true');
    expect(assetPerformance).toHaveAttribute('data-relevant', 'true');
    expect(previewDiagnostics).toHaveAttribute('data-relevant', 'true');
    expect(runtimeEvents).toHaveClass('border-t-primary');
    expect(trace).toHaveClass('border-t-primary');
    expect(assetPerformance).toHaveClass('border-t-primary');
    expect(previewDiagnostics).toHaveClass('border-t-primary');
    expect(previewGroup?.querySelector('[data-bottom-panel-group-line]')).toHaveClass('border-b');

    act(() => useBottomPanelStore.getState().setActivePanelId('preview-events'));

    expect(runtimeEvents).toHaveClass('bg-accent', 'text-accent-foreground');
    expect(runtimeEvents).not.toHaveClass('rounded');

    act(() => {
      useWorkbenchStore.getState().openTab(buildCharacterDetailTabForRecord('dfs', 'DFS'));
    });

    expect(runtimeEvents).toHaveAttribute('data-relevant', 'false');
    expect(trace).toHaveAttribute('data-relevant', 'false');
    expect(assetPerformance).toHaveAttribute('data-relevant', 'false');
    expect(previewDiagnostics).toHaveAttribute('data-relevant', 'false');
  });

  it('renders semantic runtime activity instead of raw preview protocol payloads', () => {
    act(() => {
      useWorkbenchStore.getState().openTab(buildFullGamePreviewTab());
      useWorkspaceStore.getState().addRuntimeEvent({
        label: 'Set trust',
        detail: 'variable-set · old=2 · new=3',
        severity: 'info',
      });
      useBottomPanelStore.getState().setActivePanelId('preview-events');
    });

    render(<BottomPanel />);

    expect(screen.getByText('Set trust')).toBeInTheDocument();
    expect(screen.getByText('variable-set · old=2 · new=3')).toBeInTheDocument();
    expect(screen.queryByText('runtime-debug-snapshot')).not.toBeInTheDocument();
  });

  it('filters structured Console entries and clears both retained surfaces', async () => {
    const clearRemote = vi.fn().mockResolvedValue(undefined);
    act(() => {
      useWorkbenchStore.getState().openTab(buildFullGamePreviewTab());
      useWorkspaceStore.getState().addDevtoolsConsoleRecords(
        [
          {
            sequence: '8',
            globalSequence: '18',
            hostGeneration: '1',
            runtimeGeneration: '3',
            frame: '40',
            severity: 'info',
            category: 'lua',
            message: 'hello player',
            source: { chunk: 'main.lua', line: 4 },
            generationMarker: false,
          },
          {
            sequence: '9',
            globalSequence: '20',
            hostGeneration: '1',
            runtimeGeneration: '3',
            frame: '41',
            severity: 'error',
            category: 'runtime',
            message: 'door failed',
            source: null,
            generationMarker: false,
          },
        ],
        '2',
      );
      useWorkspaceStore.getState().setRuntimeConsoleClearHandler(clearRemote);
      useBottomPanelStore.getState().setActivePanelId('preview-events');
    });

    render(<BottomPanel />);
    expect(screen.getByText(/Console history gap: 2 record/)).toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Console severity'), { target: { value: 'error' } });
    expect(screen.getByText('door failed')).toBeInTheDocument();
    expect(screen.queryByText('hello player')).not.toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Console severity'), { target: { value: 'all' } });
    fireEvent.change(screen.getByLabelText('Console category'), { target: { value: 'lua' } });
    fireEvent.change(screen.getByLabelText('Console text filter'), { target: { value: 'player' } });
    expect(screen.getByText('hello player')).toBeInTheDocument();
    expect(screen.queryByText('door failed')).not.toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Freeze' }));
    expect(screen.getByText('Console view frozen; capture continues.')).toBeInTheDocument();
    act(() => {
      useWorkspaceStore.getState().addDevtoolsConsoleRecords([
        {
          sequence: '10',
          globalSequence: '21',
          hostGeneration: '1',
          runtimeGeneration: '3',
          frame: '42',
          severity: 'info',
          category: 'lua',
          message: 'new player event',
          source: null,
          generationMarker: false,
        },
      ]);
    });
    expect(screen.queryByText('new player event')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Unfreeze' }));
    expect(screen.getByText('new player event')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(useWorkspaceStore.getState().runtimeEvents).toEqual([]);
    expect(useWorkspaceStore.getState().runtimeConsoleLostRecordCount).toBeNull();
    expect(clearRemote).toHaveBeenCalledTimes(1);
  });

  it('filters, freezes, and clears the retained Trace without stopping capture', () => {
    const clearRemote = vi.fn().mockResolvedValue(undefined);
    const pointerRecord = {
      sequence: '12',
      firstSequence: '10',
      globalSequence: '21',
      firstGlobalSequence: '19',
      hostGeneration: '1',
      runtimeGeneration: '3',
      kind: 'input-routing' as const,
      category: 'input',
      repeatCount: 3,
      firstFrame: '40',
      lastFrame: '42',
      input: {
        event: 'mouse-motion',
        hostX: 100,
        hostY: 80,
        referenceX: 200,
        referenceY: 160,
        mouseButton: null,
        wheelX: null,
        wheelY: null,
        referenceValid: true,
        debugProcessed: true,
        debugConsumed: false,
        runtimeUiProcessed: true,
        runtimeUiConsumed: false,
        runtimeUiWantsPointer: false,
        gameplayEvent: true,
        gameplayAdmitted: true,
        gameplayBlockReason: 'none',
        governingLayout: null,
        governingLayoutMode: 'none',
        rmluiHover: {
          context: 'game-ui',
          documentId: 'hud',
          tag: 'button',
          id: 'door',
          classes: '',
          pointerEvents: 'auto',
        },
        rmluiFocus: null,
        worldEvaluated: true,
        worldConsumed: false,
        worldHit: 'room/foyer/hotspot/door',
        worldHovered: 'room/foyer/hotspot/door',
        worldPressed: null,
        worldTarget: null,
        spatial: {
          evaluated: true,
          hit: null,
          layoutSurfaceCandidate: null,
          layoutSurfaceDocuments: [],
          layoutSurfaceConsumed: false,
        },
      },
      debuggerMutation: null,
      detail: '',
      generationMarker: false,
    };
    const blockedRecord = {
      ...pointerRecord,
      sequence: '9',
      firstSequence: '9',
      repeatCount: 1,
      input: {
        ...pointerRecord.input,
        runtimeUiConsumed: true,
        runtimeUiWantsPointer: true,
        gameplayAdmitted: false,
        gameplayBlockReason: 'runtime-ui',
        rmluiHover: {
          context: 'game-ui',
          documentId: 'hud',
          tag: 'div',
          id: 'feature-lab-panel',
          classes: 'feature-lab-panel',
          pointerEvents: 'auto',
        },
        worldEvaluated: false,
        worldHit: null,
        worldHovered: null,
        spatial: {
          evaluated: false,
          hit: null,
          layoutSurfaceCandidate: null,
          layoutSurfaceDocuments: [],
          layoutSurfaceConsumed: false,
        },
      },
    };
    act(() => {
      useWorkbenchStore.getState().openTab(buildFullGamePreviewTab());
      useWorkspaceStore.getState().addDevtoolsTraceRecords([blockedRecord, pointerRecord], '2');
      useWorkspaceStore.getState().setRuntimeTraceClearHandler(clearRemote);
      useBottomPanelStore.getState().setActivePanelId('preview-trace');
    });

    render(<BottomPanel />);
    expect(screen.getByText(/Trace history gap: 2 record/)).toBeInTheDocument();
    expect(screen.getAllByText('mouse-motion')).toHaveLength(2);
    expect(screen.getByText(/room\/foyer\/hotspot\/door/)).toBeInTheDocument();
    expect(screen.getByText(/gameplay: admitted=false block=runtime-ui/)).toBeInTheDocument();
    expect(screen.getByText(/world: evaluated=false/)).toBeInTheDocument();
    expect(screen.getByText(/gameplay: admitted=true block=none/)).toBeInTheDocument();
    expect(
      screen.getByText(/world: evaluated=true hit=room\/foyer\/hotspot\/door/),
    ).toBeInTheDocument();

    fireEvent.change(screen.getByLabelText('Trace text filter'), { target: { value: 'missing' } });
    expect(screen.queryByText('mouse-motion')).not.toBeInTheDocument();
    fireEvent.change(screen.getByLabelText('Trace text filter'), { target: { value: 'door' } });
    expect(screen.getByText('mouse-motion')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Freeze' }));
    expect(screen.getByText('Trace view frozen; capture continues.')).toBeInTheDocument();
    act(() => {
      useWorkspaceStore.getState().addDevtoolsTraceRecords([
        {
          ...pointerRecord,
          sequence: '13',
          firstSequence: '13',
          repeatCount: 1,
          input: { ...pointerRecord.input, event: 'mouse-button-down' },
        },
      ]);
    });
    expect(screen.queryByText('mouse-button-down')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Unfreeze' }));
    expect(screen.getByText('mouse-button-down')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Clear' }));
    expect(useWorkspaceStore.getState().runtimeTrace).toEqual([]);
    expect(clearRemote).toHaveBeenCalledTimes(1);
  });

  it('keeps Preview Diagnostics available after the Play tab is gone while diagnostics remain', () => {
    usePreviewManagerStore.getState().recordPreviewDiagnostic({
      severity: 'error',
      source: 'manager',
      message: 'Focused Room preview failed.',
      target: { kind: 'record', collection: 'rooms', entityId: 'foyer' },
    });

    render(<BottomPanel />);

    expect(screen.queryByRole('button', { name: 'Console' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Trace' })).not.toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Asset Performance' })).not.toBeInTheDocument();
    expect(screen.getByLabelText('1 preview error')).toHaveTextContent('1');
    expect(screen.getByRole('button', { name: /Preview Diagnostics/ })).toContainElement(
      screen.getByLabelText('1 preview error'),
    );
  });

  it('offers Copy details and Explain with AI on the Problems context menu', async () => {
    const writeText = vi.fn().mockResolvedValue(undefined);
    Object.defineProperty(navigator, 'clipboard', { configurable: true, value: { writeText } });
    const diagnostic = {
      severity: 'error' as const,
      code: 'room.invalid',
      path: '/characters/dfs',
      sourcePath: 'records/characters/dfs.yaml',
      line: 4,
      message: 'Invalid character record',
    };
    useWorkspaceStore.getState().setDiagnostics([diagnostic]);
    render(<BottomPanel />);
    fireEvent.contextMenu(screen.getByText('Invalid character record'));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Copy details' }));
    expect(writeText).toHaveBeenCalledWith(
      expect.stringContaining('File: records/characters/dfs.yaml:4'),
    );
    fireEvent.contextMenu(screen.getByText('Invalid character record'));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Explain with AI' }));
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      intent: 'explain',
      kind: 'active',
      selectedKey: repairDiagnosticKey(diagnostic),
    });
    expect(useRepairPromptStore.getState().draft?.text).toContain('Do not modify any files');
  });

  it('offers Explain and Fix for Preview Diagnostics without requiring a validation error', async () => {
    const record = usePreviewManagerStore.getState().recordPreviewDiagnostic({
      severity: 'error',
      source: 'manager',
      message: 'Room preview failed',
      target: { kind: 'room', collection: 'rooms', entityId: 'foyer' },
      sessionId: 'preview-session:room',
    });
    useBottomPanelStore.getState().setActivePanelId('preview-diagnostics');
    render(<BottomPanel />);
    // The Fix action belongs in the menu, not in a squeezed inline button
    // that can collapse to an empty outline in the compact panel grid.
    expect(screen.queryByRole('button', { name: 'Fix' })).not.toBeInTheDocument();
    const message = screen.getByText(/Room preview failed/);
    const trigger = message.closest('[data-slot="context-menu-trigger"]');
    expect(trigger).toHaveClass('col-span-full', 'grid', 'grid-cols-subgrid');
    expect(trigger).not.toHaveClass('contents');
    expect(trigger).toHaveTextContent('Room preview failed');
    fireEvent.contextMenu(message);
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Explain with AI' }));
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      kind: 'preview',
      intent: 'explain',
    });
    expect(useRepairPromptStore.getState().draft?.text).toContain(
      'not proof that Project source data is invalid',
    );
    expect(useRepairPromptStore.getState().draft?.text).toContain('preview-session:room');
    fireEvent.contextMenu(screen.getByText(/Room preview failed/));
    fireEvent.click(await screen.findByRole('menuitem', { name: 'Fix with AI' }));
    expect(useRepairPromptStore.getState().draft).toMatchObject({ kind: 'preview', intent: 'fix' });
    expect(useRepairPromptStore.getState().draft?.text).toContain('Room preview failed');
    expect(record.id).toBeTruthy();
  });

  it('shows project diagnostics Error → Warning → Info, keeping source order and Fix targets', () => {
    const diagnostics = [
      { severity: 'info' as const, path: '/info/a', message: 'Info A' },
      { severity: 'warning' as const, path: '/warning/a', message: 'Warning A' },
      { severity: 'error' as const, path: '/error/a', message: 'Error A' },
      { severity: 'info' as const, path: '/info/b', message: 'Info B' },
      { severity: 'error' as const, path: '/error/b', message: 'Error B' },
      { severity: 'warning' as const, path: '/warning/b', message: 'Warning B' },
    ];
    useWorkspaceStore.getState().setDiagnostics(diagnostics);
    render(<BottomPanel />);

    expect(screen.getByRole('button', { name: /^Problems\s*4$/u })).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Errors' })).toHaveAttribute('aria-pressed', 'true');
    expect(screen.getByRole('button', { name: 'Warnings' })).toHaveAttribute(
      'aria-pressed',
      'true',
    );
    expect(screen.getByRole('button', { name: 'Info' })).toHaveAttribute('aria-pressed', 'false');
    expect(screen.queryByText('Info A')).not.toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Info' }));
    expect(
      screen.getAllByText(/^(?:Error|Warning|Info) [AB]$/u).map((element) => element.textContent),
    ).toEqual(['Error A', 'Error B', 'Warning A', 'Warning B', 'Info A', 'Info B']);
    expect(useWorkspaceStore.getState().diagnostics).toEqual(diagnostics);

    expect(screen.queryByRole('button', { name: 'Fix' })).not.toBeInTheDocument();
    fireEvent.contextMenu(screen.getByText('Error A'));
    fireEvent.click(screen.getByRole('menuitem', { name: 'Fix with AI' }));
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      scope: 'one',
      selectedKey: repairDiagnosticKey(diagnostics[2]!),
    });
    expect(useRepairPromptStore.getState().draft?.text).toContain('Error A');
    expect(useRepairPromptStore.getState().draft?.text).not.toContain('Error B');
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    fireEvent.contextMenu(screen.getByText('Warning B'));
    fireEvent.click(screen.getByRole('menuitem', { name: 'Fix with AI' }));
    expect(useRepairPromptStore.getState().draft?.selectedKey).toBe(
      repairDiagnosticKey(diagnostics[5]!),
    );
    expect(screen.getByRole('button', { name: /^Problems\s*4$/u })).toBeInTheDocument();
  });

  it('groups busy records and repeated codes while preserving filters, repair targets and expansion', () => {
    const glyphs = Array.from({ length: 5 }, (_, index) => ({
      code: 'localization.font_coverage',
      severity: 'error' as const,
      path: '/characters/dfs/data/displayName',
      sourcePath: 'records/characters/dfs.yaml',
      message: `Missing glyph ${index}`,
    }));
    const diagnostics = [
      ...glyphs,
      ...Array.from({ length: 5 }, (_, index) => ({
        code: 'test.reference',
        severity: 'warning' as const,
        path: '/characters/dfs/data',
        message: `Reference warning ${index}`,
      })),
      { severity: 'warning' as const, path: '/characters/dfs/data', message: 'Other DFS warning' },
      { severity: 'error' as const, path: '/rooms/other/data', message: 'Separate Room error' },
      ...Array.from({ length: 4 }, (_, index) => ({
        severity: 'error' as const,
        path: '/rooms/small/data',
        message: `Small finding ${index}`,
      })),
    ];
    useWorkspaceStore.getState().setDiagnostics(diagnostics);
    const { container } = render(<BottomPanel />);
    const group = () =>
      screen.getByRole('button', {
        name: /DFS 5 errors 6 warnings Font coverage, test.reference/u,
      });
    expect(group()).toHaveAttribute('aria-expanded', 'false');
    expect(group().querySelector('[data-diagnostic-group-summary]')).toHaveTextContent(
      'Font coverage, test.reference',
    );
    expect(screen.queryByText('Missing glyph 0')).not.toBeInTheDocument();
    expect(screen.getByText('Separate Room error')).toBeInTheDocument();
    expect(screen.getByText('Small finding 3')).toBeInTheDocument();
    expect(container.querySelectorAll('[data-diagnostic-group="record"]')).toHaveLength(1);
    fireEvent.click(group());
    const code = () => screen.getByRole('button', { name: /Font coverage 5 errors/u });
    expect(code()).toHaveAttribute('aria-expanded', 'false');
    expect(screen.getByText('Other DFS warning')).toBeInTheDocument();
    fireEvent.click(code());
    expect(screen.getByText('Missing glyph 4')).toBeInTheDocument();
    fireEvent.contextMenu(screen.getByText('Missing glyph 4'));
    fireEvent.click(screen.getByRole('menuitem', { name: 'Fix with AI' }));
    expect(useRepairPromptStore.getState().draft?.selectedKey).toBe(
      repairDiagnosticKey(glyphs[4]!),
    );
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    expect(container.querySelectorAll('[data-diagnostic-group="record"]')).toHaveLength(1);
    expect(container.querySelectorAll('[data-diagnostic-group="code"]')).toHaveLength(0);
    expect(screen.getByText('Reference warning 4')).toBeInTheDocument();
    expect(screen.getByText('Other DFS warning')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    expect(group()).toHaveAttribute('aria-expanded', 'true');
    expect(code()).toHaveAttribute('aria-expanded', 'true');
    act(() => useWorkspaceStore.getState().setDiagnostics([]));
    act(() => useWorkspaceStore.getState().setDiagnostics(diagnostics));
    expect(group()).toHaveAttribute('aria-expanded', 'true');
    expect(code()).toHaveAttribute('aria-expanded', 'true');
    expect(screen.getByText('Missing glyph 0')).toBeInTheDocument();
    expect(useWorkspaceStore.getState().diagnostics).toEqual(diagnostics);
  });

  it('shows candidate diagnostics Error → Warning → Info without changing native order', () => {
    const diagnostics = [
      { severity: 'warning' as const, path: '/warning/a', message: 'Candidate Warning A' },
      { severity: 'info' as const, path: '/info/a', message: 'Candidate Info A' },
      { severity: 'error' as const, path: '/error/a', message: 'Candidate Error A' },
      { severity: 'warning' as const, path: '/warning/b', message: 'Candidate Warning B' },
      { severity: 'error' as const, path: '/error/b', message: 'Candidate Error B' },
    ];
    useCandidateRepairStore
      .getState()
      .register('candidate-order', '/candidate/order', 'strong', diagnostics);
    render(<BottomPanel />);
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    fireEvent.click(screen.getByRole('button', { name: 'Warnings' }));

    expect(
      screen
        .getAllByText(/^Candidate (?:Error|Warning|Info) [AB]$/u)
        .map((element) => element.textContent),
    ).toEqual([
      'Candidate Error A',
      'Candidate Error B',
      'Candidate Warning A',
      'Candidate Warning B',
      'Candidate Info A',
    ]);
    expect(useCandidateRepairStore.getState().entries['candidate-order']?.diagnostics).toEqual(
      diagnostics,
    );
  });

  it('opens resolvable problem diagnostics through workbench navigation', () => {
    useWorkspaceStore.getState().setDiagnostics([
      {
        severity: 'warning',
        path: '/characters/dfs/data/preview',
        message: 'Selected pose/expression has no sprite asset yet.',
        category: 'Characters',
      },
    ]);

    render(<BottomPanel />);
    const problem = screen.getByText('Selected pose/expression has no sprite asset yet.');
    expect(problem.closest('button')).toHaveClass('cursor-pointer', 'border-l-amber-500');
    expect(screen.getByText('DFS')).toBeInTheDocument();
    expect(screen.queryByText('Characters')).not.toBeInTheDocument();
    expect(screen.queryByText('warning')).not.toBeInTheDocument();
    fireEvent.click(screen.getByText('Selected pose/expression has no sprite asset yet.'));

    expect(
      useWorkbenchStore.getState().tabsById['tab:character-detail:characters:dfs'],
    ).toBeTruthy();
    expect(
      consumeWorkbenchRevealTarget(buildCharacterDetailTabForRecord('dfs', 'DFS')),
    ).toMatchObject({
      id: 'character.preview',
      flash: true,
    });
  });

  it('shows a dirty Room label instead of obscuring it with validation provenance and storage paths', () => {
    const saved = createAuthoringProject();
    saved.rooms.director = {
      id: 'director',
      label: 'Director Dialogue Tail',
      data: defaultRoomData('Director Dialogue Tail'),
    };
    useProjectStore.getState().loadProjectDocument({
      document: saved,
      savedDocument: saved,
      projectPath: '/mock/project',
      projectFilePath: '/mock/project/project.yaml',
    });
    const working = structuredClone(saved);
    working.rooms.director!.label = 'Director Dialogue Tail (edited)';
    useProjectStore.setState({ document: working as unknown as JsonValue });
    useProjectSourceStore.setState({
      files: [
        {
          id: 'records/rooms/director.yaml',
          displayPath: 'records/rooms/director.yaml',
          projectRelativePath: 'records/rooms/director.yaml',
          kind: 'yaml',
          text: true,
        },
      ],
    });
    useWorkspaceStore.getState().setDiagnostics([
      {
        severity: 'warning',
        code: 'room.description.empty',
        path: '/rooms/director/data/description',
        sourcePath: 'records/rooms/director.yaml',
        observedAgainst: 'working',
        message: 'Room description is empty.',
      },
    ]);

    render(<BottomPanel />);
    const label = screen.getByText('Director Dialogue Tail (edited)');
    expect(label).toHaveClass('truncate');
    expect(screen.getByLabelText('Owner has unsaved edits')).toBeInTheDocument();
    expect(screen.getByText('Room description is empty.')).toHaveClass('truncate');
    expect(screen.queryByText('Working state')).not.toBeInTheDocument();
    expect(screen.queryByText('records/rooms/director.yaml')).not.toBeInTheDocument();
    fireEvent.click(screen.getByText('Room description is empty.'));
    expect(useWorkbenchStore.getState().tabsById['tab:room-detail:rooms:director']).toBeTruthy();
    act(() => useProjectSourceStore.getState().clear());
  });

  it('shows diagnostic data paths only in developer mode', () => {
    useWorkspaceStore.getState().setDiagnostics([
      {
        severity: 'warning',
        path: '/characters/dfs/data/preview',
        message: 'Selected pose/expression has no sprite asset yet.',
        category: 'Characters',
      },
    ]);

    const view = render(<BottomPanel />);
    expect(screen.queryByText('/characters/dfs/data/preview')).not.toBeInTheDocument();

    act(() => usePreferencesStore.getState().setDeveloperMode(true));
    view.rerender(<BottomPanel />);

    expect(screen.getByText('/characters/dfs/data/preview')).toBeInTheDocument();
  });

  it('localizes coded project diagnostics at the renderer boundary', async () => {
    usePreferencesStore.getState().toggleProblemsSeverity('info');
    useWorkspaceStore.getState().setDiagnostics([
      {
        code: 'hotspot.authoring.target.none',
        severity: 'info',
        path: '/rooms/room/data/hotspots/0/target',
        message: 'Hotspot has no target and will not be interactive.',
        category: 'Rooms',
      },
    ]);

    await act(async () => editorI18n.changeLanguage('pt-BR'));
    render(<BottomPanel />);

    expect(screen.getByText('O hotspot não tem alvo e não será interativo.')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: 'Fix' })).not.toBeInTheDocument();
    expect(
      screen.queryByText('Hotspot has no target and will not be interactive.'),
    ).not.toBeInTheDocument();

    await act(async () => editorI18n.changeLanguage('pseudo'));
    expect(
      screen.getByText('⟦Hotspot has no target and will not be interactive.⟧'),
    ).toBeInTheDocument();
  });

  it('uses semantic diagnostic navigation to open a room-placed Instance Property', () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Foyer');
    room.stages = [
      {
        inline: { id: 'default', space: 'canvas-2d', nodes: [{ id: 'key-node' }] },
        slotClaims: [
          {
            node: ['key-node'],
            placementId: 'key-placement',
            occupants: [
              {
                id: 'key-entry',
                interactable: { $ref: { registry: 'interactableInstances', id: 'key-instance' } },
                condition: { kind: 'always' },
                visible: true,
              },
            ],
          },
        ],
      },
    ];
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: room };
    project.interactables.key = {
      id: 'key',
      label: 'Key',
      data: defaultInteractableData('Key'),
    };
    project.interactableInstances['key-instance'] = defaultInteractableInstanceData(
      'key-instance',
      'key',
      { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
    );
    useProjectStore.getState().loadUnsavedProjectDocument(project);
    useWorkspaceStore.getState().setDiagnostics([
      {
        severity: 'error',
        path: '/interactableInstances/key-instance/localProperties',
        message:
          "Interactable Instance 'key-instance' requires Property 'quality' to have a Value.",
        navigation: {
          kind: 'interactable-instance-property',
          instanceId: 'key-instance',
          propertyId: 'quality',
        },
      },
    ]);

    render(<BottomPanel />);
    fireEvent.click(screen.getByText(/requires Property 'quality'/));

    expect(
      consumeWorkbenchRevealTarget(buildRoomDetailTabForRecord('foyer', 'Foyer')),
    ).toMatchObject({
      id: 'instance.property.key-instance.quality',
      payload: { placementId: 'key-placement' },
      flash: true,
    });
  });

  it('opens distinct active-Project Fix, Fix All, and Fix All Errors prompt scopes', () => {
    useWorkspaceStore.getState().setDiagnostics([
      { severity: 'error', path: '/characters/dfs/data/preview', message: 'Broken preview' },
      { severity: 'warning', path: '/settings', message: 'Optional warning' },
    ]);
    render(<BottomPanel />);
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    fireEvent.click(screen.getByRole('button', { name: 'Warnings' }));
    expect(screen.getByText('No validation diagnostics match the filters.')).toBeInTheDocument();
    fireEvent.click(screen.getByRole('button', { name: 'Fix All Errors' }));
    expect(useRepairPromptStore.getState().draft?.scope).toBe('errors');
    expect(useRepairPromptStore.getState().draft?.text).not.toContain('Optional warning');
    fireEvent.click(screen.getByRole('button', { name: 'Fix All' }));
    expect(useRepairPromptStore.getState().draft?.text).toContain('Optional warning');
    expect(useRepairPromptStore.getState().draft?.text).toContain('Broken preview');
    fireEvent.click(screen.getByRole('button', { name: 'Errors' }));
    expect(screen.queryByRole('button', { name: 'Fix' })).not.toBeInTheDocument();
    fireEvent.contextMenu(screen.getByText('Broken preview'));
    fireEvent.click(screen.getByRole('menuitem', { name: 'Fix with AI' }));
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      kind: 'active',
      scope: 'one',
      root: '/mock/project',
    });
    expect(useRepairPromptStore.getState().draft?.text).not.toContain('Optional warning');
  });

  it('shows live candidate syntax in Problems, not stale native diagnostics after an unsaved edit', () => {
    const id = 'candidate-live';
    const broken = 'schema: noveltea.project.workspace\nbroken: [\n';
    const fixed = 'schema: noveltea.project.workspace\nbroken: []\n';
    const source = {
      root: '/broken/live',
      sourcePath: 'project.yaml' as const,
      text: broken,
      revision: `sha256:${'a'.repeat(64)}`,
      recognition: 'strong' as const,
    };
    const stale = {
      severity: 'error' as const,
      category: 'Project source syntax',
      path: '/project.yaml',
      sourcePath: 'project.yaml',
      line: 2,
      column: 9,
      message: 'Old native YAML error',
    };
    const independent = {
      severity: 'error' as const,
      path: '/rooms/study',
      sourcePath: 'records/rooms/study.yaml',
      line: 8,
      message: 'Separate saved Room error',
    };
    useCandidateRepairStore.getState().register(id, source.root, 'strong', [stale, independent]);
    useCandidateRepairStore.setState((state) => ({
      entries: {
        ...state.entries,
        [id]: { ...state.entries[id]!, source, buffer: broken },
      },
    }));
    render(<BottomPanel />);
    expect(screen.getByText('Old native YAML error')).toBeInTheDocument();
    expect(screen.getByText('Separate saved Room error')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Fix' })).toBeEnabled();
    expect(screen.queryByRole('button', { name: 'Fix All' })).not.toBeInTheDocument();

    act(() => {
      useCandidateRepairStore.getState().setBuffer(id, fixed);
    });
    expect(screen.queryByText('Old native YAML error')).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Fix' })).toBeDisabled();

    act(() => {
      useCandidateRepairStore.getState().setSyntaxDiagnostics(id, fixed, []);
    });
    expect(screen.queryByText('Old native YAML error')).not.toBeInTheDocument();
    expect(screen.getByText('Separate saved Room error')).toBeInTheDocument();
    expect(screen.queryByRole('button', { name: /^Fix: / })).not.toBeInTheDocument();

    act(() => {
      const revisedError = 'schema: noveltea.project.workspace\nbroken: [1\n';
      useCandidateRepairStore.getState().setBuffer(id, revisedError);
      useCandidateRepairStore
        .getState()
        .setSyntaxDiagnostics(id, revisedError, [
          { ...stale, message: 'Current unsaved YAML error' },
        ]);
    });
    expect(screen.queryByText('Old native YAML error')).not.toBeInTheDocument();
    expect(screen.getByText('Current unsaved YAML error')).toBeInTheDocument();
    expect(screen.queryByText('Working state')).not.toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Fix' })).toBeDisabled();
  });

  it('offers Open Project in Problems after a candidate is ready, even after Not Now', () => {
    const id = 'ready-candidate';
    const root = '/mock/repaired-candidate';
    const source = {
      root,
      sourcePath: 'project.yaml' as const,
      text: 'schema: noveltea.project.workspace',
      revision: 'sha256:source',
      recognition: 'strong' as const,
    };
    useCandidateRepairStore.getState().register(id, root, 'strong', []);
    useCandidateRepairStore.setState((state) => ({
      entries: {
        ...state.entries,
        [id]: {
          ...state.entries[id]!,
          source,
          buffer: source.text,
          status: {
            id,
            generation: 4,
            ready: true,
            revision: 'sha256:ready',
            diagnostics: [],
          },
        },
      },
    }));
    const calls: unknown[] = [];
    const listener = (event: Event) => calls.push((event as CustomEvent).detail);
    window.addEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    try {
      render(<BottomPanel />);
      expect(screen.getByRole('button', { name: 'Manual Edit' })).toBeEnabled();
      expect(screen.queryByRole('button', { name: 'Fix' })).not.toBeInTheDocument();
      fireEvent.click(screen.getByRole('button', { name: 'Open Project' }));
      expect(calls).toEqual([
        {
          command: 'open-project',
          projectPath: root,
          repairCandidateId: id,
          readyRevision: 'sha256:ready',
        },
      ]);
    } finally {
      window.removeEventListener(WORKSPACE_TOOLBAR_COMMAND_EVENT, listener);
    }
  });

  it('keeps the incumbent Project identity when fixing an unopened candidate', () => {
    useCandidateRepairStore.getState().register('candidate-a', '/broken/candidate', 'strong', [
      {
        severity: 'error',
        path: '/project.yaml',
        sourcePath: 'project.yaml',
        line: 2,
        message: 'Malformed manifest',
      },
    ]);
    render(<BottomPanel />);
    const projectBefore = useProjectStore.getState().projectInstanceId;
    const fix = screen.getByRole('button', { name: 'Fix' });
    expect(fix.querySelector('svg.lucide-sparkles')).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Manual Edit' })).toBeEnabled();
    expect(screen.queryByRole('button', { name: 'Fix All Errors' })).not.toBeInTheDocument();
    fireEvent.click(fix);
    expect(useRepairPromptStore.getState().draft).toMatchObject({
      kind: 'candidate',
      id: 'candidate-a',
      root: '/broken/candidate',
    });
    expect(useProjectStore.getState().projectInstanceId).toBe(projectBefore);
    expect(useProjectStore.getState().projectPath).toBe('/mock/project');
  });
});
