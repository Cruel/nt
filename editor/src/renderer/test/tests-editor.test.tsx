import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';
import { beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import { TestsEditor } from '@/editors/tests/TestsEditor';
import { useCommandStore } from '@/commands/command-store';
import { useProjectStore } from '@/project/project-store';
import { useWorkspaceStore } from '@/stores/workspace-store';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import { defaultTestData, defaultTestStep } from '../../shared/project-schema/authoring-tests';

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

const tab: WorkbenchTab = {
  id: 'tab:test-detail:tests:smoke',
  title: 'Smoke',
  editorType: 'test-detail',
  resource: {
    kind: 'record',
    stableId: 'record:tests:smoke',
    collection: 'tests',
    entityId: 'smoke',
  },
};

beforeEach(() => {
  window.PointerEvent = window.PointerEvent ?? window.MouseEvent;
  useCommandStore.getState().resetCommandHistory();
  useProjectStore.getState().clearProject();
  useWorkspaceStore.getState().setLastPlaybackReport(null);
  useWorkspaceStore.getState().setStatusMessage('');
  Object.defineProperty(window.noveltea, 'nativeProjectTestReadiness', {
    configurable: true,
    value: vi.fn(async () => ({ runnable: true, reason: 'runnable', diagnostics: [] })),
  });
  Object.defineProperty(window.noveltea, 'nativeProjectRunTest', {
    configurable: true,
    value: vi.fn(async (_session, _revision, id) => ({
      ok: true,
      success: true,
      report: { id, passed: true, observations: [] },
    })),
  });
});

describe('TestsEditor', () => {
  it('authors Stage Activity outcomes and preserves typed payloads through undo and redo', async () => {
    const project = createAuthoringProject();
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
    admitNativeRendererCommandFixture(project);
    render(<TestsEditor tab={tab} />);
    fireEvent.click(screen.getByText('Stage Activity Outcome'));
    await screen.findByLabelText('Activity outcome');
    const step = () =>
      (useProjectStore.getState().document as typeof project).tests.smoke.data as ReturnType<
        typeof defaultTestData
      >;
    fireEvent.change(screen.getByLabelText('Activity outcome'), { target: { value: 'won' } });
    await waitFor(() => expect(step().steps[1]?.stageActivityOutcome?.outcome).toBe('won'));
    const payload = screen.getByLabelText('Outcome payload (JSON scalar, optional)');
    fireEvent.change(payload, { target: { value: 'false' } });
    fireEvent.blur(payload);
    await waitFor(() => expect(step().steps[1]?.stageActivityOutcome?.payload).toBe(false));
    const inputs = screen.getByLabelText('Expected activity inputs (JSON object, optional)');
    fireEvent.change(inputs, { target: { value: '{"score":0,"label":"0"}' } });
    fireEvent.blur(inputs);
    await waitFor(() =>
      expect(step().steps[1]?.stageActivityOutcome?.expectInputs).toEqual({ score: 0, label: '0' }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(step().steps[1]?.stageActivityOutcome?.expectInputs).toBeUndefined();
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(step().steps[1]?.stageActivityOutcome?.expectInputs).toEqual({ score: 0, label: '0' });
  });

  it('authors spatial verification flags on the existing Test command boundary', async () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    data.steps = [{ ...defaultTestStep('primary-activate'), id: 'activate' }];
    data.preview.selectedStepId = 'activate';
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);
    render(<TestsEditor tab={tab} />);
    fireEvent.click(screen.getByRole('switch', { name: 'Verify clickability before input' }));
    await waitFor(() =>
      expect(
        ((useProjectStore.getState().document as typeof project).tests.smoke.data as typeof data)
          .steps[0]?.verifyClickable,
      ).toBe(true),
    );
  });
  it('renders typed test data and readiness diagnostics', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.entrypoint = { kind: 'room', id: 'foyer' };
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
    admitNativeRendererCommandFixture(project);

    render(<TestsEditor tab={tab} />);

    expect(screen.getByText('Smoke')).toBeInTheDocument();
    expect(screen.getByText('smoke')).toBeInTheDocument();
    await waitFor(() => expect(screen.getByText('runnable')).toBeInTheDocument());
    expect(screen.getByText('Selected step')).toBeInTheDocument();
  });

  it('commits metadata through an exact native Test field', async () => {
    const project = createAuthoringProject();
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
    admitNativeRendererCommandFixture(project);

    render(<TestsEditor tab={tab} />);

    fireEvent.change(screen.getByDisplayValue('Smoke'), { target: { value: 'Smoke Edited' } });
    await waitFor(() => {
      expect(useProjectStore.getState().document).toMatchObject({
        tests: { smoke: { data: { displayName: 'Smoke Edited' } } },
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      type: 'project.applyPatch',
      originSaveUnitId: 'record:tests:smoke',
    });

    fireEvent.click(screen.getByText('Continue'));
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps.some((step) => step.input === 'continue')).toBe(true);
    });
  });

  it('authors step and final semantic expectations with field-scoped patches', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.entrypoint = { kind: 'room', id: 'foyer' };
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
    admitNativeRendererCommandFixture(project);

    render(<TestsEditor tab={tab} />);

    const stepExpectationSection = document.querySelector(
      '[data-workbench-anchor="test.step.expectations"]',
    );
    expect(stepExpectationSection).not.toBeNull();
    fireEvent.click(within(stepExpectationSection as HTMLElement).getByText('Add expectation'));
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps[0]?.expectations).toHaveLength(1);
      expect(document.tests.smoke.data.steps[0]?.expectations[0]).toMatchObject({
        id: 'current-room',
        type: 'current-room',
        operator: 'present',
      });
    });

    const finalExpectationSection = document.querySelector(
      '[data-workbench-anchor="test.final-expectations"]',
    );
    expect(finalExpectationSection).not.toBeNull();
    fireEvent.click(within(finalExpectationSection as HTMLElement).getByText('Add expectation'));
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.finalExpectations).toHaveLength(1);
      expect(document.tests.smoke.data.finalExpectations[0]).toMatchObject({
        id: 'current-room',
        type: 'current-room',
        operator: 'present',
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      type: 'project.applyPatch',
      originSaveUnitId: 'record:tests:smoke',
    });
  });

  it('commits stable Test step references without a stale whole-record proposal', async () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    data.steps = [{ ...defaultTestStep('dialogue-choice'), id: 'choose', label: 'Choose route' }];
    data.preview.selectedStepId = 'choose';
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);

    render(<TestsEditor tab={tab} />);

    fireEvent.change(screen.getByLabelText('Dialogue edge ID'), { target: { value: 'accept' } });
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps[0]?.dialogueChoice.edgeId).toBe('accept');
    });
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      type: 'project.applyPatch',
      originSaveUnitId: 'record:tests:smoke',
    });
  });

  it('authors stable UI click addresses and selectors', async () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    data.steps = [{ ...defaultTestStep('ui-click'), id: 'click', label: 'Click confirm' }];
    data.preview.selectedStepId = 'click';
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);

    render(<TestsEditor tab={tab} />);

    fireEvent.change(screen.getByLabelText('Document ID'), {
      target: { value: 'runtime_inventory' },
    });
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps[0]?.uiClick.documentId).toBe('runtime_inventory');
    });
    fireEvent.change(screen.getByLabelText('Selector'), { target: { value: '#confirm' } });
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps[0]?.uiClick).toEqual({
        documentId: 'runtime_inventory',
        mountInstanceId: null,
        selector: '#confirm',
      });
    });

    fireEvent.change(screen.getByLabelText('Mount instance ID'), {
      target: { value: 'inventory-panel' },
    });
    await waitFor(() => {
      const document = useProjectStore.getState().document as {
        tests: { smoke: { data: ReturnType<typeof defaultTestData> } };
      };
      expect(document.tests.smoke.data.steps[0]?.uiClick).toEqual({
        documentId: null,
        mountInstanceId: 'inventory-panel',
        selector: '#confirm',
      });
    });
    expect(useCommandStore.getState().history.entries.at(-1)).toMatchObject({
      type: 'project.applyPatch',
      originSaveUnitId: 'record:tests:smoke',
    });
  });

  it('runs semantic tests against the prepared compiled project', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.entrypoint = { kind: 'room', id: 'foyer' };
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data: defaultTestData('Smoke') };
    admitNativeRendererCommandFixture(project);
    const runPlaybackTest = vi.mocked(window.noveltea.nativeProjectRunTest);
    runPlaybackTest.mockClear();

    render(<TestsEditor tab={tab} />);

    await waitFor(() => expect(screen.getByText('runnable')).toBeInTheDocument());
    fireEvent.click(screen.getByText('Run Test'));

    await waitFor(() => expect(runPlaybackTest).toHaveBeenCalledOnce());
    expect(runPlaybackTest).toHaveBeenCalledWith(expect.any(String), 0, 'smoke');
  });

  it('runs selector-click tests through the runtime UI runner', async () => {
    const project = createAuthoringProject();
    project.rooms.foyer = { id: 'foyer', label: 'Foyer', data: defaultRoomData('Foyer') };
    project.entrypoint = { kind: 'room', id: 'foyer' };
    const data = defaultTestData('Smoke');
    data.steps = [
      {
        ...defaultTestStep('ui-click'),
        id: 'click-confirm',
        label: 'Click confirm',
        uiClick: { documentId: 'runtime_game', mountInstanceId: null, selector: '#confirm' },
      },
    ];
    data.preview.selectedStepId = 'click-confirm';
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project, 'project-session');
    const runPlaybackTest = vi.mocked(window.noveltea.nativeProjectRunTest);
    runPlaybackTest.mockClear();

    render(<TestsEditor tab={tab} />);

    await waitFor(() => expect(screen.getByText('runnable')).toBeInTheDocument());
    fireEvent.click(screen.getByText('Run Test'));

    await waitFor(() => expect(runPlaybackTest).toHaveBeenCalledOnce());
    expect(runPlaybackTest).toHaveBeenCalledWith('project-session', 0, 'smoke');
  });

  it('opens the playback panel and stores readiness reports when a test cannot run', async () => {
    const project = createAuthoringProject();
    const data = defaultTestData('Smoke');
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);
    vi.mocked(window.noveltea.nativeProjectTestReadiness).mockResolvedValue({
      runnable: false,
      reason: 'not-runnable-project-compilation-failed',
      diagnostics: [
        {
          severity: 'error',
          code: 'native.test.fixture',
          path: '/tests/smoke',
          message: 'Missing entrypoint.',
        },
      ],
    });

    render(<TestsEditor tab={tab} />);

    fireEvent.click(screen.getByText('Run Test'));
    await waitFor(() => {
      const report = useWorkspaceStore.getState().lastPlaybackReport as {
        id?: string;
        passed?: boolean;
        diagnostics?: Array<{ severity?: string }>;
      } | null;
      expect(report).toMatchObject({ id: 'smoke', passed: false });
      expect(report?.diagnostics?.some((item) => item.severity === 'error')).toBe(true);
    });
  });
});
