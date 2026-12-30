import { describe, expect, it } from 'vite-plus/test';
import {
  authoredParameter,
  evaluateResponseMapping,
  mappingProblem,
  parameterPatch,
  parameterState,
  reactiveDriversWith,
  type ParameterOwner,
} from '@/editors/stages/parameter-control';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../shared/project-schema/authoring-spatial';

function owner(node: StageNodeData, extra: Partial<ParameterOwner> = {}): ParameterOwner {
  return {
    project: createAuthoringProject(),
    node,
    nodePath: [node.id],
    nodes: [node],
    motionTracks: [],
    ...extra,
  };
}

const sway: StageNodeData = {
  id: 'cloth',
  deformation: { kind: 'sway', amplitude: 4 },
} as StageNodeData;

describe('parameter control', () => {
  it('evaluates mappings like the engine: clamped, inverted and curved', () => {
    const mapping = {
      input: 'wind',
      from: [0, 10] as [number, number],
      to: [14, 2] as [number, number],
    };
    expect(evaluateResponseMapping(mapping, 5)).toBe(8);
    expect(evaluateResponseMapping(mapping, 99)).toBe(2);
    const curve = [
      { t: 0, value: 0, mode: 'smooth' as const },
      { t: 1, value: 1, mode: 'linear' as const },
    ];
    expect(evaluateResponseMapping({ ...mapping, to: [0, 1], curve }, 2.5)).toBe(0.15625);
    expect(evaluateResponseMapping({ ...mapping, from: [1, 1] }, 1)).toBeUndefined();
  });

  it.each([
    ['deformation.sway.amplitude', { input: 'w', from: [0, 1], to: [0, 5] }, null],
    ['motion.sway.playbackRate', { input: 'w', from: [0, 1], to: [0, 1] }, 'domain'],
    ['motion.sway.playbackRate', { input: 'w', from: [0, 1], to: [1, 65] }, 'domain'],
    ['deformation.sway.amplitude', { input: 'w', from: [1, 0], to: [0, 5] }, 'range'],
    ['deformation.sway.frequency', { input: 'w', from: [0, 1], to: [1, -1] }, 'domain'],
    ['deformation.sway.anchor', { input: 'w', from: [0, 1], to: [0, 1] }, 'domain'],
    [
      'transform.scale',
      {
        input: 'w',
        from: [0, 1],
        to: [
          [1, 1],
          [-1, 1],
        ],
      },
      'zero',
    ],
  ] as const)('checks both endpoints of a mapping on %s', (path, mapping, problem) => {
    expect(mappingProblem(owner(sway), path, structuredClone(mapping) as never)).toBe(problem);
  });

  it('keeps sibling values when a field is set, bound or reset', () => {
    const path = 'deformation.sway.frequency';
    expect(parameterPatch(sway, path, { value: 2 })).toEqual({
      deformation: { kind: 'sway', amplitude: 4, frequency: 2 },
    });
    expect(parameterPatch(sway, path, { binding: 'wind' })).toEqual({
      bindings: { [path]: 'wind' },
    });
    expect(parameterPatch(sway, 'deformation.sway.amplitude', {})).toEqual({
      deformation: { kind: 'sway' },
    });
  });

  it('names the strongest source first, including tracks carried by another Node', () => {
    const path = 'transform.position';
    const node: StageNodeData = {
      id: 'cloth',
      bindings: { [path]: 'offset' },
      reactiveDrivers: reactiveDriversWith({ id: 'cloth' }, path)!,
    };
    const bearer: StageNodeData = {
      id: 'rig',
      motion: [
        { id: 'a', track: { kind: 'inline', id: 'move' } },
        { id: 'b', track: { kind: 'inline', id: 'shake' } },
        { id: 'off', enabled: false, track: { kind: 'inline', id: 'idle' } },
      ],
    };
    const root = {
      type: 'oscillate' as const,
      durationMs: 1000,
      target: ['cloth'],
      kind: 'horizontal' as const,
      amplitude: 1,
      periodMs: 1000,
    };
    const state = parameterState(
      owner(node, {
        nodes: [node, bearer],
        motionTracks: [
          { id: 'move', durationMs: 1000, root },
          { id: 'shake', durationMs: 1000, root, blend: 'additive' },
          { id: 'idle', durationMs: 1000, root },
        ],
        composition: {
          inputs: { offset: { type: 'vec2', default: [1, 2] } },
          testInputs: { offset: [8, 9] },
        },
      }),
      path,
    );
    expect(state.bound).toEqual([8, 9, 0]);
    expect(state.sources).toEqual([
      { kind: 'track', track: 'move' },
      { kind: 'additive-track', track: 'shake' },
      { kind: 'driver' },
    ]);
  });

  it('shows and unbinds a value in the shape that each field stores', () => {
    const ref = (collection: 'assets' | 'animations' | 'motion-tracks', id: string) => ({
      $ref: { collection, id },
    });
    const node = {
      id: 'n',
      visual: { kind: 'image', image: ref('assets', 'old') },
      text: { content: { source: { kind: 'inline', text: '' }, markup: 'active-text' } },
      mesh: {
        materialApplication: {
          parameters: {
            'u.tint': { type: 'color', source: { kind: 'standard-facet', facet: 'paint-width' } },
          },
          textures: {},
        },
      },
      model: { asset: ref('assets', 'hero') },
      motion: [{ id: 'idle' }, { id: 'other' }],
    } as unknown as StageNodeData;
    const cases: [string, unknown, unknown, Partial<Record<string, unknown>>][] = [
      [
        'visual.source',
        ref('animations', 'walk'),
        {
          kind: 'animation',
          animation: ref('animations', 'walk'),
          motionId: null,
          playback: null,
        },
        {},
      ],
      ['text.content', 'Hi', { source: { kind: 'inline', text: 'Hi' }, markup: 'plain' }, {}],
      ['text.style', { kind: 'text-style', id: 'big' }, 'big', {}],
      ['visual.tint', '#ff000080', '#ff000080', { visualColor: '#ff000080' }],
      ['model.morphWeight.a.b', 0.5, 0.5, { model: { morphWeights: { 'a.b': 0.5 } } }],
      [
        'motion.idle.track',
        ref('motion-tracks', 'sway'),
        { kind: 'record', track: ref('motion-tracks', 'sway') },
        {
          motion: [
            { id: 'idle', track: { kind: 'record', track: ref('motion-tracks', 'sway') } },
            { id: 'other' },
          ],
        },
      ],
      [
        'materialApplication.parameters.u.tint',
        '#ff0000',
        { type: 'color', source: { kind: 'literal', value: { r: 1, g: 0, b: 0, a: 1 } } },
        {},
      ],
    ];
    for (const [path, input, stored, patch] of cases) {
      const bound = { ...node, bindings: { [path]: 'in' } };
      const state = parameterState(
        owner(bound, {
          composition: {
            inputs: { in: { type: 'string', default: '' } },
            testInputs: { in: input as string },
          },
        }),
        path,
      );
      expect(state.bound, path).toEqual(stored);
      const unbound = parameterPatch(bound, path, { value: stored });
      expect(unbound).toMatchObject(patch);
      expect(unbound.bindings).toBeUndefined();
      expect(authoredParameter({ ...bound, ...unbound }, path), path).toEqual(stored);
    }
  });

  it('mixes mapped colors and keeps Light colors opaque', () => {
    const mapping = (end: string) => ({
      input: 'w',
      from: [0, 1] as [number, number],
      to: ['#000000', end] as [string, string],
    });
    expect(evaluateResponseMapping(mapping('#ff0080'), 0.5)).toBe('#800040');
    expect(mappingProblem(owner(sway), 'light.color', mapping('#ff008080'))).toBe('alpha');
    expect(mappingProblem(owner(sway), 'visual.tint', mapping('#ff008080'))).toBeNull();
  });
});
