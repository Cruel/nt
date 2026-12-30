import { beforeEach, describe, expect, it } from 'vite-plus/test';
import { useCommandStore } from '@/commands/command-store';
import { commitKey, timeInTrack, trackTime, writeKey } from '@/editors/stages/motion-record';
import {
  motionOwnerKey,
  motionTimeline,
  useMotionRecordStore,
} from '@/editors/stages/motion-record-store';
import { commitMotionTracks, type InlineTrack } from '@/editors/stages/motion-track-editing';
import {
  commitMountedCompositionInput,
  commitSpatialNodeField,
  commitSpatialNodeFieldsPatch,
  commitSpatialNodeTransform,
} from '@/editors/stages/spatial-record-editing';
import {
  commitSpatialNodeDelete,
  commitSpatialNodeDuplicate,
  commitSpatialNodeRename,
  commitSpatialNodeVisibility,
} from '@/editors/stages/stage-tree-refactoring';
import { useProjectStore } from '@/project/project-store';
import { createAuthoringProject } from '../../shared/project-schema/authoring-project';
import type { StageNodeData } from '../../shared/project-schema/authoring-spatial';
import { admitNativeRendererCommandFixture } from '../test-support/native-acknowledged-command-fixture';

type Vec3 = [number, number, number];
const positions = (...keys: [number, Vec3][]) => ({
  type: 'keyframes' as const,
  durationMs: 1000,
  target: ['lamp'],
  property: 'position' as const,
  frames: keys.map(([timeMs, value]) => ({ timeMs, value })),
});
const key = motionOwnerKey('stages', 'hall');
const record = (track: string, timeMs: number) =>
  useMotionRecordStore.getState().update(key, { track, timeMs, recording: true, unrecorded: null });
const hall = () => useProjectStore.getState().admittedProject!.stages.hall!.data;
const lamp = () => hall().nodes[0]!;
const track = (id: string) => hall().motionTracks!.find((item) => item.id === id)!;
const lanes = (id: string) => {
  const { root } = track(id);
  return root.type === 'parallel' ? root.children : [root];
};
const steps = () => useCommandStore.getState().history.entries.length;
const catalog = () => useProjectStore.getState().admittedProject!['motion-tracks'];

const lampNode: StageNodeData = {
  id: 'lamp',
  transform: { position: [5, 0, 0] },
  light: { kind: 'point', color: '#ffffff' },
  motion: [
    { id: 'move', track: { kind: 'inline', id: 'move' } },
    {
      id: 'sway',
      track: { kind: 'record', track: { $ref: { collection: 'motion-tracks', id: 'sway' } } },
    },
  ],
};
const mount: StageNodeData = {
  id: 'mount',
  composition: { $ref: { collection: 'compositions', id: 'panel' } },
};
const tracks: InlineTrack[] = [
  {
    id: 'move',
    durationMs: 1000,
    loop: 'loop',
    root: positions([0, [5, 0, 0]], [1000, [15, 0, 0]]),
  },
  {
    id: 'offsets',
    durationMs: 1000,
    blend: 'additive',
    root: positions([0, [0, 0, 0]]),
  },
];

describe('Record', () => {
  beforeEach(() => {
    const project = createAuthoringProject({ id: 'record', name: 'Record' });
    project.compositions.panel = {
      id: 'panel',
      label: 'Panel',
      data: {
        kind: 'composition',
        inputs: { power: { type: 'number', default: 0.5 }, count: { type: 'integer', default: 1 } },
        nodes: [{ id: 'leaf' }],
      },
    };
    project['motion-tracks'].sway = {
      id: 'sway',
      label: 'Sway',
      data: {
        kind: 'motion-track',
        durationMs: 1000,
        root: {
          type: 'keyframes',
          durationMs: 1000,
          target: 'self',
          property: 'rotationDeg',
          frames: [{ timeMs: 0, value: [0, 0, 0] }],
        },
      },
    };
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: { kind: 'stage', space: 'world-3d', nodes: [lampNode, mount], motionTracks: tracks },
    };
    useCommandStore.getState().resetCommandHistory();
    admitNativeRendererCommandFixture(project);
    useMotionRecordStore.setState({ timelines: {} });
  });

  it('changes the base value while it is off', async () => {
    useMotionRecordStore.getState().update(key, { track: 'move', timeMs: 500 });
    const result = await commitSpatialNodeTransform(
      'stages',
      'hall',
      ['lamp'],
      lampNode.transform,
      { position: [9, 0, 0] },
    );
    expect(result).toMatchObject({ ok: true });
    expect(lamp().transform!.position).toEqual([9, 0, 0]);
    expect(hall().motionTracks).toEqual(tracks);
  });

  it('keys an animated field and adds a missing lane, each as one undo step', async () => {
    record('move', 500);
    // The Inspector shows the pose at the playhead, so an edit starts from it.
    await commitSpatialNodeTransform(
      'stages',
      'hall',
      ['lamp'],
      { position: [10, 0, 0] },
      { position: [5, 0, 0], scale: [2, 2, 2] },
    );
    expect(steps()).toBe(1);
    expect(lamp()).toEqual(lampNode);
    expect(lanes('move')).toMatchObject([
      { property: 'position', frames: [{ timeMs: 0 }, { timeMs: 500, value: [5, 0, 0] }, {}] },
      {
        property: 'scale',
        target: ['lamp'],
        frames: [
          { timeMs: 0, value: [1, 1, 1] },
          { timeMs: 500, value: [2, 2, 2] },
        ],
      },
    ]);
    await useCommandStore.getState().undoAsync();
    expect(hall().motionTracks).toEqual(tracks);
  });

  it('records other field kinds from every commit path', async () => {
    record('move', 250);
    const light = lampNode.light!;
    await commitSpatialNodeField(
      'stages',
      'hall',
      ['lamp'],
      'light',
      light,
      { ...light, color: '#ff0000' } as typeof light,
      'Light',
    );
    await commitSpatialNodeVisibility('stages', 'hall', ['lamp'], false);
    expect((await commitMountedCompositionInput('hall', ['mount'], 'power', 0.9)).ok).toBe(true);
    expect(hall().nodes).toEqual([lampNode, mount]);
    expect(lanes('move').slice(1)).toMatchObject([
      { property: 'lightColor', frames: [{ value: '#ffffff' }, { value: '#ff0000' }] },
      { property: 'visible', frames: [{ value: true }, { timeMs: 250, value: false }] },
      {
        property: 'compositionInput',
        parameter: 'power',
        frames: [{ value: 0.5 }, { value: 0.9 }],
      },
    ]);
    expect(steps()).toBe(3);
  });

  it.each([
    ['a field another track replaces', 'conflict', { rotationDeg: [0, 0, 9] as Vec3 }, 'move'],
    ['an additive track', 'additive', { scale: [2, 2, 2] as Vec3 }, 'offsets'],
  ])('leaves %s as a base edit', async (_name, reason, change, id) => {
    record(id, 500);
    const before = hall().motionTracks;
    const position: Vec3 = id === 'move' ? [10, 0, 0] : [5, 0, 0];
    await commitSpatialNodeTransform(
      'stages',
      'hall',
      ['lamp'],
      { position },
      { position, ...change },
    );
    expect(lamp().transform).toEqual({ position: [5, 0, 0], ...change });
    expect(hall().motionTracks).toEqual(before);
    expect(catalog().sway!.data.root).toHaveProperty('frames.length', 1);
    expect(motionTimeline(key).unrecorded).toBe(reason);
  });

  it('leaves fields that no track can target as base edits', async () => {
    record('move', 500);
    await commitMountedCompositionInput('hall', ['mount'], 'count', 4);
    await commitSpatialNodeFieldsPatch('stages', 'hall', ['lamp'], { anchor: true }, 'Anchor');
    expect(hall().nodes).toEqual([
      { ...lampNode, anchor: true },
      { ...mount, inputs: { count: 4 } },
    ]);
    expect(hall().motionTracks).toEqual(tracks);
    expect(motionTimeline(key).unrecorded).toBe('unsupported');
  });

  it('keys the shown value from the key button', async () => {
    useMotionRecordStore.getState().update(key, { track: 'move', timeMs: 1250 });
    await commitKey('stages', 'hall', ['lamp'], 'transform.position', 'move', 'Key');
    // The playhead is a quarter into the second loop.
    expect(lanes('move')[0]).toHaveProperty('frames.1', { timeMs: 250, value: [5, 0, 0] });
    expect(steps()).toBe(1);
  });

  it('records the visible Stage channel at a sequence join, independently of Model lanes', () => {
    const owner = {
      project: createAuthoringProject(),
      nodes: [lampNode],
      node: lampNode,
      nodePath: ['lamp'],
      motionTracks: [],
    };
    const first = positions([0, [1, 0, 0]]);
    const second = positions([0, [2, 0, 0]]);
    const motion: InlineTrack = {
      id: 'test',
      durationMs: 2000,
      root: { type: 'sequence', durationMs: 2000, children: [first, second] },
    };
    const field = 'transform.position';
    const value = [7, 0, 0];
    expect(writeKey(owner, field, motion, 1000, value).root).toMatchObject({
      children: [first, { frames: [{ timeMs: 0, value }] }],
    });
    const door = { ...first, modelNode: 'door' };
    const separate = writeKey(owner, field, { ...tracks[0]!, root: door }, 500, value);
    expect(separate.root).toMatchObject({
      type: 'parallel',
      children: [door, { frames: [{ timeMs: 0 }, { timeMs: 500, value }] }],
    });
  });

  it('maps the preview clock into the track', () => {
    const track = { durationMs: 1000 };
    expect(trackTime({ ...track, loop: 'loop' }, 1, 1000)).toBe(1000);
    expect(trackTime({ ...track, loop: 'loop', playbackRate: 2 }, 0.5, 1200)).toBe(600);
    expect(trackTime({ ...track, loop: 'ping-pong' }, 1, 1200)).toBe(800);
    expect(trackTime(track, 1, 1200)).toBe(1200);
    const player: StageNodeData = {
      ...lampNode,
      bindings: {
        'motion.move.playbackRate': { input: 'rate', from: [0, 1], to: [1, 2] },
      },
    };
    expect(
      timeInTrack(
        {
          nodes: [player],
          composition: {
            inputs: { rate: { type: 'number', default: 0 } },
            testInputs: { rate: 1 },
          },
        },
        tracks[0]!,
        250,
      ),
    ).toBe(500);
  });
});

describe('tracks that follow their Nodes in the Project', () => {
  beforeEach(() => {
    const project = createAuthoringProject({ id: 'follow', name: 'Follow' });
    const { motion, ...rest } = lampNode;
    project.stages.hall = {
      id: 'hall',
      label: 'Hall',
      data: {
        kind: 'stage',
        space: 'world-3d',
        nodes: [{ ...rest, motion: [motion![0]!] }, { id: 'other' }],
        motionTracks: [tracks[0]!],
      },
    };
    useCommandStore.getState().resetCommandHistory();
    admitNativeRendererCommandFixture(project);
  });

  it('duplicates, renames and deletes in one undo step each', async () => {
    const original = hall();
    const { newPath } = await commitSpatialNodeDuplicate('stages', 'hall', ['lamp']);
    expect(newPath).toEqual(['lamp-2']);
    expect(track('move-2').root).toHaveProperty('target', ['lamp-2']);
    await commitSpatialNodeRename('stages', 'hall', ['lamp-2'], 'copy');
    expect(track('move-2').root).toHaveProperty('target', ['copy']);
    await commitSpatialNodeDelete('stages', 'hall', ['copy']);
    expect(hall()).toEqual(original);
    expect(steps()).toBe(3);
  });

  it('removes entries with a deleted inline track and follows a renamed one', async () => {
    const owner = { collection: 'stages' as const, id: 'hall' };
    const renamed = [{ ...tracks[0]!, id: 'slide' }];
    await commitMotionTracks(owner, hall().motionTracks!, renamed, 'Rename');
    expect(lamp().motion).toEqual([{ id: 'move', track: { kind: 'inline', id: 'slide' } }]);
    await commitMotionTracks(owner, hall().motionTracks!, [], 'Delete');
    expect(lamp().motion).toBeUndefined();
    expect(steps()).toBe(2);
    await useCommandStore.getState().undoAsync();
    expect(lamp().motion).toHaveLength(1);
  });
});
