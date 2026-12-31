import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  type SceneStepData,
} from '../../shared/project-schema/authoring-scenes';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import type { StageCameraStep } from '../editors/scenes/stage-camera-choices';
import { stageCameraEndpoints, stageCameraPreview } from '../editors/scenes/stage-camera-preview';

const address = (...terminal: string[]) => ({ compositionInstances: [], terminal });
const select = (id: string, fields: Partial<StageCameraStep> = {}) =>
  ({
    ...(defaultSceneStep('set-stage-camera') as StageCameraStep),
    id,
    owner: 'runtime-session',
    target: { slotId: 'main' },
    ...fields,
  }) as StageCameraStep;

function fixture(stageFields: object, events: SceneStepData[]) {
  const project = createAuthoringProject();
  const stage = { ...defaultStageData(), ...stageFields } as ReturnType<typeof defaultStageData>;
  project.stages.court = { id: 'court', label: 'Court', data: stage };
  project.sessionStages = [
    { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'court' } } },
  ];
  return { project, scene: { ...defaultSceneData('Opening'), events } };
}

const world = {
  space: 'world-3d',
  nodes: [
    { id: 'wide', camera: { projection: 'perspective-3d', fovDeg: 60 } },
    {
      id: 'rig',
      transform: { position: [10, 0, 0], rotationDeg: [0, 90, 0] },
      children: [
        {
          id: 'close',
          transform: { position: [0, 0, 4] },
          camera: { projection: 'perspective-3d', fovDeg: 40 },
        },
      ],
    },
    { id: 'plan', camera: { projection: 'orthographic-3d', verticalSize: 6 } },
  ],
  outputs: [{ camera: address('wide'), target: { kind: 'viewport' } }],
};

describe('Camera Selection blend preview', () => {
  it('blends world poses and lenses from the earlier steps', () => {
    const move = {
      ...defaultSceneStep('set-stage-transform'),
      id: 'move',
      owner: 'runtime-session',
      target: { slotId: 'main', address: address('rig') },
      set: { position: [20, 0, 0] },
      clear: [],
    } as unknown as SceneStepData;
    const blend = select('blend', { camera: address('rig', 'close') as never, durationMs: 100 });
    const { project, scene } = fixture(world, [move, blend]);
    const preview = stageCameraPreview(project, scene, blend)!;
    expect(preview.samples.map((sample) => sample.timeMs)).toEqual([0, 25, 50, 75, 100]);
    const [start, , middle, , end] = preview.samples.map((sample) => sample.view);
    expect(start).toEqual(preview.from);
    expect(start!.position).toEqual([0, 0, 0]);
    // The rig turns its child's local Z offset toward world X.
    expect(end!.position[0]).toBeCloseTo(24);
    expect(end!.position[2]).toBeCloseTo(0);
    expect(middle!.position[0]).toBeCloseTo(12);
    expect(middle!.rotationDeg[1]).toBeCloseTo(45);
    expect(middle!.lens).toEqual({ field: 'fovDeg', value: 50 });
  });

  it('lets a clear return to the layer underneath, and cuts between projections', () => {
    const visit = select('visit', {
      camera: address('plan') as never,
      selectionOwner: 'runtime-session',
    });
    const own = select('own', { camera: address('rig', 'close') as never });
    const { camera: _camera, ...rest } = select('clear', { clear: true, durationMs: 100 });
    const clear = rest as StageCameraStep;
    const { project, scene } = fixture(world, [visit, own, clear]);
    const endpoints = stageCameraEndpoints(project, scene, clear)!;
    expect(endpoints.from.lens.field).toBe('fovDeg');
    expect(endpoints.to.lens).toEqual({ field: 'verticalSize', value: 6 });
    expect(endpoints.issue).toBe('projection');
    const { samples } = stageCameraPreview(project, scene, clear)!;
    for (const sample of samples) expect(sample.view).toEqual(endpoints.to);
  });

  it('reports a blend that turns an unisolated clip', () => {
    const canvas = {
      space: 'canvas-2d',
      nodes: [
        { id: 'wide', camera: { projection: 'canvas-2d' } },
        {
          id: 'side',
          transform: { rotationDeg: [0, 0, 90] },
          camera: { projection: 'canvas-2d' },
        },
        { id: 'frame', compositing: { clip: { rect: [0, 0, 10, 10] } } },
      ],
      outputs: [{ camera: address('wide'), target: { kind: 'viewport' } }],
    };
    const blend = select('blend', { camera: address('side') as never, durationMs: 100 });
    const { project, scene } = fixture(canvas, [blend]);
    expect(stageCameraEndpoints(project, scene, blend)?.issue).toBe('clip');
    expect(stageCameraPreview(project, scene, blend)).toBeNull();
    // Both ends are aligned, so a cut is fine.
    expect(stageCameraEndpoints(project, scene, { ...blend, durationMs: 0 })?.issue).toBeNull();
  });
});
