import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneStepDataSchema,
  type SceneStepData,
} from '../../shared/project-schema/authoring-scenes';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import {
  initialCameraLens,
  stageLensFields,
  stageLensIssue,
  stageLensPreview,
  stageLensTargets,
  stageTargetLenses,
  type CameraLensStep,
} from '../editors/scenes/stage-lens-preview';
import type { StageTransformStep } from '../editors/scenes/stage-transform-preview';

const at = (node: string) => ({
  owner: 'runtime-session' as const,
  target: { slotId: 'main', address: { compositionInstances: [], terminal: [node] } },
});
const { clear: _clear, ...base } = defaultSceneStep('set-camera-lens') as CameraLensStep;
const lens = (fields: Partial<CameraLensStep>): CameraLensStep => ({
  ...base,
  ...at('eye'),
  ...fields,
});
const move = (fields: Partial<StageTransformStep>): StageTransformStep => ({
  ...(defaultSceneStep('set-stage-transform') as StageTransformStep),
  ...at('eye'),
  set: {},
  ...fields,
});

function fixture(events: SceneStepData[]) {
  const project = createAuthoringProject();
  const stage = defaultStageData();
  stage.space = 'world-3d';
  stage.nodes = [
    { id: 'prop' },
    { id: 'eye', camera: { projection: 'perspective-3d', fovDeg: 50 } },
    { id: 'iso', camera: { projection: 'orthographic-3d' } },
  ];
  project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
  project.sessionStages = [
    { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
  ];
  return { project, scene: { ...defaultSceneData('Opening'), events } };
}

describe('Camera lens steps', () => {
  it.each([
    ['nothing', lens({})],
    ['both set and clear', lens({ set: { fovDeg: 40 }, clear: true })],
    ['two values', lens({ set: { fovDeg: 40, zoom: 1 } })],
    ['no value', lens({ set: {} })],
    ['a flat field of view', lens({ set: { fovDeg: 180 } })],
    ['a zero zoom', lens({ set: { zoom: 0 } })],
    ['two values with a transform', move({ set: { lens: { fovDeg: 40, zoom: 1 } } })],
    ['a set and cleared lens', move({ set: { lens: { fovDeg: 40 } }, clear: ['lens'] })],
  ])('rejects %s', (_name, step) => {
    expect(sceneStepDataSchema.safeParse(step).success).toBe(false);
  });

  it('accepts each form and starts from the authored lens of the first Camera', () => {
    const { project, scene } = fixture([]);
    const added = initialCameraLens(
      project,
      scene,
      defaultSceneStep('set-camera-lens') as CameraLensStep,
    );
    expect(added).toMatchObject({ ...at('eye'), set: { fovDeg: 50 } });
    for (const step of [
      added,
      defaultSceneStep('set-camera-lens'),
      move({ set: { position: [0, 0, 1], lens: { fovDeg: 40 } } }),
      move({ resetAll: true, clear: ['lens'] }),
    ])
      expect(sceneStepDataSchema.safeParse(step).success).toBe(true);
  });

  it('offers and accepts only what the target projection uses', () => {
    const { project, scene } = fixture([]);
    expect([...stageLensTargets(project, scene, 'runtime-session').keys()]).toEqual([
      'main / eye',
      'main / iso',
    ]);
    const check = (step: CameraLensStep | StageTransformStep) => {
      const lenses = stageTargetLenses(project, scene, step);
      return [stageLensFields(lenses).join(), stageLensIssue(lenses, step)];
    };
    expect(check(lens({ set: { fovDeg: 40 } }))).toEqual(['fovDeg', null]);
    expect(check(lens({ set: { zoom: 2 } }))).toEqual(['fovDeg', 'projection']);
    expect(check(lens({ set: { fovDeg: 200 } }))).toEqual(['fovDeg', 'range']);
    expect(check(lens({ ...at('iso'), clear: true }))).toEqual(['verticalSize', null]);
    expect(check(move({ ...at('prop'), clear: ['lens'] }))).toEqual(['', 'notCamera']);
    expect(check(move({ ...at('prop'), resetAll: true }))).toEqual(['', null]);
    // Only Lua fills this slot, so nothing is known.
    expect(check(lens({ ...at('gone'), set: { zoom: 2 } }))).toEqual([
      'zoom,fovDeg,verticalSize',
      null,
    ]);
  });

  it('samples both step types from the earlier ones, the same way each time', () => {
    const first = lens({ id: 'first', set: { fovDeg: 30 } });
    const reset = move({ id: 'reset', resetAll: true });
    const dolly = move({
      id: 'dolly',
      set: { position: [0, 0, 2], lens: { fovDeg: 70 } },
      durationMs: 100,
      easing: 'ease-in',
    });
    const release = lens({ id: 'release', clear: true });
    const { project, scene } = fixture([first, reset, dolly, release]);
    const preview = stageLensPreview(project, scene, dolly);
    expect(preview?.samples.map((sample) => sample.lens.value)).toEqual([30, 32.5, 40, 52.5, 70]);
    expect(stageLensPreview(project, scene, dolly)).toEqual(preview);
    expect(stageLensPreview(project, scene, release)).toMatchObject({
      from: { value: 70 },
      to: { field: 'fovDeg', value: 50 },
    });
    expect(stageLensPreview(project, scene, lens({ set: { zoom: 2 } }))).toBeNull();
  });
});
