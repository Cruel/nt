import { describe, expect, it } from 'vite-plus/test';
import {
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
          { id: 'move', root },
          { id: 'shake', root, blend: 'additive' },
          { id: 'idle', root },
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
});
