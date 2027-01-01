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
    [
      'two rotation sources',
      { set: { rotationDeg: [0, 0, 1], lookAt: { worldPoint: [0, 0, 0] } } },
    ],
    [
      'an aim with a cleared rotation',
      { set: { lookAt: { worldPoint: [0, 0, 0] } }, clear: ['rotation'] },
    ],
    ['an aim without a target', { set: { lookAt: {} } }],
    [
      'an aim with two targets',
      {
        set: {
          lookAt: { worldPoint: [0, 0, 0], node: { compositionInstances: [], terminal: ['a'] } },
        },
      },
    ],
    ['an offset from a point', { set: { lookAt: { worldPoint: [0, 0, 0], offset: [0, 1, 0] } } }],
    ['a zero up', { set: { lookAt: { worldPoint: [0, 0, 0], up: [0, 0, 0] } } }],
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

  const node = (...terminal: string[]) => ({ compositionInstances: [], terminal });
  const aimFixture = (events: StageTransformStep[]) => {
    const made = fixture(events);
    made.project.stages.wall!.data.space = 'world-3d';
    made.project.stages.wall!.data.nodes = [
      {
        id: 'rig',
        transform: { position: [1, 0, 0], rotationDeg: [0, 30, 0], scale: [-2, 1, 3] },
        children: [{ id: 'lens', transform: { position: [0, 1, 4] } }],
      },
      {
        id: 'judge',
        transform: {
          position: [3, 0, -2],
          rotationDeg: [0, 90, 0],
          scale: [2, 2, 2],
          pivot: [0, 1, 0],
        },
      },
    ];
    return made;
  };
  const endpointsOf = (events: StageTransformStep[]) => {
    const { project, scene } = aimFixture(events);
    const last = events.at(-1)!;
    const context = stageTransformContext(project, scene, last)!;
    const endpoints = stageTransformEndpoints(scene, last, context);
    return { endpoints, issues: stageTransformIssues(context, last, endpoints) };
  };
  const lens = { slotId: 'main', address: node('rig', 'lens') };
  const judge = { slotId: 'main', address: node('judge') };

  it('aims at the settled target from the destination', () => {
    const leave = step({ id: 'leave', target: judge, set: { position: [5, 1, -2] } });
    const face = { node: node('judge'), offset: [0, 1.5, 1], up: [0, 1, 0] } as const;
    const at = (lookAt: object) =>
      endpointsOf([
        leave,
        step({ id: 'aim', target: lens, set: { position: [1, 2, 3], lookAt: lookAt as never } }),
      ]).endpoints;
    const byNode = at(face);
    expect(byNode.problem).toBeUndefined();
    // The offset turns and scales with the target, so both name the same world point.
    at({ worldPoint: [7, 4, -2], up: [0, 1, 0] }).to.rotationDeg.forEach((value, index) =>
      expect(byNode.to.rotationDeg[index]).toBeCloseTo(value, 5),
    );
    // Without a parent the angles are easy to check: straight along +X from the origin.
    const plain = endpointsOf([
      step({
        target: { slotId: 'main', address: node('rig') },
        set: {
          position: [0, 0, 0],
          lookAt: { worldPoint: [5, 0, 0], up: [0, 1, 0] },
        },
        clear: ['scale'],
      }),
    ]).endpoints;
    // The rig keeps its mirrored X scale, which does not change where -Z points.
    [0, -90, 0].forEach((value, index) => expect(plain.to.rotationDeg[index]).toBeCloseTo(value));
  });

  it('aims a Node with a pivot from that pivot', () => {
    const { endpoints, issues } = endpointsOf([
      step({
        target: judge,
        set: { position: [2, 1, 0], lookAt: { worldPoint: [7, 1, 0], up: [0, 1, 0] } },
      }),
    ]);
    expect(issues).toEqual([]);
    [0, -90, 0].forEach((value, index) =>
      expect(endpoints.to.rotationDeg[index]).toBeCloseTo(value),
    );
  });

  it.each([
    ['aimCoincident', lens, { position: [0, 0, 0], lookAt: { worldPoint: [1, 0, 0] } }],
    ['aimCollinearUp', lens, { position: [0, 0, 0], lookAt: { worldPoint: [1, 5, 0] } }],
    [
      'aimOwnSubtree',
      { slotId: 'main', address: node('rig') },
      { lookAt: { node: node('rig', 'lens') } },
    ],
    ['aimMissingTarget', lens, { lookAt: { node: node('gone') } }],
  ])('reports %s next to the rotation', (code, target, set) => {
    const { lookAt, ...rest } = set as { lookAt: object };
    const { endpoints, issues } = endpointsOf([
      step({ target, set: { ...rest, lookAt: { up: [0, 1, 0], ...lookAt } as never } }),
    ]);
    expect(endpoints.problem).toBe(code);
    expect(issues).toContainEqual({ channel: 'rotationDeg', code });
  });
});
