import { cinematicPlaybackTargets, playbackTargets } from '@/editors/scenes/StagePlaybackFields';
import {
  defaultStageData,
  defaultCompositionData,
} from '../../shared/project-schema/authoring-spatial';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vite-plus/test';
import { act, fireEvent, render, screen, waitFor } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { emptyMaterialApplication } from '../../shared/project-schema/authoring-material-applications';
import { SceneEditor } from '@/editors/scenes/SceneEditor';
import { projectEdits } from '@/commands/project-editing';
import { saveActiveSaveUnit } from '@/project/project-save-coordinator';
import { useCommandStore } from '@/commands/command-store';
import { useDraftDirtyStore } from '@/workbench/draft-dirty-store';
import { usePendingInputStore } from '@/workbench/pending-input-store';
import { useProjectStore } from '@/project/project-store';
import type { WorkbenchTab } from '@/workbench/workbench-types';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneStepDataSchema,
  type SceneStepData,
} from '../../shared/project-schema/authoring-scenes';
import {
  admitNativeRendererCommandFixture,
  holdFirstNativeProjectPatch,
} from '../test-support/native-acknowledged-command-fixture';

vi.mock('@/preview/DerivedPreviewPane', () => ({
  DerivedPreviewPane: ({
    previewDocument,
  }: {
    previewDocument: { kind: string; data: { selectedStepId?: string | null } };
  }) => (
    <div
      data-testid="scene-derived-preview"
      data-kind={previewDocument.kind}
      data-selected={previewDocument.data.selectedStepId ?? ''}
    />
  ),
}));

const tab: WorkbenchTab = {
  id: 'tab:scene-detail:scenes:opening',
  title: 'Opening',
  editorType: 'scene-detail',
  resource: {
    kind: 'record',
    stableId: 'record:scenes:opening',
    collection: 'scenes',
    entityId: 'opening',
  },
};

beforeEach(() => {
  window.PointerEvent = window.PointerEvent ?? window.MouseEvent;
  useProjectStore.getState().clearProject();
  useCommandStore.getState().resetCommandHistory();
  useDraftDirtyStore.getState().resetDraftDirty();
  usePendingInputStore.getState().resetPendingInputs();
});

afterEach(() => {
  vi.useRealTimers();
});

function loadTimelineScene() {
  const project = createAuthoringProject();
  const data = defaultSceneData('Opening');
  const opening = defaultSceneStep('show-text', 'Opening text');
  opening.id = 'opening-text';
  opening.timeline = { trackId: 'dialogue', startMs: 100, durationMs: 500 };
  const overlap = defaultSceneStep('comment', 'Overlapping note');
  overlap.id = 'overlapping-note';
  overlap.timeline = { trackId: 'dialogue', startMs: 300, durationMs: 400 };
  const hold = defaultSceneStep('wait', 'Effect hold');
  hold.id = 'effect-hold';
  hold.timeline = { trackId: 'effects', startMs: 750, durationMs: 150 };
  data.events = [opening, overlap, hold];
  project.scenes.opening = { id: 'opening', label: 'Opening', data };
  admitNativeRendererCommandFixture(project);
  return project;
}

describe('SceneEditor', () => {
  it('picks separate nested Stage video placements and validates playback commands', () => {
    const project = createAuthoringProject();
    const scene = defaultSceneData('Opening');
    const stage = defaultStageData();
    const composition = defaultCompositionData();
    composition.nodes.push({
      id: 'screen',
      visual: {
        kind: 'video',
        video: { $ref: { collection: 'assets', id: 'clip' } },
        startMs: 30000,
        endMs: 45000,
        autoplay: true,
        speed: 1,
        loop: true,
        transparency: { mode: 'auto' },
        filtering: 'linear',
      },
    });
    project.compositions.panel = { id: 'panel', label: 'Panel', data: composition };
    for (const id of ['left', 'right'])
      stage.nodes.push({ id, composition: { $ref: { collection: 'compositions', id: 'panel' } } });
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    const choices = playbackTargets(project, scene, 'runtime-session');
    expect([...choices.keys()]).toEqual(['main / left:screen', 'main / right:screen']);
    const step = {
      ...defaultSceneStep('stage-playback'),
      owner: 'runtime-session',
      target: choices.get('main / right:screen'),
    };
    expect(sceneStepDataSchema.parse(step)).toMatchObject({
      command: { action: 'play' },
      target: {
        slotId: 'main',
        address: { compositionInstances: [['right']], terminal: ['screen'] },
      },
    });
    for (const command of [
      { action: 'set-speed', speed: 0 },
      { action: 'set-range', startMs: 5, endMs: 5 },
      { action: 'seek', timeMs: 1, frame: 0 },
    ]) {
      expect(sceneStepDataSchema.safeParse({ ...step, command }).success).toBe(false);
    }
  });
  it('adds a Stage impulse with a real spring target and commits its velocity through Undo', async () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    stage.nodes.push({
      id: 'spring',
      reactiveDrivers: [
        {
          type: 'spring',
          property: 'position',
          stiffness: 120,
          dampingRatio: 0.7,
          maxDisplacement: 1,
        },
      ],
    });
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
    await userEvent.click(await screen.findByRole('menuitem', { name: 'Add Stage impulse' }));
    const velocity = await screen.findByLabelText('Velocity X');
    const current = () =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find(
          (step) => step.type === 'inject-stage-impulse',
        );
    expect(current()).toMatchObject({
      owner: 'runtime-session',
      target: { slotId: 'main', address: { compositionInstances: [], terminal: ['spring'] } },
      impulse: { kind: 'spring', channel: { property: 'position' }, velocity: [0, 0, 0] },
    });
    fireEvent.change(velocity, { target: { value: '-1.5' } });
    fireEvent.blur(velocity);
    await waitFor(() => expect(current()?.impulse).toMatchObject({ velocity: [-1.5, 0, 0] }));
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current()?.impulse).toMatchObject({ velocity: [0, 0, 0] });
  });

  it('turns an instant Composition Input step into an awaited easing', async () => {
    const step = defaultSceneStep('set-composition-inputs');
    const easing = {
      durationMs: 0,
      easing: 'linear',
      clock: 'gameplay',
      skippable: true,
      await: false,
    };
    expect(step).toMatchObject(easing);
    const {
      durationMs,
      easing: curve,
      clock,
      skippable,
      await: waits,
      ...authored
    } = step as Extract<SceneStepData, { type: 'set-composition-inputs' }>;
    expect({ durationMs, easing: curve, clock, skippable, await: waits }).toEqual(easing);
    expect(sceneStepDataSchema.parse(authored)).toEqual(step);

    const project = createAuthoringProject();
    project.scenes.opening = {
      id: 'opening',
      label: 'Opening',
      data: { ...defaultSceneData('Opening'), events: [step] },
    };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = () =>
      useProjectStore.getState().admittedProject?.scenes.opening?.data.events[0];
    const duration = await screen.findByLabelText('Easing duration (ms)');
    expect(screen.getByRole('switch', { name: 'Wait for the easing' })).toHaveAttribute(
      'aria-disabled',
      'true',
    );
    fireEvent.change(duration, { target: { value: '3000' } });
    fireEvent.blur(duration);
    await waitFor(() => expect(current()).toMatchObject({ durationMs: 3000 }));
    await userEvent.click(screen.getByRole('switch', { name: 'Wait for the easing' }));
    await waitFor(() => expect(current()).toMatchObject({ durationMs: 3000, await: true }));
  });

  it('authors a Camera Selection with diagnostics and Undo', async () => {
    const project = createAuthoringProject();
    const lens = { projection: 'canvas-2d' } as never;
    const view = { compositionInstances: [], terminal: ['rig', 'wide'] };
    const wall = defaultStageData();
    wall.space = 'canvas-2d';
    wall.nodes = [
      {
        id: 'rig',
        children: [
          { id: 'wide', camera: lens },
          { id: 'close', camera: lens, transform: { position: [100, 0, 0] } },
          { id: 'prop' },
        ],
      },
      { id: 'badge', composition: { $ref: { collection: 'compositions', id: 'badge' } } },
    ];
    wall.outputs = [
      { id: 'main-view', camera: view, target: { kind: 'viewport' } },
      { camera: view, target: { kind: 'surface', surface: 'monitor' } },
    ] as unknown as typeof wall.outputs;
    project.compositions.badge = {
      id: 'badge',
      label: 'Badge',
      data: { nodes: [{ id: 'hidden-lens', camera: lens }] } as never,
    };
    project.stages.wall = { id: 'wall', label: 'Wall', data: wall };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = () =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find(
          (step) => step.type === 'set-stage-camera',
        );
    const open = async (box: string) => {
      (await screen.findByRole('combobox', { name: box })).focus();
      await userEvent.keyboard('{ArrowDown}');
    };
    const choose = async (box: string, option: string) => {
      await open(box);
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };

    await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
    await userEvent.click(await screen.findByRole('menuitem', { name: 'Add Stage Camera' }));
    await waitFor(() =>
      expect(current()).toMatchObject({
        owner: 'runtime-session',
        target: { slotId: 'main' },
        selectionOwner: 'invocation',
        camera: view,
      }),
    );
    expect(screen.queryByRole('alert')).toBeNull();

    // Only public Cameras are offered.
    await open('Camera');
    expect(await screen.findByRole('option', { name: 'rig/wide' })).toBeInTheDocument();
    expect(screen.queryByRole('option', { name: /prop|hidden-lens/ })).toBeNull();
    await userEvent.click(screen.getByRole('option', { name: 'rig/close' }));
    await waitFor(() =>
      expect(current()).toMatchObject({ camera: { terminal: ['rig', 'close'] } }),
    );
    await choose('Output', 'monitor');
    await waitFor(() =>
      expect(current()).toMatchObject({ target: { slotId: 'main', output: 'monitor' } }),
    );
    // A Session mount accepts this Scene or the Session.
    await open('Selection lasts for');
    for (const name of ['The Room visit', 'The continuous Stage'])
      expect(await screen.findByRole('option', { name })).toHaveAttribute('aria-disabled', 'true');
    await userEvent.click(screen.getByRole('option', { name: 'The Session' }));
    await waitFor(() => expect(current()).toMatchObject({ selectionOwner: 'runtime-session' }));

    // The blend previews from the Stage's own Camera to the chosen one.
    const duration = screen.getByLabelText('Easing duration (ms)');
    fireEvent.change(duration, { target: { value: '400' } });
    fireEvent.blur(duration);
    await waitFor(() => expect(current()).toMatchObject({ durationMs: 400, await: false }));
    fireEvent.change(await screen.findByLabelText('Preview time (ms)'), {
      target: { value: '100' },
    });
    expect(screen.getByTestId('stage-camera-sample')).toHaveTextContent('25, 0, 0');

    await userEvent.click(screen.getByRole('switch', { name: "Clear this owner's selection" }));
    await waitFor(() => expect(current()).toMatchObject({ clear: true }));
    expect(current()).not.toHaveProperty('camera');
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current()).toMatchObject({ camera: { terminal: ['rig', 'close'] } });
    expect(current()).not.toHaveProperty('clear');
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current()).toMatchObject({ clear: true });
  });

  it('authors a direct Stage transform with diagnostics, a preview and Undo', async () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    stage.space = 'canvas-2d';
    stage.motionTracks = [
      {
        id: 'sway',
        durationMs: 100,
        loop: 'loop',
        blend: 'replace',
        root: {
          type: 'keyframes',
          durationMs: 100,
          target: 'self',
          property: 'position',
          frames: [
            { timeMs: 0, value: [0, 0, 0] },
            { timeMs: 100, value: [1, 0, 0] },
          ],
        },
      },
    ] as unknown as typeof stage.motionTracks;
    stage.nodes = [
      {
        id: 'rig',
        children: [
          {
            id: 'card',
            transform: { position: [10, 0, 0] },
            motion: [{ id: 'breeze', track: { kind: 'inline', id: 'sway' } }],
            compositing: { clip: [0, 0, 5, 5] as never },
          },
        ],
      },
      { id: 'badge', composition: { $ref: { collection: 'compositions', id: 'badge' } } },
    ];
    project.compositions.badge = {
      id: 'badge',
      label: 'Badge',
      data: { nodes: [{ id: 'inner' }] } as never,
    };
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = () =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find(
          (step) => step.type === 'set-stage-transform',
        );
    const choose = async (box: string, option: string) => {
      (await screen.findByRole('combobox', { name: box })).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };
    const enter = (field: HTMLElement, value: string) => {
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };

    await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
    await userEvent.click(await screen.findByRole('menuitem', { name: 'Add Stage transform' }));
    await waitFor(() =>
      expect(current()).toMatchObject({
        owner: 'runtime-session',
        target: { slotId: 'main', address: { compositionInstances: [], terminal: ['rig'] } },
      }),
    );
    // Composition internals are private.
    screen.getByRole('combobox', { name: 'Stage Node' }).focus();
    await userEvent.keyboard('{ArrowDown}');
    expect(await screen.findByRole('option', { name: 'main / badge' })).toBeInTheDocument();
    expect(screen.queryByRole('option', { name: /inner/ })).toBeNull();
    await userEvent.click(screen.getByRole('option', { name: 'main / rig/card' }));
    await waitFor(() =>
      expect(current()).toMatchObject({ target: { address: { terminal: ['rig', 'card'] } } }),
    );

    enter(await screen.findByLabelText('Position X'), '30');
    await waitFor(() => expect(current()).toMatchObject({ set: { position: [30, 0, 0] } }));
    expect(screen.queryByText(/breeze/)).toBeNull();
    enter(screen.getByLabelText('Easing duration (ms)'), '1000');
    expect(await screen.findByText(/breeze.*replaces this channel/)).toBeInTheDocument();

    fireEvent.change(await screen.findByLabelText('Preview time (ms)'), {
      target: { value: '250' },
    });
    expect(screen.getByTestId('stage-transform-sample')).toHaveTextContent('15, 0, 0');

    await choose('Rotation (degrees)', 'Set');
    expect(await screen.findByLabelText('Rotation (degrees) X')).toBeDisabled();
    enter(screen.getByLabelText('Rotation (degrees) Z'), '30');
    expect(await screen.findByText(/turns a child clip/)).toBeInTheDocument();
    await choose('Rotation (degrees)', 'Clear override');
    await waitFor(() =>
      expect(current()).toMatchObject({ set: { position: [30, 0, 0] }, clear: ['rotation'] }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current()).not.toMatchObject({ clear: ['rotation'] });
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current()).toMatchObject({ clear: ['rotation'] });
  });

  it('authors a one-time aim with diagnostics and Undo', async () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    stage.space = 'world-3d';
    stage.nodes = [
      { id: 'shot', transform: { position: [0, 1, 0] } },
      { id: 'judge', transform: { position: [0, 0, -4] } },
    ];
    project.stages.court = { id: 'court', label: 'Court', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'court' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = () =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find(
          (step) => step.type === 'set-stage-transform',
        );
    const choose = async (box: string, option: string) => {
      (await screen.findByRole('combobox', { name: box })).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };
    const enter = (field: HTMLElement, value: string) => {
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };

    await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
    await userEvent.click(await screen.findByRole('menuitem', { name: 'Add Stage transform' }));
    enter(await screen.findByLabelText('Position Y'), '1');
    await choose('Rotation (degrees)', 'Set');
    await choose('Rotation source', 'Look at');
    await waitFor(() =>
      expect(current()).toMatchObject({
        set: { lookAt: { worldPoint: [0, 0, 0], up: [0, 1, 0] } },
      }),
    );
    expect(current()).not.toMatchObject({ set: { rotationDeg: expect.anything() } });
    // The world origin is straight below the Node.
    expect(await screen.findByText(/parallel to the aim/)).toBeInTheDocument();

    await choose('Look at target', 'Stage Node');
    await waitFor(() =>
      expect(current()).toMatchObject({
        set: { lookAt: { node: { compositionInstances: [], terminal: ['judge'] } } },
      }),
    );
    expect(screen.queryByText(/parallel to the aim/)).toBeNull();
    enter(await screen.findByLabelText('Offset in the target Node Y'), '5');
    await waitFor(() =>
      expect(current()).toMatchObject({ set: { lookAt: { offset: [0, 5, 0] } } }),
    );
    expect(screen.getByTestId('stage-transform-sample')).toHaveTextContent('45, 0, 0');
    enter(screen.getByLabelText('World up Y'), '0');
    expect(await screen.findByText('World up cannot be zero.')).toBeInTheDocument();
    expect(current()).toMatchObject({ set: { lookAt: { up: [0, 1, 0] } } });
    enter(screen.getByLabelText('World up Z'), '1');
    await waitFor(() => expect(current()).toMatchObject({ set: { lookAt: { up: [0, 1, 1] } } }));
    expect(screen.queryByText('World up cannot be zero.')).toBeNull();

    await choose('Rotation source', 'Angles');
    await waitFor(() =>
      expect(current()).not.toMatchObject({ set: { lookAt: expect.anything() } }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current()).toMatchObject({ set: { lookAt: { offset: [0, 5, 0] } } });
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current()).toMatchObject({ set: { rotationDeg: expect.anything() } });
  });

  const renderLensEditor = () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    stage.space = 'world-3d';
    stage.nodes = [
      { id: 'prop' },
      { id: 'eye', camera: { projection: 'perspective-3d', fovDeg: 50 } },
      { id: 'iso', camera: { projection: 'orthographic-3d', verticalSize: 8 } },
    ];
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = (type: string) =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find((step) => step.type === type);
    const add = async (name: string) => {
      await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
      await userEvent.click(await screen.findByRole('menuitem', { name }));
    };
    const choose = async (box: string, option: string) => {
      (await screen.findByRole('combobox', { name: box })).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };
    const enter = (field: HTMLElement, value: string) => {
      fireEvent.change(field, { target: { value } });
      fireEvent.blur(field);
    };
    return { current, add, choose, enter };
  };

  it('authors a Camera lens by projection', async () => {
    const { current, add, choose, enter } = renderLensEditor();
    const fov = 'Vertical field of view (degrees)';

    await add('Add Camera lens');
    await waitFor(() =>
      expect(current('set-camera-lens')).toMatchObject({
        target: { address: { terminal: ['eye'] } },
        set: { fovDeg: 50 },
      }),
    );
    enter(await screen.findByLabelText(fov), '30');
    await waitFor(() => expect(current('set-camera-lens')).toMatchObject({ set: { fovDeg: 30 } }));
    enter(screen.getByLabelText('Easing duration (ms)'), '1000');
    fireEvent.change(await screen.findByLabelText('Preview time (ms)'), {
      target: { value: '500' },
    });
    expect(screen.getByTestId('camera-lens-sample')).toHaveTextContent(fov + ' 40');
    // Only Cameras are offered, and another projection needs its own value.
    screen.getByRole('combobox', { name: 'Camera' }).focus();
    await userEvent.keyboard('{ArrowDown}');
    expect(screen.queryByRole('option', { name: 'main / prop' })).toBeNull();
    await userEvent.click(await screen.findByRole('option', { name: 'main / iso' }));
    expect(await screen.findByText(/projection does not use this value/)).toBeInTheDocument();
    await choose('Lens value', 'Vertical size (meters)');
    await waitFor(() =>
      expect(current('set-camera-lens')).toMatchObject({ set: { verticalSize: 8 } }),
    );
    expect(screen.queryByText(/projection does not use this value/)).toBeNull();
    await choose('Camera lens', 'Clear override');
    await waitFor(() => expect(current('set-camera-lens')).toMatchObject({ clear: true }));
    expect(current('set-camera-lens')).not.toHaveProperty('set');
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(current('set-camera-lens')).not.toHaveProperty('clear');
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(current('set-camera-lens')).toMatchObject({ clear: true });
  });

  it('authors a lens with a transform only on a Camera', async () => {
    const { current, add, choose } = renderLensEditor();
    await add('Add Stage transform');
    // The first Node has no Camera, so it has no lens.
    await waitFor(() =>
      expect(current('set-stage-transform')).toMatchObject({
        target: { address: { terminal: ['prop'] } },
      }),
    );
    expect(await screen.findByLabelText('Position X')).toBeInTheDocument();
    expect(screen.queryByRole('combobox', { name: 'Camera lens' })).toBeNull();
    await choose('Stage Node', 'main / eye');
    await choose('Camera lens', 'Set');
    await waitFor(() =>
      expect(current('set-stage-transform')).toMatchObject({
        set: { position: [0, 0, 0], lens: { fovDeg: 50 } },
      }),
    );
    expect(screen.queryByRole('combobox', { name: 'Lens value' })).toBeNull();
    await choose('Stage Node', 'main / prop');
    expect(await screen.findByText(/has no Camera/)).toBeInTheDocument();
    await choose('Camera lens', 'Keep');
    await waitFor(() =>
      expect(current('set-stage-transform')).toMatchObject({ set: { position: [0, 0, 0] } }),
    );
    expect(screen.queryByText(/has no Camera/)).toBeNull();
  });

  it('authors particle steps and impulses on a Particle Emitter', async () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    const material = emptyMaterialApplication('any');
    stage.nodes.push(
      { id: 'plain' },
      { id: 'sparks', particleEmitter: { processMaterial: material, drawMaterial: material } },
    );
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = (type: string) =>
      useProjectStore
        .getState()
        .admittedProject?.scenes.opening?.data.events.find((step) => step.type === type);
    const add = async (name: string) => {
      await userEvent.click(screen.getByRole('button', { name: 'Add step' }));
      await userEvent.click(await screen.findByRole('menuitem', { name }));
    };
    const target = {
      owner: 'runtime-session',
      target: { slotId: 'main', address: { compositionInstances: [], terminal: ['sparks'] } },
    };

    await add('Add particle emitting');
    await waitFor(() =>
      expect(current('set-particle-emitting')).toMatchObject({ ...target, emitting: true }),
    );
    const choose = async (option: string) => {
      (await screen.findByRole('combobox', { name: 'Emitting' })).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };
    await choose('Stop');
    await waitFor(() =>
      expect(current('set-particle-emitting')).toMatchObject({ emitting: false }),
    );
    await choose('Clear override');
    await waitFor(() => expect(current('set-particle-emitting')).toMatchObject({ emitting: null }));
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    // Consecutive edits of one Scene field share an Undo step.
    expect(current('set-particle-emitting')).toMatchObject({ emitting: true });

    await add('Add particle burst');
    const count = await screen.findByLabelText('Burst particles');
    fireEvent.change(count, { target: { value: '40' } });
    fireEvent.blur(count);
    await waitFor(() =>
      expect(current('trigger-particle-burst')).toMatchObject({ ...target, count: 40 }),
    );

    await add('Add Stage impulse');
    await waitFor(() =>
      expect(current('inject-stage-impulse')).toMatchObject({
        ...target,
        impulse: { kind: 'simulation' },
      }),
    );
  });

  it('names the Ambient Motion Entry of an ambient cue', async () => {
    const project = createAuthoringProject();
    const stage = defaultStageData();
    const track = (id: string) => ({
      id,
      durationMs: 100,
      root: {
        type: 'keyframes' as const,
        durationMs: 100,
        target: ['prop'],
        property: 'position' as const,
        frames: [{ timeMs: 0, value: [0, 0, 0] as [number, number, number] }],
      },
    });
    stage.motionTracks = [track('bob'), track('sway')];
    stage.nodes.push({
      id: 'prop',
      motion: [{ id: 'idle', track: { kind: 'inline', id: 'bob' } }],
    });
    project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
    project.sessionStages = [
      { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
    ];
    const scene = defaultSceneData('Opening');
    const cue = {
      ...defaultSceneStep('stage-motion', 'Sway'),
      owner: 'runtime-session',
      target: { slotId: 'main', address: { compositionInstances: [], terminal: ['prop'] } },
      mode: 'ambient',
      action: 'disable',
      track: null,
    } as SceneStepData;
    scene.events = [cue];
    project.scenes.opening = { id: 'opening', label: 'Opening', data: scene };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const current = () =>
      useProjectStore.getState().admittedProject?.scenes.opening?.data.events[0];
    fireEvent.click((await screen.findAllByText('Sway'))[0]!);
    const choose = async (name: string, option: string) => {
      (await screen.findByRole('combobox', { name })).focus();
      await userEvent.keyboard('{ArrowDown}');
      await userEvent.click(await screen.findByRole('option', { name: option }));
    };

    await choose('Ambient Motion Entry', 'idle');
    await waitFor(() => expect(current()).toMatchObject({ action: 'disable', entry: 'idle' }));
    await choose('Motion action', 'Set entry');
    await waitFor(() =>
      expect(current()).toMatchObject({
        action: 'set',
        entry: 'idle',
        track: { kind: 'inline', id: 'bob' },
      }),
    );
    const entry = screen.getByLabelText('Ambient Motion Entry');
    fireEvent.change(entry, { target: { value: 'sway' } });
    fireEvent.blur(entry);
    await waitFor(() => expect(current()).toMatchObject({ entry: 'sway' }));
  });

  it('lists only earlier enabled Play Video Events for cinematic target pickers (#890)', () => {
    const scene = defaultSceneData('Cinematics');
    const play1 = defaultSceneStep('play-video', 'Intro Movie');
    const playDisabled = defaultSceneStep('play-video', 'Disabled Movie');
    const ctrl = defaultSceneStep('video-playback', 'Control Movie');
    const playLater = defaultSceneStep('play-video', 'Later Movie');
    expect(play1.type).toBe('play-video');
    expect(playDisabled.type).toBe('play-video');
    expect(ctrl.type).toBe('video-playback');
    expect(playLater.type).toBe('play-video');
    if (
      play1.type !== 'play-video' ||
      playDisabled.type !== 'play-video' ||
      ctrl.type !== 'video-playback' ||
      playLater.type !== 'play-video'
    )
      return;
    scene.events = [
      { ...play1, id: 'intro-movie', waitForCompletion: false },
      { ...playDisabled, id: 'disabled-movie', enabled: false, waitForCompletion: false },
      { ...ctrl, id: 'ctrl-movie', eventId: 'intro-movie' },
      { ...playLater, id: 'later-movie', waitForCompletion: false },
    ];
    expect(cinematicPlaybackTargets(scene, 'ctrl-movie')).toEqual([
      { id: 'intro-movie', label: 'Intro Movie', videoAssetId: 'video' },
    ]);
    expect(cinematicPlaybackTargets(scene)).toEqual([
      { id: 'intro-movie', label: 'Intro Movie', videoAssetId: 'video' },
      { id: 'later-movie', label: 'Later Movie', videoAssetId: 'video' },
    ]);
  });
  it('authors Model playback with a qualified occurrence and removes stale action fields through native history', async () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    const step = defaultSceneStep('model-playback', 'Open cabinet');
    data.events = [step];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const read = () => useProjectStore.getState().admittedProject!.scenes.opening!.data.events[0]!;
    fireEvent.change(screen.getByLabelText('Stage mount slot'), { target: { value: 'world' } });
    fireEvent.change(screen.getByLabelText('Stage Node address'), {
      target: { value: 'furniture : cabinet/door' },
    });
    fireEvent.change(screen.getByLabelText('Action', { exact: true }), {
      target: { value: 'play' },
    });
    fireEvent.change(screen.getByLabelText('Model Clip binding or name'), {
      target: { value: 'open' },
    });
    fireEvent.change(screen.getByLabelText('Rate', { exact: true }), { target: { value: '2' } });
    await waitFor(() =>
      expect(read()).toMatchObject({
        type: 'model-playback',
        action: 'play',
        clip: 'open',
        rate: 2,
        target: {
          slotId: 'world',
          address: { compositionInstances: [['furniture']], terminal: ['cabinet', 'door'] },
        },
      }),
    );
    fireEvent.change(screen.getByLabelText('Action', { exact: true }), {
      target: { value: 'seek' },
    });
    await waitFor(() => expect(read()).toMatchObject({ action: 'seek', seconds: 0, clip: 'open' }));
    expect(read()).not.toHaveProperty('rate');
    await act(async () => expect((await projectEdits.undo()).ok).toBe(true));
    expect(read()).toMatchObject({ action: 'play', rate: 2 });
    await act(async () => expect((await projectEdits.redo()).ok).toBe(true));
    expect(read()).toMatchObject({ action: 'seek', seconds: 0 });
  });

  it('authors Voice ducking opt-out without adding duck to other purposes', async () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    project.assets.bark = {
      id: 'bark',
      label: 'Bark',
      data: {
        kind: 'audio',
        source: { type: 'project-file', path: 'assets/audio/bark.ogg' },
        aliases: [],
        extension: '.ogg',
        imageMetadata: null,
      },
    };
    data.events = [
      {
        ...defaultSceneStep('audio-cue', 'Bark'),
        asset: { $ref: { collection: 'assets', id: 'bark' } },
        purpose: 'voice',
        causality: 'causal',
      },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const cue = () =>
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0];
    const toggle = screen.getByRole('switch', { name: 'Duck Music and Ambience' });
    expect(toggle).toHaveAttribute('aria-checked', 'true');
    fireEvent.click(toggle);
    await waitFor(() => expect(cue()).toMatchObject({ duck: false }));
    fireEvent.click(toggle);
    await waitFor(() => expect(cue()).not.toHaveProperty('duck'));
    const offset = screen.getByLabelText('Playback start (ms)');
    fireEvent.change(offset, { target: { value: '250' } });
    fireEvent.blur(offset);
    await waitFor(() => expect(cue()).toMatchObject({ startMs: 250 }));
    await act(async () => expect((await projectEdits.undo()).ok).toBe(true));
    expect(cue()).not.toHaveProperty('startMs');
    await act(async () => expect((await projectEdits.redo()).ok).toBe(true));
    expect(cue()).toMatchObject({ startMs: 250 });
  });

  it('authors both Audio Spatial Binding selectors and returns to fixed pan', async () => {
    const project = createAuthoringProject();
    const room = defaultRoomData('Hall');
    room.stages = [
      {
        inline: {
          id: 'main',
          space: 'canvas-2d',
          nodes: [{ id: 'left', anchor: true, bounds: { x: 0, y: 0, width: 192, height: 108 } }],
        },
      },
    ];
    project.rooms.hall = { id: 'hall', label: 'Hall', data: room };
    const data = defaultSceneData('Opening');
    data.events = [
      defaultSceneStep('audio-cue', 'Bark'),
      { ...defaultSceneStep('actor-cue', 'Guide enters'), slotId: 'guide' },
    ];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const cue = () =>
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0];
    const user = userEvent.setup();
    const choose = async (name: string) => {
      await user.click(screen.getByLabelText('Spatial Binding'));
      await user.click(await screen.findByRole('option', { name }));
    };
    await choose('Scene Actor');
    await waitFor(() =>
      expect(cue()).toMatchObject({ spatialBinding: { kind: 'scene-actor', slotId: 'guide' } }),
    );
    await choose('Room Anchor');
    await waitFor(() =>
      expect(cue()).toMatchObject({
        spatialBinding: {
          kind: 'room-anchor',
          room: { $ref: { collection: 'rooms', id: 'hall' } },
          anchorId: 'left',
        },
      }),
    );
    await user.click(screen.getByLabelText('Position'));
    await user.click(await screen.findByRole('option', { name: 'Follow the target' }));
    await waitFor(() =>
      expect(cue()).toMatchObject({ spatialBinding: { anchorId: 'left', sampling: 'track' } }),
    );
    await choose('Fixed pan only');
    await waitFor(() => expect(cue()).toMatchObject({ spatialBinding: null }));
  });

  it('edits Audio Filter parameters through the native Scene event field', async () => {
    const project = createAuthoringProject();
    const data = defaultSceneData('Opening');
    data.events = [defaultSceneStep('audio-filter', 'Muffle music')];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const cutoff = screen.getByLabelText('Cutoff (Hz)');
    fireEvent.change(cutoff, { target: { value: '425' } });
    fireEvent.blur(cutoff);
    await waitFor(() =>
      expect(
        (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0],
      ).toMatchObject({ type: 'audio-filter', params: { cutoffHz: 425 } }),
    );
  });
  it('authors Scene Text seen identity and rollback boundaries through native history', async () => {
    const project = loadTimelineScene();
    render(<SceneEditor tab={tab} />);
    fireEvent.change(screen.getByLabelText('Seen key (optional)'), {
      target: { value: 'opening-narration' },
    });
    fireEvent.click(screen.getByRole('switch', { name: 'Block rollback' }));
    const current = () =>
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0];
    await waitFor(() =>
      expect(current()).toMatchObject({ seenKey: 'opening-narration', blockRollback: true }),
    );
    fireEvent.change(screen.getByLabelText('Seen key (optional)'), { target: { value: '' } });
    await waitFor(() => expect(current()).not.toHaveProperty('seenKey'));
    expect(current()).toMatchObject({ id: 'opening-text', blockRollback: true });
  });

  it('rebases sibling Event edits and reorder across a held native acknowledgment', async () => {
    const project = loadTimelineScene();
    const held = holdFirstNativeProjectPatch();
    const nativePatch = window.noveltea.nativeProjectPatch;
    render(<SceneEditor tab={tab} />);
    const label = screen.getByDisplayValue('Opening text');
    fireEvent.change(label, { target: { value: 'Fresh opening' } });
    expect(label).toHaveValue('Fresh opening');
    await waitFor(() => expect(held.isHeld()).toBe(true));

    fireEvent.click(screen.getByTitle('Overlapping note · 300–700 ms'));
    const secondLabel = screen.getByDisplayValue('Overlapping note');
    fireEvent.change(secondLabel, { target: { value: 'Fresh note' } });
    expect(secondLabel).toHaveValue('Fresh note');
    fireEvent.click(screen.getByRole('button', { name: 'Up' }));
    await act(async () => held.release());
    await waitFor(() => {
      const events = (useProjectStore.getState().document as typeof project).scenes.opening!.data
        .events;
      expect(events.map((event) => event.id)).toEqual([
        'overlapping-note',
        'opening-text',
        'effect-hold',
      ]);
      expect(events.map((event) => event.label)).toEqual([
        'Fresh note',
        'Fresh opening',
        'Effect hold',
      ]);
    });
    expect(nativePatch).toHaveBeenCalled();
  });

  it('retains incomplete Scene timeline numbers and blocks active Save until completed', async () => {
    const project = loadTimelineScene();
    const native = admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const start = screen.getByLabelText('Start (ms)');
    fireEvent.change(start, { target: { value: '-' } });
    expect(start).toHaveValue('-');
    expect(
      usePendingInputStore.getState().entriesBySaveUnitId['record:scenes:opening'],
    ).toHaveProperty('/scenes/opening/data/events/@opening-text/timeline/startMs');
    expect((await saveActiveSaveUnit('record:scenes:opening')).success).toBe(false);
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0]!
        .timeline.startMs,
    ).toBe(100);

    fireEvent.change(start, { target: { value: '320' } });
    expect(start).toHaveValue('320');
    await act(async () => expect(await projectEdits.flush('record:scenes:opening')).toBe(true));
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0]!
        .timeline.startMs,
    ).toBe(320);
    const saved = await saveActiveSaveUnit('record:scenes:opening');
    expect(saved.success).toBe(true);
    expect(native.save).toHaveBeenCalledWith(
      expect.any(String),
      expect.any(Number),
      'record:scenes:opening',
      expect.any(Object),
    );
  });

  it('stages an Event ID locally and renames only on blur, preserving raw invalid IDs', async () => {
    const project = loadTimelineScene();
    const native = admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    const id = screen.getByLabelText('Event ID');
    fireEvent.change(id, { target: { value: 'invalid id' } });
    fireEvent.blur(id);
    expect(id).toHaveValue('invalid id');
    expect(native.patch).not.toHaveBeenCalled();
    expect((await saveActiveSaveUnit('record:scenes:opening')).success).toBe(false);
    fireEvent.change(id, { target: { value: 'opening-renamed' } });
    fireEvent.blur(id);
    await waitFor(() => {
      const events = (useProjectStore.getState().document as typeof project).scenes.opening!.data
        .events;
      expect(events[0]?.id).toBe('opening-renamed');
    });
    expect(native.patch).toHaveBeenCalledTimes(1);
    expect(
      usePendingInputStore.getState().entriesBySaveUnitId['record:scenes:opening'],
    ).toBeUndefined();
  });

  it('preserves and exposes a native-rejected semantic Event rename for retry', async () => {
    const project = loadTimelineScene();
    const native = admitNativeRendererCommandFixture(project);
    const actualPatch = window.noveltea.nativeProjectPatch;
    vi.spyOn(window.noveltea, 'nativeProjectPatch').mockImplementationOnce(
      async (_id, revision) => ({
        accepted: false,
        error: 'Native rejected Scene identity',
        baseWorkingRevision: revision,
        workingRevision: revision,
        affectedSnapshots: {},
        dirtyOwnerUpdates: {},
        projectDirty: false,
        projectValid: true,
        diagnosticsGeneration: 0,
        projectDiagnostics: [],
        graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
        affectedRecords: [],
        diagnosticsAdded: [],
        diagnosticsRemoved: [],
      }),
    );
    render(<SceneEditor tab={tab} />);
    const id = screen.getByLabelText('Event ID');
    fireEvent.change(id, { target: { value: 'renamed' } });
    fireEvent.blur(id);
    await waitFor(() =>
      expect(screen.getByRole('alert')).toHaveTextContent('Native rejected Scene identity'),
    );
    expect(id).toHaveValue('renamed');
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0]!.id,
    ).toBe('opening-text');
    expect((await saveActiveSaveUnit('record:scenes:opening')).success).toBe(false);
    expect(useCommandStore.getState().nativeMutationFailure).toBeNull();
    fireEvent.focus(id);
    fireEvent.blur(id);
    await waitFor(() => {
      expect(
        (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0]!.id,
      ).toBe('renamed');
    });
    expect(native.patch).toHaveBeenCalledTimes(2);
    expect(actualPatch).toBeTypeOf('function');
  });

  it('keeps Scene name and independent Event label visible during a 1 second native acknowledgment', async () => {
    const project = loadTimelineScene();
    const held = holdFirstNativeProjectPatch();
    const view = render(<SceneEditor tab={tab} />);
    const name = screen.getByDisplayValue('Opening');
    fireEvent.change(name, { target: { value: 'Opening 1' } });
    expect(name).toHaveValue('Opening 1');
    await waitFor(() => expect(held.isHeld()).toBe(true));

    for (const text of ['Opening 12', 'Opening 123', 'Opening 12', 'Opening paste']) {
      fireEvent.change(name, { target: { value: text } });
      expect(name).toHaveValue(text);
    }
    (name as HTMLInputElement).setSelectionRange(3, 3);
    const label = screen.getByDisplayValue('Opening text');
    fireEvent.change(label, { target: { value: 'Updated scene event' } });
    expect(label).toHaveValue('Updated scene event');
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.displayName,
    ).toBe('Opening');
    await new Promise((resolve) => setTimeout(resolve, 1000));
    expect(name).toHaveValue('Opening paste');
    expect(label).toHaveValue('Updated scene event');
    expect((name as HTMLInputElement).selectionStart).toBe(3);

    await act(async () => held.release());
    await waitFor(() => {
      const current = (useProjectStore.getState().document as typeof project).scenes.opening!.data;
      expect(current.displayName).toBe('Opening paste');
      expect(current.events.find((step) => step.id === 'opening-text')?.label).toBe(
        'Updated scene event',
      );
    });
    const nativePaths = vi
      .mocked(window.noveltea.nativeProjectPatch)
      .mock.calls.flatMap((call) => call[2].map((patch) => patch.path));
    expect(nativePaths).toContain('/scenes/opening/data/events/0/label');
    expect(nativePaths).not.toContain('/scenes/opening/data/events');
    expect(name).toHaveValue('Opening paste');
    expect(label).toHaveValue('Updated scene event');
    expect((name as HTMLInputElement).selectionStart).toBe(3);
    expect(vi.mocked(window.noveltea.nativeProjectPatch).mock.calls.length).toBeLessThanOrEqual(4);
    view.unmount();
  }, 15000);

  it('shares Scene draft values between views and retains a failed native edit until retry', async () => {
    const project = loadTimelineScene();
    const originalPatch = window.noveltea.nativeProjectPatch;
    const rejected = vi.fn(async (...args: Parameters<typeof originalPatch>) => {
      if (rejected.mock.calls.length === 1)
        return {
          accepted: false,
          error: 'Scene patch rejected',
          baseWorkingRevision: args[1],
          workingRevision: args[1],
          affectedSnapshots: {},
          dirtyOwnerUpdates: {},
          projectDirty: false,
          projectValid: true,
          diagnosticsGeneration: 0,
          projectDiagnostics: [],
          graphProof: { graphGeneration: null, graphComplete: false, incompleteOwners: [] },
          affectedRecords: [],
          diagnosticsAdded: [],
          diagnosticsRemoved: [],
        };
      return originalPatch(...args);
    });
    Object.defineProperty(window.noveltea, 'nativeProjectPatch', {
      configurable: true,
      value: rejected,
    });
    render(<SceneEditor tab={tab} />);
    const name = screen.getByDisplayValue('Opening');
    fireEvent.change(name, { target: { value: 'Retry me' } });
    render(<SceneEditor tab={{ ...tab, id: 'scene-second-view' }} />);
    expect(screen.getAllByDisplayValue('Retry me')).toHaveLength(2);
    await waitFor(() =>
      expect(screen.getAllByText(/Scene patch rejected/u).length).toBeGreaterThan(0),
    );
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.displayName,
    ).toBe('Opening');
    fireEvent.click(screen.getAllByRole('button', { name: /retry/i })[0]!);
    await waitFor(() => {
      expect(
        (useProjectStore.getState().document as typeof project).scenes.opening!.data.displayName,
      ).toBe('Retry me');
    });
    expect(rejected).toHaveBeenCalledTimes(2);
  });
  it('edits a contract-driven Activity input and optional bounds through the Scene command boundary', async () => {
    const project = createAuthoringProject();
    project.scripts.controller = {
      id: 'controller',
      label: 'Controller script',
      data: {
        kind: 'script-module',
        source: { kind: 'project-file', path: 'scripts/bootstrap.lua' },
      },
    };
    project.stages.activity = {
      id: 'activity',
      label: 'Activity Stage',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [
          {
            id: 'controller',
            controller: {
              script: { $ref: { collection: 'scripts', id: 'controller' } },
              hudLayout: { $ref: { collection: 'layouts', id: 'puzzle-hud' } },
              activityContract: {
                inputs: { enabled: { type: 'boolean' } },
                outcomes: { complete: { payload: { type: 'boolean' } } },
                allowCancel: true,
              },
            },
          },
        ],
      },
    };
    const data = defaultSceneData('Opening');
    const activity = defaultSceneStep('run-stage-activity');
    activity.stage = { $ref: { collection: 'stages', id: 'activity' } };
    activity.inputs = { enabled: { literal: false } };
    activity.outcomes = { complete: { targetStepId: 'after' } };
    activity.onCancel = 'after';
    data.events = [activity, { ...defaultSceneStep('wait'), id: 'after' }];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    expect(screen.getByText('complete outcome branch')).toBeInTheDocument();
    expect(screen.getByText('Cancel branch')).toBeInTheDocument();
    expect(screen.getByText('Fault branch')).toBeInTheDocument();
    const read = () =>
      (useProjectStore.getState().document as typeof project).scenes.opening!.data.events[0];
    fireEvent.click(screen.getByRole('checkbox', { name: 'enabled' }));
    await waitFor(() => expect(read()).toMatchObject({ inputs: { enabled: { literal: true } } }));
    fireEvent.click(screen.getByRole('switch', { name: 'Custom viewport bounds' }));
    await waitFor(() =>
      expect(read()).toMatchObject({ bounds: { x: 0, y: 0, width: 1, height: 1 } }),
    );
    await act(async () => {
      expect((await useCommandStore.getState().undoAsync()).ok).toBe(true);
    });
    expect(read()).not.toHaveProperty('bounds');
    await act(async () => {
      expect((await useCommandStore.getState().redoAsync()).ok).toBe(true);
    });
    expect(read()).toMatchObject({ bounds: { width: 1, height: 1 } });
    // The Scene shows the Controller's Layout without storing its ID.
    expect(screen.getByText(/puzzle-hud/)).toBeInTheDocument();
    expect(screen.getByRole('button', { name: 'Open Layout' })).toBeInTheDocument();
    const showHud = screen.getByRole('switch', { name: 'Show HUD' });
    fireEvent.click(showHud);
    await waitFor(() => expect(read()).toMatchObject({ showHud: false }));
    expect(JSON.stringify(read())).not.toContain('puzzle-hud');
    fireEvent.click(showHud);
    await waitFor(() => expect(read()).not.toHaveProperty('showHud'));
  });

  it('renders strict scene data and keeps selection out of project data', async () => {
    const project = createAuthoringProject();
    project.scenes.opening = { id: 'opening', label: 'Opening', data: defaultSceneData('Opening') };
    admitNativeRendererCommandFixture(project);
    render(<SceneEditor tab={tab} />);
    expect(screen.getByTestId('scene-derived-preview')).toHaveAttribute(
      'data-kind',
      'scene-preview',
    );
    fireEvent.change(screen.getByDisplayValue('Opening'), { target: { value: 'Opening Scene' } });
    await waitFor(() =>
      expect(useProjectStore.getState().document).toMatchObject({
        scenes: { opening: { data: { displayName: 'Opening Scene' } } },
      }),
    );
    expect(
      (useProjectStore.getState().document as typeof project).scenes.opening!.data,
    ).not.toHaveProperty('preview');
  });

  it('uses the shared Gameplay Command editor for Scene mutation batches', () => {
    const project = createAuthoringProject();
    project.rooms.foyer = {
      id: 'foyer',
      label: 'Foyer',
      localProperties: [
        { id: 'locked', label: 'Locked', type: 'boolean', nullable: false, value: true },
      ],
      data: defaultRoomData('Foyer'),
    };
    const data = defaultSceneData('Opening');
    const step = defaultSceneStep('gameplay-effect-batch');
    step.operations = [
      {
        id: 'set-locked',
        kind: 'set-property',
        owner: { kind: 'room', room: { $ref: { collection: 'rooms', id: 'foyer' } } },
        propertyId: 'locked',
        value: false,
      },
    ];
    data.events = [step];
    project.scenes.opening = { id: 'opening', label: 'Opening', data };
    useProjectStore.getState().loadProjectDocument({
      document: project,
      projectPath: '/mock',
      projectFilePath: '/mock/project.yaml',
    });

    render(<SceneEditor tab={tab} />);

    expect(screen.getByText('Atomic Gameplay Commands')).toBeInTheDocument();
    expect(screen.getByDisplayValue('set-locked')).toBeInTheDocument();
    expect(screen.getByDisplayValue('locked')).toBeInTheDocument();
  });

  it('scrubs deterministically, updates active preview selection, and keeps playback state transient', () => {
    const project = loadTimelineScene();
    const authoredSceneBeforePlayback = structuredClone(project.scenes.opening!.data);

    render(<SceneEditor tab={tab} />);

    const slider = screen.getByRole('slider');
    fireEvent.change(slider, { target: { value: '150' } });
    expect(slider).toHaveValue('150');
    expect(screen.getByText('0.15s / 1.00s')).toBeInTheDocument();
    expect(screen.getByTestId('scene-derived-preview')).toHaveAttribute(
      'data-selected',
      'opening-text',
    );

    fireEvent.change(slider, { target: { value: '500' } });
    expect(slider).toHaveValue('500');
    expect(screen.getByText('0.50s / 1.00s')).toBeInTheDocument();
    expect(screen.getByTestId('scene-derived-preview')).toHaveAttribute(
      'data-selected',
      'overlapping-note',
    );

    expect((useProjectStore.getState().document as typeof project).scenes.opening!.data).toEqual(
      authoredSceneBeforePlayback,
    );
  });

  it('plays, pauses, and resets the timeline using controlled time without authoring mutations', () => {
    vi.useFakeTimers();
    const project = loadTimelineScene();
    const authoredSceneBeforePlayback = structuredClone(project.scenes.opening!.data);

    render(<SceneEditor tab={tab} />);

    const slider = screen.getByRole('slider');
    fireEvent.change(slider, { target: { value: '150' } });
    fireEvent.click(screen.getByRole('button', { name: 'Play' }));
    expect(screen.getByRole('button', { name: 'Pause' })).toBeInTheDocument();

    act(() => {
      vi.advanceTimersByTime(150);
    });
    expect(slider).toHaveValue('300');
    expect(screen.getByText('0.30s / 1.00s')).toBeInTheDocument();
    expect(screen.getByTestId('scene-derived-preview')).toHaveAttribute(
      'data-selected',
      'overlapping-note',
    );

    fireEvent.click(screen.getByRole('button', { name: 'Pause' }));
    act(() => {
      vi.advanceTimersByTime(250);
    });
    expect(slider).toHaveValue('300');
    expect(screen.getByText('0.30s / 1.00s')).toBeInTheDocument();

    fireEvent.click(screen.getByRole('button', { name: 'Reset' }));
    expect(screen.getByRole('button', { name: 'Play' })).toBeInTheDocument();
    expect(slider).toHaveValue('0');
    expect(screen.getByText('0.00s / 1.00s')).toBeInTheDocument();
    expect((useProjectStore.getState().document as typeof project).scenes.opening!.data).toEqual(
      authoredSceneBeforePlayback,
    );
  });
});
