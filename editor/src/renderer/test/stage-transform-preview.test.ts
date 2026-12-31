import { describe, expect, it } from 'vite-plus/test';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import {
  defaultSceneData,
  defaultSceneStep,
  sceneStepDataSchema,
} from '../../shared/project-schema/authoring-scenes';
import { defaultStageData } from '../../shared/project-schema/authoring-spatial';
import {
  sampleStageTransform,
  stageTransformContext,
  stageTransformIssues,
  stageTransformEndpoints,
  stageTransformPreview,
  type StageTransformStep,
} from '../editors/scenes/stage-transform-preview';

const step = (fields: Partial<StageTransformStep>): StageTransformStep => ({
  ...(defaultSceneStep('set-stage-transform') as StageTransformStep),
  owner: 'runtime-session',
  target: { slotId: 'main', address: { compositionInstances: [], terminal: ['prop'] } },
  set: {},
  ...fields,
});

function fixture(events: StageTransformStep[]) {
  const project = createAuthoringProject();
  const stage = defaultStageData();
  stage.nodes = [{ id: 'prop', transform: { position: [1, 2, 3], scale: [2, 2, 2] } }];
  project.stages.wall = { id: 'wall', label: 'Wall', data: stage };
  project.sessionStages = [
    { slotId: 'main', stage: { $ref: { collection: 'stages', id: 'wall' } } },
  ];
  return { project, scene: { ...defaultSceneData('Opening'), events } };
}

describe('set-stage-transform', () => {
  it.each([
    ['nothing', {}],
    ['a duplicate clear', { clear: ['scale', 'scale'] }],
    ['a set and cleared channel', { set: { rotationDeg: [0, 0, 1] }, clear: ['rotation'] }],
    ['a partial vector', { set: { position: [1, 2] } }],
    ['an unknown channel', { set: { pivot: [0, 0, 0] } }],
    [
      'a private Node',
      {
        resetAll: true,
        target: { slotId: 'main', address: { compositionInstances: [['a']], terminal: ['b'] } },
      },
    ],
  ])('rejects %s', (_name, fields) => {
    expect(sceneStepDataSchema.safeParse({ ...step({}), ...fields }).success).toBe(false);
  });

  it('accepts a reset with an explicit value and fills the defaults', () => {
    const {
      clear: _c,
      durationMs: _d,
      easing: _e,
      clock: _k,
      skippable: _s,
      await: _a,
      ...sparse
    } = step({ resetAll: true, set: { position: [0, 0, 0] } });
    expect(sceneStepDataSchema.parse(sparse)).toEqual(
      step({ resetAll: true, set: { position: [0, 0, 0] } }),
    );
  });

  it('samples from the earlier steps, and the same time gives the same pose', () => {
    const first = step({ id: 'first', set: { position: [5, 2, 3], scale: [1, 1, 1] } });
    const second = step({
      id: 'second',
      resetAll: true,
      set: { rotationDeg: [0, 90, 0] },
      durationMs: 1000,
      easing: 'ease-in',
    });
    const { project, scene } = fixture([first, second]);
    const context = stageTransformContext(project, scene, second)!;
    const endpoints = stageTransformEndpoints(scene, second, context);
    expect(endpoints).toEqual({
      from: { position: [5, 2, 3], rotationDeg: [0, 0, 0], scale: [1, 1, 1] },
      to: { position: [1, 2, 3], rotationDeg: [0, 90, 0], scale: [2, 2, 2] },
    });
    const half = sampleStageTransform(endpoints, second, 500);
    expect(half.position).toEqual([4, 2, 3]);
    expect(half.scale).toEqual([1.25, 1.25, 1.25]);
    expect(half.rotationDeg[1]).toBeCloseTo(22.5);
    expect(stageTransformPreview(project, scene, second)).toEqual(
      stageTransformPreview(project, scene, second),
    );
    expect(stageTransformPreview(project, scene, second)?.samples.map((s) => s.timeMs)).toEqual([
      0, 250, 500, 750, 1000,
    ]);
  });

  it('turns the short way and reports a scale through zero only when it eases', () => {
    const turn = step({ set: { rotationDeg: [0, 0, 350], scale: [-1, 1, 1] }, durationMs: 100 });
    const { project, scene } = fixture([turn]);
    const context = stageTransformContext(project, scene, turn)!;
    const endpoints = stageTransformEndpoints(scene, turn, context);
    expect(sampleStageTransform(endpoints, turn, 50).rotationDeg[2]).toBeCloseTo(-5);
    expect(stageTransformIssues(context, turn, endpoints)).toEqual([
      { channel: 'scale', code: 'scaleCrossesZero' },
    ]);
    expect(stageTransformIssues(context, { ...turn, durationMs: 0 }, endpoints)).toEqual([]);
  });

  it('has no preview without one known target', () => {
    const lost = step({
      set: { position: [0, 0, 0] },
      target: { slotId: 'main', address: { compositionInstances: [], terminal: ['gone'] } },
    });
    const { project, scene } = fixture([lost]);
    expect(stageTransformPreview(project, scene, lost)).toBeNull();
  });
});
