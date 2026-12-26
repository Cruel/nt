import { describe, expect, it } from 'vite-plus/test';
import { directStageTransforms } from '@/preview/stage-transform-delta';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { isViewportTransform } from '../../shared/preview-protocol';

describe('Canvas Pivot Edit transform contract', () => {
  it('admits only the compensated pair or a single sparse transform field', () => {
    const position = [3, 5, 0];
    const pivot = [1, 2, 0];
    expect(isViewportTransform({ position, pivot })).toBe(true);
    expect(isViewportTransform({ pivot })).toBe(true);
    expect(isViewportTransform({ position })).toBe(true);
    expect(isViewportTransform({ position, rotationDeg: [0, 0, 90] })).toBe(false);
    expect(isViewportTransform({ pivot, scale: [2, 2, 1] })).toBe(false);
    expect(isViewportTransform({ position, pivot, scale: [2, 2, 1] })).toBe(false);
    expect(isViewportTransform({ position, pivot: [0, NaN, 0] })).toBe(false);
  });

  it('coalesces compensated position and pivot paths into one certified direct transform', () => {
    const project = createAuthoringProject({ id: 'pivot-edit', name: 'Pivot Edit' });
    const transform = {
      position: [30, 40, 0] as [number, number, number],
      pivot: [10, 20, 0] as [number, number, number],
      scale: [2, 2, 1] as [number, number, number],
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'canvas-2d',
        nodes: [{ id: 'sprite', transform }],
      },
    };
    const path = '/stages/hall/data/nodes/0/transform';
    const expected = [
      { nodeAddress: { compositionInstances: [], terminal: ['sprite'] }, transform },
    ];
    expect(
      directStageTransforms(project, 'hall', [path + '/position/0', path + '/pivot/1']),
    ).toEqual(expected);
    expect(directStageTransforms(project, 'hall', [path])).toEqual(expected);
    expect(
      directStageTransforms(project, 'hall', [path, '/stages/hall/data/nodes/0/bounds']),
    ).toBeNull();
  });
});
