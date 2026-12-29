import { describe, expect, it } from 'vite-plus/test';
import { DEFAULT_PREVIEW_DISPLAY_PREFERENCE } from '../../shared/preview-display';
import {
  compositionPreviewInputsSchema,
  stagePreviewInputsSchema,
} from '../../shared/focused-preview-contracts';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import { defaultRoomData } from '../../shared/project-schema/authoring-rooms';
import type { StageData } from '../../shared/project-schema/authoring-spatial';
import {
  nativeFocusedWitness,
  prepareDetachedFocusedFixture,
} from '../test-support/native-focused-document-fixture';

describe.skipIf(!nativeFocusedWitness)('native focused Stage preview', () => {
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
    const build = () => prepareDetachedFocusedFixture(project, 'composition', 'panel', inputs);
    const first = build();
    expect(build()).toEqual(first);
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
  it('mounts the siblings of the chosen Room beside the focused Stage', () => {
    const project = createAuthoringProject();
    const camera = { id: 'camera', camera: { projection: 'canvas-2d' as const } };
    const selector = { compositionInstances: [], terminal: ['camera'] };
    const stage = (id: string, data: Partial<StageData>) => {
      project.stages[id] = {
        id,
        label: id,
        data: { kind: 'stage', space: 'canvas-2d', nodes: [camera], ...data },
      };
    };
    stage('wall', {
      nodes: [
        camera,
        {
          id: 'screen',
          visualOutput: { surface: 'image', mount: 'cam' },
          compositing: { mask: { output: { surface: 'image', mount: 'cam', flipX: true } } },
        },
      ],
    });
    for (const id of ['street', 'garden'])
      stage(id, { outputs: [{ camera: selector, target: { kind: 'surface', surface: 'image' } }] });
    const mount = (slotId: string, id: string) => ({
      slotId,
      stage: { $ref: { collection: 'stages' as const, id } },
    });
    for (const [id, feed] of [
      ['hall', 'street'],
      ['office', 'garden'],
    ])
      project.rooms[id] = {
        id,
        label: id,
        data: { ...defaultRoomData(id), stages: [mount('view', 'wall'), mount('cam', feed)] },
      };
    const build = (roomContext?: { room: string; slot: string }) =>
      prepareDetachedFocusedFixture(
        project,
        'stage',
        'wall',
        stagePreviewInputsSchema.parse({
          displayPreference: DEFAULT_PREVIEW_DISPLAY_PREFERENCE,
          roomContext,
        }),
      ).data as { mounts: unknown[] };
    const alone = build();
    expect(alone.mounts).toHaveLength(1);
    for (const [room, feed] of [
      ['hall', 'street'],
      ['office', 'garden'],
    ]) {
      const data = build({ room, slot: 'view' });
      expect(data.mounts).toEqual([
        expect.objectContaining({ stageId: 'wall', contextSlotId: 'view' }),
        { slotId: 'context-cam', stageId: feed, contextSlotId: 'cam' },
      ]);
    }
    expect(() => build({ room: 'hall', slot: 'cam' })).toThrow(/does not mount this Stage/);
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
            motion: [
              {
                id: 'drift',
                track: {
                  kind: 'record',
                  track: { $ref: { collection: 'motion-tracks', id: 'drift' } },
                },
              },
            ],
          },
        ],
      },
    };
    // Source-closure pruning is certified using a real ProjectSession. This
    // detached fixture represents its admitted Stage/Composition closure.
    delete project.scripts.bootstrap;
    for (const id of ['drift']) {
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
    const first = prepareDetachedFocusedFixture(project, 'stage', 'world', inputs);
    const second = prepareDetachedFocusedFixture(project, 'stage', 'world', inputs);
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
