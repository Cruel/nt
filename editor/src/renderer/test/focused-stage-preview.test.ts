import { describe, expect, it } from 'vite-plus/test';
import { DEFAULT_PREVIEW_DISPLAY_PREFERENCE } from '../../shared/preview-display';
import {
  compositionPreviewInputsSchema,
  stagePreviewInputsSchema,
} from '../../shared/focused-preview-contracts';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { focusedPreviewAdapterFor } from '../preview/focused-preview-adapters';

describe('focused Stage preview', () => {
  it('sends standalone Composition context without synthesizing authored Stage data', async () => {
    const project = createAuthoringProject();
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        nodes: [{ id: 'node', bindings: { 'transform.position': 'offset' } }],
        inputs: { offset: { type: 'vec2', default: [1, 2] } },
      },
    };
    const inputs = compositionPreviewInputsSchema.parse({
      displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE,
      testInputs: { offset: [12, 34] },
    });
    const context = {
      project,
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-instance',
      projectRevision: 1,
      root: { kind: 'composition-preview' as const, recordId: 'panel' },
      inputs,
      inputRevision: `sha256:${'0'.repeat(64)}` as const,
      graph: null,
      sourceAnalysis: [],
      hostCapabilities: { activeShaderVariant: 'glsl-330' as const },
    };
    const adapter = focusedPreviewAdapterFor('composition-preview');
    const first = await adapter.build(context);
    expect(await adapter.build(context)).toEqual(first);
    expect(first.kind).toBe('composition-preview');
    expect(first.data).toMatchObject({
      schema: 'noveltea.composition-preview',
      compositionContext: {
        compositionId: 'panel',
        space: 'canvas-2d',
        inputs: { offset: [12, 34] },
      },
      compositions: [{ id: 'panel', inputs: { offset: { type: 'vec2', default: [1, 2] } } }],
    });
    expect(first.data).not.toHaveProperty('stages');
    expect(first.data).not.toHaveProperty('mounts');
    expect(project.stages).toEqual({});
    expect(project.compositions.panel.data.inputs?.offset.default).toEqual([1, 2]);
  });
  it('lowers authored Stage and only reachable Composition definitions', async () => {
    const project = createAuthoringProject();
    project.stages.world = {
      id: 'world',
      label: 'World',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [
          { id: 'camera', camera: { projection: 'perspective-3d', fovDeg: 50 } },
          { id: 'nested', composition: { $ref: { collection: 'compositions', id: 'desk' } } },
        ],
      },
    };
    project.compositions.desk = {
      id: 'desk',
      label: 'Desk',
      data: {
        kind: 'composition',
        nodes: [
          {
            id: 'box',
            mesh: { primitive: 'box', size: [1, 2, 3] },
            motion: { track: { $ref: { collection: 'motion-tracks', id: 'drift' } } },
          },
        ],
      },
    };
    project.compositions.unused = {
      id: 'unused',
      label: 'Unused',
      data: { kind: 'composition', nodes: [] },
    };
    for (const id of ['drift', 'unused']) {
      project['motion-tracks'][id] = {
        id,
        label: id,
        data: {
          kind: 'motion-track',
          durationMs: 100,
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
      };
    }
    const inputs = stagePreviewInputsSchema.parse({
      displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE,
      sampleTimeMs: 75,
    });
    const context = {
      project,
      projectSessionId: '11111111-1111-4111-8111-111111111111',
      projectInstanceId: 'project-instance',
      projectRevision: 1,
      root: { kind: 'stage-preview' as const, recordId: 'world' },
      inputs,
      inputRevision: `sha256:${'0'.repeat(64)}` as const,
      graph: null,
      sourceAnalysis: [],
      hostCapabilities: { activeShaderVariant: 'glsl-330' as const },
    };
    const adapter = focusedPreviewAdapterFor('stage-preview');
    const first = await adapter.build(context);
    const second = await adapter.build(context);
    expect(first).toEqual(second);
    expect(first.resources).toEqual([]);
    expect(first.data).toMatchObject({
      schema: 'noveltea.stage-preview',
      sampleTimeMs: 75,
      mounts: [{ slotId: 'world', stageId: 'world' }],
      stages: [
        {
          id: 'world',
          space: 'world-3d',
          nodes: [
            { id: 'camera' },
            { id: 'nested', composition: { kind: 'composition', id: 'desk' } },
          ],
        },
      ],
      compositions: [{ id: 'desk', nodes: [{ id: 'box' }] }],
      motionTracks: [{ id: 'drift', durationMs: 100 }],
    });
    expect(stagePreviewInputsSchema.safeParse({ ...inputs, sampleTimeMs: -1 }).success).toBe(false);
    expect(stagePreviewInputsSchema.safeParse({ ...inputs, sampleTimeMs: 1.5 }).success).toBe(
      false,
    );
  });
});
