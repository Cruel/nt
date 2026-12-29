import { describe, expect, it } from 'vite-plus/test';
import {
  animatableField,
  animateProblem,
  animateTrackChoices,
  fittingShapes,
  planAddToTrack,
  planAnimate,
  planLocalCopy,
  planSaveReusable,
} from '@/editors/stages/motion-animate';
import type { InlineTrack } from '@/editors/stages/motion-track-editing';
import type { ParameterOwner } from '@/editors/stages/parameter-control';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../shared/project-schema/authoring-spatial';

const lampRef = { $ref: { collection: 'compositions' as const, id: 'lamp' } };

function owner(node: Partial<StageNodeData>, extra: Partial<ParameterOwner> = {}): ParameterOwner {
  const project = createAuthoringProject();
  project.compositions.inner = {
    id: 'inner',
    label: 'Inner',
    data: {
      kind: 'composition',
      inputs: { rate: { type: 'number', default: 1 } },
      nodes: [
        {
          id: 'box',
          motion: [{ id: 'spin', track: { kind: 'inline', id: 'spin' } }],
          bindings: { 'motion.spin.playbackRate': 'rate' },
        },
      ],
    },
  };
  project.compositions.lamp = {
    id: 'lamp',
    label: 'Lamp',
    data: {
      kind: 'composition',
      inputs: {
        power: { type: 'number', default: 0.5, min: 0, max: 1 },
        offset: { type: 'vec2', default: [1, 2] },
        glow: { type: 'color', default: '#ff000080' },
        count: { type: 'integer', default: 1 },
        speed: { type: 'number', default: 1 },
      },
      nodes: [
        {
          id: 'nested',
          composition: { $ref: { collection: 'compositions', id: 'inner' } },
          bindings: { 'inputs.rate': 'speed' },
        },
      ],
    },
  };
  const full = { id: 'lamp', ...node } as StageNodeData;
  return {
    project,
    node: full,
    nodePath: [full.id],
    nodes: [full],
    motionTracks: [],
    space: 'canvas-2d',
    ...extra,
  };
}

const track = (id: string, target: 'self' | string[], extra: Partial<InlineTrack> = {}) =>
  ({
    id,
    durationMs: 1000,
    loop: 'loop',
    root: {
      type: 'keyframes',
      durationMs: 1000,
      target,
      property: 'position',
      frames: [{ timeMs: 0, value: [1, 2, 3] }],
    },
    ...extra,
  }) as InlineTrack;
const plays = (...ids: string[]): Pick<StageNodeData, 'motion'> => ({
  motion: ids.map((id) => ({ id, track: { kind: 'inline', id } })),
});

const mount = { composition: lampRef } as Partial<StageNodeData>;
const light = { light: { kind: 'hemisphere' } } as unknown as Partial<StageNodeData>;
const emissive = {
  compositing: { emission: { tint: '#ff0000' } },
} as unknown as Partial<StageNodeData>;
const literal = (type: string, value: unknown) => ({ type, source: { kind: 'literal', value } });

describe('animating a field', () => {
  it.each([
    [{}, 'transform.position', [4, 5, 0], [4, 5, 0], ['keyframes', 'sway']],
    [{}, 'transform.scale', [2, 2, 1], [2, 2, 1], ['keyframes', 'pulse']],
    [{}, 'transform.pivot', [0, 0, 0], [0, 0, 0], ['keyframes']],
    [{}, 'visible', false, false, ['keyframes', 'flicker']],
    [{}, 'text.reveal', 1, 1, ['keyframes', 'pulse', 'flicker']],
    [light, 'light.skyColor', '#ff0000', '#ff0000', ['keyframes', 'pulse', 'flicker']],
    [
      emissive,
      'compositing.emission.tint',
      '#ff0000',
      [1, 0, 0],
      ['keyframes', 'pulse', 'flicker'],
    ],
    [mount, 'inputs.power', 0.5, 0.5, ['keyframes', 'pulse', 'flicker', 'sway']],
    [mount, 'inputs.offset', [1, 2], [1, 2], ['keyframes']],
    [
      mount,
      'inputs.glow',
      '#ff000080',
      { r: 1, g: 0, b: 0, a: 128 / 255 },
      ['keyframes', 'pulse', 'flicker'],
    ],
    [
      {},
      'materialApplication.parameters.glow',
      literal('float', 0),
      0,
      ['keyframes', 'pulse', 'flicker'],
    ],
    [
      {},
      'materialApplication.parameters.tile',
      literal('vec4', [1, 2, 3, 4]),
      [1, 2, 3, 4],
      ['keyframes'],
    ],
  ] as const)(
    'starts %o %s from its current value in every shape',
    (node, path, shown, start, shapes) => {
      const from = owner(structuredClone(node) as Partial<StageNodeData>);
      const field = animatableField(from, path, structuredClone(shown))!;
      expect(fittingShapes(field, from.space)).toEqual(shapes);
      for (const shape of shapes) {
        const plan = planAnimate(from, path, field, shape);
        const made = plan.motionTracks[0]!;
        if (made.root.type !== 'keyframes') throw new Error('Expected keyframes.');
        expect(made.root.frames[0]).toMatchObject({ timeMs: 0, value: start });
        // The loop must close on the value it starts from.
        expect(made.root.frames.at(-1)!.value).toEqual(start);
        expect(made).toMatchObject({ loop: 'loop', root: { target: ['lamp'] } });
        expect(plan.motion).toEqual([{ id: made.id, track: { kind: 'inline', id: made.id } }]);
        expect(plan.lane).toEqual({ track: made.id, path: [] });
      }
    },
  );

  it('skips fields and inputs that no track can write', () => {
    const from = owner(mount);
    for (const [path, value] of [
      ['visual.tint', '#ffffff'],
      ['light.enabled', true],
      ['audioSource.playing', true],
      ['inputs.count', 1],
      // Reaches a playback rate through a nested mount.
      ['inputs.speed', 1],
      ['materialApplication.parameters.ramp', literal('curve', [])],
      ['materialApplication.parameters.steps', literal('int', 2)],
      ['materialApplication.material', 'm'],
      ['motion.spin.playbackRate', 1],
    ] as const)
      expect(animatableField(from, path, value), path).toBeNull();
  });

  it('names each track after its Node and field without repeating an ID', () => {
    const from = owner(plays('lamp-rotation'), { motionTracks: [track('lamp-rotation-2', ['x'])] });
    const field = animatableField(from, 'transform.rotationDeg', [0, 0, 0])!;
    expect(planAnimate(from, 'transform.rotationDeg', field, 'sway').lane.track).toBe(
      'lamp-rotation-3',
    );
  });

  it('refuses a ninth entry and a second replace track, including a catalog track above', () => {
    expect(animateProblem(owner(plays(...'abcdefgh'.split(''))), 'transform.position')).toBe(
      'full',
    );
    const taken = owner(plays('move'), { motionTracks: [track('move', ['lamp'])] });
    expect(animateProblem(taken, 'transform.position')).toBe('conflict');
    expect(animateProblem(taken, 'transform.scale')).toBeNull();
    const field = animatableField(taken, 'transform.position', [0, 0, 0])!;
    expect(() => planAnimate(taken, 'transform.position', field, 'keyframes')).toThrow();

    const child = { id: 'bulb' } as StageNodeData;
    const rig = {
      id: 'rig',
      children: [child],
      motion: [
        {
          id: 'm',
          track: { kind: 'record', track: { $ref: { collection: 'motion-tracks', id: 'shake' } } },
        },
      ],
    } as StageNodeData;
    const nested = owner({}, { node: child, nodePath: ['rig', 'bulb'], nodes: [rig] });
    const { id: _id, ...data } = track('shake', ['bulb']);
    nested.project['motion-tracks'].shake = {
      id: 'shake',
      label: 'Shake',
      data: { kind: 'motion-track', ...data },
    };
    expect(animateProblem(nested, 'transform.position')).toBe('conflict');
  });

  it('adds a lane to a played inline track, neutral when that track is additive', () => {
    const from = owner(plays('move', 'shake'), {
      motionTracks: [
        track('move', ['lamp']),
        track('shake', ['lamp'], { blend: 'additive' }),
        track('unused', ['lamp']),
      ],
    });
    const scale = animatableField(from, 'transform.scale', [2, 2, 1])!;
    const plan = planAddToTrack(from, 'transform.scale', scale, 'move');
    expect(plan.lane).toEqual({ track: 'move', path: [1] });
    expect(plan.motion).toBe(from.node.motion);
    expect(plan.motionTracks[0]!.root).toMatchObject({
      type: 'parallel',
      children: [{ property: 'position' }, { property: 'scale', frames: [{ value: [2, 2, 1] }] }],
    });
    expect(
      planAddToTrack(from, 'transform.scale', scale, 'shake').motionTracks[1]!.root,
    ).toMatchObject({ children: [{}, { frames: [{ value: [1, 1, 1] }] }] });
    expect(animateTrackChoices(from, 'visible', animatableField(from, 'visible', true)!)).toEqual([
      { id: 'move', problem: null },
      { id: 'shake', problem: 'additive' },
    ]);
    const position = animatableField(from, 'transform.position', [0, 0, 0])!;
    expect(
      animateTrackChoices(from, 'transform.position', position).map((item) => item.problem),
    ).toEqual(['conflict', 'conflict']);
  });
});

describe('converting a track', () => {
  it('moves an inline track to the catalog and back with the same targets', () => {
    const child = { id: 'bulb' } as StageNodeData;
    const root = {
      type: 'stagger' as const,
      durationMs: 1000,
      stepMs: 0,
      targets: [['lamp'], ['lamp', 'bulb']],
      children: [track('x', ['lamp']).root],
    };
    const from = owner(
      { ...plays('move'), children: [child] },
      { motionTracks: [track('move', ['lamp'], { root })] },
    );
    const saved = planSaveReusable(from, 'move');
    if (typeof saved === 'string') throw new Error(saved);
    expect(saved.motionTracks).toEqual([]);
    expect(saved.record).toMatchObject({
      id: 'move',
      data: { loop: 'loop', root: { targets: ['self', ['bulb']], children: [{ target: 'self' }] } },
    });
    from.project['motion-tracks'].move = { id: 'move', label: 'Move', data: saved.record!.data };
    const node = { ...from.node, motion: saved.motion };
    const copied = planLocalCopy({ ...from, node, nodes: [node], motionTracks: [] }, 'move');
    if (typeof copied === 'string') throw new Error(copied);
    expect(copied.motionTracks).toEqual(from.motionTracks);
    expect(copied.motion).toEqual(from.node.motion);
    expect(copied.record).toBeUndefined();
    const childless = { ...node, children: [] };
    expect(planLocalCopy({ ...from, node: childless, nodes: [childless] }, 'move')).toBe('target');
  });

  it('keeps an inline track that something else plays, and explains what cannot move', () => {
    const other = { id: 'other', ...plays('move') } as StageNodeData;
    const from = owner(plays('move', 'far', 'typed'), {
      motionTracks: [
        track('move', ['lamp']),
        track('far', ['other']),
        track('typed', ['lamp'], {
          loop: 'once',
          markers: [{ timeMs: 0, name: 'm', signal: { name: 'done', payload: {} } }],
        }),
      ],
    });
    const shared = planSaveReusable({ ...from, nodes: [from.node, other] }, 'move');
    if (typeof shared === 'string') throw new Error(shared);
    expect(shared.motionTracks.map((item) => item.id)).toContain('move');
    expect(planSaveReusable(from, 'far')).toBe('outside');
    expect(planSaveReusable(from, 'typed')).toBe('signal');
  });
});
