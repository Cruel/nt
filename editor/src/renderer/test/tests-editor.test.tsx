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
import { defaultSceneData, defaultSceneStep } from '../../shared/project-schema/authoring-scenes';
import {
  defaultTestData,
  defaultTestStep,
  defaultTestExpectation,
} from '../../shared/project-schema/authoring-tests';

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
  it('authors owner-qualified audio expectations and gates absence operands with undo', async () => {
    const project = createAuthoringProject();
    project.assets.radio = {
      id: 'radio',
      label: 'Radio audio',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/radio.ogg' },
        aliases: [],
        extension: '.ogg',
        imageMetadata: null,
      },
    };
    const data = defaultTestData('Smoke');
    data.finalExpectations = [
      { ...defaultTestExpectation('expect-audio-filter'), id: 'filter' },
      { ...defaultTestExpectation('expect-desired-audio'), id: 'loop' },
    ];
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);
    const read = () =>
      useProjectStore.getState().admittedProject!.tests.smoke!.data.finalExpectations;
    const view = render(<TestsEditor tab={tab} />);
    const filter = within(
      view.container.querySelector('[data-test-expectation="filter"]') as HTMLElement,
    );
    const loop = within(
      view.container.querySelector('[data-test-expectation="loop"]') as HTMLElement,
    );
    fireEvent.change(filter.getByLabelText('Filter target'), { target: { value: 'instance' } });
    await waitFor(() =>
      expect(read()[0]?.audioFilter.target).toMatchObject({
        kind: 'instance',
        instanceOwner: { kind: 'session' },
      }),
    );
    fireEvent.change(filter.getByLabelText('Instance ID'), { target: { value: 'radio' } });
    await waitFor(() =>
      expect(read()[0]?.audioFilter.target).toMatchObject({ instanceId: 'radio' }),
    );
    fireEvent.click(filter.getByRole('switch', { name: 'Expect absent' }));
    await waitFor(() =>
      expect(read()[0]?.audioFilter).toMatchObject({ absent: false, filterKind: 'low-pass' }),
    );
    fireEvent.change(filter.getByLabelText('Declaring owner'), { target: { value: 'session' } });
    await waitFor(() =>
      expect(read()[0]?.audioFilter).toMatchObject({ declaringOwner: { kind: 'session' } }),
    );
    fireEvent.click(filter.getByRole('switch', { name: 'Expect absent' }));
    await waitFor(() =>
      expect(read()[0]?.audioFilter).toEqual({
        target: { kind: 'instance', instanceOwner: { kind: 'session' }, instanceId: 'radio' },
        filterKind: 'low-pass',
        absent: true,
      }),
    );
    expect(filter.queryByLabelText('Cutoff (Hz)')).not.toBeInTheDocument();
    fireEvent.change(loop.getByLabelText('Instance ID'), { target: { value: 'radio' } });
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toMatchObject({
        instanceId: 'radio',
        instanceOwner: { kind: 'session' },
      }),
    );
    fireEvent.click(loop.getByRole('switch', { name: 'Expect absent' }));
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toMatchObject({ asset: 'radio', absent: false }),
    );
    fireEvent.change(loop.getByLabelText('Expected loop range'), { target: { value: 'custom' } });
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toMatchObject({ loopRange: { startMs: 0, endMs: 1000 } }),
    );
    fireEvent.change(loop.getByLabelText('Loop end (ms)'), { target: { value: '2000' } });
    fireEvent.blur(loop.getByLabelText('Loop end (ms)'));
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toMatchObject({ loopRange: { startMs: 0, endMs: 2000 } }),
    );
    fireEvent.click(loop.getByRole('switch', { name: 'Expect absent' }));
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toEqual({
        instanceId: 'radio',
        instanceOwner: { kind: 'session' },
        absent: true,
      }),
    );
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    await waitFor(() =>
      expect(read()[1]?.desiredAudio).toMatchObject({
        absent: false,
        loopRange: { startMs: 0, endMs: 2000 },
      }),
    );
  });

  it('authors Profile seed and canonical Scene Choice seen expectations with typed values and undo', async () => {
    const project = createAuthoringProject();
    project.unlocks = { ending: { kind: 'ending' } };
    project.profileProperties = { visits: { type: 'integer', nullable: false, defaultValue: 0 } };
    const scene = defaultSceneData('Opening');
    scene.events = [{ ...defaultSceneStep('choice'), id: 'route' }];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: scene };
    const data = defaultTestData('Smoke');
    data.finalExpectations = [
      defaultTestExpectation('expect-seen'),
      defaultTestExpectation('expect-profile-property'),
    ];
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);
    const current = () =>
      (useProjectStore.getState().document as typeof project).tests.smoke!.data as typeof data;
    render(<TestsEditor tab={tab} />);
    fireEvent.click(screen.getByText('Set Profile State'));
    await screen.findByLabelText('Seed Unlock');
    fireEvent.change(screen.getByLabelText('Seed Unlock'), { target: { value: 'ending' } });
    fireEvent.change(screen.getByLabelText('Seed Profile Property'), {
      target: { value: 'visits' },
    });
    const property = await screen.findByLabelText('Seed visits (JSON)');
    fireEvent.change(property, { target: { value: '7' } });
    fireEvent.blur(property);
    const target = {
      kind: 'scene-choice',
      recordId: 'opening',
      stepId: 'route',
      optionId: 'option',
    };
    fireEvent.change(screen.getByLabelText('Seed seen target'), {
      target: { value: JSON.stringify(target) },
    });
    await waitFor(() =>
      expect(current().steps[1]?.setProfileState).toEqual({
        unlocks: ['ending'],
        properties: { visits: 7 },
        seen: [target],
      }),
    );
    fireEvent.change(screen.getByLabelText('Expected seen target'), {
      target: { value: JSON.stringify(target) },
    });
    await waitFor(() =>
      expect(current().finalExpectations[0]?.seenContent).toEqual({ target, seen: true }),
    );
    fireEvent.change(screen.getByLabelText('Expected Profile Property ID'), {
      target: { value: 'visits' },
    });
    await waitFor(() =>
      expect(current().finalExpectations[1]?.profileProperty).toEqual({ id: 'visits', value: 0 }),
    );
    const expected = screen.getByLabelText('Expected Profile Property value (JSON)');
    fireEvent.change(expected, { target: { value: '7' } });
    fireEvent.blur(expected);
    await waitFor(() => expect(current().finalExpectations[1]?.profileProperty.value).toBe(7));
    await act(async () => expect((await useCommandStore.getState().undoAsync()).ok).toBe(true));
    await waitFor(() => expect(current().finalExpectations[1]?.profileProperty.value).toBe(0));
    await act(async () => expect((await useCommandStore.getState().redoAsync()).ok).toBe(true));
    await waitFor(() => expect(current().finalExpectations[1]?.profileProperty.value).toBe(7));
  });

  it('authors Rollback traversal, availability depth and voice locale payloads', async () => {
    const project = createAuthoringProject();
    project.localization.audioLocales = ['ja'];
    const data = defaultTestData('Smoke');
    data.finalExpectations = [defaultTestExpectation('expect-rollback-available')];
    project.tests.smoke = { id: 'smoke', label: 'Smoke', data };
    admitNativeRendererCommandFixture(project);
    const current = () =>
      (useProjectStore.getState().document as typeof project).tests.smoke!.data as typeof data;
    render(<TestsEditor tab={tab} />);
    fireEvent.click(screen.getByText('Rollback'));
    const count = await screen.findByLabelText('Traversal steps');
    fireEvent.change(count, { target: { value: '3' } });
    fireEvent.blur(count);
    fireEvent.click(screen.getByRole('switch', { name: 'Clamp to available history' }));
    await waitFor(() => expect(current().steps[1]?.rollback).toEqual({ steps: 3, clamp: true }));
    fireEvent.click(screen.getByRole('switch', { name: 'Can rollback' }));
    fireEvent.click(screen.getByRole('switch', { name: 'Check rollback depth' }));
    const depth = await screen.findByLabelText('Expected rollback depth');
    fireEvent.change(depth, { target: { value: '2' } });
    fireEvent.blur(depth);
    await waitFor(() =>
      expect(current().finalExpectations[0]?.rollbackAvailable).toMatchObject({
        canRollback: true,
        rollbackDepth: 2,
      }),
    );
    fireEvent.click(screen.getByText('Set Voice Locale'));
    const locale = await screen.findByLabelText('Voice locale');
    fireEvent.change(locale, { target: { value: 'ja' } });
    await waitFor(() => expect(current().steps[2]?.setVoiceLocale).toEqual({ locale: 'ja' }));
    fireEvent.change(locale, { target: { value: '' } });
    await waitFor(() => expect(current().steps[2]?.setVoiceLocale).toEqual({ locale: null }));
  });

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
